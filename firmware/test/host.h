// Juste assez d'Arduino et de TFT_eSPI pour compiler render.h et ui.h sur un ordinateur.
#pragma once
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
using std::max;
using std::min;
#define PROGMEM
#define constrain(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))
#define TFT_BLACK 0x0000
#define TFT_WHITE 0xFFFF
#define TFT_RED 0xF800

struct String {
  std::string s;
  String(const char *c = "") : s(c) {}
  String(const std::string &c) : s(c) {}
  explicit String(int v) : s(std::to_string(v)) {}
  explicit String(long v) : s(std::to_string(v)) {}
  unsigned length() const { return s.size(); }
  const char *c_str() const { return s.c_str(); }
  String substring(int a, int b) const { return s.substr(a, b - a); }
  int indexOf(char c, int from = 0) const { auto p = s.find(c, from); return p == std::string::npos ? -1 : (int)p; }
  void replace(const char *a, const char *b) {
    for (size_t p = 0; (p = s.find(a, p)) != std::string::npos; p += strlen(b)) s.replace(p, strlen(a), b);
  }
  String &operator+=(const char *c) { s += c; return *this; }
  bool operator==(const String &o) const { return s == o.s; }
  bool operator!=(const String &o) const { return s != o.s; }
};
inline String operator+(const String &a, const String &b) { return a.s + b.s; }
inline String operator+(const String &a, const char *b) { return a.s + b; }

struct Sprite {
  std::vector<uint16_t> buf = std::vector<uint16_t>(320 * 170);
  void *getPointer() { return buf.data(); }
  void px(int x, int y, uint32_t c) { if (x >= 0 && y >= 0 && x < 320 && y < 170) buf[y * 320 + x] = (uint16_t)((c >> 8 & 255) | c << 8); }
  void fillSprite(uint32_t c) { fillRect(0, 0, 320, 170, c); }
  void fillRect(int x, int y, int w, int h, uint32_t c) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) px(x + i, y + j, c); }
  void drawRect(int x, int y, int w, int h, uint32_t c) { fillRect(x, y, w, 1, c); fillRect(x, y + h - 1, w, 1, c); fillRect(x, y, 1, h, c); fillRect(x + w - 1, y, 1, h, c); }
  static bool in(int i, int j, int w, int h, int r) {
    if (i < 0 || j < 0 || i >= w || j >= h) return false;
    int dx = i < r ? r - i : i >= w - r ? i - (w - r - 1) : 0, dy = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0;
    return dx * dx + dy * dy <= r * r + r;
  }
  void fillRoundRect(int x, int y, int w, int h, int r, uint32_t c) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (in(i, j, w, h, r)) px(x + i, y + j, c); }
  void drawRoundRect(int x, int y, int w, int h, int r, uint32_t c) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++)
      if (in(i, j, w, h, r) && !(in(i - 1, j, w, h, r) && in(i + 1, j, w, h, r) && in(i, j - 1, w, h, r) && in(i, j + 1, w, h, r))) px(x + i, y + j, c);
  }
  void fillCircle(int x, int y, int r, uint32_t c) { for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++) if (i * i + j * j <= r * r + r) px(x + i, y + j, c); }
  void drawCircle(int x, int y, int r, uint32_t c) { for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++) if (std::abs(i * i + j * j - r * r) <= r) px(x + i, y + j, c); }
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t c) {
    auto e = [](int ax, int ay, int bx, int by, int x, int y) { return (bx - ax) * (y - ay) - (by - ay) * (x - ax); };
    for (int y = min({y0, y1, y2}); y <= max({y0, y1, y2}); y++) for (int x = min({x0, x1, x2}); x <= max({x0, x1, x2}); x++) {
      int a = e(x0, y0, x1, y1, x, y), b = e(x1, y1, x2, y2, x, y), d = e(x2, y2, x0, y0, x, y);
      if ((a >= 0 && b >= 0 && d >= 0) || (a <= 0 && b <= 0 && d <= 0)) px(x, y, c);
    }
  }
  uint16_t color565(int r, int g, int b) { return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3; }
  uint16_t alphaBlend(int a, uint16_t f, uint16_t b) {
    auto m = [&](int s, int k) { int x = f >> s & k, y = b >> s & k; return (y + (x - y) * a / 255) << s; };
    return m(11, 31) | m(5, 63) | m(0, 31);
  }
};
static Sprite spr;
inline uint32_t esp_random() { return rand(); }
inline void *ps_malloc(size_t n) { return malloc(n); }
static uint32_t hostMillis = 0;
inline uint32_t millis() { return hostMillis; }
