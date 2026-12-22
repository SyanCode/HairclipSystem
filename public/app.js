// Webapp Hairclip : prépare l'affichage dans le navigateur (conversion des
// photos, GIF et vidéos au format de l'écran) et l'envoie au serveur.
'use strict';

const W = 320;
const H = 170;
const MAX_FRAMES = 48;
const STORE_KEY = 'hairclip.device';
// Mêmes positions et tailles que le firmware, pour que l'aperçu soit fidèle.
const TEXT_Y = { top: 30, center: 85, bottom: 140 };
const FONT_PX = { 1: 24, 2: 35, 3: 47 };

const $ = (id) => document.getElementById(id);

// La police de la barrette ne contient que l'ASCII : on simplifie le texte
// pareil dans l'aperçu et dans ce qui est envoyé.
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
const settings = { brightness: 80, flip: false, stayOnline: true, eco: false, autoSwitch: 0, transition: 'none', battery: 'low' };

function newSlide(text = '') {
  return {
    bg: '#000000',
    kind: 'text', // 'text', 'clock' (heure) ou 'countdown' (décompte)
    frame: 'none', // cadre : neon, xmas, gold, lights, pixel, hearts, film, rainbow
    clock: { seconds: false, date: false },
    countdown: { target: 0, label: '', done: '', seconds: false }, // target : secondes UTC
    text: { show: true, content: text, color: '#ffffff', size: 2, speed: 60, position: 'center', effect: 'none' },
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
    if (i === exceptIndex || !sl.media || !sl.media.frames) return;
    const key = sl.media.dirty || !sl.media.hash ? `local${i}` : sl.media.hash;
    if (seen.has(key)) return;
    seen.add(key);
    total += sl.media.frames.length;
  });
  return total;
}

// ---------- conversion des médias ----------

function makeCanvas(w, h) {
  const c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  return c;
}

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

function renderMediaFrames() {
  const media = cur().media;
  if (!media || media.kind === 'remote') return;
  media.fit = currentFit();
  media.frames = media.source.map((f) => fitFrame(f.canvas, media.fit, cur().bg));
  media.delays = media.source.map((f) => f.delay);
  media.dirty = true;
  resetPlayback();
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
let ctx = canvas.getContext('2d');
const screenCtx = ctx;
let frameIndex = 0;
let frameTime = 0;
let textX = W;
let lastTick = performance.now();

function resetPlayback() {
  effectSince = performance.now();
  frameIndex = 0;
  frameTime = 0;
  textX = W;
}

function draw(dt) {
  const slide = cur();
  const media = slide.media;
  ctx.fillStyle = slide.bg;
  ctx.fillRect(0, 0, W, H);

  const frames = media && media.frames;
  if (frames && frames.length) {
    if (frames.length > 1) {
      frameTime += dt;
      while (frameTime >= media.delays[frameIndex]) {
        frameTime -= media.delays[frameIndex];
        frameIndex = (frameIndex + 1) % frames.length;
      }
    }
    ctx.drawImage(frames[frameIndex % frames.length], 0, 0);
  }
  if (slide.frame && slide.frame !== 'none') drawFrameTheme(slide.frame, performance.now());
  if (drawFinale(slide)) return;

  const t = slide.text;
  const content = slideText(slide);
  if (!t.show || !content) return;
  ctx.font = `bold ${FONT_PX[t.size]}px Helvetica, Arial, sans-serif`;
  ctx.textBaseline = 'middle';
  const tw = ctx.measureText(content).width;
  let x;
  if (t.speed > 0) {
    textX -= (t.speed * dt) / 1000;
    if (textX < -tw) textX = W;
    x = textX;
  } else {
    x = (W - tw) / 2;
  }
  drawEffectText(t, content, x, TEXT_Y[t.position], Boolean(frames && frames.length));
}


// ---------- cadres (mêmes dessins que la barrette) ----------

const hsl = (h) => `hsl(${((h % 360) + 360) % 360} 100% 50%)`;
function perimeterPoint(d, inset) {
  const w = W - 2 * inset, h = H - 2 * inset, total = 2 * (w + h);
  d = ((d % total) + total) % total;
  if (d < w) return [inset + d, inset];
  d -= w;
  if (d < h) return [inset + w, inset + d];
  d -= h;
  if (d < w) return [inset + w - d, inset + h];
  d -= w;
  return [inset, inset + h - d];
}
function heartPx(x, y, s, c) {
  const HEART = ['0110110', '1111111', '1111111', '0111110', '0011100', '0001000'];
  ctx.fillStyle = c;
  HEART.forEach((row, r) => [...row].forEach((v, k) => v === '1' && ctx.fillRect(x + k * s, y + r * s, s, s)));
}
function roundRect(x, y, w, h, r, color, lw = 1) {
  ctx.strokeStyle = color;
  ctx.lineWidth = lw;
  ctx.beginPath();
  ctx.roundRect(x + lw / 2, y + lw / 2, w - lw, h - lw, r);
  ctx.stroke();
}
function drawFrameTheme(theme, now) {
  ctx.save();
  if (theme === 'neon') {
    const c = hsl(now / 20);
    ctx.shadowColor = c;
    ctx.shadowBlur = 10;
    roundRect(5, 5, W - 10, H - 10, 12, c, 3);
    ctx.shadowBlur = 0;
    roundRect(8, 8, W - 16, H - 16, 10, '#fff', 1);
  } else if (theme === 'xmas') {
    const shift = Math.floor(now / 80) % 16;
    for (let i = -16; i < W + 16; i += 8) {
      ctx.fillStyle = Math.floor((i + shift) / 8) % 2 ? '#fff' : '#c8141e';
      ctx.fillRect(i + (shift % 8), 0, 8, 7);
      ctx.fillRect(W - i - (shift % 8) - 8, H - 7, 8, 7);
    }
    for (let j = -16; j < H + 16; j += 8) {
      ctx.fillStyle = Math.floor((j + shift) / 8) % 2 ? '#c8141e' : '#fff';
      ctx.fillRect(0, H - j - (shift % 8) - 8, 7, 8);
      ctx.fillRect(W - 7, j + (shift % 8), 7, 8);
    }
    for (const [cx, cy] of [[14, 14], [W - 15, 14], [14, H - 15], [W - 15, H - 15]]) {
      ctx.fillStyle = '#147832';
      ctx.beginPath(); ctx.arc(cx - 5, cy, 5, 0, 7); ctx.arc(cx + 5, cy, 5, 0, 7); ctx.fill();
      ctx.fillStyle = '#dc1428';
      ctx.beginPath(); ctx.arc(cx, cy - 3, 3, 0, 7); ctx.fill();
    }
  } else if (theme === 'gold') {
    roundRect(3, 3, W - 6, H - 6, 0, '#d4a74a', 3);
    roundRect(9, 9, W - 18, H - 18, 0, '#ffe296', 1);
    for (const [cx, cy] of [[6, 6], [W - 7, 6], [6, H - 7], [W - 7, H - 7]]) {
      ctx.fillStyle = '#ffe296';
      ctx.beginPath(); ctx.moveTo(cx - 7, cy); ctx.lineTo(cx, cy - 7); ctx.lineTo(cx + 7, cy); ctx.lineTo(cx, cy + 7); ctx.fill();
      ctx.fillStyle = '#d4a74a';
      ctx.beginPath(); ctx.arc(cx, cy, 2, 0, 7); ctx.fill();
    }
    const [x, y] = perimeterPoint(now / 4, 4);
    ctx.fillStyle = '#fff';
    ctx.beginPath(); ctx.arc(x, y, 3, 0, 7); ctx.fill();
  } else if (theme === 'lights') {
    const BULBS = ['#ff0000', '#ffff00', '#00ff00', '#0080ff', '#ff00ff'];
    roundRect(6, 6, W - 12, H - 12, 6, '#284628', 1);
    const total = 2 * (W - 12 + H - 12), n = 30, step = Math.floor(now / 300) % 3;
    for (let i = 0; i < n; i++) {
      const [x, y] = perimeterPoint((i * total) / n, 6);
      const on = i % 3 === step;
      ctx.fillStyle = BULBS[i % 5];
      if (on) { ctx.globalAlpha = 0.3; ctx.beginPath(); ctx.arc(x, y, 6, 0, 7); ctx.fill(); }
      ctx.globalAlpha = on ? 1 : 0.35;
      ctx.beginPath(); ctx.arc(x, y, 3, 0, 7); ctx.fill();
      ctx.globalAlpha = 1;
    }
  } else if (theme === 'pixel') {
    const a = '#3cc8ff', b = '#1e50c8';
    for (let x = 0; x < W; x += 6) { ctx.fillStyle = (x / 6) % 2 ? a : b; ctx.fillRect(x, 0, 6, 6); ctx.fillRect(x, H - 6, 6, 6); }
    for (let y = 0; y < H; y += 6) { ctx.fillStyle = (y / 6) % 2 ? b : a; ctx.fillRect(0, y, 6, 6); ctx.fillRect(W - 6, y, 6, 6); }
    ctx.fillStyle = a;
    for (let k = 0; k < 3; k++) {
      const w = 6 * (3 - k);
      ctx.fillRect(6, 6 + k * 6, w, 6); ctx.fillRect(W - 6 - w, 6 + k * 6, w, 6);
      ctx.fillRect(6, H - 12 - k * 6, w, 6); ctx.fillRect(W - 6 - w, H - 12 - k * 6, w, 6);
    }
  } else if (theme === 'hearts') {
    const pink = '#ff6e96';
    roundRect(4, 4, W - 8, H - 8, 12, pink, 2);
    const s = Math.floor(now / 400) % 2 ? 3 : 2;
    heartPx(4, 4, s, pink); heartPx(W - 4 - s * 7, 4, s, pink);
    heartPx(4, H - 4 - s * 6, s, pink); heartPx(W - 4 - s * 7, H - 4 - s * 6, s, pink);
  } else if (theme === 'film') {
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, W, 16); ctx.fillRect(0, H - 16, W, 16);
    const off = Math.floor(now / 30) % 24;
    ctx.fillStyle = '#e6e1d2';
    for (let x = -24; x < W + 24; x += 24) {
      ctx.beginPath(); ctx.roundRect(x + off, 4, 12, 8, 2); ctx.roundRect(x + off, H - 12, 12, 8, 2); ctx.fill();
    }
  } else if (theme === 'rainbow') {
    const total = 2 * (W + H);
    for (let d = 0; d < total; d += 4) {
      const [x, y] = perimeterPoint(d, 0);
      ctx.fillStyle = hsl((d * 360) / total + now / 6);
      ctx.fillRect(Math.min(x, W - 5), Math.min(y, H - 5), 5, 5);
    }
  }
  ctx.restore();
}

// ---------- transitions (aperçu des mêmes effets que la barrette) ----------

const TRANS_MS = 520;
const TRANSITION_LIST = ['fade', 'push', 'wipe', 'blinds', 'checker', 'iris', 'glitch', 'flash'];
const prevCanvas = makeCanvas(W, H);
const nextCanvas = makeCanvas(W, H);
let trans = null;

function startTransition() {
  if (settings.transition === 'none') return;
  prevCanvas.getContext('2d').drawImage(canvas, 0, 0, W, H);
  const kind = settings.transition === 'random' ? TRANSITION_LIST[Math.floor(Math.random() * 8)] : settings.transition;
  trans = { at: performance.now(), kind };
}

function applyTransition(p) {
  const e = p < 0.5 ? 4 * p * p * p : 1 - Math.pow(-2 * p + 2, 3) / 2;
  const g = screenCtx;
  g.save();
  g.drawImage(prevCanvas, 0, 0);
  switch (trans.kind) {
    case 'fade':
      g.globalAlpha = e;
      g.drawImage(nextCanvas, 0, 0);
      break;
    case 'push': {
      const off = e * W;
      g.drawImage(prevCanvas, -off, 0);
      g.drawImage(nextCanvas, W - off, 0);
      break;
    }
    case 'wipe': {
      const off = e * W;
      g.drawImage(nextCanvas, 0, 0, off, H, 0, 0, off, H);
      g.fillStyle = '#fff';
      g.fillRect(off - 1, 0, 2, H);
      break;
    }
    case 'blinds': {
      const band = Math.floor(H / 10) + 1, open = e * band;
      for (let y = 0; y < H; y += band) g.drawImage(nextCanvas, 0, y, W, open, 0, y, W, open);
      break;
    }
    case 'checker':
      for (let cy = 0; cy < H; cy += 17)
        for (let cx = 0; cx < W; cx += 20)
          if (((cx * 7919 + cy * 104729) % 97) / 97 < e) g.drawImage(nextCanvas, cx, cy, 20, 17, cx, cy, 20, 17);
      break;
    case 'iris':
      g.beginPath();
      g.arc(W / 2, H / 2, Math.max(0, e * 185), 0, Math.PI * 2);
      g.clip();
      g.drawImage(nextCanvas, 0, 0);
      break;
    case 'glitch': {
      let seed = Math.floor(p * 12) * 2654435761 >>> 0;
      for (let y = 0; y < H; y += 6) {
        seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
        const useOld = ((seed >>> 16) % 100) > p * 100;
        const dx = (((seed >>> 8) % 41) - 20) * (1 - p) * 2;
        g.drawImage(useOld ? prevCanvas : nextCanvas, 0, y, W, 6, dx, y, W, 6);
        if ((seed >>> 4) % 7 === 0 && p < 0.8) {
          g.globalCompositeOperation = 'difference';
          g.fillStyle = '#fff';
          g.fillRect(0, y, W, 6);
          g.globalCompositeOperation = 'source-over';
        }
      }
      break;
    }
    case 'flash':
      if (p >= 0.5) g.drawImage(nextCanvas, 0, 0);
      g.fillStyle = `rgba(255,255,255,${p < 0.5 ? p * 2 : (1 - p) * 2})`;
      g.fillRect(0, 0, W, H);
      break;
    default:
      g.drawImage(nextCanvas, 0, 0);
  }
  g.restore();
}

// ---------- heure, décompte et effets (mêmes règles que la barrette) ----------

// Décalage de l'horloge de l'aperçu, pour « Voir le passage à zéro » (la barrette n'est pas concernée).
let previewShift = 0;
const nowSec = () => Date.now() / 1000 + previewShift;
const CELEBRATE_S = 60;

const hash32 = (x) => {
  x = Math.imul(x ^ (x >>> 16), 0x7feb352d);
  x = Math.imul(x ^ (x >>> 15), 0x846ca68b);
  return (x ^ (x >>> 16)) >>> 0;
};

// Feux d'artifice : mêmes gerbes que la barrette.
function drawFireworks(ms) {
  const PERIOD = 420, LIFE = 1600;
  for (let k = Math.max(0, Math.floor((ms - LIFE) / PERIOD)); k <= Math.floor(ms / PERIOD); k++) {
    const age = ms - k * PERIOD;
    if (age < 0 || age > LIFE) continue;
    const h = hash32(k + 1);
    const cx = 40 + (h % (W - 80)), cy = 30 + ((h >>> 8) % 70), hue = (h >>> 16) % 360;
    const a = age / LIFE;
    ctx.globalAlpha = 1 - a;
    for (let i = 0; i < 36; i++) {
      const ang = (i * 6.2832) / 36 + (h % 7) * 0.1;
      const v = 65 + (hash32(h + i) % 40);
      ctx.fillStyle = `hsl(${hue + i * 3} 100% 55%)`;
      const sz = a < 0.5 ? 3 : 2;
      ctx.fillRect(cx + Math.cos(ang) * v * a, cy + Math.sin(ang) * v * a + 45 * a * a, sz, sz);
    }
    ctx.globalAlpha = 1;
  }
}

// Les 10 dernières secondes en grand, puis la fête. Renvoie true si l'écran a été pris en charge.
function drawFinale(slide) {
  if (slide.kind !== 'countdown' || !slide.countdown.target) return false;
  const t = nowSec();
  const left = Math.ceil(slide.countdown.target - t);
  if (left > 10 || left <= -CELEBRATE_S) return false;
  const ms = Math.floor((t * 1000) % 1000);
  if (left > 0) {
    ctx.font = 'bold 64px Helvetica, Arial, sans-serif';
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    const dy = ms < 150 ? -6 : 0;
    ctx.fillStyle = '#000';
    ctx.fillText(String(left), W / 2 + 3, H / 2 + 3 + dy);
    ctx.fillStyle = ms < 120 ? '#fff' : hsl(left * 36);
    ctx.fillText(String(left), W / 2, H / 2 + dy);
    ctx.textAlign = 'left';
    if (ms < 120) { ctx.strokeStyle = '#fff'; ctx.lineWidth = 1; ctx.strokeRect(4.5, 4.5, W - 9, H - 9); }
    return true;
  }
  drawFireworks((t - slide.countdown.target) * 1000);
  const msg = toAscii(slide.countdown.done) || toAscii(slide.countdown.label);
  ctx.font = `bold ${FONT_PX[msg.length > 14 ? 1 : 2]}px Helvetica, Arial, sans-serif`;
  ctx.textBaseline = 'middle';
  const mw = ctx.measureText(msg).width;
  const effect = Math.floor(performance.now() / 3000) % 2 ? 'rainbow' : 'wave';
  drawEffectText({ ...slide.text, effect }, msg, Math.max(6, (W - mw) / 2), H / 2, true);
  return true;
}

const DAYS_FR = ['dim', 'lun', 'mar', 'mer', 'jeu', 'ven', 'sam'];
const MONTHS_FR = ['jan', 'fev', 'mars', 'avr', 'mai', 'juin', 'juil', 'aout', 'sept', 'oct', 'nov', 'dec'];
const pad2 = (n) => String(n).padStart(2, '0');

function slideText(slide) {
  if (slide.kind === 'clock') {
    const d = new Date();
    let out = `${pad2(d.getHours())}:${pad2(d.getMinutes())}${slide.clock.seconds ? `:${pad2(d.getSeconds())}` : ''}`;
    if (slide.clock.date) out += `  ${DAYS_FR[d.getDay()]} ${d.getDate()} ${MONTHS_FR[d.getMonth()]}`;
    return out;
  }
  if (slide.kind === 'countdown') {
    const c = slide.countdown;
    const label = toAscii(c.label);
    const left = Math.floor(c.target - nowSec());
    if (!c.target || left <= 0) return toAscii(c.done) || label;
    const d = Math.floor(left / 86400), h = Math.floor(left / 3600) % 24, m = Math.floor(left / 60) % 60, sec = left % 60;
    const v = d > 0 ? `${d}j ${pad2(h)}h ${pad2(m)}m${c.seconds ? ` ${pad2(sec)}s` : ''}` : `${pad2(h)}:${pad2(m)}:${pad2(sec)}`;
    return label ? `${label} ${v}` : v;
  }
  return toAscii(slide.text.content);
}

let effectSince = performance.now();
function drawEffectText(t, txt, x, y, shadow) {
  const now = performance.now();
  let shown = txt;
  if (t.effect === 'blink' && Math.floor(now / 450) % 2) return;
  if (t.effect === 'bounce') y -= Math.abs(Math.sin(now / 220)) * 14;
  if (t.effect === 'typewriter') shown = txt.slice(0, Math.floor((now - effectSince) / 110) % (txt.length + 20));
  if (t.effect === 'rainbow' || t.effect === 'wave') {
    let cx = x;
    [...shown].forEach((ch, i) => {
      const cy = y + (t.effect === 'wave' ? Math.sin(now / 180 + i * 0.55) * 9 : 0);
      if (shadow) {
        ctx.fillStyle = '#000';
        ctx.fillText(ch, cx + 2, cy + 2);
      }
      ctx.fillStyle = t.effect === 'rainbow' ? `hsl(${(i * 24 + now / 8) % 360} 100% 50%)` : t.color;
      ctx.fillText(ch, cx, cy);
      cx += ctx.measureText(ch).width;
    });
    return;
  }
  if (t.effect === 'outline') {
    ctx.fillStyle = t.color === '#000000' ? '#fff' : '#000';
    for (const dx of [-2, 0, 2]) for (const dy of [-2, 0, 2]) if (dx || dy) ctx.fillText(shown, x + dx, y + dy);
  } else if (shadow) {
    ctx.fillStyle = '#000';
    ctx.fillText(shown, x + 2, y + 2);
  }
  ctx.fillStyle = t.color;
  ctx.fillText(shown, x, y);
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

function tick(now) {
  const dt = Math.min(100, now - lastTick);
  lastTick = now;
  if (trans && now - trans.at < TRANS_MS) {
    // La nouvelle apparence est dessinée à part, puis mélangée à l'image d'avant.
    ctx = nextCanvas.getContext('2d');
    draw(dt);
    ctx = screenCtx;
    applyTransition((now - trans.at) / TRANS_MS);
  } else {
    trans = null;
    draw(dt);
  }
  requestAnimationFrame(tick);
}

// ---------- formulaire ----------

function setMsg(text, isError = false) {
  const el = $('sendMsg');
  el.textContent = text;
  el.classList.toggle('error', isError);
}

function setRadio(name, value) {
  const input = document.querySelector(`input[name="${name}"][value="${value}"]`);
  if (input) input.checked = true;
}

function fillForm() {
  const sl = cur();
  $('bg').value = sl.bg;
  $('textShow').checked = sl.text.show;
  $('textContent').value = sl.text.content;
  $('textColor').value = sl.text.color;
  setRadio('kind', sl.kind);
  $('frame').value = sl.frame || 'none';
  $('transition').value = settings.transition;
  $('batteryShow').value = settings.battery;
  $('clockSeconds').checked = sl.clock.seconds;
  $('clockDate').checked = sl.clock.date;
  $('cdTarget').value = toLocalInput(sl.countdown.target);
  $('cdLabel').value = sl.countdown.label;
  $('cdDone').value = sl.countdown.done;
  $('cdSeconds').checked = Boolean(sl.countdown.seconds);
  $('effect').value = sl.text.effect || 'none';
  updateKindUi();
  setRadio('size', String(sl.text.size));
  setRadio('pos', sl.text.position);
  setRadio('fit', sl.media && sl.media.fit ? sl.media.fit : 'cover');
  $('speed').value = sl.text.speed;
  $('brightness').value = settings.brightness;
  $('flip').checked = settings.flip;
  $('stayOnline').checked = settings.stayOnline;
  $('eco').checked = settings.eco;
  $('autoSwitch').value = String(settings.autoSwitch);
  if (![...$('autoSwitch').options].some((o) => o.value === String(settings.autoSwitch))) $('autoSwitch').value = '0';
  updateOutputs();
}

function updateKindUi() {
  const kind = cur().kind;
  $('clockRow').hidden = kind !== 'clock';
  $('cdRow').hidden = kind !== 'countdown';
  $('textContent').hidden = kind !== 'text';
  $('textContent').nextElementSibling.hidden = kind !== 'text';
}

function updateOutputs() {
  $('speedOut').textContent = cur().text.speed === 0 ? 'fixe' : `${cur().text.speed} px/s`;
  $('brightnessOut').textContent = `${settings.brightness} %`;
}

function renderTabs() {
  const bar = $('slideTabs');
  bar.textContent = '';
  slides.forEach((_, i) => {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'slide-tab';
    b.textContent = String(i + 1);
    b.setAttribute('role', 'tab');
    b.setAttribute('aria-selected', String(i === current));
    b.setAttribute('aria-label', `Apparence ${i + 1}`);
    b.addEventListener('click', () => selectSlide(i));
    bar.appendChild(b);
  });
  $('addSlide').hidden = slides.length >= MAX_SLIDES;
  $('removeSlide').hidden = slides.length <= 1;
}

function selectSlide(i) {
  if (i !== current) startTransition();
  current = i;
  resetPlayback();
  renderTabs();
  fillForm();
  updateMediaUi();
}

function updateMediaUi() {
  const media = cur().media;
  $('clearMedia').hidden = !media;
  $('fitRow').hidden = !media || media.kind === 'remote';
  $('videoRow').hidden = !media || media.kind !== 'video';
  if (media && media.kind === 'video') {
    $('vStart').max = Math.max(0, media.video.duration - 1).toFixed(1);
    $('vStart').value = media.start;
    $('vLen').value = media.length;
    $('vStartOut').textContent = `${Number(media.start).toFixed(1)} s`;
    $('vLenOut').textContent = `${media.length} s`;
  }
  let info = '';
  if (media) {
    const n = media.frames ? media.frames.length : 0;
    const kb = Math.round((12 + n * (2 + W * H * 2)) / 1024);
    const label = { image: 'Photo', gif: 'GIF', video: 'Vidéo', remote: 'Média enregistré sur la barrette' }[media.kind];
    info = `${label}${media.name ? ` · ${media.name}` : ''} · ${n} image${n > 1 ? 's' : ''} · ${kb} Ko`;
  }
  $('mediaInfo').textContent = info;
  const used = framesUsed();
  $('budget').textContent = slides.length > 1 || used > 1
    ? `Mémoire de la barrette : ${used}/${MAX_FRAMES} images utilisées par toutes les apparences.`
    : '';
}

function bindForm() {
  const on = (id, event, fn) => $(id).addEventListener(event, fn);

  on('bg', 'input', (e) => { cur().bg = e.target.value; renderMediaFrames(); });
  on('textShow', 'change', (e) => { cur().text.show = e.target.checked; });
  on('textContent', 'input', (e) => { cur().text.content = e.target.value; textX = W; });
  on('textColor', 'input', (e) => { cur().text.color = e.target.value; });
  on('effect', 'change', (e) => { cur().text.effect = e.target.value; resetPlayback(); });
  on('frame', 'change', (e) => { cur().frame = e.target.value; });
  on('batteryShow', 'change', (e) => { settings.battery = e.target.value; });
  on('transition', 'change', (e) => {
    settings.transition = e.target.value;
    if (slides.length > 1) selectSlide((current + 1) % slides.length);
  });
  on('tryTransition', 'click', () => {
    if (slides.length < 2) {
      setMsg('Ajoute une deuxième apparence pour voir la transition.', true);
      return;
    }
    selectSlide((current + 1) % slides.length);
  });
  on('clockSeconds', 'change', (e) => { cur().clock.seconds = e.target.checked; });
  on('clockDate', 'change', (e) => { cur().clock.date = e.target.checked; });
  on('cdTarget', 'input', (e) => { cur().countdown.target = fromLocalInput(e.target.value); });
  on('cdLabel', 'input', (e) => { cur().countdown.label = e.target.value; });
  on('cdDone', 'input', (e) => { cur().countdown.done = e.target.value; });
  on('cdSeconds', 'change', (e) => { cur().countdown.seconds = e.target.checked; });
  on('cdPreview', 'click', () => {
    // L'aperçu fait comme s'il restait 12 s, joue la fin et la fête, puis revient à l'heure réelle.
    const target = cur().countdown.target;
    if (!target) return;
    previewShift = target - Date.now() / 1000 - 12;
    clearTimeout(window.cdPreviewTimer);
    window.cdPreviewTimer = setTimeout(() => (previewShift = 0), 40000);
    setMsg('Aperçu du passage à zéro (la barrette, elle, suit l’heure réelle).');
  });
  document.querySelectorAll('input[name="kind"]').forEach((el) =>
    el.addEventListener('change', () => {
      const sl = cur();
      sl.kind = el.value;
      // L'heure se lit mieux fixe ; un décompte vide part sur le prochain Noël.
      if (sl.kind === 'clock') sl.text.speed = 0;
      if (sl.kind === 'countdown' && !sl.countdown.target) {
        sl.countdown = { target: nextDate(11, 25), label: sl.countdown.label || 'Noel dans', done: sl.countdown.done || 'Joyeux Noel !' };
      }
      textX = W;
      fillForm();
    }));
  on('openTemplates', 'click', openTemplates);
  on('speed', 'input', (e) => { cur().text.speed = Number(e.target.value); updateOutputs(); });
  on('brightness', 'input', (e) => { settings.brightness = Number(e.target.value); updateOutputs(); });
  on('flip', 'change', (e) => { settings.flip = e.target.checked; });
  on('stayOnline', 'change', (e) => { settings.stayOnline = e.target.checked; });
  on('eco', 'change', (e) => { settings.eco = e.target.checked; });
  on('autoSwitch', 'change', (e) => { settings.autoSwitch = Number(e.target.value); });
  on('addSlide', 'click', () => {
    if (slides.length >= MAX_SLIDES) return;
    slides.push(newSlide());
    selectSlide(slides.length - 1);
    $('textContent').focus();
  });
  on('removeSlide', 'click', () => {
    if (slides.length <= 1) return;
    slides.splice(current, 1);
    selectSlide(Math.min(current, slides.length - 1));
  });
  document.querySelectorAll('input[name="size"]').forEach((el) =>
    el.addEventListener('change', () => { cur().text.size = Number(el.value); textX = W; }));
  document.querySelectorAll('input[name="pos"]').forEach((el) =>
    el.addEventListener('change', () => { cur().text.position = el.value; }));
  document.querySelectorAll('input[name="fit"]').forEach((el) =>
    el.addEventListener('change', renderMediaFrames));

  on('file', 'change', async (e) => {
    const file = e.target.files[0];
    e.target.value = '';
    if (!file) return;
    const slide = cur();
    const max = MAX_FRAMES - framesUsed(current);
    if (max < 1) {
      setMsg(`Plus de place : les autres apparences utilisent déjà ${MAX_FRAMES} images. Retire une animation.`, true);
      return;
    }
    setMsg('Lecture du fichier…');
    try {
      if (file.type === 'image/gif') {
        slide.media = { kind: 'gif', name: file.name, source: await loadGif(file, max) };
      } else if (file.type.startsWith('image/')) {
        slide.media = { kind: 'image', name: file.name, source: await loadImage(file) };
      } else if (file.type.startsWith('video/')) {
        const video = await openVideo(file);
        const length = Math.min(3, Math.max(1, Math.floor(video.duration * 2) / 2 || 1));
        slide.media = { kind: 'video', name: file.name, video, start: 0, length, source: [] };
        await reextractVideo(slide);
      } else {
        throw new Error('Format non pris en charge.');
      }
      renderMediaFrames();
      const n = slide.media.frames.length;
      setMsg(max < 48 && n >= max ? `Animation réduite à ${n} images pour tenir avec les autres apparences.` : '');
    } catch (err) {
      setMsg(err.message || 'Impossible de lire ce fichier.', true);
    }
    updateMediaUi();
  });

  on('clearMedia', 'click', () => {
    cur().media = null;
    resetPlayback();
    updateMediaUi();
  });

  let videoTimer = null;
  const onVideoRange = () => {
    $('vStartOut').textContent = `${Number($('vStart').value).toFixed(1)} s`;
    $('vLenOut').textContent = `${$('vLen').value} s`;
    clearTimeout(videoTimer);
    const slide = cur();
    if (!slide.media || slide.media.kind !== 'video') return;
    slide.media.start = Number($('vStart').value);
    slide.media.length = Number($('vLen').value);
    videoTimer = setTimeout(async () => {
      await reextractVideo(slide);
      if (slide === cur()) {
        renderMediaFrames();
        updateMediaUi();
      }
    }, 350);
  };
  on('vStart', 'input', onVideoRange);
  on('vLen', 'input', onVideoRange);

  on('send', 'click', send);
  on('forget', 'click', () => {
    if (!confirm('Oublier cette barrette sur ce téléphone ? Il faudra rescanner son QR code.')) return;
    storage('del');
    location.reload();
  });
}

async function reextractVideo(slide) {
  const m = slide.media;
  const index = slides.indexOf(slide);
  const max = Math.max(1, MAX_FRAMES - framesUsed(index));
  const len = Math.min(m.length, Math.max(0.5, m.video.duration - m.start));
  m.source = await extractVideo(m.video, m.start, len, max);
}

// ---------- modèles ----------

// Prochaine occurrence d'une date (mois 0-11, jour), à minuit heure locale, en secondes UTC.
function nextDate(month, day) {
  const now = new Date();
  let d = new Date(now.getFullYear(), month, day);
  if (d <= now) d = new Date(now.getFullYear() + 1, month, day);
  return Math.round(d.getTime() / 1000);
}

// Fonds animés dessinés ici (8 images) : pas besoin de fichier.
function animatedBg(bg, drawFrame, n = 8, delay = 130) {
  const out = [];
  for (let f = 0; f < n; f++) {
    const c = makeCanvas(W, H);
    const g = c.getContext('2d');
    g.fillStyle = bg;
    g.fillRect(0, 0, W, H);
    drawFrame(g, f / n);
    out.push({ canvas: c, delay });
  }
  return out;
}
const seeded = (i, k) => ((Math.sin(i * 12.9898 + k * 78.233) * 43758.5453) % 1 + 1) % 1;
const BACKGROUNDS = {
  snow: (bg) => animatedBg(bg, (g, p) => {
    g.fillStyle = '#fff';
    for (let i = 0; i < 46; i++) {
      const size = 2 + Math.floor(seeded(i, 1) * 3);
      const x = (seeded(i, 2) * W + Math.sin((p + seeded(i, 3)) * 6.28) * 6) % W;
      const y = ((seeded(i, 4) + p) % 1) * (H + 10) - 5;
      g.fillRect(Math.round(x), Math.round(y), size, size);
    }
  }),
  stars: (bg) => animatedBg(bg, (g, p) => {
    for (let i = 0; i < 40; i++) {
      const on = Math.sin((p + seeded(i, 5)) * 6.28) > 0;
      g.fillStyle = on ? '#ffe9a8' : '#5b5470';
      const x = Math.round(seeded(i, 6) * W), y = Math.round(seeded(i, 7) * H), r = on ? 2 : 1;
      g.fillRect(x - r, y, r * 2 + 1, 1);
      g.fillRect(x, y - r, 1, r * 2 + 1);
    }
  }),
  confetti: (bg) => animatedBg(bg, (g, p) => {
    const colors = ['#ff5c8a', '#ffd84a', '#4fd1ff', '#7dff8a', '#c38bff'];
    for (let i = 0; i < 50; i++) {
      g.fillStyle = colors[i % colors.length];
      const x = Math.round(seeded(i, 8) * W);
      const y = Math.round(((seeded(i, 9) + p) % 1) * (H + 8) - 4);
      g.fillRect(x, y, i % 2 ? 6 : 3, i % 2 ? 3 : 6);
    }
  }),
  hearts: (bg) => animatedBg(bg, (g, p) => {
    // Cœur en pixels (7×6), agrandi.
    const HEART = ['0110110', '1111111', '1111111', '0111110', '0011100', '0001000'];
    for (let i = 0; i < 9; i++) {
      const s = 3 + (i % 3);
      const x = Math.round(seeded(i, 10) * (W - 7 * s));
      const y = Math.round((1 - ((seeded(i, 11) + p) % 1)) * (H + 30) - 24);
      g.fillStyle = i % 2 ? '#ff4f7b' : '#ff9ab3';
      HEART.forEach((row, ry) => [...row].forEach((v, rx) => v === '1' && g.fillRect(x + rx * s, y + ry * s, s, s)));
    }
  }),
};

const TEMPLATES = [
  { name: 'Noël, le décompte', bg: '#9e1620', fx: 'snow', frame: 'xmas', slide: () => ({ kind: 'countdown', countdown: { target: nextDate(11, 25), label: 'Noel dans', done: 'Joyeux Noel !' }, text: { size: 2, speed: 50, effect: 'outline' } }) },
  { name: 'Joyeux Noël', bg: '#0b5d36', fx: 'snow', frame: 'lights', slide: () => ({ text: { content: 'Joyeux Noel !', color: '#ffd84a', size: 2, speed: 0, effect: 'wave' } }) },
  { name: 'Nouvel an', bg: '#12101c', fx: 'stars', frame: 'gold', slide: () => {
    const year = new Date().getFullYear() + 1;
    return { kind: 'countdown', countdown: { target: nextDate(0, 1), label: `${year} dans`, done: `Bonne annee ${year} !`, seconds: true }, text: { color: '#ffd84a', size: 2, speed: 50 } };
  } },
  { name: 'Anniversaire', bg: '#22103a', fx: 'confetti', frame: 'rainbow', slide: () => ({ text: { content: 'Joyeux anniversaire !', size: 2, speed: 70, effect: 'rainbow' } }) },
  { name: 'Coeurs', bg: '#2a0b16', fx: 'hearts', frame: 'hearts', slide: () => ({ text: { content: 'love', color: '#ffffff', size: 3, speed: 0, effect: 'bounce' } }) },
  { name: 'L’heure', bg: '#000000', frame: 'neon', slide: () => ({ kind: 'clock', text: { size: 3, speed: 0 } }) },
  { name: 'Heure et date', bg: '#101820', slide: () => ({ kind: 'clock', clock: { seconds: false, date: true }, text: { size: 1, speed: 0, color: '#9fe0ff' } }) },
  { name: 'Badge prénom', bg: '#ff5c28', ask: true, frame: 'pixel', slide: (name) => ({ text: { content: `Salut, moi c'est ${name}`, size: 2, speed: 60, effect: 'bounce' } }) },
  { name: 'Ask me about my hair clip', bg: '#000000', fx: 'stars', frame: 'film', slide: () => ({ text: { content: 'ask me about my hair clip', size: 2, speed: 70, effect: 'typewriter' } }) },
];

function templateSlide(tpl, name) {
  const base = newSlide();
  const part = tpl.slide(name);
  return {
    ...base,
    ...part,
    bg: tpl.bg,
    frame: tpl.frame || 'none',
    clock: { ...base.clock, ...part.clock },
    countdown: { ...base.countdown, ...part.countdown },
    text: { ...base.text, ...part.text },
  };
}

function openTemplates() {
  const grid = $('tplGrid');
  if (!grid.childElementCount) {
    TEMPLATES.forEach((tpl) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'tpl';
      const thumb = makeCanvas(W, H);
      thumb.className = 'tpl-thumb';
      b.append(thumb, Object.assign(document.createElement('span'), { textContent: tpl.name }));
      // Vignette : le fond et le texte du modèle, tels que sur l'écran.
      const g = thumb.getContext('2d');
      const sl = templateSlide(tpl, 'Lou');
      const bgFrames = tpl.fx ? BACKGROUNDS[tpl.fx](tpl.bg) : null;
      g.fillStyle = tpl.bg;
      g.fillRect(0, 0, W, H);
      if (bgFrames) g.drawImage(bgFrames[2].canvas, 0, 0);
      if (sl.frame !== 'none') {
        ctx = g;
        drawFrameTheme(sl.frame, 1200);
        ctx = screenCtx;
      }
      g.font = `bold ${FONT_PX[sl.text.size]}px Helvetica, Arial, sans-serif`;
      g.textBaseline = 'middle';
      const txt = slideText(sl);
      g.fillStyle = sl.text.effect === 'rainbow' ? '#ffd84a' : sl.text.color;
      g.fillText(txt, Math.max(10, (W - g.measureText(txt).width) / 2), TEXT_Y[sl.text.position]);
      b.addEventListener('click', () => addTemplate(tpl));
      grid.appendChild(b);
    });
  }
  $('templates').showModal();
}

function addTemplate(tpl) {
  let name = '';
  if (tpl.ask) {
    name = (prompt('Ton prénom ?') || '').trim();
    if (!name) return;
  }
  const slide = templateSlide(tpl, toAscii(name));
  // L'apparence vide de départ est remplacée ; sinon le modèle s'ajoute à la suite.
  const blank = slides.length === 1 && !cur().media && cur().kind === 'text' && ['', 'ask me about my hair clip'].includes(cur().text.content);
  if (!blank && slides.length >= MAX_SLIDES) {
    setMsg(`Déjà ${MAX_SLIDES} apparences : supprimes-en une pour ajouter ce modèle.`, true);
    $('templates').close();
    return;
  }
  if (blank) slides[0] = slide;
  else slides.push(slide);
  selectSlide(blank ? 0 : slides.length - 1);
  if (tpl.fx) {
    if (MAX_FRAMES - framesUsed(current) >= 8) {
      slide.media = { kind: 'gif', name: `Fond animé (${tpl.name})`, source: BACKGROUNDS[tpl.fx](tpl.bg) };
      setRadio('fit', 'cover');
      renderMediaFrames();
    } else {
      setMsg('Fond animé laissé de côté : la mémoire de la barrette est pleine.', true);
    }
  }
  updateMediaUi();
  $('templates').close();
  setMsg(`Modèle « ${tpl.name} » ajouté. Appuie sur Envoyer pour le mettre sur la barrette.`);
}

// ---------- envoi ----------

async function send() {
  const button = $('send');
  button.disabled = true;
  $('progress').hidden = true;
  try {
    if (framesUsed() > MAX_FRAMES) throw new Error(`Trop d'images au total (${framesUsed()}/${MAX_FRAMES}). Raccourcis une vidéo ou retire une animation.`);
    const toUpload = slides.filter((sl) => sl.media && (sl.media.dirty || !sl.media.hash));
    for (let i = 0; i < toUpload.length; i++) {
      const media = toUpload[i].media;
      const label = toUpload.length > 1 ? ` ${i + 1}/${toUpload.length}` : '';
      setMsg(`Conversion pour l’écran${label}…`);
      await new Promise((r) => setTimeout(r, 30)); // laisse le message s'afficher
      const bytes = encodeHcf(media.frames, media.delays);
      $('progress').hidden = false;
      setMsg(`Envoi du média${label} (${(bytes.length / 1e6).toFixed(1)} Mo)…`);
      const res = await uploadAsset(bytes, (p) => { $('progressBar').style.transform = `scaleX(${p})`; });
      media.hash = res.hash;
      media.dirty = false;
    }
    setMsg('Envoi…');
    const payload = {
      ...settings,
      tz: posixTz(),
      now: Math.floor(Date.now() / 1000), // l'heure du téléphone, pour une barrette sans internet
      slides: slides.map((sl) => ({
        bg: sl.bg,
        kind: sl.kind,
        frame: sl.frame,
        clock: sl.clock,
        countdown: { ...sl.countdown, label: toAscii(sl.countdown.label), done: toAscii(sl.countdown.done) },
        text: { ...sl.text, content: toAscii(sl.text.content) },
        media: sl.media ? { hash: sl.media.hash } : null,
      })),
    };
    const status = await api('PUT', 'scene', payload);
    showStatus(status);
    await waitForSync(status.version);
  } catch (err) {
    setMsg(err.message || 'Échec de l’envoi.', true);
  } finally {
    button.disabled = false;
    $('progress').hidden = true;
    $('progressBar').style.transform = 'scaleX(0)';
  }
}

async function waitForSync(version) {
  if (LOCAL || usb) {
    setMsg('C’est affiché sur la barrette.');
    return;
  }
  for (let i = 0; i < 40; i++) {
    const st = await api('GET', 'status');
    showStatus(st);
    if (st.syncedVersion >= version) {
      setMsg('C’est affiché sur la barrette.');
      return;
    }
    if (!st.online) {
      setMsg('Envoyé. La barrette est hors ligne : elle l’affichera dès qu’elle se reconnecte.');
      return;
    }
    setMsg('Envoyé, la barrette télécharge…');
    await new Promise((r) => setTimeout(r, 1500));
  }
  setMsg('Envoyé. La barrette met du temps à répondre, vérifie son Wi-Fi.');
}

// ---------- Wi-Fi de la barrette (mode direct) ----------

function renderWifi(w) {
  const name = w.ssid ? `« ${w.ssid} »` : '';
  const text = {
    connected: `Connectée à ${name}${w.server ? (w.pending ? ', envoi de tes apparences au site…' : ', le site est à jour.') : '.'}`,
    connecting: `Connexion à ${name}…`,
    failed: `Impossible de se connecter à ${name}. Vérifie le mot de passe, ou que le réseau est à portée.`,
    absent: 'Aucun des réseaux enregistrés n’est à portée.',
    off: 'Pas de Wi-Fi externe : la barrette marche en direct uniquement.',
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
      renderWifi(await api('POST', 'wifi/forget', { ssid }));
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
    button.textContent = 'Ajouter ou changer de réseau';
  }
}

async function connectWifi() {
  const ssid = $('wifiManual').value.trim() || $('wifiSsid').value;
  if (!ssid) return;
  const button = $('wifiSave');
  button.disabled = true;
  try {
    renderWifi(await api('POST', 'wifi', { ssid, password: $('wifiPass').value }));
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
}

async function refreshStatus() {
  try {
    showStatus(await api('GET', 'status'));
  } catch (err) {
    if (err.status === 401) {
      $('statusText').textContent = 'barrette jamais connectée';
      $('status').hidden = false;
    }
  }
}

// ---------- démarrage ----------

async function loadCurrent() {
  let st;
  try {
    st = await api('GET', 'status');
  } catch (err) {
    if (err.status === 401) {
      setMsg('Cette barrette ne s’est encore jamais connectée au serveur. Allume-la et vérifie son Wi-Fi.', true);
      deviceLog = { lines: [], source: `Le serveur refuse la clé de la barrette ${device.id} : elle ne s’est jamais annoncée avec cette clé (pas d’accès internet, ou clé recréée par un flash). Branche-la en USB ou passe en Wi-Fi direct pour lire son journal.` };
      renderJournal();
      return;
    }
    throw err;
  }
  showStatus(st);
  // À distance, le site ne voit que ce que la barrette lui a envoyé lors de sa dernière connexion.
  const stale = !st.local && !st.usb && (!st.online || st.syncedVersion !== st.version);
  $('syncNote').hidden = !stale;
  $('syncNote').textContent = stale
    ? 'Barrette hors ligne : tu vois son dernier état connu. Pour voir ce qu’elle contient vraiment, branche-la en USB ou passe en Wi-Fi direct.'
    : '';
  if (st.local) {
    $('wifiBox').hidden = false;
    $('remoteLink').href = `${st.server}/#pair=${st.pair}`;
    if (st.wifi) renderWifi(st.wifi);
    $('onboarding').hidden = Boolean(st.wifiAsked);
  }
  const s = st.scene;
  Object.assign(settings, {
    brightness: s.brightness ?? 80,
    flip: Boolean(s.flip),
    stayOnline: s.stayOnline !== false,
    eco: Boolean(s.eco),
    autoSwitch: s.autoSwitch || 0,
    transition: s.transition || 'none',
    battery: s.battery || 'low',
  });
  slides = (s.slides && s.slides.length ? s.slides : [{}]).map((sl) => {
    const d = newSlide();
    return {
      bg: sl.bg || d.bg,
      kind: sl.kind || 'text',
      frame: sl.frame || 'none',
      clock: { ...d.clock, ...sl.clock },
      countdown: { ...d.countdown, ...sl.countdown },
      text: { ...d.text, ...sl.text },
      media: null,
    };
  });
  current = 0;
  renderTabs();
  fillForm();
  // Relit les médias déjà sur la barrette pour les montrer dans l'aperçu.
  const cache = new Map();
  for (let i = 0; i < s.slides.length; i++) {
    const m = s.slides[i].media;
    if (!m) continue;
    $('mediaInfo').textContent = 'Chargement des médias de la barrette…';
    if (!cache.has(m.hash)) cache.set(m.hash, decodeHcf(await api('GET', `asset/${m.hash}`)));
    const decoded = cache.get(m.hash);
    slides[i].media = { kind: 'remote', frames: decoded.frames, delays: decoded.delays, hash: m.hash, dirty: false };
  }
  resetPlayback();
  updateMediaUi();
}

// Accueil : la barrette dessinée fait défiler deux apparences d'exemple.
function startDemo() {
  const c = $('demo');
  const g = c.getContext('2d');
  const looks = [
    { bg: '#000000', color: '#ffffff', text: 'ask me about my hair clip' },
    { bg: '#d71921', color: '#ffffff', text: 'hairclip' },
  ];
  let i = 0;
  let x = W;
  let last = performance.now();
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  function frame(now) {
    const dt = Math.min(100, now - last);
    last = now;
    const look = looks[i];
    g.fillStyle = look.bg;
    g.fillRect(0, 0, W, H);
    g.font = `bold ${FONT_PX[3]}px Helvetica, Arial, sans-serif`;
    g.textBaseline = 'middle';
    const tw = g.measureText(look.text).width;
    if (still) {
      x = (W - tw) / 2;
    } else {
      x -= (70 * dt) / 1000;
      if (x < -tw) {
        x = W;
        i = (i + 1) % looks.length;
      }
    }
    g.fillStyle = look.color;
    g.fillText(look.text, x, H / 2);
    if (!$('pair').hidden && !still) requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);
}

function showPairing() {
  $('pair').hidden = false;
  startDemo();
  $('pairForm').addEventListener('submit', (e) => {
    e.preventDefault();
    const found = parsePairing($('pairCode').value.trim());
    if (!found) {
      $('pairErr').textContent = 'Lien non reconnu. Il doit contenir « #pair= » suivi du code de la barrette.';
      return;
    }
    storage('set', found);
    location.reload();
  });
}

let editorStarted = false;

function startEditor() {
  $('pair').hidden = true;
  $('editor').hidden = false;
  if (editorStarted) {
    loadCurrent().catch((err) => setMsg(err.message, true));
    return;
  }
  editorStarted = true;
  if (LOCAL) {
    $('forget').hidden = true;
    bindWifi();
  }
  renderTabs();
  fillForm();
  bindForm();
  updateMediaUi();
  requestAnimationFrame(tick);
  loadCurrent().catch((err) => setMsg(err.message, true));
  setInterval(refreshStatus, 10000);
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

// Bluetooth : mêmes commandes que l'USB. Un téléphone pas encore associé l'est en sortant,
// grâce au lien d'association que la barrette renvoie une fois BOOT appuyé.
async function connectBle() {
  const link = new HairclipBle();
  link.onLog = logLine;
  link.onDisconnect = () => {
    usb = null;
    setMsg('Bluetooth coupé.', true);
    $('bleConnect').textContent = 'Modifier en Bluetooth';
  };
  let st;
  try {
    st = await link.connect(device ? device.token : '');
  } catch (err) {
    const msg = err.name === 'NotFoundError' ? '' : err.message || 'Connexion Bluetooth impossible.';
    if (msg) setMsg(msg, true);
    $('bleErr').textContent = msg;
    link.close();
    return;
  }
  rememberPair(st);
  usb = link;
  $('bleConnect').textContent = 'Connectée en Bluetooth';
  setMsg('Barrette reliée en Bluetooth : tes changements passent sans fil, sans Wi-Fi.');
  startEditor();
}

async function connectUsb() {
  // Ordinateur : port série du web ; téléphone Android : WebUSB.
  const link = HairclipUsb.supported() ? new HairclipUsb() : new HairclipWebUsb();
  link.onLog = logLine;
  link.onDisconnect = () => {
    usb = null;
    setMsg('Barrette débranchée.', true);
    $('usbConnect').textContent = 'Modifier par câble USB';
    if (!device) location.reload();
  };
  let st;
  try {
    st = await link.connect();
  } catch (err) {
    if (err.name !== 'NotFoundError') setMsg(err.message || 'Connexion USB impossible.', true);
    $('usbErr').textContent = err.name === 'NotFoundError' ? '' : (err.message || 'Connexion USB impossible.');
    return;
  }
  rememberPair(st);
  usb = link;
  $('usbConnect').textContent = 'Connectée par USB';
  setMsg('Barrette branchée en USB : tes changements passent par le câble.');
  startEditor();
}

function start() {
  $('journalCopy')?.addEventListener('click', async () => {
    await navigator.clipboard?.writeText($('journalText').textContent).catch(() => {});
    $('journalCopy').textContent = 'Copié';
    setTimeout(() => ($('journalCopy').textContent = 'Copier'), 1500);
  });
  logLine(`Page ouverte : ${LOCAL ? 'Wi-Fi direct' : device ? `barrette ${device.id} associée` : 'aucune barrette associée'}`);
  if (!LOCAL && window.HairclipUsb && (HairclipUsb.supported() || (window.HairclipWebUsb && HairclipWebUsb.supported()))) {
    $('usbPair').hidden = false;
    $('usbPairBtn').addEventListener('click', connectUsb);
    $('usbLine').hidden = false;
    $('usbConnect').addEventListener('click', () => { if (!usb) connectUsb(); });
  }
  if (!LOCAL && window.HairclipBle) {
    if (HairclipBle.supported()) {
      $('blePair').hidden = false;
      $('blePairBtn').addEventListener('click', connectBle);
      $('bleLine').hidden = false;
      $('bleConnect').addEventListener('click', () => { if (!usb) connectBle(); });
    } else if (/iPhone|iPad/.test(navigator.userAgent)) {
      $('bleIos').hidden = false;
    }
  }
  if (!device) {
    showPairing();
    return;
  }
  startEditor();
}

start();
