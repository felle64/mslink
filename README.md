# MSLink

Live data, logging, a virtual dyno and fault codes for classic BMW Siemens
DMEs (MS42 first), **on iPhone**.

It is like the Android-only tuning apps for these cars, with one hardware
difference: iOS cannot use a USB K+DCAN cable, so MSLink comes with a small
**ESP32 Bluetooth bridge** that plugs into the OBD port.

```
DME ──K-line (DS2, 9600 8E1)── ESP32 bridge ──BLE── iPhone app
                                     ├──Wi-Fi── any browser (http://192.168.4.1)
                                     └──ESP-NOW── round gauge (firmware/src/gauge)
```

**Quick test without the app:** join the Wi-Fi network **MSLink** (password
`mslink123`) and open **http://192.168.4.1** in Safari. The bridge serves a
small web page with live gauges, recording to CSV, ident, fault memory and a
raw DS2 request box. See [CLAUDE.md](CLAUDE.md) for flashing steps.

In the browser, a missing sample blanks live readings after one second.
A refused reply, a malformed frame or a disconnect clears them immediately.
Only valid MS42 general-value replies enter the CSV. A busy fault read can
retry three times. Clear requires confirmation and is sent once. If clearing
is unconfirmed, read the faults again.

## What's in the repo

| Path | What |
|---|---|
| `firmware/web/index.html` | Browser UI served by the bridge over Wi-Fi (gzipped into the firmware at build time) |
| `firmware/` | ESP32 bridge (PlatformIO, NimBLE). It handles K-line echo, DS2 framing by length byte, checksum and polling. Drives either an L9637D transceiver (ESP32, C3, S3) or **your existing K+DCAN USB cable** on an ESP32-S3 (USB host: FTDI, CH340, CP210x). |
| `Packages/DS2Kit/` | Swift package: DS2 frames, bridge protocol, ECU profiles, CSV logs, replay, fault memory and the dyno maths. No iOS dependencies, so it is tested on Linux. |
| `App/` | SwiftUI iOS app (iOS 17+). The Xcode project is generated from `project.yml` with XcodeGen. |
| `docs/hardware.md` | Bridge parts, wiring and BMW notes |

## App features

* **Gauges**: RPM bar and dials with yellow/red warning levels. Flashing
  HOT / LOW banners use the same thresholds as the mslive dash (coolant
  105/110 °C, oil 120/125 °C, battery 11.4 V). Tap a dial for a 30 s graph.
* **Raw byte view** (`#` button): the full DS2 response with byte indexes,
  for mapping new channels.
* **Record** to CSV (`t, frame hex, decoded channels…`). Logs show in the
  Files app and can be shared.
* **Replay** any log, including **old mslive CSVs** (the `b0…bN` columns are
  read directly).
* **Demo mode** replays a real MS42 log from the mslive project, so the app
  works without a car.
* **Fault codes**: read and clear the DME fault memory (DS2 `04` / `05`).
  Live polling pauses for these requests.
* **Virtual dyno**: power and torque at the crank, estimated from one
  full-throttle pull in a single gear, using the car's mass, gearing, tyre
  size and drag.
* **ECU profiles as JSON**: export one, change byte indexes and scaling,
  import it. That is how MS41 / MS43 / MS45 support gets added.

## What carried over from mslive

* DS2 over K-line: 9600 baud, **8E1**, address `0x12`, XOR checksum, and the
  length byte as the frame size.
* **The transceiver echoes** every sent byte. mslive dropped it on the PC;
  now the ESP32 checks it.
* The status request `12 05 0B 03 1F` and the MS42 byte map (rpm at 3–4,
  coolant b11 ×0.75−48, oil b12, IAT b22, timing 72−0.375·b14, MAF at 8–9 /10,
  battery b23 /10, load b19 /2.55). A unit test checks the new decoder
  against **all 389 rows** of a real mslive log.
* Record and replay first: logs keep the raw frames, so decoders can be
  fixed later and old logs decoded again.

## Build

**Bridge and browser tests** run offline with Node.js 22+ and a C++17 compiler.
Run `node --test firmware/test/*.test.cjs` from the repository root. The
tests use simulated replies with and without cable echo. The 400 ms quiet
interval after a failed transaction still needs verification on hardware.

**DS2Kit tests** (any OS):
```bash
cd Packages/DS2Kit && swift test
# or without a Swift toolchain:
docker run --rm -v "$PWD":/p -w /p swift:5.10 swift test
```

**Firmware**: see [docs/hardware.md](docs/hardware.md).

**iOS app** (needs a Mac with Xcode 16 or newer):
```bash
brew install xcodegen
cd App && xcodegen && open MSLink.xcodeproj
```
In Signing & Capabilities, pick your team. A free Apple ID works; the app
then has to be reinstalled every 7 days. CI builds the app for the simulator on
every push, so the code is compile-checked without a Mac.

## Status

| Part | State |
|---|---|
| DS2Kit | 13 tests pass on Linux |
| Firmware | Builds for ESP32, ESP32-C3, ESP32-S3 and ESP32-S3 + USB cable. Not yet tested on a car |
| iOS app | Written; compile-checked by CI on macOS. Not yet run on a phone |
| MS42 channels | Checked against real logs and INPA (load and throttle still raw) |
| MS41 / MS43 / MS45 / MSS54 | Raw-byte profile only. Map them from logs |

### Not included: map editing and flashing

Writing to the DME is left out on purpose. It needs flash protocols, map
definitions for each software version, and recovery steps, all checked on
real ECUs. A mistake there leaves a car that will not start. It can be built
on top of DS2Kit later, once each step has been checked on a bench DME.
There are no emissions-related functions, and none are planned.

Not affiliated with BMW AG or Siemens.
