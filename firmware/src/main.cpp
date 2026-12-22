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
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include "esp_ota_ops.h"
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include "qrcode.h"  // générateur QR fourni par ESP-IDF
#include "driver/rtc_io.h"
#include "driver/gpio.h"
#include "mbedtls/sha256.h"
#include "mbedtls/base64.h"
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

// Où la CI dépose chaque version (branche « firmware » du dépôt).
#ifndef HC_FIRMWARE
#define HC_FIRMWARE "https://raw.githubusercontent.com/SyanCode/HairclipSystem/firmware"
#endif

static const char *FW_VERSION = "0.17.0";

// Broches de la T-Display-S3
static const int PIN_POWER_ON = 15;  // alimente l'écran quand on est sur batterie
static const int PIN_BAT = 4;        // tension batterie / 2
static const int PIN_BTN_BOOT = 0;
static const int PIN_BTN_KEY = 14;
static const int PIN_BL = 38;

static const int MAX_NETWORKS = 3;

// ---------------------------------------------------------------- état partagé

TFT_eSPI tft;
TFT_eSprite spr(&tft);
#include "ui.h"  // tout le dessin (render.h, ui.h) se fait dans spr
Preferences prefs;

String deviceId;   // 12 caractères hexadécimaux, dérivés de l'adresse MAC
String token;      // 32 caractères hexadécimaux, créés au premier démarrage

volatile bool reloadScene = true;      // net -> affichage : une nouvelle scène est prête
volatile bool syncRequested = false;   // bouton -> net : se reconnecter maintenant
volatile bool apRequested = false;     // bouton -> local : allumer le Wi-Fi de la barrette
volatile bool apActive = false;
volatile bool apStopRequested = false;
volatile int directPage = PAGE_NONE;   // écran QR affiché (ConnectPage, dans ui.h)
volatile int otaPct = -1;              // -1 : pas de mise à jour en cours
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

struct Settings {
  int brightness = 80;
  bool flip = false;
  bool stayOnline = true;
  int autoSwitch = 0;  // secondes entre deux apparences, 0 = au bouton
  int autoOff = 0;     // minutes sans toucher à la barrette avant extinction, 0 = jamais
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
  return rgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
}

// ---------------------------------------------------------------- heure
//
// L'heure vient d'internet (NTP) quand la barrette est en ligne, sinon du téléphone à
// chaque envoi (champ « now » de la scène). Le fuseau (« tz », format POSIX) vient du site.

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

// Batterie presque vide : l'écran baisse de lui-même, pour tenir plus longtemps.
static const int SAVER_PCT = 15;
static const int SAVER_BRIGHTNESS = 35;

static void setBrightness(int pct) {
  if (batteryAvg > 0 && !onUsbPower() && batteryPercentFor((int)batteryAvg) <= SAVER_PCT) pct = min(pct, SAVER_BRIGHTNESS);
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

// ---------------------------------------------------------------- écrans QR

static int qrX = 0, qrY = 0, qrBox = 0;

static void qrDraw(esp_qrcode_handle_t qr) {
  int size = esp_qrcode_get_size(qr);
  int px = max(1, qrBox / (size + 4));  // deux modules de marge de chaque côté
  int pad = (qrBox - size * px) / 2;
  spr.fillRect(qrX, qrY, qrBox, qrBox, TFT_WHITE);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++)
      if (esp_qrcode_get_module(qr, x, y)) spr.fillRect(qrX + pad + x * px, qrY + pad + y * px, px, px, TFT_BLACK);
}

static void uiQr(const String &text, int x, int y, int box) {
  qrX = x;
  qrY = y;
  qrBox = box;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrDraw;
  cfg.max_qrcode_version = 7;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  esp_qrcode_generate(&cfg, text.c_str());
}

// Avant que le tampon d'image existe : police intégrée, sans accents.
static void screenError(const char *title, const char *line) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.setTextFont(2);
  tft.drawString(title, 14, 40);
  tft.drawString(line, 14, 70);
}

static void screenMessage(const String &title, const String &line1, const String &line2 = "") {
  drawMessage(title, line1, line2);
  spr.pushSprite(0, 0);
}

// Lien qui associe un téléphone à cette barrette, sur le site.
static String pairUrl() { return String(HC_SERVER) + "/#pair=" + deviceId + "-" + token; }

static void screenConnect(int page) {
  String qr = page == PAGE_PAIR ? pairUrl() : page == PAGE_APP ? String(DIRECT_URL) : "WIFI:T:WPA;S:" + apName() + ";P:" + apPassword() + ";;";
  drawConnect(page, qr, apName(), apPassword());
  spr.pushSprite(0, 0);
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
    for (int k = 0; k < slides[i].emojiCount; k++) free(slides[i].emoji[k].px);
    slides[i] = Slide();
  }
  slideCount = 0;
}

// Écrit la scène d'un coup : une coupure pendant l'écriture laisse l'ancienne intacte.
static bool writeScene(JsonVariantConst doc) {
  File f = LittleFS.open("/scene.tmp", "w");
  if (!f) return false;
  size_t n = serializeJson(doc, f);
  f.close();
  if (n != measureJson(doc)) return false;
  // Le remplacement échoue si une autre tâche est en train de lire la scène : on insiste un peu.
  for (int i = 0; i < 20; i++) {
    if (LittleFS.rename("/scene.tmp", "/scene.json")) return true;
    delay(25);
  }
  return false;
}

// Rang d'un nom dans une liste, 0 s'il n'y est pas.
template <size_t N>
static int nameIndex(const char *const (&names)[N], const char *name) {
  for (size_t i = 0; i < N; i++)
    if (!strcmp(names[i], name)) return i;
  return 0;
}

static String utf8Private(int i) {  // caractère U+E000 + i
  char s[4] = {(char)0xEE, (char)(0x80 + (i >> 6)), (char)(0x80 + (i & 63)), 0};
  return s;
}

// Dessins envoyés par le site pour ce que la police n'a pas : { "💖": base64(largeur, hauteur, ARGB4444) }.
// Chacun est remplacé dans les textes de l'apparence par un caractère réservé.
static void loadEmoji(Slide &sl, JsonObject map) {
  for (JsonPair kv : map) {
    if (sl.emojiCount >= MAX_EMOJI) break;
    const char *b64 = kv.value() | "";
    size_t len = strlen(b64), got = 0;
    if (!len || !kv.key().size()) continue;
    uint8_t *raw = (uint8_t *)ps_malloc(len * 3 / 4 + 4);
    if (!raw) break;
    bool ok = !mbedtls_base64_decode(raw, len * 3 / 4 + 4, &got, (const uint8_t *)b64, len) && got > 2 && raw[0] && raw[1] &&
              got == 2 + (size_t)raw[0] * raw[1] * 2;
    uint16_t *px = ok ? (uint16_t *)ps_malloc(got - 2) : nullptr;
    if (px) {
      memcpy(px, raw + 2, got - 2);
      Emoji &e = sl.emoji[sl.emojiCount];
      e.w = raw[0];
      e.h = raw[1];
      e.px = px;
      String code = utf8Private(sl.emojiCount++);
      sl.text.replace(kv.key().c_str(), code);
      sl.cdLabel.replace(kv.key().c_str(), code);
      sl.cdDone.replace(kv.key().c_str(), code);
    }
    free(raw);
  }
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
      settings.autoSwitch = doc["autoSwitch"] | 0;
      applyTimezone(doc["tz"] | "");
      String bs = String(doc["battery"] | "low");
      settings.batteryShow = bs == "never" ? 0 : bs == "always" ? 2 : 1;
      settings.autoOff = constrain((int)(doc["autoOff"] | 0), 0, 1440);
      static const char *const TRANSITIONS[] = {"none", "fade", "push", "wipe", "blinds", "checker", "iris", "glitch", "flash", "random"};
      settings.transition = nameIndex(TRANSITIONS, doc["transition"] | "none");
      for (JsonObject js : doc["slides"].as<JsonArray>()) {
        if (slideCount >= MAX_SLIDES) break;
        Slide &sl = slides[slideCount++];
        sl.bg = hexTo565(js["bg"] | "#000000", TFT_BLACK);
        JsonObject t = js["text"];
        sl.textShow = t["show"] | true;
        sl.text = String(t["content"] | "");
        sl.textColor = hexTo565(t["color"] | "#ffffff", TFT_WHITE);
        sl.textSize = constrain((int)(t["size"] | 2), 1, 4);
        sl.speed = constrain((int)(t["speed"] | 60), 0, 240);
        String pos = String(t["position"] | "center");
        sl.textY = pos == "top" ? 30 : pos == "bottom" ? 140 : 85;
        static const char *const EFFECTS[] = {"none", "rainbow", "blink", "bounce", "wave", "typewriter", "outline"};
        sl.effect = nameIndex(EFFECTS, t["effect"] | "none");
        static const char *const FX[] = {"none", "snow", "stars", "confetti", "hearts", "bubbles", "matrix", "aurora"};
        sl.fx = nameIndex(FX, js["fx"] | "none");
        String kind = String(js["kind"] | "text");
        sl.kind = kind == "clock" ? 1 : kind == "countdown" ? 2 : 0;
        sl.clockSeconds = js["clock"]["seconds"] | false;
        sl.clockDate = js["clock"]["date"] | false;
        sl.target = (time_t)(js["countdown"]["target"] | 0.0);
        sl.cdLabel = String(js["countdown"]["label"] | "");
        sl.cdDone = String(js["countdown"]["done"] | "");
        sl.cdSeconds = js["countdown"]["seconds"] | false;
        static const char *const FRAMES[] = {"none", "neon", "xmas", "gold", "lights", "pixel", "hearts", "film", "rainbow"};
        sl.frameTheme = nameIndex(FRAMES, js["frame"] | "none");
        loadEmoji(sl, js["emoji"]);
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

// ---------------------------------------------------------------- mise à jour du firmware
//
// La nouvelle version s'écrit dans l'emplacement libre ; la barrette ne bascule dessus qu'une fois
// l'empreinte vérifiée, et revient à l'ancienne si la nouvelle ne démarre pas jusqu'au bout.

// Faux avec l'ancienne table de partitions (avant la 0.17) : une installation par câble est nécessaire.
static bool otaReady() { return esp_ota_get_next_update_partition(nullptr) != nullptr; }

// Empêche Arduino de valider l'image avant la fin de setup().
extern "C" bool verifyRollbackLater() { return true; }

static uint8_t netBuf[4096];   // téléchargements (netTask)
static uint8_t linkBuf[4096];  // câble et Bluetooth (un seul à la fois, sous linkMutex)

static String otaStart(size_t size) {
  if (!otaReady()) return "Cette première mise à jour se fait par câble USB, depuis la page Installer du site.";
  if (!onUsbPower() && batteryPercent() < 20) return "Batterie trop faible : branche la barrette, puis réessaie.";
  if (!Update.begin(size, U_FLASH)) return "Mise à jour trop grosse pour la barrette.";
  otaPct = 0;
  return "";
}

static String otaFinish(bool same) {
  otaPct = -1;
  if (!same) Update.abort();
  if (!same || !Update.end()) return "Mise à jour abîmée pendant le transfert : rien n'a changé, réessaie.";
  return "";
}

static void otaRestart() {
  hcLog("Mise à jour installée, redémarrage");
  saveClock();
  delay(600);
  ESP.restart();
}

static String shaHex(mbedtls_sha256_context &sha) {
  uint8_t digest[32];
  mbedtls_sha256_finish_ret(&sha, digest);
  mbedtls_sha256_free(&sha);
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  return hex;
}

// Mise à jour demandée depuis le site : { v, size, sha256 }. Le site indique la version ;
// la barrette la prend elle-même sur GitHub, dont elle vérifie le certificat.
static void otaFromServer(JsonObject u) {
  size_t size = u["size"] | 0;
  String want = u["sha256"] | "", v = u["v"] | "";
  for (char c : v) if (!isdigit(c) && c != '.') return;
  if (!size || want.length() != 64 || !v.length() || v == FW_VERSION) return;
  hcLog("Mise à jour vers la " + v);
  String err = otaStart(size);
  if (!err.length()) {
    WiFiClientSecure secure;
    secure.setCACert(ROOT_CA);
    HTTPClient http;
    http.setTimeout(20000);
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    size_t got = 0;
    int code = http.begin(secure, String(HC_FIRMWARE) + "/app-" + v + ".bin") ? http.GET() : -1;
    if (code == 200 && http.getSize() == (int)size) {
      WiFiClient *stream = http.getStreamPtr();
      uint8_t *buf = netBuf;
      uint32_t last = millis();
      while (got < size && millis() - last < 20000) {
        size_t avail = stream->available();
        if (!avail) {
          delay(2);
          continue;
        }
        int n = stream->readBytes(buf, min(min(avail, sizeof(netBuf)), size - got));
        if (n <= 0) continue;
        if (Update.write(buf, n) != (size_t)n) break;
        mbedtls_sha256_update_ret(&sha, buf, n);
        got += n;
        last = millis();
        otaPct = (int)((uint64_t)got * 100 / size);
      }
    }
    http.end();
    bool same = shaHex(sha) == want && got == size;
    err = otaFinish(same);
    if (code != 200) err = "GitHub injoignable ou certificat refusé (" + String(code) + ")";
  }
  if (err.length()) hcLog("Échec de la mise à jour : " + err);
  else otaRestart();
}

static String telemetry(uint32_t version) {
  return "?v=" + String(version) + "&mv=" + String(batteryMillivolts()) + "&pct=" + String(batteryPercent()) + "&usb=" + (onUsbPower() ? "1" : "0") +
         "&rssi=" + String(WiFi.RSSI()) + "&ota=" + (otaReady() ? "1" : "0");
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
  int got = 0;
  uint32_t lastData = millis();
  downloadPct = 0;
  while (got < total && millis() - lastData < 15000) {
    size_t avail = stream->available();
    if (!avail) {
      delay(2);
      continue;
    }
    int n = stream->readBytes(netBuf, min(avail, sizeof(netBuf)));
    if (n <= 0) continue;
    out.write(netBuf, n);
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
  if (doc["update"].is<JsonObject>()) {
    client.stop();  // deux connexions chiffrées à la fois ne tiendraient pas en mémoire
    otaFromServer(doc["update"]);
  }
  uint32_t v = doc["v"] | 0;
  if (v == 0 || v == current || doc["scene"].isNull()) return current;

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

  if (!writeScene(s)) return current;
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
        // Pas de réseau connu à portée : on réessaie dans 30 s (ou sur appui).
        for (int i = 0; i < 300 && !syncRequested; i++) delay(100);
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
      // Mode économie : on coupe le Wi-Fi une fois à jour, jusqu'au prochain appui.
      if (!settings.stayOnline && !reloadScene) {
        // Laisse quelques secondes à l'heure réseau avant de couper.
        for (int i = 0; i < 20 && !timeValid(); i++) delay(250);
        saveClock();
        hcLog("À jour, Wi-Fi coupé jusqu'au prochain appui (économie)");
        WiFi.disconnect(true);
        if (!apActive) WiFi.mode(WIFI_OFF);
        wifiOnline = false;
        helloDone = false;
        while (!syncRequested) delay(100);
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
  d["ota"] = otaReady();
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

static volatile bool portalDone = false;  // l'appli est ouverte sur le téléphone connecté

static void sendLocalStatus() {
  portalDone = true;
  directPage = PAGE_NONE;  // le téléphone parle à la barrette : on quitte l'écran QR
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
  String hash = shaHex(upSha);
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

  if (!writeScene(doc)) return "Mémoire de la barrette pleine.";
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
static void scanNetworksInto(JsonDocument &d) {
  int found = WiFi.scanNetworks();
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
}

static void handleWifiScan() {
  JsonDocument d;
  scanNetworksInto(d);
  sendJson(200, d);
}

// Enregistre un réseau et s'y connecte. Renvoie un message d'erreur, vide si tout va bien.
static String addNetwork(JsonDocument &body) {
  String ssid = String(body["ssid"] | "");
  String pass = String(body["password"] | "");
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 63) return "Nom ou mot de passe invalide.";
  saveNetwork(ssid, pass);
  // On se reconnecte tout de suite sur ce réseau (il est désormais le premier).
  if (WiFi.status() == WL_CONNECTED) WiFi.disconnect();
  strlcpy(wifiTried, ssid.c_str(), sizeof(wifiTried));
  wifiState = 1;
  syncRequested = true;
  return "";
}

static void handleWifiAdd() {
  JsonDocument body;
  if (deserializeJson(body, web.arg("plain"))) return sendError(400, "JSON invalide.");
  String err = addNetwork(body);
  if (err.length()) return sendError(400, err.c_str());
  sendWifiState();
}

static void handleWifiForget() {
  JsonDocument body;
  if (deserializeJson(body, web.arg("plain"))) return sendError(400, "JSON invalide.");
  forgetNetwork(String(body["ssid"] | ""));
  sendWifiState();
}

// « Plus tard » : l'appli ne repose plus la question.
static void skipWifi() {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  lprefs.begin("hc", false);
  lprefs.putBool("asked", true);
  lprefs.end();
}

static void handleWifiSkip() {
  skipWifi();
  sendWifiState();
}

// Fichiers de la webapp et routes avec paramètre.
//
// Portail captif : quand un téléphone rejoint le Wi-Fi, il teste internet en demandant une page à
// Apple, Google ou Microsoft. La barrette répond à la place et l'appli s'ouvre toute seule.
static DNSServer dns;

static bool ourHost() {
  String h = web.hostHeader();
  return !h.length() || h.startsWith("192.168.4.1") || h.startsWith("hairclip.local");
}

static void handleOther() {
  String uri = web.uri();
  if (!ourHost()) {
    // Une fois l'appli ouverte, on dit « internet marche » à l'iPhone : il propose « OK » et garde ce Wi-Fi.
    if (portalDone && uri == "/hotspot-detect.html") {
      return web.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>");
    }
    web.sendHeader("Location", String(DIRECT_URL) + "/?portail=1");
    web.sendHeader("Cache-Control", "no-store");
    return web.send(302, "text/plain", "");
  }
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

// L'API locale ne répond que sur le Wi-Fi de la barrette, jamais sur le réseau de la maison.
static WebServer::THandlerFunction apOnly(void (*fn)()) {
  return [fn]() {
    if (web.client().localIP() == WiFi.softAPIP()) fn();
    else sendError(403, "Réservé au Wi-Fi de la barrette.");
  };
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
    web.on("/api/local/status", HTTP_GET, apOnly(sendLocalStatus));
    web.on("/api/local/scene", HTTP_PUT, apOnly(handleScene));
    web.on("/api/local/asset", HTTP_POST, apOnly(handleUploadDone), apOnly(handleUploadChunk));
    web.on("/api/local/wifi", HTTP_GET, apOnly(sendWifiState));
    web.on("/api/local/wifi/scan", HTTP_GET, apOnly(handleWifiScan));
    web.on("/api/local/wifi", HTTP_POST, apOnly(handleWifiAdd));
    web.on("/api/local/wifi/forget", HTTP_POST, apOnly(handleWifiForget));
    web.on("/api/local/wifi/skip", HTTP_POST, apOnly(handleWifiSkip));
    web.onNotFound(apOnly(handleOther));
  }
  web.begin();
  dns.start(53, "*", WiFi.softAPIP());
  portalDone = false;
  lastStationSeen = millis();
  apActive = true;
  hcLog("Wi-Fi direct allumé : " + apName());
}

static void stopDirect() {
  Preferences lprefs;  // accès NVS propre à l'appel : plusieurs tâches passent ici
  dns.stop();
  web.stop();
  MDNS.end();
  WiFi.softAPdisconnect(true);
  lprefs.begin("hc", true);
  bool hasNetworks = lprefs.getInt("ns", 0) > 0;
  lprefs.end();
  WiFi.mode(hasNetworks ? WIFI_STA : WIFI_OFF);
  apActive = false;
  hcLog("Wi-Fi direct éteint");
  if (directPage == PAGE_WIFI || directPage == PAGE_APP) directPage = PAGE_NONE;
}

static void localTask(void *) {
  for (;;) {
    if (apRequested) {
      apRequested = false;
      if (!apActive) startDirect();
      lastStationSeen = millis();
    }
    if (apStopRequested) {
      apStopRequested = false;
      if (apActive) stopDirect();
    }
    if (apActive) {
      dns.processNextRequest();
      web.handleClient();
      if (WiFi.softAPgetStationNum() > 0) {
        lastStationSeen = millis();
        // Le téléphone a rejoint le Wi-Fi : on montre l'étape suivante, au cas où l'appli ne s'ouvre pas.
        if (directPage == PAGE_WIFI) directPage = PAGE_APP;
      } else {
        portalDone = false;
      }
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
    NimBLEDevice::startAdvertising();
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

static void bleBegin() {
  bleLink.begin();
  String name = "Hairclip-" + deviceId.substring(deviceId.length() - 4);
  NimBLEDevice::init(name.c_str());
  NimBLEDevice::setMTU(247);
  NimBLEServer *server = NimBLEDevice::createServer();
  server->setCallbacks(new BleServerCb());
  NimBLEService *svc = server->createService(BLE_SERVICE);
  NimBLECharacteristic *rx = svc->createCharacteristic(BLE_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new BleRxCb());
  bleLink.tx = svc->createCharacteristic(BLE_TX, NIMBLE_PROPERTY::NOTIFY);
  svc->start();
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SERVICE);
  adv->setScanResponse(true);
  adv->start();
  hcLog("Bluetooth : visible sous le nom " + name);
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

// Reçoit `size` octets par blocs confirmés de 16 Ko et les passe à `sink`. Renvoie leur empreinte,
// vide si le transfert a échoué. `pct` suit l'avancement.
template <typename Sink>
static String linkReceive(size_t size, volatile int &pct, Sink sink) {
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts_ret(&sha, 0);
  JsonDocument ready;
  ready["op"] = "ready";
  usbReply(ready);
  size_t got = 0;
  bool ok = true;
  pct = 0;
  while (ok && got < size) {
    size_t n = min(sizeof(linkBuf), size - got);
    ok = usbRead(linkBuf, n) && sink(linkBuf, n);
    if (!ok) break;
    mbedtls_sha256_update_ret(&sha, linkBuf, n);
    got += n;
    pct = (int)((uint64_t)got * 100 / size);
    if (got % 16384 == 0 || got == size) {
      JsonDocument ack;
      ack["op"] = "ack";
      ack["got"] = got;
      usbReply(ack);
    }
  }
  pct = -1;
  String hash = shaHex(sha);
  return ok ? hash : String();
}

static void usbReceiveAsset(size_t size) {
  size_t max = 12 + MAX_FRAMES * 2 + MAX_FRAMES * FRAME_BYTES;
  if (size < 12 || size > max) return usbError("asset", "Taille de média invalide.");
  cleanupBeforeUpload();
  File out = LittleFS.open("/a/usb.tmp", "w");
  if (!out) return usbError("asset", "Écriture impossible.");
  String hash = linkReceive(size, downloadPct, [&](const uint8_t *p, size_t n) { return out.write(p, n) == n; });
  out.close();
  if (!hash.length()) {
    LittleFS.remove("/a/usb.tmp");
    return usbError("asset", "Transfert interrompu ou mémoire pleine.");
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

// Nouveau firmware envoyé par le site à travers le câble ou le Bluetooth.
static void usbReceiveFirmware(size_t size, const String &want) {
  String err = size && want.length() == 64 ? otaStart(size) : String("Mise à jour invalide.");
  if (err.length()) return usbError("ota", err);
  String hash = linkReceive(size, otaPct, [](const uint8_t *p, size_t n) { return Update.write((uint8_t *)p, n) == n; });
  err = otaFinish(hash == want);
  if (err.length()) return usbError("ota", err);
  JsonDocument d;
  d["op"] = "ota";
  d["ok"] = true;
  usbReply(d);
  otaRestart();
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
    for (size_t n; (n = a.read(linkBuf, sizeof(linkBuf))) > 0;) {
      if (!usbWriteAll(linkBuf, n)) break;
    }
    a.close();
    return;
  }
  if (op == "asset") return usbReceiveAsset(cmd["size"] | 0);
  if (op == "ota") return usbReceiveFirmware(cmd["size"] | 0, String(cmd["sha256"] | ""));
  if (op.startsWith("wifi")) {  // mêmes réglages que par le Wi-Fi direct
    JsonDocument d;
    if (op == "wifi-scan") {
      scanNetworksInto(d);
    } else {
      if (op == "wifi-add") {
        String err = addNetwork(cmd);
        if (err.length()) return usbError(op.c_str(), err);
      } else if (op == "wifi-forget") {
        forgetNetwork(String(cmd["ssid"] | ""));
      } else if (op == "wifi-skip") {
        skipWifi();
      }
      addWifiState(d);
    }
    d["op"] = op;
    d["ok"] = true;
    return usbReply(d);
  }
  if (op == "scene") {
    size_t size = cmd["size"] | 0;
    if (size == 0 || size > 131072) return usbError("scene", "Taille de scène invalide.");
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

// Renvoie 1 pour un appui court, 2 pour un appui long, 0 sinon.
static int readButton(Button &b, uint32_t holdMs) {
  bool pressed = digitalRead(b.pin) == LOW;
  uint32_t now = millis();
  if (pressed && !b.down) {
    b.down = true;
    b.since = now;
    b.longFired = false;
  } else if (pressed && b.down && !b.longFired && now - b.since > holdMs) {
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
  screenMessage("À bientôt", "Pour me rallumer, maintiens", "IO14 pendant 1,5 s.");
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
// Il se ferme seul après 10 s sans appui. Le premier écran ne garde que l'essentiel.

enum MenuItem { M_CONNECT, M_BRIGHT, M_SETTINGS, M_OFF, M_CLOSE, M_AUTO, M_AUTOOFF, M_BATT, M_FLIP, M_INFO, M_INTRO, M_GIFT, M_BACK };
static const MenuItem MENU_MAIN[] = {M_CONNECT, M_BRIGHT, M_SETTINGS, M_OFF, M_CLOSE};
static const MenuItem MENU_SETTINGS[] = {M_AUTO, M_AUTOOFF, M_BATT, M_FLIP, M_INFO, M_INTRO, M_GIFT, M_BACK};
static const char *const MENU_LABELS[] = {  // dans l'ordre de MenuItem
  "Relier un téléphone", "Luminosité", "Réglages", "Éteindre", "Fermer",
  "Changer d'apparence", "S'éteindre seule", "Batterie à l'écran", "Retourner l'écran", "Infos", "Présentation", "Mode cadeau", "Retour",
};
static const int BRIGHT_STEPS[] = {20, 40, 60, 80, 100};
static const int AUTO_STEPS[] = {0, 5, 10, 30, 60, 300};
static const int OFF_STEPS[] = {0, 30, 60, 120, 240};
static const uint32_t MENU_IDLE_MS = 10000;

static bool menuSettings = false;  // deuxième écran du menu
static bool menuOpen = false;
static bool infoOpen = false;
static int menuIndex = 0;
static uint32_t menuSeen = 0;

static String autoLabel(int s) {
  if (s <= 0) return "au bouton";
  if (s < 60) return String(s) + " s";
  return String(s / 60) + " min";
}

static String offLabel(int min) {
  if (min <= 0) return "jamais";
  if (min < 60) return String(min) + " min";
  return String(min / 60) + " h";
}

static int menuCount() { return menuSettings ? sizeof(MENU_SETTINGS) / sizeof(MenuItem) : sizeof(MENU_MAIN) / sizeof(MenuItem); }
static MenuItem menuItem(int i) { return menuSettings ? MENU_SETTINGS[i] : MENU_MAIN[i]; }

static String menuValue(MenuItem item) {
  switch (item) {
    case M_BRIGHT: return String(settings.brightness) + " %";
    case M_AUTO: return autoLabel(settings.autoSwitch);
    case M_AUTOOFF: return offLabel(settings.autoOff);
    case M_FLIP: return settings.flip ? "oui" : "non";
    case M_BATT: return settings.batteryShow == 0 ? "jamais" : settings.batteryShow == 1 ? "si faible" : "toujours";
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
  doc["autoSwitch"] = settings.autoSwitch;
  doc["autoOff"] = settings.autoOff;
  static const char *BS[] = {"never", "low", "always"};
  doc["battery"] = BS[settings.batteryShow];
  writeScene(doc);
  Preferences lprefs;
  lprefs.begin("hc", false);
  lprefs.putBool("lp", true);
  lprefs.end();
}

static void showMenu() {
  MenuRow rows[12];
  int n = menuCount();
  for (int i = 0; i < n; i++) rows[i] = {MENU_LABELS[menuItem(i)], menuValue(menuItem(i)), menuItem(i) == M_OFF};
  drawMenu(rows, n, menuIndex);
}

static void showInfo() {
  int mv = batteryMillivolts();
  String lines[5] = {
    onUsbPower() ? String("Branchée en USB") : "Batterie " + String(batteryPercent()) + " %  (" + String(mv / 1000.0f, 2) + " V)",
    wifiOnline ? "Wi-Fi : " + WiFi.SSID() : String("Wi-Fi : aucun"),
    "Wi-Fi direct : " + (apActive ? apName() : String("éteint")),
    String("Version ") + FW_VERSION,
    "Barrette " + deviceId,
  };
  drawInfo(lines, 5);
}

static bool introOpen = false;
static int introStep = 0;
static uint32_t introAt = 0;
static uint32_t pageSince = 0;  // écran QR ouvert depuis

static void introStart() {
  introOpen = true;
  introStep = 0;
  introAt = millis();
}

// Relier un téléphone, le plus simplement possible : si la barrette a internet, le QR du site
// (marche ensuite de partout) ; sinon son propre Wi-Fi.
static void openConnect(bool direct = false) {
  pageSince = millis();
  if (wifiOnline && !direct) {
    directPage = PAGE_PAIR;
    return;
  }
  apRequested = true;
  syncRequested = true;
  directPage = PAGE_WIFI;
}

static void introFinish() {
  introOpen = false;
  openConnect();
}

static void menuGo(bool toSettings) {
  menuSettings = toSettings;
  menuIndex = 0;
}

static void menuSelect() {
  switch (menuItem(menuIndex)) {
    case M_CONNECT:
      menuOpen = false;
      openConnect();
      break;
    case M_BRIGHT:
      settings.brightness = nextStep(BRIGHT_STEPS, 5, settings.brightness);
      setBrightness(settings.brightness);
      saveSettings();
      break;
    case M_SETTINGS:
      menuGo(true);
      break;
    case M_BACK:
      menuGo(false);
      break;
    case M_AUTO:
      settings.autoSwitch = nextStep(AUTO_STEPS, 6, settings.autoSwitch);
      saveSettings();
      break;
    case M_AUTOOFF:
      settings.autoOff = nextStep(OFF_STEPS, 5, settings.autoOff);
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
      screenMessage("Prête à offrir", "Je me présenterai au prochain", "allumage (IO14 maintenu 1,5 s).");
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
    screenError("Erreur memoire", "LittleFS ne demarre pas.");
    delay(5000);
  }
  if (!LittleFS.exists("/a")) LittleFS.mkdir("/a");
  LittleFS.remove("/scene.tmp");
  // Fichiers de la version 0.1 (un seul média).
  LittleFS.remove("/asset.bin");
  LittleFS.remove("/asset.tmp");

  spr.setColorDepth(16);
  if (!spr.createSprite(SCREEN_W, SCREEN_H)) {
    screenError("Erreur memoire", "PSRAM indisponible.");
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
  xTaskCreatePinnedToCore(bleTask, "ble", 8192, nullptr, 1, nullptr, 0);

  // Tout a démarré : une mise à jour fraîchement installée est gardée.
  esp_ota_mark_app_valid_cancel_rollback();
}

// ---------------------------------------------------------------- affichage

// Jauge à l'écran, selon le réglage : jamais, si elle est faible, ou toujours.
static bool gaugeVisible() {
  return settings.batteryShow == 2 || (settings.batteryShow == 1 && !onUsbPower() && batteryPercent() <= 20);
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
    screenMessage("Batterie vide", "Recharge-moi en USB-C.");
    delay(2500);
    powerOff();
  }
}

// Ce qui se surveille en arrière-plan, quel que soit l'écran affiché.
static void housekeeping(bool touched) {
  static uint32_t lastTouch = 0, checkedAt = 0, clockSavedAt = 0;
  uint32_t now = millis();
  // Un appui, un téléphone relié ou le câble : la barrette sert, elle ne s'éteint pas.
  if (touched || onUsbPower() || bleLink.connected || otaPct >= 0) lastTouch = now;
  if (now - checkedAt < 5000) return;
  checkedAt = now;
  batteryPercent();  // tient la moyenne à jour
  setBrightness(settings.brightness);
  checkBatteryEmpty();
  if (settings.autoOff > 0 && now - lastTouch > (uint32_t)settings.autoOff * 60000) {
    hcLog("Extinction automatique");
    powerOff();
  }
  if (now - clockSavedAt > 5UL * 60 * 1000) {
    clockSavedAt = now;
    saveClock();
  }
}

static void show(uint32_t wait = 16) {
  spr.pushSprite(0, 0);
  delay(wait);
}

void loop() {
  static uint32_t slideStarted = 0, indicatorUntil = 0, drawnAt = 0;
  static int shownPage = PAGE_NONE;
  static bool slideChanged = true;
  static bool overlay = true;  // un autre écran vient d'être affiché : à redessiner

  int boot = readButton(btnBoot, 1200);
  int key = readButton(btnKey, 3000);
  housekeeping(boot || key || reloadScene);

  if (otaPct >= 0) {
    drawProgress("Mise à jour", "Ne m'éteins pas, une petite minute.", otaPct);
    overlay = true;
    return show(100);
  }
  // IO14 maintenu 3 s : éteint, où qu'on soit.
  if (key == 2) powerOff();

  // Un téléphone demande à se connecter en Bluetooth : BOOT accepte, IO14 refuse.
  if (blePrompt == 1) {
    if (boot) blePrompt = 2;
    else if (key == 1) blePrompt = 3;
    if (blePrompt == 1) {
      drawBlePrompt(millis());
      show(30);
    }
    overlay = true;
    shownPage = PAGE_NONE;
    return;
  }

  if (introOpen) {
    bool next = key == 1 || millis() - introAt > INTRO_MS[introStep];
    if (boot == 1 || (next && introStep == INTRO_STEPS - 1)) {
      introFinish();
    } else if (next) {
      introStep++;
      introAt = millis();
    }
    overlay = true;
    if (introOpen) {
      drawIntro(introStep, millis() - introAt);
      return show();
    }
    return;
  }

  if (directPage != PAGE_NONE) {
    if (key == 1) directPage = PAGE_NONE;
    else if (boot == 1 && directPage == PAGE_PAIR) openConnect(true);
    else if (boot == 1) directPage = directPage == PAGE_WIFI ? PAGE_APP : PAGE_WIFI;
    // Le QR donne accès à la barrette : il ne reste pas affiché dans les cheveux.
    if (millis() - pageSince > 3 * 60 * 1000) directPage = PAGE_NONE;
    int page = directPage;
    if (page != PAGE_NONE) {
      if (shownPage != page) screenConnect(page);
      shownPage = page;
      overlay = true;
      delay(20);
      return;
    }
    boot = key = 0;  // l'appui a servi à fermer l'écran
  }
  shownPage = PAGE_NONE;

  if (infoOpen) {
    if (boot || key) {
      infoOpen = false;
      menuSeen = millis();
    }
  } else if (menuOpen) {
    if (boot || key) menuSeen = millis();
    if (key == 1) menuIndex = (menuIndex + 1) % menuCount();
    if (boot == 1) menuSelect();
    if (millis() - menuSeen > MENU_IDLE_MS) menuOpen = false;
  } else {
    // Hors menu : IO14 change d'apparence, BOOT ouvre le menu ou, maintenu, relie un téléphone.
    if (boot == 1) {
      menuOpen = true;
      menuGo(false);
      menuSeen = millis();
    }
    if (boot == 2) openConnect();
    if (key == 1 && slideCount > 1) {
      currentSlide = (currentSlide + 1) % slideCount;
      slideChanged = true;
      indicatorUntil = millis() + 1200;
    }
  }
  if (introOpen || directPage != PAGE_NONE) return;

  if (reloadScene) {
    reloadScene = false;
    loadScene();
    slideChanged = true;
  }
  if (menuOpen || infoOpen) {
    if (infoOpen) showInfo();
    else showMenu();
    overlay = true;
    return show(20);
  }

  uint32_t now = millis();
  // Pendant le passage à zéro d'un décompte, on reste dessus (pas de changement automatique).
  if (settings.autoSwitch > 0 && slideCount > 1 && now - slideStarted >= (uint32_t)settings.autoSwitch * 1000 && !inFinale(slides[currentSlide])) {
    currentSlide = (currentSlide + 1) % slideCount;
    slideChanged = true;
  }

  const Slide &sl = slides[currentSlide];
  const uint8_t *frames = framesOf(currentSlide);
  String txt = slideText(sl);
  bool gauge = gaugeVisible();
  bool lively = slideMoves(sl, frames != nullptr) || slideChanged || overlay || transKind || downloadPct >= 0 || now < indicatorUntil + 200;
  // Image fixe : on ne redessine que si le texte change, et une fois par demi-seconde (jauge).
  if (!lively && txt == player.shown && now - drawnAt < 500) {
    delay(25);
    return;
  }
  drawnAt = now;
  if (slideChanged) {
    // Le sprite contient encore l'image d'avant : c'est le point de départ de la transition.
    if (!overlay) transitionBegin(settings.transition);
    playerReset(sl, txt, now);
    slideStarted = now;
    slideChanged = false;
  }
  overlay = false;
  renderSlide(sl, frames, txt, now);

  // Barre de progression pendant un téléchargement.
  int pct = downloadPct;
  if (pct >= 0) {
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W, 4, TFT_DARKGREY);
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W * pct / 100, 4, UI_ACCENT);
  }

  // millis() et non « now » : la transition a pu démarrer après le début de cette image.
  int32_t since = (int32_t)(millis() - transAt);
  if (transKind && since < (int32_t)TRANS_MS) transitionApply(max(since, (int32_t)0) / (float)TRANS_MS);
  else transKind = 0;
  if (now < indicatorUntil) drawIndicator(currentSlide, slideCount);
  if (gauge) drawBatteryGauge(now, batteryPercent(), onUsbPower());
  show(10);
}
