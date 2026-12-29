#include "gauge_feed.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <string.h>

#ifdef MSLINK_KBUS_LISTEN_ONLY
#include "kbus_gauge.h"
#endif

#ifdef MSLINK_LOCAL_DISPLAY
#include "gauge/display.h"
#endif

namespace gauge {

// Must match CanFrame / CanPacket in check_rpm.ino and gauge/main.cpp.
struct __attribute__((packed)) CanFrame {
  uint32_t ts_ms;
  uint32_t id;
  uint8_t dlc;
  uint8_t data[8];
};
struct __attribute__((packed)) CanPacket {
  uint8_t count;
  CanFrame frames[14];
};

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static bool ready = false;
static bool ms42 = false;

// MS42 part numbers, from the handmade0octopus/ds2 table (same list as DS2Kit's DMEIdent).
static const char *MS42_PARTS[] = {"1429764", "1430844", "7526753", "7500255"};

#ifdef MSLINK_LOCAL_DISPLAY
// Bridge and display on one board: the same values go straight to the screen.
static display::Values local;
static uint32_t localMs = 0;  // 0 = never
#endif

void begin() {
#ifdef MSLINK_LOCAL_DISPLAY
  display::begin();
#endif
  if (WiFi.getMode() == WIFI_OFF) {  // web_ui may already have set AP_STA
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
  }
  esp_err_t err = esp_now_init();
  if (err != ESP_OK) {
    Serial.printf("gauge: ESP-NOW init failed: %s\n", esp_err_to_name(err));
    return;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  err = esp_now_add_peer(&peer);
  if (err != ESP_OK) {
    Serial.printf("gauge: ESP-NOW broadcast peer failed: %s\n", esp_err_to_name(err));
    return;
  }
  ready = true;
  Serial.printf("gauge: ESP-NOW ready, channel %d, STA MAC %s\n", WiFi.channel(), WiFi.macAddress().c_str());
}

bool isDmeIdent(const uint8_t *r, size_t n) {
  if (n < 3 + 7 + 1 || r[0] != 0x12 || r[2] != 0xA0) return false;
  for (int i = 3; i < 10; i++)
    if (r[i] < '0' || r[i] > '9') return false;
  return true;
}

bool onIdent(const uint8_t *r, size_t n) {
  if (!isDmeIdent(r, n)) return false;  // another control unit, or no ident at all
  ms42 = false;
  for (const char *pn : MS42_PARTS)
    if (memcmp(r + 3, pn, 7) == 0) ms42 = true;
  return ms42;
}

bool dmeIsMs42() { return ms42; }

static void put(CanPacket &p, uint32_t id, uint8_t dlc, const uint8_t *d) {
  CanFrame &f = p.frames[p.count++];
  f.ts_ms = millis();
  f.id = id;
  f.dlc = dlc;
  memset(f.data, 0, 8);
  memcpy(f.data, d, dlc);
}

static void putTenths(CanPacket &p, uint32_t id, float c) {
  int16_t t = (int16_t)lroundf(c * 10.0f);
  uint8_t d[2] = {(uint8_t)(t & 0xFF), (uint8_t)((uint16_t)t >> 8)};
  put(p, id, 2, d);
}

// Gauge control. Only sent after the phone or web page set it, so the gauge's
// own BOOT-button choice stands until then. Callers may be on other tasks
// (BLE disconnect), so they only mark it due and poll() sends it from loop().
static uint8_t ctrl[3];  // screen, flags, seq
static bool ctrlSet = false;
static volatile bool ctrlDue = false;
static uint32_t ctrlSentAt = 0;

void setControl(uint8_t screen, uint8_t flags) {
  if (!ctrlSet) ctrl[2] = (uint8_t)esp_random();  // a reboot must not repeat the gauge's last seq
  ctrl[0] = screen;
  ctrl[1] = flags;
  ctrl[2]++;
  ctrlSet = true;
  ctrlDue = true;
}

void endDemo() {
  if (ctrlSet && (ctrl[1] & 1)) setControl(ctrl[0], ctrl[1] & ~1);
}

#ifdef MSLINK_KBUS_LISTEN_ONLY
static KbusGauge cluster;

void onKbusByte(uint8_t byte) { cluster.push(byte, millis()); }
void resetKbus() { cluster = KbusGauge{}; }

static void sendKbus() {
  static uint32_t lastSent = 0;
  const uint32_t now = millis();
  cluster.expire(now);
  if (!ready || now - lastSent < 500 || (!cluster.rpmValid && !cluster.coolantValid)) return;
  lastSent = now;
  CanPacket p = {};
  if (cluster.rpmValid) {
    uint8_t d[8] = {0, 0, (uint8_t)cluster.rpmRaw, (uint8_t)(cluster.rpmRaw >> 8)};
    put(p, 0x316, 8, d);
  }
  if (cluster.coolantValid) {
    uint8_t d[8] = {0, cluster.coolantRaw};
    put(p, 0x329, 8, d);
  }
  esp_err_t err = esp_now_send(BROADCAST, (const uint8_t *)&p, 1 + p.count * sizeof(CanFrame));
  static bool logged = false;
  if (!logged || err != ESP_OK) {
    Serial.printf("gauge: K-Bus broadcast %s\n", err == ESP_OK ? "queued" : esp_err_to_name(err));
    logged = err == ESP_OK;
  }
}
#endif

void poll() {
#ifdef MSLINK_KBUS_LISTEN_ONLY
  sendKbus();
#endif
#ifdef MSLINK_LOCAL_DISPLAY
  static uint8_t appliedSeq = 0;
  if (ctrlSet && ctrl[2] != appliedSeq) {
    appliedSeq = ctrl[2];
    display::setScreen(ctrl[0]);
    display::setDemo(ctrl[1] & 1);
  }
  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= 15) {
    lastDraw = millis();
    display::Values v = local;
    bool ok = localMs != 0 && millis() - localMs < 2000;
    v.coolantOk = v.oilOk = v.iatOk = v.vbatOk = v.rpmOk = ok;
    display::update(v);
  }
#endif
  if (!ready || !ctrlSet) return;
  if (!ctrlDue && millis() - ctrlSentAt < 500) return;
  ctrlDue = false;
  ctrlSentAt = millis();
  CanPacket p;
  p.count = 0;
  put(p, 0x80000010, 3, ctrl);
  esp_err_t err = esp_now_send(BROADCAST, (const uint8_t *)&p, 1 + p.count * sizeof(CanFrame));
  static bool logged = false;
  if (!logged || err != ESP_OK) {
    Serial.printf("gauge: control broadcast %s\n", err == ESP_OK ? "queued" : esp_err_to_name(err));
    logged = true;
  }
}

void onReply(const uint8_t *req, size_t reqLen, const uint8_t *r, size_t n) {
  if (!ready || !ms42) return;
  // Request 12 05 0B 03 1F, reply 12 26 A0 ... (38 bytes).
  if (reqLen != 5 || req[0] != 0x12 || req[2] != 0x0B || req[3] != 0x03) return;
  if (n != 0x26 || r[0] != 0x12 || r[1] != 0x26 || r[2] != 0xA0) return;

  CanPacket p;
  p.count = 0;

  // Same byte map as DS2Kit's ECUProfile.ms42 (checked against mslive logs).
  uint16_t rpm = ((uint16_t)r[3] << 8) | r[4];
  uint16_t raw = (uint16_t)min<uint32_t>(65535, (uint32_t)lroundf(rpm * 6.4f));
  uint8_t dme1[8] = {0, 0, (uint8_t)(raw & 0xFF), (uint8_t)(raw >> 8), 0, 0, 0, 0};
  put(p, 0x316, 8, dme1);

  // DS2 coolant uses the same encoding as CAN 0x329 byte 1, so pass it through.
  uint8_t dme2[8] = {0, r[11], 0, 0, 0, 0, 0, 0};
  put(p, 0x329, 8, dme2);

  uint16_t mv = (uint16_t)r[23] * 100;
  uint8_t vb[2] = {(uint8_t)(mv & 0xFF), (uint8_t)(mv >> 8)};
  put(p, 0x80000001, 2, vb);

  putTenths(p, 0x80000002, r[12] * 0.79607843f - 48.0f);  // oil
  putTenths(p, 0x80000003, r[22] * 0.75f - 48.0f);        // intake air

#ifdef MSLINK_LOCAL_DISPLAY
  local.coolant = r[11] * 0.75f - 48.0f;
  local.oil = r[12] * 0.79607843f - 48.0f;
  local.iat = r[22] * 0.75f - 48.0f;
  local.vbat = r[23] / 10.0f;
  local.rpm = rpm;
  localMs = millis();
#endif

  esp_now_send(BROADCAST, (const uint8_t *)&p, 1 + p.count * sizeof(CanFrame));
}

}  // namespace gauge
