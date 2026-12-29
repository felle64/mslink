// What the firmware notifies ends up in `notified`.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
inline std::vector<uint8_t> notified;
struct ble_gap_conn_desc { uint16_t conn_handle; };
struct NimBLEServer;
struct NimBLECharacteristic;
struct NimBLEServerCallbacks {
  virtual void onConnect(NimBLEServer *, ble_gap_conn_desc *) {}
  virtual void onDisconnect(NimBLEServer *) {}
  virtual void onMTUChange(uint16_t, ble_gap_conn_desc *) {}
};
struct NimBLECharacteristicCallbacks { virtual void onWrite(NimBLECharacteristic *) {} };
struct NimBLECharacteristic {
  std::string value;
  void setCallbacks(NimBLECharacteristicCallbacks *) {}
  void setValue(uint8_t *d, size_t n) { value.assign((const char *)d, n); }
  std::string getValue() { return value; }
  void notify() { notified.insert(notified.end(), value.begin(), value.end()); }
};
struct NimBLEService {
  NimBLECharacteristic chr;
  NimBLECharacteristic *createCharacteristic(const char *, unsigned) { return &chr; }
  void start() {}
};
struct NimBLEServer {
  NimBLEService svc;
  void setCallbacks(NimBLEServerCallbacks *) {}
  uint16_t getPeerMTU(uint16_t) { return 247; }
  void updateConnParams(int, int, int, int, int) {}
  NimBLEService *createService(const char *) { return &svc; }
};
struct NimBLEAdvertising {
  void addServiceUUID(const char *) {}
  void setScanResponse(bool) {}
  bool start() { return true; }
};
enum { ESP_PWR_LVL_P9 };
namespace NIMBLE_PROPERTY { enum { WRITE = 1, WRITE_NR = 2, NOTIFY = 4 }; }
struct NimBLEDevice {
  static void startAdvertising() {}
  static void init(const char *) {}
  static void setMTU(int) {}
  static void setPower(int) {}
  static NimBLEServer *createServer() { static NimBLEServer s; return &s; }
  static NimBLEAdvertising *getAdvertising() { static NimBLEAdvertising a; return &a; }
};
