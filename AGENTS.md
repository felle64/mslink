# MSLink shared handoff

Codex and Claude Code share this file. Read the current handoff below and
[CLAUDE.md](CLAUDE.md) for the project rules, protocol definitions and build
commands. Check `git status --short` and the relevant diffs before editing.
Work in this checkout, preserve unrelated changes and commit or push only
when the owner asks.

## Current handoff — 2026-12-27 · Claude

**Installed now — normal DS2 server build.** The owner saw "busy" on the
phone: the listen-only image rejects CONFIG, TRANSACT and STREAM with
error 8. The owner says PCB pin 7 now goes to OBD pin 7 (not verified on the
bus) and asked for the normal firmware. Verified MAC `cc:68:c7:97:50:1c`,
flashed `esp32s3-usb` without the listen-only flag, hashes verified. The
display was not touched.

**Owner reports it works with the Mac unplugged.** While COM/UART was on the
Mac, three captures (22 s, 30 s, 30 s) and a watch that ended when the port
disconnected all stayed at `waiting for cable`, with no VID/PID. After that
the owner said it works, but not when plugged into the MacBook. Not seen in a
log: which functions work (ident, live values, gauge). Cause unknown. The
re-plug and power order may have fixed it rather than removing the Mac: on
2026-12-26 the INPA PCB did enumerate with the Mac connected. The owner
suspects a ground problem on the ESP or the INPA PCB (not measured). Check
with power off: continuity ESP GND to PCB USB ground to PCB pin 4. Then under
load: millivolts between those grounds, with and without the Mac. Next: confirm
part 7500255, live values and the gauge, then repeat a cold start. The server
sends ident by itself, so keep it off the body K-Bus.

**iOS app: round gauge buttons added.** The Gauges tab now has Classic,
Digital, RPM and Demo (`App/Sources/Views/RoundGaugeCard.swift`), using the
existing `setGauge`. Installed XcodeGen with Homebrew. Unsigned simulator and
device builds pass, 16 DS2Kit tests pass, and demo mode and the disabled
buttons were checked in an iPhone 15 Pro Max simulator. A signed Release
build is installed on the owner's iPhone (team passed on the command line, not
saved in `project.yml`). Not tested: BLE and the buttons on the real gauge.
The app icon is drawn by `App/tools/make_icon.py` (Pillow) into
`App/Resources/Assets.xcassets`. The owner will test in the car later.

**K-Bus is parked.** The owner will return to it once a separate chip
arrives (part not named yet). Continue on branch `kbus-listen-only`. The
listen-only code is also in `main` but stays off without
`-DMSLINK_KBUS_LISTEN_ONLY`. Until then the server stays on the DME
diagnostic line with the normal build.

### Earlier — 2026-12-26 · Codex

**Passive K-Bus to ESP-NOW (server image since replaced).** At the owner's request,
verified both MACs and flashed the round display with `gauge`, then the
N16R8 server using `esp32s3-usb` with
`PLATFORMIO_BUILD_FLAGS=-DMSLINK_KBUS_LISTEN_ONLY`. **Do not upload the
normal build on the body K-Bus.** It resumes automatic DS2 transmission.
Both builds report v1.4. Look for `kbus: listen only, DS2 disabled`.
The normal server build passed separately and was not reinstalled.

**Receiver verified.** Serial on both boards confirmed channel 1, the
correct sender MAC, 45 packets and matching RPM (0 → 1300 → 700) and
coolant (64 → 62 °C) on screen 0. Check panel visually. The server
reuses the existing gauge packet format. Battery, oil, intake and speed
stay blank on this feed. No reliable battery source in the captures.

The FTDI at 9600 8E1 received valid E46 cluster broadcasts. Across earlier startup
and idle the cluster reported 1500 → 700 rpm, 47–53 °C coolant and 0 km/h.
The owner confirms the outside temperature sensor is faulty (cluster
reported −18 then +35 °C). No direct MS42 session or phone K-Bus feed.
Tested `firmware/tools/kbus.py`
live and on split, combined and bad-checksum frames. See the [capture and
build instructions](docs/kbus-2026-12-26.md). Verify nonzero speed
against the instruments before using it on the gauge.

**Earlier in-car MS42 read attempted.** Opening COM/UART at 115200 showed a
fresh boot. The server enumerated the INPA FTDI `0403:6001`, adapter 1,
9600 8E1 with DTR/RTS on. In 13 s the automatic `12 04 00 16` requests
returned error 1 once (echo timeout), then error 3 twice (echo matched,
incomplete or absent response header). No DME ID or live data. The owner
reports K-Bus. Verify the actual vehicle tap and transceiver power before
retrying on the DME diagnostic K-line. Firmware 1.4 has no passive K-Bus
capture command. Neither board was flashed.

**In-car BLE check passed.** With ignition on and separate USB-A power
for the FTDI, the owner reported the ESP changing from red to blinking
blue. The Mac discovered MSLink over BLE at −43 dBm, subscribed to TX,
sent PING `01 00 00` and received `81 00 05 01 04 00 e3 01`. This confirms
firmware 1.4 and a connected FTDI (adapter 1). The client disconnected
after PING. That BLE check only read the bridge's local status and ADC.

Keep the standard DS2 build off the E46 body K-Bus. It sends MS42 ident
requests automatically when the USB adapter is ready. Isolate the vehicle
bus lead for USB tests and verify the DME diagnostic line before DS2 tests.

**December 26 serial check.** Only the N16R8 server appeared on the Mac.
At 115200 baud, a 15-second capture and 16 seconds after an RTS reset
confirmed the server MAC, bridge v1.4, USB host, Wi-Fi AP, BLE advertising
and ESP-NOW startup. Both captures ended at USB waiting for a cable.
No hub errors or INPA VID/PID appeared in those earlier captures. Neither
board was flashed.

**Power update.** The owner confirms USB-A powers the FTDI. The ESP 5V
header failed under load. The server's native USB VBUS output is unverified.
Keep the [separate USB supply](docs/bench-test-2026-12-25.md#separate-usb-supply-test)
for bench testing. The added USB-C socket's CC wiring is a separate issue.

**December 25 retest — FTDI detected.** The first 13 seconds showed the host
waiting. During the 14-second capture after a server reset, the ESP reported
`0403:6001`, adapter 1, 9600 8E1 and DTR/RTS on. One ident reached error 3
as expected without an ECU. Power wiring and cold-start reliability remain
unconfirmed.

An earlier [serial capture](docs/bench-test-2026-12-25.md#successful-recheck)
showed `0403:6001`, adapter 1, 9600 8E1 and DTR/RTS on. Four read-only
ident attempts reached error 3 after echo checking. No ECU was attached.
The successful run's power wiring is unconfirmed. Keep the earlier voltage
drop and USB errors open until cold starts are repeatable.

| Board | Environment | Last known state |
|---|---|---|
| New ESP32-S3 N16R8 server | `esp32s3-usb` | v1.4 normal DS2 build (flashed 2026-12-27), 115200 baud. Owner reports it works with the Mac unplugged. MAC `cc:68:c7:97:50:1c`, last Mac port `/dev/cu.usbserial-A5069RR4`. Recheck identity before uploading. |
| Original round display | `gauge` | Receiver flashed and receiving. MAC `e0:72:a1:d6:e5:c4`, CH343 port `/dev/cu.usbmodem5B7A1691031`. |

Do not flash the display during server work. Keep the Mac on COM/UART.
The retained INPA PCB uses native USB on GPIO20 D+ and GPIO19 D−, common
ground and 5 V VBUS. Vehicle-side pin 5 takes fused switched 12 V KL15.
See the [connector map](docs/hardware.md) before wiring.

**December 25 changes.** Codex corrected the server's 16 MB flash and 8 MB octal
PSRAM settings in `firmware/platformio.ini` and added startup, USB and
radio diagnostics in `firmware/src/`. MS42 DS2 remains at 9600 8E1. Gauge
packets and display code were unchanged then. Five builds passed. The Mac's C3
compiler failed with Error 126. See the [bench log](docs/bench-test-2026-12-25.md)
for the boot output, build results and test procedure.

**What remains to verify**

1. Measure FTDI VBUS under load and check
   cold starts. The ESP 5V pin previously read about 5 V unloaded and about
   1 V with the PCB connected. The Mac programming port and the INPA device
   both report `0403:6001`. Use the ESP's USB host log to identify the latter.
2. Verify the dashboard and WebSocket on a phone and ESP-NOW control on
   the receiver. Test live values once the DME diagnostic line is verified.

The [December summary](docs/session-summary-2026-12.md) describes the old
single-board setup. The [v1.5 roadmap](docs/mslink-v1.5-roadmap.md) is a proposal.

## Keeping the handoff current

After meaningful changes or tests, refresh the current handoff here with
the date, assistant, work done, checks run, unresolved issues and next step.
Distinguish builds from actual uploads and initialization from end-to-end
tests. Keep detailed logs in `docs/` and link them here. Both assistants
should update this same file so the next session can resume from either tool.
