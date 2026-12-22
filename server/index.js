// Serveur Hairclip : sert la webapp et fait le lien entre la webapp et la barrette.
// Aucune dépendance : uniquement les modules de Node.
'use strict';

const http = require('http');
const fs = require('fs');
const fsp = require('fs/promises');
const path = require('path');
const crypto = require('crypto');
const os = require('os');

const PORT = Number(process.env.PORT) || 7110;
// Les données vivent hors du dossier de la release pour survivre aux déploiements.
const DATA_DIR = process.env.DATA_DIR || path.join(os.homedir(), '.hairclip-data');
const PUBLIC_DIR = path.join(__dirname, '..', 'public');

const SCREEN_W = 320;
const SCREEN_H = 170;
const FRAME_BYTES = SCREEN_W * SCREEN_H * 2;
const MAX_FRAMES = 48;
const HEADER_BYTES = 12;
const MAX_ASSET_BYTES = HEADER_BYTES + MAX_FRAMES * 2 + MAX_FRAMES * FRAME_BYTES;
const POLL_TIMEOUT_MS = 25000;
const ONLINE_WINDOW_MS = 45000;

const ID_RE = /^[a-f0-9]{12}$/;
const TOKEN_RE = /^[a-f0-9]{32}$/;
const HASH_RE = /^[a-f0-9]{64}$/;

const devices = new Map(); // id -> état de l'appareil
const waiters = new Map(); // id -> Set<{res, timer}>

// ---------- stockage ----------

const deviceFile = (id) => path.join(DATA_DIR, 'devices', `${id}.json`);
const assetDir = (id) => path.join(DATA_DIR, 'assets', id);
const assetFile = (id, hash) => path.join(assetDir(id), `${hash}.bin`);

function loadDevices() {
  const dir = path.join(DATA_DIR, 'devices');
  fs.mkdirSync(dir, { recursive: true });
  fs.mkdirSync(path.join(DATA_DIR, 'assets'), { recursive: true });
  for (const name of fs.readdirSync(dir)) {
    if (!name.endsWith('.json')) continue;
    try {
      const dev = JSON.parse(fs.readFileSync(path.join(dir, name), 'utf8'));
      dev.scene = migrateScene(dev.scene);
      if (ID_RE.test(dev.id)) devices.set(dev.id, dev);
    } catch (err) {
      console.error(`Fichier illisible ignoré : ${name}`, err.message);
    }
  }
}

async function saveDevice(dev) {
  const file = deviceFile(dev.id);
  const tmp = `${file}.tmp`;
  await fsp.writeFile(tmp, JSON.stringify(dev, null, 2));
  await fsp.rename(tmp, file);
}

// ---------- scène ----------

const MAX_SLIDES = 8;
// Dessins de caractères (emojis…) envoyés avec une scène.
const MAX_EMOJI = 12;
const MAX_SCENE_BYTES = 128 * 1024;

function defaultSlide() {
  return {
    media: null,
    bg: '#000000',
    text: {
      show: true,
      content: 'ask me about my hair clip',
      color: '#ffffff',
      size: 2,
      speed: 60,
      position: 'center',
    },
  };
}

function defaultScene() {
  return {
    slides: [defaultSlide()],
    brightness: 80,
    flip: false,
    stayOnline: true,
    autoSwitch: 0,
  };
}

// Ancien format (une seule apparence à la racine) -> liste d'apparences.
function migrateScene(scene) {
  if (!scene || Array.isArray(scene.slides)) return scene;
  const { media = null, bg, text, ...rest } = scene;
  return { ...defaultScene(), ...rest, slides: [{ media, bg: bg || '#000000', text: text || defaultSlide().text }] };
}

const FX = ['none', 'snow', 'stars', 'confetti', 'hearts', 'bubbles', 'matrix', 'aurora'];
const FRAMES = ['none', 'neon', 'xmas', 'gold', 'lights', 'pixel', 'hearts', 'film', 'rainbow'];
const TRANSITIONS = ['none', 'fade', 'push', 'wipe', 'blinds', 'checker', 'iris', 'glitch', 'flash', 'random'];
const EFFECTS = ['none', 'rainbow', 'blink', 'bounce', 'wave', 'typewriter', 'outline'];
const clampNum = (v, min, max, def) => {
  const n = Number(v);
  return Number.isFinite(n) ? Math.min(max, Math.max(min, Math.round(n))) : def;
};
const color = (v, def) => (typeof v === 'string' && /^#[0-9a-fA-F]{6}$/.test(v) ? v.toLowerCase() : def);

// { "💖": base64 } : largeur et hauteur sur un octet chacune, puis les pixels en ARGB4444.
function sanitizeEmoji(input) {
  const out = {};
  if (!input || typeof input !== 'object') return out;
  for (const [key, value] of Object.entries(input).slice(0, MAX_EMOJI)) {
    if (!key || key.length > 80 || key === '__proto__' || typeof value !== 'string' || !/^[A-Za-z0-9+/]+=*$/.test(value)) continue;
    const buf = Buffer.from(value, 'base64');
    if (buf.length > 2 && buf[0] && buf[1] && buf.length === 2 + buf[0] * buf[1] * 2) out[key] = value;
  }
  return out;
}

function sanitizeSlide(input, dev) {
  const d = defaultSlide();
  const s = input && typeof input === 'object' ? input : {};
  const t = s.text && typeof s.text === 'object' ? s.text : {};
  let media = null;
  if (s.media && typeof s.media === 'object' && HASH_RE.test(s.media.hash)) {
    const known = dev.assets && dev.assets[s.media.hash];
    if (!known) throw httpError(400, 'Média inconnu : renvoie-le avant la scène.');
    media = { hash: s.media.hash, frames: known.frames, bytes: known.bytes };
  }
  const c = s.countdown && typeof s.countdown === 'object' ? s.countdown : {};
  const k = s.clock && typeof s.clock === 'object' ? s.clock : {};
  const target = Number(c.target);
  return {
    media,
    bg: color(s.bg, d.bg),
    kind: ['clock', 'countdown'].includes(s.kind) ? s.kind : 'text',
    frame: FRAMES.includes(s.frame) ? s.frame : 'none',
    fx: FX.includes(s.fx) ? s.fx : 'none',
    emoji: sanitizeEmoji(s.emoji),
    clock: { seconds: Boolean(k.seconds), date: Boolean(k.date) },
    countdown: {
      target: Number.isFinite(target) && target > 0 ? Math.round(target) : 0,
      label: String(c.label ?? '').slice(0, 40),
      done: String(c.done ?? '').slice(0, 60),
      seconds: Boolean(c.seconds),
    },
    text: {
      show: t.show !== false,
      content: String(t.content ?? '').slice(0, 200),
      color: color(t.color, d.text.color),
      size: clampNum(t.size, 1, 4, d.text.size),
      speed: clampNum(t.speed, 0, 240, d.text.speed),
      position: ['top', 'center', 'bottom'].includes(t.position) ? t.position : 'center',
      effect: EFFECTS.includes(t.effect) ? t.effect : 'none',
    },
  };
}

function sanitizeScene(input, dev) {
  const d = defaultScene();
  const s = migrateScene(input && typeof input === 'object' ? input : {}) || {};
  const list = Array.isArray(s.slides) ? s.slides : [];
  if (list.length < 1 || list.length > MAX_SLIDES) throw httpError(400, `Entre 1 et ${MAX_SLIDES} apparences.`);
  const slides = list.map((slide) => sanitizeSlide(slide, dev));
  // Toutes les images doivent tenir ensemble dans la mémoire de la barrette.
  const frames = new Set();
  let total = 0;
  for (const slide of slides) {
    if (slide.media && !frames.has(slide.media.hash)) {
      frames.add(slide.media.hash);
      total += slide.media.frames;
    }
  }
  if (total > MAX_FRAMES) throw httpError(400, `${total} images au total : la barrette en garde ${MAX_FRAMES} au maximum.`);
  return {
    slides,
    brightness: clampNum(s.brightness, 5, 100, d.brightness),
    flip: Boolean(s.flip),
    stayOnline: s.stayOnline !== false,
    autoSwitch: clampNum(s.autoSwitch, 0, 3600, d.autoSwitch),
    autoOff: clampNum(s.autoOff, 0, 1440, 0),
    transition: TRANSITIONS.includes(s.transition) ? s.transition : 'none',
    battery: ['never', 'low', 'always'].includes(s.battery) ? s.battery : 'low',
    // Fuseau au format POSIX (ex. « CET-1CEST,M3.5.0,M10.5.0/3 »), pour l'heure de la barrette.
    tz: typeof s.tz === 'string' && /^[A-Za-z0-9<>+\-,./:]{1,64}$/.test(s.tz) ? s.tz : 'CET-1CEST,M3.5.0,M10.5.0/3',
  };
}

// Vérifie un fichier d'animation : en-tête "HCF1", taille, nombre d'images.
function parseAsset(buf) {
  if (buf.length < HEADER_BYTES || buf.toString('ascii', 0, 4) !== 'HCF1') {
    throw httpError(400, 'Format de média invalide.');
  }
  const w = buf.readUInt16LE(4);
  const h = buf.readUInt16LE(6);
  const frames = buf.readUInt16LE(8);
  if (w !== SCREEN_W || h !== SCREEN_H) throw httpError(400, `Le média doit faire ${SCREEN_W}×${SCREEN_H}.`);
  if (frames < 1 || frames > MAX_FRAMES) throw httpError(400, `Entre 1 et ${MAX_FRAMES} images.`);
  const expected = HEADER_BYTES + frames * 2 + frames * FRAME_BYTES;
  if (buf.length !== expected) throw httpError(400, 'Taille du média incohérente.');
  return { frames };
}

async function collectUnusedAssets(dev) {
  const keep = new Set(dev.scene.slides.filter((sl) => sl.media).map((sl) => sl.media.hash));
  for (const hash of Object.keys(dev.assets || {})) {
    if (keep.has(hash)) continue;
    // On garde les médias récents : une scène peut être envoyée juste après.
    if (Date.now() - dev.assets[hash].at < 10 * 60 * 1000) continue;
    delete dev.assets[hash];
    await fsp.rm(assetFile(dev.id, hash), { force: true });
  }
}

// ---------- HTTP ----------

function httpError(status, message) {
  const err = new Error(message);
  err.status = status;
  return err;
}

function send(res, status, body, headers = {}) {
  const isJson = typeof body !== 'string' && !Buffer.isBuffer(body);
  const data = isJson ? JSON.stringify(body) : body;
  res.writeHead(status, {
    'Content-Type': isJson ? 'application/json; charset=utf-8' : 'text/plain; charset=utf-8',
    'Content-Length': Buffer.byteLength(data),
    'Cache-Control': 'no-store',
    ...headers,
  });
  res.end(data);
}

function readBody(req, limit) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let size = 0;
    req.on('data', (chunk) => {
      size += chunk.length;
      if (size > limit) {
        reject(httpError(413, 'Fichier trop lourd.'));
        req.destroy();
        return;
      }
      chunks.push(chunk);
    });
    req.on('end', () => resolve(Buffer.concat(chunks)));
    req.on('error', reject);
  });
}

async function readJson(req, limit = 64 * 1024) {
  const buf = await readBody(req, limit);
  try {
    return JSON.parse(buf.toString('utf8') || '{}');
  } catch {
    throw httpError(400, 'JSON invalide.');
  }
}

const sha256 = (data) => crypto.createHash('sha256').update(data).digest('hex');

function bearer(req) {
  const h = req.headers.authorization || '';
  const m = /^Bearer ([a-f0-9]{32})$/.exec(h);
  return m ? m[1] : null;
}

function authorize(req, dev) {
  const token = bearer(req);
  if (!token || !dev) throw httpError(401, 'Barrette inconnue ou clé invalide.');
  const a = Buffer.from(sha256(token), 'hex');
  const b = Buffer.from(dev.tokenHash, 'hex');
  if (!crypto.timingSafeEqual(a, b)) throw httpError(401, 'Barrette inconnue ou clé invalide.');
}

function publicStatus(dev) {
  const online = Date.now() - (dev.lastSeen || 0) < ONLINE_WINDOW_MS;
  return {
    id: dev.id,
    online,
    lastSeen: dev.lastSeen || null,
    battery: dev.battery ?? null,
    charging: dev.charging ?? null,
    batteryPct: dev.batteryPct ?? null,
    rssi: dev.rssi ?? null,
    fw: dev.fw || null,
    ota: Boolean(dev.ota),
    syncedVersion: dev.syncedVersion ?? null,
    version: dev.version,
    scene: dev.scene,
    log: dev.log || [],
    logAt: dev.logAt || null,
  };
}

// Mises à jour demandées depuis le site, id -> { v, size, sha256 }. Le serveur ne fait que passer le mot :
// la barrette prend elle-même le firmware sur GitHub.
const updates = new Map();

// known : version déjà sur la barrette. Inutile alors de lui renvoyer la scène toutes les 25 s.
function devicePayload(dev, known) {
  // « now » : la barrette règle son horloge dessus, même sans accès NTP.
  const out = { v: dev.version, now: Math.floor(Date.now() / 1000) };
  if (known !== dev.version) out.scene = dev.scene;
  // Une mise à jour demandée n'est transmise qu'une fois : si elle échoue, on la redemande sur le site.
  const update = updates.get(dev.id);
  if (update) {
    updates.delete(dev.id);
    out.update = update;
  }
  return out;
}

function notify(dev) {
  const set = waiters.get(dev.id);
  if (!set) return;
  for (const w of set) {
    clearTimeout(w.timer);
    send(w.res, 200, devicePayload(dev, w.known));
  }
  waiters.delete(dev.id);
}

function noteDeviceSeen(dev, url) {
  dev.lastSeen = Date.now();
  const bat = Number(url.searchParams.get('mv'));
  if (Number.isFinite(bat) && bat > 0) dev.battery = bat;
  const pct = Number(url.searchParams.get('pct'));
  dev.batteryPct = url.searchParams.has('pct') && Number.isFinite(pct) ? Math.max(0, Math.min(100, Math.round(pct))) : null;
  const rssi = Number(url.searchParams.get('rssi'));
  if (Number.isFinite(rssi) && rssi < 0) dev.rssi = rssi;
  const synced = Number(url.searchParams.get('v'));
  if (Number.isFinite(synced)) dev.syncedVersion = synced;
  dev.charging = url.searchParams.get('usb') === '1';
  dev.ota = url.searchParams.get('ota') === '1';
}

// Dernière trace de refus par barrette et action (une ligne toutes les 10 min au plus).
const refusals = new Map();
const REKEY_AFTER_MS = 10 * 60 * 1000;

// Routes de l'API : /api/d/<id>/<action>[/<hash>]
async function handleApi(req, res, url) {
  const parts = url.pathname.split('/').filter(Boolean); // api, d, id, action, extra
  if (parts[1] !== 'd' || !ID_RE.test(parts[2] || '')) throw httpError(404, 'Introuvable.');
  const id = parts[2];
  const action = parts[3];
  let dev = devices.get(id);

  // La barrette s'annonce. La première clé reçue devient celle de la barrette.
  if (action === 'hello' && req.method === 'POST') {
    const token = bearer(req);
    if (!token || !TOKEN_RE.test(token)) throw httpError(401, 'Clé absente.');
    const body = await readJson(req);
    if (!dev) {
      dev = {
        id,
        tokenHash: sha256(token),
        createdAt: Date.now(),
        version: 1,
        scene: defaultScene(),
        assets: {},
      };
      devices.set(id, dev);
      console.log(`Nouvelle barrette enregistrée : ${id}`);
    }
    // Une barrette reflashée avec effacement complet recrée sa clé : si l'ancienne clé ne s'est pas
    // manifestée depuis 10 min, la nouvelle la remplace (sinon deux barrettes se disputeraient l'id).
    if (sha256(token) !== dev.tokenHash && Date.now() - (dev.lastSeen || 0) > REKEY_AFTER_MS) {
      dev.tokenHash = sha256(token);
      console.log(`Nouvelle clé adoptée pour ${id} (barrette réinitialisée)`);
    }
    try {
      authorize(req, dev);
    } catch (err) {
      console.log(`Refus hello pour ${id} : clé différente, l'ancienne a servi il y a moins de 10 min`);
      throw err;
    }
    dev.fw = String(body.fw || '').slice(0, 32);
    noteDeviceSeen(dev, url);
    await saveDevice(dev);
    return send(res, 200, devicePayload(dev));
  }

  try {
    authorize(req, dev);
  } catch (err) {
    // Trace côté serveur : aide à comprendre une barrette ou un téléphone qui n'arrive pas à se lier.
    const k = `${id}:${action}`;
    if (Date.now() - (refusals.get(k) || 0) > 10 * 60 * 1000) {
      refusals.set(k, Date.now());
      console.log(`Refus ${req.method} ${action} pour ${id} : ${dev ? 'clé invalide' : 'barrette jamais annoncée'}`);
    }
    throw err;
  }

  // La barrette envoie son journal (les dernières lignes depuis le précédent envoi).
  if (action === 'log' && req.method === 'POST') {
    const body = await readJson(req);
    const lines = Array.isArray(body.lines) ? body.lines.filter((l) => typeof l === 'string').map((l) => l.slice(0, 200)) : [];
    dev.log = (body.reset ? [] : dev.log || []).concat(lines).slice(-80);
    dev.logAt = Date.now();
    await saveDevice(dev);
    return send(res, 200, { ok: true });
  }

  // La barrette attend une nouvelle scène (long polling).
  if (action === 'poll' && req.method === 'GET') {
    noteDeviceSeen(dev, url);
    const known = Number(url.searchParams.get('v'));
    if (known !== dev.version || updates.has(id)) return send(res, 200, devicePayload(dev, known));
    const entry = { res, known };
    entry.timer = setTimeout(() => {
      waiters.get(id)?.delete(entry);
      send(res, 200, devicePayload(dev, known));
    }, POLL_TIMEOUT_MS);
    if (!waiters.has(id)) waiters.set(id, new Set());
    waiters.get(id).add(entry);
    req.on('close', () => {
      clearTimeout(entry.timer);
      waiters.get(id)?.delete(entry);
    });
    return;
  }

  // La barrette télécharge un média.
  if (action === 'asset' && req.method === 'GET') {
    const hash = parts[4];
    if (!HASH_RE.test(hash || '') || !dev.assets[hash]) throw httpError(404, 'Média introuvable.');
    const file = assetFile(id, hash);
    const stat = await fsp.stat(file);
    res.writeHead(200, {
      'Content-Type': 'application/octet-stream',
      'Content-Length': stat.size,
      'Cache-Control': 'no-store',
    });
    fs.createReadStream(file).pipe(res);
    return;
  }

  // La webapp envoie un média déjà converti au format de l'écran.
  if (action === 'asset' && req.method === 'POST') {
    const buf = await readBody(req, MAX_ASSET_BYTES);
    const { frames } = parseAsset(buf);
    const hash = sha256(buf);
    await fsp.mkdir(assetDir(id), { recursive: true });
    await fsp.writeFile(assetFile(id, hash), buf);
    dev.assets[hash] = { frames, bytes: buf.length, at: Date.now() };
    await saveDevice(dev);
    return send(res, 200, { hash, frames, bytes: buf.length });
  }

  // La webapp change ce qui est affiché.
  if (action === 'scene' && req.method === 'PUT') {
    const body = await readJson(req, MAX_SCENE_BYTES);
    dev.scene = sanitizeScene(body, dev);
    dev.version += 1;
    await collectUnusedAssets(dev);
    await saveDevice(dev);
    notify(dev);
    return send(res, 200, publicStatus(dev));
  }

  // La barrette demande quels médias le serveur a déjà, avant de lui renvoyer les siens.
  if (action === 'has' && req.method === 'GET') {
    const asked = (url.searchParams.get('hashes') || '').split(',').filter((h) => HASH_RE.test(h));
    return send(res, 200, { have: asked.filter((h) => dev.assets[h]) });
  }

  // Mise à jour demandée depuis le site : la barrette la reçoit à sa prochaine demande (tout de suite si elle attend).
  if (action === 'update' && req.method === 'POST') {
    const body = await readJson(req);
    const update = { v: String(body.v || ''), size: Number(body.size), sha256: String(body.sha256 || '') };
    if (!/^\d+\.\d+\.\d+$/.test(update.v) || !Number.isInteger(update.size) || update.size < 1 || !HASH_RE.test(update.sha256)) {
      throw httpError(400, 'Mise à jour invalide.');
    }
    if (!dev.ota) throw httpError(409, 'Cette première mise à jour se fait par câble, depuis la page Installer.');
    if (Date.now() - (dev.lastSeen || 0) > ONLINE_WINDOW_MS) throw httpError(409, 'La barrette est hors ligne.');
    updates.set(id, update);
    notify(dev);
    return send(res, 200, publicStatus(dev));
  }

  if (action === 'status' && req.method === 'GET') {
    return send(res, 200, publicStatus(dev));
  }

  throw httpError(404, 'Introuvable.');
}

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.ico': 'image/x-icon',
  '.woff2': 'font/woff2',
  '.webmanifest': 'application/manifest+json',
};

// Adresses propres : /mentions-legales sert mentions-legales.html, et l'ancienne
// adresse en .html redirige vers la nouvelle.
async function serveStatic(req, res, url) {
  let rel = decodeURIComponent(url.pathname);
  if (rel.endsWith('.html')) {
    const clean = rel === '/index.html' ? '/' : rel.slice(0, -'.html'.length);
    res.writeHead(301, { Location: clean + url.search, 'Cache-Control': 'public, max-age=86400' });
    return res.end();
  }
  if (rel.length > 1 && rel.endsWith('/')) rel = rel.slice(0, -1);
  if (rel === '/' || rel === '') rel = '/index.html';
  else if (!path.extname(rel)) rel += '.html';
  const file = path.normalize(path.join(PUBLIC_DIR, rel));
  if (!file.startsWith(PUBLIC_DIR + path.sep)) return sendNotFound(res);
  let data;
  try {
    data = await fsp.readFile(file);
  } catch {
    return sendNotFound(res);
  }
  const page = path.extname(file) === '.html';
  res.writeHead(200, {
    'Content-Type': MIME[path.extname(file)] || 'application/octet-stream',
    'Content-Length': data.length,
    'Cache-Control': page ? 'no-cache' : 'public, max-age=300',
    'X-Content-Type-Options': 'nosniff',
    'Referrer-Policy': 'no-referrer',
  });
  res.end(data);
}

async function sendNotFound(res) {
  let data;
  try {
    data = await fsp.readFile(path.join(PUBLIC_DIR, '404.html'));
  } catch {
    return send(res, 404, 'Introuvable.');
  }
  res.writeHead(404, {
    'Content-Type': MIME['.html'],
    'Content-Length': data.length,
    'Cache-Control': 'no-cache',
    'X-Content-Type-Options': 'nosniff',
  });
  res.end(data);
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://localhost');
  try {
    if (url.pathname === '/healthz') return send(res, 200, { ok: true });
    if (url.pathname.startsWith('/api/')) return await handleApi(req, res, url);
    if (req.method !== 'GET' && req.method !== 'HEAD') throw httpError(405, 'Méthode non autorisée.');
    return await serveStatic(req, res, url);
  } catch (err) {
    const status = err.status || 500;
    if (status === 500) console.error(err);
    if (!res.headersSent) send(res, status, { error: status === 500 ? 'Erreur serveur.' : err.message });
  }
});

// Les long polls durent plus longtemps que le délai par défaut.
server.requestTimeout = 0;
server.headersTimeout = 30000;
server.keepAliveTimeout = 65000;

// Une barrette restée 12 mois sans se connecter est effacée (fiche et médias),
// comme l'annonce la politique de confidentialité.
const INACTIVE_MS = 365 * 24 * 3600 * 1000;
async function purgeInactive() {
  for (const dev of [...devices.values()]) {
    const last = dev.lastSeen || dev.createdAt || 0;
    if (Date.now() - last < INACTIVE_MS) continue;
    devices.delete(dev.id);
    await fsp.rm(deviceFile(dev.id), { force: true });
    await fsp.rm(assetDir(dev.id), { recursive: true, force: true });
    console.log(`Barrette inactive effacée : ${dev.id}`);
  }
}

loadDevices();
purgeInactive().catch((err) => console.error(err));
setInterval(() => purgeInactive().catch((err) => console.error(err)), 24 * 3600 * 1000).unref();
server.listen(PORT, () => {
  console.log(`Hairclip sur le port ${PORT}, données dans ${DATA_DIR}`);
});
