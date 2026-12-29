// ESP-NOW feed for the round gauge (gauge/main.cpp, or bmw_esp/tempgague.ino).
//
// The bridge turns MS42 general-values replies into the same packets that
// bmw_esp/check_rpm.ino broadcasts from CAN, so the gauge needs no new protocol:
//   0x316       DME1: bytes 2-3 = rpm * 6.4 (LSB, MSB)
//   0x329       DME2: byte 1    = coolant raw (C = raw * 0.75 - 48)
//   0x80000001  battery: bytes 0-1 = millivolts (LSB, MSB)
//   0x80000002  oil temp:   bytes 0-1 = int16 tenths of a degree C (LSB, MSB)  [new]
//   0x80000003  intake air: bytes 0-1 = int16 tenths of a degree C (LSB, MSB)  [new]
//   0x80000010  gauge control: [screen][flags][seq]  [new]
//               screen 0 classic needle, 1 digital, 2 rpm; flags bit0 = demo values.
//               Repeated every 500 ms once set; the gauge acts only when seq changes.
// IDs with bit 31 set cannot be real CAN frames, so they never clash.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace gauge {

void begin();

#ifdef MSLINK_KBUS_LISTEN_ONLY
// Repeat fresh cluster values using the same two IDs as the DS2 sender.
void onKbusByte(uint8_t byte);
void resetKbus();
#endif

// Feed every DS2 reply the bridge receives. Only an MS42 general-values reply
// (12 26 A0 ...) is used, and only after the DME has identified as an MS42.
void onReply(const uint8_t *req, size_t reqLen, const uint8_t *resp, size_t respLen);

// True for a positive reply from the DME (address 12) that starts with a 7-digit part number.
bool isDmeIdent(const uint8_t *resp, size_t respLen);

// Feed the ident reply (12 04 00 16). Returns true if the part number is a known MS42.
// Anything that is not an ident of the DME is ignored.
bool onIdent(const uint8_t *resp, size_t respLen);

bool dmeIsMs42();

// Screen / demo for the gauge, from the GAUGE message (web page or app).
void setControl(uint8_t screen, uint8_t flags);
// Ends a demo, e.g. when the phone or web page goes away. Keeps the screen.
void endDemo();
// Call from loop(): sends the control packet when due.
void poll();

}  // namespace gauge
