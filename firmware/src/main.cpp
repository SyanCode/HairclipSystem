// Firmware Hairclip pour LilyGO T-Display-S3.
//
// Cœur 1 (loop) : affichage. Cœur 0 (netTask) : Wi-Fi, synchronisation avec le
// serveur, téléchargement des médias. Les deux se parlent par des fichiers
// LittleFS (/scene.json, /asset.bin) et quelques drapeaux.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include "qrcode.h"  // générateur QR fourni par ESP-IDF

#ifndef HC_SERVER
#define HC_SERVER "https://hairclip.sxncorp.fr"
#endif

static const char *FW_VERSION = "0.1.0";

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

// ---------------------------------------------------------------- état partagé

TFT_eSPI tft;
TFT_eSprite spr(&tft);
Preferences prefs;

String deviceId;   // 12 caractères hexadécimaux, dérivés de l'adresse MAC
String token;      // 32 caractères hexadécimaux, créés au premier démarrage

volatile bool reloadScene = true;      // net -> affichage : une nouvelle scène est prête
volatile bool syncRequested = false;   // bouton -> net : se reconnecter maintenant
volatile bool portalRequested = false; // bouton -> net : ouvrir la configuration Wi-Fi
volatile bool portalActive = false;
volatile int downloadPct = -1;         // -1 : pas de téléchargement en cours
volatile bool wifiOnline = false;
volatile uint32_t lastServerOk = 0;

struct Scene {
  uint16_t bg = TFT_BLACK;
  bool textShow = true;
  String text = "ask me about my hair clip";
  uint16_t textColor = TFT_WHITE;
  int textSize = 2;
  int speed = 60;
  String position = "center";
  int brightness = 80;
  bool flip = false;
  bool stayOnline = true;
};

Scene scene;
uint8_t *frames = nullptr;  // images en PSRAM, déjà dans l'ordre d'octets du sprite
uint16_t delays[MAX_FRAMES];
int frameCount = 0;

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

static int batteryMillivolts() { return analogReadMilliVolts(PIN_BAT) * 2; }

// Sans batterie, la broche voit l'alimentation USB (~5 V).
static bool onUsbPower() { return batteryMillivolts() > 4400; }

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

static String pairUrl() { return String(HC_SERVER) + "/#pair=" + deviceId + "-" + token; }

static String apName() { return "Hairclip-" + deviceId.substring(8); }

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

static void screenPairing() {
  tft.fillScreen(TFT_BLACK);
  drawQr(pairUrl(), 6, 6, 4);  // version 5 : 37 modules + marges = 164 px
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.drawString("Scanne", 182, 30);
  tft.drawString("pour", 182, 52);
  tft.drawString("associer", 182, 74);
  tft.setTextFont(1);
  tft.setTextColor(TFT_DARKGREY, TFT_BLACK);
  tft.drawString(deviceId, 182, 110);
  tft.drawString(wifiOnline ? "Wi-Fi OK" : "Wi-Fi absent", 182, 124);
  tft.drawString(String("v") + FW_VERSION, 182, 138);
}

static void screenPortal() {
  tft.fillScreen(TFT_BLACK);
  drawQr("WIFI:T:nopass;S:" + apName() + ";;", 6, 6, 4);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setFreeFont(&FreeSansBold9pt7b);
  tft.drawString("Reglage Wi-Fi", 176, 14);
  tft.setTextFont(2);
  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  tft.drawString("1. Rejoins le reseau", 176, 44);
  tft.drawString(apName(), 186, 62);
  tft.drawString("2. Ouvre 192.168.4.1", 176, 88);
  tft.drawString("3. Choisis ton Wi-Fi", 176, 110);
}

// ---------------------------------------------------------------- scène et médias

static void loadScene() {
  Scene s;
  File f = LittleFS.open("/scene.json", "r");
  String hash;
  if (f) {
    JsonDocument doc;
    if (!deserializeJson(doc, f)) {
      s.bg = hexTo565(doc["bg"] | "#000000", TFT_BLACK);
      JsonObject t = doc["text"];
      s.textShow = t["show"] | true;
      s.text = asciiOnly(String(t["content"] | ""));
      s.textColor = hexTo565(t["color"] | "#ffffff", TFT_WHITE);
      s.textSize = constrain((int)(t["size"] | 2), 1, 3);
      s.speed = constrain((int)(t["speed"] | 60), 0, 240);
      s.position = String(t["position"] | "center");
      s.brightness = doc["brightness"] | 80;
      s.flip = doc["flip"] | false;
      s.stayOnline = doc["stayOnline"] | true;
      if (!doc["media"].isNull()) hash = String(doc["media"]["hash"] | "");
    }
    f.close();
  }
  scene = s;

  if (frames) {
    free(frames);
    frames = nullptr;
  }
  frameCount = 0;
  if (hash.length() && LittleFS.exists("/asset.bin")) {
    File a = LittleFS.open("/asset.bin", "r");
    uint8_t head[12];
    if (a && a.read(head, 12) == 12 && memcmp(head, "HCF1", 4) == 0) {
      int n = head[8] | (head[9] << 8);
      if (n >= 1 && n <= MAX_FRAMES && a.read((uint8_t *)delays, n * 2) == (size_t)n * 2) {
        frames = (uint8_t *)ps_malloc(n * FRAME_BYTES);
        if (frames && a.read(frames, n * FRAME_BYTES) == n * FRAME_BYTES) {
          frameCount = n;
        } else if (frames) {
          free(frames);
          frames = nullptr;
        }
      }
    }
    if (a) a.close();
  }

  tft.setRotation(scene.flip ? 3 : 1);
  setBrightness(scene.brightness);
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
  if (count == 0) return false;

  WiFi.mode(WIFI_STA);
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
  WiFi.scanDelete();
  if (best < 0) return false;

  WiFi.begin(ssids[best].c_str(), passes[best].c_str());
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(250);
  return WiFi.status() == WL_CONNECTED;
}

static String apiUrl(const String &action) {
  return String(HC_SERVER) + "/api/d/" + deviceId + "/" + action;
}

static String telemetry(uint32_t version) {
  return "?v=" + String(version) + "&mv=" + String(batteryMillivolts()) + "&usb=" + (onUsbPower() ? "1" : "0") +
         "&rssi=" + String(WiFi.RSSI());
}

// Télécharge le média dans /asset.tmp puis remplace /asset.bin.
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
  // Pas assez de place pour garder l'ancien média pendant le téléchargement.
  if (LittleFS.totalBytes() - LittleFS.usedBytes() < (size_t)total + 65536) LittleFS.remove("/asset.bin");

  File out = LittleFS.open("/asset.tmp", "w");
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
    LittleFS.remove("/asset.tmp");
    return false;
  }
  LittleFS.remove("/asset.bin");
  return LittleFS.rename("/asset.tmp", "/asset.bin");
}

// Applique la réponse du serveur ({ v, scene }). Renvoie la version appliquée.
static uint32_t applyPayload(WiFiClientSecure &client, const String &body, uint32_t current) {
  JsonDocument doc;
  if (deserializeJson(doc, body)) return current;
  uint32_t v = doc["v"] | 0;
  if (v == 0 || v == current) return current;

  JsonObject s = doc["scene"];
  String hash = s["media"].isNull() ? "" : String(s["media"]["hash"] | "");
  prefs.begin("hc", false);
  String have = prefs.getString("hash", "");
  prefs.end();

  if (hash.length() && (hash != have || !LittleFS.exists("/asset.bin"))) {
    if (!downloadAsset(client, hash)) return current;  // on réessaiera au prochain tour
  } else if (!hash.length()) {
    LittleFS.remove("/asset.bin");
  }

  File f = LittleFS.open("/scene.json", "w");
  serializeJson(s, f);
  f.close();
  prefs.begin("hc", false);
  prefs.putString("hash", hash);
  prefs.putUInt("v", v);
  prefs.end();
  reloadScene = true;
  return v;
}

static void runPortal();

static void netTask(void *) {
  WiFiClientSecure client;
  // Le certificat n'est pas vérifié : le jeton ne protège que l'affichage de la barrette.
  client.setInsecure();
  prefs.begin("hc", true);
  uint32_t version = prefs.getUInt("v", 0);
  bool hasNetworks = prefs.getInt("ns", 0) > 0;
  prefs.end();
  bool helloDone = false;

  if (!hasNetworks) portalRequested = true;

  for (;;) {
    if (portalRequested) {
      portalRequested = false;
      runPortal();  // redémarre la carte à la fin
    }

    if (WiFi.status() != WL_CONNECTED) {
      wifiOnline = false;
      if (!connectWifi()) {
        // Pas de réseau connu à portée : on réessaie dans 30 s (ou sur appui).
        for (int i = 0; i < 300 && !syncRequested && !portalRequested; i++) delay(100);
        syncRequested = false;
        continue;
      }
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
    } else {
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
      version = applyPayload(client, body, version);
      // Mode économie : on coupe le Wi-Fi une fois à jour, jusqu'au prochain appui.
      if (!scene.stayOnline && !reloadScene) {
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        wifiOnline = false;
        helloDone = false;
        while (!syncRequested && !portalRequested) delay(100);
        syncRequested = false;
      }
    } else {
      delay(code == 401 ? 60000 : 3000);
    }
  }
}

// ---------------------------------------------------------------- portail Wi-Fi

static const char PORTAL_HEAD[] PROGMEM =
    "<!doctype html><html lang=fr><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'><title>Hairclip Wi-Fi</title>"
    "<style>body{font:16px -apple-system,Helvetica,Arial,sans-serif;margin:0 auto;max-width:420px;padding:16px;"
    "background:#ededea;color:#111}h1{font-size:18px}label{display:block;margin:12px 0 4px}"
    "input,select,button{font:inherit;width:100%;box-sizing:border-box;padding:10px;border:1px solid #bbb;"
    "border-radius:8px}button{background:#111;color:#fff;border:0;margin-top:16px}"
    "li{margin:6px 0}a{color:#d71921}</style>";

static void runPortal() {
  portalActive = true;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP_STA);
  int found = WiFi.scanNetworks();
  WiFi.softAP(apName().c_str());
  delay(200);

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer web(80);

  web.on("/", HTTP_GET, [&]() {
    String html = FPSTR(PORTAL_HEAD);
    html += "<h1>Wi-Fi de la barrette</h1><p>Ajoute le Wi-Fi de la maison et le partage de connexion de ton "
            "téléphone : la barrette prendra celui qui est à portée.</p><form method=post action=/save>"
            "<label for=s>Réseau</label><select id=s name=s>";
    for (int i = 0; i < found; i++) {
      String ssid = WiFi.SSID(i);
      ssid.replace("<", "&lt;");
      ssid.replace("\"", "&quot;");
      html += "<option value=\"" + ssid + "\">" + ssid + "</option>";
    }
    html += "</select><label for=m>Ou nom du réseau</label><input id=m name=m placeholder='si absent de la liste'>"
            "<label for=p>Mot de passe</label><input id=p name=p type=password>"
            "<button>Enregistrer</button></form><h1>Réseaux enregistrés</h1><ul>";
    prefs.begin("hc", true);
    int count = prefs.getInt("ns", 0);
    for (int i = 0; i < count; i++) {
      String s = prefs.getString(("s" + String(i)).c_str(), "");
      s.replace("<", "&lt;");
      html += "<li>" + s + " — <a href=/forget?i=" + String(i) + ">oublier</a></li>";
    }
    prefs.end();
    if (count == 0) html += "<li>Aucun pour l'instant.</li>";
    html += "</ul><form method=post action=/done><button>Terminer</button></form>";
    web.send(200, "text/html; charset=utf-8", html);
  });

  web.on("/save", HTTP_POST, [&]() {
    String ssid = web.arg("m").length() ? web.arg("m") : web.arg("s");
    String pass = web.arg("p");
    if (ssid.length()) {
      prefs.begin("hc", false);
      int count = prefs.getInt("ns", 0);
      String ss[MAX_NETWORKS], pp[MAX_NETWORKS];
      int n = 0;
      ss[n] = ssid;
      pp[n++] = pass;
      // Le nouveau réseau passe en premier ; on garde les autres sans doublon.
      for (int i = 0; i < count && n < MAX_NETWORKS; i++) {
        String s = prefs.getString(("s" + String(i)).c_str(), "");
        if (s == ssid) continue;
        ss[n] = s;
        pp[n++] = prefs.getString(("p" + String(i)).c_str(), "");
      }
      for (int i = 0; i < n; i++) {
        prefs.putString(("s" + String(i)).c_str(), ss[i]);
        prefs.putString(("p" + String(i)).c_str(), pp[i]);
      }
      prefs.putInt("ns", n);
      prefs.end();
    }
    web.sendHeader("Location", "/");
    web.send(303);
  });

  web.on("/forget", HTTP_GET, [&]() {
    int idx = web.arg("i").toInt();
    prefs.begin("hc", false);
    int count = prefs.getInt("ns", 0);
    if (idx >= 0 && idx < count) {
      for (int i = idx; i < count - 1; i++) {
        prefs.putString(("s" + String(i)).c_str(), prefs.getString(("s" + String(i + 1)).c_str(), ""));
        prefs.putString(("p" + String(i)).c_str(), prefs.getString(("p" + String(i + 1)).c_str(), ""));
      }
      prefs.putInt("ns", count - 1);
    }
    prefs.end();
    web.sendHeader("Location", "/");
    web.send(303);
  });

  bool done = false;
  web.on("/done", HTTP_POST, [&]() {
    web.send(200, "text/html; charset=utf-8",
             String(FPSTR(PORTAL_HEAD)) + "<h1>C'est noté.</h1><p>La barrette redémarre et se connecte.</p>");
    done = true;
  });
  // Les téléphones testent une adresse au hasard pour détecter le portail.
  web.onNotFound([&]() {
    web.sendHeader("Location", "http://192.168.4.1/");
    web.send(302);
  });
  web.begin();

  uint32_t started = millis();
  while (!done && millis() - started < 10 * 60 * 1000) {
    dns.processNextRequest();
    web.handleClient();
    delay(5);
  }
  delay(500);
  ESP.restart();
}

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

// ---------------------------------------------------------------- démarrage

void setup() {
  pinMode(PIN_POWER_ON, OUTPUT);
  digitalWrite(PIN_POWER_ON, HIGH);
  pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
  pinMode(PIN_BTN_KEY, INPUT_PULLUP);
  Serial.begin(115200);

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

  spr.setColorDepth(16);
  if (!spr.createSprite(SCREEN_W, SCREEN_H)) {
    screenMessage("Erreur memoire", "PSRAM indisponible.");
    while (true) delay(1000);
  }

  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);
}

// ---------------------------------------------------------------- affichage

static const GFXfont *fontFor(int size) {
  if (size <= 1) return &FreeSansBold12pt7b;
  if (size == 2) return &FreeSansBold18pt7b;
  return &FreeSansBold24pt7b;
}

void loop() {
  static int frame = 0;
  static uint32_t frameStarted = 0;
  static float textX = SCREEN_W;
  static int textW = 0;
  static uint32_t lastTick = millis();
  static uint32_t pairingUntil = 0;
  static bool showingPortal = false;

  int boot = readButton(btnBoot);
  int key = readButton(btnKey);
  if (boot == 1) {
    pairingUntil = pairingUntil ? 0 : millis() + 30000;
    if (pairingUntil) screenPairing();
  }
  if (boot == 2) portalRequested = true;
  if (key == 1) syncRequested = true;

  if (portalActive) {
    if (!showingPortal) screenPortal();
    showingPortal = true;
    delay(20);
    return;
  }
  if (pairingUntil) {
    if (millis() < pairingUntil) {
      delay(20);
      return;
    }
    pairingUntil = 0;
  }

  if (reloadScene) {
    reloadScene = false;
    loadScene();
    spr.setFreeFont(fontFor(scene.textSize));
    textW = spr.textWidth(scene.text);
    textX = SCREEN_W;
    frame = 0;
    frameStarted = millis();
  }

  uint32_t now = millis();
  float dt = (now - lastTick) / 1000.0f;
  lastTick = now;

  // Fond : image de l'animation, ou couleur unie.
  if (frameCount > 0) {
    if (frameCount > 1 && now - frameStarted >= delays[frame]) {
      frame = (frame + 1) % frameCount;
      frameStarted = now;
    }
    memcpy(spr.getPointer(), frames + (size_t)frame * FRAME_BYTES, FRAME_BYTES);
  } else {
    spr.fillSprite(scene.bg);
  }

  if (scene.textShow && scene.text.length()) {
    int y = scene.position == "top" ? 30 : scene.position == "bottom" ? 140 : 85;
    int x;
    if (scene.speed > 0) {
      textX -= scene.speed * dt;
      if (textX < -textW) textX = SCREEN_W;
      x = (int)textX;
    } else {
      x = (SCREEN_W - textW) / 2;
    }
    spr.setFreeFont(fontFor(scene.textSize));
    spr.setTextDatum(ML_DATUM);
    if (frameCount > 0) {
      spr.setTextColor(TFT_BLACK);
      spr.drawString(scene.text, x + 2, y + 2);
    }
    spr.setTextColor(scene.textColor);
    spr.drawString(scene.text, x, y);
  }

  // Barre de progression pendant un téléchargement.
  int pct = downloadPct;
  if (pct >= 0) {
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W, 4, TFT_DARKGREY);
    spr.fillRect(0, SCREEN_H - 4, SCREEN_W * pct / 100, 4, TFT_RED);
  }

  spr.pushSprite(0, 0);
  delay(10);
}
