# MSLink: notes for Claude Code

Read and maintain the shared Codex and Claude handoff before relying on
older session notes.

@AGENTS.md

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

**Current setup (2026-12-25): two separate boards.** The new ESP32-S3 N16R8
is the server (`esp32s3-usb`); the existing round-display board is the receiver
(`gauge`). Do not flash the display board while working on the server. Older
one-board instructions and the December session summary describe the previous
setup. See `docs/bench-test-2026-12-25.md` for the latest measured results.

### Which env

| Board / hardware | env |
|---|---|
| **New ESP32-S3 N16R8 server + retained FTDI/K-line PCB, separate from the display** | `esp32s3-usb` |
| Previous combined bridge/display setup, retained for compatibility | `esp32s3-usb-display` |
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

For direct wiring, GPIO20 is USB D+, GPIO19 is USB D-, with common USB ground
and a separately verified 5 V USB VBUS supply. Do not connect the Mac to the
native port at the same time. A native-port VBUS jumper is board-specific:
measure the supply path before bridging any pads. The retained PCB's
vehicle-side pin 5 is fused ignition-switched **12 V**, not USB VBUS.

### The two USB-C ports on the S3 board

- **COM / UART** (via the onboard USB-serial chip): flash and serial monitor
  go here, connected to the Mac.
- **USB** (native, GPIO 19/20) shares the data lines wired directly to the
  INPA PCB. Leave this socket empty while using the direct wiring.

### Flash and watch

```bash
cd firmware
pio device list                           # find the COM port (see below)
pio run -e esp32s3-usb -t upload --upload-port /dev/cu.usbserial-A5069RR4
pio device monitor -p /dev/cu.usbserial-A5069RR4 -b 115200  # Ctrl+C to quit
```

The new server's verified COM/UART port is `/dev/cu.usbserial-A5069RR4`
(USB `0403:6001`, serial `A5069RR4`). Esptool identified ESP32-S3 rev v0.2,
MAC `cc:68:c7:97:50:1c`, 16 MB quad flash; the N16R8 build initializes 8 MB
octal PSRAM. This Mac-side FTDI interface is **not proof** that the separate
INPA PCB has enumerated on the ESP's USB host. That requires an ESP serial
`usb: enumerated ...` / `usb: cable ...` line.

The older display board has a WCH **CH343** USB-serial chip (USB `1A86:55D3`), which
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

1. **Bench, no car.** Verify 5 V at the retained PCB's USB VBUS and GND pads.
   - Capture the actual VID/PID from the server at 115200 baud. Expect
     `usb: cable 0403:6001, adapter code 1` after successful configuration.
   - If the host keeps waiting, check VBUS, ground and the direct USB data pair.
2. **Phone on Wi-Fi.** Join **MSLink** (password `mslink123`) and open **http://192.168.4.1**.
   - Bridge tab: firmware 1.4, "USB cable · FTDI".
   - Without vehicle-side power on PCB pin 5, a DS2 echo timeout is expected.
3. **In the car, ignition on.**
   - Faults tab → Identify DME → part number 7500255 · MS42.
   - Live tab → Start. Expect roughly 10 Hz and sensible coolant and battery values.
   - Record, then Save log. The CSV (`t,frame`) replays in the iOS app.
4. Leave the cable's K/DCAN switch where it was when mslive worked.

### Power in the car

No laptop is needed in the car. The K+DCAN cable does **not** power the ESP:
its vehicle-side transceiver needs 12 V, and its USB side needs 5 V VBUS.
For the current disassembled-PCB installation, use fused ignition-switched
KL15 for vehicle-side pin 5 and a regulated 12-to-5 V converter for the ESP
and FTDI USB VBUS, with common ground. Verify both supplies separately;
do not assume that USB power reaches a board's 5V header or native VBUS.
The phone then uses the MSLink Wi-Fi.

**Known problem: the cable must not stay in the OBD socket with the car off.**
In the original intact OBD cable, OBD pin 16 is always live, so the cable's K-line side stays powered while the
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
- The original display board (16 MB flash, **no PSRAM**) previously ran
  bridge and display together. Moving parts are drawn
  anti-aliased into two RAM buffers (`poolA` 72 KB, `poolB` 14 KB, allocated
  once and shared by the screens) and sent in one go, so no PSRAM is needed
  and nothing flickers. About 130 KB of heap is left with Wi-Fi and BLE up.
  This board remains the display receiver (`gauge`). The new N16R8 runs the
  separate server (`esp32s3-usb`); do not swap their roles.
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
- Check the target MAC before flashing. The server uses an FT232R programming
  port and the original display used a CH343. A bridge-only build leaves the
  display black.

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
- Hardware right now: **two** ESP32 boards. The existing display board is
  the receiver; the new N16R8 is the server. Use `esp32s3-usb` only for the
  new server. The display receiver uses `gauge`; do not flash it unless asked.
  If it still runs `esp32s3-usb-display`, it has no ESP-NOW receive handler
  and needs a separately authorized receiver flash before an end-to-end test.
- The INPA OBD daughterboard is removed; retain the FTDI and K-line PCB.
  Final power is ignition-switched KL15 for both sides, with a regulated 5 V
  USB/ESP supply and fused 12 V for the transceiver. See `docs/hardware.md`
  for the owner's nine-pin connector map. Bench tests have no ECU attached.
- Commit or push only when asked.

## Next steps

- Road speed: record a drive with the web page (Live → Start, Record, Save
  log) at a few steady speeds, then look for the byte that tracks the
  speedometer in the 0x0B 0x03 reply. Only after that, wire it to
  `Values.speed` / `speedOk` and the gauge feed (and add it to the byte map in
  all three places).
- iOS app: the round gauge buttons (`RoundGaugeCard.swift`, Gauges tab) still
  need a test against the real bridge and gauge.
- Separate boards: server on new N16R8 (`esp32s3-usb`), receiver on the
  existing round-display board (`gauge`). Verify the receiver separately.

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
