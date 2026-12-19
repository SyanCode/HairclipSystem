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

let device = null;
const fromHash = parsePairing(location.hash);
if (fromHash) {
  storage('set', fromHash);
  history.replaceState(null, '', location.pathname);
}
device = storage('get');

// ---------- API ----------

async function api(method, action, body) {
  const headers = { Authorization: `Bearer ${device.token}` };
  if (body !== undefined) headers['Content-Type'] = 'application/json';
  const res = await fetch(`/api/d/${device.id}/${action}`, {
    method,
    headers,
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  const type = res.headers.get('content-type') || '';
  const data = type.includes('json') ? await res.json() : await res.arrayBuffer();
  if (!res.ok) {
    const err = new Error((data && data.error) || `Erreur ${res.status}`);
    err.status = res.status;
    throw err;
  }
  return data;
}

// Envoi du média avec une barre de progression (fetch ne donne pas l'avancement).
function uploadAsset(bytes, onProgress) {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', `/api/d/${device.id}/asset`);
    xhr.setRequestHeader('Authorization', `Bearer ${device.token}`);
    xhr.setRequestHeader('Content-Type', 'application/octet-stream');
    xhr.upload.onprogress = (e) => e.lengthComputable && onProgress(e.loaded / e.total);
    xhr.onload = () => {
      let data = {};
      try { data = JSON.parse(xhr.responseText); } catch { /* réponse vide */ }
      if (xhr.status >= 200 && xhr.status < 300) resolve(data);
      else reject(new Error(data.error || `Erreur ${xhr.status}`));
    };
    xhr.onerror = () => reject(new Error('Connexion perdue pendant l’envoi.'));
    xhr.send(bytes);
  });
}

// ---------- état ----------

const scene = {
  bg: '#000000',
  text: { show: true, content: 'ask me about my hair clip', color: '#ffffff', size: 2, speed: 60, position: 'center' },
  brightness: 80,
  flip: false,
  stayOnline: true,
};

// media.source : images d'origine ; media.frames : images prêtes à 320×170.
let media = null; // { kind, name, source: [{canvas, delay}], frames: [canvas], delays: [], hash, dirty, video }
let lastStatus = null;

// ---------- conversion des médias ----------

function makeCanvas(w, h) {
  const c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  return c;
}

// Garde au plus MAX_FRAMES images, en regroupant les durées.
function limitFrames(list) {
  if (list.length <= MAX_FRAMES) return list;
  const out = [];
  for (let i = 0; i < MAX_FRAMES; i++) {
    const from = Math.floor((i * list.length) / MAX_FRAMES);
    const to = Math.floor(((i + 1) * list.length) / MAX_FRAMES);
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

async function loadGif(file) {
  const gif = decodeGif(await file.arrayBuffer());
  const picked = limitFrames(gif.frames);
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

async function extractVideo(video, start, length) {
  const fps = Math.min(12, MAX_FRAMES / length);
  const count = Math.max(1, Math.round(length * fps));
  const delay = Math.round(1000 / fps);
  const frames = [];
  for (let i = 0; i < count; i++) {
    const t = Math.min(video.duration - 0.05, start + i / fps);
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
  if (!media || media.kind === 'remote') return;
  media.frames = media.source.map((f) => fitFrame(f.canvas, currentFit(), scene.bg));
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
const ctx = canvas.getContext('2d');
let frameIndex = 0;
let frameTime = 0;
let textX = W;
let lastTick = performance.now();

function resetPlayback() {
  frameIndex = 0;
  frameTime = 0;
  textX = W;
}

function draw(dt) {
  ctx.fillStyle = scene.bg;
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

  const t = scene.text;
  const content = toAscii(t.content);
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
  const y = TEXT_Y[t.position];
  if (frames && frames.length) {
    ctx.fillStyle = '#000';
    ctx.fillText(content, x + 2, y + 2);
  }
  ctx.fillStyle = t.color;
  ctx.fillText(content, x, y);
}

function tick(now) {
  const dt = Math.min(100, now - lastTick);
  lastTick = now;
  draw(dt);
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
  $('bg').value = scene.bg;
  $('textShow').checked = scene.text.show;
  $('textContent').value = scene.text.content;
  $('textColor').value = scene.text.color;
  setRadio('size', String(scene.text.size));
  setRadio('pos', scene.text.position);
  $('speed').value = scene.text.speed;
  $('brightness').value = scene.brightness;
  $('flip').checked = scene.flip;
  $('stayOnline').checked = scene.stayOnline;
  updateOutputs();
}

function updateOutputs() {
  $('speedOut').textContent = scene.text.speed === 0 ? 'fixe' : `${scene.text.speed} px/s`;
  $('brightnessOut').textContent = `${scene.brightness} %`;
}

function updateMediaUi() {
  $('clearMedia').hidden = !media;
  $('fitRow').hidden = !media || media.kind === 'remote';
  $('videoRow').hidden = !media || media.kind !== 'video';
  let info = '';
  if (media) {
    const n = media.frames ? media.frames.length : 0;
    const kb = Math.round((12 + n * (2 + W * H * 2)) / 1024);
    const label = { image: 'Photo', gif: 'GIF', video: 'Vidéo', remote: 'Média actuel de la barrette' }[media.kind];
    info = `${label}${media.name ? ` · ${media.name}` : ''} · ${n} image${n > 1 ? 's' : ''} · ${kb} Ko`;
  }
  $('mediaInfo').textContent = info;
}

function bindForm() {
  const on = (id, event, fn) => $(id).addEventListener(event, fn);

  on('bg', 'input', (e) => { scene.bg = e.target.value; renderMediaFrames(); });
  on('textShow', 'change', (e) => { scene.text.show = e.target.checked; });
  on('textContent', 'input', (e) => { scene.text.content = e.target.value; textX = W; });
  on('textColor', 'input', (e) => { scene.text.color = e.target.value; });
  on('speed', 'input', (e) => { scene.text.speed = Number(e.target.value); updateOutputs(); });
  on('brightness', 'input', (e) => { scene.brightness = Number(e.target.value); updateOutputs(); });
  on('flip', 'change', (e) => { scene.flip = e.target.checked; });
  on('stayOnline', 'change', (e) => { scene.stayOnline = e.target.checked; });
  document.querySelectorAll('input[name="size"]').forEach((el) =>
    el.addEventListener('change', () => { scene.text.size = Number(el.value); textX = W; }));
  document.querySelectorAll('input[name="pos"]').forEach((el) =>
    el.addEventListener('change', () => { scene.text.position = el.value; }));
  document.querySelectorAll('input[name="fit"]').forEach((el) =>
    el.addEventListener('change', renderMediaFrames));

  on('file', 'change', async (e) => {
    const file = e.target.files[0];
    e.target.value = '';
    if (!file) return;
    setMsg('Lecture du fichier…');
    try {
      if (file.type === 'image/gif') {
        media = { kind: 'gif', name: file.name, source: await loadGif(file) };
      } else if (file.type.startsWith('image/')) {
        media = { kind: 'image', name: file.name, source: await loadImage(file) };
      } else if (file.type.startsWith('video/')) {
        const video = await openVideo(file);
        const len = Math.min(3, Math.max(1, Math.floor(video.duration * 2) / 2 || 1));
        $('vStart').max = Math.max(0, video.duration - 1).toFixed(1);
        $('vStart').value = 0;
        $('vLen').value = len;
        media = { kind: 'video', name: file.name, video, source: [] };
        await reextractVideo();
      } else {
        throw new Error('Format non pris en charge.');
      }
      renderMediaFrames();
      setMsg('');
    } catch (err) {
      setMsg(err.message || 'Impossible de lire ce fichier.', true);
    }
    updateMediaUi();
  });

  on('clearMedia', 'click', () => {
    media = null;
    resetPlayback();
    updateMediaUi();
  });

  let videoTimer = null;
  const onVideoRange = () => {
    $('vStartOut').textContent = `${Number($('vStart').value).toFixed(1)} s`;
    $('vLenOut').textContent = `${$('vLen').value} s`;
    clearTimeout(videoTimer);
    videoTimer = setTimeout(async () => {
      await reextractVideo();
      renderMediaFrames();
      updateMediaUi();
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

async function reextractVideo() {
  if (!media || media.kind !== 'video') return;
  const start = Number($('vStart').value);
  const len = Math.min(Number($('vLen').value), Math.max(0.5, media.video.duration - start));
  $('vStartOut').textContent = `${start.toFixed(1)} s`;
  $('vLenOut').textContent = `${$('vLen').value} s`;
  media.source = await extractVideo(media.video, start, len);
}

// ---------- envoi ----------

async function send() {
  const button = $('send');
  button.disabled = true;
  $('progress').hidden = true;
  try {
    let mediaRef = null;
    if (media) {
      if (media.dirty || !media.hash) {
        setMsg('Conversion pour l’écran…');
        await new Promise((r) => setTimeout(r, 30)); // laisse le message s'afficher
        const bytes = encodeHcf(media.frames, media.delays);
        $('progress').hidden = false;
        setMsg(`Envoi du média (${(bytes.length / 1e6).toFixed(1)} Mo)…`);
        const res = await uploadAsset(bytes, (p) => { $('progressBar').style.width = `${Math.round(p * 100)}%`; });
        media.hash = res.hash;
        media.dirty = false;
      }
      mediaRef = { hash: media.hash };
    }
    setMsg('Envoi…');
    const payload = { ...scene, text: { ...scene.text, content: toAscii(scene.text.content) }, media: mediaRef };
    const status = await api('PUT', 'scene', payload);
    showStatus(status);
    await waitForSync(status.version);
  } catch (err) {
    setMsg(err.message || 'Échec de l’envoi.', true);
  } finally {
    button.disabled = false;
    $('progress').hidden = true;
    $('progressBar').style.width = '0';
  }
}

async function waitForSync(version) {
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

// ---------- statut ----------

function batteryText(st) {
  if (st.charging) return 'USB';
  if (!st.battery) return '';
  // Courbe approximative d'une LiPo : 3,3 V vide, 4,15 V pleine.
  const pct = Math.round(Math.min(100, Math.max(0, ((st.battery - 3300) / (4150 - 3300)) * 100)));
  return `${pct} %`;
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
  lastStatus = st;
  $('status').hidden = false;
  $('statusDot').classList.toggle('on', st.online);
  $('statusText').textContent = st.online ? 'en ligne' : `hors ligne · ${ago(st.lastSeen)}`;
  $('battery').textContent = batteryText(st);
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
      return;
    }
    throw err;
  }
  showStatus(st);
  const s = st.scene;
  Object.assign(scene, { bg: s.bg, brightness: s.brightness, flip: s.flip, stayOnline: s.stayOnline });
  Object.assign(scene.text, s.text);
  fillForm();
  if (s.media) {
    $('mediaInfo').textContent = 'Chargement du média actuel…';
    const decoded = decodeHcf(await api('GET', `asset/${s.media.hash}`));
    media = { kind: 'remote', frames: decoded.frames, delays: decoded.delays, hash: s.media.hash, dirty: false };
    resetPlayback();
  }
  updateMediaUi();
}

function showPairing() {
  $('pair').hidden = false;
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

function start() {
  if (!device) {
    showPairing();
    return;
  }
  $('editor').hidden = false;
  fillForm();
  bindForm();
  updateMediaUi();
  requestAnimationFrame(tick);
  loadCurrent().catch((err) => setMsg(err.message, true));
  setInterval(refreshStatus, 10000);
}

start();
