// Wi-Fi access point + web page + WebSocket, so a phone browser can use the
// bridge without the iOS app (Safari has no Web Bluetooth).
//
//   Wi-Fi "MSLink" (password MSLINK_AP_PASS), open http://192.168.4.1
//   Page on port 80 (web/index.html, gzipped into the firmware at build time)
//   WebSocket on port 81: binary messages in exactly the BLE wire format.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace web {

using BytesFn = void (*)(const uint8_t *data, size_t len);
using EventFn = void (*)();

// onBytes: inbound protocol bytes. onOpen / onAllClosed: first client in, last client out.
void begin(BytesFn onBytes, EventFn onOpen, EventFn onAllClosed);
void poll();
int clients();
void send(const uint8_t *msg, size_t len);  // one whole protocol message

}  // namespace web
