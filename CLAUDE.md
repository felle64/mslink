# MSLink: notes for Claude Code

MSLink reads live data, ident and fault memory from BMW Siemens DMEs (MS42
first) over the K-line, using the DS2 protocol at 9600 baud 8E1. A phone can't
drive the K-line itself, so an **ESP32 bridge** does it. The phone talks to the
bridge over BLE (the iOS app) or Wi-Fi (a web page the bridge serves). The
bridge can also feed live values to a round gauge display, over ESP-NOW or on
the same board.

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
| `firmware/src/gauge_feed.*` | ESP-NOW broadcast for the round gauge (`MSLINK_GAUGE_FEED`); with `MSLINK_LOCAL_DISPLAY` it also drives a display on the same board |
| `firmware/src/gauge/` | The round gauge display: `display.*` (all three screens, demo, BOOT button), `main.cpp` (display-only board, ESP-NOW receiver), `st77916_153_init.h` (1.53" panel init), `fonts.h` (generated, smooth text) |
| `firmware/web/index.html` | The browser UI. `tools/embed_web.py` gzips it into `include/web_index.h` on every build; that header is generated, never edit it |
| `Packages/DS2Kit/` | Swift package: frames, bridge protocol, ECU profiles, logs, dyno. Tested with `swift test` |
| `App/` | SwiftUI iOS app; `project.yml` generates the Xcode project (XcodeGen) |
| `firmware/tools/` | `embed_web.py` (build step), `make_font.py` (regenerates `fonts.h`), Montserrat font licence |
| `docs/hardware.md` | Wiring, parts, BMW notes, gauge-feed packet IDs |

## Flashing the bridge from the Mac

### Which env

| Board / hardware | env |
|---|---|
| **ESP32-S3 with the 1.53" display wired on, + the FTDI K+DCAN cable: bridge and display on one board. This is the current setup** | `esp32s3-usb-display` |
| ESP32-S3 DevKitC-1 clone + the FTDI K+DCAN cable, bridge only | `esp32s3-usb` |
| ESP32-S3 with only the display, fed over ESP-NOW by a separate bridge | `gauge` |
| ESP32-S3 + L9637D transceiver on GPIO 17/18 | `esp32s3` |
| Classic ESP32 + L9637D | `esp32dev` |
| ESP32-C3 + L9637D | `esp32c3` |

### One-time setup

```bash
brew install platformio      # or: pipx install platformio
git clone git@github.com:felle64/mslink.git && cd mslink
```

If `pio` isn't on the PATH but the VS Code PlatformIO extension is installed,
use `~/.platformio/penv/bin/pio` (that's how the owner's Mac is set up).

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
pio device list                           # find the COM port (see below)
pio run -e esp32s3-usb-display -t upload  # current one-board setup; add --upload-port /dev/cu.xxx if several boards are plugged in
pio device monitor -b 115200              # Ctrl+C to quit
```

The owner's board has a WCH **CH343** USB-serial chip (USB `1A86:55D3`), which
macOS lists as `/dev/cu.usbmodem<serial>`, e.g. `/dev/cu.usbmodem5B7A1691031`.
Other clones show up as `/dev/cu.usbserial-*` or `/dev/cu.wchusbserial*`.

If the upload can't connect: hold **BOOT**, tap **RST**, release BOOT, and
retry. Close the serial monitor before uploading; it holds the port. Opening
the serial port resets the board, so the boot log starts over each time.

What the serial monitor should show:

```
MSLink bridge fw 1.4
web: Wi-Fi "MSLink", open http://192.168.4.1
display: dial layers ok, 130000 bytes heap left   <- esp32s3-usb-display / gauge only
usb: cable 0403:6001, adapter code 1        <- FTDI cable found on the OTG port
dme: no ident reply (err 1), retry in 5 s   <- normal on the bench: no car
dme: part 7500255, MS42, gauge feed on      <- in the car, ignition on
web: client connected
```

`err` values are the KErr codes in `main.cpp`:
- 1 echo timeout (cable's transceiver has no 12 V: not plugged into the car)
- 2 echo mismatch
- 3 DME didn't answer. The echo comes from the cable itself (OBD pin 16 is
  always live), so this is what ignition off looks like. It is also what a wrong
  parity looks like: the DME ignores frames that aren't 8E1, but the echo still
  matches. To rule out the ESP, plug the cable into the Mac and send `12 04 00 16`
  at 9600 8E1 with pyserial (`~/.platformio/penv/bin/python` has it); the port
  is `/dev/cu.usbserial-A6000001`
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
   - Bridge tab: firmware 1.4, "USB cable · FTDI".
   - DS2 requests will fail with "no echo" until the cable gets 12 V from the car. The K+DCAN cable's transceiver is powered from OBD pin 16.
3. **In the car, ignition on.**
   - Faults tab → Identify DME → part number 7500255 · MS42.
   - Live tab → Start. Expect roughly 10 Hz and sensible coolant and battery values.
   - Record, then Save log. The CSV (`t,frame`) replays in the iOS app.
4. Leave the cable's K/DCAN switch where it was when mslive worked.

### Power in the car

No laptop is needed in the car. The K+DCAN cable does **not** power the ESP:
it takes 12 V from OBD pin 16 only for its own transceiver, and its USB side
is powered *by* the ESP. Feed the board 5 V from a USB car charger or power
bank (1 A or more) on the **COM/UART** port. With the IN-OUT pad bridged,
that 5 V also reaches the native port and the cable. The phone then uses the
MSLink Wi-Fi.

**Known problem: the cable must not stay in the OBD socket with the car off.**
OBD pin 16 is always live, so the cable's K-line side stays powered while the
ESP (and the FTDI's USB side) is off. That back-feeds the FT232R, so it never
fully powers down, and on the next start it won't enumerate. The log shows
`HUB: Stage failed: CHECK_SHORT_DEV_DESC` and no `usb: cable` line. Replugging
the cable's USB end doesn't clear it (tested 2026-12-19); only pulling the OBD
plug does. Firmware can't fix this. Planned fix: an OBD adapter that feeds the
cable's pin 16 from switched 12 V (on BMWs, OBD pin 1 should be KL15; measure
before using it), or later an L9637D wired to the ESP instead of the cable.

In `esp32s3-usb-display` the OBD-voltage ADC moved from GPIO 4 (now a display
pin) to GPIO 1, and nothing is wired there, so the Bridge tab's "OBD voltage"
reads wrong on that board. The battery value on the gauge and the Live tab
comes from the DME, not this ADC.

## Round gauge display

- Panel: 1.53" 360x360 ST77916 on QSPI (board marked T150XV-C16-04). Pins:
  CS 9, SCK 12, D0 11, D1 4, D2 5, D3 6, RST 10, BL 40, `ips = true`.
- `moononournation/GFX Library for Arduino@1.4.9` exactly: newer versions need
  a newer Arduino core than `espressif32@6.9.0`.
- The library's ST77916 init is for the 1.8" panel (rainbow stripes here).
  `Panel153` in `display.cpp` sends `st77916_153_init.h` instead, so the
  library stays stock. Never patch files in `.pio/`.
- The current board (16 MB flash, **no PSRAM**; esptool shows no embedded
  PSRAM) runs bridge and display together. Moving parts are drawn
  anti-aliased into two RAM buffers (`poolA` 72 KB, `poolB` 14 KB, allocated
  once and shared by the screens) and sent in one go, so no PSRAM is needed
  and nothing flickers. About 130 KB of heap is left with Wi-Fi and BLE up.
  A second S3 with PSRAM is coming; it will be the display-only board
  (`gauge`), and this one becomes the bridge.
- Screens: 0 classic needle with the coolant number below, 1 digital (coolant,
  oil, intake air, battery), 2 rpm (ring + rpm, road speed). Set by the GAUGE
  message (0x06) from the web page's Classic / Digital / RPM buttons, or the BOOT
  button (short = next screen, hold 1 s = demo). Demo values are made up and
  the screen says DEMO; without data the gauge shows dashes, never guesses.
- Needle calibration is the `NEEDLE_CAL` table in `display.cpp` (owner's
  marks: 30 end of blue, 60 first line, 95-102 held centre, 107 second line,
  110 red starts, 120 all red). Coolant shows blue below 60, yellow from 107,
  red from 115 on the gauge and the web page.
- Road speed has **no verified source**: MS42 general values aren't known to
  carry it, so the RPM screen shows `--- km/h` (the demo makes one up). Don't
  guess a byte; verify against the speedometer with a logged drive first.
- Smooth text uses `fonts.h`, made by `tools/make_font.py` from Montserrat
  (OFL, `tools/Montserrat-OFL.txt`). Each font holds only the characters it
  needs; to add characters or sizes, edit `FONTS` in the script and rerun it.
  The TTFs aren't in the repo: download `Montserrat-SemiBold.ttf` and
  `Montserrat-Medium.ttf` from
  github.com/JulietaUla/Montserrat/tree/master/fonts/ttf into a temp folder
  and pass that folder as the first argument. Needs Pillow.
- To check a design change without the board, it helps to render a preview
  PNG on the computer with the same maths (Pillow), and compare it with the
  owner's reference photos before flashing.
- Before flashing, check which board is plugged in: both are S3 boards on a
  CH343 port, and a bridge-only build has no display code (black screen).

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
cd firmware && pio run -e esp32dev -e esp32c3 -e esp32s3 -e esp32s3-usb -e esp32s3-usb-display -e gauge   # all must build
cd Packages/DS2Kit && swift test                                            # on Linux: docker run --rm -v "$PWD":/p -w /p swift:5.10 swift test
cd App && xcodegen && open MSLink.xcodeproj                                 # iOS app; set your team to run on a phone
```

CI (`.github/workflows/ci.yml`) runs DS2Kit tests, builds all four bridge
envs and the two display envs, and compiles the iOS app for the simulator.
Keep it green.

On the owner's Mac the `esp32c3` env fails locally with `Error 126` (the
RISC-V compiler there won't run). That is a local toolchain problem, not the
code; CI builds it on Linux.

## Working with the owner

- Keep all code changes inside this repo. Don't edit their other project
  folders (e.g. the Nextcloud `bmw_esp` sketches), even if code started there;
  bring it into the repo instead.
- Hardware right now: **one** ESP32-S3 with the display wired on, running
  `esp32s3-usb-display`. Never flash a bridge-only env onto it (the screen goes
  black). When the PSRAM board arrives: `gauge` on the new board,
  `esp32s3-usb` on this one.
- Commit or push only when asked.

## Next steps

- Road speed: record a drive with the web page (Live → Start, Record, Save
  log) at a few steady speeds, then look for the byte that tracks the
  speedometer in the 0x0B 0x03 reply. Only after that, wire it to
  `Values.speed` / `speedOk` and the gauge feed (and add it to the byte map in
  all three places).
- iOS app: `BLEBridge.setGauge(_:demo:)` exists, but there are no buttons
  for it in the app yet.
- Second board (PSRAM): flash `gauge` on it and `esp32s3-usb` on the current one.

## Related projects (not in this repo)

- `~/Nextcloud/bmw_esp` on the Linux PC. On the Mac, wherever Nextcloud syncs it.
  - `260317-215915-esp32dev/`: `check_rpm.ino`, a CAN listen-only sniffer on
    GPIO 21/22 that sends ESP-NOW. Also the DS2 / E46 wiring notes.
  - `260403-220625-esp32dev/`: `tempgague.ino`, the owner's original gauge
    sketch. It is now in this repo as `firmware/src/gauge/`; leave the
    Nextcloud copy alone. Its `.pio/libdeps` holds a hand-patched
    `Arduino_ST77916.h` with the 1.53" init; the repo doesn't need that patch.
- github.com/felle64/mslive: the Python/pygame dash where the DS2 details were
  first worked out.
