// Décodeur GIF minimal : renvoie chaque image déjà composée (gère transparence,
// entrelacement et méthodes de « disposal »). Pas de dépendance.
'use strict';

function decodeGif(buffer) {
  const bytes = new Uint8Array(buffer);
  let p = 0;
  const u8 = () => bytes[p++];
  const u16 = () => {
    const v = bytes[p] | (bytes[p + 1] << 8);
    p += 2;
    return v;
  };
  const readTable = (size) => {
    const table = bytes.subarray(p, p + size * 3);
    p += size * 3;
    return table;
  };
  const readSubBlocks = () => {
    const chunks = [];
    let total = 0;
    for (let len = u8(); len > 0 && p <= bytes.length; len = u8()) {
      chunks.push(bytes.subarray(p, p + len));
      total += len;
      p += len;
    }
    const out = new Uint8Array(total);
    let o = 0;
    for (const c of chunks) {
      out.set(c, o);
      o += c.length;
    }
    return out;
  };

  const sig = String.fromCharCode(...bytes.subarray(0, 6));
  if (sig !== 'GIF87a' && sig !== 'GIF89a') throw new Error('Ce fichier n’est pas un GIF.');
  p = 6;
  const width = u16();
  const height = u16();
  const packed = u8();
  u8(); // couleur de fond (ignorée : on part d'un fond transparent)
  u8(); // ratio
  const globalTable = packed & 0x80 ? readTable(1 << ((packed & 7) + 1)) : null;

  const canvas = new Uint8ClampedArray(width * height * 4);
  const frames = [];
  let gce = { disposal: 0, delay: 100, transparent: -1 };
  let prev = null; // { disposal, rect, saved }

  while (p < bytes.length) {
    const block = u8();
    if (block === 0x3b) break; // fin
    if (block === 0x21) {
      const label = u8();
      if (label === 0xf9) {
        u8(); // taille du bloc (4)
        const flags = u8();
        const delay = u16() * 10;
        const transIndex = u8();
        u8(); // terminateur
        gce = {
          disposal: (flags >> 2) & 7,
          delay: delay < 20 ? 100 : delay,
          transparent: flags & 1 ? transIndex : -1,
        };
      } else {
        readSubBlocks();
      }
      continue;
    }
    if (block !== 0x2c) break; // bloc inconnu : on s'arrête proprement

    const left = u16();
    const top = u16();
    const w = u16();
    const h = u16();
    const imgFlags = u8();
    const table = imgFlags & 0x80 ? readTable(1 << ((imgFlags & 7) + 1)) : globalTable;
    const interlaced = (imgFlags & 0x40) !== 0;
    const minCodeSize = u8();
    const data = readSubBlocks();
    if (!table) throw new Error('GIF sans palette.');

    // Disposal de l'image précédente.
    if (prev) {
      if (prev.disposal === 2) clearRect(canvas, width, height, prev.rect);
      else if (prev.disposal === 3 && prev.saved) canvas.set(prev.saved);
    }
    const saved = gce.disposal === 3 ? canvas.slice() : null;

    const indices = lzwDecode(minCodeSize, data, w * h);
    const rows = interlaced ? interlaceOrder(h) : null;
    for (let y = 0; y < h; y++) {
      const destY = top + (rows ? rows[y] : y);
      if (destY >= height) continue;
      for (let x = 0; x < w; x++) {
        const destX = left + x;
        if (destX >= width) continue;
        const idx = indices[y * w + x];
        if (idx === gce.transparent) continue;
        const o = (destY * width + destX) * 4;
        canvas[o] = table[idx * 3];
        canvas[o + 1] = table[idx * 3 + 1];
        canvas[o + 2] = table[idx * 3 + 2];
        canvas[o + 3] = 255;
      }
    }

    frames.push({ pixels: canvas.slice(), delay: gce.delay });
    prev = { disposal: gce.disposal, rect: { left, top, w, h }, saved };
    gce = { disposal: 0, delay: 100, transparent: -1 };
  }

  if (!frames.length) throw new Error('GIF vide.');
  return { width, height, frames };
}

function clearRect(canvas, width, height, r) {
  for (let y = r.top; y < Math.min(height, r.top + r.h); y++) {
    for (let x = r.left; x < Math.min(width, r.left + r.w); x++) {
      canvas.fill(0, (y * width + x) * 4, (y * width + x) * 4 + 4);
    }
  }
}

// Ligne réelle de chaque ligne décodée d'un GIF entrelacé.
function interlaceOrder(h) {
  const rows = [];
  for (const [start, step] of [[0, 8], [4, 8], [2, 4], [1, 2]]) {
    for (let y = start; y < h; y += step) rows.push(y);
  }
  return rows;
}

function lzwDecode(minCodeSize, data, pixelCount) {
  const MAX = 4096;
  const out = new Uint8Array(pixelCount);
  const prefix = new Int16Array(MAX);
  const suffix = new Uint8Array(MAX);
  const stack = new Uint8Array(MAX + 1);
  const clear = 1 << minCodeSize;
  const eoi = clear + 1;
  for (let i = 0; i < clear; i++) suffix[i] = i;

  let codeSize = minCodeSize + 1;
  let codeMask = (1 << codeSize) - 1;
  let avail = clear + 2;
  let old = -1;
  let first = 0;
  let datum = 0;
  let bits = 0;
  let pi = 0;
  let op = 0;

  while (op < pixelCount) {
    while (bits < codeSize) {
      if (pi >= data.length) return out;
      datum |= data[pi++] << bits;
      bits += 8;
    }
    let code = datum & codeMask;
    datum >>= codeSize;
    bits -= codeSize;

    if (code === clear) {
      codeSize = minCodeSize + 1;
      codeMask = (1 << codeSize) - 1;
      avail = clear + 2;
      old = -1;
      continue;
    }
    if (code === eoi) break;
    if (old === -1) {
      out[op++] = suffix[code];
      old = code;
      first = code;
      continue;
    }
    if (code > avail) break; // flux corrompu

    const inCode = code;
    let sp = 0;
    if (code === avail) {
      stack[sp++] = first;
      code = old;
    }
    while (code > clear) {
      stack[sp++] = suffix[code];
      code = prefix[code];
    }
    first = suffix[code];
    stack[sp++] = first;

    if (avail < MAX) {
      prefix[avail] = old;
      suffix[avail] = first;
      avail++;
      if ((avail & codeMask) === 0 && avail < MAX) {
        codeSize++;
        codeMask = (1 << codeSize) - 1;
      }
    }
    old = inCode;
    while (sp > 0 && op < pixelCount) out[op++] = stack[--sp];
  }
  return out;
}

window.decodeGif = decodeGif;
