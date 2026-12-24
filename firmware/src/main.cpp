// Firmware Hairclip pour LilyGO T-Display-S3.
//
// Cœur 1 (loop) : affichage. Cœur 0 : netTask (Wi-Fi de la maison, synchronisation
// avec le serveur) et localTask (mode direct : la barrette crée son propre Wi-Fi
// et sert elle-même la webapp). Les deux se parlent par des fichiers
// LittleFS (/scene.json, /a/<hash>.bin) et quelques drapeaux.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include "esp_ota_ops.h"
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include "qrcode.h"  // générateur QR fourni par ESP-IDF
#include "driver/rtc_io.h"
#include "driver/gpio.h"
#include "mbedtls/sha256.h"
#include <time.h>
#include <NimBLEDevice.h>
#include <freertos/stream_buffer.h>
#include <climits>
#include <sys/time.h>
#include "web_files.h"  // webapp embarquée (générée par tools/embed_web.py)
#include "roots.h"

#ifndef HC_SERVER
#define HC_SERVER "https://hairclip.sxncorp.fr"
#endif

// Où la CI dépose le firmware de la dernière release (branche « firmware » du dépôt).
#ifndef HC_FIRMWARE
#define HC_FIRMWARE "https://raw.githubusercontent.com/SyanCode/HairclipSystem/firmware"
#endif

static const char *FW_VERSION = "0.18.0";

// Broches de la T-Display-S3
static const int PIN_POWER_ON = 15;  // alimente l'écran quand on est sur batterie
static const int PIN_BAT = 4;        // tension batterie / 2
static const int PIN_BTN_BOOT = 0;
static const int PIN_BTN_KEY = 14;
static const int PIN_BL = 38;

static const int SCREEN_W = 320;
static const int SCREEN_H = 170;
static const size_t FRAME_BYTES = SCREEN_W * SCREEN_H * 2;
static const int MAX_FRAMES = 48;
static const int MAX_NETWORKS = 3;
static const int MAX_SLIDES = 8;

// ---------------------------------------------------------------- état partagé

TFT_eSPI tft;
TFT_eSprite spr(&tft);
Preferences prefs;

String deviceId;   // 12 caractères hexadécimaux, dérivés de l'adresse MAC
String token;      // 32 caractères hexadécimaux, créés au premier démarrage

volatile bool reloadScene = true;      // net -> affichage : une nouvelle scène est prête
volatile bool syncRequested = false;   // bouton -> net : se reconnecter maintenant
volatile bool apRequested = false;     // bouton -> local : allumer le Wi-Fi de la barrette
volatile bool apActive = false;
volatile bool apStopRequested = false;
// Mode éco : copies des réglages lues par les autres tâches (posées d'un coup, une fois la scène lue).
volatile bool ecoMode = false;
volatile bool stayOnlineMode = true;
volatile bool bleWakeRequested = false;  // bouton -> local : rallumer le Bluetooth (coupé en mode éco)
volatile bool bleOn = false;
static const uint32_t ECO_SYNC_MS = 10UL * 60 * 1000;  // Wi-Fi rallumé brièvement, pour prendre les changements du site
static const uint32_t ECO_BLE_MS = 3UL * 60 * 1000;    // Bluetooth coupé après 3 min sans téléphone
static const uint32_t ECO_FRAME_MS = 40;               // 25 images par seconde
static const uint32_t ECO_REFRESH_MS = 500;            // image fixe : redessinée deux fois par seconde (jauge, heure)
volatile int directPage = -1;          // écran QR : -1 caché, 0 Wi-Fi direct, 1 adresse, 2 appairage
static void introStart();  // présentation (définie plus bas, avec l'affichage)
volatile int downloadPct = -1;         // -1 : pas de téléchargement en cours
volatile bool wifiOnline = false;
volatile uint32_t lastServerOk = 0;
// État du Wi-Fi externe, affiché dans l'appli en direct.
volatile int wifiState = 0;  // 0 aucun réseau enregistré, 1 connexion, 2 connectée, 3 échec, 4 aucun réseau connu à portée
char wifiTried[33] = "";

// ---------------------------------------------------------------- journal
//
// Les 40 derniers événements, horodatés depuis l'allumage. Lisibles sur le site
// (USB, Wi-Fi direct, ou par le serveur quand la barrette y arrive).
static const int LOG_LINES = 40;
static String logBuf[LOG_LINES];
static int logHead = 0;
static int logCount = 0;
static volatile uint32_t logSeq = 0;  // nombre total de lignes écrites
static SemaphoreHandle_t logMutex = nullptr;

static void hcLog(const String &msg) {
  uint32_t t = millis() / 1000;
  char stamp[16];
  snprintf(stamp, sizeof(stamp), "%02lu:%02lu:%02lu ", (unsigned long)(t / 3600), (unsigned long)(t / 60 % 60), (unsigned long)(t % 60));
  if (logMutex) xSemaphoreTake(logMutex, portMAX_DELAY);
  logBuf[logHead] = String(stamp) + msg;
  logHead = (logHead + 1) % LOG_LINES;
  if (logCount < LOG_LINES) logCount++;
  logSeq++;
  if (logMutex) xSemaphoreGive(logMutex);
}

// Les lignes du journal, de la plus ancienne à la plus récente (les `since` dernières au plus).
template <typename T>
static void logInto(T arr, uint32_t since = 0) {
  if (logMutex) xSemaphoreTake(logMutex, portMAX_DELAY);
  int n = logCount;
  if (since) n = min<int>(n, logSeq - since);
  for (int i = logCount - n; i < logCount; i++) arr.add(logBuf[(logHead - logCount + i + LOG_LINES) % LOG_LINES]);
  if (logMutex) xSemaphoreGive(logMutex);
}

// Raison d'une déconnexion Wi-Fi, en clair.
static volatile int wifiReason = 0;
static String wifiReasonText(int r) {
  switch (r) {
    case 2: case 15: case 202: case 204: return "mot de passe refusé";
    case 201: return "réseau introuvable";
    case 203: return "association refusée par la box";
    case 200: return "signal perdu";
    case 8: return "déconnectée par la barrette";
    case 0: return "délai dépassé";
    default: return "code " + String(r);
  }
}

struct Slide {
  uint16_t bg = TFT_BLACK;
  bool textShow = true;
  String text;
  uint16_t textColor = TFT_WHITE;
  int textSize = 2;
  int speed = 60;
  int textY = 85;
  uint8_t kind = 0;    // 0 texte, 1 heure, 2 compte à rebours
  uint8_t effect = 0;  // 0 aucun, 1 arc-en-ciel, 2 clignote, 3 rebond, 4 vague, 5 machine à écrire, 6 contour
  bool clockSeconds = false;
  bool clockDate = false;
  time_t target = 0;   // fin du compte à rebours (secondes UTC)
  String cdLabel;      // « Noel dans »
  String cdDone;       // affiché une fois l'heure passée
  bool cdSeconds = false;  // décompte avec les secondes, même à plusieurs jours
  uint8_t frameTheme = 0;  // cadre : 0 aucun, 1 néon, 2 Noël, 3 doré, 4 guirlande, 5 pixel, 6 cœurs, 7 film, 8 arc-en-ciel
  String hash;
  uint8_t *frames = nullptr;  // images en PSRAM, déjà dans l'ordre d'octets du sprite
  int frameCount = 0;
  uint16_t delays[MAX_FRAMES];
};

struct Settings {
  int brightness = 80;
  bool flip = false;
  bool stayOnline = true;
  bool eco = false;    // économie : puce ralentie, 25 images/s, radios coupées au repos
  int autoSwitch = 0;  // secondes entre deux apparences, 0 = au bouton
  int batteryShow = 1;  // jauge à l'écran : 0 jamais, 1 si faible (20 % ou moins), 2 toujours
  int transition = 0;  // 0 aucune, 1 fondu, 2 glisser, 3 rideau, 4 stores, 5 damier, 6 cercle, 7 glitch, 8 flash, 9 au hasard
};

Slide slides[MAX_SLIDES];
int slideCount = 0;
Settings settings;
// Gardé pendant la veille profonde : on rallume sur la même apparence.
RTC_DATA_ATTR int currentSlide = 0;

// ---------------------------------------------------------------- utilitaires

static uint16_t hexTo565(const char *hex, uint16_t fallback) {
  if (!hex || strlen(hex) != 7 || hex[0] != '#') return fallback;
  long v = strtol(hex + 1, nullptr, 16);
  return tft.color565((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
}

// Les polices de l'écran ne couvrent que l'ASCII : un caractère accentué
// devient sa lettre de base côté webapp ; ce qui reste devient « ? ».
static String asciiOnly(const String &in) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    uint8_t c = in[i];
    if (c < 0x80) {
      if (c >= 0x20) out += (char)c;
    } else if (c >= 0xC0) {
      out += '?';  // début d'une séquence UTF-8, les octets suivants sont ignorés
    }
  }
  return out;
}

// ---------------------------------------------------------------- heure
//
// L'heure vient d'internet (NTP) quand la barrette est en ligne, sinon du téléphone à
// chaque envoi (champ « now » de la scène). Le fuseau (« tz », format POSIX) vient du site.

static bool timeValid() { return time(nullptr) > 1735689600; }  // après le 1er janvier 2025

// Heure donnée par le téléphone ou le serveur : on la prend si la nôtre est absente ou fausse.
static void clockHint(JsonVariant now) {
  if (!now.is<long long>() && !now.is<double>()) return;
  time_t t = (time_t)now.as<double>();
  if (t < 1735689600) return;
  if (!timeValid() || llabs((long long)(time(nullptr) - t)) > 5) {
    struct timeval tv = {t, 0};
    settimeofday(&tv, nullptr);
  }
}

// L'heure survit à un redémarrage (flash, reset) : on la note en mémoire toutes les 5 min et
// à l'extinction, et on repart de là au démarrage, le temps qu'internet ou le téléphone la corrige.
static void saveClock() {
  if (!timeValid()) return;
  Preferences p;
  p.begin("hc", false);
  p.putLong64("clk", (int64_t)time(nullptr));
  p.end();
}

static void restoreClock() {
  if (timeValid()) return;  // sortie de veille : l'horloge a continué de tourner
  Preferences p;
  p.begin("hc", true);
  int64_t t = p.getLong64("clk", 0);
  p.end();
  if (t > 1735689600) {
    struct timeval tv = {(time_t)t, 0};
    settimeofday(&tv, nullptr);
    hcLog("Heure reprise de la mémoire, en attendant internet ou le téléphone");
  }
}

static void applyTimezone(const char *tz) {
  setenv("TZ", (tz && *tz) ? tz : "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
}

static const char *DAYS_FR[] = {"dim", "lun", "mar", "mer", "jeu", "ven", "sam"};
static const char *MONTHS_FR[] = {"jan", "fev", "mars", "avr", "mai", "juin", "juil", "aout", "sept", "oct", "nov", "dec"};

static int batteryMillivolts() { return analogReadMilliVolts(PIN_BAT) * 2; }

// Sans batterie, la broche voit l'alimentation USB (~5 V).
static bool onUsbPower() { return batteryMillivolts() > 4400; }

// Pourcentage d'une LiPo selon sa tension : la courbe n'est pas droite (plateau vers 3,7-3,9 V).
static int batteryPercentFor(int mv) {
  static const int MV[] = {3300, 3500, 3600, 3650, 3700, 3750, 3800, 3900, 4000, 4100, 4200};
  static const int PC[] = {0, 2, 6, 12, 22, 35, 45, 62, 78, 90, 100};
  if (mv <= MV[0]) return 0;
  for (int i = 1; i < 11; i++)
    if (mv <= MV[i]) return PC[i - 1] + (PC[i] - PC[i - 1]) * (mv - MV[i - 1]) / (MV[i] - MV[i - 1]);
  return 100;
}

// Mesure lissée (la lecture brute saute de ±50 mV) : moyenne glissante, une lecture toutes les 2 s.
static float batteryAvg = 0;
static uint32_t batteryAt = 0;
static int batteryPercent() {
  uint32_t now = millis();
  if (!batteryAt || now - batteryAt > 2000) {
    int mv = 0;
    for (int i = 0; i < 8; i++) mv += batteryMillivolts();
    mv /= 8;
    batteryAvg = batteryAvg == 0 || mv > 4400 || batteryAvg > 4400 ? mv : batteryAvg * 0.8f + mv * 0.2f;
    batteryAt = now;
  }
  return batteryPercentFor((int)batteryAvg);
}

static void setBrightness(int pct) {
  pct = constrain(pct, 5, 100);
  ledcWrite(0, map(pct, 0, 100, 0, 255));
}

static String randomHex(size_t bytes) {
  String s;
  for (size_t i = 0; i < bytes; i++) {
    char b[3];
    snprintf(b, sizeof(b), "%02x", (uint8_t)(esp_random() & 0xff));
    s += b;
  }
  return s;
}

static String apName() { return "Hairclip-" + deviceId.substring(8); }

// Mot de passe du Wi-Fi de la barrette, propre à chaque carte.
static String apPassword() { return token.substring(0, 12); }

static const char *DIRECT_URL = "http://192.168.4.1";

// ---------------------------------------------------------------- écrans fixes

static TFT_eSPI *qrTarget = nullptr;
static int qrX = 0, qrY = 0, qrScale = 4;

static void qrDraw(esp_qrcode_handle_t qr) {
  int size = esp_qrcode_get_size(qr);
  int px = qrScale;
  int quiet = 2 * px;
  qrTarget->fillRect(qrX, qrY, size * px + 2 * quiet, size * px + 2 * quiet, TFT_WHITE);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      if (esp_qrcode_get_module(qr, x, y)) {
        qrTarget->fillRect(qrX + quiet + x * px, qrY + quiet + y * px, px, px, TFT_BLACK);
      }
    }
  }
}

static void drawQr(const String &text, int x, int y, int scale) {
  qrTarget = &tft;
  qrX = x;
  qrY = y;
  qrScale = scale;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrDraw;
  cfg.max_qrcode_version = 7;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  esp_qrcode_generate(&cfg, text.c_str());
}

static void screenMessage(const char *title, const String &line1, const String &line2 = "") {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.drawString(title, 14, 20);
  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.drawString(line1, 14, 70);
  tft.drawString(line2, 14, 92);
}

// Lien qui associe un téléphone à cette barrette, sur le site.
static String pairUrl() { return String(HC_SERVER) + "/#pair=" + deviceId + "-" + token; }

// Associer un téléphone : un seul QR, le lien d'appairage du site.
static void screenPair() {
  tft.fillScreen(TFT_BLACK);
  drawQr(pairUrl(), 3, 3, 4);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.drawString("Associer", 184, 14);
  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.drawString("Scanne avec", 184, 42);
  tft.drawString("l'appareil photo", 184, 60);
  tft.drawString("du telephone.", 184, 78);
  tft.drawString(wifiOnline ? "Ensuite, partout." : "Wi-Fi requis", 184, 104);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString("Bouton : fermer", 184, 140);
}

// Mode direct, deux écrans : d'abord rejoindre le Wi-Fi, puis ouvrir l'appli.
static void screenDirect(int page) {
  if (page == 2) return screenPair();
  tft.fillScreen(TFT_BLACK);
  if (page == 0) {
    drawQr("WIFI:T:WPA;S:" + apName() + ";P:" + apPassword() + ";;", 6, 6, 4);
  } else {
    drawQr(DIRECT_URL, 18, 18, 5);
  }
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.drawString(page == 0 ? "1. Wi-Fi" : "2. Appli", 178, 14);
  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  if (page == 0) {
    tft.drawString("Scanne pour te", 178, 42);
    tft.drawString("connecter a", 178, 60);
    tft.drawString(apName(), 178, 78);
    tft.drawString("Mdp " + apPassword(), 178, 100);
  } else {
    tft.drawString("Scanne ou ouvre", 178, 42);
    tft.drawString("192.168.4.1", 178, 60);
    tft.drawString("ou hairclip.local", 178, 78);
  }
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString(page == 0 ? "BOOT : suite" : "BOOT : fermer", 178, 140);
}

// ---------------------------------------------------------------- scène et médias

static String assetPath(const String &hash) { return "/a/" + hash + ".bin"; }

// Charge les images d'un média en PSRAM. Renvoie false si la mémoire manque.
static bool loadAsset(Slide &sl) {
  File a = LittleFS.open(assetPath(sl.hash), "r");
  if (!a) return false;
  uint8_t head[12];
  bool ok = false;
  if (a.read(head, 12) == 12 && memcmp(head, "HCF1", 4) == 0) {
    int n = head[8] | (head[9] << 8);
    if (n >= 1 && n <= MAX_FRAMES && a.read((uint8_t *)sl.delays, n * 2) == (size_t)n * 2) {
      sl.frames = (uint8_t *)ps_malloc(n * FRAME_BYTES);
      if (sl.frames && a.read(sl.frames, n * FRAME_BYTES) == n * FRAME_BYTES) {
        sl.frameCount = n;
        ok = true;
      } else if (sl.frames) {
        free(sl.frames);
        sl.frames = nullptr;
      }
    }
  }
  a.close();
  return ok;
}

static void freeSlides() {
  for (int i = 0; i < MAX_SLIDES; i++) {
    if (slides[i].frames) free(slides[i].frames);
    slides[i] = Slide();
  }
  slideCount = 0;
}

static void loadScene() {
  freeSlides();
  settings = Settings();
  File f = LittleFS.open("/scene.json", "r");
  if (f) {
    JsonDocument doc;
    if (!deserializeJson(doc, f)) {
      settings.brightness = doc["brightness"] | 80;
      settings.flip = doc["flip"] | false;
      settings.stayOnline = doc["stayOnline"] | true;
      settings.eco = doc["eco"] | false;
      settings.autoSwitch = doc["autoSwitch"] | 0;
      applyTimezone(doc["tz"] | "");
      String bs = String(doc["battery"] | "low");
      settings.batteryShow = bs == "never" ? 0 : bs == "always" ? 2 : 1;
      static const char *TRANSITIONS[] = {"none", "fade", "push", "wipe", "blinds", "checker", "iris", "glitch", "flash", "random"};
      String tr = String(doc["transition"] | "none");
      for (int e = 0; e < 10; e++) if (tr == TRANSITIONS[e]) settings.transition = e;
      for (JsonObject js : doc["slides"].as<JsonArray>()) {
        if (slideCount >= MAX_SLIDES) break;
        Slide &sl = slides[slideCount++];
        sl.bg = hexTo565(js["bg"] | "#000000", TFT_BLACK);
        JsonObject t = js["text"];
        sl.textShow = t["show"] | true;
        sl.text = asciiOnly(String(t["content"] | ""));
        sl.textColor = hexTo565(t["color"] | "#ffffff", TFT_WHITE);
        sl.textSize = constrain((int)(t["size"] | 2), 1, 3);
        sl.speed = constrain((int)(t["speed"] | 60), 0, 240);
        String pos = String(t["position"] | "center");
        sl.textY = pos == "top" ? 30 : pos == "bottom" ? 140 : 85;
        static const char *EFFECTS[] = {"none", "rainbow", "blink", "bounce", "wave", "typewriter", "outline"};
        String effect = String(t["effect"] | "none");
        sl.effect = 0;
        for (int e = 0; e < 7; e++) if (effect == EFFECTS[e]) sl.effect = e;
        String kind = String(js["kind"] | "text");
        sl.kind = kind == "clock" ? 1 : kind == "countdown" ? 2 : 0;
        sl.clockSeconds = js["clock"]["seconds"] | false;
        sl.clockDate = js["clock"]["date"] | false;
        sl.target = (time_t)(js["countdown"]["target"] | 0.0);
        sl.cdLabel = asciiOnly(String(js["countdown"]["label"] | ""));
        sl.cdDone = asciiOnly(String(js["countdown"]["done"] | ""));
        sl.cdSeconds = js["countdown"]["seconds"] | false;
        static const char *FRAMES[] = {"none", "neon", "xmas", "gold", "lights", "pixel", "hearts", "film", "rainbow"};
        String fr = String(js["frame"] | "none");
        sl.frameTheme = 0;
        for (int e = 0; e < 9; e++) if (fr == FRAMES[e]) sl.frameTheme = e;
        if (!js["media"].isNull()) sl.hash = String(js["media"]["hash"] | "");
        // Deux apparences peuvent partager le même média : on ne le charge qu'une fois.
        if (sl.hash.length()) {
          bool shared = false;
          for (int k = 0; k < slideCount - 1; k++) {
            if (slides[k].hash == sl.hash && slides[k].frames) {
              sl.frames = nullptr;
              sl.frameCount = slides[k].frameCount;
              memcpy(sl.delays, slides[k].delays, sizeof(sl.delays));
              shared = true;
              break;
            }
          }
          if (!shared) loadAsset(sl);
        }
      }
    }
    f.close();
  }
  if (slideCount == 0) {
    slideCount = 1;
    slides[0].text = "ask me about my hair clip";
  }
  if (currentSlide >= slideCount) currentSlide = 0;
  tft.setRotation(settings.flip ? 3 : 1);
  setBrightness(settings.brightness);
  ecoMode = settings.eco;
  stayOnlineMode = settings.stayOnline;
}

// Images d'une apparence (une apparence peut réutiliser le média d'une autre).
static uint8_t *framesOf(int i) {
  if (slides[i].frames) return slides[i].frames;
  for (int k = 0; k < slideCount; k++) {
    if (k != i && slides[k].hash == slides[i].hash && slides[k].frames) return slides[k].frames;
  }
  return nullptr;
}

// ---------------------------------------------------------------- réseau

static bool connectWifi() {
  prefs.begin("hc", true);
  int count = prefs.getInt("ns", 0);
  String ssids[MAX_NETWORKS], passes[MAX_NETWORKS];
  for (int i = 0; i < count && i < MAX_NETWORKS; i++) {
    ssids[i] = prefs.getString(("s" + String(i)).c_str(), "");
    passes[i] = prefs.getString(("p" + String(i)).c_str(), "");
  }
  prefs.end();
  if (count == 0) {
    if (wifiState != 0) hcLog("Wi-Fi : aucun réseau enregistré");
    wifiState = 0;
    return false;
  }

  WiFi.mode(apActive ? WIFI_AP_STA : WIFI_STA);
  WiFi.setSleep(true);
  int found = WiFi.scanNetworks();
  // On prend le réseau connu qui capte le mieux (box ou partage de connexion).
  int best = -1, bestRssi = -1000;
  for (int i = 0; i < found; i++) {
    for (int k = 0; k < count; k++) {
      if (WiFi.SSID(i) == ssids[k] && WiFi.RSSI(i) > bestRssi) {
        best = k;
        bestRssi = WiFi.RSSI(i);
      }
    }
  }
  String seen;
  for (int i = 0; i < found && i < 8; i++) seen += (i ? ", " : "") + WiFi.SSID(i);
  WiFi.scanDelete();
  if (best < 0) {
    String known;
    for (int k = 0; k < count; k++) known += (k ? ", " : "") + ssids[k];
    hcLog("Wi-Fi : aucun réseau connu à portée (enregistrés : " + known + ")");
    hcLog("Wi-Fi : " + String(found) + " réseaux vus" + (found ? " : " + seen : "") + " (2,4 GHz seulement)");
    wifiState = 4;
    return false;
  }

  strlcpy(wifiTried, ssids[best].c_str(), sizeof(wifiTried));
  wifiState = 1;
  hcLog("Wi-Fi : connexion à " + ssids[best] + " (" + String(bestRssi) + " dBm)");
  wifiReason = 0;
  WiFi.begin(ssids[best].c_str(), passes[best].c_str());
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(250);
  bool ok = WiFi.status() == WL_CONNECTED;
  if (ok) hcLog("Wi-Fi : connectée, adresse " + WiFi.localIP().toString());
  else hcLog("Wi-Fi : échec (" + wifiReasonText(wifiReason) + ")");
  if (!ok) WiFi.disconnect();
  wifiState = ok ? 2 : 3;
  return ok;
}

static String apiUrl(const String &action) {
  return String(HC_SERVER) + "/api/d/" + deviceId + "/" + action;
}

static String telemetry(uint32_t version) {
  return "?v=" + String(version) + "&mv=" + String(batteryMillivolts()) + "&pct=" + String(batteryPercent()) + "&usb=" + (onUsbPower() ? "1" : "0") +
         "&rssi=" + String(WiFi.RSSI());
}

// Télécharge un média dans /a/<hash>.tmp puis le renomme en .bin.
static bool downloadAsset(WiFiClientSecure &client, const String &hash) {
  HTTPClient http;
  http.setTimeout(20000);
  if (!http.begin(client, apiUrl("asset/" + hash))) return false;
  http.addHeader("Authorization", "Bearer " + token);
  int code = http.GET();
  int total = http.getSize();
  if (code != 200 || total <= 12) {
    http.end();
    return false;
  }
  if (LittleFS.totalBytes() - LittleFS.usedBytes() < (size_t)total + 65536) {
    http.end();
    return false;
  }
  String tmp = "/a/" + hash + ".tmp";
  File out = LittleFS.open(tmp, "w");
  if (!out) {
    http.end();
    return false;
  }
  WiFiClient *stream = http.getStreamPtr();
  static uint8_t buf[4096];
  int got = 0;
  uint32_t lastData = millis();
  downloadPct = 0;
  while (got < total && millis() - lastData < 15000) {
    size_t avail = stream->available();
    if (!avail) {
      delay(2);
      continue;
    }
    int n = stream->readBytes(buf, min(avail, sizeof(buf)));
    if (n <= 0) continue;
    out.write(buf, n);
    got += n;
    lastData = millis();
    downloadPct = (int)((int64_t)got * 100 / total);
  }
  out.close();
  http.end();
  downloadPct = -1;
  if (got != total) {
    LittleFS.remove(tmp);
    return false;
  }
  return LittleFS.rename(tmp, assetPath(hash));
}

// Supprime les médias qui ne servent plus à aucune apparence.
static void removeUnusedAssets(const String *keep, int keepCount) {
  String doomed[24];
  int n = 0;
  File dir = LittleFS.open("/a");
  if (!dir) return;
  for (File f = dir.openNextFile(); f && n < 24; f = dir.openNextFile()) {
    String name = f.name();
    if (name.lastIndexOf('/') >= 0) name = name.substring(name.lastIndexOf('/') + 1);
    bool used = false;
    for (int i = 0; i < keepCount; i++) {
      if (name == keep[i] + ".bin") used = true;
    }
    if (!used) doomed[n++] = "/a/" + name;
    f.close();
  }
  dir.close();
  for (int i = 0; i < n; i++) LittleFS.remove(doomed[i]);
}

// Applique la réponse du serveur ({ v, scene }). Renvoie la version appliquée.
static uint32_t applyPayload(WiFiClientSecure &client, const String &body, uint32_t current) {
  JsonDocument doc;
  if (deserializeJson(doc, body)) return current;
  clockHint(doc["now"]);
  uint32_t v = doc["v"] | 0;
  if (v == 0 || v == current) return current;

  JsonObject s = doc["scene"];
  String hashes[MAX_SLIDES];
  int count = 0;
  for (JsonObject sl : s["slides"].as<JsonArray>()) {
    if (sl["media"].isNull() || count >= MAX_SLIDES) continue;
    String h = String(sl["media"]["hash"] | "");
    bool dup = false;
    for (int i = 0; i < count; i++) dup = dup || hashes[i] == h;
    if (h.length() == 64 && !dup) hashes[count++] = h;
  }

  // On libère d'abord la place prise par les anciens médias, puis on télécharge.
  removeUnusedAssets(hashes, count);
  for (int i = 0; i < count; i++) {
    if (LittleFS.exists(assetPath(hashes[i]))) continue;
    if (!downloadAsset(client, hashes[i])) return current;  // on réessaiera au prochain tour
  }

  File f = LittleFS.open("/scene.json", "w");
  serializeJson(s, f);
  f.close();
  prefs.begin("hc", false);
  prefs.putUInt("v", v);
  prefs.end();
  reloadScene = true;
  return v;
}

// Renvoie au serveur la scène faite en mode direct (médias manquants, puis scène).
// Renvoie la nouvelle version du serveur, 0 en cas d'échec.
static uint32_t pushLocalScene(WiFiClientSecure &client) {
  File f = LittleFS.open("/scene.json", "r");
  if (!f) return 0;
  String body = f.readString();
  f.close();
  JsonDocument doc;
  if (deserializeJson(doc, body)) return 0;

  String hashes[MAX_SLIDES];
  int count = 0;
  String query;
  for (JsonObject sl : doc["slides"].as<JsonArray>()) {
    if (sl["media"].isNull() || count >= MAX_SLIDES) continue;
    String h = String(sl["media"]["hash"] | "");
    bool dup = false;
    for (int i = 0; i < count; i++) dup = dup || hashes[i] == h;
    if (dup || h.length() != 64) continue;
    hashes[count++] = h;
    query += (query.length() ? "," : "") + h;
  }

  HTTPClient http;
  String have;
  if (count) {
    http.setTimeout(15000);
    http.begin(client, apiUrl("has") + "?hashes=" + query);
    http.addHeader("Authorization", "Bearer " + token);
    if (http.GET() != 200) {
      http.end();
      return 0;
    }
    have = http.getString();
    http.end();
  }
  for (int i = 0; i < count; i++) {
    if (have.indexOf(hashes[i]) >= 0) continue;
    File a = LittleFS.open(assetPath(hashes[i]), "r");
    if (!a) return 0;
    http.setTimeout(60000);
    http.begin(client, apiUrl("asset"));
    http.addHeader("Authorization", "Bearer " + token);
    http.addHeader("Content-Type", "application/octet-stream");
    int code = http.sendRequest("POST", &a, a.size());
    http.end();
    a.close();
    if (code != 200) return 0;
  }

  http.setTimeout(15000);
  http.begin(client, apiUrl("scene"));
  http.addHeader("Authorization", "Bearer " + token);
  http.addHeader("Content-Type", "application/json");
  int code = http.sendRequest("PUT", body);
  String reply = code == 200 ? http.getString() : "";
  http.end();
  if (code != 200) return 0;
  JsonDocument st;
  if (deserializeJson(st, reply)) return 0;
  uint32_t v = st["version"] | 0;
  if (!v) return 0;
  prefs.begin("hc", false);
  prefs.putUInt("v", v);
  prefs.putBool("lp", false);
  prefs.end();
  return v;
}

static bool localPending() {
  prefs.begin("hc", true);
  bool lp = prefs.getBool("lp", false);
  prefs.end();
  return lp;
}

// Éteint la radio Wi-Fi pendant une attente, sauf si le Wi-Fi direct s'en sert.
static void wifiRest() {
  if (!apActive && !apRequested && WiFi.getMode() != WIFI_OFF) WiFi.mode(WIFI_OFF);
}

// ---------------------------------------------------------------- mise à jour par Wi-Fi
//
// netTask lit latest.json sur GitHub, puis télécharge la nouvelle version dans l'emplacement libre.
// La barrette ne bascule dessus qu'une fois l'empreinte vérifiée, et revient à l'ancienne si la
// nouvelle ne démarre pas jusqu'au bout de setup().

enum OtaState { OTA_UNKNOWN, OTA_LATEST, OTA_AVAILABLE, OTA_DOWNLOAD, OTA_FAILED, OTA_DONE };
static volatile int otaState = OTA_UNKNOWN;
static volatile int otaRequest = 0;  // écran -> net : 1 vérifier, 2 installer
static volatile int otaPct = 0;
static char otaVersion[16] = "";     // écrits par netTask avant de changer otaState
static char otaError[48] = "";
static size_t otaSize = 0;
static String otaSha;
static uint32_t otaCheckedAt = 0;
static const uint32_t OTA_CHECK_MS = 6UL * 3600 * 1000;

// Empêche Arduino de valider la nouvelle version avant la fin de setup().
extern "C" bool verifyRollbackLater() { return true; }

// Faux avec l'ancienne table de partitions (avant la 0.18) : il faut un flash par câble.
static bool otaReady() { return esp_ota_get_next_update_partition(nullptr) != nullptr; }

static void otaFail(const char *msg) {
  strlcpy(otaError, msg, sizeof(otaError));
  otaState = OTA_FAILED;
  hcLog(String("Mise à jour : ") + msg);
}

static bool versionNewer(const char *a, const char *b) {
  int x[3] = {0, 0, 0}, y[3] = {0, 0, 0};
  if (sscanf(a, "%d.%d.%d", &x[0], &x[1], &x[2]) != 3) return false;
  sscanf(b, "%d.%d.%d", &y[0], &y[1], &y[2]);
  for (int i = 0; i < 3; i++) {
    if (x[i] != y[i]) return x[i] > y[i];
  }
  return false;
}

static void otaCheck() {
  otaCheckedAt = millis();
  WiFiClientSecure secure;
  secure.setCACert(ROOT_CA);
  HTTPClient http;
  http.setTimeout(15000);
  int code = http.begin(secure, HC_FIRMWARE "/latest.json") ? http.GET() : -1;
  String body = code == 200 ? http.getString() : "";
  http.end();
  if (code != 200) return otaFail(code == 404 ? "Aucune version publiee" : "GitHub injoignable");
  JsonDocument d;
  bool bad = deserializeJson(d, body) != DeserializationError::Ok;
  String v = d["version"] | "";
  otaSize = d["size"] | 0;
  otaSha = d["sha256"] | "";
  for (char c : v) if (!isdigit(c) && c != '.') bad = true;
  if (bad || !v.length() || v.length() >= sizeof(otaVersion) || !otaSize || otaSha.length() != 64) return otaFail("Reponse illisible");
  strlcpy(otaVersion, v.c_str(), sizeof(otaVersion));
  bool newer = versionNewer(otaVersion, FW_VERSION);
  otaState = newer ? OTA_AVAILABLE : OTA_LATEST;
  if (newer) hcLog("Mise à jour disponible : " + v);
}

static void otaInstall() {
  if (!onUsbPower() && batteryPercent() < 30) return otaFail("Batterie trop faible (30 % min.)");
  if (!Update.begin(otaSize, U_FLASH)) return otaFail("Fichier trop gros");
  otaPct = 0;
  otaState = OTA_DOWNLOAD;
  hcLog(String("Mise à jour vers la ") + otaVersion);
  WiFiClientSecure secure;
  secure.setCACert(ROOT_CA);
  HTTPClient http;
  http.setTimeout(20000);
  size_t got = 0;
  bool written = true;
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts_ret(&sha, 0);
  int code = http.begin(secure, String(HC_FIRMWARE) + "/app-" + otaVersion + ".bin") ? http.GET() : -1;
  if (code == 200 && http.getSize() == (int)otaSize) {
    static uint8_t buf[4096];
    WiFiClient *stream = http.getStreamPtr();
    uint32_t last = millis();
    while (got < otaSize && millis() - last < 20000) {
      size_t avail = stream->available();
      if (!avail) {
        delay(2);
        continue;
      }
      int n = stream->readBytes(buf, min(min(avail, sizeof(buf)), otaSize - got));
      if (n <= 0) continue;
      if (Update.write(buf, n) != (size_t)n) {
        written = false;
        break;
      }
      mbedtls_sha256_update_ret(&sha, buf, n);
      got += n;
      last = millis();
      otaPct = (int)((uint64_t)got * 100 / otaSize);
    }
  }
  http.end();
  uint8_t digest[32];
  mbedtls_sha256_finish_ret(&sha, digest);
  mbedtls_sha256_free(&sha);
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  if (!written || got != otaSize || !otaSha.equalsIgnoreCase(hex)) {
    Update.abort();
    return otaFail(!written ? "Ecriture impossible" : got != otaSize ? "Telechargement coupe" : "Fichier abime");
  }
  if (!Update.end()) return otaFail("Fichier refuse");
  otaState = OTA_DONE;
  hcLog("Mise à jour installée, redémarrage");
  saveClock();
  delay(1500);
  ESP.restart();
}

// Appelée par netTask une fois en ligne : demande faite sur l'écran, ou vérification toutes les 6 h.
static void otaTick(WiFiClientSecure &client) {
  int req = otaRequest;
  bool due = !otaCheckedAt || millis() - otaCheckedAt > OTA_CHECK_MS;
  if (!otaReady() || (!req && !due)) return;
  client.stop();  // une seule connexion chiffrée à la fois : elles prennent beaucoup de mémoire
  if (req == 2 && otaState == OTA_AVAILABLE) otaInstall();
  else otaCheck();
  otaRequest = 0;
}

static void netTask(void *) {
  WiFiClientSecure client;
  // Le certificat n'est pas vérifié : le jeton ne protège que l'affichage de la barrette.
  client.setInsecure();
  prefs.begin("hc", true);
  uint32_t version = prefs.getUInt("v", 0);
  prefs.end();
  bool helloDone = false;
  uint32_t logSent = 0;

  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      wifiOnline = false;
      if (wifiState == 2) wifiState = 3;
      // Chercher un réseau fait changer de canal le Wi-Fi de la barrette et déconnecte le
      // téléphone : pendant le mode direct, on ne cherche que sur demande.
      if (apActive && WiFi.softAPgetStationNum() > 0 && !syncRequested) {
        delay(1000);
        continue;
      }
      syncRequested = false;
      if (!connectWifi()) {
        if (otaRequest) {
          otaFail(wifiState == 0 ? "Aucun Wi-Fi enregistre" : "Wi-Fi introuvable");
          otaRequest = 0;
        }
        // Pas de réseau connu à portée : on réessaie dans 30 s (ou sur appui). En mode éco,
        // dans 10 min et radio éteinte : chercher un réseau est ce qui coûte le plus.
        for (uint32_t t0 = millis(); !syncRequested && millis() - t0 < (ecoMode ? ECO_SYNC_MS : 30000UL);) {
          if (ecoMode) wifiRest();
          delay(100);
        }
        syncRequested = false;
        continue;
      }
    }
    if (!wifiOnline) {
      // Dès qu'on a internet, l'heure se règle toute seule (et reste juste ensuite).
      const char *tz = getenv("TZ");
      configTzTime(tz ? tz : "CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
    }
    wifiOnline = true;
    otaTick(client);

    HTTPClient http;
    String body;
    int code;
    if (!helloDone) {
      http.setTimeout(15000);
      http.begin(client, apiUrl("hello") + telemetry(version));
      http.addHeader("Authorization", "Bearer " + token);
      http.addHeader("Content-Type", "application/json");
      code = http.POST(String("{\"fw\":\"") + FW_VERSION + "\"}");
      helloDone = code == 200;
      // L'annonce renvoie la scène et l'heure du serveur (lues plus bas, avec applyPayload).
      if (helloDone) hcLog("Serveur : connectée à " + String(HC_SERVER));
      else hcLog("Serveur : échec de l'annonce (" + (code < 0 ? HTTPClient::errorToString(code) : "HTTP " + String(code)) + ")");
    } else {
      // Le journal part au serveur quand il a bougé : le site l'affiche à distance.
      if (logSeq != logSent) {
        uint32_t upTo = logSeq;
        JsonDocument lj;
        logInto(lj["lines"].to<JsonArray>(), logSent ? logSent : 0);
        lj["reset"] = logSent == 0;
        String payload;
        serializeJson(lj, payload);
        HTTPClient lh;
        lh.setTimeout(10000);
        lh.begin(client, apiUrl("log"));
        lh.addHeader("Authorization", "Bearer " + token);
        lh.addHeader("Content-Type", "application/json");
        if (lh.POST(payload) == 200) logSent = upTo;
        lh.end();
      }
      // Long polling : le serveur répond dès qu'une scène change (25 s max).
      http.setTimeout(35000);
      http.begin(client, apiUrl("poll") + telemetry(version));
      http.addHeader("Authorization", "Bearer " + token);
      code = http.GET();
    }
    if (code == 200) body = http.getString();
    http.end();

    if (code == 200) {
      lastServerOk = millis();
      // La barrette fait référence : un changement fait en direct passe avant
      // l'état du serveur, qu'on remplace par le sien.
      if (localPending()) {
        uint32_t v = pushLocalScene(client);
        if (v) version = v;
        else delay(5000);
        continue;
      }
      version = applyPayload(client, body, version);
      // Wi-Fi coupé une fois à jour : jusqu'au prochain appui si « Rester connectée » est décoché,
      // sinon (mode éco) pendant 10 min, le temps de reprendre les changements du site.
      if ((!stayOnlineMode || ecoMode) && !reloadScene) {
        // Laisse quelques secondes à l'heure réseau avant de couper.
        for (int i = 0; i < 20 && !timeValid(); i++) delay(250);
        saveClock();
        hcLog(stayOnlineMode ? "À jour, Wi-Fi coupé 10 min (mode éco)" : "À jour, Wi-Fi coupé jusqu'au prochain appui (économie)");
        WiFi.disconnect(true);
        if (!apActive) WiFi.mode(WIFI_OFF);
        wifiOnline = false;
        helloDone = false;
        for (uint32_t t0 = millis(); !syncRequested;) {
          if (stayOnlineMode && (!ecoMode || millis() - t0 > ECO_SYNC_MS)) break;
          wifiRest();
          delay(100);
        }
        syncRequested = false;
      }
    } else if (code == 401) {
      hcLog("Serveur : barrette inconnue, nouvelle annonce");
      // Le serveur ne connaît plus cette barrette (données perdues, nouveau serveur) :
      // on se réannonce, ce qui la réenregistre avec la même clé.
      helloDone = false;
      delay(5000);
    } else {
      if (helloDone) hcLog("Serveur : " + (code < 0 ? HTTPClient::errorToString(code) : "HTTP " + String(code)));
      delay(3000);
    }
  }
}

// ---------------------------------------------------------------- mode direct
//
// La barrette crée le Wi-Fi « Hairclip-XXXX » (WPA2) et sert la webapp sur
// http://192.168.4.1. Même API que le serveur, sous /api/local/, sans clé :
// être sur ce Wi-Fi protégé par mot de passe suffit.

static WebServer web(80);
static uint32_t lastStationSeen = 0;
static const uint32_t AP_IDLE_MS = 3 * 60 * 1000;  // coupé après 3 min sans téléphone connecté

static String recentUploads[MAX_SLIDES];
static uint32_t recentUploadsAt[MAX_SLIDES];

// Nombre d'images d'un média (lu dans son en-tête), 0 s'il est absent ou invalide.
static int assetFrames(const String &hash) {
  File a = LittleFS.open(assetPath(hash), "r");
  if (!a) return 0;
  uint8_t head[12];
  int n = 0;
  if (a.read(head, 12) == 12 && memcmp(head, "HCF1", 4) == 0) n = head[8] | (head[9] << 8);
  a.close();
  return n;
}

// Médias de la scène enregistrée.
static int sceneHashes(String *out) {
  int count = 0;
  File f = LittleFS.open("/scene.json", "r");
  if (!f) return 0;
  JsonDocument doc;
  if (!deserializeJson(doc, f)) {
    for (JsonObject sl : doc["slides"].as<JsonArray>()) {
      if (!sl["media"].isNull() && count < MAX_SLIDES) out[count++] = String(sl["media"]["hash"] | "");
    }
  }
  f.close();
  return count;
}

static void noteRecentUpload(const String &hash) {
  int slot = 0;
  for (int i = 1; i < MAX_SLIDES; i++) {
    if (recentUploadsAt[i] < recentUploadsAt[slot]) slot = i;
  }
  recentUploads[slot] = hash;
  recentUploadsAt[slot] = millis();
}

// Libère la place des médias inutiles, sauf ceux de la scène actuelle et ceux envoyés
// il y a peu (une scène avec plusieurs médias arrive en plusieurs envois).
static void cleanupBeforeUpload() {
  String keep[MAX_SLIDES * 2];
  int n = sceneHashes(keep);
  for (int i = 0; i < MAX_SLIDES; i++) {
    if (recentUploads[i].length() && millis() - recentUploadsAt[i] < 15 * 60 * 1000) keep[n++] = recentUploads[i];
  }
  removeUnusedAssets(keep, n);
}

static void sendJson(int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  web.sendHeader("Cache-Control", "no-store");
  web.send(code, "application/json; charset=utf-8", out);
}

static void sendError(int code, const char *message) {
  JsonDocument d;
  d["error"] = message;
  sendJson(code, d);
}

static void addWifiState(JsonDocument &d);

static void buildLocalStatus(JsonDocument &d) {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  d["local"] = true;
  d["id"] = deviceId;
  d["fw"] = FW_VERSION;
  d["online"] = true;
  d["lastSeen"] = nullptr;
  d["battery"] = batteryMillivolts();
  d["batteryPct"] = batteryPercent();
  d["charging"] = onUsbPower();
  d["pair"] = deviceId + "-" + token;
  d["server"] = HC_SERVER;
  addWifiState(d);
  logInto(d["log"].to<JsonArray>());
  lprefs.begin("hc", true);
  d["version"] = lprefs.getUInt("v", 0);
  lprefs.end();
  File f = LittleFS.open("/scene.json", "r");
  JsonDocument scene;
  if (!f || deserializeJson(scene, f)) {
    scene["slides"][0]["bg"] = "#000000";
    scene["slides"][0]["text"]["content"] = "ask me about my hair clip";
    scene["slides"][0]["media"] = nullptr;
  }
  if (f) f.close();
  d["scene"] = scene;
}

static void sendLocalStatus() {
  if (web.hasArg("now")) {
    JsonDocument n;
    n["now"] = web.arg("now").toDouble();
    clockHint(n["now"]);
  }
  JsonDocument d;
  buildLocalStatus(d);
  sendJson(200, d);
}

// Envoi d'un média (multipart) : écrit en flash pendant la réception, empreinte SHA-256 au fil de l'eau.
static File upFile;
static mbedtls_sha256_context upSha;
static size_t upSize = 0;
static bool upOk = false;
static bool upStarted = false;

static void handleUploadChunk() {
  HTTPUpload &u = web.upload();
  if (u.status == UPLOAD_FILE_START) {
    cleanupBeforeUpload();
    LittleFS.remove("/a/up.tmp");
    upFile = LittleFS.open("/a/up.tmp", "w");
    upOk = (bool)upFile;
    upStarted = true;
    upSize = 0;
    mbedtls_sha256_init(&upSha);
    mbedtls_sha256_starts_ret(&upSha, 0);
    downloadPct = 0;
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (!upOk) return;
    if (upFile.write(u.buf, u.currentSize) != u.currentSize) upOk = false;
    mbedtls_sha256_update_ret(&upSha, u.buf, u.currentSize);
    upSize += u.currentSize;
    size_t max = 12 + MAX_FRAMES * 2 + MAX_FRAMES * FRAME_BYTES;
    if (upSize > max) upOk = false;
    downloadPct = (int)min((size_t)99, upSize * 100 / max);
  } else if (u.status == UPLOAD_FILE_END || u.status == UPLOAD_FILE_ABORTED) {
    upFile.close();
    if (u.status == UPLOAD_FILE_ABORTED) upOk = false;
    downloadPct = -1;
  }
}

static void handleUploadDone() {
  if (!upStarted) return sendError(400, "Aucun fichier reçu.");
  upStarted = false;
  uint8_t digest[32];
  mbedtls_sha256_finish_ret(&upSha, digest);
  mbedtls_sha256_free(&upSha);
  if (!upOk) {
    LittleFS.remove("/a/up.tmp");
    return sendError(400, "Envoi interrompu ou mémoire pleine.");
  }
  // Vérifie l'en-tête et la taille avant de garder le fichier.
  File a = LittleFS.open("/a/up.tmp", "r");
  uint8_t head[12];
  int n = 0, w = 0, h = 0;
  if (a && a.read(head, 12) == 12 && memcmp(head, "HCF1", 4) == 0) {
    w = head[4] | (head[5] << 8);
    h = head[6] | (head[7] << 8);
    n = head[8] | (head[9] << 8);
  }
  if (a) a.close();
  size_t expected = 12 + (size_t)n * 2 + (size_t)n * FRAME_BYTES;
  if (w != SCREEN_W || h != SCREEN_H || n < 1 || n > MAX_FRAMES || upSize != expected) {
    LittleFS.remove("/a/up.tmp");
    return sendError(400, "Format de média invalide.");
  }
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  String hash = hex;
  if (LittleFS.exists(assetPath(hash))) LittleFS.remove("/a/up.tmp");
  else LittleFS.rename("/a/up.tmp", assetPath(hash));
  noteRecentUpload(hash);

  JsonDocument d;
  d["hash"] = hash;
  d["frames"] = n;
  d["bytes"] = upSize;
  sendJson(200, d);
}

// Nouvelle scène : mêmes règles que le serveur (1 à 8 apparences, 48 images en tout).
// Utilisée par le Wi-Fi direct et par l'USB. Renvoie un message d'erreur, vide si tout va bien.
static String applySceneJson(const String &body) {
  Preferences lprefs;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return "JSON invalide.";
  clockHint(doc["now"]);
  doc.remove("now");  // l'heure du téléphone ne se garde pas : elle serait fausse au prochain démarrage
  JsonArray list = doc["slides"].as<JsonArray>();
  if (list.isNull() || list.size() < 1 || list.size() > MAX_SLIDES) return "Entre 1 et 8 apparences.";
  String hashes[MAX_SLIDES];
  int count = 0, total = 0;
  for (JsonObject sl : list) {
    if (sl["media"].isNull()) continue;
    String h = String(sl["media"]["hash"] | "");
    int frames = assetFrames(h);
    if (!frames) return "Média inconnu : renvoie-le avant la scène.";
    bool dup = false;
    for (int i = 0; i < count; i++) dup = dup || hashes[i] == h;
    if (!dup) {
      hashes[count++] = h;
      total += frames;
    }
  }
  if (total > MAX_FRAMES) return "Trop d'images au total pour la mémoire de la barrette.";

  File f = LittleFS.open("/scene.json", "w");
  serializeJson(doc, f);
  f.close();
  // À renvoyer au site dès que la barrette aura internet, pour qu'il montre la même chose.
  lprefs.begin("hc", false);
  lprefs.putBool("lp", true);
  lprefs.end();
  removeUnusedAssets(hashes, count);
  reloadScene = true;
  return "";
}

static void handleScene() {
  String err = applySceneJson(web.arg("plain"));
  if (err.length()) return sendError(400, err.c_str());
  sendLocalStatus();
}

static void handleAssetGet(const String &hash) {
  File a = LittleFS.open(assetPath(hash), "r");
  if (hash.length() != 64 || !a) return sendError(404, "Média introuvable.");
  web.sendHeader("Cache-Control", "no-store");
  web.streamFile(a, "application/octet-stream");
  a.close();
}

static void saveNetwork(const String &ssid, const String &pass) {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  lprefs.begin("hc", false);
  int count = lprefs.getInt("ns", 0);
  String ss[MAX_NETWORKS], pp[MAX_NETWORKS];
  int n = 0;
  ss[n] = ssid;
  pp[n++] = pass;
  // Le nouveau réseau passe en premier ; on garde les autres sans doublon.
  for (int i = 0; i < count && n < MAX_NETWORKS; i++) {
    String s = lprefs.getString(("s" + String(i)).c_str(), "");
    if (s == ssid) continue;
    ss[n] = s;
    pp[n++] = lprefs.getString(("p" + String(i)).c_str(), "");
  }
  for (int i = 0; i < n; i++) {
    lprefs.putString(("s" + String(i)).c_str(), ss[i]);
    lprefs.putString(("p" + String(i)).c_str(), pp[i]);
  }
  lprefs.putInt("ns", n);
  lprefs.putBool("asked", true);
  lprefs.end();
}

static void forgetNetwork(const String &ssid) {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  lprefs.begin("hc", false);
  int count = lprefs.getInt("ns", 0);
  int out = 0;
  for (int i = 0; i < count; i++) {
    String s = lprefs.getString(("s" + String(i)).c_str(), "");
    String p = lprefs.getString(("p" + String(i)).c_str(), "");
    if (s == ssid) continue;
    lprefs.putString(("s" + String(out)).c_str(), s);
    lprefs.putString(("p" + String(out)).c_str(), p);
    out++;
  }
  lprefs.putInt("ns", out);
  lprefs.end();
  if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == ssid) WiFi.disconnect();
  if (out == 0) wifiState = 0;
}

static void addWifiState(JsonDocument &d) {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  static const char *STATES[] = {"off", "connecting", "connected", "failed", "absent"};
  JsonObject w = d["wifi"].to<JsonObject>();
  bool connected = WiFi.status() == WL_CONNECTED;
  w["state"] = connected ? "connected" : STATES[constrain((int)wifiState, 0, 4)];
  w["ssid"] = connected ? WiFi.SSID() : String(wifiTried);
  w["server"] = connected && millis() - lastServerOk < 60000 && lastServerOk > 0;
  w["pending"] = lprefs.begin("hc", true) && lprefs.getBool("lp", false);
  lprefs.end();
  JsonArray saved = w["saved"].to<JsonArray>();
  lprefs.begin("hc", true);
  int count = lprefs.getInt("ns", 0);
  for (int i = 0; i < count; i++) saved.add(lprefs.getString(("s" + String(i)).c_str(), ""));
  d["wifiAsked"] = lprefs.getBool("asked", false) || count > 0;
  lprefs.end();
}

static void sendWifiState() {
  JsonDocument d;
  addWifiState(d);
  sendJson(200, d);
}

// Réseaux visibles. Le Wi-Fi de la barrette peut décrocher une seconde pendant la recherche.
static void handleWifiScan() {
  int found = WiFi.scanNetworks();
  JsonDocument d;
  JsonArray list = d["networks"].to<JsonArray>();
  for (int i = 0; i < found; i++) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length() || ssid == apName()) continue;
    bool dup = false;
    for (JsonObject o : list) dup = dup || o["ssid"] == ssid;
    if (dup) continue;
    JsonObject o = list.add<JsonObject>();
    o["ssid"] = ssid;
    o["rssi"] = WiFi.RSSI(i);
    o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  sendJson(200, d);
}

static void handleWifiAdd() {
  JsonDocument body;
  if (deserializeJson(body, web.arg("plain"))) return sendError(400, "JSON invalide.");
  String ssid = String(body["ssid"] | "");
  String pass = String(body["password"] | "");
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 63) return sendError(400, "Nom ou mot de passe invalide.");
  saveNetwork(ssid, pass);
  // On se reconnecte tout de suite sur ce réseau (il est désormais le premier).
  if (WiFi.status() == WL_CONNECTED) WiFi.disconnect();
  strlcpy(wifiTried, ssid.c_str(), sizeof(wifiTried));
  wifiState = 1;
  syncRequested = true;
  sendWifiState();
}

static void handleWifiForget() {
  JsonDocument body;
  if (deserializeJson(body, web.arg("plain"))) return sendError(400, "JSON invalide.");
  forgetNetwork(String(body["ssid"] | ""));
  sendWifiState();
}

// « Plus tard » : l'appli ne repose plus la question.
static void handleWifiSkip() {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  lprefs.begin("hc", false);
  lprefs.putBool("asked", true);
  lprefs.end();
  sendWifiState();
}

// Fichiers de la webapp et routes avec paramètre.
static void handleOther() {
  String uri = web.uri();
  // Dès que le téléphone parle à la barrette, on quitte l'écran QR pour voir le résultat.
  directPage = -1;
  if (uri.startsWith("/api/local/asset/") && web.method() == HTTP_GET) {
    return handleAssetGet(uri.substring(strlen("/api/local/asset/")));
  }
  for (size_t i = 0; i < WEB_FILE_COUNT; i++) {
    if (uri == WEB_FILES[i].route || (uri == "/index.html" && i == 0)) {
      web.sendHeader("Content-Encoding", "gzip");
      web.sendHeader("Cache-Control", "no-cache");
      web.send_P(200, WEB_FILES[i].mime, (const char *)WEB_FILES[i].data, WEB_FILES[i].size);
      return;
    }
  }
  sendError(404, "Introuvable.");
}

static bool routesReady = false;

static void startDirect() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName().c_str(), apPassword().c_str());
  delay(100);
  MDNS.begin("hairclip");
  MDNS.addService("http", "tcp", 80);

  if (!routesReady) {
    routesReady = true;
    web.on("/api/local/status", HTTP_GET, sendLocalStatus);
    web.on("/api/local/scene", HTTP_PUT, handleScene);
    web.on("/api/local/asset", HTTP_POST, handleUploadDone, handleUploadChunk);
    web.on("/api/local/wifi", HTTP_GET, sendWifiState);
    web.on("/api/local/wifi/scan", HTTP_GET, handleWifiScan);
    web.on("/api/local/wifi", HTTP_POST, handleWifiAdd);
    web.on("/api/local/wifi/forget", HTTP_POST, handleWifiForget);
    web.on("/api/local/wifi/skip", HTTP_POST, handleWifiSkip);
    web.onNotFound(handleOther);
  }
  web.begin();
  lastStationSeen = millis();
  apActive = true;
  hcLog("Wi-Fi direct allumé : " + apName());
}

static void stopDirect() {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  web.stop();
  MDNS.end();
  WiFi.softAPdisconnect(true);
  lprefs.begin("hc", true);
  bool hasNetworks = lprefs.getInt("ns", 0) > 0;
  lprefs.end();
  WiFi.mode(hasNetworks ? WIFI_STA : WIFI_OFF);
  apActive = false;
  hcLog("Wi-Fi direct éteint");
  directPage = -1;
}

static void bleTick();  // Bluetooth, plus bas

static void localTask(void *) {
  for (;;) {
    bleTick();
    if (apRequested) {
      if (!apActive) startDirect();
      apRequested = false;  // après : tant qu'il est levé, la tâche réseau laisse la radio allumée
      lastStationSeen = millis();
    }
    if (apStopRequested) {
      apStopRequested = false;
      if (apActive) stopDirect();
    }
    if (apActive) {
      web.handleClient();
      if (WiFi.softAPgetStationNum() > 0) lastStationSeen = millis();
      if (millis() - lastStationSeen > AP_IDLE_MS) stopDirect();
      delay(2);
    } else {
      delay(50);
    }
  }
}


// ---------------------------------------------------------------- Bluetooth
//
// Service « UART » BLE standard (Nordic) : un flux d'octets dans chaque sens, comme le câble USB.
// Les mêmes commandes passent dessus. Le site s'y connecte avec Web Bluetooth (Chrome, Edge,
// Android ; sur iPhone, l'appli Bluefy).
//
// Sécurité : à portée de quelques mètres, n'importe qui pourrait se connecter. Une session
// Bluetooth doit donc s'ouvrir par « auth » : avec la clé de la barrette (téléphone déjà associé),
// ou par un appui sur BOOT quand la barrette demande « Accepter ce téléphone ? ».

static const char *BLE_SERVICE = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
static const char *BLE_RX = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";  // le téléphone écrit
static const char *BLE_TX = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";  // la barrette notifie

class BleStream : public Stream {
 public:
  StreamBufferHandle_t rx = nullptr;
  NimBLECharacteristic *tx = nullptr;
  volatile bool connected = false;
  volatile uint16_t mtu = 23;

  void begin() { rx = xStreamBufferCreate(20480, 1); }
  int available() override { return rx ? xStreamBufferBytesAvailable(rx) : 0; }
  int read() override {
    uint8_t c;
    return rx && xStreamBufferReceive(rx, &c, 1, 0) == 1 ? c : -1;
  }
  int peek() override { return -1; }
  size_t readBytes(uint8_t *buf, size_t n) { return rx ? xStreamBufferReceive(rx, buf, n, 0) : 0; }
  size_t readBytes(char *buf, size_t n) override { return readBytes((uint8_t *)buf, n); }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    if (!connected || !tx) return 0;
    size_t chunk = max(20, mtu - 3), sent = 0;
    while (sent < n && connected) {
      size_t k = min(chunk, n - sent);
      tx->setValue(p + sent, k);
      tx->notify();
      sent += k;
      delay(4);  // laisse la pile Bluetooth vider ses tampons
    }
    return sent;
  }
  void flush() override {}
};
static BleStream bleLink;
static volatile bool bleAuthed = false;
static volatile int blePrompt = 0;  // 0 rien, 1 la barrette demande, 2 accepté, 3 refusé

class BleServerCb : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *, ble_gap_conn_desc *) override {
    bleLink.connected = true;
    bleAuthed = false;
    xStreamBufferReset(bleLink.rx);
    hcLog("Bluetooth : téléphone connecté");
  }
  void onDisconnect(NimBLEServer *) override {
    bleLink.connected = false;
    bleAuthed = false;
    bleLink.mtu = 23;
    hcLog("Bluetooth : déconnecté");
    if (bleOn) NimBLEDevice::startAdvertising();
  }
  void onMTUChange(uint16_t mtu, ble_gap_conn_desc *) override { bleLink.mtu = mtu; }
};

class BleRxCb : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c) override {
    std::string v = c->getValue();
    // Bloque si le tampon est plein : la réponse à l'écriture attend, le téléphone ralentit.
    xStreamBufferSend(bleLink.rx, v.data(), v.size(), pdMS_TO_TICKS(3000));
  }
};

static BleServerCb bleServerCb;
static BleRxCb bleRxCb;
static uint32_t bleSeen = 0;            // dernier téléphone connecté, ou allumage
static volatile bool bleReady = false;  // premier allumage fait (dans setup)

static void bleBegin() {
  if (!bleLink.rx) bleLink.begin();
  String name = "Hairclip-" + deviceId.substring(deviceId.length() - 4);
  NimBLEDevice::init(name.c_str());
  NimBLEDevice::setMTU(247);
  NimBLEServer *server = NimBLEDevice::createServer();
  server->setCallbacks(&bleServerCb, false);
  NimBLEService *svc = server->createService(BLE_SERVICE);
  NimBLECharacteristic *rx = svc->createCharacteristic(BLE_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(&bleRxCb);
  bleLink.tx = svc->createCharacteristic(BLE_TX, NIMBLE_PROPERTY::NOTIFY);
  svc->start();
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE);
  adv->setScanResponse(true);
  bleSeen = millis();
  bleOn = true;
  adv->start();
  hcLog("Bluetooth : visible sous le nom " + name);
}

static void bleStop() {
  bleOn = false;
  NimBLEDevice::deinit(true);  // radio comprise ; le serveur et ses services sont recréés au rallumage
  bleLink.tx = nullptr;
  hcLog("Bluetooth : coupé (mode éco), à rallumer dans le menu");
}

// Mode éco : le Bluetooth se coupe seul, et revient par le menu ou en quittant le mode éco.
static void bleTick() {
  if (!bleReady) return;
  uint32_t now = millis();
  if (bleLink.connected) bleSeen = now;
  if (bleWakeRequested) {
    bleWakeRequested = false;
    if (!bleOn) bleBegin();
    bleSeen = now;
  }
  if (!ecoMode && !bleOn) bleBegin();
  if (ecoMode && bleOn && !bleLink.connected && now - bleSeen > ECO_BLE_MS && blePrompt == 0) bleStop();
}

// ---------------------------------------------------------------- USB
//
// Depuis un ordinateur (Chrome/Edge, Web Serial), le site parle à la barrette par le
// câble USB. Une commande JSON par ligne ; chaque réponse est une ligne qui commence
// par « @ ». Les octets d'un média suivent sa commande, par blocs de 16 Ko confirmés.

// Écrit tout, quitte à attendre : un octet perdu casse le JSON ou le média.
// Lien de la commande en cours : le câble USB ou le Bluetooth (mêmes commandes, un verrou).
static Stream *cmdLink = &Serial;
static SemaphoreHandle_t linkMutex = nullptr;

static bool usbWriteAll(const uint8_t *p, size_t n) {
  uint32_t last = millis();
  while (n) {
    size_t w = cmdLink->write(p, min(n, (size_t)256));
    if (w) {
      p += w;
      n -= w;
      last = millis();
    } else if (millis() - last > 3000) {
      return false;  // ordinateur parti
    } else {
      delay(1);
    }
  }
  return true;
}

static void usbReply(JsonDocument &d) {
  // Le premier octet après un silence peut se perdre sur le câble : on sacrifie un saut de ligne.
  String out = "\n@";
  serializeJson(d, out);
  out += '\n';
  usbWriteAll((const uint8_t *)out.c_str(), out.length());
}

static void usbError(const char *op, const String &message) {
  JsonDocument d;
  d["op"] = op;
  d["ok"] = false;
  d["error"] = message;
  usbReply(d);
}

// Lit exactement n octets (ou échoue après 10 s sans données).
static bool usbRead(uint8_t *buf, size_t n) {
  size_t got = 0;
  uint32_t last = millis();
  while (got < n) {
    int avail = cmdLink->available();
    if (avail > 0) {
      size_t k = min((size_t)avail, n - got);
      got += cmdLink == &bleLink ? bleLink.readBytes(buf + got, k) : Serial.readBytes(buf + got, k);
      last = millis();
    } else if (millis() - last > 10000) {
      return false;
    } else {
      delay(1);
    }
  }
  return true;
}

static void usbReceiveAsset(size_t size) {
  size_t max = 12 + MAX_FRAMES * 2 + MAX_FRAMES * FRAME_BYTES;
  if (size < 12 || size > max) return usbError("asset", "Taille de média invalide.");
  cleanupBeforeUpload();
  File out = LittleFS.open("/a/usb.tmp", "w");
  if (!out) return usbError("asset", "Écriture impossible.");
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts_ret(&sha, 0);

  JsonDocument ready;
  ready["op"] = "ready";
  usbReply(ready);

  static uint8_t buf[4096];
  size_t got = 0;
  bool ok = true;
  downloadPct = 0;
  while (got < size) {
    size_t n = min(sizeof(buf), size - got);
    if (!usbRead(buf, n)) {
      ok = false;
      break;
    }
    if (out.write(buf, n) != n) ok = false;
    mbedtls_sha256_update_ret(&sha, buf, n);
    got += n;
    downloadPct = (int)((uint64_t)got * 100 / size);
    if (got % 16384 == 0 || got == size) {
      JsonDocument ack;
      ack["op"] = "ack";
      ack["got"] = got;
      usbReply(ack);
    }
    if (!ok) break;
  }
  out.close();
  downloadPct = -1;
  uint8_t digest[32];
  mbedtls_sha256_finish_ret(&sha, digest);
  mbedtls_sha256_free(&sha);
  if (!ok) {
    LittleFS.remove("/a/usb.tmp");
    return usbError("asset", "Transfert USB interrompu ou mémoire pleine.");
  }

  File a = LittleFS.open("/a/usb.tmp", "r");
  uint8_t head[12];
  int n = 0, w = 0, h = 0;
  if (a && a.read(head, 12) == 12 && memcmp(head, "HCF1", 4) == 0) {
    w = head[4] | (head[5] << 8);
    h = head[6] | (head[7] << 8);
    n = head[8] | (head[9] << 8);
  }
  if (a) a.close();
  if (w != SCREEN_W || h != SCREEN_H || n < 1 || n > MAX_FRAMES || size != 12 + (size_t)n * 2 + (size_t)n * FRAME_BYTES) {
    LittleFS.remove("/a/usb.tmp");
    return usbError("asset", "Format de média invalide.");
  }
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  String hash = hex;
  if (LittleFS.exists(assetPath(hash))) LittleFS.remove("/a/usb.tmp");
  else LittleFS.rename("/a/usb.tmp", assetPath(hash));
  noteRecentUpload(hash);

  JsonDocument d;
  d["op"] = "asset";
  d["ok"] = true;
  d["hash"] = hash;
  d["frames"] = n;
  d["bytes"] = size;
  usbReply(d);
}

static void usbHandle(const String &line) {
  JsonDocument cmd;
  if (deserializeJson(cmd, line)) return;  // bruit sur la ligne : ignoré
  String op = String(cmd["op"] | "");

  // Bluetooth : rien ne passe avant l'autorisation (clé de la barrette, ou BOOT sur la barrette).
  if (cmdLink == &bleLink && !bleAuthed) {
    if (op != "auth") return usbError(op.c_str(), "Connexion Bluetooth pas encore autorisée.");
    String given = String(cmd["token"] | "");
    if (given.length() && given == token) {
      bleAuthed = true;
    } else {
      blePrompt = 1;  // la barrette demande, l'écran l'affiche
      hcLog("Bluetooth : nouveau téléphone, en attente de BOOT");
      for (uint32_t t0 = millis(); blePrompt == 1 && millis() - t0 < 20000;) delay(50);
      bleAuthed = blePrompt == 2;
      blePrompt = 0;
      hcLog(bleAuthed ? "Bluetooth : téléphone accepté" : "Bluetooth : téléphone refusé");
    }
    if (!bleAuthed) return usbError("auth", "Refusé sur la barrette (ou pas de réponse en 20 s).");
    JsonDocument d;
    d["op"] = "auth";
    d["ok"] = true;
    return usbReply(d);
  }

  if (op == "status") {
    clockHint(cmd["now"]);  // le site donne l'heure dès qu'il se connecte
    JsonDocument d;
    buildLocalStatus(d);
    d["op"] = "status";
    d["local"] = false;
    d["usb"] = true;
    d["ble"] = cmdLink == &bleLink;
    return usbReply(d);
  }
  if (op == "get") {
    String hash = String(cmd["hash"] | "");
    File a = LittleFS.open(assetPath(hash), "r");
    if (hash.length() != 64 || !a) return usbError("get", "Média introuvable.");
    JsonDocument d;
    d["op"] = "get";
    d["ok"] = true;
    d["size"] = a.size();
    usbReply(d);
    static uint8_t buf[4096];
    for (size_t n; (n = a.read(buf, sizeof(buf))) > 0;) {
      if (!usbWriteAll(buf, n)) break;
    }
    a.close();
    return;
  }
  if (op == "asset") return usbReceiveAsset(cmd["size"] | 0);
  if (op == "scene") {
    size_t size = cmd["size"] | 0;
    if (size == 0 || size > 16384) return usbError("scene", "Taille de scène invalide.");
    JsonDocument ready;
    ready["op"] = "ready";
    usbReply(ready);
    String body;
    body.reserve(size);
    static uint8_t buf[1024];
    for (size_t got = 0; got < size;) {
      size_t n = min(sizeof(buf), size - got);
      if (!usbRead(buf, n)) return usbError("scene", "Transfert USB interrompu.");
      body.concat((const char *)buf, n);
      got += n;
    }
    String err = applySceneJson(body);
    if (err.length()) return usbError("scene", err);
    JsonDocument d;
    buildLocalStatus(d);
    d["op"] = "scene";
    d["ok"] = true;
    d["local"] = false;
    d["usb"] = true;
    d["ble"] = cmdLink == &bleLink;
    return usbReply(d);
  }
  usbError("error", "Commande inconnue.");
}

// Lit les commandes d'un lien (USB ou Bluetooth), ligne par ligne.
static void linkLoop(Stream *src) {
  String line;
  for (;;) {
    while (src->available() > 0) {
      int c = src->read();
      if (c < 0) break;
      if (c == '\n') {
        line.trim();
        if (line.length()) {
          xSemaphoreTake(linkMutex, portMAX_DELAY);
          cmdLink = src;
          usbHandle(line);
          cmdLink = &Serial;
          xSemaphoreGive(linkMutex);
        }
        line = "";
      } else if (line.length() < 2048) {
        line += (char)c;
      }
    }
    delay(5);
  }
}

static void usbTask(void *) { linkLoop(&Serial); }
static void bleTask(void *) { linkLoop(&bleLink); }

// ---------------------------------------------------------------- boutons

struct Button {
  int pin;
  bool down;
  uint32_t since;
  bool longFired;
  explicit Button(int p) : pin(p), down(false), since(0), longFired(false) {}
};

Button btnBoot(PIN_BTN_BOOT);
Button btnKey(PIN_BTN_KEY);

// Renvoie 1 pour un appui court, 2 pour un appui long (3 s), 0 sinon.
static int readButton(Button &b) {
  bool pressed = digitalRead(b.pin) == LOW;
  uint32_t now = millis();
  if (pressed && !b.down) {
    b.down = true;
    b.since = now;
    b.longFired = false;
  } else if (pressed && b.down && !b.longFired && now - b.since > 3000) {
    b.longFired = true;
    return 2;
  } else if (!pressed && b.down) {
    b.down = false;
    if (!b.longFired && now - b.since > 40) return 1;
  }
  return 0;
}

// ---------------------------------------------------------------- extinction

static const uint32_t WAKE_HOLD_MS = 1500;  // appui long pour rallumer : pas de réveil dans les cheveux

// Veille profonde sans rien d'autre allumé : écran et son alimentation, rétroéclairage,
// Wi-Fi, radio. Seul le bouton IO14 reste surveillé.
static void deepSleepNow() {
  if (WiFi.getMode() != WIFI_OFF) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  pinMode(PIN_BL, OUTPUT);
  digitalWrite(PIN_BL, LOW);
  pinMode(PIN_POWER_ON, OUTPUT);
  digitalWrite(PIN_POWER_ON, LOW);
  gpio_hold_en((gpio_num_t)PIN_BL);
  gpio_hold_en((gpio_num_t)PIN_POWER_ON);
  gpio_deep_sleep_hold_en();

  rtc_gpio_pullup_en((gpio_num_t)PIN_BTN_KEY);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_BTN_KEY);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_BTN_KEY, 0);
  esp_deep_sleep_start();
}

static void powerOff() {
  saveClock();
  tft.setRotation(settings.flip ? 3 : 1);
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setFreeFont(&FreeSansBold12pt7b);
  tft.drawString("Extinction", SCREEN_W / 2, 70);
  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.drawString("Maintiens IO14 pour rallumer", SCREEN_W / 2, 110);
  delay(1500);
  // Le bouton encore enfoncé réveillerait la carte tout de suite.
  while (digitalRead(PIN_BTN_KEY) == LOW) delay(10);
  delay(100);

  ledcWrite(0, 0);
  tft.writecommand(0x28);  // affichage coupé
  tft.writecommand(0x10);  // contrôleur en veille
  delay(120);
  deepSleepNow();
}

// Réveil par IO14 : on ne rallume que si le bouton reste enfoncé 1,5 s.
// Un simple effleurement rendort la carte avant même d'allumer l'écran.
static void checkWakeHold() {
  if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_EXT0) return;
  pinMode(PIN_BTN_KEY, INPUT_PULLUP);
  uint32_t start = millis();
  while (millis() - start < WAKE_HOLD_MS) {
    if (digitalRead(PIN_BTN_KEY) == HIGH) deepSleepNow();
    delay(10);
  }
}

// ---------------------------------------------------------------- menu sur la barrette
//
// BOOT ouvre le menu. Dedans : IO14 passe à la ligne suivante, BOOT choisit.
// Il se ferme seul après 10 s sans appui.

enum MenuItem { M_SLIDE, M_PAIR, M_BRIGHT, M_ECO, M_AUTO, M_FLIP, M_BATT, M_DIRECT, M_BLE, M_UPDATE, M_INFO, M_INTRO, M_GIFT, M_OFF, M_CLOSE, M_COUNT };
static const char *MENU_LABELS[M_COUNT] = {
  "Apparence", "Associer un telephone", "Luminosite", "Mode eco", "Changement auto", "Retourner l'ecran",
  "Batterie a l'ecran", "Wi-Fi direct", "Bluetooth", "Mise a jour", "Infos", "Presentation", "Mode cadeau", "Eteindre", "Fermer",
};
static const int BRIGHT_STEPS[] = {20, 40, 60, 80, 100};
static const int AUTO_STEPS[] = {0, 5, 10, 30, 60, 300};
static const uint32_t MENU_IDLE_MS = 10000;

static bool menuOpen = false;
static bool infoOpen = false;
static bool updateOpen = false;
static int menuIndex = 0;
static uint32_t menuSeen = 0;

static String autoLabel(int s) {
  if (s <= 0) return "non";
  if (s < 60) return String(s) + " s";
  return String(s / 60) + " min";
}

static String menuValue(int item) {
  switch (item) {
    case M_SLIDE: return String(currentSlide + 1) + "/" + String(slideCount);
    case M_BRIGHT: return String(settings.brightness) + " %";
    case M_ECO: return settings.eco ? "oui" : "non";
    case M_BLE: return bleOn ? "allume" : bleWakeRequested ? "..." : "eteint";
    case M_AUTO: return autoLabel(settings.autoSwitch);
    case M_FLIP: return settings.flip ? "oui" : "non";
    case M_BATT: return settings.batteryShow == 0 ? "jamais" : settings.batteryShow == 1 ? "si faible" : "toujours";
    case M_DIRECT: return apActive ? "allume" : "";
    case M_UPDATE: return otaState == OTA_AVAILABLE ? String(otaVersion) + " dispo" : String(FW_VERSION);
    default: return "";
  }
}

static int nextStep(const int *steps, int count, int current) {
  for (int i = 0; i < count; i++) {
    if (steps[i] > current) return steps[i];
  }
  return steps[0];
}

// Un réglage changé sur la barrette est écrit dans sa scène et renvoyé au site,
// comme un changement fait en direct.
static void saveSettings() {
  File f = LittleFS.open("/scene.json", "r");
  JsonDocument doc;
  bool ok = f && !deserializeJson(doc, f);
  if (f) f.close();
  if (!ok) return;  // pas encore de scène : le réglage vaut jusqu'au prochain envoi
  doc["brightness"] = settings.brightness;
  doc["flip"] = settings.flip;
  doc["eco"] = settings.eco;
  doc["autoSwitch"] = settings.autoSwitch;
  static const char *BS[] = {"never", "low", "always"};
  doc["battery"] = BS[settings.batteryShow];
  f = LittleFS.open("/scene.json", "w");
  serializeJson(doc, f);
  f.close();
  Preferences lprefs;
  lprefs.begin("hc", false);
  lprefs.putBool("lp", true);
  lprefs.end();
}

static void drawMenu() {
  spr.fillSprite(TFT_BLACK);
  const int rowH = 30;
  const int top = 14;
  const int visible = 4;
  int first = constrain(menuIndex - 1, 0, M_COUNT - visible);
  for (int r = 0; r < visible; r++) {
    int item = first + r;
    int y = top + r * rowH;
    bool sel = item == menuIndex;
    if (sel) {
      spr.fillRoundRect(8, y, SCREEN_W - 16, rowH - 4, 6, 0x2104);
      spr.fillRect(8, y + 6, 3, rowH - 16, TFT_RED);
    }
    spr.setFreeFont(&FreeSansBold9pt7b);
    spr.setTextDatum(ML_DATUM);
    spr.setTextColor(item == M_OFF ? (sel ? TFT_RED : 0xB000) : (sel ? TFT_WHITE : TFT_LIGHTGREY));
    spr.drawString(MENU_LABELS[item], 22, y + rowH / 2 - 2);
    spr.setTextFont(2);
    spr.setTextDatum(MR_DATUM);
    spr.setTextColor(sel ? TFT_WHITE : TFT_DARKGREY);
    spr.drawString(menuValue(item), SCREEN_W - 20, y + rowH / 2 - 2);
  }
  // Position dans la liste.
  int barH = (SCREEN_H - 50) * visible / M_COUNT;
  int barY = top + (SCREEN_H - 50 - barH) * first / (M_COUNT - visible);
  spr.fillRect(SCREEN_W - 4, barY, 2, barH, TFT_DARKGREY);
  spr.setTextFont(2);
  spr.setTextDatum(BC_DATUM);
  spr.setTextColor(TFT_DARKGREY);
  spr.drawString("IO14 suivant   BOOT choisir", SCREEN_W / 2, SCREEN_H - 6);
}

static void drawInfo() {
  spr.fillSprite(TFT_BLACK);
  int mv = batteryMillivolts();
  bool usb = onUsbPower();
  int pct = batteryPercent();
  String lines[5] = {
    usb ? String("Alimentee en USB") : String("Batterie ") + pct + " %  (" + String(mv / 1000.0f, 2) + " V)",
    wifiOnline ? String("Wi-Fi ") + WiFi.SSID() : String("Wi-Fi externe : aucun"),
    apActive ? String("Wi-Fi direct : ") + apName() : String("Wi-Fi direct : eteint"),
    String("Firmware ") + FW_VERSION,
    String("Id ") + deviceId,
  };
  spr.setFreeFont(&FreeSansBold9pt7b);
  spr.setTextDatum(TL_DATUM);
  spr.setTextColor(TFT_WHITE);
  spr.drawString("Infos", 16, 10);
  spr.setTextFont(2);
  for (int i = 0; i < 5; i++) {
    spr.setTextColor(i == 0 ? TFT_WHITE : TFT_LIGHTGREY);
    spr.drawString(lines[i], 16, 38 + i * 20);
  }
  spr.setTextDatum(BC_DATUM);
  spr.setTextColor(TFT_DARKGREY);
  spr.drawString("Un bouton pour revenir", SCREEN_W / 2, SCREEN_H - 6);
}

// Écran « Mise à jour » : cherche, propose, puis montre la progression.
static void drawUpdate() {
  spr.fillSprite(TFT_BLACK);
  String title, line, hint = "IO14 fermer";
  bool ready = otaReady();
  if (!ready) {
    title = "Cable necessaire";
    line = "Un dernier flash USB, puis tout en Wi-Fi.";
  } else if (otaState == OTA_DOWNLOAD) {
    title = "Installation " + String(otaPct) + " %";
    line = "Ne m'eteins pas, une petite minute.";
    hint = "";
  } else if (otaState == OTA_DONE) {
    title = "C'est installe";
    line = "Je redemarre.";
    hint = "";
  } else if (otaRequest) {
    title = otaRequest == 2 ? "Preparation..." : "Recherche...";
    line = "Jusqu'a 30 secondes.";
  } else if (otaState == OTA_AVAILABLE) {
    title = String("Version ") + otaVersion;
    line = String("Installee : ") + FW_VERSION;
    hint = "BOOT installer   IO14 fermer";
  } else if (otaState == OTA_FAILED) {
    title = "Ca n'a pas marche";
    line = otaError;
    hint = "BOOT reessayer   IO14 fermer";
  } else {
    title = "A jour";
    line = String("Version ") + FW_VERSION;
    hint = "BOOT verifier   IO14 fermer";
  }
  spr.setTextDatum(TL_DATUM);
  spr.setFreeFont(&FreeSansBold12pt7b);
  spr.setTextColor(TFT_WHITE);
  spr.drawString(title, 16, 34);
  spr.setTextFont(2);
  spr.setTextColor(TFT_LIGHTGREY);
  spr.drawString(line, 16, 72);
  if (ready && otaState == OTA_DOWNLOAD) {
    spr.fillRect(16, 108, SCREEN_W - 32, 6, 0x2104);
    spr.fillRect(16, 108, (SCREEN_W - 32) * otaPct / 100, 6, TFT_RED);
  }
  spr.setTextDatum(BC_DATUM);
  spr.setTextColor(TFT_DARKGREY);
  spr.drawString(hint, SCREEN_W / 2, SCREEN_H - 6);
}

static void otaAsk(int what) {
  otaRequest = what;
  syncRequested = true;  // réveille le Wi-Fi s'il est au repos (mode éco)
}

// Renvoie true si l'apparence a changé (l'affichage repart de zéro).
static bool menuSelect() {
  switch (menuIndex) {
    case M_SLIDE:
      if (slideCount > 1) {
        currentSlide = (currentSlide + 1) % slideCount;
        return true;
      }
      break;
    case M_BRIGHT:
      settings.brightness = nextStep(BRIGHT_STEPS, 5, settings.brightness);
      setBrightness(settings.brightness);
      saveSettings();
      break;
    case M_ECO:
      settings.eco = !settings.eco;
      ecoMode = settings.eco;
      saveSettings();
      hcLog(settings.eco ? "Mode éco activé" : "Mode éco coupé");
      break;
    case M_BLE:
      bleWakeRequested = true;  // relance aussi les 3 minutes
      break;
    case M_AUTO:
      settings.autoSwitch = nextStep(AUTO_STEPS, 6, settings.autoSwitch);
      saveSettings();
      break;
    case M_BATT:
      settings.batteryShow = (settings.batteryShow + 1) % 3;
      saveSettings();
      break;
    case M_FLIP:
      settings.flip = !settings.flip;
      tft.setRotation(settings.flip ? 3 : 1);
      saveSettings();
      break;
    case M_PAIR:
      menuOpen = false;
      bleWakeRequested = true;
      directPage = 2;
      break;
    case M_DIRECT:
      menuOpen = false;
      bleWakeRequested = true;
      apRequested = true;
      directPage = 0;
      syncRequested = true;
      break;
    case M_UPDATE:
      updateOpen = true;
      if (otaReady() && !otaRequest && otaState != OTA_AVAILABLE) otaAsk(1);
      break;
    case M_INFO:
      infoOpen = true;
      break;
    case M_INTRO:
      menuOpen = false;
      introStart();
      break;
    case M_GIFT: {
      // Prête à offrir : elle s'éteint, et la présentation se lance au prochain allumage.
      Preferences gp;
      gp.begin("hc", false);
      gp.putBool("gift", true);
      gp.end();
      hcLog("Mode cadeau : présentation au prochain allumage");
      screenMessage("Prete a offrir", "Presentation au prochain", "allumage (IO14 1,5 s).");
      delay(3500);
      powerOff();
      break;
    }
    case M_OFF:
      powerOff();
      break;
    case M_CLOSE:
      menuOpen = false;
      break;
  }
  return false;
}

// ---------------------------------------------------------------- démarrage

void setup() {
  checkWakeHold();
  // Relâche les broches maintenues pendant la veille.
  gpio_hold_dis((gpio_num_t)PIN_BL);
  gpio_hold_dis((gpio_num_t)PIN_POWER_ON);
  gpio_deep_sleep_hold_dis();

  pinMode(PIN_POWER_ON, OUTPUT);
  digitalWrite(PIN_POWER_ON, HIGH);
  pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
  pinMode(PIN_BTN_KEY, INPUT_PULLUP);
  // USB natif via TinyUSB (ARDUINO_USB_MODE=0) : contrôle de flux de bout en bout,
  // contrairement au port USB-JTAG intégré qui perdait des octets.
  Serial.setRxBufferSize(16384);
  Serial.setTxTimeoutMs(50);
  Serial.begin(115200);

  // Réveil par IO14 : l'appui qui rallume ne doit pas changer d'apparence.
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    btnKey.down = true;
    btnKey.longFired = true;
    btnKey.since = millis();
  }

  tft.init();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_BL, 0);
  setBrightness(80);

  uint64_t mac = ESP.getEfuseMac();
  char id[13];
  snprintf(id, sizeof(id), "%02x%02x%02x%02x%02x%02x", (uint8_t)mac, (uint8_t)(mac >> 8), (uint8_t)(mac >> 16),
           (uint8_t)(mac >> 24), (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
  deviceId = id;

  prefs.begin("hc", false);
  token = prefs.getString("token", "");
  if (token.length() != 32) {
    token = randomHex(16);
    prefs.putString("token", token);
  }
  prefs.end();

  if (!LittleFS.begin(true)) {
    screenMessage("Erreur memoire", "LittleFS ne demarre pas.");
    delay(5000);
  }
  if (!LittleFS.exists("/a")) LittleFS.mkdir("/a");
  // Fichiers de la version 0.1 (un seul média).
  LittleFS.remove("/asset.bin");
  LittleFS.remove("/asset.tmp");

  spr.setColorDepth(16);
  if (!spr.createSprite(SCREEN_W, SCREEN_H)) {
    screenMessage("Erreur memoire", "PSRAM indisponible.");
    while (true) delay(1000);
  }

  // Premier démarrage (rien d'affiché, aucun Wi-Fi enregistré) : on ouvre le mode direct.
  prefs.begin("hc", true);
  bool hasNetworks = prefs.getInt("ns", 0) > 0;
  prefs.end();
  prefs.begin("hc", false);
  bool gift = prefs.getBool("gift", false);
  if (gift) prefs.remove("gift");
  prefs.end();
  if (gift) {
    introStart();  // mode cadeau : premier allumage chez la personne qui la reçoit
  } else if (!hasNetworks && !LittleFS.exists("/scene.json")) {
    // Premier allumage : la présentation, puis le Wi-Fi direct (allumé pendant ce temps).
    apRequested = true;
    introStart();
  }

  logMutex = xSemaphoreCreateMutex();
  applyTimezone("");
  restoreClock();
  hcLog(String("Démarrage, firmware ") + FW_VERSION + ", id " + deviceId);
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) { wifiReason = info.wifi_sta_disconnected.reason; },
               ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
  xTaskCreatePinnedToCore(localTask, "local", 12288, nullptr, 1, nullptr, 0);
  linkMutex = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(usbTask, "usb", 8192, nullptr, 1, nullptr, 0);
  bleBegin();
  bleReady = true;
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 1, nullptr, 0);
  // Tout a démarré : une version qu'on vient d'installer est gardée (sinon, retour à l'ancienne).
  esp_ota_mark_app_valid_cancel_rollback();
}


// ---------------------------------------------------------------- présentation
//
// Au premier allumage (le déballage), la barrette se présente : ce qu'elle est, ce qu'elle
// sait faire, ses boutons, sa batterie. Puis elle enchaîne sur le QR pour la configurer.
// IO14 : écran suivant · BOOT : passer. Rejouable depuis le menu (« Presentation »).

static bool introOpen = false;
static int introStep = 0;
static uint32_t introAt = 0;
static const int INTRO_STEPS = 7;
static const uint32_t INTRO_MS[INTRO_STEPS] = {3400, 3600, 5200, 4600, 5600, 4600, 15000};

static bool hasSavedNetworks() {
  Preferences p;
  p.begin("hc", true);
  bool has = p.getInt("ns", 0) > 0;
  p.end();
  return has;
}

static bool introHasNet = false;  // lu une fois au début : pas d'accès mémoire à chaque image

static void introStart() {
  introHasNet = hasSavedNetworks();
  introOpen = true;
  introStep = 0;
  introAt = millis();
}

// Fin de la présentation : on enchaîne sur la connexion du téléphone.
static void introFinish() {
  introOpen = false;
  if (hasSavedNetworks()) {
    directPage = 2;  // QR d'association au site
  } else {
    apRequested = true;  // Wi-Fi direct, puis ses deux QR
    directPage = 0;
    syncRequested = true;
  }
}

static void introNext() {
  if (++introStep >= INTRO_STEPS) introFinish();
  else introAt = millis();
}

static float ease(uint32_t t, uint32_t from, uint32_t len) {
  if (t <= from) return 0;
  float e = min(1.0f, (t - from) / (float)len);
  return 1 - (1 - e) * (1 - e) * (1 - e);
}

static uint16_t fade(uint16_t c, float a) { return spr.alphaBlend((uint8_t)(constrain(a, 0.0f, 1.0f) * 255), c, TFT_BLACK); }

static void introText(const char *txt, int x, int y, const GFXfont *f, uint16_t c, float a, uint8_t datum = TL_DATUM) {
  if (a <= 0.01f) return;
  // Une ligne trop longue pour l'écran passe à la taille de police en dessous.
  static const GFXfont *const STEPS[] = {&FreeSansBold24pt7b, &FreeSansBold18pt7b, &FreeSansBold12pt7b, &FreeSansBold9pt7b};
  int room = datum == MC_DATUM ? SCREEN_W - 16 : SCREEN_W - 8 - x;
  spr.setFreeFont(f);
  for (int i = 0; i < 3 && spr.textWidth(txt) > room; i++) {
    if (STEPS[i] == f) {
      f = STEPS[i + 1];
      spr.setFreeFont(f);
    }
  }
  spr.setTextDatum(datum);
  spr.setTextColor(fade(c, a));
  spr.drawString(txt, x, y);
}

static void introKey(int x, int y, const char *label, bool pressed, uint16_t acc) {
  spr.fillRoundRect(x, y + (pressed ? 3 : 0), 64, 28, 7, pressed ? acc : spr.color565(40, 40, 40));
  if (!pressed) spr.fillRoundRect(x, y + 25, 64, 6, 3, spr.color565(20, 20, 20));
  spr.setTextFont(2);
  spr.setTextDatum(MC_DATUM);
  spr.setTextColor(TFT_WHITE);
  spr.drawString(label, x + 32, y + 14 + (pressed ? 3 : 0));
}

static void drawIntro() {
  const uint16_t ACC = spr.color565(255, 92, 40);
  const uint16_t MUTED = spr.color565(150, 146, 140);
  uint32_t t = millis() - introAt;
  spr.fillSprite(TFT_BLACK);

  switch (introStep) {
    case 0: {  // le paquet s'ouvre
      float lid = ease(t, 700, 600);
      float out = ease(t, 1500, 500);
      int bx = 112, by = 92 + (int)(out * 90);
      spr.fillRoundRect(bx, by, 96, 62, 6, spr.color565(150, 40, 20));
      spr.fillRect(bx + 43, by, 10, 62, TFT_WHITE);
      int ly = 76 - (int)(lid * 120) + (int)(out * 90);
      spr.fillRoundRect(bx - 6, ly, 108, 20, 5, ACC);
      spr.fillRect(bx + 43, ly, 10, 20, TFT_WHITE);
      if (t > 750 && t < 2600) {  // confettis
        float k = (t - 750) / 1000.0f;
        for (int i = 0; i < 18; i++) {
          float ang = -1.4f + i * 0.165f;
          float v = 95 + (i * 37) % 60;
          int x = 160 + (int)(cosf(ang - 1.57f) * v * k * 1.6f);
          int y = 92 + (int)(sinf(ang - 1.57f) * v * k + 70 * k * k);
          uint16_t c = i % 3 == 0 ? ACC : i % 3 == 1 ? TFT_WHITE : spr.color565(255, 200, 60);
          spr.fillRect(x, y, 4, 4, c);
        }
      }
      introText("Surprise.", 160, 70, &FreeSansBold24pt7b, TFT_WHITE, ease(t, 1500, 500), MC_DATUM);
      break;
    }
    case 1: {  // ce que c'est
      float a = ease(t, 0, 600);
      int dx = (int)((1 - a) * 40);
      introText("C'est une barrette,", 22 + dx, 40, &FreeSansBold18pt7b, TFT_WHITE, a);
      introText("avec un vrai ecran.", 22 + dx, 80, &FreeSansBold18pt7b, ACC, ease(t, 500, 600));
      spr.fillRect(24, 128, (int)(ease(t, 900, 700) * 120), 4, ACC);
      break;
    }
    case 2: {  // démonstration : un texte qui défile sur des fonds qui changent
      static const uint16_t BGS[3] = {TFT_BLACK, 0xF8A3, 0x18AE};
      uint16_t bg = BGS[(t / 1700) % 3];
      spr.fillSprite(bg);
      spr.setFreeFont(&FreeSansBold24pt7b);
      spr.setTextDatum(ML_DATUM);
      spr.setTextColor(TFT_WHITE);
      const char *demo = "ask me about my hair clip";
      int w = spr.textWidth(demo);
      int x = SCREEN_W - (int)(t * 0.16f) % (w + SCREEN_W);
      spr.drawString(demo, x, 70);
      spr.fillRoundRect(14, 120, 240, 26, 13, TFT_BLACK);
      spr.setTextFont(2);
      spr.setTextDatum(ML_DATUM);
      spr.setTextColor(TFT_WHITE);
      spr.drawString("Texte, photo, GIF ou video.", 28, 133);
      break;
    }
    case 3: {  // tout se change depuis le téléphone
      float a = ease(t, 0, 500);
      spr.drawRoundRect(30, 30, 46, 86, 8, fade(TFT_WHITE, a));
      spr.fillRoundRect(36, 38, 34, 66, 4, fade(spr.color565(50, 50, 50), a));
      spr.fillRect(46, 108, 14, 3, fade(TFT_WHITE, a));
      for (int i = 0; i < 4; i++) {  // ce qui part du téléphone vers la barrette
        int px = 84 + (int)((t / 8 + i * 10) % 36);
        spr.fillRect(px, 70, 5, 5, fade(ACC, a * (1 - (px - 84) / 36.0f)));
      }
      introText("Tout se change", 130, 38, &FreeSansBold12pt7b, TFT_WHITE, a);
      introText("depuis ton", 130, 64, &FreeSansBold12pt7b, TFT_WHITE, ease(t, 250, 500));
      introText("telephone.", 130, 90, &FreeSansBold12pt7b, ACC, ease(t, 500, 500));
      introText("Sans appli, sans compte.", 30, 128, &FreeSans9pt7b, MUTED, ease(t, 1000, 600));
      break;
    }
    case 4: {  // les boutons
      bool p14 = (t / 900) % 2 == 0;
      introKey(22, 26, "IO14", p14, ACC);
      introKey(22, 72, "BOOT", !p14, ACC);
      introText("Apparence suivante", 100, 32, &FreeSansBold12pt7b, p14 ? TFT_WHITE : MUTED, 1);
      introText("Ouvrir le menu", 100, 78, &FreeSansBold12pt7b, p14 ? MUTED : TFT_WHITE, 1);
      introText("IO14 maintenu 3 s : eteindre.", 22, 122, &FreeSans9pt7b, MUTED, ease(t, 600, 600));
      break;
    }
    case 5: {  // la batterie
      int fill = (int)(((t % 2400) / 2400.0f) * 64);
      fill = fill * 52 / 64;
      spr.drawRoundRect(22, 46, 64, 36, 6, TFT_WHITE);
      spr.fillRect(86, 57, 4, 14, TFT_WHITE);
      spr.fillRect(28, 52, fill, 24, fill > 40 ? spr.color565(80, 200, 110) : ACC);
      introText("Recharge en USB-C.", 104, 40, &FreeSansBold12pt7b, TFT_WHITE, ease(t, 0, 500));
      introText("Eteinte, elle ne", 104, 72, &FreeSans9pt7b, MUTED, ease(t, 400, 500));
      introText("consomme rien.", 104, 92, &FreeSans9pt7b, MUTED, ease(t, 400, 500));
      introText("Rallumer : IO14 maintenu 1,5 s.", 26, 126, &FreeSans9pt7b, TFT_WHITE, ease(t, 900, 500));
      break;
    }
    case 6: {  // on commence
      introText("On commence ?", 160, 58, &FreeSansBold24pt7b, TFT_WHITE, ease(t, 0, 500), MC_DATUM);
      float pulse = 0.55f + 0.45f * sinf(t / 260.0f);
      introKey(40, 100, "BOOT", false, ACC);
      spr.drawRoundRect(37, 97, 70, 37, 9, fade(ACC, pulse));
      introText("Appuie pour relier", 118, 100, &FreeSans9pt7b, TFT_WHITE, ease(t, 300, 500));
      introText(introHasNet ? "ton telephone." : "ton telephone (Wi-Fi).", 118, 120, &FreeSans9pt7b, MUTED, ease(t, 300, 500));
      break;
    }
  }

  // Bas de l'écran : où on en est, et quoi faire.
  for (int i = 0; i < INTRO_STEPS; i++) {
    int x = SCREEN_W - 14 - (INTRO_STEPS - i) * 12;
    if (i == introStep) spr.fillRoundRect(x - 4, 158, 14, 5, 2, ACC);
    else spr.fillRoundRect(x, 158, 5, 5, 2, i < introStep ? MUTED : spr.color565(60, 60, 60));
  }
  if (introStep < INTRO_STEPS - 1) {
    spr.setTextFont(1);
    spr.setTextDatum(BL_DATUM);
    spr.setTextColor(spr.color565(110, 106, 100));
    spr.drawString("IO14 suite  BOOT passer", 12, 166);
  }
}

// ---------------------------------------------------------------- affichage

static const GFXfont *fontFor(int size) {
  if (size <= 1) return &FreeSansBold12pt7b;
  if (size == 2) return &FreeSansBold18pt7b;
  return &FreeSansBold24pt7b;
}


static uint16_t hue565(int h);

// ---------------------------------------------------------------- cadres
//
// Dessinés par-dessus le fond, sous le texte. Les mêmes que l'aperçu du site (app.js).

static void heartPx(int x, int y, int s, uint16_t c) {
  static const char *H[] = {"0110110", "1111111", "1111111", "0111110", "0011100", "0001000"};
  for (int r = 0; r < 6; r++)
    for (int k = 0; k < 7; k++)
      if (H[r][k] == '1') spr.fillRect(x + k * s, y + r * s, s, s, c);
}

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

static inline uint16_t sw16(uint16_t v) { return (v >> 8) | (v << 8); }
static inline uint16_t mix565(uint16_t a, uint16_t b, int k) {  // k sur 32 : part de b
  uint32_t ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31;
  uint32_t rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  return ((ra + ((int)(rb - ra) * k >> 5)) << 11) | ((ga + ((int)(gb - ga) * k >> 5)) << 5) | (ba + ((int)(bb - ba) * k >> 5));
}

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


// ---------------------------------------------------------------- jauge de batterie
//
// Petite pile en haut à droite : verte, orange sous 40 %, rouge clignotante sous 10 %.
// Sur USB, un éclair (la tension ne dit plus rien de la charge).
static void drawBatteryGauge(uint32_t now) {
  if (settings.batteryShow == 0) return;
  bool usb = onUsbPower();
  int pct = batteryPercent();
  if (settings.batteryShow == 1 && (usb || pct > 20)) return;
  const int w = 26, h = 13, x = SCREEN_W - w - 8, y = 6;
  spr.fillRoundRect(x - 3, y - 3, w + 9, h + 6, 4, spr.color565(20, 20, 20));  // pastille : lisible sur tout fond
  spr.drawRoundRect(x, y, w, h, 3, TFT_WHITE);
  spr.fillRect(x + w, y + 4, 2, h - 8, TFT_WHITE);
  if (usb) {
    uint16_t c = spr.color565(255, 210, 60);
    spr.fillTriangle(x + 14, y + 1, x + 8, y + 7, x + 13, y + 7, c);
    spr.fillTriangle(x + 12, y + h - 2, x + 18, y + 5, x + 13, y + 5, c);
    return;
  }
  if (pct <= 10 && (now / 500) % 2) return;  // presque vide : elle clignote
  uint16_t c = pct <= 10 ? TFT_RED : pct <= 40 ? spr.color565(255, 160, 40) : spr.color565(80, 210, 110);
  spr.fillRect(x + 2, y + 2, max(2, (w - 4) * pct / 100), h - 4, c);
}

// Batterie vide : on prévient, puis on s'éteint avant que la LiPo descende trop bas.
static void checkBatteryEmpty() {
  static uint32_t lowSince = 0;
  if (onUsbPower() || batteryAvg == 0 || batteryAvg > 3350) {
    lowSince = 0;
    return;
  }
  if (!lowSince) {
    lowSince = millis();
    hcLog("Batterie vide (" + String((int)batteryAvg) + " mV) : extinction dans 10 s");
  }
  if (millis() - lowSince > 10000) {
    screenMessage("Batterie vide", "Recharge-la en USB-C.", "");
    delay(2500);
    powerOff();
  }
}


// ---------------------------------------------------------------- le jour J
//
// Les 10 dernières secondes d'un décompte s'affichent en grand ; à zéro, une minute de feux
// d'artifice avec le message de fin en arc-en-ciel. Même chorégraphie que l'aperçu du site.
static const long CELEBRATE_S = 60;

// Secondes restantes d'un décompte (négatif une fois passé), ou LONG_MAX sans heure.
static long countdownLeft(const Slide &sl) {
  if (sl.kind != 2 || !sl.target || !timeValid()) return LONG_MAX;
  return (long)((long long)sl.target - time(nullptr));
}

static uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
  return x;
}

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

// Texte affiché par une apparence : le sien, l'heure, ou le compte à rebours.
static String slideText(const Slide &sl) {
  if (sl.kind == 0) return sl.text;
  if (!timeValid()) return sl.kind == 1 ? String("--:--") : sl.cdLabel + " ...";
  time_t now = time(nullptr);
  char buf[48];
  if (sl.kind == 1) {
    struct tm lt;
    localtime_r(&now, &lt);
    snprintf(buf, sizeof(buf), sl.clockSeconds ? "%02d:%02d:%02d" : "%02d:%02d", lt.tm_hour, lt.tm_min, lt.tm_sec);
    String out = buf;
    if (sl.clockDate) out += String("  ") + DAYS_FR[lt.tm_wday] + " " + lt.tm_mday + " " + MONTHS_FR[lt.tm_mon];
    return out;
  }
  long long left = (long long)sl.target - now;
  if (left <= 0) return sl.cdDone.length() ? sl.cdDone : sl.cdLabel;
  int d = left / 86400, h = left / 3600 % 24, m = left / 60 % 60, sec = left % 60;
  if (d > 0 && sl.cdSeconds) snprintf(buf, sizeof(buf), "%dj %02dh %02dm %02ds", d, h, m, sec);
  else if (d > 0) snprintf(buf, sizeof(buf), "%dj %02dh %02dm", d, h, m);
  else snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, m, sec);
  return sl.cdLabel.length() ? sl.cdLabel + " " + buf : String(buf);
}

static uint16_t hue565(int h) {
  h = ((h % 360) + 360) % 360;
  int x = 255 * (60 - abs(h % 120 - 60)) / 60;
  int r = h < 60 ? 255 : h < 120 ? x : h < 240 ? 0 : h < 300 ? x : 255;
  int g = h < 60 ? x : h < 180 ? 255 : h < 240 ? x : 0;
  int b = h < 120 ? 0 : h < 180 ? x : h < 300 ? 255 : x;
  return tft.color565(r, g, b);
}

// Dessine le texte avec son effet. x : bord gauche, y : milieu de la ligne.
static void drawSlideText(const Slide &sl, const String &txt, int x, int y, bool shadow, uint32_t now, uint32_t since) {
  String shown = txt;
  switch (sl.effect) {
    case 2:  // clignote
      if ((now / 450) % 2) return;
      break;
    case 3:  // rebond
      y -= (int)(fabsf(sinf(now / 220.0f)) * 14);
      break;
    case 5: {  // machine à écrire : les lettres arrivent une à une, puis on recommence
      int n = (int)((now - since) / 110) % (int)(txt.length() + 20);
      shown = txt.substring(0, min<int>(n, txt.length()));
      break;
    }
  }
  spr.setTextDatum(ML_DATUM);
  if (sl.effect == 1 || sl.effect == 4) {  // arc-en-ciel et vague : lettre par lettre
    int cx = x;
    for (int i = 0; i < (int)shown.length(); i++) {
      String ch = shown.substring(i, i + 1);
      int cy = y + (sl.effect == 4 ? (int)(sinf(now / 180.0f + i * 0.55f) * 9) : 0);
      if (shadow) {
        spr.setTextColor(TFT_BLACK);
        spr.drawString(ch, cx + 2, cy + 2);
      }
      spr.setTextColor(sl.effect == 1 ? hue565(i * 24 + now / 8) : sl.textColor);
      spr.drawString(ch, cx, cy);
      cx += spr.textWidth(ch);
    }
    return;
  }
  if (sl.effect == 6) {  // contour : le texte se lit sur n'importe quel fond
    uint16_t edge = sl.textColor == TFT_BLACK ? TFT_WHITE : TFT_BLACK;
    spr.setTextColor(edge);
    for (int dx = -2; dx <= 2; dx += 2)
      for (int dy = -2; dy <= 2; dy += 2)
        if (dx || dy) spr.drawString(shown, x + dx, y + dy);
  } else if (shadow) {
    spr.setTextColor(TFT_BLACK);
    spr.drawString(shown, x + 2, y + 2);
  }
  spr.setTextColor(sl.textColor);
  spr.drawString(shown, x, y);
}

// Mode éco : 80 MHz suffisent pour une apparence. Pleine vitesse dès qu'il se passe quelque chose
// (transition, envoi, téléphone connecté). De 80 à 240 MHz, les radios et l'USB gardent leur horloge.
static void cpuSpeed(bool full) {
  uint32_t mhz = full ? 240 : 80;
  if (getCpuFrequencyMhz() != mhz) setCpuFrequencyMhz(mhz);
}

static uint32_t ecoDrawnAt = 0;  // dernière image dessinée, 0 pour forcer la suivante

void loop() {
  static int frame = 0;
  static uint32_t frameStarted = 0;
  static uint32_t slideStarted = 0;
  static float textX = SCREEN_W;
  static int textW = 0;
  static uint32_t lastTick = millis();
  static uint32_t indicatorUntil = 0;
  static int shownPage = -1;
  static bool slideChanged = true;

  cpuSpeed(!ecoMode || transKind || slideChanged || reloadScene || introOpen || menuOpen || downloadPct >= 0 || updateOpen || apActive || bleLink.connected);

  int boot = readButton(btnBoot);
  int key = readButton(btnKey);
  if (boot || key || introOpen || menuOpen || infoOpen || directPage >= 0 || blePrompt == 1) ecoDrawnAt = 0;
  // Installation en cours : l'écran reste dessus et les boutons sont ignorés.
  if (otaState == OTA_DOWNLOAD || otaState == OTA_DONE) {
    updateOpen = true;
    ecoDrawnAt = 0;
    menuSeen = lastTick = millis();
    if (shownPage >= 0) tft.setRotation(settings.flip ? 3 : 1);
    shownPage = -1;
    drawUpdate();
    spr.pushSprite(0, 0);
    delay(50);
    return;
  }
  // IO14 maintenu 3 s : éteint, où qu'on soit.
  if (key == 2) powerOff();

  // Un téléphone demande à se connecter en Bluetooth : BOOT accepte, IO14 refuse.
  if (blePrompt == 1) {
    if (boot == 1) blePrompt = 2;
    else if (key == 1) blePrompt = 3;
    else {
      spr.fillSprite(TFT_BLACK);
      spr.setTextDatum(TL_DATUM);
      spr.setFreeFont(&FreeSansBold12pt7b);
      spr.setTextColor(TFT_WHITE);
      spr.drawString("Accepter ce", 18, 22);
      spr.drawString("telephone ?", 18, 50);
      spr.setFreeFont(&FreeSans9pt7b);
      spr.setTextColor(spr.color565(150, 146, 140));
      spr.drawString("Il veut se connecter en Bluetooth.", 18, 88);
      spr.setTextColor(TFT_WHITE);
      spr.drawString("BOOT : accepter   IO14 : refuser", 18, 124);
      if ((millis() / 500) % 2) spr.fillCircle(SCREEN_W - 22, 30, 6, spr.color565(60, 130, 255));
      spr.pushSprite(0, 0);
      delay(16);
      return;
    }
  }

  if (introOpen) {
    if (key == 1) introNext();
    else if (boot == 1) {
      // BOOT passe la présentation ; sur le dernier écran, il lance la connexion.
      introFinish();
    } else if (millis() - introAt > INTRO_MS[introStep]) introNext();
    if (introOpen) {
      drawIntro();
      spr.pushSprite(0, 0);
      lastTick = millis();
      delay(16);
      return;
    }
  }

  if (directPage >= 0) {
    // Écrans QR du mode direct : BOOT passe au suivant puis ferme, IO14 ferme.
    if (directPage == 2) {
      if (boot == 1 || key == 1) directPage = -1;
    } else if (boot == 1) directPage = directPage == 0 ? 1 : -1;
    if (directPage != 2 && key == 1) directPage = -1;
    if (directPage != 2 && boot == 2) {
      apStopRequested = true;
      directPage = -1;
    }
  } else if (updateOpen) {
    menuSeen = millis();
    if (key == 1) updateOpen = false;
    else if (boot == 1 && otaReady() && !otaRequest) otaAsk(otaState == OTA_AVAILABLE ? 2 : 1);
  } else if (infoOpen) {
    if (boot == 1 || key == 1) {
      infoOpen = false;
      menuSeen = millis();
    }
  } else if (menuOpen) {
    if (boot || key) menuSeen = millis();
    if (key == 1) menuIndex = (menuIndex + 1) % M_COUNT;
    if (boot == 1 && menuSelect()) slideChanged = true;
    if (millis() - menuSeen > MENU_IDLE_MS) menuOpen = false;
  } else {
    // Hors menu : IO14 change d'apparence, BOOT ouvre le menu.
    if (boot == 1) {
      menuOpen = true;
      menuIndex = 0;
      menuSeen = millis();
    }
    if (boot == 2) apStopRequested = true;
    if (key == 1 && slideCount > 1) {
      currentSlide = (currentSlide + 1) % slideCount;
      slideChanged = true;
      indicatorUntil = millis() + 1200;
    }
  }

  int page = directPage;
  if (page >= 0) {
    if (shownPage != page) screenDirect(page);
    shownPage = page;
    delay(20);
    return;
  }
  if (shownPage >= 0) {
    shownPage = -1;
    tft.setRotation(settings.flip ? 3 : 1);
  }

  if (reloadScene) {
    reloadScene = false;
    loadScene();
    slideChanged = true;
  }

  uint32_t now = millis();
  // Pendant le passage à zéro d'un décompte, on reste dessus (pas de changement automatique).
  long holdLeft = countdownLeft(slides[currentSlide]);
  bool holdFinale = holdLeft <= 10 && holdLeft > -CELEBRATE_S;
  if (!holdFinale && settings.autoSwitch > 0 && slideCount > 1 && now - slideStarted >= (uint32_t)settings.autoSwitch * 1000) {
    currentSlide = (currentSlide + 1) % slideCount;
    slideChanged = true;
  }

  if (menuOpen || infoOpen || updateOpen) {
    if (updateOpen) drawUpdate();
    else if (infoOpen) drawInfo();
    else drawMenu();
    spr.pushSprite(0, 0);
    lastTick = now;
    delay(20);
    return;
  }

  Slide &sl = slides[currentSlide];
  static String shownText;
  String txt = slideText(sl);  // l'heure et le décompte changent d'eux-mêmes
  if (!slideChanged && txt != shownText) {
    spr.setFreeFont(fontFor(sl.textSize));
    textW = spr.textWidth(txt);
    shownText = txt;
    ecoDrawnAt = 0;
  }
  if (slideChanged) {
    ecoDrawnAt = 0;
    slideChanged = false;
    // Le sprite contient encore l'image d'avant : c'est le point de départ de la transition.
    transitionBegin(settings.transition);
    spr.setFreeFont(fontFor(sl.textSize));
    textW = spr.textWidth(txt);
    shownText = txt;
    textX = SCREEN_W;
    frame = 0;
    frameStarted = now;
    slideStarted = now;
  }

  float dt = (now - lastTick) / 1000.0f;
  lastTick = now;

  // Fond : image de l'animation, ou couleur unie.
  uint8_t *frames = framesOf(currentSlide);
  bool newFrame = false;
  if (frames && sl.frameCount > 1 && now - frameStarted >= sl.delays[frame]) {
    // En éco les images sont plus espacées : on repart de l'heure prévue pour garder le bon rythme.
    uint32_t due = sl.delays[frame];
    frameStarted = ecoMode && now - frameStarted < due * 2 ? frameStarted + due : now;
    frame = (frame + 1) % sl.frameCount;
    newFrame = true;
  }
  long left = countdownLeft(sl);
  bool finale = left <= 10 && left > -CELEBRATE_S;
  if (ecoMode) {
    // Rien n'a bougé : on garde l'image à l'écran au lieu de la redessiner.
    bool textMoves = sl.textShow && txt.length() && (sl.speed > 0 || (sl.effect && sl.effect != 6));
    bool moving = newFrame || textMoves || sl.frameTheme || finale || transKind || now < indicatorUntil || downloadPct >= 0;
    if (!moving && ecoDrawnAt && now - ecoDrawnAt < ECO_REFRESH_MS) {
      delay(10);
      return;
    }
    ecoDrawnAt = now ? now : 1;
  }
  if (frames && sl.frameCount > 0) {
    memcpy(spr.getPointer(), frames + (size_t)frame * FRAME_BYTES, FRAME_BYTES);
  } else {
    spr.fillSprite(sl.bg);
  }
  if (sl.frameTheme) drawFrameTheme(sl.frameTheme, now);

  if (finale && left > 0) {
    // 10, 9, 8… en grand, qui palpitent à chaque seconde
    uint32_t ms = (uint32_t)(millis() % 1000);
    spr.setFreeFont(&FreeSansBold24pt7b);
    spr.setTextDatum(MC_DATUM);
    String num = String(left);
    uint16_t c = ms < 120 ? TFT_WHITE : hue565(left * 36);
    int dy = ms < 150 ? -6 : 0;
    spr.setTextColor(TFT_BLACK);
    spr.drawString(num, SCREEN_W / 2 + 3, SCREEN_H / 2 + 3 + dy);
    spr.setTextColor(c);
    spr.drawString(num, SCREEN_W / 2, SCREEN_H / 2 + dy);
    if (ms < 120) spr.drawRect(4, 4, SCREEN_W - 8, SCREEN_H - 8, TFT_WHITE);
  } else if (finale) {
    // Zéro : feux d'artifice, et le message de fin en arc-en-ciel qui ondule
    drawFireworks((uint32_t)(-left) * 1000 + millis() % 1000);
    static Slide party;
    party.effect = 4;
    party.textColor = sl.textColor;
    String msg = sl.cdDone.length() ? sl.cdDone : sl.cdLabel;
    spr.setFreeFont(fontFor(msg.length() > 14 ? 1 : 2));
    int mw = spr.textWidth(msg);
    party.effect = ((millis() / 3000) % 2) ? 1 : 4;
    drawSlideText(party, msg, max(6, (SCREEN_W - mw) / 2), SCREEN_H / 2, true, now, slideStarted);
  } else if (sl.textShow && txt.length()) {
    int x;
    if (sl.speed > 0) {
      textX -= sl.speed * dt;
      if (textX < -textW) textX = SCREEN_W;
      x = (int)textX;
    } else {
      x = (SCREEN_W - textW) / 2;
    }
    spr.setFreeFont(fontFor(sl.textSize));
    drawSlideText(sl, txt, x, sl.textY, frames != nullptr, now, slideStarted);
  }

  // « 2/4 » quelques instants après un changement d'apparence.
  if (now < indicatorUntil) {
    String label = String(currentSlide + 1) + "/" + String(slideCount);
    spr.fillRoundRect(SCREEN_W - 52, 6, 46, 22, 6, TFT_BLACK);
    spr.setTextFont(2);
    spr.setTextDatum(MC_DATUM);
    spr.setTextColor(TFT_WHITE);
    spr.drawString(label, SCREEN_W - 29, 17);
  }

  // Barre de progression pendant un téléchargement.
  int pct = downloadPct;
  if (pct >= 0) {
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W, 4, TFT_DARKGREY);
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W * pct / 100, 4, TFT_RED);
  }

  // millis() et non « now » : la transition a pu démarrer après le début de cette image.
  uint32_t tNow = millis();
  if (transKind && (int32_t)(tNow - transAt) < (int32_t)TRANS_MS) transitionApply(constrain((int32_t)(tNow - transAt), 0, (int32_t)TRANS_MS) / (float)TRANS_MS);
  else transKind = 0;
  drawBatteryGauge(now);
  checkBatteryEmpty();
  static uint32_t clockSavedAt = 0;
  if (now - clockSavedAt > 5UL * 60 * 1000) {
    clockSavedAt = now;
    saveClock();
  }

  spr.pushSprite(0, 0);
  uint32_t spent = millis() - now;
  if (ecoMode && !transKind) delay(spent + 5 < ECO_FRAME_MS ? ECO_FRAME_MS - spent : 5);
  else delay(10);
}
