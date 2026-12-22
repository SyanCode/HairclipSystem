#!/usr/bin/env python3
"""Fabrique firmware/src/fonts.h à partir de la police du site (Geist), accents compris.

À relancer seulement si la police, les tailles ou les caractères changent :
    pip install fonttools brotli pillow && python3 firmware/tools/make_fonts.py
Le résultat est versionné : la compilation du firmware n'a besoin de rien de tout ça.
"""
import io
import os

from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
SRC = os.path.join(ROOT, "public", "fonts", "geist.woff2")
OUT = os.path.join(ROOT, "firmware", "src", "fonts.h")

# Même liste que SUPPORTED dans public/render.js.
CHARS = [*range(0x20, 0x7F), *(c for c in range(0xA0, 0x100) if c != 0xAD),
         0x152, 0x153, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x20AC]
# Nom, taille en pixels, graisse. UI : menus et textes d'aide.
FACES = [("UI", 15, 600), ("S", 26, 700), ("M", 38, 700), ("L", 52, 700)]


def build(name, px, weight):
    font = instantiateVariableFont(TTFont(SRC), {"wght": weight})
    font.flavor = None
    upem = font["head"].unitsPerEm
    cmap, hmtx = font.getBestCmap(), font["hmtx"]
    buf = io.BytesIO()
    font.save(buf)
    buf.seek(0)
    pil = ImageFont.truetype(buf, px, layout_engine=ImageFont.Layout.BASIC)
    adv = lambda c: int(hmtx[cmap[c]][0] * px / upem + 0.5)
    digit = max(adv(c) for c in range(0x30, 0x3A))  # chiffres à largeur fixe : l'heure ne tremble pas
    bits, glyphs = bytearray(), []
    for c in CHARS:
        a = digit if 0x30 <= c <= 0x39 else adv(c)
        x0, y0, x1, y1 = pil.getbbox(chr(c), anchor="ls")
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        shift = (a - adv(c)) // 2
        glyphs.append((len(bits), c, w, h, x0 + shift, y0, a))
        if not w or not h:
            glyphs[-1] = (len(bits), c, 0, 0, 0, 0, a)
            continue
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((-x0, -y0), chr(c), font=pil, fill=255, anchor="ls")
        px4 = [(v * 15 + 127) // 255 for v in img.tobytes()]
        # Compression par plages : un octet = niveau de gris (4 bits hauts), longueur - 1 (4 bits bas).
        i = 0
        while i < len(px4):
            n = 1
            while n < 16 and i + n < len(px4) and px4[i + n] == px4[i]:
                n += 1
            bits.append(px4[i] << 4 | n - 1)
            i += n
    cap = round(font["OS/2"].sCapHeight * px / upem)
    out = [f"static const uint8_t FONT_{name}_BITS[] PROGMEM = {{{','.join(map(str, bits))}}};",
           f"static const Glyph FONT_{name}_GLYPHS[] PROGMEM = {{"]
    out += ["  " + ",".join(f"{{{','.join(map(str, g))}}}" for g in glyphs[i:i + 6]) + "," for i in range(0, len(glyphs), 6)]
    out += ["};", f"static const Face FACE_{name} = {{{px}, {cap}, {len(glyphs)}, FONT_{name}_GLYPHS, FONT_{name}_BITS}};", ""]
    print(f"{name} : {px} px, capitales {cap} px, {len(glyphs)} caractères, {len(bits)} octets")
    return out


lines = ["// Généré par tools/make_fonts.py : ne pas modifier.",
         "// Geist (Vercel, licence SIL OFL 1.1, voir public/fonts/LICENSE.txt), 16 niveaux de gris, compressée par plages.",
         "#pragma once", "#include <stdint.h>", "",
         "struct Glyph { uint32_t off; uint16_t cp; uint8_t w, h; int8_t x, y; uint8_t adv; };  // x, y : depuis la ligne de base",
         "struct Face { uint8_t px, cap; uint16_t count; const Glyph *glyphs; const uint8_t *bits; };", ""]
for f in FACES:
    lines += build(*f)
with open(OUT, "w") as fh:
    fh.write("\n".join(lines))
