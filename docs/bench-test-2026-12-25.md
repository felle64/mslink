# Separate-server bench test — 2026-12-25

## Hardware and roles

- New ESP32-S3 N16R8: server/bridge, PlatformIO `esp32s3-usb`.
- Existing round-display board: intended receiver, `gauge`. It was not flashed.
  The previous combined `esp32s3-usb-display` firmware does not receive
  ESP-NOW, so its installed firmware must be checked before testing reception.
- INPA OBD daughterboard removed; original FTDI and K-line transceiver PCB
  retained. Direct USB is GPIO20 D+, GPIO19 D-, common USB ground, verified
  5 V VBUS. No car/ECU is attached.
- Final installation uses fused switched KL15 for the vehicle side and a
  regulated 5 V supply for the ESP32 and USB VBUS. Connector map is in
  [hardware.md](hardware.md).

## Board identification and upload

The initial Mac connection was the native USB factory demo (`303a:4001`,
`/dev/cu.usbmodem1234561`), which cannot simultaneously be the FTDI host.
The owner moved the Mac connection to COM/UART. Esptool then confirmed:

| Check | Result |
|---|---|
| Server COM/UART port | `/dev/cu.usbserial-A5069RR4` |
| Mac-side USB interface | `0403:6001`, FT232R USB UART, serial `A5069RR4` |
| Target chip | ESP32-S3 revision v0.2 |
| Target MAC | `cc:68:c7:97:50:1c` |
| Crystal | 40 MHz |
| Flash ID | Manufacturer `68`, device `4018` |
| Flash capacity/type | 16 MB, quad data lines |
| PSRAM | Octal PSRAM initialized; Arduino reports 8,386,279 heap bytes |

The Mac-side `0403:6001` interface is the verified programming connection.
It is **not** evidence that the INPA PCB enumerated on the ESP's USB host.
The ESP later independently reported the same VID/PID for the INPA PCB.

The `esp32s3-usb` environment now selects 16 MB flash, `default_16MB.csv`,
`qio_opi` memory and `BOARD_HAS_PSRAM`. These overrides apply only to the
new server environment. Final upload used:

```sh
cd firmware
~/.platformio/penv/bin/pio run -e esp32s3-usb -t upload \
  --upload-port /dev/cu.usbserial-A5069RR4
```

Upload succeeded with flash hashes verified. Firmware remains version 1.4;
the bridge and gauge wire protocols have not changed. Default DS2 remains
9600 8E1 with echo, DTR/RTS on, FTDI even-parity mapping and 2 ms latency.
No DME programming or fault clearing was performed.

## Runtime observations at 115200 baud

The final flashed build's capture showed:

```text
MSLink bridge fw 1.4
board: ESP32-S3 rev 0, flash 16777216 bytes, PSRAM 8386279 bytes (8386035 free)
usb: host initialized, D+ GPIO20 / D- GPIO19; waiting for cable
web: Wi-Fi "MSLink" started, IP 192.168.4.1, channel 1
web: HTTP :80, WebSocket :81
gauge: ESP-NOW ready, channel 1, STA MAC CC:68:C7:97:50:1C
ble: MSLink advertising started
```

Arduino's revision field above reports `0`; esptool resolved v0.2 separately.
The PSRAM figure is the allocator's usable heap, rather than the physical
8 MB chip capacity. This confirms initialization, not an exhaustive RAM test.

No `usb: cable` line appeared in the initial 50-second observation. No ECU replies
are expected on this bench. Without an adapter, automatic ident is skipped;
that is not a DS2 firmware failure.

Additional USB enumeration, configuration and transfer-failure diagnostics
were built and flashed successfully. A monitor was interrupted by loss of
the serial device during the owner's physical power investigation. After
reconnection, the final build booted successfully with the output above.
That capture also ended when the Mac serial device disappeared; continuous
power/connection stability is therefore still unverified.

## Successful recheck

The first follow-up read logged `HUB: Root port reset failed`. After a
server reset, the 25-second capture on COM/UART at 115200 baud showed
the following without a firmware change.

```text
usb: enumerated 0403:6001 at address 1
usb: configured 9600 8E1, DTR/RTS on
usb: cable 0403:6001, adapter code 1
dme: no ident reply (err 3), retry in 5 s
```

The last line appeared four times. With echo checking enabled by default,
the read-only ident request passed echo comparison and timed out waiting
for the reply header. This is expected without an ECU. The capture does
not establish what powered the PCB or whether a reset was necessary.

## Subsequent server reset test

At 115200 baud the initial 6-second capture and three RTS resets (9, 9 and
13 seconds of observation) each showed USB host initialization, Wi-Fi AP
startup, BLE advertising and ESP-NOW peer setup. USB stayed at
`waiting for cable` throughout. No hub errors, VID/PID or ident attempts
appeared. The FTDI power and wiring state during this run is unknown.
These resets did not power-cycle the entire installation.

A later check at 115200 baud on the same COM/UART port showed the same
result for 16 seconds and again for 15 seconds after an RTS reset. The
server MAC matched. No hub errors, adapter detection or DS2 attempts
appeared. The FTDI supply voltage during this check is unknown.

On the next check, the host waited for 13 seconds without enumerating.
During the 14-second capture after an RTS reset it enumerated `0403:6001`
at address 1, configured 9600 8E1 with DTR/RTS on and reported adapter 1.
One ident reached error 3. The capture cannot establish whether the reset
or a physical change enabled detection.

## Test status

| Test | Result / next step |
|---|---|
| USB host stack | Initialized in the captured run |
| INPA FTDI enumeration | Latest reset test confirmed `0403:6001`, adapter 1, 9600 8E1 again. Detection has been intermittent. |
| ESP32 5V pin | Owner measured about 5 V with the INPA PCB disconnected and about 1 V with it connected. Voltage at the PCB's USB pads still needs confirmation. |
| Wi-Fi AP | Firmware reports successful AP start, channel 1, 192.168.4.1 |
| Dashboard / WebSocket | Not verified end to end; Mac remained on 192.168.1.x and HTTP timed out via its router |
| BLE | Firmware reports advertising start; Mac Bluetooth is off, so no external GATT test completed |
| ESP-NOW | Init and broadcast peer registration succeeded; delivery and receiver display unverified |
| DS2 / live gauge values | Ident reached the reply wait four times. Actual replies and live values need the ECU. |

The owner chose to test Wi-Fi and BLE from a phone. Pending checks are to join
**MSLink** / **mslink123**, open **http://192.168.4.1**, check Bridge status,
and test BLE discovery and PING with the app or a BLE diagnostic client.
Gauge buttons exercise control broadcasts without ECU values; the serial
log reports when a control broadcast is queued. A queued broadcast does not
prove reception by another board.

## Earlier USB failure

The server later logged the following during monitoring at 115200 baud.

```text
E (20539) HUB: Bad transfer status 1: CHECK_SHORT_DEV_DESC
E (20539) HUB: Stage failed: CHECK_SHORT_DEV_DESC
E (20909) HUB: Root port reset failed
```

The Mac then lost the COM/UART device. The [ESP-IDF enumeration sequence](https://github.com/espressif/esp-idf/blob/v4.4.7/components/usb/hub.c#L67-L85)
places this failure before the full descriptor read. No VID/PID was logged.
The wiring and power state at that instant are unknown. The later successful
capture did not establish which supply was used.

## USB-C power check

The owner measured 5 V through the original USB-A cable and 0 V through
USB-C, using the MacBook in both cases. The owner tried both a cut male
cable and a female socket. Missing CC pull-downs are plausible but unconfirmed.
The earlier 5 V to 1 V drop on the ESP header remains a separate observation.

Photos IMG_4966 and IMG_4967 show a covered connector with red and black
leads. No CC contacts or resistors are visible. With both boards disconnected
and bare ends kept apart, measure DC voltage across the leads using a known
working A-to-C cable and USB-A source, then a working C-to-C cable from
the Mac. Flip the plug at the socket and repeat. If only A-to-C supplies
5 V, suspect CC detection. No resistor belongs across the power leads.

For a passive USB-C power input, a receptacle needs a separate 5.1 kΩ
resistor to GND on each of CC1 and CC2. A captive USB-C plug uses one
5.1 kΩ resistor on CC (A5). Identify the cut cable before reusing it.
An A-to-C cable normally has a 56 kΩ pull-up inside the C plug. A cut
C-to-C cable may leave CC floating. Checking CC1 and CC2 individually to
GND requires access to the contacts, for example via a passive test breakout.
See the [USB Type-C specification](https://e2e.ti.com/cfs-file/__key/communityserver-discussions-components-files/196/USB-Type_2D00_C-Spec-R2.4-_2D00_-October-2024.pdf).

## Separate USB supply test

The owner reported that the INPA PCB powered up with just 5 V and ground
from a regular USB supply. The resistance check gave no usable reading.
The voltage drop with the ESP header remains unexplained. Check the original
lead connections, solder joints and board power path before reusing that header.

1. With both supplies off, disconnect the ESP32's 5V lead. Connect the ESP
   and FTDI only through common GND, GPIO20 to D+ and GPIO19 to D−.
2. Connect the separate USB supply's 5 V and GND to the FTDI USB VBUS and
   GND pads. Leave its data wires isolated. Keep the two 5 V outputs separate.
   Leave vehicle-side KL15 disconnected for this test.
3. Power the ESP from Mac COM/UART first. Start monitoring at 115200 baud,
   then power the FTDI. Check VBUS at the FTDI pads under load and watch
   for enumeration, adapter configuration and the cable-ready message.
4. Turn off FTDI power before powering down the ESP to avoid feeding an
   unpowered host through the USB data lines. See the [FT232R datasheet,
   section 6.2](https://www.ftdichip.com/Support/Documents/DataSheets/ICs/DS_FT232R_V212.pdf#page=24).

Check repeatability across cold starts, FTDI reconnect, phone PING and
gauge control reception. In
the vehicle, verify switched power fully turns both sides off, then test
MS42 identification and live values with ignition on.

## Build checks and changes

All six existing environments were attempted:

| Environment | Result |
|---|---|
| `esp32dev` | Pass |
| `esp32c3` | Local toolchain failure: `Bad CPU type in executable`, Error 126 |
| `esp32s3` | Pass |
| `esp32s3-usb` | Pass, flashed only to the verified new server |
| `esp32s3-usb-display` | Pass, build only |
| `gauge` | Pass, build only |

The C3 failure matches the pre-existing Mac toolchain problem documented in
`CLAUDE.md`; no C3 firmware regression was established. `git diff --check`
passes. Changes correct the server's memory configuration, add startup/USB
diagnostics and resource checks, and update the hardware/role instructions.
Display source, packet formats, DS2 byte maps and DS2 transaction timing were
left unchanged. Nothing was committed or pushed.
