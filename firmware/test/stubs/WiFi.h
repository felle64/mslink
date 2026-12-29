#pragma once
#include <string>
enum { WIFI_OFF, WIFI_STA };
struct TestWiFi {
  int getMode() { return WIFI_STA; }
  void mode(int) {}
  void disconnect() {}
  int channel() { return 1; }
  std::string macAddress() { return ""; }
};
inline TestWiFi WiFi;
