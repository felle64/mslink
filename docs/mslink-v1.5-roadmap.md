# MSLink v1.5 — two-board telemetry roadmap

Status: proposed | 2026-12-22

## Goal

Turn MSLink into a modular E46 telemetry system. The newly received ESP32-S3 is the in-car data server, and the original ESP32-S3 already wired to the round display is the dedicated gauge client. The server communicates with the DME and vehicle networks, decodes data once, and distributes it to the gauge, existing web/iOS clients, and eventually a Raspberry Pi for onboard log analysis.

Preserve the working MS42 v1.4 firmware and the three existing gauge screens. No ECU coding, map writes, CAN transmission or automatic tuning is part of this milestone.

## Architecture

```text
MS42 / MS43 DME --- K-line / existing USB K+DCAN ---+
                                                     |
ASC/DSC / DME / IKE --- CAN --- CAN transceiver ------+--> ESP32-S3 server
                                                          | decode + validate
                                                          | Wi-Fi AP + BLE
                                                          |
                                     +--------------------+--------------------+
                                     |                    |                    |
                                  ESP-NOW             WebSocket / BLE    Wi-Fi telemetry
                                     |                    |                    |
                               ESP32-S3 gauge          Phone / web        Raspberry Pi
                               round gauge             diagnostics         (future)
```

- **Server:** newly received ESP32-S3 (confirm PSRAM and exact board variant), existing `esp32s3-usb` environment. Add an opt-in CAN variant, e.g. `esp32s3-usb-can`. Own all K-line polling, CAN reception, decoding, freshness checks and connection management.
- **Display:** original ESP32-S3 (no PSRAM), already wired to the panel, existing `gauge` environment. Own rendering, screen settings, BOOT controls, demo and reconnect/stale-data handling. It should not need ECU-specific knowledge.
- **Wireless:** retain the existing ESP-NOW feed as the first working solution; keep both devices on the server AP's Wi-Fi channel. Existing web WebSocket and BLE stay compatible. Re-evaluate a versioned UDP feed over Wi-Fi if a common protocol for the Pi and additional displays is useful. Do not send all raw CAN frames to the display.
- The display should boot and operate independently and show dashes for unavailable or expired values, not invented or frozen readings.

## Hardware

**Owner clarification (2026-12-22):** The original board currently runs the combined `esp32s3-usb-display` firmware only for testing. It will remain physically connected to the round panel and become the dedicated display. The newly received board will become the server. This supersedes the earlier board assignment in CLAUDE.md and session notes. Do not move the display wiring to the new board.

### Server

- Keep the existing FTDI K+DCAN cable on the ESP32-S3 native USB port for now.
- Resolve the known ignition-cycle enumeration issue by ensuring both cable supplies are properly power-cycled. Record measurements before choosing a protected, fused ignition-controlled supply/switch design; unplugging the OBD end remains the temporary workaround.
- Add a suitable 3.3 V-compatible CAN transceiver; existing SN65HVD230 can be used for initial testing if the module's termination and protection are checked. Do not connect vehicle CAN lines directly to ESP32 GPIO.
- E46 cluster connector X11175 is documented in [hardware.md](hardware.md): CAN-H pin 9, CAN-L pin 10, diagnostic line pin 25. Verify connector pinout against the specific vehicle and confirm ground and ignition supply before tapping.
- Proposed CAN GPIOs on the server: TX 15, RX 16. Confirm the physical board exposes them and they are free. Preserve native USB GPIO 19/20, future UART K-line GPIO 17/18, ADC and LED assignments.
- CAN at 500 kbit/s, standard IDs, TWAI listen-only with TX queue disabled where supported. No frame injection or acknowledgements. Existing vehicle CAN termination must not be duplicated; confirm the transceiver board does not add a third terminating resistor.
- Use automotive-protected, fused power conversion and common ground; do not rely on an unprotected GPIO or USB lead for vehicle 12 V.

### Display

Keep the ST77916 360x360 QSPI panel connected exactly as it is to the original board. Preserve the existing no-PSRAM rendering buffers and screen modes. The display will run `gauge` once the new server is ready; the current combined firmware is the fallback during testing.

## CAN signal discovery

All byte indexes start at zero. These are candidate mappings, not claims that every signal is verified on either MS42 car. MS4X explicitly notes that its MS42 CAN signal descriptions are copied from MS43 and need verification.

| ID | Source | Candidate signals |
|---|---|---|
| 0x316 | DME1 | RPM bytes 2–3 little-endian / 6.4; torque and status fields |
| 0x329 | DME2 | Coolant byte 1 × 0.75 − 48; pedal, clutch and atmospheric pressure candidates |
| 0x545 | DME4 | Oil temperature byte 4 − 48 (verify availability and validity); warnings and fuel consumption |
| 0x153 | ASC1 | Vehicle speed bytes 1–2 and control flags; conflicting community scale/offset descriptions, do not hardcode a final decoder yet |
| 0x1F0 | ASC2 | Four 16-bit little-endian wheel values; candidate (raw − 44) / 15.875 km/h; verify wheel ordering and invalid states |
| 0x615 | ICL3 | Cluster displayed speed (byte 5 bits 6–7, byte 6), AC and ambient status; verify scale and availability |
| 0x1F5 | LWS1 | Steering angle, when equipped |

References:
- [MS4X MS42 CAN bus](https://www.ms4x.net/wiki/Siemens_MS42_CAN_Bus)
- [MS4X MS43 CAN bus](https://www.ms4x.net/wiki/Siemens_MS43_CAN_Bus)
- [MS4X ASC1](https://www.ms4x.net/wiki/CAN_Bus_ID_0x153_ASC1)
- [MS4X ASC2](https://www.ms4x.net/wiki/CAN_Bus_ID_0x1F0_ASC2)
- [MS4X ICL3](https://www.ms4x.net/wiki/CAN_Bus_ID_0x615_ICL3)
- [Bimmerforums E46 CAN bus project](https://www.bimmerforums.com/forum/showthread.php?1887229-E46-Can-bus-project)

Start with raw captures (timestamp, ID, DLC, bytes). Capture an ignition-on stationary session and a controlled drive at several steady speeds; compare timestamps and values with a passenger-operated recorder, INPA and independent GPS/cluster readings. Do not interact with the logging UI while driving. Validate RPM, coolant, oil and speed independently, on both M52TUB20 and M52TUB28. Save captures and calibration notes. Until then, keep verified DS2 measurements as the authoritative source and display speed as unavailable.

## Software design

Suggested module boundaries (names are proposals, not existing files):

- `firmware/src/can_bus.*`: TWAI initialization, bounded receive queue, error/overrun counters and raw capture.
- `firmware/src/can_decoder.*`: pure, testable signal decoding and frame validation.
- `firmware/src/telemetry.*`: normalized values with units, source, timestamp and validity; CAN/DS2 arbitration.
- `firmware/src/gauge_feed.*`: adapt shared telemetry to the existing ESP-NOW protocol and maintain version compatibility.
- `firmware/src/gauge/main.cpp`: receive decoded values, including speed; validate length/version and freshness per signal.
- Existing `main.cpp`, web UI and Swift DS2Kit/BLE interfaces remain compatible.

CAN reception must not block behind DS2 timeouts, drawing or networking. Use a bounded queue and independent receive task if necessary, with safe synchronization and explicit dropped-frame counters. Decimate outbound samples (initial target 20–50 Hz for fast signals, slower for temperatures/status). No new CAN transmit path.

### Signal arbitration

| Signal | Initial source | After verification |
|---|---|---|
| RPM and coolant | Existing DS2 | CAN preferred, DS2 fallback |
| Vehicle speed | Unavailable | Verified CAN source |
| Wheel speeds | Unavailable | CAN, verified wheel mapping |
| Oil temp, IAT, battery | Existing DS2 | DS2 until alternate signals proven |
| Ignition, knock, VANOS, fueling | DS2 where verified | DS2 |
| Gear and wheel slip | Unavailable | Derived only with valid speed/RPM inputs; mark as derived |

Use separate freshness timestamps; an active RPM frame must never refresh stale speed or temperatures. Reject malformed, extended, remote and invalid CAN data where inappropriate. Keep raw and normalized data distinguishable in logs.

### Wireless telemetry

First reuse the existing packed ESP-NOW CanPacket format (including current control heartbeat and IDs) so the legacy gauge keeps working. Add a dedicated virtual ID, outside the real CAN identifier range, for validated normalized speed if needed; document the encoding and units. Do not send speed until validated.

Subsequent versioned telemetry format can contain sequence number, monotonic server timestamp, signal validity mask, source/age metadata and fixed-width integer values. Specify byte order and scaling explicitly; test missing, truncated, out-of-order and stale packets. Provide a Pi-friendly API/stream later; JSON is useful for external clients but not required on the gauge wire.

## Milestones

- [ ] **M0 — split v1.4:** flash the newly received server board with `esp32s3-usb` first, then flash the original wired display board with `gauge`; verify all three screens, ESP-NOW data, demo, BOOT, web controls, BLE and independent reboot/reconnection.
- [ ] **M1 — power:** resolve cable power-cycle issue; test repeated key-off/on cycles, cold boot, USB reconnect and DME reply.
- [ ] **M2 — passive CAN:** add optional server environment; receive and log real CAN frames without transmitting. Confirm DS2 and UI keep working.
- [ ] **M3 — speed:** validate ASC1/ICL3/wheel speed data against reference measurements; wire validated speed into remote gauge `Values.speed` and `speedOk`; ensure lost signal returns to dashes.
- [ ] **M4 — shared telemetry:** add verified CAN values, per-signal freshness, DS2 fallback, stable log schema and diagnostics counters. Keep old clients functional.
- [ ] **M5 — drift telemetry:** derive wheel slip, gear and acceleration only when inputs are valid; support front/rear speed comparison, useful for the welded-diff 328i. Not a safety-critical measurement.
- [ ] **M6 — Pi analysis:** forward recorded and live data to a Raspberry Pi or other SBC. Start with deterministic checks and comparative logging, then evaluate small ML models. Tuning suggestions must cite measured evidence, express uncertainty and require human review. No automatic ECU writes.
- [ ] **M7 — MS43:** add and validate ECU-specific DS2/CAN profiles on actual hardware; do not assume every mapping transfers from MS42.

## Acceptance and regression testing

- Existing environments build unchanged; run PlatformIO builds and DS2Kit Swift tests/CI. New opt-in server build also passes.
- Bench-test the split setup before wiring the CAN interface.
- Capture actual frames and maintain decoder fixtures covering endianness, scaling, zero speed, valid nonzero speed, unplug/reconnect, stale data and malformed frames.
- Validate on both MS42 cars before enabling default CAN sources.
- Gauge animation remains smooth while DS2 streams, CAN bursts arrive, and phone connects/disconnects.
- Server continues logging with display offline, and display recovers on server reboot. Gauge never displays stale values as live.
- Record heap/queue usage, dropped CAN frames, wireless packet loss and update rate.
- Keep existing protocol copies synchronized if BLE/WebSocket messages change, and bump firmware version per CLAUDE.md.
- Use a separate feature branch for implementation and review tests before merging. Do not alter ECU maps or flash vehicle modules as part of this roadmap.
