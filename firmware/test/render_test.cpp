// Vérifie le rendu de la barrette sur un ordinateur, et en fait une planche d'images.
//   g++ -std=c++17 -O1 -fsanitize=address,undefined -Ifirmware/test -Ifirmware/src firmware/test/render_test.cpp -o /tmp/rt && /tmp/rt planche.ppm
#include "host.h"
static time_t hostNow = 1798000000;  // 23 décembre 2026
#define time(x) (hostNow)
#include "ui.h"
#undef time

static void uiQr(const String &, int x, int y, int box) { spr.fillRect(x, y, box, box, TFT_WHITE); }

static std::vector<std::vector<uint16_t>> shots;
static int failed = 0;
#define CHECK(c) do { if (!(c)) { printf("ÉCHEC ligne %d : %s\n", __LINE__, #c); failed++; } } while (0)
static void shot() { shots.push_back(spr.buf); }

static Slide make(const char *text, int size, int speed, int effect = 0, int fx = 0, int frame = 0) {
  Slide s;
  s.text = text; s.textSize = size; s.speed = speed; s.effect = effect; s.fx = fx; s.frameTheme = frame;
  return s;
}
static void play(const Slide &s, uint32_t ms) {
  hostMillis = 10000;
  playerReset(s, slideText(s), hostMillis);
  for (uint32_t t = 0; t <= ms; t += 33) { hostMillis = 10000 + t; renderSlide(s, nullptr, slideText(s), hostMillis); }
}

int main(int argc, char **argv) {
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();

  // Texte fixe trop long : il passe à la ligne et tient dans l'écran.
  Slide s = make("Joyeux Noël à toutes et à tous, bisous !", 3, 0);
  play(s, 0); shot();
  CHECK(player.lay.count > 1);
  for (int i = 0; i < player.lay.count; i++) {
    const TextLine &l = player.lay.line[i];
    CHECK(l.w <= SCREEN_W - 16);
    CHECK(l.y - sizeCap(l.size) / 2 >= 0 && l.y + sizeCap(l.size) / 2 < SCREEN_H);
  }
  // Un mot unique immense ne fait ni planter ni boucler.
  play(make("anticonstitutionnellementanticonstitutionnellement", 4, 0), 0);
  play(make("", 2, 0), 0);
  play(make("\n\n\n\n\n\n\n\n\n", 2, 0), 0);
  play(make("a b c d e f g h i j k l m n o p q r s t u v w x y z a b c d e f g h i j k l m n o p q r s t u v w x y z a b c d e f g h i j k l m n o p q r s t u v w x y z", 4, 0), 0);
  // UTF-8 coupé ou inconnu.
  play(make("\xC3", 2, 0), 0);
  play(make("\xF0\x9F\x92", 2, 40), 200);
  // Accents : é a sa propre lettre, un caractère inconnu devient « ? ».
  CHECK(findGlyph(FACE_M, 0xE9)->cp == 0xE9);
  CHECK(findGlyph(FACE_M, 0x4E00)->cp == '?');
  CHECK(textWidth(2, "111") == textWidth(2, "888"));  // chiffres à largeur fixe

  for (int size = 1; size <= 4; size++) { play(make("Été 2026", size, 0), 0); shot(); }
  for (int e = 1; e <= 6; e++) { play(make("Bonjour ça va", 2, 0, e, e == 6 ? 7 : 0), 1500); shot(); }
  for (int fx = 1; fx <= 7; fx++) { play(make("Hé !", 3, 0, 0, fx), 700); shot(); }
  for (int f = 1; f <= 8; f++) { play(make("cadre", 2, 0, 0, 0, f), 700); shot(); }
  Slide sc = make("ask me about my hair clip", 3, 60);
  play(sc, 3000); shot();
  CHECK(player.textX > 130 && player.textX < 150);

  Slide emo = make("J'\xEE\x80\x80 Lou", 3, 0);
  static uint16_t heart[46 * 46];
  for (int j = 0; j < 46; j++) for (int i = 0; i < 46; i++) { int d = (i - 23) * (i - 23) + (j - 23) * (j - 23); heart[j * 46 + i] = d < 400 ? 0xFF36 : d < 500 ? 0x7F36 : 0; }
  emo.emoji[0].w = emo.emoji[0].h = 46; emo.emoji[0].px = heart; emo.emojiCount = 1;
  play(emo, 0); shot();
  emo.textSize = 4; emo.text = "\xEE\x80\x80!"; play(emo, 0); shot();

  Slide clk = make("", 4, 0); clk.kind = 1; play(clk, 0); shot();
  clk.clockDate = true; play(clk, 0); shot();
  CHECK(player.lay.count == 2);
  Slide cd = make("", 3, 0); cd.kind = 2; cd.cdLabel = "Noël dans"; cd.cdDone = "Joyeux Noël !"; cd.cdSeconds = true;
  cd.target = hostNow + 3 * 86400 + 3725; play(cd, 0); shot();
  CHECK(player.lay.count == 2);
  cd.speed = 60; play(cd, 2000); shot();
  cd.speed = 0; cd.target = hostNow + 7; CHECK(inFinale(cd)); play(cd, 400); shot();
  cd.target = hostNow - 3; CHECK(inFinale(cd)); play(cd, 400); shot();
  cd.target = hostNow - 61; CHECK(!inFinale(cd));
  CHECK(!slideMoves(make("fixe", 2, 0), false) && slideMoves(make("défile", 2, 40), false));

  // Transitions : elles partent de l'image d'avant et finissent sur la nouvelle.
  for (int k = 1; k <= 8; k++) {
    play(make("avant", 3, 0, 0, 7), 0);
    transitionBegin(k);
    play(make("après", 3, 0), 0);
    auto after = spr.buf;
    transitionApply(1);
    if (k != 7) CHECK(spr.buf == after);
    spr.buf = after;
    transitionApply(0.5f); shot();
  }

  MenuRow rows[] = {{"Relier un téléphone", "", false}, {"Luminosité", "80 %", false}, {"Réglages", "", false}, {"Éteindre", "", true}, {"Fermer", "", false}};
  drawMenu(rows, 5, 0); shot();
  drawMenu(rows, 5, 3); shot();
  String info[] = {"Batterie 62 %  (3,90 V)", "Wi-Fi : Livebox-1234", "Version 0.17.0, à jour", "Barrette aabbccddeeff"};
  drawInfo(info, 4); shot();
  for (int p = 0; p < 3; p++) { drawConnect(p, "", "Hairclip-eeff", "0123456789ab"); shot(); }
  drawBlePrompt(500); shot();
  drawProgress("Mise à jour", "Ne m'éteins pas, une minute.", 40); drawBatteryGauge(0, 30, false); shot();
  for (int i = 0; i < INTRO_STEPS; i++) { drawIntro(i, 2300); shot(); }

  const int COLS = 6, rowsN = (shots.size() + COLS - 1) / COLS, PW = 326, PH = 176;
  if (argc > 1) {
    FILE *f = fopen(argv[1], "wb");
    fprintf(f, "P6\n%d %d\n255\n", COLS * PW, rowsN * PH);
    for (int y = 0; y < rowsN * PH; y++) for (int x = 0; x < COLS * PW; x++) {
      size_t n = y / PH * COLS + x / PW;
      uint16_t c = n < shots.size() && x % PW < 320 && y % PH < 170 ? sw16(shots[n][y % PH * 320 + x % PW]) : 0x8410;
      uint8_t p[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)((c >> 5 & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31)};
      fwrite(p, 1, 3, f);
    }
    fclose(f);
  }
  printf(failed ? "%d échec(s)\n" : "Rendu : tout est bon (%d images)\n", failed ? failed : (int)shots.size());
  return failed ? 1 : 0;
}
