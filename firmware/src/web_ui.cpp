#include "web_ui.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <WiFi.h>

#include "web_index.h"

#ifndef MSLINK_AP_SSID
#define MSLINK_AP_SSID "MSLink"
#endif
#ifndef MSLINK_AP_PASS
#define MSLINK_AP_PASS "mslink123"  // WPA2 needs at least 8 characters
#endif
// The AP stays on channel 1: the round gauge listens for ESP-NOW there.
#ifndef MSLINK_AP_CHANNEL
#define MSLINK_AP_CHANNEL 1
#endif

namespace web {

static WebServer http(80);
static WebSocketsServer ws(81);
static BytesFn bytesFn;
static EventFn openFn, closedFn;
static int nClients = 0;

static void onWs(uint8_t num, WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      if (nClients++ == 0 && openFn) openFn();
      break;
    case WStype_DISCONNECTED:
      if (nClients > 0 && --nClients == 0 && closedFn) closedFn();
      break;
    case WStype_BIN:
      if (bytesFn) bytesFn(payload, len);
      break;
    default:
      break;
  }
}

void begin(BytesFn onBytes, EventFn onOpen, EventFn onAllClosed) {
  bytesFn = onBytes;
  openFn = onOpen;
  closedFn = onAllClosed;

  // AP_STA keeps the STA interface up for ESP-NOW (gauge_feed) without joining anything.
  bool apReady = WiFi.mode(WIFI_AP_STA) &&
                 WiFi.softAP(MSLINK_AP_SSID, MSLINK_AP_PASS, MSLINK_AP_CHANNEL);
  Serial.printf("web: Wi-Fi \"%s\" %s, IP %s, channel %d\n", MSLINK_AP_SSID,
                apReady ? "started" : "FAILED", WiFi.softAPIP().toString().c_str(), WiFi.channel());
#ifdef MSLINK_STA_SSID
#ifndef MSLINK_STA_PASS
#define MSLINK_STA_PASS ""
#endif
  // Optional, for bench tests on home Wi-Fi. The AP then follows the router's
  // channel, so the ESP-NOW gauge only works if the router is on channel 1.
  WiFi.begin(MSLINK_STA_SSID, MSLINK_STA_PASS);
#endif
  MDNS.begin("mslink");

  http.on("/", HTTP_GET, [] {
    http.sendHeader("Content-Encoding", "gzip");
    http.sendHeader("Cache-Control", "no-cache");
    http.send_P(200, "text/html", (const char *)WEB_INDEX_GZ, WEB_INDEX_GZ_LEN);
  });
  http.onNotFound([] {  // captive-portal style: everything leads to the page
    http.sendHeader("Location", "http://192.168.4.1/");
    http.send(302, "text/plain", "");
  });
  http.begin();
  ws.begin();
  ws.onEvent(onWs);
  MDNS.addService("http", "tcp", 80);
  Serial.println("web: HTTP :80, WebSocket :81");
}

void poll() {
  http.handleClient();
  ws.loop();
#ifdef MSLINK_STA_SSID
  static bool shown = false;
  if (!shown && WiFi.status() == WL_CONNECTED) {
    shown = true;
    Serial.printf("web: also on %s as http://%s\n", MSLINK_STA_SSID, WiFi.localIP().toString().c_str());
  }
#endif
}

int clients() { return nClients; }

void send(const uint8_t *msg, size_t len) {
  if (nClients > 0) ws.broadcastBIN(msg, len);
}

}  // namespace web
