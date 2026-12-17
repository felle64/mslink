// USB-host serial for K+DCAN style cables on ESP32-S2/S3 (native USB OTG port).
// Supports the chips these cables use: FTDI FT232, WCH CH340/CH341, SiLabs CP210x.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace usbser {

enum class Adapter : uint8_t { None = 0, FTDI = 1, CH340 = 2, CP210x = 3 };

// Starts the USB host stack. Call once from setup().
void begin();
// Opens/closes cables as they are plugged in or out. Call often from loop().
void poll();
// Sets baud and parity (0 none, 1 even, 2 odd), 8 data bits, 1 stop bit,
// DTR and RTS on (pyserial's default, which mslive relied on).
// Remembered and re-applied when a cable is plugged in.
void configure(uint32_t baud, uint8_t parity);

bool connected();
Adapter adapter();
uint16_t vid();
uint16_t pid();

int available();
int read();          // -1 if nothing buffered
void clearRx();
size_t write(const uint8_t *data, size_t len);  // blocks until the chip took it

}  // namespace usbser
