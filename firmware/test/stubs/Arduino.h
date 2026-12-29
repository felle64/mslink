// Just enough Arduino to run main.cpp on a PC. Time only moves when the
// firmware waits, and the K-line is a list of bytes with arrival times.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>

using std::min;
inline uint32_t testTime = 0;
inline uint32_t millis() { return testTime; }
inline void delay(uint32_t ms) { testTime += ms; }
inline void delayMicroseconds(unsigned us) {
  static unsigned part = 0;
  part += us;
  testTime += part / 1000;
  part %= 1000;
}

enum { SERIAL_8E1, SERIAL_8N1, SERIAL_8O1, HIGH, LOW, OUTPUT, pdTRUE = 1 };
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline void analogReadResolution(int) {}
inline unsigned analogReadMilliVolts(int) { return 0; }
inline uint32_t esp_random() { return 7; }

struct TestEsp {
  const char *getChipModel() { return "test"; }
  int getChipRevision() { return 0; }
  unsigned getFlashChipSize() { return 0; }
  unsigned getPsramSize() { return 0; }
  unsigned getFreePsram() { return 0; }
};
inline TestEsp ESP;

struct Console {
  void begin(int) {}
  void println(const char *) {}
  template <class... Args> void printf(const char *, Args...) {}
};
inline Console Serial;

struct HardwareSerial {
  struct Timed { uint32_t at; uint8_t b; };
  std::deque<Timed> wire;
  explicit HardwareSerial(int) {}
  void begin(uint32_t, uint32_t, int, int) {}
  void end() {}
  void setTimeout(unsigned) {}
  void flush() {}
  int available() { return !wire.empty() && wire.front().at <= testTime; }
  int read() {
    if (!available()) return -1;
    uint8_t b = wire.front().b;
    wire.pop_front();
    return b;
  }
  void write(const uint8_t *d, size_t n);  // the simulated DME, in bridge_test.cpp
};

using QueueHandle_t = std::deque<uint8_t> *;
inline QueueHandle_t xQueueCreate(int, int) { return new std::deque<uint8_t>; }
inline void xQueueSend(QueueHandle_t q, const uint8_t *b, int) { q->push_back(*b); }
inline int xQueueReceive(QueueHandle_t q, uint8_t *b, int) {
  if (q->empty()) return 0;
  *b = q->front();
  q->pop_front();
  return pdTRUE;
}
