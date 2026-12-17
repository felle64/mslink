// Round gauge display: ESP32-S3 + 1.53" 360x360 ST77916 on QSPI.
//
// Three screens:
//   0 Classic  BMW-style coolant needle, coolant temperature as a number below.
//   1 Digital  coolant, oil, intake air and battery as 7-segment numbers.
//   2 RPM      engine speed on a ring, rpm and road speed in the middle.
//
// Used by two builds:
//   - env "gauge": a board with only the display, fed over ESP-NOW (gauge/main.cpp)
//   - env "esp32s3-usb-display": the bridge and the display on one board
//
// The BOOT button: short press = next screen, hold 1 s = demo on/off.
// The screen choice survives a power cycle. Demo values are made up and the
// screen says DEMO while they show.
//
// Needs no PSRAM: moving parts are drawn in two RAM buffers (~86 KB, shared by
// the screens) and sent in one go, so nothing flickers. Everything else is
// drawn only when it changes.
#pragma once
#include <stdint.h>

namespace display {

enum Screen : uint8_t { CLASSIC = 0, DIGITAL = 1, RPM = 2, SCREEN_COUNT = 3 };

struct Values {
  float coolant = 0, oil = 0, iat = 0, vbat = 0, rpm = 0, speed = 0;  // speed in km/h
  // false = dashes. Road speed has no source yet: nothing sets speedOk.
  bool coolantOk = false, oilOk = false, iatOk = false, vbatOk = false, rpmOk = false, speedOk = false;
};

void begin();  // panel on, saved screen, needle sweep
void setScreen(uint8_t s);  // saved across power cycles
uint8_t screen();
void setDemo(bool on);
bool demo();
// Call every loop. Draws live values, or demo values while the demo runs,
// and reads the BOOT button.
void update(const Values &live);

}  // namespace display
