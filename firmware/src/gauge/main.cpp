// MSLink round gauge: a board with only the display (env "gauge").
//
// Gets its values over ESP-NOW from the MSLink bridge (K-line) or from
// bmw_esp/check_rpm.ino (CAN sniffer). Packet format and IDs: ../gauge_feed.h.
// The bridge also sends the screen and demo choice (id 0x80000010).

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>

#include "display.h"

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

#define DME1_ID 0x316       // bytes 2-3 = rpm * 6.4 (LSB, MSB)
#define DME2_ID 0x329       // byte 1 = coolant raw, C = raw * 0.75 - 48 (0xFF = not ready)
#define VBAT_ID 0x80000001  // bytes 0-1 = mV
#define OIL_ID  0x80000002  // bytes 0-1 = int16 tenths of C
#define IAT_ID  0x80000003  // bytes 0-1 = int16 tenths of C
#define CTRL_ID 0x80000010  // [screen][flags bit0 = demo][seq]
#define RX_TIMEOUT_MS   2000  // older values show as dashes
#define CTRL_TIMEOUT_MS 5000  // a demo from the bridge ends when its heartbeat stops

static volatile float rxCoolant, rxOil, rxIat, rxVbat;
static volatile int rxRpm;
static volatile uint32_t coolantMs, oilMs, iatMs, vbatMs, rpmMs;  // 0 = never
static volatile uint8_t ctrlScreen, ctrlFlags, ctrlSeq;
static volatile uint32_t ctrlMs;
static volatile bool ctrlNew;
static bool demoFromBridge = false;

static int16_t le16(const uint8_t *d) { return (int16_t)((d[1] << 8) | d[0]); }

static void onRecv(const uint8_t *mac, const uint8_t *data, int len) {
  if (len < 1) return;
  const CanPacket *pkt = (const CanPacket *)data;
  int count = pkt->count;
  if (count > 14 || len < 1 + count * (int)sizeof(CanFrame)) return;
  uint32_t now = millis();
  for (int i = 0; i < count; i++) {
    const CanFrame &f = pkt->frames[i];
    if (f.id == DME2_ID && f.dlc >= 2 && f.data[1] != 0xFF) { rxCoolant = f.data[1] * 0.75f - 48.0f; coolantMs = now; }
    else if (f.id == DME1_ID && f.dlc >= 4) { rxRpm = (int)(((f.data[3] << 8) | f.data[2]) / 6.4f); rpmMs = now; }
    else if (f.id == VBAT_ID && f.dlc >= 2) { rxVbat = (uint16_t)le16(f.data) / 1000.0f; vbatMs = now; }
    else if (f.id == OIL_ID && f.dlc >= 2) { rxOil = le16(f.data) / 10.0f; oilMs = now; }
    else if (f.id == IAT_ID && f.dlc >= 2) { rxIat = le16(f.data) / 10.0f; iatMs = now; }
    else if (f.id == CTRL_ID && f.dlc >= 3) {
      // Repeated as a heartbeat: act only on a new seq, so the BOOT button still works.
      if (ctrlMs == 0 || f.data[2] != ctrlSeq) {
        ctrlScreen = f.data[0];
        ctrlFlags = f.data[1];
        ctrlSeq = f.data[2];
        ctrlNew = true;
      }
      ctrlMs = now;
    }
  }
}

static bool fresh(uint32_t ms) { return ms != 0 && millis() - ms < RX_TIMEOUT_MS; }

void setup() {
  Serial.begin(115200);
  display::begin();
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  Serial.printf("\nMSLink gauge, MAC %s\n", WiFi.macAddress().c_str());
  if (esp_now_init() != ESP_OK) Serial.println("ESP-NOW init failed");
  else esp_now_register_recv_cb(onRecv);
}

void loop() {
  if (ctrlNew) {
    ctrlNew = false;
    display::setScreen(ctrlScreen);
    display::setDemo(ctrlFlags & 1);
    demoFromBridge = ctrlFlags & 1;
  }
  if (demoFromBridge && display::demo() && millis() - ctrlMs > CTRL_TIMEOUT_MS) {
    display::setDemo(false);
    demoFromBridge = false;
  }

  display::Values v;
  v.coolant = rxCoolant; v.coolantOk = fresh(coolantMs);
  v.oil = rxOil;         v.oilOk = fresh(oilMs);
  v.iat = rxIat;         v.iatOk = fresh(iatMs);
  v.vbat = rxVbat;       v.vbatOk = fresh(vbatMs);
  v.rpm = rxRpm;         v.rpmOk = fresh(rpmMs);
  display::update(v);

  static uint32_t lastPrint = 0;
  if (millis() - lastPrint > 2000) {
    lastPrint = millis();
    Serial.printf("screen %d%s coolant=%.0f oil=%.0f iat=%.0f vbat=%.2f rpm=%d\n", display::screen(),
                  display::demo() ? " demo" : "", rxCoolant, rxOil, rxIat, rxVbat, rxRpm);
  }
  delay(15);
}
