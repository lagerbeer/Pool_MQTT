// ===============================================
// MatrixMQTT v2 — main.cpp
// Features:
//   - Up to 2 configurable pages (4 sensors each, 2x2 grid)
//   - Animated column-wipe boot sequence
//   - Min/max tracking, resets at midnight
//   - Alert flashing when pool temp < threshold
//   - Per-page display time
//   - Web config with page management
//   - OTA updates, EEPROM config
// ===============================================

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <PubSubClient.h>
#include <PxMatrix.h>
#include <ArduinoOTA.h>
#include <Ticker.h>
#include <EEPROM.h>
#include <Fonts/TomThumb.h>
#include <Fonts/Org_01.h>
#include "secrets.h"

// ─── WiFi ───────────────────────────────────────
const char* ssid         = SECRET_WIFI_SSID;
const char* password     = SECRET_WIFI_PASSWORD;
const char* web_user     = SECRET_WEB_USER;
const char* web_password = SECRET_WEB_PASSWORD;

// ─── Matrix Pins ────────────────────────────────
#define P_LAT 16
#define P_A   5
#define P_B   4
#define P_C   15
#define P_D   12
#define P_E   0
#define P_OE  2

// ─── Matrix panel type ──────────────────────────
// Defaults for the panel this was originally built/working for.
// (An older second panel needed different values here — SHIFTREG_ABC /
// FM6126A / a slower refresh interval all failed to fix it; what actually
// worked was adding a per-address-line settling delay via setMuxDelay(),
// giving that panel's row decoder time to switch before it's latched.
// Set PANEL_MUX_DELAY to 1 when driving that older board.)
#define PANEL_DRIVER_CHIP SHIFT
#define PANEL_MUX_PATTERN BINARY
#define PANEL_MUX_DELAY   1
#define DISPLAY_REFRESH_INTERVAL 0.002

PxMATRIX display(64, 32, P_LAT, P_OE, P_A, P_B, P_C, P_D, P_E);
Ticker    display_ticker;
void IRAM_ATTR display_updater() { display.display(40); }

// ─── EEPROM ─────────────────────────────────────
#define EEPROM_SIZE  1536
#define EEPROM_MAGIC 0xB2   // bump to reset stored config
#define MAX_PAGES    2
#define SENSORS_PER_PAGE 4
#define MAX_SENSORS  (MAX_PAGES * SENSORS_PER_PAGE)  // 8

struct Config {
  uint8_t       magic;
  char          mqtt_server[40];
  int           mqtt_port;
  char          mqtt_user[32];
  char          mqtt_password[32];
  char          mqtt_client_id[32];
  int           num_pages;                        // 1..MAX_PAGES
  char          page_name[MAX_PAGES][16];         // page label (unused on matrix, shown in web UI)
  unsigned long page_ms[MAX_PAGES];               // per-page display time ms
  char          label[MAX_SENSORS][20];
  char          topic[MAX_SENSORS][96];
  bool          isC[MAX_SENSORS];                 // true=broker sends °C, convert to °F
  float         alert_low[MAX_SENSORS];           // flash if value < this (-999=disabled)
} cfg;

static_assert(sizeof(Config) <= EEPROM_SIZE, "Config struct exceeds EEPROM_SIZE!");

void trimStr(char* s) {
  int len = strlen(s);
  while (len > 0 && (s[len-1]==' '||s[len-1]=='\r'||s[len-1]=='\n')) s[--len]='\0';
  int start = 0;
  while (s[start]==' ') start++;
  if (start > 0) memmove(s, s+start, len-start+1);
}

void writeDefaults() {
  cfg.magic    = EEPROM_MAGIC;
  cfg.num_pages = 1;   // all 4 default sensors fit on one 2x2 screen
  strlcpy(cfg.mqtt_server,    SECRET_MQTT_SERVER,           sizeof(cfg.mqtt_server));
  cfg.mqtt_port = 1883;
  strlcpy(cfg.mqtt_user,      SECRET_MQTT_USER,             sizeof(cfg.mqtt_user));
  strlcpy(cfg.mqtt_password,  SECRET_MQTT_PASSWORD,         sizeof(cfg.mqtt_password));
  strlcpy(cfg.mqtt_client_id, "ESP8266Matrix_Pool_Display", sizeof(cfg.mqtt_client_id));

  strlcpy(cfg.page_name[0], "Main",  sizeof(cfg.page_name[0]));
  strlcpy(cfg.page_name[1], "Extra", sizeof(cfg.page_name[1]));
  cfg.page_ms[0] = 6000;
  cfg.page_ms[1] = 5000;

  strlcpy(cfg.label[0], "Pool 1",  sizeof(cfg.label[0]));
  strlcpy(cfg.label[1], "Pool 2",  sizeof(cfg.label[1]));
  strlcpy(cfg.label[2], "Inside",  sizeof(cfg.label[2]));
  strlcpy(cfg.label[3], "Outside", sizeof(cfg.label[3]));
  strlcpy(cfg.label[4], "Sensor5", sizeof(cfg.label[4]));
  strlcpy(cfg.label[5], "Sensor6", sizeof(cfg.label[5]));
  strlcpy(cfg.label[6], "Sensor7", sizeof(cfg.label[6]));
  strlcpy(cfg.label[7], "Sensor8", sizeof(cfg.label[7]));

  strlcpy(cfg.topic[0], "pool_temps/feeds/sensor/pool_temp_1/state",  sizeof(cfg.topic[0]));
  strlcpy(cfg.topic[1], "pool_temps/feeds/sensor/pool_temp_2/state",  sizeof(cfg.topic[1]));
  strlcpy(cfg.topic[2], "house/temp/silvias_couch_temp",              sizeof(cfg.topic[2]));
  strlcpy(cfg.topic[3], "house/temp/deck_temp",                       sizeof(cfg.topic[3]));
  strlcpy(cfg.topic[4], "",                                           sizeof(cfg.topic[4]));
  strlcpy(cfg.topic[5], "",                                           sizeof(cfg.topic[5]));
  strlcpy(cfg.topic[6], "",                                           sizeof(cfg.topic[6]));
  strlcpy(cfg.topic[7], "",                                           sizeof(cfg.topic[7]));

  for (int i = 0; i < MAX_SENSORS; i++) {
    cfg.isC[i]       = (i < 2);    // pool sensors send °C
    cfg.alert_low[i] = (i < 2) ? 65.0f : -999.0f;  // alert pool sensors < 65°F
  }
}

void loadConfig() {
  Serial.printf("[Config] Struct=%d EEPROM=%d\n", sizeof(Config), EEPROM_SIZE);
  EEPROM.begin(EEPROM_SIZE);
  EEPROM.get(0, cfg);
  if (cfg.magic != EEPROM_MAGIC) {
    Serial.println("[Config] First run — writing defaults");
    writeDefaults();
    EEPROM.put(0, cfg);
    EEPROM.commit();
  } else {
    // Safety clamp
    if (cfg.num_pages < 1) cfg.num_pages = 1;
    if (cfg.num_pages > MAX_PAGES) cfg.num_pages = MAX_PAGES;
    Serial.printf("[Config] Loaded — %d pages\n", cfg.num_pages);
  }
}

void saveConfig() {
  trimStr(cfg.mqtt_server); trimStr(cfg.mqtt_user);
  trimStr(cfg.mqtt_password); trimStr(cfg.mqtt_client_id);
  for (int i = 0; i < MAX_SENSORS; i++) { trimStr(cfg.label[i]); trimStr(cfg.topic[i]); }
  if (cfg.num_pages < 1) cfg.num_pages = 1;
  if (cfg.num_pages > MAX_PAGES) cfg.num_pages = MAX_PAGES;
  EEPROM.put(0, cfg);
  EEPROM.commit();
  Serial.println("[Config] Saved");
}

// ─── Sensor runtime ──────────────────────────────
#define HISTORY_LEN 5

struct SensorData {
  float value     = -999.0f;
  float lastValue = -999.0f;
  float minVal    = 999.0f;
  float maxVal    = -999.0f;
  float history[HISTORY_LEN] = {-999,-999,-999,-999,-999};
  int   histIdx   = 0;
  bool  hasData   = false;
  unsigned long lastUpdate = 0;
};
SensorData sensors[MAX_SENSORS];

void pushHistory(int idx, float val) {
  sensors[idx].history[sensors[idx].histIdx] = val;
  sensors[idx].histIdx = (sensors[idx].histIdx + 1) % HISTORY_LEN;
}

// Reset min/max at midnight
unsigned long lastMidnightCheck = 0;
int           lastHour          = -1;

void checkMidnightReset() {
  // We don't have NTP but we track time via millis rollover
  // Simple approach: reset min/max every 24h of uptime
  static unsigned long resetAt = 0;
  if (resetAt == 0) resetAt = millis() + 86400000UL;
  if (millis() > resetAt) {
    resetAt = millis() + 86400000UL;
    for (int i = 0; i < MAX_SENSORS; i++) {
      if (sensors[i].hasData) {
        sensors[i].minVal = sensors[i].value;
        sensors[i].maxVal = sensors[i].value;
      }
    }
    Serial.println("[Display] Min/max reset (24h)");
  }
}

// ─── Display state ───────────────────────────────
int           currentPage    = 0;
int           nextPage       = 0;
unsigned long lastPageSwitch = 0;
bool          swiping        = false;
int           swipeOffset    = 0;
unsigned long lastSwipeFrame = 0;
bool          needsRedraw    = true;
const int     SWIPE_STEP     = 4;
const int     SWIPE_FRAME_MS = 15;

// ─── Network ────────────────────────────────────
WiFiClient       espClient;
PubSubClient     mqttClient(espClient);
ESP8266WebServer server(80);

// ─── Colours ────────────────────────────────────
uint16_t COL_WHITE, COL_DIMWHITE, COL_GREEN, COL_CYAN,
         COL_YELLOW, COL_ORANGE, COL_RED, COL_BLUE, COL_BLACK;

void initColors() {
  COL_WHITE    = display.color565(255, 255, 255);
  COL_DIMWHITE = display.color565(160, 160, 180);
  COL_GREEN    = display.color565(  0, 255, 100);
  COL_CYAN     = display.color565(  0, 220, 255);
  COL_YELLOW   = display.color565(255, 210,   0);
  COL_ORANGE   = display.color565(255, 130,   0);
  COL_RED      = display.color565(255,  60,  60);
  COL_BLUE     = display.color565( 80, 130, 255);
  COL_BLACK    = 0;
}

uint16_t tempColor(float f) {
  if (f < 50)  return COL_BLUE;
  if (f < 60)  return COL_CYAN;
  if (f < 75)  return COL_GREEN;
  if (f < 86)  return COL_YELLOW;
  if (f < 100) return COL_ORANGE;
  return COL_RED;
}

// ─── Font metrics ────────────────────────────────
// Custom GFX fonts position text by baseline, not top-left, so the
// ascent (distance from baseline up to the top of a glyph) is measured
// once at boot for each font/size combo actually used on the matrix.
int16_t labelAscent = 5;   // TomThumb  @ size 1
int16_t valueAscent = 4;   // Org_01    @ size 1

void initFontMetrics() {
  int16_t bx, by; uint16_t bw, bh;
  display.setFont(&TomThumb);
  display.setTextSize(1);
  display.getTextBounds("0", 0, 0, &bx, &by, &bw, &bh);
  labelAscent = -by;

  display.setFont(&Org_01);
  display.setTextSize(1);
  display.getTextBounds("0", 0, 0, &bx, &by, &bw, &bh);
  valueAscent = -by;
}

// ─── Boot animation: column wipe ─────────────────
void animatedBoot() {
  display.clearDisplay();
  display.setFont(NULL);
  display.setTextSize(2);

  // Draw full boot text offscreen into buffer, then wipe in column by column
  display.setTextColor(COL_CYAN);
  display.setCursor(0, 0);  display.print("POOL");
  display.setTextColor(COL_DIMWHITE);
  display.setCursor(0, 17); display.print("TEMPS");

  // Reveal left-to-right by drawing black columns over it and stepping back
  for (int col = 63; col >= 0; col--) {
    display.fillRect(col, 0, 64 - col, 32, COL_BLACK);
    display.display();
    delay(12);
  }
  delay(800);
}

// ─── Draw one sensor slot (32px wide x 16px tall cell) ───
const int SLOT_W = 32;

void drawSlot(int idx, int slotY, int xOff) {
  if (idx >= MAX_SENSORS) return;
  SensorData& s = sensors[idx];

  // Alert flash — if value < alert_low blink the whole slot
  bool alertActive = s.hasData && cfg.alert_low[idx] > -900.0f
                     && s.value < cfg.alert_low[idx];
  bool flashVisible = !alertActive || ((millis() / 400) % 2 == 0);

  // Label — tiny font, top of the cell
  display.setFont(&TomThumb);
  display.setTextSize(1);
  display.setTextColor(flashVisible ? COL_DIMWHITE : COL_BLACK);
  display.setCursor(xOff, slotY + labelAscent);
  char shortLabel[7];
  strlcpy(shortLabel, cfg.label[idx], sizeof(shortLabel));
  display.print(shortLabel);

  // Value — big bold temp, using the space freed up by the tiny label
  int valueTop = slotY + labelAscent + 2;
  int baseline = valueTop + valueAscent;
  display.setFont(&Org_01);
  display.setTextSize(1);

  if (s.hasData && flashVisible) {
    int rounded = (int)round(s.value);
    uint16_t vc = alertActive ? COL_RED : tempColor(s.value);

    // Org_01 is already a bold, blocky pixel font — no extra thickening needed
    // (doubling it horizontally made adjacent digits touch/merge)
    display.setTextColor(vc);
    display.setCursor(xOff, baseline);
    display.print(rounded);
    int afterX = display.getCursorX();

    // Degree mark (Org_01 has no ° glyph) + F suffix
    display.fillRect(afterX + 1, valueTop, 2, 2, COL_DIMWHITE);
    display.setCursor(afterX + 5, baseline);
    display.setTextColor(vc);
    display.print("F");

    // Trend arrow — only if it fits inside this cell
    if (s.lastValue > -900.0f) {
      float delta  = s.value - s.lastValue;
      int   arrowX = display.getCursorX() + 2;
      int   arrowY = valueTop + 3;
      if (arrowX + 3 <= xOff + SLOT_W) {
        if (delta > 0.5f) {
          display.drawPixel(arrowX+1, arrowY,   COL_RED);
          display.drawPixel(arrowX,   arrowY+2, COL_RED);
          display.drawPixel(arrowX+1, arrowY+1, COL_RED);
          display.drawPixel(arrowX+2, arrowY+2, COL_RED);
        } else if (delta < -0.5f) {
          display.drawPixel(arrowX+1, arrowY+2, COL_CYAN);
          display.drawPixel(arrowX,   arrowY,   COL_CYAN);
          display.drawPixel(arrowX+1, arrowY+1, COL_CYAN);
          display.drawPixel(arrowX+2, arrowY,   COL_CYAN);
        }
      }
    }

  } else if (!s.hasData) {
    display.setTextColor(display.color565(55, 55, 75));
    display.setCursor(xOff, baseline);
    display.print("--");
  }
}

// ─── Draw a full page (2x2 grid of 4 sensors) ────
void drawPage(int page, int xOff) {
  if (page < 0 || page >= cfg.num_pages) return;
  int base = page * SENSORS_PER_PAGE;

  for (int row = 0; row < 2; row++)
    for (int col = 0; col < 2; col++)
      drawSlot(base + row * 2 + col, row * 16, xOff + col * SLOT_W);

  // MQTT status dot — top right corner (green=connected, red=offline)
  if (xOff == 0)
    display.fillRect(62, 0, 2, 2, mqttClient.connected() ? COL_GREEN : COL_RED);
}

// ─── WiFi ───────────────────────────────────────
void setup_wifi() {
  Serial.printf("\n[WiFi] Connecting to %s\n", ssid);
  display_ticker.detach();
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);
  delay(100);
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.disconnect(true);
  delay(300);
  WiFi.begin(ssid, password);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 60) {
    delay(500); Serial.print("."); tries++;
  }
  if (WiFi.status() == WL_CONNECTED)
    Serial.printf("\n[WiFi] Connected! IP=%s\n", WiFi.localIP().toString().c_str());
  else
    Serial.printf("\n[WiFi] FAILED (status=%d)\n", WiFi.status());
  display_ticker.attach(DISPLAY_REFRESH_INTERVAL, display_updater);
}

// ─── MQTT ───────────────────────────────────────
void resubscribe() {
  for (int i = 0; i < MAX_SENSORS; i++) {
    if (strlen(cfg.topic[i]) > 0) {
      mqttClient.subscribe(cfg.topic[i]);
      Serial.printf("[MQTT] Sub: %s\n", cfg.topic[i]);
    }
  }
}

void mqtt_callback(char* topic, byte* payload, unsigned int length) {
  char buf[24];
  memcpy(buf, payload, min((int)length, 23));
  buf[min((int)length, 23)] = '\0';
  float raw = atof(buf);

  for (int i = 0; i < MAX_SENSORS; i++) {
    if (strlen(cfg.topic[i]) > 0 && strcmp(topic, cfg.topic[i]) == 0) {
      float val = cfg.isC[i] ? (raw * 9.0f / 5.0f + 32.0f) : raw;
      SensorData& s = sensors[i];
      if (s.hasData) s.lastValue = s.value;
      if (s.hasData) pushHistory(i, val);
      s.value      = val;
      s.hasData    = true;
      s.lastUpdate = millis();
      if (val < s.minVal) s.minVal = val;
      if (val > s.maxVal) s.maxVal = val;
      needsRedraw  = true;
      Serial.printf("[MQTT] %s → %.1f°F (L:%.0f H:%.0f)\n",
                    cfg.label[i], val, s.minVal, s.maxVal);
      return;
    }
  }
}

void reconnect_mqtt() {
  static unsigned long lastAttempt = 0;
  if (millis() - lastAttempt < 5000 && lastAttempt != 0) return;
  lastAttempt = millis();
  mqttClient.setBufferSize(512);
  if (mqttClient.connect(cfg.mqtt_client_id, cfg.mqtt_user, cfg.mqtt_password)) {
    Serial.println("[MQTT] Connected!");
    resubscribe();
    needsRedraw = true;
  } else {
    Serial.printf("[MQTT] Failed rc=%d\n", mqttClient.state());
  }
}

// ─── Web server ─────────────────────────────────
static const char CSS[] PROGMEM = R"css(
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{background:#0f172a;color:#e2e8f0;font-family:'Segoe UI',Arial,sans-serif}
nav{background:#1e293b;padding:14px 20px;border-bottom:1px solid #334155;display:flex;align-items:center;gap:10px}
nav h1{font-size:1.1rem;color:#f1f5f9;flex:1}
.ip{font-size:0.8rem;color:#64748b}
.dot{width:9px;height:9px;border-radius:50%;display:inline-block}
.g{background:#22c55e}.r{background:#ef4444}
.wrap{max-width:720px;margin:20px auto;padding:0 16px}
.card{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:18px;margin-bottom:14px}
.card h2{font-size:0.78rem;text-transform:uppercase;letter-spacing:.06em;color:#94a3b8;margin-bottom:12px}
.grid2{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.grid3{display:grid;grid-template-columns:repeat(3,1fr);gap:10px}
.fg{margin-bottom:10px}
label{display:block;font-size:0.78rem;color:#94a3b8;margin-bottom:3px}
input[type=text],input[type=password],input[type=number],select{
  width:100%;padding:8px 10px;background:#0f172a;color:#e2e8f0;
  border:1px solid #334155;border-radius:6px;font-size:0.85rem}
input:focus,select:focus{outline:none;border-color:#3b82f6}
.page-block{background:#0f172a;border:1px solid #334155;border-radius:8px;padding:14px;margin-bottom:12px}
.page-block h3{font-size:0.85rem;color:#60a5fa;margin-bottom:10px;display:flex;justify-content:space-between;align-items:center}
.sens{background:#1e293b;border:1px solid #374151;border-radius:6px;padding:12px;margin-top:8px}
.sens h4{font-size:0.78rem;color:#94a3b8;margin-bottom:8px}
.actions{display:flex;gap:8px;margin-top:14px;flex-wrap:wrap}
button,input[type=submit]{padding:9px 18px;border:none;border-radius:7px;cursor:pointer;font-size:0.85rem;font-weight:600}
.bp{background:#2563eb;color:#fff}.bp:hover{background:#1d4ed8}
.bs{background:#334155;color:#e2e8f0}.bs:hover{background:#475569}
.bd{background:#7f1d1d;color:#fca5a5;font-size:0.78rem;padding:5px 10px}.bd:hover{background:#991b1b}
.sv-row{display:flex;gap:16px;flex-wrap:wrap;font-size:0.82rem;color:#94a3b8}
.sv{color:#f1f5f9;font-weight:600}
.val-card{background:#0f172a;border:1px solid #334155;border-radius:8px;padding:10px;text-align:center}
.val-lbl{font-size:0.7rem;color:#64748b;margin-bottom:4px}
.val-num{font-size:1.5rem;font-weight:700;color:#38bdf8}
.val-mm{font-size:0.68rem;color:#4b5563;margin-top:2px}
</style>
)css";

bool checkAuth() {
  if (!server.authenticate(web_user, web_password)) { server.requestAuthentication(); return false; }
  return true;
}

void handleRoot() {
  if (!checkAuth()) return;
  String html = F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Pool Matrix</title>");
  html += FPSTR(CSS);
  // Auto-refresh every 10s
  html += F("<meta http-equiv='refresh' content='10'></head><body>");
  html += F("<nav><span class='dot ");
  html += mqttClient.connected() ? F("g") : F("r");
  html += F("'></span><h1>Pool Matrix</h1><span class='ip'>");
  html += WiFi.localIP().toString();
  html += F("</span></nav><div class='wrap'>");

  // Status
  html += F("<div class='card'><h2>Status</h2><div class='sv-row'>");
  html += "<div>WiFi <span class='sv'>" + String(WiFi.status()==WL_CONNECTED?"Connected":"Offline") + "</span></div>";
  html += "<div>MQTT <span class='sv'>" + String(mqttClient.connected()?"Connected":"Offline") + "</span></div>";
  html += "<div>Pages <span class='sv'>" + String(cfg.num_pages) + "</span></div>";
  html += "</div></div>";

  // Live values — one card per page
  for (int p = 0; p < cfg.num_pages; p++) {
    html += "<div class='card'><h2>" + String(cfg.page_name[p]) + " — " +
            String(cfg.page_ms[p]/1000) + "s</h2><div class='grid2'>";
    for (int j = 0; j < SENSORS_PER_PAGE; j++) {
      int idx = p * SENSORS_PER_PAGE + j;
      html += "<div class='val-card'>";
      html += "<div class='val-lbl'>" + String(cfg.label[idx]) + "</div>";
      if (sensors[idx].hasData) {
        html += "<div class='val-num'>" + String((int)round(sensors[idx].value)) + "°F</div>";
        if (sensors[idx].minVal < 900.0f)
          html += "<div class='val-mm'>L:" + String((int)round(sensors[idx].minVal)) +
                  " H:" + String((int)round(sensors[idx].maxVal)) + "</div>";
      } else {
        html += "<div class='val-num' style='color:#334155'>--</div>";
      }
      html += "</div>";
    }
    html += "</div></div>";
  }

  html += F("<div class='actions'><a href='/config'><button class='bp'>Configure</button></a></div>");
  html += F("</div></body></html>");
  server.send(200, "text/html", html);
}

void handleConfig() {
  if (!checkAuth()) return;
  String html = F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Config</title>");
  html += FPSTR(CSS);
  html += F("</head><body><nav><h1>Configuration</h1></nav>");
  html += F("<div class='wrap'><form method='POST' action='/save'>");

  // MQTT
  html += F("<div class='card'><h2>MQTT Broker</h2><div class='grid2'>");
  html += "<div class='fg'><label>Server</label><input type='text' name='mqtt_server' value='" + String(cfg.mqtt_server) + "'></div>";
  html += "<div class='fg'><label>Port</label><input type='number' name='mqtt_port' value='" + String(cfg.mqtt_port) + "'></div>";
  html += "<div class='fg'><label>Username</label><input type='text' name='mqtt_user' value='" + String(cfg.mqtt_user) + "'></div>";
  html += "<div class='fg'><label>Password</label><input type='password' name='mqtt_pass' value='" + String(cfg.mqtt_password) + "'></div>";
  html += F("</div>");
  html += "<div class='fg'><label>Client ID</label><input type='text' name='mqtt_client_id' value='" + String(cfg.mqtt_client_id) + "'></div>";
  html += F("</div>");

  // Pages
  html += F("<div class='card'><h2>Pages &amp; Sensors</h2>");
  for (int p = 0; p < cfg.num_pages; p++) {
    html += "<div class='page-block'>";
    html += "<h3>Page " + String(p+1) + ": " + String(cfg.page_name[p]);
    if (cfg.num_pages > 1)
      html += " <button type='button' class='bd' onclick=\"if(confirm('Remove page " +
              String(p+1) + "?'))location.href='/rmpage?p=" + String(p) + "'\">Remove</button>";
    html += "</h3>";
    html += "<div class='grid2'>";
    html += "<div class='fg'><label>Page Name</label><input type='text' name='pname" + String(p) + "' value='" + String(cfg.page_name[p]) + "' maxlength='15'></div>";
    html += "<div class='fg'><label>Display Time (sec)</label><input type='number' name='pms" + String(p) + "' min='3' max='60' value='" + String(cfg.page_ms[p]/1000) + "'></div>";
    html += "</div>";
    for (int j = 0; j < SENSORS_PER_PAGE; j++) {
      int idx = p * SENSORS_PER_PAGE + j;
      html += "<div class='sens'><h4>Sensor " + String(j+1) + "</h4>";
      html += "<div class='grid2'>";
      html += "<div class='fg'><label>Name</label><input type='text' name='lbl" + String(idx) + "' value='" + String(cfg.label[idx]) + "' maxlength='19'></div>";
      html += "<div class='fg'><label>Unit from broker</label><select name='isc" + String(idx) + "'>";
      html += cfg.isC[idx]
        ? F("<option value='1' selected>°C → convert to °F</option><option value='0'>°F as-is</option>")
        : F("<option value='1'>°C → convert to °F</option><option value='0' selected>°F as-is</option>");
      html += F("</select></div></div>");
      html += "<div class='fg'><label>MQTT Topic</label><input type='text' name='top" + String(idx) + "' value='" + String(cfg.topic[idx]) + "'></div>";
      html += "<div class='fg'><label>Alert if below (°F) — leave 0 to disable</label><input type='number' step='0.5' name='alt" + String(idx) + "' value='" +
              String(cfg.alert_low[idx] < -900.0f ? 0 : cfg.alert_low[idx], 1) + "'></div>";
      html += "</div>";
    }
    html += "</div>";
  }

  if (cfg.num_pages < MAX_PAGES) {
    html += F("<div style='margin-top:10px'>");
    html += F("<button type='button' class='bs' onclick=\"location.href='/addpage'\">+ Add Page</button>");
    html += F("</div>");
  } else {
    html += "<p style='color:#64748b;font-size:0.8rem;margin-top:8px'>Maximum " + String(MAX_PAGES) + " pages reached</p>";
  }
  html += F("</div>"); // end pages card

  html += F("<div class='actions'>");
  html += F("<input type='submit' value='Save &amp; Reboot' class='bp'>");
  html += F("<a href='/'><button type='button' class='bs'>Cancel</button></a>");
  html += F("</div></form></div></body></html>");
  server.send(200, "text/html", html);
}

void handleSave() {
  if (!checkAuth()) return;

  if (server.hasArg("mqtt_server"))    strlcpy(cfg.mqtt_server,    server.arg("mqtt_server").c_str(),    sizeof(cfg.mqtt_server));
  if (server.hasArg("mqtt_port"))      cfg.mqtt_port = server.arg("mqtt_port").toInt();
  if (server.hasArg("mqtt_user"))      strlcpy(cfg.mqtt_user,      server.arg("mqtt_user").c_str(),      sizeof(cfg.mqtt_user));
  if (server.hasArg("mqtt_pass"))      strlcpy(cfg.mqtt_password,  server.arg("mqtt_pass").c_str(),      sizeof(cfg.mqtt_password));
  if (server.hasArg("mqtt_client_id")) strlcpy(cfg.mqtt_client_id, server.arg("mqtt_client_id").c_str(), sizeof(cfg.mqtt_client_id));

  for (int p = 0; p < cfg.num_pages; p++) {
    if (server.hasArg("pname" + String(p))) strlcpy(cfg.page_name[p], server.arg("pname"+String(p)).c_str(), sizeof(cfg.page_name[p]));
    if (server.hasArg("pms"   + String(p))) cfg.page_ms[p] = (unsigned long)server.arg("pms"+String(p)).toInt() * 1000;
    for (int j = 0; j < SENSORS_PER_PAGE; j++) {
      int idx = p * SENSORS_PER_PAGE + j;
      if (server.hasArg("lbl" + String(idx))) strlcpy(cfg.label[idx], server.arg("lbl"+String(idx)).c_str(), sizeof(cfg.label[idx]));
      if (server.hasArg("top" + String(idx))) strlcpy(cfg.topic[idx], server.arg("top"+String(idx)).c_str(), sizeof(cfg.topic[idx]));
      if (server.hasArg("isc" + String(idx))) cfg.isC[idx] = server.arg("isc"+String(idx)) == "1";
      if (server.hasArg("alt" + String(idx))) {
        float a = server.arg("alt"+String(idx)).toFloat();
        cfg.alert_low[idx] = (a <= 0.0f) ? -999.0f : a;
      }
    }
  }

  saveConfig();
  server.send(200, "text/html",
    "<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta http-equiv='refresh' content='3;url=/'></head>"
    "<body style='background:#0f172a;color:#e2e8f0;font-family:sans-serif;"
    "display:flex;align-items:center;justify-content:center;height:100vh'>"
    "<div style='text-align:center'>"
    "<div style='font-size:1.4rem;color:#22c55e;margin-bottom:8px'>Saved!</div>"
    "<div style='color:#94a3b8'>Rebooting...</div>"
    "</div></body></html>");
  delay(400);
  ESP.restart();
}

void handleAddPage() {
  if (!checkAuth()) return;
  if (cfg.num_pages < MAX_PAGES) {
    int p = cfg.num_pages;
    snprintf(cfg.page_name[p], sizeof(cfg.page_name[p]), "Page %d", p+1);
    cfg.page_ms[p] = 5000;
    for (int j = 0; j < SENSORS_PER_PAGE; j++) {
      int idx = p * SENSORS_PER_PAGE + j;
      snprintf(cfg.label[idx], sizeof(cfg.label[idx]), "Sensor%d", idx+1);
      cfg.topic[idx][0]  = '\0';
      cfg.isC[idx]       = false;
      cfg.alert_low[idx] = -999.0f;
    }
    cfg.num_pages++;
    saveConfig();
  }
  server.sendHeader("Location", "/config");
  server.send(302);
}

void handleRemovePage() {
  if (!checkAuth()) return;
  if (server.hasArg("p") && cfg.num_pages > 1) {
    int p = server.arg("p").toInt();
    if (p >= 0 && p < cfg.num_pages) {
      // Shift pages down
      for (int i = p; i < cfg.num_pages - 1; i++) {
        strlcpy(cfg.page_name[i], cfg.page_name[i+1], sizeof(cfg.page_name[i]));
        cfg.page_ms[i] = cfg.page_ms[i+1];
        for (int j = 0; j < SENSORS_PER_PAGE; j++) {
          int idxSrc = (i+1)*SENSORS_PER_PAGE + j;
          int idxDst = i    *SENSORS_PER_PAGE + j;
          strlcpy(cfg.label[idxDst],     cfg.label[idxSrc],     sizeof(cfg.label[idxDst]));
          strlcpy(cfg.topic[idxDst],     cfg.topic[idxSrc],     sizeof(cfg.topic[idxDst]));
          cfg.isC[idxDst]       = cfg.isC[idxSrc];
          cfg.alert_low[idxDst] = cfg.alert_low[idxSrc];
        }
      }
      cfg.num_pages--;
      if (currentPage >= cfg.num_pages) currentPage = 0;
      saveConfig();
    }
  }
  server.sendHeader("Location", "/config");
  server.send(302);
}

void setupWebServer() {
  server.on("/",       handleRoot);
  server.on("/config", handleConfig);
  server.on("/save",   HTTP_POST, handleSave);
  server.on("/addpage",  handleAddPage);
  server.on("/rmpage",   handleRemovePage);
  server.onNotFound([]() { server.sendHeader("Location","/"); server.send(302); });
  server.begin();
  Serial.printf("[HTTP] http://%s\n", WiFi.localIP().toString().c_str());
}

// ─── OTA ────────────────────────────────────────
void setup_ota() {
  ArduinoOTA.setHostname(" ");
  ArduinoOTA.setPassword(" ");
  ArduinoOTA.onStart([]() {
    display_ticker.detach();
    display.clearDisplay();
    display.setFont(NULL); display.setTextSize(1);
    display.setTextColor(display.color565(0,220,255));
    display.setCursor(0,0);  display.print("OTA Update");
    display.setCursor(0,10); display.print("Starting...");
    display.display();
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    int pct=progress*100/total, barW=progress*64/total;
    display.fillRect(0,22,64,10,0);
    display.setFont(NULL); display.setTextSize(1);
    display.setTextColor(display.color565(160,160,180));
    display.setCursor(0,22); display.print(pct); display.print("%");
    display.fillRect(0,30,64,2,display.color565(20,20,30));
    display.fillRect(0,30,barW,2,pct<50?display.color565(0,220,255):display.color565(0,255,100));
    display.display();
  });
  ArduinoOTA.onEnd([]() {
    display.clearDisplay(); display.setFont(NULL); display.setTextSize(1);
    display.setTextColor(display.color565(0,255,100));
    display.setCursor(0,0); display.print("Done!");
    display.setCursor(0,10); display.print("Rebooting");
    display.display();
  });
  ArduinoOTA.onError([](ota_error_t) { display_ticker.attach(DISPLAY_REFRESH_INTERVAL, display_updater); });
  ArduinoOTA.begin();
  Serial.printf("[OTA] Ready @ %s\n", WiFi.localIP().toString().c_str());
}

// ═══════════════════════════════════════════════
// SETUP
// ═══════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println("\n[MatrixMQTT v2] Booting...");

  loadConfig();

  display.begin(16);
  display.setMuxDelay(1,1,1,1,1);
  display.setDriverChip(PANEL_DRIVER_CHIP);
  display.setMuxPattern(PANEL_MUX_PATTERN);
  display.setMuxDelay(PANEL_MUX_DELAY, PANEL_MUX_DELAY, PANEL_MUX_DELAY, PANEL_MUX_DELAY, PANEL_MUX_DELAY);
  display.setTextWrap(false);
  display.setBrightness(35);
  display.clearDisplay();
  initColors();
  initFontMetrics();

  animatedBoot();   // column-wipe boot animation

  setup_wifi();

  mqttClient.setServer(cfg.mqtt_server, cfg.mqtt_port);
  mqttClient.setCallback(mqtt_callback);

  setup_ota();
  setupWebServer();
}

// ═══════════════════════════════════════════════
// LOOP
// ═══════════════════════════════════════════════
void loop() {
  // WiFi watchdog
  static unsigned long lastWifiRetry = 0;
  if (WiFi.status() != WL_CONNECTED && millis() - lastWifiRetry > 15000) {
    lastWifiRetry = millis();
    WiFi.disconnect(true); delay(200);
    WiFi.begin(ssid, password);
    unsigned long w = millis();
    while (WiFi.status() != WL_CONNECTED && millis()-w < 10000) delay(200);
    if (WiFi.status() == WL_CONNECTED)
      Serial.printf("[WiFi] Reconnected! IP=%s\n", WiFi.localIP().toString().c_str());
  }

  ArduinoOTA.handle();
  server.handleClient();

  static bool wifiWasConnected = false;
  if (!wifiWasConnected && WiFi.status() == WL_CONNECTED) {
    wifiWasConnected = true;
    Serial.printf("[WiFi] Now connected — http://%s\n", WiFi.localIP().toString().c_str());
    ArduinoOTA.begin();
  }

  if (WiFi.status() == WL_CONNECTED) {
    if (!mqttClient.connected()) reconnect_mqtt();
    else mqttClient.loop();
  }

  unsigned long now = millis();
  checkMidnightReset();

  // Page rotation — uses per-page time
  if (!swiping && now - lastPageSwitch >= cfg.page_ms[currentPage]) {
    lastPageSwitch = now;
    nextPage = (currentPage + 1) % cfg.num_pages;
    swiping = true; swipeOffset = 0; lastSwipeFrame = now;
  }

  // Frame limiter ~30fps
  static unsigned long lastDraw        = 0;
  static int           lastRenderedPage = -1;
  if (now - lastDraw < 33) return;
  lastDraw = now;

  // Swipe
  if (swiping && now - lastSwipeFrame >= SWIPE_FRAME_MS) {
    lastSwipeFrame = now;
    swipeOffset -= SWIPE_STEP;
    display.clearDisplay();
    drawPage(currentPage, swipeOffset);
    drawPage(nextPage,    swipeOffset + 64);
    display.display();
    if (swipeOffset <= -64) {
      currentPage = nextPage;
      swiping = false; swipeOffset = 0;
    }
    return;
  }

  // Normal render
  if (needsRedraw || currentPage != lastRenderedPage) {
    display.clearDisplay();
    drawPage(currentPage, 0);
    needsRedraw = false;
    lastRenderedPage = currentPage;
  }

  // Alert sensors always need redraw for flashing
  for (int i = 0; i < MAX_SENSORS; i++) {
    if (sensors[i].hasData && cfg.alert_low[i] > -900.0f
        && sensors[i].value < cfg.alert_low[i]) {
      needsRedraw = true;
      break;
    }
  }

  display.display();
}
