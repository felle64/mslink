#pragma once
#include <stdint.h>
#include <string.h>

// Passive E46 cluster telegrams. Keep just the last eight bytes so that
// split USB reads, noise and unknown messages don't require a bus idle gap.
struct KbusGauge {
  uint8_t window[8] = {};
  uint16_t rpmRaw = 0;       // gauge 0x316, rpm * 6.4
  uint8_t coolantRaw = 0;    // gauge 0x329, 0.75 C/step from -48 C
  bool rpmValid = false, coolantValid = false;
  uint32_t rpmAt = 0, coolantAt = 0;

  void push(uint8_t byte, uint32_t now) {
    memmove(window, window + 1, 7);
    window[7] = byte;
    const uint8_t *f;
    if (window[1] == 0x80 && window[2] == 5 && window[4] == 0x18) f = window + 1;
    else if (window[0] == 0x80 && window[1] == 6 && window[3] == 0x19) f = window;
    else return;
    if (f[2] != 0xBF) return;
    uint8_t check = 0;
    for (int i = 0; i < f[1] + 2; ++i) check ^= f[i];
    if (check) return;

    if (f[3] == 0x18) {
      // Cluster units are 100 rpm. Ignore the speed byte pending verification.
      rpmValid = f[5] <= UINT16_MAX / 640;
      if (rpmValid) rpmRaw = f[5] * 640;
      rpmAt = now;
    } else {
      // Signed Celsius, 0x7f escapes into the extension byte. Don't wrap
      // out-of-range values or emit 0xff (gauge's not-ready sentinel).
      int c = (int8_t)f[5];
      if (c == 127) c += f[6];
      int raw = ((c + 48) * 4 + 1) / 3;
      coolantValid = c >= -48 && raw < 255;
      if (coolantValid) coolantRaw = raw;
      coolantAt = now;
    }
  }

  void expire(uint32_t now) {
    // Measured intervals: RPM ~2 s, coolant ~10 s at rest.
    if (now - rpmAt >= 2500) rpmValid = false;
    if (now - coolantAt >= 11000) coolantValid = false;
  }
};
