// Rendu d'une apparence dans le navigateur : l'aperçu montre exactement ce que fera la barrette.
//
// Jumeau de firmware/src/render.h (même police, mêmes largeurs, même mise en page, mêmes effets) :
// toute modification se fait des deux côtés.
'use strict';

const W = 320;
const H = 170;

function makeCanvas(w, h) {
  const c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  return c;
}

const hash32 = (x) => {
  x = Math.imul(x ^ (x >>> 16), 0x7feb352d);
  x = Math.imul(x ^ (x >>> 15), 0x846ca68b);
  return (x ^ (x >>> 16)) >>> 0;
};
const seeded = (i, k) => (hash32(i * 31 + k * 1009 + 7) & 0xffff) / 65535;
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));

// ---------- texte ----------

// Tailles S, M, L, XL. La barrette dessine la XL en agrandissant la L.
const FACES = { 1: { px: 26, cap: 18 }, 2: { px: 38, cap: 27 }, 3: { px: 52, cap: 37 }, 4: { px: 96, cap: 68 } };
const XL_SCALE = 96 / 52;
const FONT = (px) => `700 ${px}px Geist, "Helvetica Neue", Arial, sans-serif`;

// Caractères de la police de la barrette (même liste que firmware/tools/make_fonts.py).
const SUPPORTED = /^[\x20-\x7e\u00a0-\u00ac\u00ae-\u00ff\u0152\u0153\u2013\u2014\u2018\u2019\u201c\u201d\u2022\u2026\u20ac]+$/;
const PICTO = /\p{Extended_Pictographic}|\p{Regional_Indicator}|\u20e3/u;
const MAX_EMOJI = 12; // dessins différents par apparence

// Texte tel qu'il part vers la barrette. Une espace insécable garde « Noël ! » d'un seul tenant.
const cleanText = (s) =>
  String(s ?? '').normalize('NFC').replace(/\r/g, '').replace(/[\u202f\t]/g, ' ')
    .replace(/ (?=[!?:;»])/g, '\u00a0').replace(/« /g, '«\u00a0');

const segmenter = window.Intl && Intl.Segmenter ? new Intl.Segmenter('fr', { granularity: 'grapheme' }) : null;
const graphemes = (s) => (segmenter ? Array.from(segmenter.segment(s), (x) => x.segment) : Array.from(s));

// Découpe un texte en lettres de la police et en dessins (emojis, mots dans une autre écriture).
function tokenize(text) {
  const out = [];
  for (const g of graphemes(text)) {
    if (g === '\n' || SUPPORTED.test(g)) out.push(...Array.from(g, (ch) => ({ ch })));
    else {
      const last = out[out.length - 1];
      const picto = PICTO.test(g);
      if (!picto && last && last.word && Array.from(last.pic).length < 8) last.pic += g;
      else out.push({ pic: g, word: !picto });
    }
  }
  return out;
}

// Dessine un emoji (ou un mot) à la taille du texte, comme il sera envoyé à la barrette.
const pics = new Map();
const PIC_PX = { 1: 24, 2: 34, 3: 46, 4: 46 };
function picture(key, size, color) {
  const px = PIC_PX[size];
  const id = `${px}|${color}|${key}`;
  if (pics.has(id)) return pics.get(id);
  if (pics.size > 400) pics.clear();
  const g = makeCanvas(1, 1).getContext('2d');
  g.font = `700 ${px}px Geist, sans-serif`;
  const m = g.measureText(key);
  const left = Math.max(0, m.actualBoundingBoxLeft), up = m.actualBoundingBoxAscent;
  const w0 = Math.max(1, left + Math.max(m.actualBoundingBoxRight, 1)), h0 = Math.max(1, up + m.actualBoundingBoxDescent);
  const k = Math.min(px / h0, (px * 4) / w0, 1.15);
  const c = makeCanvas(clamp(Math.ceil(w0 * k), 1, 250), px);
  const d = c.getContext('2d');
  d.font = g.font;
  d.fillStyle = color;
  d.translate(0, (px - h0 * k) / 2);
  d.scale(k, k);
  d.fillText(key, left, up);
  const pic = { canvas: c, w: c.width, h: c.height };
  pics.set(id, pic);
  return pic;
}

// Au format de la barrette : largeur, hauteur, puis les pixels en ARGB4444, le tout en base64.
function pictureData(pic) {
  if (pic.data) return pic.data;
  const px = pic.canvas.getContext('2d').getImageData(0, 0, pic.w, pic.h).data;
  const out = new Uint8Array(2 + pic.w * pic.h * 2);
  out[0] = pic.w;
  out[1] = pic.h;
  for (let i = 0; i < pic.w * pic.h; i++) {
    const [r, g, b, a] = [0, 1, 2, 3].map((n) => Math.round(px[i * 4 + n] / 17));
    out[2 + i * 2] = (g << 4) | b;
    out[3 + i * 2] = (a << 4) | r;
  }
  let bin = '';
  for (let i = 0; i < out.length; i += 4096) bin += String.fromCharCode(...out.subarray(i, i + 4096));
  pic.data = btoa(bin);
  return pic.data;
}

// Tous les dessins d'une apparence, les plus longs d'abord (« 👨‍👩‍👧 » avant « 👨 »).
function slidePictures(slide) {
  const texts = slide.kind === 'text' ? [slide.text.content] : slide.kind === 'countdown' ? [slide.countdown.label, slide.countdown.done] : [];
  const keys = new Set(texts.flatMap((t) => tokenize(cleanText(t))).filter((t) => t.pic).map((t) => t.pic));
  return [...keys].sort((a, b) => b.length - a.length).slice(0, MAX_EMOJI);
}

const measureCtx = makeCanvas(1, 1).getContext('2d');
let advances = {};
function rawAdvance(px, ch) {
  const id = `${px}${ch}`;
  if (!(id in advances)) {
    measureCtx.font = FONT(px);
    advances[id] = Math.floor(measureCtx.measureText(ch).width + 0.5);
  }
  return advances[id];
}
const DIGITS = [...'0123456789'];
// Largeur d'une lettre : arrondie au pixel, et la même pour tous les chiffres.
function advance(size, ch) {
  const px = FACES[Math.min(3, size)].px;
  const a = ch >= '0' && ch <= '9' ? Math.max(...DIGITS.map((d) => rawAdvance(px, d))) : rawAdvance(px, ch);
  return size === 4 ? Math.floor(a * XL_SCALE + 0.5) : a;
}
function tokenWidth(size, t, color) {
  if (!t.pic) return advance(size, t.ch);
  return Math.floor(picture(t.pic, size, color).w * (size === 4 ? XL_SCALE : 1) + 0.5) + 2;
}
const runWidth = (size, tokens, color) => tokens.reduce((n, t) => n + tokenWidth(size, t, color), 0);

// ---------- mise en page ----------

const TEXT_Y = { top: 30, center: 85, bottom: 140 };
const MAX_LINES = 6;
const lineHeight = (size) => Math.floor(FACES[size].px * 1.12 + 0.5);
const half = (n) => Math.floor(n / 2);

function splitTokens(tokens, sep) {
  const out = [[]];
  for (const t of tokens) {
    if (t.ch === sep) out.push([]);
    else out[out.length - 1].push(t);
  }
  return out;
}

function layoutTry(tokens, size, small, textY, color) {
  const room = W - 16;
  const lines = [];
  let fits = true;
  const push = (toks, sz) => { if (lines.length < MAX_LINES) lines.push({ tokens: toks, size: sz }); else fits = false; };
  splitTokens(tokens, '\n').forEach((para, i) => {
    const sz = i === small ? Math.max(1, size - 1) : size;
    let line = [];
    for (const word of splitTokens(para, ' ')) {
      const next = line.length ? [...line, { ch: ' ' }, ...word] : word;
      if (line.length && runWidth(sz, next, color) > room) {
        push(line, sz);
        line = word;
      } else line = next;
    }
    push(line, sz);
  });
  let h = 0;
  lines.forEach((l, i) => {
    l.w = runWidth(l.size, l.tokens, color);
    if (l.w > room) fits = false;
    if (i) h += half(lineHeight(lines[i - 1].size) + lineHeight(l.size));
  });
  const top = half(FACES[lines[0].size].cap), bottom = half(FACES[lines[lines.length - 1].size].cap);
  const block = top + h + bottom;
  if (block > H - 12) fits = false;
  const cy = clamp(textY, Math.min(half(block) + 8, H / 2), Math.max(H - 8 - half(block), H / 2));
  let y = cy - half(block) + top;
  lines.forEach((l, i) => {
    if (i) y += half(lineHeight(lines[i - 1].size) + lineHeight(l.size));
    l.y = y;
  });
  return { lines, fits };
}

// Texte qui défile : une ligne. Texte fixe : coupé en lignes, et réduit s'il ne tient pas.
function layoutText(slide, text, wanted, scroll, textY) {
  const color = slide.text.color;
  if (scroll) {
    const tokens = tokenize(text.replace(/\n/g, ' '));
    const edge = half(FACES[wanted].cap) + 8;
    return [{ tokens, size: wanted, w: runWidth(wanted, tokens, color), y: clamp(textY, edge, H - edge) }];
  }
  const tokens = tokenize(text);
  const small = !text.includes('\n') ? -1 : slide.kind === 'clock' ? 1 : slide.kind === 'countdown' ? 0 : -1;
  let res;
  for (let size = wanted; size >= 1; size--) {
    res = layoutTry(tokens, size, small, textY, color);
    if (res.fits) break;
  }
  return res.lines;
}

function drawChar(ctx, size, ch, x, base, color) {
  const px = FACES[size].px;
  ctx.font = FONT(px);
  ctx.fillStyle = color;
  const shift = ch >= '0' && ch <= '9' ? half(advance(size, ch) - Math.round(rawAdvance(px, ch))) : 0;
  ctx.fillText(ch, x + shift, base);
}

function drawLine(ctx, slide, l, x, effect, shadow, now, since, first, total) {
  if (effect === 'blink' && Math.floor(now / 450) % 2) return;
  const color = slide.text.color;
  const y = l.y - (effect === 'bounce' ? Math.floor(Math.abs(Math.sin(now / 220)) * 14) : 0);
  const limit = effect === 'typewriter' ? Math.floor((now - since) / 110) % (total + 20) : Infinity;
  const capHalf = half(FACES[l.size].cap + 1);
  const edge = color === '#000000' ? '#fff' : '#000';
  ctx.textBaseline = 'alphabetic';
  ctx.textAlign = 'left';
  for (let pass = shadow || effect === 'outline' ? 0 : 1; pass < 2; pass++) {
    let cx = x;
    l.tokens.forEach((t, k) => {
      const i = first + k;
      const w = tokenWidth(l.size, t, color);
      if (i < limit && cx < W && cx + w > -40) {
        const cy = y + (effect === 'wave' ? Math.trunc(Math.sin(now / 180 + i * 0.55) * 9) : 0);
        const base = cy + capHalf;
        if (t.pic) {
          if (pass) {
            const p = picture(t.pic, l.size, color), z = l.size === 4 ? XL_SCALE : 1;
            ctx.drawImage(p.canvas, cx + 1, cy - half(p.h * z), p.w * z, p.h * z);
          }
        } else if (pass) {
          drawChar(ctx, l.size, t.ch, cx, base, effect === 'rainbow' ? hsl(i * 24 + now / 8) : color);
        } else if (effect === 'outline') {
          for (const dx of [-2, 0, 2]) for (const dy of [-2, 0, 2]) if (dx || dy) drawChar(ctx, l.size, t.ch, cx + dx, base + dy, edge);
        } else {
          drawChar(ctx, l.size, t.ch, cx + 2, base + 2, '#000');
        }
      }
      cx += w;
    });
  }
}

function drawLayout(ctx, slide, lines, left, effect, shadow, now, since) {
  const total = lines.reduce((n, l) => n + l.tokens.length, 0);
  let first = 0;
  for (const l of lines) {
    drawLine(ctx, slide, l, left ?? half(W - l.w), effect, shadow, now, since, first, total);
    first += l.tokens.length;
  }
}

// ---------- fonds animés ----------

function drawFx(ctx, fx, now) {
  const t = now / 1000;
  const cycle = (i, k, speed) => (seeded(i, k) + t * speed) % 1;
  const rect = (x, y, w, h, c) => { ctx.fillStyle = c; ctx.fillRect(Math.trunc(x), Math.trunc(y), w, h); };
  if (fx === 'snow') {
    for (let i = 0; i < 48; i++) {
      const s = 2 + (i % 3);
      rect(seeded(i, 1) * W + Math.sin(t * 1.1 + seeded(i, 2) * 6.28) * 9, cycle(i, 3, 0.07 + s * 0.025) * (H + 10) - 5, s, s, s === 2 ? '#becde1' : '#fff');
    }
  } else if (fx === 'stars') {
    for (let i = 0; i < 44; i++) {
      const a = 0.5 + 0.5 * Math.sin(t * (1.2 + seeded(i, 1) * 2) + seeded(i, 2) * 6.28);
      const c = `rgb(${60 + 195 * a} ${56 + 177 * a} ${84 + 84 * a})`;
      const x = Math.trunc(seeded(i, 3) * W), y = Math.trunc(seeded(i, 4) * H), r = a > 0.75 ? 2 : a > 0.35 ? 1 : 0;
      rect(x - r, y, 2 * r + 1, 1, c);
      rect(x, y - r, 1, 2 * r + 1, c);
    }
  } else if (fx === 'confetti') {
    const C = ['#ff5c8a', '#ffd84a', '#4fd1ff', '#7dff8a', '#c38bff'];
    for (let i = 0; i < 46; i++) {
      const w = 1 + Math.trunc(Math.abs(Math.sin(t * 3 + i)) * 6);
      rect(Math.trunc(seeded(i, 1) * W + Math.sin(t * 1.6 + i) * 8) - half(w), cycle(i, 2, 0.16 + seeded(i, 3) * 0.12) * (H + 12) - 6, w, 5, C[i % 5]);
    }
  } else if (fx === 'hearts') {
    for (let i = 0; i < 12; i++) {
      const s = 2 + (i % 3);
      const x = Math.trunc(seeded(i, 1) * (W - 7 * s) + Math.sin(t * 1.3 + i) * 7);
      const y = Math.trunc((1 - cycle(i, 2, 0.09 + seeded(i, 3) * 0.07)) * (H + 30)) - 26;
      heartPx(ctx, x, y, s, i % 2 ? '#ff4f7b' : '#ff9ab3');
    }
  } else if (fx === 'bubbles') {
    for (let i = 0; i < 18; i++) {
      const r = 4 + Math.trunc(seeded(i, 1) * 11);
      const x = Math.trunc(seeded(i, 2) * W + Math.sin(t * 0.9 + i * 2) * 10);
      const y = Math.trunc((1 - cycle(i, 3, 0.05 + seeded(i, 4) * 0.08)) * (H + 40)) - 20;
      ctx.strokeStyle = '#78c8ff';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.arc(x + 0.5, y + 0.5, r, 0, 7);
      ctx.stroke();
      rect(x - half(r), y - half(r), 2, 2, '#fff');
    }
  } else if (fx === 'matrix') {
    ctx.font = '600 15px Geist, sans-serif';
    ctx.textBaseline = 'alphabetic';
    ctx.textAlign = 'left';
    for (let c = 0; c < 23; c++) {
      const head = Math.trunc(cycle(c, 1, 0.18 + seeded(c, 2) * 0.22) * 21);
      for (let k = 0; k < 9; k++) {
        const row = head - k;
        if (row < 0 || row > 11) continue;
        ctx.fillStyle = k === 0 ? '#d2ffdc' : `rgb(0 ${255 - k * 26} ${70 - k * 6})`;
        ctx.fillText(String.fromCharCode(33 + (hash32(c * 97 + row * 13 + Math.trunc(t * 3 + c) * 7) % 60)), 2 + c * 14, 13 + row * 14);
      }
    }
  } else if (fx === 'aurora') {
    for (let y = 0; y < H; y += 2) {
      const a = Math.sin(y / 34 + t * 0.7) + Math.sin(y / 19 - t * 0.45);
      rect(0, y, W, 2, `hsl(${Math.trunc(210 + a * 55)} 100% ${(0.42 + 0.13 * Math.sin(y / 27 - t)) * 50}%)`);
    }
  }
}

// ---------- cadres ----------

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
function heartPx(ctx, x, y, s, c) {
  const HEART = ['0110110', '1111111', '1111111', '0111110', '0011100', '0001000'];
  ctx.fillStyle = c;
  HEART.forEach((row, r) => [...row].forEach((v, k) => v === '1' && ctx.fillRect(x + k * s, y + r * s, s, s)));
}
function roundRect(ctx, x, y, w, h, r, color, lw = 1) {
  ctx.strokeStyle = color;
  ctx.lineWidth = lw;
  ctx.beginPath();
  ctx.roundRect(x + lw / 2, y + lw / 2, w - lw, h - lw, r);
  ctx.stroke();
}
function drawFrameTheme(ctx, theme, now) {
  ctx.save();
  if (theme === 'neon') {
    const c = hsl(now / 20);
    ctx.shadowColor = c;
    ctx.shadowBlur = 10;
    roundRect(ctx, 5, 5, W - 10, H - 10, 12, c, 3);
    ctx.shadowBlur = 0;
    roundRect(ctx, 8, 8, W - 16, H - 16, 10, '#fff', 1);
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
    roundRect(ctx, 3, 3, W - 6, H - 6, 0, '#d4a74a', 3);
    roundRect(ctx, 9, 9, W - 18, H - 18, 0, '#ffe296', 1);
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
    roundRect(ctx, 6, 6, W - 12, H - 12, 6, '#284628', 1);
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
    roundRect(ctx, 4, 4, W - 8, H - 8, 12, pink, 2);
    const s = Math.floor(now / 400) % 2 ? 3 : 2;
    heartPx(ctx, 4, 4, s, pink); heartPx(ctx, W - 4 - s * 7, 4, s, pink);
    heartPx(ctx, 4, H - 4 - s * 6, s, pink); heartPx(ctx, W - 4 - s * 7, H - 4 - s * 6, s, pink);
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

// ---------- transitions ----------

const TRANS_MS = 520;
const TRANSITION_LIST = ['fade', 'push', 'wipe', 'blinds', 'checker', 'iris', 'glitch', 'flash'];

function applyTransition(g, kind, prevCanvas, nextCanvas, p) {
  const e = p < 0.5 ? 4 * p * p * p : 1 - Math.pow(-2 * p + 2, 3) / 2;
  g.save();
  g.drawImage(prevCanvas, 0, 0);
  switch (kind) {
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

// ---------- heure et décompte ----------

const CELEBRATE_S = 60;
const DAYS_FR = ['dim', 'lun', 'mar', 'mer', 'jeu', 'ven', 'sam'];
const MONTHS_FR = ['jan', 'fév', 'mars', 'avr', 'mai', 'juin', 'juil', 'août', 'sept', 'oct', 'nov', 'déc'];
const pad2 = (n) => String(n).padStart(2, '0');

// Décalage de l'horloge de l'aperçu, pour « Voir le passage à zéro » (la barrette n'est pas concernée).
let previewShift = 0;
const nowSec = () => Date.now() / 1000 + previewShift;

function slideText(slide) {
  if (slide.kind === 'clock') {
    const d = new Date();
    const time = `${pad2(d.getHours())}:${pad2(d.getMinutes())}${slide.clock.seconds ? `:${pad2(d.getSeconds())}` : ''}`;
    return slide.clock.date ? `${time}\n${DAYS_FR[d.getDay()]} ${d.getDate()} ${MONTHS_FR[d.getMonth()]}` : time;
  }
  if (slide.kind === 'countdown') {
    const c = slide.countdown;
    const label = cleanText(c.label);
    const left = Math.ceil(c.target - nowSec());
    if (!c.target || left <= 0) return cleanText(c.done) || label;
    const d = Math.floor(left / 86400), h = Math.floor(left / 3600) % 24, m = Math.floor(left / 60) % 60, sec = left % 60;
    const v = d > 0
      ? [`${d}j`, `${pad2(h)}h`, `${pad2(m)}m`, ...(c.seconds ? [`${pad2(sec)}s`] : [])].join('\u00a0')
      : `${pad2(h)}:${pad2(m)}:${pad2(sec)}`;
    return label ? `${label}\n${v}` : v;
  }
  return cleanText(slide.text.content);
}

function drawFireworks(ctx, ms) {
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
function drawFinale(ctx, slide, now, since) {
  if (slide.kind !== 'countdown' || !slide.countdown.target) return false;
  const t = nowSec();
  const left = Math.ceil(slide.countdown.target - t);
  if (left > 10 || left <= -CELEBRATE_S) return false;
  const ms = Math.floor((1000 - (((slide.countdown.target - t) * 1000) % 1000)) % 1000);
  if (left > 0) {
    const [line] = layoutText(slide, String(left), 4, false, H / 2);
    const x = half(W - line.w), base = H / 2 + half(FACES[line.size].cap + 1) - (ms < 150 ? 6 : 0);
    ctx.textBaseline = 'alphabetic';
    ctx.textAlign = 'left';
    for (const [dx, c] of [[3, '#000'], [0, ms < 120 ? '#fff' : hsl(left * 36)]]) {
      let cx = x + dx;
      for (const { ch } of line.tokens) {
        drawChar(ctx, line.size, ch, cx, base + dx, c);
        cx += advance(line.size, ch);
      }
    }
    if (ms < 120) { ctx.strokeStyle = '#fff'; ctx.lineWidth = 1; ctx.strokeRect(4.5, 4.5, W - 9, H - 9); }
    return true;
  }
  drawFireworks(ctx, (t - slide.countdown.target) * 1000);
  const msg = cleanText(slide.countdown.done) || cleanText(slide.countdown.label);
  drawLayout(ctx, slide, layoutText(slide, msg, 3, false, H / 2), null, Math.floor(now / 3000) % 2 ? 'rainbow' : 'wave', true, now, since);
  return true;
}

// ---------- lecture d'une apparence ----------

class Player {
  constructor(canvas) {
    this.ctx = canvas.getContext('2d');
    this.reset();
  }

  reset() {
    this.frame = 0;
    this.frameTime = 0;
    this.textX = W;
    this.since = performance.now();
    this.key = '';
  }

  // still : image fixe pour une vignette (un texte qui défile commence au bord gauche).
  draw(slide, dt, now, still = false) {
    const { ctx } = this;
    ctx.fillStyle = slide.bg;
    ctx.fillRect(0, 0, W, H);
    const media = slide.media;
    const frames = media && media.frames && media.frames.length ? media.frames : null;
    if (frames) {
      this.frame %= frames.length;
      if (frames.length > 1 && !still) {
        this.frameTime += dt;
        while (this.frameTime >= media.delays[this.frame]) {
          this.frameTime -= media.delays[this.frame];
          this.frame = (this.frame + 1) % frames.length;
        }
      }
      ctx.drawImage(frames[this.frame], 0, 0);
    }
    const fx = slide.fx && slide.fx !== 'none' ? slide.fx : null;
    if (fx && !(frames && fx === 'aurora')) drawFx(ctx, fx, now);
    if (slide.frame && slide.frame !== 'none') drawFrameTheme(ctx, slide.frame, now);
    if (!still && drawFinale(ctx, slide, now, this.since)) return;

    const t = slide.text;
    const text = slideText(slide);
    if (!t.show || !text) return;
    const key = JSON.stringify([slide.kind, text, t.size, t.speed > 0, t.position, t.color]);
    if (key !== this.key) {
      this.key = key;
      this.lines = layoutText(slide, text, t.size, t.speed > 0, TEXT_Y[t.position]);
    }
    let left = null;
    if (t.speed > 0) {
      if (still) this.textX = this.lines[0].w <= W - 16 ? half(W - this.lines[0].w) : 10;
      else {
        this.textX -= (t.speed * dt) / 1000;
        if (this.textX < -this.lines[0].w) this.textX = W;
      }
      left = Math.trunc(this.textX);
    }
    const effect = still && ['blink', 'typewriter'].includes(t.effect) ? 'none' : t.effect;
    drawLayout(ctx, slide, this.lines, left, effect, Boolean(frames || fx), now, this.since);
  }
}

// La police doit être chargée avant la première mesure, sinon la mise en page serait faite avec une autre.
const fontsReady = Promise.race([
  Promise.all([document.fonts.load('700 52px Geist', 'Aé'), document.fonts.load('600 15px Geist', 'A')]).catch(() => {}),
  new Promise((r) => setTimeout(r, 3000)),
]).then(() => { advances = {}; pics.clear(); });
