// MSLink bridge firmware
//
// ESP32 <-> BLE (GATT, UART-style) <-> K-line transceiver <-> BMW DME (DS2)
//
// Why this exists: iOS cannot talk to USB-serial (FTDI K+DCAN) cables, so the
// phone talks BLE to this bridge and the bridge does the timing-critical
// K-line work: echo removal, length-driven framing, checksum and polling.
//
// Wire protocol (both directions, over the RX-write / TX-notify characteristics):
//   [type u8][len u16 BE][payload len bytes]
// Messages may be split across several BLE packets; both sides reassemble.
//
// Phone -> bridge
//   0x01 PING                                   -> 0x81 [fwMaj][fwMin][vbatt_mV u16][adapter]
//                 adapter: 0 UART+transceiver, 1 FTDI, 2 CH340, 3 CP210x, 0xFE no USB cable
//   0x02 CONFIG   [baud u32][parity u8][echo u8] -> 0x82
//                 parity: 0=none 1=even 2=odd; echo: 1 = transceiver echoes TX
//   0x03 TRANSACT [timeout_ms u16][ds2 frame]    -> 0x83 [ds2 frame] | 0xEE err
//   0x04 STREAM   [interval_ms u16][timeout_ms u16][ds2 frame]
//                 -> repeated 0x84 [t_ms u32][ds2 frame] | 0xEE err (keeps going)
//   0x05 STOP                                   -> 0x85
//   0x06 GAUGE    [screen u8][flags u8]          -> 0x86 [screen][flags] | 0xEE 7 (no gauge feed)
//                 round gauge over ESP-NOW. screen: 0 classic needle, 1 digital, 2 rpm;
//                 flags bit0: demo values. A demo ends when the client disconnects. (fw 1.4)
// Error: 0xEE [code u8] where code is one of KErr below.
//
// Transports: BLE (iOS app), and with MSLINK_WEB a Wi-Fi access point "MSLink"
// whose page (web/index.html, http://192.168.4.1) speaks the same messages over
// a WebSocket on port 81. Use one client at a time.
//
// Hardware: a K-line transceiver on a UART (any ESP32), or a K+DCAN USB cable
// on the native USB port of an ESP32-S2/S3 (build flag MSLINK_USB_HOST).
//
// The bridge never changes request bytes. It only transmits what the app asks
// for, so anything that writes to the ECU is the app's responsibility.
//
// One exception, build flag MSLINK_GAUGE_FEED (on by default): when the phone is
// not streaming, the bridge itself sends the read-only ident (12 04 00 16) and,
// for a known MS42, the general-values request (12 05 0B 03 1F) about 5 times a
// second, and broadcasts the values over ESP-NOW for the round gauge
// (see gauge_feed.h). While the phone streams, its replies are reused instead.

#include <Arduino.h>
#include <NimBLEDevice.h>

#if defined(MSLINK_KBUS_LISTEN_ONLY) && (!defined(MSLINK_USB_HOST) || defined(MSLINK_LOCAL_DISPLAY))
#error K-Bus capture requires the separate esp32s3-usb server
#endif

#ifdef MSLINK_USB_HOST
#include "usb_serial.h"
#endif
#ifdef MSLINK_GAUGE_FEED
#include "gauge_feed.h"
#endif
#ifdef MSLINK_WEB
#include "web_ui.h"
#endif

#ifndef KLINE_RX_PIN
#define KLINE_RX_PIN 16
#endif
#ifndef KLINE_TX_PIN
#define KLINE_TX_PIN 17
#endif
#ifndef VBATT_ADC_PIN
#define VBATT_ADC_PIN 34
#endif
#ifndef LED_PIN
#define LED_PIN 2
#endif
// Divider from OBD pin 16 (+12 V): 100k top, 22k bottom.
#ifndef VBATT_DIV_NUM
#define VBATT_DIV_NUM 122
#endif
#ifndef VBATT_DIV_DEN
#define VBATT_DIV_DEN 22
#endif

static const char *SERVICE_UUID = "6b1e0001-6d73-4c6e-8b4b-4d534c494e4b";
static const char *RX_UUID      = "6b1e0002-6d73-4c6e-8b4b-4d534c494e4b"; // phone writes
static const char *TX_UUID      = "6b1e0003-6d73-4c6e-8b4b-4d534c494e4b"; // bridge notifies

enum MsgType : uint8_t {
  M_PING = 0x01, M_CONFIG = 0x02, M_TRANSACT = 0x03, M_STREAM = 0x04, M_STOP = 0x05, M_GAUGE = 0x06,
  R_PING = 0x81, R_CONFIG = 0x82, R_TRANSACT = 0x83, R_STREAM = 0x84, R_STOP = 0x85, R_GAUGE = 0x86,
  R_ERROR = 0xEE,
};

enum KErr : uint8_t {
  E_NONE = 0,
  E_ECHO_TIMEOUT = 1,
  E_ECHO_MISMATCH = 2,
  E_HEADER_TIMEOUT = 3,
  E_BAD_LENGTH = 4,
  E_BODY_TIMEOUT = 5,
  E_CHECKSUM = 6,
  E_BAD_REQUEST = 7,
  E_BUSY = 8,
  E_NO_ADAPTER = 9,  // USB build: no supported cable plugged in
};

static NimBLECharacteristic *txChr = nullptr;
static volatile bool bleConnected = false;
static volatile uint16_t peerMtu = 23;

// Link configuration (DS2 defaults: 9600 8E1, L9637D echoes TX)
static uint32_t cfgBaud = 9600;
static uint8_t cfgParity = 1;
static bool cfgEcho = true;

// ---------------------------------------------------------------- K-line port
// Either a UART wired to a K-line transceiver (L9637D), or, on ESP32-S2/S3
// with MSLINK_USB_HOST, an off-the-shelf K+DCAN USB cable on the OTG port.

#ifdef MSLINK_USB_HOST
static void portConfigure() { usbser::configure(cfgBaud, cfgParity); }
static bool portReady() { return usbser::connected(); }
static int portAvailable() { return usbser::available(); }
static int portRead() { return usbser::read(); }
static void portDrain() { usbser::clearRx(); }
static void portWrite(const uint8_t *d, size_t n) { usbser::write(d, n); }
static uint8_t portAdapterCode() {
  return usbser::connected() ? (uint8_t)usbser::adapter() : 0xFE;  // 0xFE: USB build, no cable
}
// The cable's chip adds a little latency on top of the wire time.
static const uint32_t PORT_EXTRA_MS = 20;
#else
static HardwareSerial KLine(1);
static void portConfigure() {
  uint32_t mode = SERIAL_8E1;
  if (cfgParity == 0) mode = SERIAL_8N1;
  else if (cfgParity == 2) mode = SERIAL_8O1;
  KLine.end();
  KLine.begin(cfgBaud, mode, KLINE_RX_PIN, KLINE_TX_PIN);
  KLine.setTimeout(5);
}
static bool portReady() { return true; }
static int portAvailable() { return KLine.available(); }
static int portRead() { return KLine.read(); }
static void portDrain() { while (KLine.available()) KLine.read(); }
static void portWrite(const uint8_t *d, size_t n) {
  KLine.write(d, n);
  KLine.flush();  // blocks until the last bit has left the UART
}
static uint8_t portAdapterCode() { return 0; }  // 0: UART + transceiver
static const uint32_t PORT_EXTRA_MS = 0;
#endif

// ---------------------------------------------------------------- status LED

static void led(uint8_t r, uint8_t g, uint8_t b) {
#ifdef LED_IS_RGB
  neopixelWrite(LED_PIN, r, g, b);
#else
  digitalWrite(LED_PIN, (r | g | b) ? HIGH : LOW);
#endif
}

// Inbound reassembly. BLE callbacks push bytes; loop() parses.
static QueueHandle_t rxQueue;
static uint8_t inBuf[600];
static size_t inLen = 0;

// Streaming state
static bool streaming = false;
static uint16_t streamIntervalMs = 0;
static uint16_t streamTimeoutMs = 300;
static uint8_t streamFrame[260];
static size_t streamFrameLen = 0;
static uint32_t nextStreamAt = 0;

// ---------------------------------------------------------------- out

// True when a phone is attached by BLE or by the web page.
static bool clientConnected() {
#ifdef MSLINK_WEB
  if (web::clients() > 0) return true;
#endif
  return bleConnected;
}

static void sendMsg(uint8_t type, const uint8_t *payload, size_t len) {
  if (!clientConnected()) return;
  static uint8_t out[600];
  if (len + 3 > sizeof(out)) return;
  out[0] = type;
  out[1] = (len >> 8) & 0xFF;
  out[2] = len & 0xFF;
  if (len) memcpy(out + 3, payload, len);
  size_t total = len + 3;
#ifdef MSLINK_WEB
  web::send(out, total);  // WebSocket keeps message boundaries; no fragmenting
#endif
  if (!bleConnected || !txChr) return;
  size_t chunk = peerMtu > 3 ? peerMtu - 3 : 20;
  if (chunk > 244) chunk = 244;
  for (size_t off = 0; off < total; off += chunk) {
    size_t n = min(chunk, total - off);
    txChr->setValue(out + off, n);
    txChr->notify();
    if (off + n < total) delay(2);  // let the stack drain between fragments
  }
}

static void sendError(KErr e) {
  uint8_t p[1] = {e};
  sendMsg(R_ERROR, p, 1);
}

// ---------------------------------------------------------------- K-line

static uint8_t xorChecksum(const uint8_t *d, size_t n) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; i++) x ^= d[i];
  return x;
}

// Reads exactly n bytes; the first byte may take firstMs, later ones interByteMs each.
static size_t readExact(uint8_t *dst, size_t n, uint32_t firstMs, uint32_t interByteMs) {
  size_t got = 0;
  uint32_t deadline = millis() + firstMs;
  while (got < n) {
    if (portAvailable()) {
      dst[got++] = (uint8_t)portRead();
      deadline = millis() + interByteMs;
    } else if ((int32_t)(millis() - deadline) > 0) {
      break;
    } else {
      delayMicroseconds(200);
    }
  }
  return got;
}

// One DS2 request/response. Frame layout: [addr][len][data...][xor].
// The second byte is the total frame length, which is how the response is sized.
static KErr ds2Exchange(const uint8_t *req, size_t reqLen, uint16_t timeoutMs,
                        uint8_t *resp, size_t *respLen) {
  portDrain();  // drop stale bytes
  portWrite(req, reqLen);

  if (cfgEcho) {
    uint8_t echo[260];
    size_t n = readExact(echo, reqLen, 60 + PORT_EXTRA_MS, 20 + PORT_EXTRA_MS);
    if (n < reqLen) return E_ECHO_TIMEOUT;
    if (memcmp(echo, req, reqLen) != 0) return E_ECHO_MISMATCH;
  }

  if (readExact(resp, 2, timeoutMs + PORT_EXTRA_MS, 30 + PORT_EXTRA_MS) < 2) return E_HEADER_TIMEOUT;
  uint8_t total = resp[1];
  if (total < 3) return E_BAD_LENGTH;
  if (readExact(resp + 2, total - 2, 60 + PORT_EXTRA_MS, 30 + PORT_EXTRA_MS) < (size_t)(total - 2)) return E_BODY_TIMEOUT;
  *respLen = total;
  if (xorChecksum(resp, total - 1) != resp[total - 1]) return E_CHECKSUM;
#ifdef MSLINK_GAUGE_FEED
  if (reqLen == 4 && req[0] == 0x12 && req[2] == 0x00) gauge::onIdent(resp, total);  // ident, from the phone or us
  else gauge::onReply(req, reqLen, resp, total);
#endif
  return E_NONE;
}

// DS2 replies don't say which request they answer. After a failed exchange the
// reply may still arrive and be taken for the next one, and so on: with a fast
// stream every later poll then succeeds with the previous reply. So this stays
// set until settleLine() has seen a quiet line.
static bool replyOwed = false;
static uint32_t lineUsedAt = 0;

static KErr ds2Transact(const uint8_t *req, size_t reqLen, uint16_t timeoutMs,
                        uint8_t *resp, size_t *respLen) {
  *respLen = 0;
  if (reqLen < 3 || reqLen > 255 || req[1] != reqLen) return E_BAD_REQUEST;
  if (!portReady()) return E_NO_ADAPTER;
  KErr e = ds2Exchange(req, reqLen, timeoutMs, resp, respLen);
  if (e != E_NONE) replyOwed = true;
  lineUsedAt = millis();
  return e;
}

// Before a phone's one-off request (fault read, clear): if an earlier reply may
// still be coming, wait until the line has been quiet for SETTLE_MS. Clients give
// up after 2.5 s, so SETTLE_MAX_MS plus a 1 s DS2 timeout has to fit in that.
// The longest real reply delay is not measured yet; 400 ms is an assumption.
static const uint32_t SETTLE_MS = 400, SETTLE_MAX_MS = 900;

static KErr settleLine() {
  if (!replyOwed || !portReady()) return E_NONE;
  const uint32_t start = millis();
  while (millis() - lineUsedAt < SETTLE_MS || portAvailable()) {
    if (portAvailable()) { portDrain(); lineUsedAt = millis(); }
    if (millis() - start > SETTLE_MAX_MS) return E_ECHO_MISMATCH;  // other traffic: don't send into it
    delay(1);
  }
  replyOwed = false;
  return E_NONE;
}

// ---------------------------------------------------------------- commands

static uint16_t readVbattMv() {
  uint32_t mv = analogReadMilliVolts(VBATT_ADC_PIN);
  return (uint16_t)min<uint32_t>(65535, mv * VBATT_DIV_NUM / VBATT_DIV_DEN);
}

static void handleMessage(uint8_t type, const uint8_t *p, size_t len) {
#ifdef MSLINK_KBUS_LISTEN_ONLY
  // Keep the receiver at 9600 8E1 and reject requests from both transports.
  if (type == M_CONFIG || type == M_TRANSACT || type == M_STREAM) {
    sendError(E_BUSY);
    return;
  }
#endif
  switch (type) {
    case M_PING: {
      uint16_t mv = readVbattMv();
      // Byte 4: K-line adapter. 0 UART+transceiver, 1 FTDI, 2 CH340, 3 CP210x, 0xFE no cable.
      uint8_t out[5] = {MSLINK_FW_MAJOR, MSLINK_FW_MINOR, (uint8_t)(mv >> 8), (uint8_t)mv, portAdapterCode()};
      sendMsg(R_PING, out, 5);
      break;
    }
    case M_CONFIG: {
      if (len < 6) { sendError(E_BAD_REQUEST); break; }
      cfgBaud = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
      cfgParity = p[4];
      cfgEcho = p[5] != 0;
      portConfigure();
      sendMsg(R_CONFIG, nullptr, 0);
      break;
    }
    case M_TRANSACT: {
      if (streaming) { sendError(E_BUSY); break; }
      if (len < 2 + 3) { sendError(E_BAD_REQUEST); break; }
      uint16_t timeoutMs = ((uint16_t)p[0] << 8) | p[1];
      uint8_t resp[260];
      size_t rl = 0;
      led(0, 40, 0);
      KErr e = settleLine();
      if (e == E_NONE) e = ds2Transact(p + 2, len - 2, timeoutMs, resp, &rl);
      led(0, 0, 0);
      if (e == E_NONE) sendMsg(R_TRANSACT, resp, rl);
      else sendError(e);
      break;
    }
    case M_STREAM: {
      if (len < 4 + 3 || len - 4 > sizeof(streamFrame)) { sendError(E_BAD_REQUEST); break; }
      streamIntervalMs = ((uint16_t)p[0] << 8) | p[1];
      streamTimeoutMs = ((uint16_t)p[2] << 8) | p[3];
      streamFrameLen = len - 4;
      memcpy(streamFrame, p + 4, streamFrameLen);
      streaming = true;
      nextStreamAt = millis();
      break;
    }
    case M_STOP:
      streaming = false;
      sendMsg(R_STOP, nullptr, 0);
      break;
    case M_GAUGE:
#ifdef MSLINK_GAUGE_FEED
      if (len < 2) { sendError(E_BAD_REQUEST); break; }
      gauge::setControl(p[0], p[1]);
      sendMsg(R_GAUGE, p, 2);
#else
      sendError(E_BAD_REQUEST);
#endif
      break;
    default:
      sendError(E_BAD_REQUEST);
  }
}

static void pumpInbound() {
  uint8_t b;
  while (xQueueReceive(rxQueue, &b, 0) == pdTRUE) {
    if (inLen < sizeof(inBuf)) inBuf[inLen++] = b;
    else inLen = 0;  // overflow: resync
  }
  while (inLen >= 3) {
    size_t need = 3 + (((size_t)inBuf[1] << 8) | inBuf[2]);
    if (need > sizeof(inBuf)) { inLen = 0; return; }
    if (inLen < need) return;
    handleMessage(inBuf[0], inBuf + 3, need - 3);
    memmove(inBuf, inBuf + need, inLen - need);
    inLen -= need;
  }
}

static void pumpStream() {
  if (!streaming || !clientConnected()) return;
  if ((int32_t)(millis() - nextStreamAt) < 0) return;
  nextStreamAt = millis() + streamIntervalMs;

  uint8_t out[4 + 260];
  size_t rl = 0;
  led(0, 40, 0);
  KErr e = ds2Transact(streamFrame, streamFrameLen, streamTimeoutMs, out + 4, &rl);
  led(0, 0, 0);
  if (e != E_NONE) { sendError(e); return; }
  uint32_t t = millis();
  out[0] = t >> 24; out[1] = t >> 16; out[2] = t >> 8; out[3] = t;
  sendMsg(R_STREAM, out, 4 + rl);
}

// ---------------------------------------------------------------- gauge feed

#ifdef MSLINK_KBUS_LISTEN_ONLY
// Feed the gauge byte-by-byte and retain raw chunks for tools/kbus.py.
static void pumpKbus() {
  static uint8_t data[48];
  static size_t n = 0;
  static uint32_t lastRx = 0, lastReport = 0, count = 0;
  if (!portReady()) {
    n = count = 0;
    return;
  }
  while (n < sizeof(data) && portAvailable()) {
    int b = portRead();
    if (b < 0) break;
#ifdef MSLINK_GAUGE_FEED
    gauge::onKbusByte((uint8_t)b);
#endif
    data[n++] = b;
    ++count;
    lastRx = millis();
  }
  if (n == sizeof(data) || (n && millis() - lastRx >= 12)) {
    const char hex[] = "0123456789ABCDEF";
    char line[2 * sizeof(data) + 1];
    for (size_t i = 0; i < n; ++i) {
      line[2*i] = hex[data[i] >> 4];
      line[2*i+1] = hex[data[i] & 15];
    }
    line[2*n] = 0;
    Serial.printf("kbus: rx %s\n", line);
    n = 0;
  }
  if (millis() - lastReport >= 5000) {
    Serial.printf("kbus: listen only, %u bytes\n", count);
    lastReport = millis();
  }
}
#elif defined(MSLINK_GAUGE_FEED)
// Polls on its own whenever the phone is not streaming (connected or not).
// Everything runs in loop(), so this never overlaps a phone TRANSACT.
static void pumpGauge() {
  static bool identDone = false;  // got a real ident; MS42 or not
  static uint32_t nextAt = 0;
  if (streaming || !portReady()) return;
  if ((int32_t)(millis() - nextAt) < 0) return;
  if (identDone && !gauge::dmeIsMs42()) return;  // unknown DME: don't guess its byte map

  uint8_t resp[260];
  size_t rl = 0;
  if (!identDone) {
    static const uint8_t IDENT[] = {0x12, 0x04, 0x00, 0x16};
    KErr e = ds2Transact(IDENT, sizeof(IDENT), 300, resp, &rl);
    identDone = e == E_NONE && gauge::isDmeIdent(resp, rl);  // busy, refused or a late reply: ask again
    if (identDone) Serial.printf("dme: part %.7s, %s\n", (const char *)resp + 3, gauge::dmeIsMs42() ? "MS42, gauge feed on" : "not a known MS42, gauge feed off");
    else if (e == E_NONE) Serial.printf("dme: no usable ident (address %02x, status %02x), retry in 5 s\n", resp[0], resp[2]);
    else Serial.printf("dme: no ident reply (err %d), retry in 5 s\n", e);
    nextAt = millis() + (identDone ? 0 : 5000);  // car off or DME busy: try again in 5 s
    return;
  }
  static const uint8_t GENERAL[] = {0x12, 0x05, 0x0B, 0x03, 0x1F};
  KErr e = ds2Transact(GENERAL, sizeof(GENERAL), 300, resp, &rl);
  nextAt = millis() + (e == E_NONE ? 200 : 2000);
}
#endif

// ---------------------------------------------------------------- BLE setup

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *s, ble_gap_conn_desc *desc) override {
    bleConnected = true;
    peerMtu = s->getPeerMTU(desc->conn_handle);
    // Ask for a short connection interval (7.5-15 ms) for snappy polling.
    s->updateConnParams(desc->conn_handle, 6, 12, 0, 200);
  }
  void onDisconnect(NimBLEServer *) override {
    bleConnected = false;
    streaming = false;
    inLen = 0;
#ifdef MSLINK_GAUGE_FEED
    gauge::endDemo();
#endif
    NimBLEDevice::startAdvertising();
  }
  void onMTUChange(uint16_t mtu, ble_gap_conn_desc *) override { peerMtu = mtu; }
};

class RxCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c) override {
    std::string v = c->getValue();
    for (char ch : v) {
      uint8_t b = (uint8_t)ch;
      xQueueSend(rxQueue, &b, 0);
    }
  }
};

#ifdef MSLINK_WEB
static void webBytes(const uint8_t *d, size_t n) {
  for (size_t i = 0; i < n; i++) xQueueSend(rxQueue, &d[i], 0);
}
static void webOpen() {
  inLen = 0;
  Serial.println("web: client connected");
}
static void webClosed() {
  Serial.println("web: client gone");
  if (!bleConnected) streaming = false;
#ifdef MSLINK_GAUGE_FEED
  gauge::endDemo();
#endif
}
#endif

void setup() {
  Serial.begin(115200);
#ifdef MSLINK_KBUS_LISTEN_ONLY
  Serial.println("kbus: listen only, DS2 disabled");
#endif
  Serial.printf("\nMSLink bridge fw %d.%d\n", MSLINK_FW_MAJOR, MSLINK_FW_MINOR);
  Serial.printf("board: %s rev %d, flash %u bytes, PSRAM %u bytes (%u free)\n",
                ESP.getChipModel(), ESP.getChipRevision(), ESP.getFlashChipSize(),
                ESP.getPsramSize(), ESP.getFreePsram());
  pinMode(LED_PIN, OUTPUT);
  analogReadResolution(12);
  rxQueue = xQueueCreate(1024, 1);
#ifdef MSLINK_USB_HOST
  usbser::begin();
#endif
  portConfigure();
#ifdef MSLINK_WEB
  web::begin(webBytes, webOpen, webClosed);  // before gauge: it sets the Wi-Fi mode
#endif
#ifdef MSLINK_GAUGE_FEED
  gauge::begin();
#endif

  NimBLEDevice::init("MSLink");
  NimBLEDevice::setMTU(247);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  NimBLEServer *server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  NimBLEService *svc = server->createService(SERVICE_UUID);
  NimBLECharacteristic *rx = svc->createCharacteristic(
      RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCB());
  txChr = svc->createCharacteristic(TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  svc->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);
  Serial.printf("ble: MSLink advertising %s\n", adv->start() ? "started" : "FAILED");
}

void loop() {
#ifdef MSLINK_USB_HOST
  usbser::poll();
  static bool wasReady = false;
  if (portReady() != wasReady) {
    wasReady = portReady();
#if defined(MSLINK_KBUS_LISTEN_ONLY) && defined(MSLINK_GAUGE_FEED)
    gauge::resetKbus();
#endif
    if (wasReady) Serial.printf("usb: cable %04x:%04x, adapter code %d\n", usbser::vid(), usbser::pid(), portAdapterCode());
    else Serial.println("usb: no cable");
  }
#endif
#ifdef MSLINK_WEB
  web::poll();
#endif
  pumpInbound();
#ifdef MSLINK_KBUS_LISTEN_ONLY
  pumpKbus();
#else
  pumpStream();
#ifdef MSLINK_GAUGE_FEED
  pumpGauge();
#endif
#endif
#ifdef MSLINK_GAUGE_FEED
  gauge::poll();
#endif
  // Blue blink: waiting for a phone. Steady red: USB build with no cable.
  // Green flicker: K-line traffic.
  static uint32_t lastLed = 0;
  if (millis() - lastLed > 100) {
    lastLed = millis();
    if (!portReady()) led(40, 0, 0);
    else if (!clientConnected()) led(0, 0, (millis() / 500) % 2 ? 40 : 0);
    else if (!streaming) led(0, 0, 0);
  }
  delay(1);
}
