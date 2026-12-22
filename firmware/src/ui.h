// Écrans de la barrette autour des apparences : menu, connexion, infos, présentation, batterie.
// Comme render.h, ce fichier ne fait que dessiner : il se compile aussi sur ordinateur (firmware/test/).
#pragma once
#include "render.h"

static const uint16_t UI_ACCENT = rgb(255, 92, 40);
static const uint16_t UI_MUTED = rgb(158, 154, 148);
static const uint16_t UI_DIM = rgb(96, 93, 90);

// Dessine un QR code (fourni par ESP-IDF ; un carré vide sur ordinateur).
static void uiQr(const String &text, int x, int y, int box);

// ---------------------------------------------------------------- menu

struct MenuRow {
  const char *label;
  String value;
  bool danger;
};

static void drawMenu(const MenuRow *rows, int count, int index) {
  spr.fillSprite(TFT_BLACK);
  const int rowH = 34, top = 6, visible = 4;
  int first = constrain(index - 1, 0, max(0, count - visible));
  for (int r = 0; r < visible && first + r < count; r++) {
    const MenuRow &row = rows[first + r];
    bool sel = first + r == index;
    int y = top + r * rowH, mid = y + rowH / 2 - 1;
    if (sel) {
      spr.fillRoundRect(6, y, SCREEN_W - 18, rowH - 3, 8, rgb(38, 38, 38));
      spr.fillRoundRect(6, y + 8, 4, rowH - 19, 2, UI_ACCENT);
    }
    uiText(row.label, 20, mid, row.danger ? (sel ? rgb(255, 80, 70) : rgb(170, 50, 45)) : sel ? TFT_WHITE : UI_MUTED);
    uiText(row.value, SCREEN_W - 22, mid, sel ? UI_ACCENT : UI_DIM, 0, 'R');
  }
  if (count > visible) {
    int track = visible * rowH - 3, bar = track * visible / count;
    spr.fillRoundRect(SCREEN_W - 7, top + (track - bar) * first / (count - visible), 3, bar, 1, UI_DIM);
  }
  uiText("IO14 : descendre", 20, 158, UI_DIM);
  uiText("BOOT : choisir", SCREEN_W - 22, 158, UI_DIM, 0, 'R');
}

static void drawInfo(const String *lines, int count) {
  spr.fillSprite(TFT_BLACK);
  uiText("Infos", 16, 22, TFT_WHITE, 1);
  for (int i = 0; i < count; i++) uiText(lines[i], 16, 52 + i * 21, i ? UI_MUTED : TFT_WHITE);
  uiText("Un bouton pour revenir", SCREEN_W - 16, 22, UI_DIM, 0, 'R');
}

static void drawMessage(const String &title, const String &line1, const String &line2 = "", uint16_t color = TFT_WHITE) {
  spr.fillSprite(TFT_BLACK);
  uiText(title, 18, 46, color, 1);
  uiText(line1, 18, 84, UI_MUTED);
  uiText(line2, 18, 106, UI_MUTED);
}

static void drawProgress(const String &title, const String &line, int pct) {
  drawMessage(title, line);
  spr.fillRoundRect(18, 118, SCREEN_W - 36, 10, 5, rgb(45, 45, 45));
  spr.fillRoundRect(18, 118, max(10, (SCREEN_W - 36) * constrain(pct, 0, 100) / 100), 10, 5, UI_ACCENT);
}

// ---------------------------------------------------------------- connexion d'un téléphone

enum ConnectPage { PAGE_NONE = -1, PAGE_WIFI = 0, PAGE_APP = 1, PAGE_PAIR = 2 };

static void drawConnect(int page, const String &qr, const String &ssid, const String &pass) {
  spr.fillSprite(TFT_BLACK);
  uiQr(qr, 3, 3, 164);
  const int x = 178;
  if (page == PAGE_PAIR) {
    uiText("Scanne", x, 22, TFT_WHITE, 1);
    uiText("avec l'appareil", x, 52, UI_MUTED);
    uiText("photo de ton", x, 71, UI_MUTED);
    uiText("téléphone.", x, 90, UI_MUTED);
    uiText("BOOT : sans Wi-Fi", x, 136, UI_DIM);
    uiText("IO14 : fermer", x, 156, UI_DIM);
  } else if (page == PAGE_WIFI) {
    uiText("1. Wi-Fi", x, 22, TFT_WHITE, 1);
    uiText("Scanne pour te", x, 50, UI_MUTED);
    uiText("relier à moi.", x, 69, UI_MUTED);
    uiText(ssid, x, 96, TFT_WHITE);
    uiText(pass, x, 115, TFT_WHITE);
    uiText("IO14 : fermer", x, 156, UI_DIM);
  } else {
    uiText("2. Appli", x, 22, TFT_WHITE, 1);
    uiText("Elle s'ouvre seule.", x, 50, UI_MUTED);
    uiText("Sinon, scanne ou", x, 69, UI_MUTED);
    uiText("tape l'adresse :", x, 88, UI_MUTED);
    uiText("192.168.4.1", x, 113, TFT_WHITE);
    uiText("IO14 : fermer", x, 156, UI_DIM);
  }
}

static void drawBlePrompt(uint32_t now) {
  spr.fillSprite(TFT_BLACK);
  uiText("Relier ce téléphone ?", 18, 36, TFT_WHITE, 1);
  uiText("Il demande à se connecter en Bluetooth.", 18, 72, UI_MUTED);
  uiText("BOOT : oui", 18, 126, UI_ACCENT);
  uiText("IO14 : non", 160, 126, UI_MUTED);
  if ((now / 500) % 2) spr.fillCircle(SCREEN_W - 12, 14, 5, rgb(60, 130, 255));
}

// ---------------------------------------------------------------- batterie
//
// Petite pile en haut à droite : verte, orange sous 40 %, rouge clignotante sous 10 %.
// Sur USB, un éclair (la tension ne dit plus rien de la charge).
static void drawBatteryGauge(uint32_t now, int pct, bool usb) {
  const int w = 26, h = 13, x = SCREEN_W - w - 8, y = 6;
  spr.fillRoundRect(x - 3, y - 3, w + 9, h + 6, 4, rgb(20, 20, 20));  // pastille : lisible sur tout fond
  spr.drawRoundRect(x, y, w, h, 3, TFT_WHITE);
  spr.fillRect(x + w, y + 4, 2, h - 8, TFT_WHITE);
  if (usb) {
    uint16_t c = rgb(255, 210, 60);
    spr.fillTriangle(x + 14, y + 1, x + 8, y + 7, x + 13, y + 7, c);
    spr.fillTriangle(x + 12, y + h - 2, x + 18, y + 5, x + 13, y + 5, c);
    return;
  }
  if (pct <= 10 && (now / 500) % 2) return;  // presque vide : elle clignote
  uint16_t c = pct <= 10 ? TFT_RED : pct <= 40 ? rgb(255, 160, 40) : rgb(80, 210, 110);
  spr.fillRect(x + 2, y + 2, max(2, (w - 4) * pct / 100), h - 4, c);
}

// « 2/4 » quelques instants après un changement d'apparence.
static void drawIndicator(int index, int count) {
  spr.fillRoundRect(SCREEN_W / 2 - 24, SCREEN_H - 26, 48, 21, 10, TFT_BLACK);
  uiText(String(index + 1) + "/" + String(count), SCREEN_W / 2, SCREEN_H - 16, TFT_WHITE, 0, 'C');
}

// ---------------------------------------------------------------- présentation
//
// Au premier allumage (le déballage), la barrette se présente : ce qu'elle est, ce qu'elle
// sait faire, ses boutons, sa batterie. Puis elle enchaîne sur la connexion d'un téléphone.

static const int INTRO_STEPS = 7;
static const uint32_t INTRO_MS[INTRO_STEPS] = {3400, 3600, 5200, 4600, 5600, 4600, 15000};

static float ease(uint32_t t, uint32_t from, uint32_t len) {
  if (t <= from) return 0;
  float e = min(1.0f, (t - from) / (float)len);
  return 1 - (1 - e) * (1 - e) * (1 - e);
}

static uint16_t fade(uint16_t c, float a) { return mix565(TFT_BLACK, c, (int)(constrain(a, 0.0f, 1.0f) * 32)); }

static void introText(const char *txt, int x, int y, int size, uint16_t c, float a, char datum = 'L') {
  if (a > 0.01f) uiText(txt, x, y, fade(c, a), size, datum);
}

static void introKey(int x, int y, const char *label, bool pressed) {
  spr.fillRoundRect(x, y + (pressed ? 3 : 0), 64, 28, 7, pressed ? UI_ACCENT : rgb(40, 40, 40));
  if (!pressed) spr.fillRoundRect(x, y + 25, 64, 6, 3, rgb(20, 20, 20));
  uiText(label, x + 32, y + 14 + (pressed ? 3 : 0), TFT_WHITE, 0, 'C');
}

static void drawIntro(int step, uint32_t t) {
  spr.fillSprite(TFT_BLACK);
  switch (step) {
    case 0: {  // le paquet s'ouvre
      float lid = ease(t, 700, 600), out = ease(t, 1500, 500);
      int bx = 112, by = 92 + (int)(out * 90);
      spr.fillRoundRect(bx, by, 96, 62, 6, rgb(150, 40, 20));
      spr.fillRect(bx + 43, by, 10, 62, TFT_WHITE);
      int ly = 76 - (int)(lid * 120) + (int)(out * 90);
      spr.fillRoundRect(bx - 6, ly, 108, 20, 5, UI_ACCENT);
      spr.fillRect(bx + 43, ly, 10, 20, TFT_WHITE);
      if (t > 750 && t < 2600) {  // confettis
        float k = (t - 750) / 1000.0f;
        for (int i = 0; i < 18; i++) {
          float ang = -1.4f + i * 0.165f, v = 95 + (i * 37) % 60;
          int x = 160 + (int)(cosf(ang - 1.57f) * v * k * 1.6f);
          int y = 92 + (int)(sinf(ang - 1.57f) * v * k + 70 * k * k);
          spr.fillRect(x, y, 4, 4, i % 3 == 0 ? UI_ACCENT : i % 3 == 1 ? TFT_WHITE : rgb(255, 200, 60));
        }
      }
      introText("Surprise.", 160, 74, 3, TFT_WHITE, ease(t, 1500, 500), 'C');
      break;
    }
    case 1: {  // ce que c'est
      float a = ease(t, 0, 600);
      introText("Je suis", 22 + (int)((1 - a) * 40), 34, 2, TFT_WHITE, a);
      introText("une barrette", 22 + (int)((1 - a) * 40), 74, 2, TFT_WHITE, a);
      introText("avec un écran.", 22, 114, 2, UI_ACCENT, ease(t, 500, 600));
      break;
    }
    case 2: {  // démonstration : les fonds animés, et un texte qui défile
      static const uint8_t FX[3] = {7, 3, 6};
      drawFx(FX[(t / 1750) % 3], t);
      const char *demo = "ask me about my hair clip";
      int w = textWidth(3, demo);
      int x = SCREEN_W - (int)(t * 0.17f) % (w + SCREEN_W);
      uiText(demo, x + 2, 72, TFT_BLACK, 3);
      uiText(demo, x, 70, TFT_WHITE, 3);
      spr.fillRoundRect(14, 120, 216, 26, 13, TFT_BLACK);
      uiText("Texte, photo, GIF ou vidéo", 28, 133, TFT_WHITE);
      break;
    }
    case 3: {  // tout se change depuis le téléphone
      float a = ease(t, 0, 500);
      spr.drawRoundRect(30, 30, 46, 86, 8, fade(TFT_WHITE, a));
      spr.fillRoundRect(36, 38, 34, 66, 4, fade(rgb(50, 50, 50), a));
      spr.fillRect(46, 108, 14, 3, fade(TFT_WHITE, a));
      for (int i = 0; i < 4; i++) {  // ce qui part du téléphone vers la barrette
        int px = 82 + (int)((t / 8 + i * 6) % 24);
        spr.fillRect(px, 70, 5, 5, fade(UI_ACCENT, a * (1 - (px - 82) / 24.0f)));
      }
      introText("Tout se", 112, 42, 1, TFT_WHITE, a);
      introText("change depuis", 112, 72, 1, TFT_WHITE, ease(t, 250, 500));
      introText("ton téléphone.", 112, 102, 1, UI_ACCENT, ease(t, 500, 500));
      introText("Sans appli, sans compte.", 30, 136, 0, UI_MUTED, ease(t, 1000, 600));
      break;
    }
    case 4: {  // les boutons
      bool p14 = (t / 900) % 2 == 0;
      introKey(22, 22, "IO14", p14);
      introKey(22, 68, "BOOT", !p14);
      introText("Suivante", 102, 37, 1, p14 ? TFT_WHITE : UI_MUTED, 1);
      introText("Menu", 102, 83, 1, p14 ? UI_MUTED : TFT_WHITE, 1);
      introText("Maintiens IO14 pour éteindre,", 22, 118, 0, UI_MUTED, ease(t, 600, 600));
      introText("BOOT pour relier un téléphone.", 22, 137, 0, UI_MUTED, ease(t, 600, 600));
      break;
    }
    case 5: {  // la batterie
      int fill = (int)(((t % 2400) / 2400.0f) * 52);
      spr.drawRoundRect(22, 46, 64, 36, 6, TFT_WHITE);
      spr.fillRect(86, 57, 4, 14, TFT_WHITE);
      spr.fillRect(28, 52, fill, 24, fill > 40 ? rgb(80, 200, 110) : UI_ACCENT);
      introText("Recharge", 108, 44, 1, TFT_WHITE, ease(t, 0, 500));
      introText("en USB-C.", 108, 74, 1, TFT_WHITE, ease(t, 0, 500));
      introText("Pour rallumer : IO14 maintenu 1,5 s.", 22, 122, 0, UI_MUTED, ease(t, 700, 500));
      break;
    }
    case 6: {  // on commence
      introText("On commence ?", 160, 54, 2, TFT_WHITE, ease(t, 0, 500), 'C');
      introKey(40, 98, "BOOT", false);
      spr.drawRoundRect(37, 95, 70, 37, 9, fade(UI_ACCENT, 0.55f + 0.45f * sinf(t / 260.0f)));
      introText("pour relier", 120, 104, 0, TFT_WHITE, ease(t, 300, 500));
      introText("ton téléphone", 120, 123, 0, TFT_WHITE, ease(t, 300, 500));
      break;
    }
  }
  // Bas de l'écran : où on en est, et quoi faire.
  for (int i = 0; i < INTRO_STEPS; i++) {
    int x = SCREEN_W - 14 - (INTRO_STEPS - i) * 12;
    if (i == step) spr.fillRoundRect(x - 4, 158, 14, 5, 2, UI_ACCENT);
    else spr.fillRoundRect(x, 158, 5, 5, 2, i < step ? UI_MUTED : rgb(60, 60, 60));
  }
  if (step < INTRO_STEPS - 1) uiText("BOOT : passer", 14, 160, UI_DIM);
}
