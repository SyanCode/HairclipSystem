// Webapp Hairclip : prépare l'affichage dans le navigateur (conversion des
// photos, GIF et vidéos au format de l'écran) et l'envoie au serveur.
'use strict';

const MAX_FRAMES = 48;
const STORE_KEY = 'hairclip.device';
const $ = (id) => document.getElementById(id);

// Avant la 0.17, l'écran ne savait afficher ni accents ni emojis : on simplifie pour ces barrettes.
function toAscii(text) {
  return String(text)
    .replace(/[œŒ]/g, (c) => (c === 'œ' ? 'oe' : 'OE'))
    .replace(/[æÆ]/g, (c) => (c === 'æ' ? 'ae' : 'AE'))
    .replace(/ß/g, 'ss')
    .replace(/[‘’‚′]/g, "'")
    .replace(/[“”„″«»]/g, '"')
    .replace(/[–—]/g, '-')
    .replace(/…/g, '...')
    .normalize('NFD')
    .replace(/[\u0300-\u036f]/g, '')
    .replace(/[^\x20-\x7e]/gu, '?');
}

// ---------- appareil associé ----------

function storage(op, value) {
  try {
    if (op === 'get') return JSON.parse(localStorage.getItem(STORE_KEY));
    if (op === 'set') localStorage.setItem(STORE_KEY, JSON.stringify(value));
    if (op === 'del') localStorage.removeItem(STORE_KEY);
  } catch {
    return null;
  }
  return null;
}

function parsePairing(text) {
  const m = /pair=([a-f0-9]{12})-([a-f0-9]{32})/.exec(text || '');
  return m ? { id: m[1], token: m[2] } : null;
}

// Mode direct : la page est servie par la barrette elle-même, sur son propre Wi-Fi.
const PORTAL = new URLSearchParams(location.search).has('portail'); // ouverte par le portail Wi-Fi du téléphone
const LOCAL = /^(192\.168\.4\.1|hairclip\.local)$/.test(location.hostname);

let device = null;
const fromHash = parsePairing(location.hash);
if (fromHash) {
  storage('set', fromHash);
  history.replaceState(null, '', location.pathname);
}
device = LOCAL ? { id: 'local' } : storage('get');

// ---------- journal ----------

// Ce que fait la page (appels, USB, erreurs) et le journal de la barrette, affichés dans « Journal ».
const pageLog = [];
let deviceLog = { lines: [], source: '' };
function logLine(msg) {
  const t = new Date().toLocaleTimeString('fr-FR');
  pageLog.push(`${t} ${msg}`);
  if (pageLog.length > 150) pageLog.shift();
  renderJournal();
}
function renderJournal() {
  const box = $('journalText');
  if (!box) return;
  const dev = deviceLog.lines.length
    ? `— Barrette (${deviceLog.source}) —\n${deviceLog.lines.join('\n')}`
    : `— Barrette —\n${deviceLog.source || 'Pas encore de journal : il arrive par USB, en Wi-Fi direct, ou par le serveur une fois la barrette connectée.'}`;
  box.textContent = `${dev}\n\n— Cette page —\n${pageLog.join('\n') || 'rien pour l’instant'}`;
  $('journalCount').textContent = pageLog.some((l) => /échec|erreur|impossible|refus|sans réponse|jamais/i.test(l)) ? '· à regarder' : '';
}
window.addEventListener('error', (e) => logLine(`Erreur de la page : ${e.message}`));
window.addEventListener('unhandledrejection', (e) => logLine(`Erreur : ${e.reason?.message || e.reason}`));

// ---------- API ----------

// Liaison USB en cours (Web Serial), sinon null.
let usb = null;

// Même interface que l'API HTTP, mais par le câble USB.
async function usbApi(method, action, body) {
  if (action === 'status') return usb.status();
  if (action.startsWith('asset/') && method === 'GET') return usb.getAsset(action.slice(6));
  if (action === 'scene' && method === 'PUT') return usb.putScene(body);
  if (action.startsWith('wifi')) {
    const op = action === 'wifi' && method === 'POST' ? 'wifi-add' : action.replace('/', '-');
    return usb.command({ ...body, op }, 25000);
  }
  throw new Error('Non disponible en USB.');
}

// En Wi-Fi direct, chaque lecture de l'état donne l'heure du téléphone à la barrette.
const apiUrl = (action) =>
  LOCAL ? `/api/local/${action}${action === 'status' ? `?now=${Math.floor(Date.now() / 1000)}` : ''}` : `/api/d/${device.id}/${action}`;

async function api(method, action, body) {
  if (usb) return usbApi(method, action, body);
  const headers = LOCAL ? {} : { Authorization: `Bearer ${device.token}` };
  if (body !== undefined) headers['Content-Type'] = 'application/json';
  const res = await fetch(apiUrl(action), {
    method,
    headers,
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  const type = res.headers.get('content-type') || '';
  const data = type.includes('json') ? await res.json() : await res.arrayBuffer();
  if (!res.ok) {
    const err = new Error((data && data.error) || `Erreur ${res.status}`);
    err.status = res.status;
    logLine(`Serveur : ${method} ${action} → ${res.status} ${err.message}`);
    throw err;
  }
  return data;
}

// Envoi du média avec une barre de progression (fetch ne donne pas l'avancement).
function uploadAsset(bytes, onProgress) {
  if (usb) return usb.putAsset(bytes, onProgress);
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', apiUrl('asset'));
    xhr.upload.onprogress = (e) => e.lengthComputable && onProgress(e.loaded / e.total);
    xhr.onload = () => {
      let data = {};
      try { data = JSON.parse(xhr.responseText); } catch { /* réponse vide */ }
      if (xhr.status >= 200 && xhr.status < 300) resolve(data);
      else reject(new Error(data.error || `Erreur ${xhr.status}`));
    };
    xhr.onerror = () => reject(new Error('Connexion perdue pendant l’envoi.'));
    if (LOCAL) {
      // La barrette reçoit les fichiers en multipart, écrits au fil de l'eau.
      const form = new FormData();
      form.append('file', new Blob([bytes], { type: 'application/octet-stream' }), 'media.hcf');
      xhr.send(form);
    } else {
      xhr.setRequestHeader('Authorization', `Bearer ${device.token}`);
      xhr.setRequestHeader('Content-Type', 'application/octet-stream');
      xhr.send(bytes);
    }
  });
}

// ---------- état ----------

const MAX_SLIDES = 8;

// Réglages communs à toutes les apparences.
const settings = { brightness: 80, flip: false, stayOnline: true, autoSwitch: 0, autoOff: 0, transition: 'none', battery: 'low' };

function newSlide(text = '') {
  return {
    bg: '#000000',
    kind: 'text', // 'text', 'clock' (heure) ou 'countdown' (décompte)
    fx: 'none', // fond animé, dessiné par la barrette
    frame: 'none',
    clock: { seconds: false, date: false },
    countdown: { target: 0, label: '', done: '', seconds: false }, // target : secondes UTC
    text: { show: true, content: text, color: '#ffffff', size: 2, speed: 70, position: 'center', effect: 'none' },
    // media.source : images d'origine ; media.frames : images prêtes à 320×170.
    media: null, // { kind, name, source: [{canvas, delay}], frames: [canvas], delays: [], hash, dirty, video }
  };
}

let slides = [newSlide('ask me about my hair clip')];
let current = 0;
const cur = () => slides[current];
let lastStatus = null;

// Nombre d'images utilisées par les autres apparences (la barrette en garde 48 en tout).
function framesUsed(exceptIndex = -1) {
  const seen = new Set();
  let total = 0;
  slides.forEach((sl, i) => {
    const m = sl.media;
    if (i === exceptIndex || !m || !m.frames || seen.has(m.dirty || !m.hash ? m : m.hash)) return;
    seen.add(m.dirty || !m.hash ? m : m.hash);
    total += m.frames.length;
  });
  return total;
}

// ---------- versions ----------

const versionNumber = (v) => String(v || '0').split('.').reduce((n, p) => n * 1000 + (parseInt(p, 10) || 0), 0);
const clipVersion = () => versionNumber(lastStatus && lastStatus.fw);
const MODERN = versionNumber('0.17.0');

// ---------- conversion des médias ----------

// Garde au plus `max` images, en regroupant les durées.
function limitFrames(list, max) {
  if (list.length <= max) return list;
  const out = [];
  for (let i = 0; i < max; i++) {
    const from = Math.floor((i * list.length) / max);
    const to = Math.floor(((i + 1) * list.length) / max);
    let delay = 0;
    for (let j = from; j < to; j++) delay += list[j].delay;
    out.push({ ...list[from], delay });
  }
  return out;
}

// Réduit une image source pour ne pas garder des photos de 12 Mpx en mémoire.
function shrink(drawable, w, h) {
  const scale = Math.min(1, 960 / Math.max(w, h));
  const c = makeCanvas(Math.max(1, Math.round(w * scale)), Math.max(1, Math.round(h * scale)));
  c.getContext('2d').drawImage(drawable, 0, 0, c.width, c.height);
  return c;
}

async function loadImage(file) {
  const url = URL.createObjectURL(file);
  try {
    const img = new Image();
    img.decoding = 'async';
    img.src = url;
    await img.decode();
    return [{ canvas: shrink(img, img.naturalWidth, img.naturalHeight), delay: 1000 }];
  } finally {
    URL.revokeObjectURL(url);
  }
}

async function loadGif(file, max) {
  const gif = decodeGif(await file.arrayBuffer());
  const picked = limitFrames(gif.frames, max);
  return picked.map((f) => {
    const c = makeCanvas(gif.width, gif.height);
    c.getContext('2d').putImageData(new ImageData(f.pixels, gif.width, gif.height), 0, 0);
    return { canvas: gif.width > 960 || gif.height > 960 ? shrink(c, gif.width, gif.height) : c, delay: f.delay };
  });
}

function once(el, event) {
  return new Promise((resolve, reject) => {
    const ok = () => { cleanup(); resolve(); };
    const ko = () => { cleanup(); reject(new Error('Vidéo illisible sur ce navigateur.')); };
    const cleanup = () => { el.removeEventListener(event, ok); el.removeEventListener('error', ko); };
    el.addEventListener(event, ok);
    el.addEventListener('error', ko);
  });
}

async function openVideo(file) {
  const video = document.createElement('video');
  video.muted = true;
  video.playsInline = true;
  video.preload = 'auto';
  video.src = URL.createObjectURL(file);
  await once(video, 'loadedmetadata');
  // iOS ne décode rien tant que la vidéo n'a jamais été lancée.
  try { await video.play(); video.pause(); } catch { /* lecture auto refusée : le seek suffit souvent */ }
  return video;
}

async function extractVideo(video, start, length, max) {
  const fps = Math.min(12, max / length);
  const count = Math.max(1, Math.min(max, Math.round(length * fps)));
  const delay = Math.round((length * 1000) / count);
  const frames = [];
  for (let i = 0; i < count; i++) {
    const t = Math.min(video.duration - 0.05, start + (i * length) / count);
    video.currentTime = Math.max(0, t);
    await once(video, 'seeked');
    frames.push({ canvas: shrink(video, video.videoWidth, video.videoHeight), delay });
    setMsg(`Découpe de la vidéo… ${i + 1}/${count}`);
  }
  setMsg('');
  return frames;
}

// Cadre une image source dans l'écran.
function fitFrame(src, fit, bg) {
  const c = makeCanvas(W, H);
  const ctx = c.getContext('2d');
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, W, H);
  const scale = fit === 'contain'
    ? Math.min(W / src.width, H / src.height)
    : Math.max(W / src.width, H / src.height);
  const w = src.width * scale;
  const h = src.height * scale;
  ctx.imageSmoothingQuality = 'high';
  ctx.drawImage(src, (W - w) / 2, (H - h) / 2, w, h);
  return c;
}

function currentFit() {
  return document.querySelector('input[name="fit"]:checked').value;
}

let mediaRev = 0;
function renderMediaFrames() {
  const media = cur().media;
  if (!media || media.kind === 'remote') return;
  media.fit = currentFit();
  media.frames = media.source.map((f) => fitFrame(f.canvas, media.fit, cur().bg));
  media.delays = media.source.map((f) => f.delay);
  media.dirty = true;
  media.rev = ++mediaRev;
  player.reset();
}

// Format HCF1 attendu par la barrette :
// "HCF1", largeur, hauteur, nombre d'images, réservé (uint16 LE),
// puis une durée par image (uint16 LE, ms), puis les images en RGB565 big-endian.
const BAYER = [0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5];

function encodeHcf(frames, delays) {
  const n = frames.length;
  const header = 12 + n * 2;
  const out = new Uint8Array(header + n * W * H * 2);
  const dv = new DataView(out.buffer);
  out.set([72, 67, 70, 49], 0); // "HCF1"
  dv.setUint16(4, W, true);
  dv.setUint16(6, H, true);
  dv.setUint16(8, n, true);
  dv.setUint16(10, 0, true);
  delays.forEach((d, i) => dv.setUint16(12 + i * 2, Math.min(65535, Math.max(20, Math.round(d))), true));

  let o = header;
  for (const frame of frames) {
    const px = frame.getContext('2d').getImageData(0, 0, W, H).data;
    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        const i = (y * W + x) * 4;
        // Tramage ordonné : évite les aplats en escalier du 16 bits.
        const d = (BAYER[(y & 3) * 4 + (x & 3)] + 0.5) / 16;
        const r = Math.min(31, Math.floor((px[i] * 31) / 255 + d));
        const g = Math.min(63, Math.floor((px[i + 1] * 63) / 255 + d));
        const b = Math.min(31, Math.floor((px[i + 2] * 31) / 255 + d));
        const v = (r << 11) | (g << 5) | b;
        out[o++] = v >> 8;
        out[o++] = v & 255;
      }
    }
  }
  return out;
}

// Relit le média actuellement sur la barrette pour l'afficher dans l'aperçu.
function decodeHcf(buffer) {
  const dv = new DataView(buffer);
  const n = dv.getUint16(8, true);
  const delays = [];
  for (let i = 0; i < n; i++) delays.push(dv.getUint16(12 + i * 2, true));
  const bytes = new Uint8Array(buffer);
  let o = 12 + n * 2;
  const frames = [];
  for (let f = 0; f < n; f++) {
    const c = makeCanvas(W, H);
    const ctx = c.getContext('2d');
    const img = ctx.createImageData(W, H);
    for (let p = 0; p < W * H; p++) {
      const v = (bytes[o++] << 8) | bytes[o++];
      img.data[p * 4] = ((v >> 11) & 31) * 255 / 31;
      img.data[p * 4 + 1] = ((v >> 5) & 63) * 255 / 63;
      img.data[p * 4 + 2] = (v & 31) * 255 / 31;
      img.data[p * 4 + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
    frames.push(c);
  }
  return { frames, delays };
}

// ---------- aperçu ----------

const canvas = $('preview');
const screenCtx = canvas.getContext('2d');
const player = new Player(canvas);
const prevCanvas = makeCanvas(W, H);
const nextCanvas = makeCanvas(W, H);
const nextCtx = nextCanvas.getContext('2d');
let trans = null;
let lastTick = performance.now();

function startTransition() {
  if (settings.transition === 'none') return;
  prevCanvas.getContext('2d').drawImage(canvas, 0, 0, W, H);
  trans = {
    at: performance.now(),
    kind: settings.transition === 'random' ? TRANSITION_LIST[Math.floor(Math.random() * 8)] : settings.transition,
  };
}

function tick(now) {
  const dt = Math.min(100, Math.max(0, now - lastTick));
  lastTick = now;
  if (trans && now - trans.at < TRANS_MS) {
    // La nouvelle apparence est dessinée à part, puis mélangée à l'image d'avant.
    player.ctx = nextCtx;
    player.draw(cur(), dt, now);
    player.ctx = screenCtx;
    applyTransition(screenCtx, trans.kind, prevCanvas, nextCanvas, Math.max(0, now - trans.at) / TRANS_MS);
  } else {
    trans = null;
    player.draw(cur(), dt, now);
  }
  requestAnimationFrame(tick);
}

// ---------- formulaire ----------

function setMsg(text, isError = false) {
  $('sendMsg').textContent = text;
  $('sendMsg').classList.toggle('error', isError);
}

function setRadio(name, value) {
  document.querySelectorAll(`input[name="${name}"]`).forEach((el) => { el.checked = el.value === String(value); });
}

const COLORS = [['#ffffff', 'Blanc'], ['#000000', 'Noir'], ['#e5192a', 'Rouge'], ['#ff7a1a', 'Orange'], ['#ffd84a', 'Jaune'],
  ['#1faa59', 'Vert'], ['#1e6bff', 'Bleu'], ['#8b3dff', 'Violet'], ['#ff5c9a', 'Rose']];

// Pastilles de couleur, plus une pour choisir la sienne.
function buildColors(id, get, set) {
  const box = $(id);
  const custom = Object.assign(document.createElement('input'), { type: 'color', ariaLabel: 'Autre couleur', title: 'Autre couleur' });
  const buttons = COLORS.map(([value, name]) => {
    const b = Object.assign(document.createElement('button'), { type: 'button', className: 'swatch', ariaLabel: name, title: name });
    b.style.background = value;
    b.addEventListener('click', () => { set(value); refresh(); });
    box.append(b);
    return [b, value];
  });
  custom.addEventListener('input', () => { set(custom.value); refresh(); });
  box.append(custom);
  function refresh() {
    let found = false;
    for (const [b, value] of buttons) {
      const on = value === get();
      found = found || on;
      b.setAttribute('aria-pressed', String(on));
    }
    custom.value = get();
    custom.classList.toggle('on', !found);
  }
  return refresh;
}

function buildChips(id, name, label, options, set) {
  const box = $(id);
  box.setAttribute('role', 'radiogroup');
  box.setAttribute('aria-label', label);
  for (const [value, text] of options) {
    const l = document.createElement('label');
    const input = Object.assign(document.createElement('input'), { type: 'radio', name, value });
    input.addEventListener('change', () => set(value));
    l.append(input, Object.assign(document.createElement('span'), { textContent: text }));
    box.append(l);
  }
}

const EFFECTS = [['none', 'Aucun'], ['rainbow', 'Arc-en-ciel'], ['wave', 'Vague'], ['bounce', 'Rebond'], ['blink', 'Clignote'], ['typewriter', 'Machine à écrire'], ['outline', 'Contour']];
const FXS = [['none', 'Aucune'], ['snow', 'Neige'], ['stars', 'Étoiles'], ['confetti', 'Confettis'], ['hearts', 'Cœurs'], ['bubbles', 'Bulles'], ['matrix', 'Matrix'], ['aurora', 'Aurore']];
const FRAMES = [['none', 'Aucun'], ['neon', 'Néon'], ['rainbow', 'Arc-en-ciel'], ['gold', 'Doré'], ['hearts', 'Cœurs'], ['lights', 'Guirlande'], ['xmas', 'Noël'], ['pixel', 'Pixels'], ['film', 'Pellicule']];

let refreshTextColor = () => {};
let refreshBackColor = () => {};

function fillForm() {
  const sl = cur();
  const t = sl.text;
  setRadio('kind', sl.kind === 'text' && !t.show ? 'none' : sl.kind);
  $('textContent').value = t.content;
  $('clockSeconds').checked = sl.clock.seconds;
  $('clockDate').checked = sl.clock.date;
  $('cdTarget').value = toLocalInput(sl.countdown.target);
  $('cdLabel').value = sl.countdown.label;
  $('cdDone').value = sl.countdown.done;
  $('cdSeconds').checked = sl.countdown.seconds;
  setRadio('size', t.size);
  // La vitesse la plus proche parmi celles proposées (« Fixe » seulement si elle l'est vraiment).
  setRadio('speed', t.speed === 0 ? 0 : [40, 70, 130].reduce((a, b) => (Math.abs(b - t.speed) < Math.abs(a - t.speed) ? b : a)));
  setRadio('effect', t.effect);
  setRadio('pos', t.position);
  setRadio('fx', sl.fx);
  setRadio('frame', sl.frame);
  setRadio('fit', (sl.media && sl.media.fit) || 'cover');
  $('brightness').value = settings.brightness;
  $('brightnessOut').textContent = `${settings.brightness} %`;
  $('transition').value = settings.transition;
  $('batteryShow').value = settings.battery;
  $('flip').checked = settings.flip;
  $('saver').checked = !settings.stayOnline;
  for (const key of ['autoSwitch', 'autoOff']) {
    // Une valeur choisie ailleurs reste visible, même absente de la liste.
    const v = String(settings[key]);
    if (![...$(key).options].some((o) => o.value === v)) $(key).add(new Option(key === 'autoOff' ? `Après ${v} min` : `Toutes les ${v} s`, v));
    $(key).value = v;
  }
  refreshTextColor();
  refreshBackColor();
  updateKind();
  updateMediaUi();
}

function updateKind() {
  const sl = cur();
  const shown = sl.kind !== 'text' || sl.text.show;
  $('textContent').hidden = sl.kind !== 'text' || !shown;
  $('clockRow').hidden = sl.kind !== 'clock';
  $('cdRow').hidden = sl.kind !== 'countdown';
  $('styleRow').hidden = !shown;
}

function updateMediaUi() {
  const m = cur().media;
  $('clearMedia').hidden = !m;
  $('fileLabel').textContent = m ? 'Changer de fichier' : 'Photo, GIF ou vidéo';
  $('fitRow').hidden = !m || m.kind === 'remote';
  $('videoRow').hidden = !m || m.kind !== 'video';
  if (m && m.kind === 'video') {
    $('vStart').max = Math.max(0, m.video.duration - 1).toFixed(1);
    $('vStart').value = m.start;
    $('vLen').value = m.length;
    $('vStartOut').textContent = `${Number(m.start).toFixed(1)} s`;
    $('vLenOut').textContent = `${m.length} s`;
  }
  const used = framesUsed();
  const n = m && m.frames ? m.frames.length : 0;
  $('mediaInfo').textContent = [
    m ? { image: 'Photo', gif: 'GIF', video: 'Vidéo', remote: 'Déjà sur la barrette' }[m.kind] + (n > 1 ? `, ${n} images` : '') : '',
    used > MAX_FRAMES / 2 ? `mémoire de la barrette : ${used}/${MAX_FRAMES} images` : '',
  ].filter(Boolean).join(' · ');
}

// Vignettes : une par apparence, telles qu'à l'écran, puis « + ».
let thumbs = [];
function renderSlides() {
  const bar = $('slideTabs');
  bar.textContent = '';
  thumbs = slides.map((_, i) => {
    const b = Object.assign(document.createElement('button'), { type: 'button', className: 'thumb', ariaLabel: `Apparence ${i + 1}` });
    b.setAttribute('aria-pressed', String(i === current));
    const c = makeCanvas(W, H);
    b.append(c);
    b.addEventListener('click', () => selectSlide(i));
    bar.append(b);
    return new Player(c);
  });
  if (slides.length < MAX_SLIDES) {
    const add = Object.assign(document.createElement('button'), { type: 'button', id: 'addSlide', className: 'thumb add', textContent: '+', ariaLabel: 'Ajouter une apparence' });
    add.addEventListener('click', openAdder);
    bar.append(add);
  }
  $('moveLeft').hidden = $('moveRight').hidden = $('removeSlide').hidden = slides.length < 2;
  $('moveLeft').disabled = current === 0;
  $('moveRight').disabled = current === slides.length - 1;
  $('duplicate').hidden = slides.length >= MAX_SLIDES;
  drawThumbs();
}
function drawThumbs() {
  thumbs.forEach((p, i) => slides[i] && p.draw(slides[i], 0, 1200, true));
}

function selectSlide(i) {
  if (i !== current) startTransition();
  current = clamp(i, 0, slides.length - 1);
  player.reset();
  renderSlides();
  fillForm();
  $('slideTabs').children[current]?.scrollIntoView({ block: 'nearest', inline: 'nearest' });
}

function showPanel(name) {
  for (const p of ['text', 'back', 'clip']) {
    $(`panel-${p}`).hidden = p !== name;
    $(`tab-${p}`).setAttribute('aria-selected', String(p === name));
    $(`tab-${p}`).tabIndex = p === name ? 0 : -1;
  }
}

function setKind(sl, kind) {
  sl.text.show = kind !== 'none';
  sl.kind = kind === 'none' ? 'text' : kind;
  // L'heure et le décompte se lisent mieux fixes et en grand.
  if (kind === 'clock') Object.assign(sl.text, { speed: 0, size: 4 });
  if (kind === 'countdown') {
    Object.assign(sl.text, { speed: 0, size: 3 });
    if (!sl.countdown.target) Object.assign(sl.countdown, { target: nextDate(11, 25), label: 'Noël dans', done: 'Joyeux Noël !' });
  }
}

async function loadMedia(file) {
  const slide = cur();
  const max = MAX_FRAMES - framesUsed(current);
  if (max < 1) {
    setMsg('Plus de place : retire une animation d’une autre apparence.', true);
    return;
  }
  setMsg('Lecture du fichier…');
  try {
    let media;
    if (file.type === 'image/gif') {
      media = { kind: 'gif', name: file.name, source: await loadGif(file, max) };
    } else if (file.type.startsWith('image/')) {
      media = { kind: 'image', name: file.name, source: await loadImage(file) };
    } else if (file.type.startsWith('video/')) {
      const video = await openVideo(file);
      media = { kind: 'video', name: file.name, video, start: 0, length: clamp(Math.floor(video.duration * 2) / 2 || 1, 1, 3), source: [] };
      await reextractVideo(slide, media);
    } else {
      throw new Error('Ce n’est ni une photo, ni un GIF, ni une vidéo.');
    }
    slide.media = media;
    if (slide === cur()) renderMediaFrames();
    // Une photo se suffit : le texte d'exemple ne la recouvre pas.
    if (slide.kind === 'text' && ['', 'ask me about my hair clip'].includes(slide.text.content)) slide.text.show = false;
    setMsg('');
  } catch (err) {
    setMsg(err.message && !/decode|source/i.test(err.message) ? err.message : 'Ce fichier ne s’ouvre pas dans ce navigateur. Essaie en JPG, PNG, GIF ou MP4.', true);
  }
  fillForm();
}

async function reextractVideo(slide, m = slide.media) {
  const max = Math.max(1, MAX_FRAMES - framesUsed(slides.indexOf(slide)));
  m.source = await extractVideo(m.video, m.start, Math.min(m.length, Math.max(0.5, m.video.duration - m.start)), max);
}

function bindForm() {
  const on = (id, event, fn) => $(id).addEventListener(event, fn);
  const radios = (name, fn) => document.querySelectorAll(`input[name="${name}"]`).forEach((el) => el.addEventListener('change', () => fn(el.value)));

  ['text', 'back', 'clip'].forEach((p, i, all) => {
    on(`tab-${p}`, 'click', () => showPanel(p));
    on(`tab-${p}`, 'keydown', (e) => {
      const step = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
      if (!step) return;
      const next = all[(i + step + all.length) % all.length];
      showPanel(next);
      $(`tab-${next}`).focus();
    });
  });

  radios('kind', (v) => { setKind(cur(), v); player.reset(); fillForm(); });
  on('textContent', 'input', (e) => { cur().text.content = e.target.value; });
  on('clockSeconds', 'change', (e) => {
    cur().clock.seconds = e.target.checked;
    if (e.target.checked && cur().text.size === 4) { cur().text.size = 3; fillForm(); }
  });
  on('clockDate', 'change', (e) => { cur().clock.date = e.target.checked; });
  on('cdTarget', 'input', (e) => { cur().countdown.target = fromLocalInput(e.target.value); });
  on('cdLabel', 'input', (e) => { cur().countdown.label = e.target.value; });
  on('cdDone', 'input', (e) => { cur().countdown.done = e.target.value; });
  on('cdSeconds', 'change', (e) => { cur().countdown.seconds = e.target.checked; });
  let shiftTimer = null;
  on('cdPreview', 'click', () => {
    // L'aperçu fait comme s'il restait 12 s, joue la fin et la fête, puis revient à l'heure réelle.
    if (!cur().countdown.target) return;
    previewShift = cur().countdown.target - Date.now() / 1000 - 12;
    clearTimeout(shiftTimer);
    shiftTimer = setTimeout(() => (previewShift = 0), 30000);
  });

  refreshTextColor = buildColors('textColors', () => cur().text.color, (v) => { cur().text.color = v; });
  refreshBackColor = buildColors('backColors', () => cur().bg, (v) => {
    cur().bg = v;
    if (cur().media && cur().media.fit === 'contain') renderMediaFrames(); // les bandes autour de l'image
  });
  buildChips('effects', 'effect', 'Effet du texte', EFFECTS, (v) => { cur().text.effect = v; player.reset(); });
  buildChips('fxs', 'fx', 'Fond animé', FXS, (v) => { cur().fx = v; });
  buildChips('frames', 'frame', 'Cadre', FRAMES, (v) => { cur().frame = v; });
  radios('size', (v) => { cur().text.size = Number(v); });
  radios('speed', (v) => { cur().text.speed = Number(v); player.reset(); });
  radios('pos', (v) => { cur().text.position = v; });
  radios('fit', renderMediaFrames);

  const pick = async (e) => {
    const file = e.target.files[0];
    e.target.value = '';
    if (file) await loadMedia(file);
  };
  on('file', 'change', pick);
  on('addFile', 'change', async (e) => {
    if (!e.target.files[0]) return;
    $('adder').close();
    addSlide(newSlide(), 'back');
    await pick(e);
  });
  on('clearMedia', 'click', () => { cur().media = null; player.reset(); updateMediaUi(); });
  // Un fichier déposé sur la page, depuis un ordinateur.
  document.addEventListener('dragover', (e) => e.preventDefault());
  document.addEventListener('drop', (e) => {
    e.preventDefault();
    const file = e.dataTransfer.files[0];
    if (!file) return;
    showPanel('back');
    loadMedia(file);
  });

  let videoTimer = null;
  const onVideoRange = () => {
    const slide = cur();
    if (!slide.media || slide.media.kind !== 'video') return;
    slide.media.start = Number($('vStart').value);
    slide.media.length = Number($('vLen').value);
    $('vStartOut').textContent = `${slide.media.start.toFixed(1)} s`;
    $('vLenOut').textContent = `${slide.media.length} s`;
    clearTimeout(videoTimer);
    videoTimer = setTimeout(async () => {
      await reextractVideo(slide).catch((err) => setMsg(err.message, true));
      if (slide === cur()) {
        renderMediaFrames();
        updateMediaUi();
      }
    }, 350);
  };
  on('vStart', 'input', onVideoRange);
  on('vLen', 'input', onVideoRange);

  on('brightness', 'input', (e) => {
    settings.brightness = Number(e.target.value);
    $('brightnessOut').textContent = `${settings.brightness} %`;
  });
  on('autoSwitch', 'change', (e) => { settings.autoSwitch = Number(e.target.value); });
  on('autoOff', 'change', (e) => { settings.autoOff = Number(e.target.value); });
  on('batteryShow', 'change', (e) => { settings.battery = e.target.value; });
  on('flip', 'change', (e) => { settings.flip = e.target.checked; });
  on('saver', 'change', (e) => { settings.stayOnline = !e.target.checked; });
  on('transition', 'change', (e) => {
    settings.transition = e.target.value;
    startTransition(); // la montre aussitôt, même avec une seule apparence
    if (slides.length > 1) {
      current = (current + 1) % slides.length;
      player.reset();
      renderSlides();
      fillForm();
    }
  });

  on('moveLeft', 'click', () => moveSlide(-1));
  on('moveRight', 'click', () => moveSlide(1));
  on('duplicate', 'click', () => {
    const { media, ...rest } = cur();
    slides.splice(current + 1, 0, { ...structuredClone(rest), media });
    selectSlide(current + 1);
  });
  on('removeSlide', 'click', () => {
    const [gone] = slides.splice(current, 1);
    const at = current;
    current = -1;
    selectSlide(Math.min(at, slides.length - 1));
    offerUndo('Apparence supprimée.', () => { slides.splice(at, 0, gone); selectSlide(at); });
  });
  document.querySelectorAll('[data-add]').forEach((b) => b.addEventListener('click', () => {
    const sl = newSlide();
    setKind(sl, b.dataset.add);
    $('adder').close();
    addSlide(sl, 'text');
    if (sl.kind === 'text') $('textContent').focus();
  }));
  $('adder').addEventListener('click', (e) => { if (e.target === $('adder')) $('adder').close(); });

  on('send', 'click', send);
  on('forget', 'click', () => {
    if (!confirm('Oublier cette barrette sur cet appareil ? Il faudra la relier de nouveau.')) return;
    storage('del');
    sentState = snapshot(); // rien à retenir
    location.reload();
  });
  on('share', 'click', async () => {
    const url = `${location.origin}/#pair=${device.id}-${device.token}`;
    try {
      if (navigator.share) await navigator.share({ title: 'Ma barrette Hairclip', url });
      else {
        await navigator.clipboard.writeText(url);
        setMsg('Lien copié. Qui l’ouvre peut modifier ta barrette.');
      }
    } catch { /* partage annulé */ }
  });
  addEventListener('beforeunload', (e) => { if (loaded && snapshot() !== sentState) e.preventDefault(); });
}

function moveSlide(step) {
  const [sl] = slides.splice(current, 1);
  slides.splice(current + step, 0, sl);
  current += step;
  renderSlides();
}

function offerUndo(text, undo) {
  setMsg(`${text} `);
  const b = Object.assign(document.createElement('button'), { type: 'button', className: 'link', textContent: 'Annuler' });
  b.addEventListener('click', () => { undo(); setMsg(''); });
  $('sendMsg').append(b);
}

// ---------- ajout et modèles ----------

// Prochaine occurrence d'une date (mois 0-11, jour), à minuit heure locale, en secondes UTC.
function nextDate(month, day) {
  const now = new Date();
  let d = new Date(now.getFullYear(), month, day);
  if (d <= now) d = new Date(now.getFullYear() + 1, month, day);
  return Math.round(d.getTime() / 1000);
}

const nextYear = new Date().getFullYear() + 1;
const TEMPLATES = [
  ['Noël approche', { kind: 'countdown', bg: '#9e1620', fx: 'snow', frame: 'xmas', countdown: { target: nextDate(11, 25), label: 'Noël dans', done: 'Joyeux Noël ! 🎄' }, text: { size: 2, speed: 0, effect: 'outline' } }],
  ['Nouvel an', { kind: 'countdown', bg: '#12101c', fx: 'stars', frame: 'gold', countdown: { target: nextDate(0, 1), label: `${nextYear} dans`, done: `Bonne année ${nextYear} ! 🎉`, seconds: true }, text: { color: '#ffd84a', size: 2, speed: 0 } }],
  ['Joyeux Noël', { bg: '#0b5d36', fx: 'snow', frame: 'lights', text: { content: 'Joyeux Noël 🎁', color: '#ffd84a', speed: 0, effect: 'wave' } }],
  ['Anniversaire', { bg: '#22103a', fx: 'confetti', frame: 'rainbow', text: { content: 'Joyeux anniversaire ! 🎂', speed: 70, effect: 'rainbow' } }],
  ['Cœurs', { bg: '#2a0b16', fx: 'hearts', frame: 'hearts', text: { content: 'love', size: 4, speed: 0 } }],
  ['Grande heure', { kind: 'clock', text: { size: 4, speed: 0 } }],
  ['Heure et date', { kind: 'clock', fx: 'aurora', clock: { date: true }, text: { size: 4, speed: 0 } }],
  ['Mon prénom', { bg: '#ff5c28', frame: 'pixel', text: { content: 'Salut, moi c’est Lou 👋', speed: 70 } }],
  ['Matrix', { fx: 'matrix', text: { content: 'wake up…', size: 3, speed: 0, effect: 'typewriter' } }],
  ['Ask me', { fx: 'stars', frame: 'film', text: { content: 'ask me about my hair clip', size: 3, speed: 70 } }],
];

function templateSlide(part) {
  const base = newSlide();
  return {
    ...base,
    ...part,
    clock: { ...base.clock, ...part.clock },
    countdown: { ...base.countdown, ...part.countdown },
    text: { ...base.text, ...part.text },
  };
}

function openAdder() {
  const grid = $('tplGrid');
  if (!grid.childElementCount) {
    for (const [name, part] of TEMPLATES) {
      const b = Object.assign(document.createElement('button'), { type: 'button', className: 'tpl' });
      const c = makeCanvas(W, H);
      b.append(c, Object.assign(document.createElement('span'), { textContent: name }));
      new Player(c).draw(templateSlide(part), 0, 1200, true);
      b.addEventListener('click', () => { $('adder').close(); addSlide(templateSlide(part), 'text'); });
      grid.append(b);
    }
  }
  $('adder').showModal();
}

function addSlide(slide, panel) {
  // Une apparence restée vide, ou le texte d'exemple d'une barrette neuve, est remplacée.
  const c = cur();
  const blank = !c.media && c.kind === 'text' && c.fx === 'none' && (!c.text.content || (slides.length === 1 && c.text.content === 'ask me about my hair clip'));
  if (blank) slides[current] = slide;
  else slides.push(slide);
  selectSlide(blank ? current : slides.length - 1);
  showPanel(panel);
}

// ---------- envoi ----------

let loaded = false; // l'état de la barrette a été lu
let sentState = ''; // ce que contient la barrette, pour savoir s'il reste quelque chose à envoyer
let loadedVersion = null;
let sending = false;

const snapshot = () => JSON.stringify([settings, slides.map(({ media, ...sl }) => [sl, media ? (media.dirty || !media.hash ? media.rev : media.hash) : null])]);

function updateSendState() {
  if (sending) return;
  const dirty = snapshot() !== sentState;
  $('send').disabled = !loaded || !dirty;
  $('send').textContent = !loaded ? 'Lecture de la barrette…' : dirty ? 'Envoyer à la barrette' : 'La barrette est à jour';
  drawThumbs();
}

function buildScene() {
  const modern = clipVersion() >= MODERN;
  const text = modern ? cleanText : toAscii;
  let bytes = 0;
  const scene = {
    ...settings,
    tz: posixTz(),
    now: Math.floor(Date.now() / 1000), // l'heure du téléphone, pour une barrette sans internet
    slides: slides.map((sl) => {
      const emoji = {};
      if (modern) {
        for (const key of slidePictures(sl)) {
          emoji[key] = pictureData(picture(key, sl.text.size, sl.text.color));
          bytes += emoji[key].length;
        }
      }
      return {
        bg: sl.bg, kind: sl.kind, frame: sl.frame, fx: sl.fx, clock: sl.clock, emoji,
        countdown: { ...sl.countdown, label: text(sl.countdown.label), done: text(sl.countdown.done) },
        text: { ...sl.text, content: text(sl.text.content) },
        media: sl.media ? { hash: sl.media.hash } : null,
      };
    }),
  };
  if (bytes > 100000) throw new Error('Trop d’emojis différents en grande taille : réduis le texte, ou enlèves-en quelques-uns.');
  return scene;
}

async function send() {
  sending = true;
  $('send').disabled = true;
  $('send').textContent = 'Envoi…';
  $('progress').hidden = true;
  try {
    if (framesUsed() > MAX_FRAMES) throw new Error(`Trop d’images au total (${framesUsed()}/${MAX_FRAMES}) : raccourcis une vidéo ou retire une animation.`);
    const media = [...new Set(slides.map((sl) => sl.media).filter((m) => m && (m.dirty || !m.hash)))];
    for (let i = 0; i < media.length; i++) {
      const label = media.length > 1 ? ` ${i + 1}/${media.length}` : '';
      setMsg(`Préparation de l’image${label}…`);
      await new Promise((r) => setTimeout(r, 30)); // laisse le message s'afficher
      const bytes = encodeHcf(media[i].frames, media[i].delays);
      $('progress').hidden = false;
      setMsg(`Envoi de l’image${label} (${(bytes.length / 1e6).toFixed(1).replace('.', ',')} Mo)…`);
      const res = await uploadAsset(bytes, showProgress);
      media[i].hash = res.hash;
      media[i].dirty = false;
    }
    setMsg('Envoi…');
    const state = snapshot();
    const status = await api('PUT', 'scene', buildScene());
    sentState = state;
    loadedVersion = status.version;
    showStatus(status);
    await waitForSync(status.version);
  } catch (err) {
    setMsg(err instanceof TypeError ? 'Barrette ou réseau injoignable. Vérifie ta connexion, puis réessaie.' : err.message || 'Échec de l’envoi.', true);
  } finally {
    sending = false;
    $('progress').hidden = true;
    showProgress(0);
    updateSendState();
  }
}

function showProgress(p) {
  $('progressBar').style.transform = `scaleX(${p})`;
}

async function waitForSync(version) {
  if (!LOCAL && !usb) {
    for (let i = 0; i < 40; i++) {
      const st = await api('GET', 'status');
      showStatus(st);
      if (st.syncedVersion >= version) break;
      if (!st.online) return setMsg('Enregistré. La barrette l’affichera dès qu’elle sera connectée.');
      if (i === 39) return setMsg('Enregistré, mais la barrette tarde à répondre. Vérifie son Wi-Fi.');
      setMsg('La barrette télécharge…');
      await new Promise((r) => setTimeout(r, 1500));
    }
  }
  $('syncNote').hidden = true;
  setMsg('C’est affiché sur ta barrette.');
}

// Fuseau du téléphone au format POSIX, pour que la barrette affiche la même heure.
function posixTz() {
  const y = new Date().getFullYear();
  const jan = -new Date(y, 0, 1).getTimezoneOffset();
  const jul = -new Date(y, 6, 1).getTimezoneOffset();
  const fmt = (m) => `${m > 0 ? '-' : '+'}${Math.floor(Math.abs(m) / 60)}${Math.abs(m) % 60 ? `:${pad2(Math.abs(m) % 60)}` : ''}`;
  if (jan === jul) return `LOC${fmt(jan)}`;
  const zone = Intl.DateTimeFormat().resolvedOptions().timeZone || '';
  const rule = zone.startsWith('America/') ? 'M3.2.0,M11.1.0' : zone.startsWith('Australia/') ? 'M10.1.0,M4.1.0/3' : 'M3.5.0,M10.5.0/3';
  const [std, dst] = jan < jul ? [jan, jul] : [jul, jan];
  return `STD${fmt(std)}DST${fmt(dst)},${rule}`;
}

// datetime-local <-> secondes UTC
const toLocalInput = (sec) => {
  if (!sec) return '';
  const d = new Date(sec * 1000);
  return `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())}T${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
};
const fromLocalInput = (v) => (v ? Math.round(new Date(v).getTime() / 1000) : 0);

// ---------- Wi-Fi de la barrette (mode direct) ----------

function renderWifi(w) {
  const name = w.ssid ? `« ${w.ssid} »` : '';
  const text = {
    connected: `Connectée à ${name}${w.server ? (w.pending ? ', envoi de tes apparences au site…' : ', le site est à jour.') : '.'}`,
    connecting: `Connexion à ${name}…`,
    failed: `Impossible de se connecter à ${name}. Vérifie le mot de passe, ou que le réseau est à portée.`,
    absent: 'Aucun des réseaux enregistrés n’est à portée.',
    off: 'Aucun réseau. Avec un Wi-Fi, tu la modifies de partout.',
  }[w.state] || '';
  $('wifiState').textContent = text;
  $('wifiState').classList.toggle('bad', w.state === 'failed');

  const list = $('wifiSaved');
  list.textContent = '';
  for (const ssid of w.saved || []) {
    const li = document.createElement('li');
    const label = document.createElement('span');
    label.textContent = ssid;
    li.appendChild(label);
    if (w.state === 'connected' && w.ssid === ssid) {
      const tag = document.createElement('span');
      tag.className = 'tag';
      tag.textContent = 'connectée';
      li.appendChild(tag);
    }
    const forget = document.createElement('button');
    forget.type = 'button';
    forget.textContent = 'Oublier';
    forget.addEventListener('click', async () => {
      if (!confirm(`Oublier « ${ssid} » ?`)) return;
      renderWifi((await api('POST', 'wifi/forget', { ssid })).wifi);
    });
    li.appendChild(forget);
    list.appendChild(li);
  }
}

async function scanWifi() {
  const button = $('wifiScan');
  button.disabled = true;
  button.textContent = 'Recherche des réseaux…';
  try {
    let res;
    try {
      res = await api('GET', 'wifi/scan');
    } catch {
      // La recherche peut couper le Wi-Fi de la barrette une seconde : on réessaie une fois.
      await new Promise((r) => setTimeout(r, 2500));
      res = await api('GET', 'wifi/scan');
    }
    const select = $('wifiSsid');
    select.textContent = '';
    res.networks.sort((a, b) => b.rssi - a.rssi).forEach((n) => {
      const o = document.createElement('option');
      o.value = n.ssid;
      o.textContent = n.secure ? n.ssid : `${n.ssid} (ouvert)`;
      select.appendChild(o);
    });
    if (!res.networks.length) {
      const o = document.createElement('option');
      o.value = '';
      o.textContent = 'Aucun réseau trouvé';
      select.appendChild(o);
    }
    $('wifiForm').hidden = false;
    $('wifiPass').value = '';
  } catch {
    $('wifiState').textContent = 'Recherche impossible pour l’instant, réessaie dans quelques secondes.';
  } finally {
    button.disabled = false;
    button.textContent = 'Ajouter un réseau';
  }
}

async function connectWifi() {
  const ssid = $('wifiManual').value.trim() || $('wifiSsid').value;
  if (!ssid) return;
  const button = $('wifiSave');
  button.disabled = true;
  try {
    renderWifi((await api('POST', 'wifi', { ssid, password: $('wifiPass').value })).wifi);
    $('wifiForm').hidden = true;
    $('wifiManual').value = '';
    $('wifiPass').value = '';
    $('onboarding').hidden = true;
    // La barrette essaie pendant ~10 s ; son Wi-Fi peut décrocher pendant ce temps.
    for (let i = 0; i < 20; i++) {
      await new Promise((r) => setTimeout(r, 2000));
      let w;
      try {
        w = (await api('GET', 'wifi')).wifi;
      } catch {
        continue;
      }
      renderWifi(w);
      if (w.state !== 'connecting') break;
    }
  } catch (err) {
    $('wifiState').textContent = err.message;
  } finally {
    button.disabled = false;
  }
}

function bindWifi() {
  $('wifiScan').addEventListener('click', scanWifi);
  $('wifiSave').addEventListener('click', connectWifi);
  $('obYes').addEventListener('click', () => {
    $('onboarding').hidden = true;
    showPanel('clip');
    $('wifiBox').scrollIntoView({ behavior: 'smooth' });
    scanWifi();
  });
  $('obLater').addEventListener('click', async () => {
    $('onboarding').hidden = true;
    try { await api('POST', 'wifi/skip', {}); } catch { /* sera redemandé la prochaine fois */ }
  });
}

// ---------- statut ----------

// Pourcentage d'une LiPo selon sa tension (même courbe que le firmware).
function batteryPercentFor(mv) {
  const MV = [3300, 3500, 3600, 3650, 3700, 3750, 3800, 3900, 4000, 4100, 4200];
  const PC = [0, 2, 6, 12, 22, 35, 45, 62, 78, 90, 100];
  if (mv <= MV[0]) return 0;
  for (let i = 1; i < MV.length; i++) if (mv <= MV[i]) return Math.round(PC[i - 1] + ((PC[i] - PC[i - 1]) * (mv - MV[i - 1])) / (MV[i] - MV[i - 1]));
  return 100;
}

function showBattery(st) {
  const box = $('battery');
  if (!st.charging && !st.battery) {
    box.hidden = true;
    return;
  }
  const pct = st.charging ? null : st.batteryPct ?? batteryPercentFor(st.battery);
  box.hidden = false;
  box.classList.toggle('charging', Boolean(st.charging));
  box.classList.toggle('low', pct !== null && pct <= 20);
  box.classList.toggle('mid', pct !== null && pct > 20 && pct <= 40);
  box.style.setProperty('--fill', String(Math.max(0.06, (pct ?? 100) / 100)));
  $('batteryText').textContent = st.charging ? 'en charge' : `${pct} %`;
  box.title = st.charging ? 'Branchée en USB' : `Batterie ${pct} % (${(st.battery / 1000).toFixed(2)} V)`;
}

function ago(ts) {
  if (!ts) return 'jamais vue';
  const s = Math.round((Date.now() - ts) / 1000);
  if (s < 90) return `${s} s`;
  if (s < 5400) return `${Math.round(s / 60)} min`;
  if (s < 172800) return `${Math.round(s / 3600)} h`;
  return `${Math.round(s / 86400)} j`;
}

function showStatus(st) {
  const first = !lastStatus;
  lastStatus = st;
  if (Array.isArray(st.log)) {
    const src = st.ble ? 'par Bluetooth' : st.usb ? 'par USB' : st.local ? 'en Wi-Fi direct' : st.logAt ? `reçu par le serveur il y a ${ago(st.logAt)}` : 'serveur';
    deviceLog = { lines: st.log, source: src };
  } else if (!st.usb && !st.local) {
    deviceLog = { lines: [], source: `Le firmware ${st.fw || 'de la barrette'} n’envoie pas encore de journal (v0.9.1 ou plus).` };
  }
  if (first) logLine(`État reçu : ${st.usb ? 'USB' : st.local ? 'Wi-Fi direct' : 'serveur'}, firmware ${st.fw || '?'}, ${st.online ? 'en ligne' : `vue il y a ${ago(st.lastSeen)}`}`);
  renderJournal();
  $('status').hidden = false;
  $('statusDot').classList.toggle('on', st.online);
  $('statusText').textContent = st.ble ? 'en Bluetooth' : st.usb ? 'en USB' : st.local ? 'en direct' : st.online ? 'en ligne' : `hors ligne · ${ago(st.lastSeen)}`;
  showBattery(st);
  showVersion(st);
}

// ---------- mise à jour de la barrette ----------
//
// Chaque version est déposée par la CI sur la branche « firmware » du dépôt GitHub : la page la lit là,
// et une barrette connectée en Wi-Fi va elle-même l'y chercher.

const FIRMWARE_URL = 'https://raw.githubusercontent.com/SyanCode/HairclipSystem/firmware';
let latest = null; // { version, size, sha256 }
let updating = false;

function showVersion(st) {
  const old = latest && st.fw && versionNumber(st.fw) < versionNumber(latest.version);
  $('fwLine').textContent = st.fw ? `Version ${st.fw}${latest ? (old ? `, la ${latest.version} est disponible` : ', à jour') : ''}` : '';
  if (updating) return;
  $('updateNote').hidden = !old;
  if (!old) return;
  $('updateText').textContent = st.ota
    ? `Une nouvelle version est prête pour ta barrette (${latest.version}).`
    : `La version ${latest.version} apporte les accents, les emojis et les mises à jour sans fil. À installer une fois par câble, depuis un ordinateur.`;
  $('updateBtn').textContent = st.ota ? 'Mettre à jour' : 'Voir comment faire';
  $('updateBtn').disabled = Boolean(st.ota) && !usb && !st.online;
}

async function checkLatest() {
  if (LOCAL) return; // pas d'internet sur le Wi-Fi de la barrette
  try {
    const res = await fetch(`${FIRMWARE_URL}/latest.json`, { cache: 'no-cache' });
    if (res.ok) latest = await res.json();
    if (lastStatus) showVersion(lastStatus);
  } catch { /* GitHub injoignable : on n'affiche rien */ }
}

async function updateClip() {
  if (!lastStatus.ota) {
    location.href = '/installer';
    return;
  }
  updating = true;
  $('updateBtn').disabled = true;
  const say = (t) => { $('updateText').textContent = t; };
  try {
    if (usb) {
      say('Téléchargement…');
      const res = await fetch(`${FIRMWARE_URL}/app-${latest.version}.bin`);
      if (!res.ok) throw new Error('Téléchargement impossible, réessaie plus tard.');
      const bytes = new Uint8Array(await res.arrayBuffer());
      if (await sha256Hex(bytes) !== latest.sha256) throw new Error('Fichier abîmé pendant le téléchargement, réessaie.');
      await usb.putFirmware(bytes, latest.sha256, (p) => say(`Installation : ${Math.round(p * 100)} %. Laisse la barrette allumée.`));
      say('Installée ! La barrette redémarre : relie-la de nouveau.');
    } else {
      await api('POST', 'update', { v: latest.version, size: latest.size, sha256: latest.sha256 });
      say('La barrette installe la mise à jour, compte une à deux minutes. Laisse-la allumée.');
      const until = Date.now() + 5 * 60 * 1000;
      for (;;) {
        await new Promise((r) => setTimeout(r, 4000));
        const st = await api('GET', 'status').catch(() => null);
        if (st) showStatus(st);
        if (st && st.fw === latest.version) break;
        const failure = st && (st.log || []).slice(-6).find((l) => l.includes('Échec de la mise à jour'));
        if (failure) throw new Error(failure.replace(/^[\d:]+ /, ''));
        if (Date.now() > until) throw new Error('Pas de nouvelles de la barrette. Rien n’est perdu : elle garde l’ancienne version si l’installation échoue.');
      }
      say(`Ta barrette est en ${latest.version}.`);
    }
    $('updateBtn').hidden = true;
  } catch (err) {
    say(err.message);
    $('updateBtn').textContent = 'Réessayer';
    $('updateBtn').disabled = false;
  } finally {
    updating = false;
  }
}

async function refreshStatus() {
  if (sending || updating) return;
  try {
    const st = await api('GET', 'status');
    // Changée entre-temps, sur la barrette ou depuis un autre téléphone : on suit, sans écraser un travail en cours.
    const moved = !st.local && !st.usb && loadedVersion !== null && st.version !== loadedVersion;
    if (moved && loaded && snapshot() === sentState) await loadCurrent(st);
    else showStatus(st);
  } catch { /* on réessaiera */ }
}

// ---------- démarrage ----------

async function loadCurrent(known) {
  let st = known;
  try {
    if (!st) st = await api('GET', 'status');
  } catch (err) {
    if (err.status === 401) {
      $('syncNote').hidden = false;
      $('syncNote').textContent = 'Ta barrette n’est encore jamais allée sur internet. Donne-lui un Wi-Fi : relie-la en Bluetooth ou par câble (onglet Barrette), ou maintiens BOOT dessus.';
      deviceLog = { lines: [], source: `Le serveur ne reconnaît pas la barrette ${device.id} : jamais connectée à internet, ou clé recréée par une réinstallation.` };
      renderJournal();
      $('send').textContent = 'Barrette pas encore en ligne';
      return;
    }
    throw err;
  }
  loadedVersion = st.version;
  showStatus(st);
  // À distance, le site ne voit que ce que la barrette lui a envoyé lors de sa dernière connexion.
  const stale = !st.local && !st.usb && !st.online;
  $('syncNote').hidden = !stale;
  $('syncNote').textContent = stale ? 'Barrette hors ligne : tes changements l’attendront.' : '';
  const nearby = st.local || (st.usb && versionNumber(st.fw) >= MODERN);
  $('wifiBox').hidden = !nearby;
  if (nearby && st.wifi) {
    renderWifi(st.wifi);
    $('onboarding').hidden = Boolean(st.wifiAsked);
  }
  if (st.local) {
    $('remoteLink').hidden = $('remoteHint').hidden = false;
    $('remoteLink').href = `${st.server}/#pair=${st.pair}`;
  }
  const s = st.scene || {};
  Object.assign(settings, {
    brightness: s.brightness ?? 80,
    flip: Boolean(s.flip),
    stayOnline: s.stayOnline !== false,
    autoSwitch: s.autoSwitch || 0,
    autoOff: s.autoOff || 0,
    transition: s.transition || 'none',
    battery: s.battery || 'low',
  });
  const readable = (t) => String(t || '').replace(/\u00a0/g, ' ');
  const list = s.slides && s.slides.length ? s.slides : [{}];
  slides = list.map((sl) => {
    const d = newSlide();
    const countdown = { ...d.countdown, ...sl.countdown };
    return {
      bg: sl.bg || d.bg,
      kind: sl.kind || 'text',
      fx: sl.fx || 'none',
      frame: sl.frame || 'none',
      clock: { ...d.clock, ...sl.clock },
      countdown: { ...countdown, label: readable(countdown.label), done: readable(countdown.done) },
      text: { ...d.text, ...sl.text, content: readable(sl.text && sl.text.content) },
      media: null,
    };
  });
  selectSlide(Math.min(current, slides.length - 1));
  // Relit les médias déjà sur la barrette pour les montrer dans l'aperçu.
  const cache = new Map();
  for (let i = 0; i < list.length; i++) {
    const hash = list[i].media && list[i].media.hash;
    if (!hash) continue;
    if (!cache.has(hash)) {
      setMsg('Lecture des images de la barrette…');
      cache.set(hash, { kind: 'remote', hash, dirty: false, ...decodeHcf(await api('GET', `asset/${hash}`)) });
    }
    slides[i].media = cache.get(hash);
  }
  if (cache.size) setMsg('');
  player.reset();
  updateMediaUi();
  loaded = true;
  sentState = snapshot();
  updateSendState();
}

// Accueil : la barrette dessinée fait défiler quelques modèles.
function startDemo() {
  const looks = [9, 6, 3, 4].map((i) => templateSlide(TEMPLATES[i][1]));
  const demo = new Player($('demo'));
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) {
    demo.draw(looks[1], 0, 1200, true);
    return;
  }
  let last = performance.now();
  let shown = -1;
  const begun = last;
  requestAnimationFrame(function frame(now) {
    if ($('pair').hidden) return;
    const i = Math.floor(Math.max(0, now - begun) / 6000) % looks.length;
    if (i !== shown) {
      shown = i;
      demo.reset();
      demo.textX = W / 2;
    }
    demo.draw(looks[i], Math.min(100, Math.max(0, now - last)), now);
    last = now;
    requestAnimationFrame(frame);
  });
}

function showPairing() {
  $('pair').hidden = false;
  startDemo();
  $('pairForm').addEventListener('submit', (e) => {
    e.preventDefault();
    const found = parsePairing($('pairCode').value.trim());
    if (!found) {
      $('pairErr').textContent = 'Ce lien n’est pas complet : il doit contenir « #pair= » et le code de la barrette.';
      return;
    }
    storage('set', found);
    location.reload();
  });
}

let editorStarted = false;

const loadFailed = (err) => {
  setMsg(err instanceof TypeError ? 'Connexion impossible. Vérifie ton réseau, puis recharge la page.' : err.message, true);
  if (!loaded) $('send').textContent = 'Barrette injoignable';
};

function startEditor() {
  $('pair').hidden = true;
  $('editor').hidden = false;
  $('share').hidden = LOCAL || !device || !device.token;
  if (editorStarted) {
    // Le lien a changé : on relit la barrette, sauf si des changements attendent d'être envoyés.
    if (!loaded || snapshot() === sentState) loadCurrent().catch(loadFailed);
    else refreshStatus();
    return;
  }
  editorStarted = true;
  $('forget').hidden = LOCAL;
  $('portalNote').hidden = !PORTAL;
  bindWifi();
  bindForm();
  $('updateBtn').addEventListener('click', updateClip);
  selectSlide(0);
  $('send').disabled = true;
  requestAnimationFrame(tick);
  loadCurrent().catch(loadFailed);
  checkLatest();
  setInterval(refreshStatus, 10000);
  setInterval(() => { if (loaded) updateSendState(); }, 400);
}

// Câble ou Bluetooth accepté : ce téléphone devient associé (il retrouvera la barrette à distance).
function rememberPair(st) {
  if (device || !st || !st.pair) return;
  const [id, token] = st.pair.split('-');
  if (!id || !token) return;
  device = { id, token };
  localStorage.setItem('hairclip.device', JSON.stringify(device));
  logLine(`Ce téléphone est maintenant associé à la barrette ${id}`);
}

// Relie la barrette par câble ou Bluetooth. Renvoie un message d'erreur, vide si tout va bien.
async function useLink(link, connect, name) {
  if (usb) return '';
  link.onLog = logLine;
  link.onDisconnect = () => {
    if (usb !== link) return;
    usb = null;
    for (const id of ['bleConnect', 'usbConnect']) $(id).disabled = false;
    if (!updating) setMsg(`${name} : barrette déconnectée.`, true);
    if (!device) location.reload();
  };
  let st;
  try {
    st = await connect();
  } catch (err) {
    link.close();
    if (err.name === 'NotFoundError') return ''; // fenêtre de choix refermée
    logLine(`${name} : échec, ${err.message}`);
    return err.message || 'Connexion impossible, réessaie.';
  }
  rememberPair(st);
  usb = link;
  for (const id of ['bleConnect', 'usbConnect']) $(id).disabled = true;
  startEditor();
  setMsg(`${name} : barrette reliée.`);
  return '';
}

function connectBle() {
  const link = new HairclipBle();
  setMsg('Si la barrette le demande, appuie sur son bouton BOOT.');
  return useLink(link, () => link.connect(device && device.token ? device.token : ''), 'Bluetooth');
}

function connectUsb(port) {
  // Ordinateur : port série du web ; téléphone Android : WebUSB.
  const link = HairclipUsb.supported() ? new HairclipUsb() : new HairclipWebUsb();
  return useLink(link, () => link.connect(port), 'Câble USB');
}

async function start() {
  $('journalCopy').addEventListener('click', async () => {
    await navigator.clipboard?.writeText($('journalText').textContent).catch(() => {});
    $('journalCopy').textContent = 'Copié';
    setTimeout(() => ($('journalCopy').textContent = 'Copier'), 1500);
  });
  logLine(`Page ouverte : ${LOCAL ? 'Wi-Fi direct' : device ? `barrette ${device.id} associée` : 'aucune barrette associée'}`);
  await fontsReady;

  const bind = (id, connect, errId) => $(id).addEventListener('click', async () => {
    const err = await connect();
    if (errId) $(errId).textContent = err;
    if (!errId || device) setMsg(err || $('sendMsg').textContent, Boolean(err));
  });
  if (!LOCAL && (HairclipUsb.supported() || HairclipWebUsb.supported())) {
    $('usbPair').hidden = $('usbConnect').hidden = false;
    bind('usbPairBtn', () => connectUsb(), 'usbErr');
    bind('usbConnect', () => connectUsb());
    if (HairclipUsb.supported()) {
      // Une barrette déjà autorisée se relie toute seule dès qu'on la branche.
      navigator.serial.getPorts().then((ports) => {
        const port = ports.find((p) => p.getInfo().usbVendorId === 0x303a && p.connected !== false);
        if (port) connectUsb(port);
      }).catch(() => {});
      navigator.serial.addEventListener('connect', (e) => setTimeout(() => connectUsb(e.target), 1500));
    }
  }
  if (!LOCAL && HairclipBle.supported()) {
    $('blePair').hidden = $('bleConnect').hidden = false;
    $('qrTitle').textContent = 'Ou avec l’appareil photo';
    bind('blePairBtn', connectBle, 'bleErr');
    bind('bleConnect', connectBle);
  } else if (/iPhone|iPad/.test(navigator.userAgent)) {
    $('bleIos').hidden = false;
  }
  if (device) startEditor();
  else showPairing();
}

start();
