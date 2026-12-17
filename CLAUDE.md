# MSLink: notes for Claude Code

MSLink reads live data, ident and fault memory from BMW Siemens DMEs (MS42
first) over the K-line, using the DS2 protocol at 9600 baud 8E1. A phone can't
drive the K-line itself, so an **ESP32 bridge** does it. The phone talks to the
bridge over BLE (the iOS app) or Wi-Fi (a web page the bridge serves). The
bridge can also feed live values to a separate round gauge over ESP-NOW.

The owner's car: E46 with an **MS42, part number 7500255** (confirmed from a
real ident reply). Their cable is an INPA **K+DCAN cable with an FTDI FT232R
chip (USB 0403:6001)**. It works with the earlier Python project at
github.com/felle64/mslive.

## Repo layout

| Path | What |
|---|---|
| `firmware/` | PlatformIO project for the bridge (Arduino-ESP32 2.0.17 via `espressif32@6.9.0`) |
| `firmware/src/main.cpp` | Message protocol, DS2 transaction (echo, length, checksum), BLE, streaming |
| `firmware/src/usb_serial.*` | ESP32-S3 USB host driver for FTDI / CH340 / CP210x cables (`MSLINK_USB_HOST`) |
| `firmware/src/web_ui.*` | Wi-Fi AP "MSLink", web page on :80, WebSocket on :81 (`MSLINK_WEB`) |
| `firmware/src/gauge_feed.*` | ESP-NOW broadcast for the round gauge (`MSLINK_GAUGE_FEED`) |
| `firmware/web/index.html` | The browser UI. `tools/embed_web.py` gzips it into `include/web_index.h` on every build; that header is generated, never edit it |
| `Packages/DS2Kit/` | Swift package: frames, bridge protocol, ECU profiles, logs, dyno. Tested with `swift test` |
| `App/` | SwiftUI iOS app; `project.yml` generates the Xcode project (XcodeGen) |
| `docs/hardware.md` | Wiring, parts, BMW notes, gauge-feed packet IDs |

## Flashing the bridge from the Mac

### Which env

| Board / hardware | env |
|---|---|
| **ESP32-S3 DevKitC-1 clone (N16R8) + the FTDI K+DCAN cable. This is the current setup** | `esp32s3-usb` |
| ESP32-S3 + L9637D transceiver on GPIO 17/18 | `esp32s3` |
| Classic ESP32 + L9637D | `esp32dev` |
| ESP32-C3 + L9637D | `esp32c3` |

### One-time setup

```bash
brew install platformio      # or: pipx install platformio
git clone git@github.com:felle64/mslink.git && cd mslink
```

On the clone board, bridge the **IN-OUT** solder pad (a blob of solder across
the two pads). Without it, the native USB port gives the cable no 5 V.

### The two USB-C ports on the S3 board

- **COM / UART** (via the onboard USB-serial chip): flash and serial monitor
  go here, connected to the Mac.
- **USB** (native, GPIO 19/20): the K+DCAN cable goes here, through a
  USB-C-to-USB-A OTG adapter.

### Flash and watch

```bash
cd firmware
pio device list                           # find the COM port, e.g. /dev/cu.usbserial-110 or /dev/cu.wchusbserial*
pio run -e esp32s3-usb -t upload          # add --upload-port /dev/cu.xxx if several boards are plugged in
pio device monitor -b 115200              # Ctrl+C to quit
```

If the upload can't connect: hold **BOOT**, tap **RST**, release BOOT, and
retry. Close the serial monitor before uploading; it holds the port.

What the serial monitor should show:

```
MSLink bridge fw 1.3
web: Wi-Fi "MSLink", open http://192.168.4.1
usb: cable 0403:6001, adapter code 1        <- FTDI cable found on the OTG port
dme: no ident reply (err 1), retry in 5 s   <- normal on the bench: no car
dme: part 7500255, MS42, gauge feed on      <- in the car, ignition on
web: client connected
```

`err` values are the KErr codes in `main.cpp`:
- 1 echo timeout (cable not powered by the car / ignition off)
- 2 echo mismatch
- 3 DME didn't answer
- 4 bad length
- 5 reply cut off
- 6 checksum
- 7 bad request
- 8 busy
- 9 no USB cable

RGB LED (GPIO 48):
- steady red: no USB cable found
- blinking blue: waiting for a phone
- off: phone connected
- green flicker: a K-line transaction

### Test plan for the FTDI cable

1. **Bench, no car.** Flash, plug the cable into the native port via OTG.
   - The monitor must print `usb: cable 0403:6001, adapter code 1`. The LED goes from red to blue.
   - If it stays `usb: no cable`, check the IN-OUT pad and the OTG adapter.
2. **Phone on Wi-Fi.** Join **MSLink** (password `mslink123`) and open **http://192.168.4.1**.
   - Bridge tab: firmware 1.3, "USB cable · FTDI".
   - DS2 requests will fail with "no echo" until the cable gets 12 V from the car. The K+DCAN cable's transceiver is powered from OBD pin 16.
3. **In the car, ignition on.**
   - Faults tab → Identify DME → part number 7500255 · MS42.
   - Live tab → Start. Expect roughly 10 Hz and sensible coolant and battery values.
   - Record, then Save log. The CSV (`t,frame`) replays in the iOS app.
4. Leave the cable's K/DCAN switch where it was when mslive worked.

## Rules

- **Never write to the DME unprompted.** The firmware may send only read-only
  requests on its own: ident `12 04 00 16` and general values `12 05 0B 03 1F`
  for the gauge feed. Clearing faults (`0x05`) happens only on an explicit user
  action.
- **Map flashing and EEPROM writes are out of scope** until the owner asks.
  Do not guess at the DME programming protocol: a bad write can brick the
  DME. The owner wants it later, planned like this: the phone uploads the
  image to the ESP, the ESP flashes on its own, based on how MS4x flasher
  tools work (ms4x.net wiki). Start that work with a full **read/backup**,
  then a spare DME on the bench.
- **The bridge message protocol has four copies.** Keep them in sync and
  bump `MSLINK_FW_MINOR` in `platformio.ini` when it changes:
  - `firmware/src/main.cpp` (header comment is the spec)
  - `Packages/DS2Kit/Sources/DS2Kit/BridgeProtocol.swift`
  - `App/Sources/Transport/BLEBridge.swift`
  - `firmware/web/index.html`
- The MS42 byte map is duplicated in three places. Change all three together:
  - `ECUProfile.ms42` (Swift, the source of truth, tested against 389 real frames)
  - `web/index.html` (`CH`)
  - `gauge_feed.cpp`
- Only MS42 values are verified on a car. MS43 has only the battery byte, from
  the ds2 library. Don't present guessed channels as fact.

## Build and test commands

```bash
cd firmware && pio run -e esp32dev -e esp32c3 -e esp32s3 -e esp32s3-usb   # all targets must build
cd Packages/DS2Kit && swift test                                            # on Linux: docker run --rm -v "$PWD":/p -w /p swift:5.10 swift test
cd App && xcodegen && open MSLink.xcodeproj                                 # iOS app; set your team to run on a phone
```

CI (`.github/workflows/ci.yml`) runs DS2Kit tests, builds all four firmware
envs and compiles the iOS app for the simulator. Keep it green.

## Related projects (not in this repo)

- `~/Nextcloud/bmw_esp` on the Linux PC. On the Mac, wherever Nextcloud syncs it.
  - `260317-215915-esp32dev/`: `check_rpm.ino`, a CAN listen-only sniffer on
    GPIO 21/22 that sends ESP-NOW. Also the DS2 / E46 wiring notes.
  - `260403-220625-esp32dev/`: `tempgague.ino`, an ESP32-S3 N16R8 with a 360 px
    round ST77916 QSPI display. It uses `moononournation/GFX Library for
    Arduino@1.4.9`; newer versions gave the owner trouble with this display,
    so keep that pin. It shows coolant, rpm, battery and oil from the ESP-NOW
    packets in `docs/hardware.md`. That board is the gauge, not the bridge.
- github.com/felle64/mslive: the Python/pygame dash where the DS2 details were
  first worked out.
