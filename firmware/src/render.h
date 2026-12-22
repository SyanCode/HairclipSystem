// Rendu d'une apparence : texte, fonds animés, cadres, transitions, feux d'artifice.
//
// Rien ici ne dépend du réseau ni de la flash : ce fichier se compile aussi sur ordinateur
// (firmware/test/) pour comparer l'écran à l'aperçu du site. L'aperçu, public/render.js, suit
// exactement les mêmes règles : toute modification se fait des deux côtés.
#pragma once
#include "fonts.h"

static const int SCREEN_W = 320;
static const int SCREEN_H = 170;
static const size_t FRAME_BYTES = SCREEN_W * SCREEN_H * 2;
static const int MAX_FRAMES = 48;
static const int MAX_SLIDES = 8;
static const int MAX_EMOJI = 12;

// Ce que la police n'a pas (emojis, autres écritures) arrive dessiné par le site, en ARGB4444.
struct Emoji {
  uint8_t w = 0, h = 0;
  uint16_t *px = nullptr;
};

struct Slide {
  uint16_t bg = TFT_BLACK;
  bool textShow = true;
  String text;
  uint16_t textColor = TFT_WHITE;
  int textSize = 2;  // 1 à 4 (S, M, L, XL)
  int speed = 60;    // pixels par seconde, 0 : fixe, mis en page sur plusieurs lignes
  int textY = 85;
  uint8_t kind = 0;    // 0 texte, 1 heure, 2 compte à rebours
  uint8_t effect = 0;  // 0 aucun, 1 arc-en-ciel, 2 clignote, 3 rebond, 4 vague, 5 machine à écrire, 6 contour
  uint8_t fx = 0;      // fond animé : 0 aucun, 1 neige, 2 étoiles, 3 confettis, 4 cœurs, 5 bulles, 6 matrix, 7 aurore
  bool clockSeconds = false;
  bool clockDate = false;
  time_t target = 0;   // fin du compte à rebours (secondes UTC)
  String cdLabel;      // « Noël dans »
  String cdDone;       // affiché une fois l'heure passée
  bool cdSeconds = false;  // décompte avec les secondes, même à plusieurs jours
  uint8_t frameTheme = 0;  // cadre : 0 aucun, 1 néon, 2 Noël, 3 doré, 4 guirlande, 5 pixel, 6 cœurs, 7 film, 8 arc-en-ciel
  Emoji emoji[MAX_EMOJI];  // dans le texte : caractères U+E000 et suivants
  int emojiCount = 0;
  String hash;
  uint8_t *frames = nullptr;  // images en PSRAM, déjà dans l'ordre d'octets du sprite
  int frameCount = 0;
  uint16_t delays[MAX_FRAMES];
};

static uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
  return x;
}
// Tirage stable entre 0 et 1, le même que dans l'aperçu du site.
static float seeded(int i, int k) { return (hash32(i * 31 + k * 1009 + 7) & 0xffff) / 65535.0f; }

static uint16_t rgb(int r, int g, int b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }

static uint16_t hue565(int h, float v = 1) {
  h = ((h % 360) + 360) % 360;
  int x = 255 * (60 - abs(h % 120 - 60)) / 60;
  int r = h < 60 ? 255 : h < 120 ? x : h < 240 ? 0 : h < 300 ? x : 255;
  int g = h < 60 ? x : h < 180 ? 255 : h < 240 ? x : 0;
  int b = h < 120 ? 0 : h < 180 ? x : h < 300 ? 255 : x;
  return rgb((int)(r * v), (int)(g * v), (int)(b * v));
}

// Octets du sprite : RGB565 « gros-boutiste ».
static inline uint16_t sw16(uint16_t v) { return (v >> 8) | (v << 8); }
static inline uint16_t mix565(uint16_t a, uint16_t b, int k) {  // k sur 32 : part de b
  int ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31;
  int rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  return ((ra + ((rb - ra) * k >> 5)) << 11) | ((ga + ((gb - ga) * k >> 5)) << 5) | (ba + ((bb - ba) * k >> 5));
}

// ---------------------------------------------------------------- texte
//
// Police Geist lissée, avec accents. Les positions se donnent au milieu (ou en haut) des capitales.

static const Face *const FACES[] = {&FACE_UI, &FACE_S, &FACE_M, &FACE_L};
static const float XL_SCALE = 96 / 52.0f;  // la taille XL agrandit la police L

static const Face &faceFor(int size) { return *FACES[size < 0 ? 0 : size > 3 ? 3 : size]; }
static float scaleFor(int size) { return size >= 4 ? XL_SCALE : 1; }
static int sizePx(int size) { return size >= 4 ? 96 : faceFor(size).px; }
static int sizeCap(int size) { return (int)(faceFor(size).cap * scaleFor(size) + 0.5f); }

// Caractère suivant d'un texte UTF-8 ; p avance. 0 à la fin.
static uint32_t nextCp(const char *&p) {
  uint8_t c = *p;
  if (!c) return 0;
  p++;
  int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  uint32_t cp = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
  while (more-- && (*p & 0xC0) == 0x80) cp = cp << 6 | (*p++ & 0x3F);
  return cp;
}

static const Glyph *findGlyph(const Face &f, uint32_t cp) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (f.glyphs[mid].cp == cp) return &f.glyphs[mid];
    if (f.glyphs[mid].cp < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return cp == '?' ? nullptr : findGlyph(f, '?');
}

// Sélecteurs de variante et liants des emojis : invisibles.
static bool silentCp(uint32_t cp) { return cp == 0xFE0F || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF); }

static const Emoji *emojiFor(const Slide *sl, uint32_t cp) {
  return sl && cp >= 0xE000 && cp < 0xE000u + sl->emojiCount ? &sl->emoji[cp - 0xE000] : nullptr;
}

static int cpWidth(int size, uint32_t cp, const Slide *sl) {
  float k = scaleFor(size);
  if (const Emoji *e = emojiFor(sl, cp)) return (int)(e->w * k + 0.5f) + 2;
  if (silentCp(cp)) return 0;
  const Glyph *g = findGlyph(faceFor(size), cp);
  return g ? (int)(g->adv * k + 0.5f) : 0;
}

static int textWidth(int size, const char *s, const Slide *sl = nullptr) {
  int w = 0;
  while (uint32_t cp = nextCp(s)) w += cpWidth(size, cp, sl);
  return w;
}

// Tampon de l'écran (créé une fois, au démarrage).
static inline uint16_t *screenBuf() {
  static uint16_t *buf = (uint16_t *)spr.getPointer();
  return buf;
}

static inline void blendPx(int x, int y, uint16_t color, int a15) {
  if (a15 <= 0 || x < 0 || y < 0 || x >= SCREEN_W || y >= SCREEN_H) return;
  uint16_t *p = screenBuf() + y * SCREEN_W + x;
  *p = a15 >= 15 ? sw16(color) : sw16(mix565(sw16(*p), color, (a15 * 34) >> 4));
}

// Un caractère. x : bord gauche ; base : ligne de base.
static void drawGlyph(int size, const Glyph *g, int x, int base, uint16_t color) {
  if (!g || !g->w) return;
  const Face &f = faceFor(size);
  static uint8_t px[72 * 72];
  int total = g->w * g->h;
  if (total > (int)sizeof(px)) return;
  const uint8_t *src = f.bits + g->off;
  for (int i = 0; i < total;) {
    uint8_t b = *src++;
    for (int n = (b & 15) + 1; n-- && i < total;) px[i++] = b >> 4;
  }
  float k = scaleFor(size);
  if (k == 1) {
    int x0 = x + g->x, y0 = base + g->y;
    if (x0 >= SCREEN_W || x0 + g->w <= 0) return;
    for (int j = 0; j < g->h; j++)
      for (int i = 0; i < g->w; i++) blendPx(x0 + i, y0 + j, color, px[j * g->w + i]);
    return;
  }
  // Agrandi : interpolation, puis contraste renforcé pour garder des bords nets.
  int x0 = x + (int)floorf(g->x * k), y0 = base + (int)floorf(g->y * k);
  int dw = (int)ceilf(g->w * k), dh = (int)ceilf(g->h * k);
  if (x0 >= SCREEN_W || x0 + dw <= 0) return;
  auto at = [&](int i, int j) { return i < 0 || j < 0 || i >= g->w || j >= g->h ? 0 : (int)px[j * g->w + i]; };
  for (int j = 0; j < dh; j++) {
    float v = (j + 0.5f) / k - 0.5f;
    int vi = (int)floorf(v);
    float fv = v - vi;
    for (int i = max(0, -x0); i < dw && x0 + i < SCREEN_W; i++) {
      float u = (i + 0.5f) / k - 0.5f;
      int ui = (int)floorf(u);
      float fu = u - ui;
      float a = (at(ui, vi) * (1 - fu) + at(ui + 1, vi) * fu) * (1 - fv) + (at(ui, vi + 1) * (1 - fu) + at(ui + 1, vi + 1) * fu) * fv;
      blendPx(x0 + i, y0 + j, color, (int)constrain((a - 7.5f) * 1.7f + 8, 0.0f, 15.0f));
    }
  }
}

static void drawEmoji(const Emoji &e, int size, int x, int yMid) {
  float k = scaleFor(size);
  int dw = (int)(e.w * k + 0.5f), dh = (int)(e.h * k + 0.5f), y0 = yMid - dh / 2;
  for (int j = 0; j < dh; j++)
    for (int i = max(0, -x - 1); i < dw && x + 1 + i < SCREEN_W; i++) {
      uint16_t c = e.px[min<int>(j / k, e.h - 1) * e.w + min<int>(i / k, e.w - 1)];
      blendPx(x + 1 + i, y0 + j, rgb((c >> 8 & 15) * 17, (c >> 4 & 15) * 17, (c & 15) * 17), c >> 12);
    }
}

// Texte simple des menus. datum : L (gauche), C (centre) ou R (droite) ; y : milieu des capitales.
static void uiText(const String &s, int x, int y, uint16_t color, int size = 0, char datum = 'L') {
  int w = datum == 'L' ? 0 : textWidth(size, s.c_str());
  x -= datum == 'C' ? w / 2 : datum == 'R' ? w : 0;
  int base = y + (sizeCap(size) + 1) / 2;
  const char *p = s.c_str();
  while (uint32_t cp = nextCp(p)) {
    drawGlyph(size, findGlyph(faceFor(size), cp), x, base, color);
    x += cpWidth(size, cp, nullptr);
  }
}

// ---------------------------------------------------------------- mise en page
//
// Texte qui défile : une seule ligne. Texte fixe : coupé en lignes, et réduit d'une taille ou plus
// s'il ne tient pas. L'heure avec la date, ou un décompte avec son texte, tiennent sur deux lignes.

static const int MAX_LINES = 6;
struct TextLine {
  String s;
  int size = 2, w = 0, y = 0;  // y : milieu des capitales
};
struct TextLayout {
  TextLine line[MAX_LINES];
  int count = 0;
};

static int lineHeight(int size) { return (int)(sizePx(size) * 1.12f + 0.5f); }

// Essaie une taille. small : ligne écrite une taille en dessous (-1 : aucune). Renvoie false si ça déborde.
static bool layoutTry(const Slide &sl, const String &txt, int size, int small, int textY, TextLayout &out) {
  const int room = SCREEN_W - 16;
  out.count = 0;
  bool fits = true;
  int start = 0, len = txt.length(), para = 0;
  while (start <= len) {
    int nl = txt.indexOf('\n', start);
    if (nl < 0) nl = len;
    String rest = txt.substring(start, nl);
    int sz = para == small ? max(1, size - 1) : size;
    String cur;
    int from = 0, n = rest.length();
    while (from <= n) {
      int sp = rest.indexOf(' ', from);
      if (sp < 0) sp = n;
      String word = rest.substring(from, sp);
      String next = cur.length() ? cur + " " + word : word;
      if (cur.length() && textWidth(sz, next.c_str(), &sl) > room) {
        if (out.count < MAX_LINES) {
          out.line[out.count].s = cur;
          out.line[out.count++].size = sz;
        } else fits = false;
        cur = word;
      } else {
        cur = next;
      }
      from = sp + 1;
    }
    if (out.count < MAX_LINES) {
      out.line[out.count].s = cur;
      out.line[out.count++].size = sz;
    } else fits = false;
    start = nl + 1;
    para++;
  }
  int h = 0;
  for (int i = 0; i < out.count; i++) {
    TextLine &l = out.line[i];
    l.w = textWidth(l.size, l.s.c_str(), &sl);
    if (l.w > room) fits = false;
    if (i) h += (lineHeight(out.line[i - 1].size) + lineHeight(l.size)) / 2;
  }
  int top = sizeCap(out.line[0].size) / 2, bottom = sizeCap(out.line[out.count - 1].size) / 2;
  int block = top + h + bottom;
  if (block > SCREEN_H - 12) fits = false;
  int cy = constrain(textY, min(block / 2 + 8, SCREEN_H / 2), max(SCREEN_H - 8 - block / 2, SCREEN_H / 2));
  int y = cy - block / 2 + top;
  for (int i = 0; i < out.count; i++) {
    if (i) y += (lineHeight(out.line[i - 1].size) + lineHeight(out.line[i].size)) / 2;
    out.line[i].y = y;
  }
  return fits;
}

static void layoutText(const Slide &sl, String txt, int wanted, bool scroll, int textY, TextLayout &out) {
  if (scroll) {
    txt.replace("\n", " ");
    out.count = 1;
    out.line[0].s = txt;
    out.line[0].size = wanted;
    out.line[0].w = textWidth(wanted, txt.c_str(), &sl);
    int half = sizeCap(wanted) / 2 + 8;
    out.line[0].y = constrain(textY, half, SCREEN_H - half);
    return;
  }
  int small = txt.indexOf('\n') < 0 ? -1 : sl.kind == 1 ? 1 : sl.kind == 2 ? 0 : -1;
  for (int size = wanted; size >= 1; size--)
    if (layoutTry(sl, txt, size, small, textY, out)) return;
}

// Une ligne avec son effet. first : rang de sa première lettre dans le texte, total : lettres en tout.
static void drawLine(const Slide &sl, const TextLine &l, int x, int effect, bool shadow, uint32_t now, uint32_t since, int first, int total) {
  if (effect == 2 && (now / 450) % 2) return;
  int y = l.y;
  if (effect == 3) y -= (int)(fabsf(sinf(now / 220.0f)) * 14);
  int limit = effect == 5 ? (int)((now - since) / 110) % (total + 20) : INT_MAX;
  int capHalf = (sizeCap(l.size) + 1) / 2;
  const Face &f = faceFor(l.size);
  uint16_t edge = sl.textColor == TFT_BLACK ? TFT_WHITE : TFT_BLACK;

  // L'ombre ou le contour d'abord pour toute la ligne : il ne mord jamais sur la lettre voisine.
  for (int pass = shadow || effect == 6 ? 0 : 1; pass < 2; pass++) {
    int cx = x, i = first;
    const char *p = l.s.c_str();
    while (uint32_t cp = nextCp(p)) {
      if (i >= limit || cx >= SCREEN_W) break;
      int w = cpWidth(l.size, cp, &sl);
      if (cx + w > -40) {
        int cy = y + (effect == 4 ? (int)(sinf(now / 180.0f + i * 0.55f) * 9) : 0);
        if (const Emoji *e = emojiFor(&sl, cp)) {
          if (pass) drawEmoji(*e, l.size, cx, cy);
        } else if (!silentCp(cp)) {
          const Glyph *g = findGlyph(f, cp);
          int base = cy + capHalf;
          if (pass) {
            drawGlyph(l.size, g, cx, base, effect == 1 ? hue565(i * 24 + now / 8) : sl.textColor);
          } else if (effect == 6) {
            for (int dx = -2; dx <= 2; dx += 2)
              for (int dy = -2; dy <= 2; dy += 2)
                if (dx || dy) drawGlyph(l.size, g, cx + dx, base + dy, edge);
          } else {
            drawGlyph(l.size, g, cx + 2, base + 2, TFT_BLACK);
          }
        }
      }
      cx += w;
      i++;
    }
  }
}

static int letterCount(const String &s) {
  int n = 0;
  const char *p = s.c_str();
  while (nextCp(p)) n++;
  return n;
}

// Tout le texte d'une apparence. left : bord gauche d'un texte qui défile, INT_MIN pour centrer.
static void drawLayout(const Slide &sl, const TextLayout &lay, int left, int effect, bool shadow, uint32_t now, uint32_t since) {
  int total = 0, first = 0;
  for (int i = 0; i < lay.count; i++) total += letterCount(lay.line[i].s);
  for (int i = 0; i < lay.count; i++) {
    const TextLine &l = lay.line[i];
    drawLine(sl, l, left != INT_MIN ? left : (SCREEN_W - l.w) / 2, effect, shadow, now, since, first, total);
    first += letterCount(l.s);
  }
}

static void heartPx(int x, int y, int s, uint16_t c) {
  static const char *H[] = {"0110110", "1111111", "1111111", "0111110", "0011100", "0001000"};
  for (int r = 0; r < 6; r++)
    for (int k = 0; k < 7; k++)
      if (H[r][k] == '1') spr.fillRect(x + k * s, y + r * s, s, s, c);
}

// ---------------------------------------------------------------- fonds animés
//
// Dessinés par la barrette : rien à envoyer, aucune image en mémoire, et ils passent aussi
// par-dessus une photo (sauf l'aurore, qui remplit tout l'écran et se dessine dessous).

static void drawFx(int fx, uint32_t now) {
  const int W = SCREEN_W, H = SCREEN_H;
  const float t = now / 1000.0f;
  auto cycle = [&](int i, int k, float speed) { return fmodf(seeded(i, k) + t * speed, 1.0f); };
  switch (fx) {
    case 1:  // neige
      for (int i = 0; i < 48; i++) {
        int s = 2 + i % 3;
        int x = (int)(seeded(i, 1) * W + sinf(t * 1.1f + seeded(i, 2) * 6.28f) * 9);
        int y = (int)(cycle(i, 3, 0.07f + s * 0.025f) * (H + 10)) - 5;
        spr.fillRect(x, y, s, s, s == 2 ? rgb(190, 205, 225) : TFT_WHITE);
      }
      break;
    case 2:  // étoiles qui scintillent
      for (int i = 0; i < 44; i++) {
        float a = 0.5f + 0.5f * sinf(t * (1.2f + seeded(i, 1) * 2) + seeded(i, 2) * 6.28f);
        uint16_t c = mix565(rgb(60, 56, 84), rgb(255, 233, 168), (int)(a * 32));
        int x = (int)(seeded(i, 3) * W), y = (int)(seeded(i, 4) * H), r = a > 0.75f ? 2 : a > 0.35f ? 1 : 0;
        spr.fillRect(x - r, y, 2 * r + 1, 1, c);
        spr.fillRect(x, y - r, 1, 2 * r + 1, c);
      }
      break;
    case 3: {  // confettis
      static const uint16_t C[] = {rgb(255, 92, 138), rgb(255, 216, 74), rgb(79, 209, 255), rgb(125, 255, 138), rgb(195, 139, 255)};
      for (int i = 0; i < 46; i++) {
        int w = 1 + (int)(fabsf(sinf(t * 3 + i)) * 6);
        int x = (int)(seeded(i, 1) * W + sinf(t * 1.6f + i) * 8);
        int y = (int)(cycle(i, 2, 0.16f + seeded(i, 3) * 0.12f) * (H + 12)) - 6;
        spr.fillRect(x - w / 2, y, w, 5, C[i % 5]);
      }
      break;
    }
    case 4:  // cœurs qui montent
      for (int i = 0; i < 12; i++) {
        int s = 2 + i % 3;
        int x = (int)(seeded(i, 1) * (W - 7 * s) + sinf(t * 1.3f + i) * 7);
        int y = (int)((1 - cycle(i, 2, 0.09f + seeded(i, 3) * 0.07f)) * (H + 30)) - 26;
        heartPx(x, y, s, i % 2 ? rgb(255, 79, 123) : rgb(255, 154, 179));
      }
      break;
    case 5:  // bulles
      for (int i = 0; i < 18; i++) {
        int r = 4 + (int)(seeded(i, 1) * 11);
        int x = (int)(seeded(i, 2) * W + sinf(t * 0.9f + i * 2) * 10);
        int y = (int)((1 - cycle(i, 3, 0.05f + seeded(i, 4) * 0.08f)) * (H + 40)) - 20;
        spr.drawCircle(x, y, r, rgb(120, 200, 255));
        spr.fillRect(x - r / 2, y - r / 2, 2, 2, TFT_WHITE);
      }
      break;
    case 6:  // matrix : colonnes de signes qui tombent
      for (int c = 0; c < 23; c++) {
        float head = cycle(c, 1, 0.18f + seeded(c, 2) * 0.22f) * 21;
        for (int k = 0; k < 9; k++) {
          int row = (int)head - k;
          if (row < 0 || row > 11) continue;
          uint32_t cp = 33 + hash32(c * 97 + row * 13 + (uint32_t)(t * 3 + c) * 7) % 60;
          drawGlyph(0, findGlyph(FACE_UI, cp), 2 + c * 14, 13 + row * 14, k == 0 ? rgb(210, 255, 220) : rgb(0, 255 - k * 26, 70 - k * 6));
        }
      }
      break;
    case 7:  // aurore : bandes de couleur qui ondulent, sur tout l'écran
      for (int y = 0; y < H; y += 2) {
        float a = sinf(y / 34.0f + t * 0.7f) + sinf(y / 19.0f - t * 0.45f);
        spr.fillRect(0, y, W, 2, hue565((int)(210 + a * 55), 0.42f + 0.13f * sinf(y / 27.0f - t)));
      }
      break;
  }
}

// ---------------------------------------------------------------- cadres
//
// Dessinés par-dessus le fond, sous le texte. Les mêmes que l'aperçu du site (render.js).

// Points répartis sur le tour de l'écran (pour la guirlande et l'arc-en-ciel).
static void perimeterPoint(float d, int inset, int &x, int &y) {
  int w = SCREEN_W - 2 * inset, h = SCREEN_H - 2 * inset;
  float total = 2.0f * (w + h);
  d = fmodf(fmodf(d, total) + total, total);
  if (d < w) { x = inset + (int)d; y = inset; return; }
  d -= w;
  if (d < h) { x = inset + w; y = inset + (int)d; return; }
  d -= h;
  if (d < w) { x = inset + w - (int)d; y = inset + h; return; }
  d -= w;
  x = inset;
  y = inset + h - (int)d;
}

static void drawFrameTheme(int theme, uint32_t now) {
  const int W = SCREEN_W, H = SCREEN_H;
  switch (theme) {
    case 1: {  // néon : un tube lumineux qui change doucement de teinte
      uint16_t c = hue565(now / 20);
      spr.drawRoundRect(2, 2, W - 4, H - 4, 14, spr.alphaBlend(90, c, TFT_BLACK));
      spr.drawRoundRect(4, 4, W - 8, H - 8, 12, spr.alphaBlend(160, c, TFT_BLACK));
      for (int i = 5; i < 8; i++) spr.drawRoundRect(i, i, W - 2 * i, H - 2 * i, 11, c);
      spr.drawRoundRect(8, 8, W - 16, H - 16, 10, TFT_WHITE);
      break;
    }
    case 2: {  // Noël : sucre d'orge qui tourne, et du houx dans les coins
      int shift = (now / 80) % 16;
      for (int i = -16; i < W + 16; i += 8) {
        uint16_t c = ((i + shift) / 8) % 2 ? TFT_WHITE : spr.color565(200, 20, 30);
        spr.fillRect(i + shift % 8, 0, 8, 7, c);
        spr.fillRect(W - i - shift % 8 - 8, H - 7, 8, 7, c);
      }
      for (int j = -16; j < H + 16; j += 8) {
        uint16_t c = ((j + shift) / 8) % 2 ? spr.color565(200, 20, 30) : TFT_WHITE;
        spr.fillRect(0, H - j - shift % 8 - 8, 7, 8, c);
        spr.fillRect(W - 7, j + shift % 8, 7, 8, c);
      }
      int cx[] = {14, W - 15, 14, W - 15}, cy[] = {14, 14, H - 15, H - 15};
      for (int k = 0; k < 4; k++) {
        spr.fillCircle(cx[k] - 5, cy[k], 5, spr.color565(20, 120, 50));
        spr.fillCircle(cx[k] + 5, cy[k], 5, spr.color565(20, 120, 50));
        spr.fillCircle(cx[k], cy[k] - 3, 3, spr.color565(220, 20, 40));
      }
      break;
    }
    case 3: {  // doré : double filet et losanges aux coins
      uint16_t gold = spr.color565(212, 167, 74), light = spr.color565(255, 226, 150);
      for (int i = 3; i < 6; i++) spr.drawRect(i, i, W - 2 * i, H - 2 * i, gold);
      spr.drawRect(9, 9, W - 18, H - 18, light);
      int cx[] = {6, W - 7, 6, W - 7}, cy[] = {6, 6, H - 7, H - 7};
      for (int k = 0; k < 4; k++) {
        spr.fillTriangle(cx[k] - 7, cy[k], cx[k], cy[k] - 7, cx[k] + 7, cy[k], light);
        spr.fillTriangle(cx[k] - 7, cy[k], cx[k], cy[k] + 7, cx[k] + 7, cy[k], light);
        spr.fillCircle(cx[k], cy[k], 2, gold);
      }
      // reflet qui glisse le long du cadre
      int x, y;
      perimeterPoint(now / 4.0f, 4, x, y);
      spr.fillCircle(x, y, 3, TFT_WHITE);
      break;
    }
    case 4: {  // guirlande : ampoules qui clignotent à tour de rôle
      static const uint16_t BULBS[] = {0xF800, 0xFFE0, 0x07E0, 0x041F, 0xF81F};
      spr.drawRoundRect(6, 6, W - 12, H - 12, 6, spr.color565(40, 70, 40));
      float total = 2.0f * (W - 12 + H - 12);
      int n = 30, step = (now / 300) % 3;
      for (int i = 0; i < n; i++) {
        int x, y;
        perimeterPoint(i * total / n, 6, x, y);
        bool on = i % 3 == step;
        uint16_t c = BULBS[i % 5];
        if (on) spr.fillCircle(x, y, 6, spr.alphaBlend(80, c, TFT_BLACK));
        spr.fillCircle(x, y, 3, on ? c : spr.alphaBlend(90, c, TFT_BLACK));
      }
      break;
    }
    case 5: {  // pixel art : bordure en blocs façon jeu 8 bits
      uint16_t a = spr.color565(60, 200, 255), b = spr.color565(30, 80, 200);
      for (int x = 0; x < W; x += 6) {
        uint16_t c = (x / 6) % 2 ? a : b;
        spr.fillRect(x, 0, 6, 6, c);
        spr.fillRect(x, H - 6, 6, 6, c);
      }
      for (int y = 0; y < H; y += 6) {
        uint16_t c = (y / 6) % 2 ? b : a;
        spr.fillRect(0, y, 6, 6, c);
        spr.fillRect(W - 6, y, 6, 6, c);
      }
      for (int k = 0; k < 3; k++) {  // marches dans les coins
        spr.fillRect(6, 6 + k * 6, 6 * (3 - k), 6, a);
        spr.fillRect(W - 6 - 6 * (3 - k), 6 + k * 6, 6 * (3 - k), 6, a);
        spr.fillRect(6, H - 12 - k * 6, 6 * (3 - k), 6, a);
        spr.fillRect(W - 6 - 6 * (3 - k), H - 12 - k * 6, 6 * (3 - k), 6, a);
      }
      break;
    }
    case 6: {  // cœurs : filet rose, cœurs aux coins qui battent
      uint16_t pink = spr.color565(255, 110, 150);
      spr.drawRoundRect(4, 4, W - 8, H - 8, 12, pink);
      spr.drawRoundRect(5, 5, W - 10, H - 10, 11, pink);
      int s = (now / 400) % 2 ? 3 : 2;
      int ox = s * 7, oy = s * 6;
      heartPx(4, 4, s, pink);
      heartPx(W - 4 - ox, 4, s, pink);
      heartPx(4, H - 4 - oy, s, pink);
      heartPx(W - 4 - ox, H - 4 - oy, s, pink);
      break;
    }
    case 7: {  // pellicule : bandes noires et perforations qui défilent
      spr.fillRect(0, 0, W, 16, TFT_BLACK);
      spr.fillRect(0, H - 16, W, 16, TFT_BLACK);
      int off = (now / 30) % 24;
      for (int x = -24; x < W + 24; x += 24) {
        spr.fillRoundRect(x + off, 4, 12, 8, 2, spr.color565(230, 225, 210));
        spr.fillRoundRect(x + off, H - 12, 12, 8, 2, spr.color565(230, 225, 210));
      }
      break;
    }
    case 8: {  // arc-en-ciel : une bordure dont les couleurs tournent
      float total = 2.0f * (W + H);
      for (int d = 0; d < (int)total; d += 4) {
        int x, y;
        perimeterPoint(d, 0, x, y);
        uint16_t c = hue565((int)(d * 360 / total) + now / 6);
        int fx = x >= W - 5 ? W - 5 : x, fy = y >= H - 5 ? H - 5 : y;
        spr.fillRect(fx, fy, 5, 5, c);
      }
      break;
    }
  }
}

// ---------------------------------------------------------------- transitions
//
// Au changement d'apparence, l'image d'avant est gardée (PSRAM) et mélangée à la nouvelle
// pendant TRANS_MS. Les octets du sprite sont en RGB565 « gros-boutiste ».

static uint16_t *prevBuf = nullptr;
static uint32_t transAt = 0;
static int transKind = 0;
static const uint32_t TRANS_MS = 520;

static void transitionBegin(int setting) {
  if (setting == 0) return;
  if (!prevBuf) prevBuf = (uint16_t *)ps_malloc(FRAME_BYTES);
  if (!prevBuf) return;
  memcpy(prevBuf, spr.getPointer(), FRAME_BYTES);
  transKind = setting == 9 ? 1 + esp_random() % 8 : setting;
  transAt = millis();
}

// Compose l'image d'avant (prevBuf) et la nouvelle (dans le sprite), p allant de 0 à 1.
static void transitionApply(float p) {
  const int W = SCREEN_W, H = SCREEN_H;
  uint16_t *cur = (uint16_t *)spr.getPointer();
  static uint16_t row[SCREEN_W];
  float e = p < 0.5f ? 4 * p * p * p : 1 - powf(-2 * p + 2, 3) / 2;  // départ et arrivée en douceur
  switch (transKind) {
    case 1: {  // fondu enchaîné
      int k = (int)(e * 32);
      for (int i = 0; i < W * H; i++) cur[i] = sw16(mix565(sw16(prevBuf[i]), sw16(cur[i]), k));
      break;
    }
    case 2: {  // glisser : la nouvelle pousse l'ancienne vers la gauche
      int off = (int)(e * W);
      for (int y = 0; y < H; y++) {
        uint16_t *r = cur + y * W, *o = prevBuf + y * W;
        memcpy(row, r, W * 2);
        memcpy(r, o + off, (W - off) * 2);
        memcpy(r + W - off, row, off * 2);
      }
      break;
    }
    case 3: {  // rideau : la nouvelle se dévoile de gauche à droite, avec un liseré
      int off = (int)(e * W);
      for (int y = 0; y < H; y++) {
        uint16_t *r = cur + y * W, *o = prevBuf + y * W;
        memcpy(r + off, o + off, (W - off) * 2);
        if (off > 0 && off < W) r[off] = r[off - 1] = 0xFFFF;
      }
      break;
    }
    case 4: {  // stores : dix lames qui pivotent
      int band = H / 10 + 1, open = (int)(e * band);
      for (int y = 0; y < H; y++)
        if (y % band >= open) memcpy(cur + y * W, prevBuf + y * W, W * 2);
      break;
    }
    case 5: {  // damier : les cases arrivent dans le désordre
      for (int cy = 0; cy < H; cy += 17)
        for (int cx = 0; cx < W; cx += 20) {
          uint32_t h = (cx * 7919 + cy * 104729) % 97;
          if (h / 97.0f < e) continue;
          for (int y = cy; y < min(cy + 17, H); y++) memcpy(cur + y * W + cx, prevBuf + y * W + cx, min(20, W - cx) * 2);
        }
      break;
    }
    case 6: {  // cercle qui s'ouvre depuis le centre
      float rad = e * 185.0f;
      for (int y = 0; y < H; y++) {
        float dy = y - H / 2.0f, half = rad * rad - dy * dy;
        int a = 0, b = 0;
        if (half > 0) {
          int hw = (int)sqrtf(half);
          a = max(0, W / 2 - hw);
          b = min(W, W / 2 + hw);
        }
        uint16_t *r = cur + y * W, *o = prevBuf + y * W;
        if (b <= a) memcpy(r, o, W * 2);
        else {
          memcpy(r, o, a * 2);
          memcpy(r + b, o + b, (W - b) * 2);
        }
      }
      break;
    }
    case 7: {  // glitch : bandes décalées, couleurs qui sautent, puis la nouvelle se fige
      uint32_t seed = (uint32_t)(p * 12) * 2654435761u;
      for (int y = 0; y < H; y += 6) {
        seed = seed * 1103515245 + 12345;
        bool useOld = (seed >> 16) % 100 > p * 100;
        int dx = ((int)((seed >> 8) % 41) - 20) * (1 - p) * 2;
        for (int yy = y; yy < min(y + 6, H); yy++) {
          uint16_t *r = cur + yy * W, *src = useOld ? prevBuf + yy * W : r;
          memcpy(row, src, W * 2);
          for (int x = 0; x < W; x++) {
            int sx = x - dx;
            uint16_t v = row[sx < 0 ? 0 : sx >= W ? W - 1 : sx];
            if ((seed >> 4) % 7 == 0 && p < 0.8f) v = ~v;  // bande en négatif
            r[x] = v;
          }
        }
      }
      break;
    }
    case 8: {  // flash blanc : l'ancienne blanchit, la nouvelle en sort
      for (int i = 0; i < W * H; i++) {
        uint16_t base = p < 0.5f ? sw16(prevBuf[i]) : sw16(cur[i]);
        int k = (int)((p < 0.5f ? p * 2 : (1 - p) * 2) * 32);
        cur[i] = sw16(mix565(base, 0xFFFF, k));
      }
      break;
    }
  }
}

// ---------------------------------------------------------------- feux d'artifice

// Feux d'artifice : une gerbe toutes les 0,42 s, 36 étincelles qui retombent en s'éteignant.
static void drawFireworks(uint32_t ms) {
  const int PERIOD = 420, LIFE = 1600;
  for (int k = max(0, (int)(ms - LIFE) / PERIOD); k <= (int)(ms / PERIOD); k++) {
    int age = (int)ms - k * PERIOD;
    if (age < 0 || age > LIFE) continue;
    uint32_t h = hash32(k + 1);
    int cx = 40 + h % (SCREEN_W - 80), cy = 30 + (h >> 8) % 70;
    int hue = (h >> 16) % 360;
    float a = age / (float)LIFE;
    for (int i = 0; i < 36; i++) {
      float ang = i * 6.2832f / 36 + (h % 7) * 0.1f;
      float v = 65 + (hash32(h + i) % 40);
      int x = cx + (int)(cosf(ang) * v * a);
      int y = cy + (int)(sinf(ang) * v * a + 45 * a * a);
      uint16_t c = spr.alphaBlend((uint8_t)((1 - a) * 255), hue565(hue + i * 3), TFT_BLACK);
      spr.fillRect(x, y, a < 0.5f ? 3 : 2, a < 0.5f ? 3 : 2, c);
    }
  }
}

// ---------------------------------------------------------------- une apparence, image par image

static bool timeValid() { return time(nullptr) > 1735689600; }  // après le 1er janvier 2025

static const char *DAYS_FR[] = {"dim", "lun", "mar", "mer", "jeu", "ven", "sam"};
static const char *MONTHS_FR[] = {"jan", "fév", "mars", "avr", "mai", "juin", "juil", "août", "sept", "oct", "nov", "déc"};
static const char *NBSP = "\xC2\xA0";

// Les 10 dernières secondes d'un décompte s'affichent en grand ; à zéro, une minute de feux
// d'artifice avec le message de fin en couleurs.
static const long CELEBRATE_S = 60;

// Secondes restantes d'un décompte (négatif une fois passé), ou LONG_MAX sans heure.
static long countdownLeft(const Slide &sl) {
  if (sl.kind != 2 || !sl.target || !timeValid()) return LONG_MAX;
  return (long)((long long)sl.target - time(nullptr));
}

static bool inFinale(const Slide &sl) {
  long left = countdownLeft(sl);
  return left <= 10 && left > -CELEBRATE_S;
}

// Texte affiché par une apparence : le sien, l'heure, ou le compte à rebours.
static String slideText(const Slide &sl) {
  if (sl.kind == 0) return sl.text;
  if (!timeValid()) return sl.kind == 1 || !sl.cdLabel.length() ? String("--:--") : sl.cdLabel;
  time_t now = time(nullptr);
  char buf[64];
  if (sl.kind == 1) {
    struct tm lt;
    localtime_r(&now, &lt);
    snprintf(buf, sizeof(buf), sl.clockSeconds ? "%02d:%02d:%02d" : "%02d:%02d", lt.tm_hour, lt.tm_min, lt.tm_sec);
    String out = buf;
    if (sl.clockDate) {
      snprintf(buf, sizeof(buf), "\n%s %d %s", DAYS_FR[lt.tm_wday], lt.tm_mday, MONTHS_FR[lt.tm_mon]);
      out += buf;
    }
    return out;
  }
  long long left = (long long)sl.target - now;
  if (left <= 0) return sl.cdDone.length() ? sl.cdDone : sl.cdLabel;
  int d = left / 86400, h = left / 3600 % 24, m = left / 60 % 60, sec = left % 60;
  if (d > 0 && sl.cdSeconds) snprintf(buf, sizeof(buf), "%dj%s%02dh%s%02dm%s%02ds", d, NBSP, h, NBSP, m, NBSP, sec);
  else if (d > 0) snprintf(buf, sizeof(buf), "%dj%s%02dh%s%02dm", d, NBSP, h, NBSP, m);
  else snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, sec);
  return sl.cdLabel.length() ? sl.cdLabel + "\n" + buf : String(buf);
}

struct Player {
  int frame = 0;
  uint32_t frameStarted = 0, started = 0, last = 0;
  float textX = SCREEN_W;
  String shown;
  TextLayout lay;
};
static Player player;

static void playerText(const Slide &sl, const String &txt) {
  player.shown = txt;
  layoutText(sl, txt, sl.textSize, sl.speed > 0, sl.textY, player.lay);
}

static void playerReset(const Slide &sl, const String &txt, uint32_t now) {
  player.frame = 0;
  player.frameStarted = player.started = player.last = now;
  player.textX = SCREEN_W;
  playerText(sl, txt);
}

// Rien ne bouge entre deux changements de texte : inutile de redessiner sans arrêt.
static bool slideMoves(const Slide &sl, bool hasFrames) {
  return (hasFrames && sl.frameCount > 1) || sl.fx || sl.frameTheme || inFinale(sl) ||
         (sl.textShow && (sl.speed > 0 || (sl.effect && sl.effect != 6)));
}

// Dessine l'apparence dans le sprite. frames : ses images, ou nullptr.
static void renderSlide(const Slide &sl, const uint8_t *frames, const String &txt, uint32_t now) {
  float dt = (now - player.last) / 1000.0f;
  player.last = now;
  if (txt != player.shown) playerText(sl, txt);  // l'heure et le décompte changent d'eux-mêmes

  bool media = frames && sl.frameCount > 0;
  if (media) {
    if (sl.frameCount > 1 && now - player.frameStarted >= sl.delays[player.frame]) {
      player.frame = (player.frame + 1) % sl.frameCount;
      player.frameStarted = now;
    }
    memcpy(screenBuf(), frames + (size_t)player.frame * FRAME_BYTES, FRAME_BYTES);
  } else {
    spr.fillSprite(sl.bg);
  }
  if (sl.fx && !(media && sl.fx == 7)) drawFx(sl.fx, now);
  if (sl.frameTheme) drawFrameTheme(sl.frameTheme, now);

  if (inFinale(sl)) {
    long left = countdownLeft(sl);
    static uint32_t secAt = 0;
    static long secSeen = LONG_MIN;
    if (left != secSeen) {
      secSeen = left;
      secAt = now;
    }
    uint32_t ms = min<uint32_t>(now - secAt, 999);
    if (left > 0) {  // 10, 9, 8… en grand, qui palpitent à chaque seconde
      int y = SCREEN_H / 2 - (ms < 150 ? 6 : 0);
      uiText(String(left), SCREEN_W / 2 + 3, y + 3, TFT_BLACK, 4, 'C');
      uiText(String(left), SCREEN_W / 2, y, ms < 120 ? TFT_WHITE : hue565(left * 36), 4, 'C');
      if (ms < 120) spr.drawRect(4, 4, SCREEN_W - 8, SCREEN_H - 8, TFT_WHITE);
    } else {  // zéro : feux d'artifice et message de fin
      static TextLayout party;
      static String partyText;
      drawFireworks((uint32_t)(-left) * 1000 + ms);
      const String &msg = sl.cdDone.length() ? sl.cdDone : sl.cdLabel;
      if (msg != partyText || !party.count) {
        partyText = msg;
        layoutText(sl, msg, 3, false, SCREEN_H / 2, party);
      }
      drawLayout(sl, party, INT_MIN, (now / 3000) % 2 ? 1 : 4, true, now, player.started);
    }
    return;
  }

  if (!sl.textShow || !txt.length()) return;
  int left = INT_MIN;
  if (sl.speed > 0) {
    player.textX -= sl.speed * dt;
    if (player.textX < -player.lay.line[0].w) player.textX = SCREEN_W;
    left = (int)player.textX;
  }
  drawLayout(sl, player.lay, left, sl.effect, media || sl.fx, now, player.started);
}
