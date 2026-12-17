#include "gauge_feed.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <string.h>

namespace gauge {

// Must match CanFrame / CanPacket in check_rpm.ino and tempgague.ino.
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

void begin() {
  if (WiFi.getMode() == WIFI_OFF) {  // web_ui may already have set AP_STA
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
  }
  if (esp_now_init() != ESP_OK) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) return;
  ready = true;
}

bool onIdent(const uint8_t *r, size_t n) {
  if (n < 3 + 7 + 1 || r[2] != 0xA0) return false;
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

  esp_now_send(BROADCAST, (const uint8_t *)&p, 1 + p.count * sizeof(CanFrame));
}

}  // namespace gauge
