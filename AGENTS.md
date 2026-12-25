# MSLink shared handoff

Codex and Claude Code share this file. Read the current handoff below and
[CLAUDE.md](CLAUDE.md) for the project rules, protocol definitions and build
commands. Check `git status --short` and the relevant diffs before editing.
Work in this checkout, preserve unrelated changes and commit or push only
when the owner asks.

## Current handoff — 2026-12-25 · Codex

**Power update.** The owner confirms USB-A powers the FTDI. The ESP 5V
header failed under load. The server's native USB VBUS output is unverified.
Keep the [separate USB supply](docs/bench-test-2026-12-25.md#separate-usb-supply-test)
for bench testing. The added USB-C socket's CC wiring is a separate issue.

**Latest retest — FTDI detected.** The first 13 seconds showed the host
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
| New ESP32-S3 N16R8 server | `esp32s3-usb` | Flashed v1.4 and verified boot at 115200 baud. MAC `cc:68:c7:97:50:1c`, last Mac port `/dev/cu.usbserial-A5069RR4`. Recheck identity before uploading. |
| Original round display | `gauge` | Receiver build passed. Display untouched. Check installed firmware before testing reception. The previous combined build lacks a receiver. |

Do not flash the display during server work. Keep the Mac on COM/UART.
The retained INPA PCB uses native USB on GPIO20 D+ and GPIO19 D−, common
ground and 5 V VBUS. Vehicle-side pin 5 takes fused switched 12 V KL15.
See the [connector map](docs/hardware.md) before wiring.

**What changed.** Codex corrected the server's 16 MB flash and 8 MB octal
PSRAM settings in `firmware/platformio.ini` and added startup, USB and
radio diagnostics in `firmware/src/`. MS42 DS2 remains at 9600 8E1. Gauge
packets and display code are unchanged. Five builds passed. The Mac's C3
compiler failed with Error 126. See the [bench log](docs/bench-test-2026-12-25.md)
for the boot output, build results and test procedure.

**What remains to verify**

1. Record the working power source, measure FTDI VBUS under load and check
   cold starts. The ESP 5V pin previously read about 5 V unloaded and about
   1 V with the PCB connected. The Mac programming port and the INPA device
   both report `0403:6001`. Use the ESP's USB host log to identify the latter.
2. USB host, Wi-Fi AP, BLE advertising and ESP-NOW peer setup started. The
   owner plans to check the dashboard, WebSocket and BLE PING from a phone.
   Verify ESP-NOW control on the receiver separately. Live values need the car.

The [December summary](docs/session-summary-2026-12.md) describes the old
single-board setup. The [v1.5 roadmap](docs/mslink-v1.5-roadmap.md) is a proposal.

## Keeping the handoff current

After meaningful changes or tests, refresh the current handoff here with
the date, assistant, work done, checks run, unresolved issues and next step.
Distinguish builds from actual uploads and initialization from end-to-end
tests. Keep detailed logs in `docs/` and link them here. Both assistants
should update this same file so the next session can resume from either tool.
