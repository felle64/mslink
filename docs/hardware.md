# MSLink bridge hardware

iPhones cannot drive a USB K+DCAN cable: iOS has no USB-serial drivers, and
DriverKit only exists on iPadOS. So the phone talks BLE to an ESP32, and the
ESP32 talks to the K-line, either through your existing K+DCAN cable
(ESP32-S3 as USB host) or through a K-line transceiver chip.

```
 OBD-II (car)                    bridge                               phone
 ┌───────────┐   12 V    ┌───────────────┐ 5 V  ┌────────────┐  BLE  ┌────────┐
 │ 16  +12 V ├──────────►│ buck 12→5 V   ├─────►│ ESP32      │◄─────►│ MSLink │
 │ 4/5  GND  ├───────────┤               │      │            │       │  app   │
 │ 7  K-line ├─────┐     └───────────────┘      │ GPIO17 TX  │       └────────┘
 └───────────┘     │     ┌───────────────┐      │ GPIO16 RX  │
                   └────►│ L9637D        │◄────►│ (via level │
                         │ K-line xcvr   │      │  shifter)  │
                         └───────────────┘      │ GPIO34 ADC │◄── 12 V via 100k/22k
                                                └────────────┘
```

## Option A: ESP32-S3 + your existing K+DCAN USB cable (no soldering)

### Current installation: separate server and receiver (2026-12-25)

The new N16R8 runs `esp32s3-usb` (16 MB quad flash, 8 MB octal PSRAM).
The existing round-display board is the ESP-NOW receiver (`gauge`). A board
still running the old combined `esp32s3-usb-display` build must be changed to
`gauge` before it can receive the separate server; do not flash it as part of
server work. Both use Wi-Fi channel 1 by default.

The OBD connector daughterboard has been removed from the INPA cable; the
original FTDI USB interface and K-line transceiver PCB remain. Direct USB:

| ESP32-S3 server | FTDI PCB USB side |
|---|---|
| GPIO20 | D+ |
| GPIO19 | D- |
| GND | USB ground |
| Verified regulated 5 V supply | USB VBUS |

Flash/monitor via the separate COM/UART port; leave native USB disconnected
from the Mac when the FTDI is wired to GPIO19/20. Verify 5 V at the FTDI's
VBUS-to-USB-ground pads with a meter. The GPIOs do not supply VBUS. Only
bridge a board's VBUS solder jumper after verifying its actual supply path.

The owner's retained INPA PCB **vehicle-side nine-pin connector** map
(these are PCB connector positions, not OBD socket pin numbers):

| PCB pin | Signal |
|---|---|
| 1 | OBD 1 |
| 2 | CAN High |
| 3 | CAN Low |
| 4 | Ground |
| 5 | Fused ignition-switched 12 V (KL15) |
| 6 | L-line |
| 7 | K-line |
| 8 | OBD 2 |
| 9 | OBD 10 |

Final power comes from ignition-switched KL15: fused 12 V to the PCB's
vehicle power input, and a regulated 12-to-5 V supply for the ESP32 and USB
VBUS, with common ground. Do not use permanent battery power for this
installation. USB VBUS must not receive KL15's 12 V. Verify the switched
source and converter output physically before connecting them. The firmware
continues to use MS42 DS2 on K-line at 9600 8E1; it does not use CAN or L-line.

Bench testing has no ECU attached: missing echo/ident is expected. USB host
enumeration must still be checked independently of ECU communication. See
`bench-test-2026-12-25.md` for results and remaining physical checks.

### Original intact-cable arrangement (reference)

The quickest way onto a real car, using the same cable mslive used:

```
OBD ── K+DCAN cable ──USB-A── OTG adapter ──USB-C── ESP32-S3 (native USB port)
                                                     │ 5Vin ◄── 12→5 V buck ◄── OBD pin 16
                                                     └─ BLE ──► iPhone
```

* **Board:** any ESP32-S3 DevKitC-1 style board with two USB-C ports
  (e.g. ESP32-S3-WROOM-1 N16R8). The S3 can be a USB host; the classic
  ESP32 and the C3 cannot.
* **Cables supported:** FTDI (FT232), CH340/CH341 and CP210x, which covers
  nearly every K+DCAN cable. Check yours with `lsusb` on Linux: vendor
  `0403` = FTDI, `1a86` = CH340, `10c4` = CP210x.
* **Native USB power varies by board.** The [Espressif DevKitC-1 v1.0](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s3/esp32-s3-devkitc-1/user_guide_v1.0.html)
  needs external peripheral power. Check the exact board schematic and
  verify VBUS under load before relying on a clone's native port. The old
  board's `IN-OUT` jumper instructions do not establish the new board's wiring.
* **Which port is which:** one USB-C port goes to a USB-serial chip
  (flashing and monitor); the other is the S3's native USB, which is where
  the cable goes. Check the board's labels.
* **Power in the car:** for the current installation, use fused switched
  KL15 into the 12→5 V buck, then `5Vin`/GND and USB VBUS. The original intact
  cable took its vehicle-side supply from permanent OBD pin 16.
* **Pins to leave alone on N16R8 boards:** GPIO 19/20 (USB), 35–37 (PSRAM).
  The RGB LED is GPIO 48 (38 on some boards: change `LED_PIN`).
* Optional OBD voltage sense: 100k/22k divider into GPIO 4.
* On cars with the round 20-pin under-hood socket, use the switch on the
  cable (it bridges pins 7 and 8), same as with INPA.

The firmware sets the cable to 9600 8E1 with DTR and RTS on, like pyserial
did, and lowers the FTDI latency timer to 2 ms. LED: blue blink = waiting for
the phone, steady red = no cable found, green flicker = K-line traffic. The
app's Setup tab shows which cable the bridge found.

Very old CH340 chips (version below 0x30) cannot switch to even parity, and
DS2 then fails with echo or checksum errors. FTDI cables are the safest bet.

```bash
pio run -e esp32s3-usb -t upload   # through the UART USB-C port
```

## Option B: L9637D transceiver (small permanent dongle)

### Parts

| Part | Notes |
|---|---|
| ESP32 DevKit (WROOM-32), ESP32-C3 SuperMini or ESP32-S3 | Firmware targets `esp32dev`, `esp32c3`, `esp32s3` (S3 pins: RX 18, TX 17) |
| L9637D K-line transceiver (SOIC-8) | MC33290 or Si9243 also work, with a different pinout |
| 510 Ω resistor | K-line pull-up to +12 V (the ISO 9141 tester pull-up) |
| BSS138 2-channel level shifter | The L9637D runs on 5 V, and ESP32 pins are 3.3 V only |
| MP1584 / mini-360 buck module | 12 V → 5 V; set it to 5.0 V **before** connecting the ESP32 |
| 100 kΩ + 22 kΩ | OBD voltage sense divider into the ADC pin |
| 1N5819 / SS34 diode | Reverse-polarity protection on the 12 V input |
| OBD-II male plug | |
| Switch or jumper between OBD pins 7 and 8 | Only for cars with the round 20-pin connector under the hood (see below) |

### L9637D wiring

| L9637D pin | Connect to |
|---|---|
| 1 RX | level shifter HV1 → LV1 → ESP32 RX (GPIO16; C3: GPIO20) |
| 2 LO | not connected |
| 3 VCC | 5 V |
| 4 TX | level shifter HV2 ← LV2 ← ESP32 TX (GPIO17; C3: GPIO21) |
| 5 GND | ground |
| 6 K | OBD pin 7, plus a 510 Ω pull-up to VS |
| 7 VS | +12 V after the diode |
| 8 LI | not connected |

The L9637D echoes every byte it sends onto RX. The firmware reads that echo
back and compares it before it waits for the DME, which is the same trick
mslive used with the K+DCAN cable. If your transceiver does not echo, turn
"Transceiver echoes TX" off in Setup.

## BMW specifics

* The DME is at DS2 address `0x12`, at 9600 baud 8E1.
* **Cars with the round 20-pin diagnostic socket under the hood** (E36, and
  E46 / E39 / E38 built before about 09/2000): the K-line only reaches the
  OBD port when pins 7 and 8 are bridged. That is what the switch on a
  K+DCAN cable does. Fit a switch, and leave it open on later cars.
* Live data is a poll, with the ignition on or the engine running. The firmware
  never writes to the DME. On its own it only sends the two read-only requests
  for the gauge feed (see below).

* **Which DME is it?** On the first Start, the app sends the ident request
  `12 04 00 16`. The reply starts with the 7-digit part number in ASCII. The
  app knows these numbers, taken from the battery-byte table of the
  [handmade0octopus/ds2](https://github.com/handmade0octopus/ds2) library:

  | Part numbers | DME | Battery byte |
  |---|---|---|
  | 1429764, 1430844, 7526753, 7500255 | MS42 | `resp[23] / 10` |
  | 7511570, 7519308, 7545150, 7551615 | MS43 | `resp[25] / 10` |

  For MS42 or MS43 it switches to the matching profile. A custom profile you
  picked yourself is never replaced.

### Hidden install behind the dash (E46, X11175)

For a bridge that stays in the car, tap the black 26-pin X11175 connector
instead of the OBD port:

| Pin | Signal | Wire colour |
|---|---|---|
| 1 | Ground | brown/black |
| 5 | Ignition power | green/blue |
| 6 | Radio power | violet/yellow |
| 9 | CAN high | yellow/red |
| 10 | CAN low | yellow/brown |
| 25 | Diag-bus (K-line) | white/violet |

Use pin 25 as the K-line. Then remove pin 16 from the OBD socket's flap: that
is the single pin in the row by itself, not one of the pair. After that the
device only works while the OBD flap is closed. Feed the bridge from pin 5,
not pin 6, so it turns off with the ignition.

## Web page over Wi-Fi

The bridge also runs a Wi-Fi access point, so a phone can use it from a
browser. You don't need the iOS app for this, and Safari has no Web Bluetooth
anyway.

* Network: **MSLink**, password `mslink123`. iOS warns that the network has no
  internet; stay connected anyway.
* Page: **http://192.168.4.1**, or http://mslink.local.
* Port 81 is a WebSocket that carries the same binary messages as BLE.
* The AP stays on channel 1, so the ESP-NOW gauge keeps working.
* For bench tests on home Wi-Fi, build with
  `-DMSLINK_STA_SSID=\"name\" -DMSLINK_STA_PASS=\"pass\"`. The bridge
  then also joins your network, and its IP is printed on the serial monitor.
  The AP then moves to your router's channel, so the gauge only keeps working
  if the router is on channel 1.

## Feeding the round gauge (ESP-NOW)

The bridge also broadcasts live values over ESP-NOW, in the same packet format
as `bmw_esp/check_rpm.ino`, so the round gauge (`firmware/src/gauge/`, env `gauge`) picks them up
with no CAN sniffer needed:

| ID | Value |
|---|---|
| `0x316` | rpm × 6.4 in bytes 2–3 (as on CAN) |
| `0x329` | coolant raw in byte 1 (as on CAN) |
| `0x80000001` | battery, millivolts |
| `0x80000002` | oil temp, int16 tenths of °C |
| `0x80000003` | intake air, int16 tenths of °C |
| `0x80000010` | gauge control: `[screen][flags][seq]`. Screen 0 classic needle, 1 digital, 2 rpm; flags bit 0 = demo |

How it works:

* At power-up the bridge asks for the DME's ident. It feeds the gauge only for
  a known MS42 part number, because the byte map of other DMEs isn't checked.
  With the car off it tries again every 5 s.
* While the phone isn't streaming, the bridge polls `12 05 0B 03 1F` itself,
  about 5 times a second. This is the only thing it ever sends on its own, and
  it's read-only.
* While the phone streams, the bridge reuses the phone's replies.
* The bridge and the gauge must stay on the same Wi-Fi channel. Both default
  to channel 1, because neither joins a network.
* To turn the feed off, remove `-DMSLINK_GAUGE_FEED` from `platformio.ini`.
* **Gauge screens** (firmware 1.4): the web page's Live tab has *Classic* and
  *Digital* and *RPM* buttons. They send the bridge a GAUGE message (`0x06 [screen][flags]`),
  and the bridge repeats it to the gauge every 500 ms as `0x80000010`. The gauge
  acts only when `seq` changes, so its BOOT button still works: a short press
  switches the screen, and holding it for 1 s turns the demo on or off. The gauge
  remembers the screen across power cycles.
* **Demo**: the web page's Demo button also starts the gauge's own demo, a
  made-up warm-up loop marked DEMO on screen. It stops when the page closes or
  the bridge's heartbeat stops for 5 s.

## Flashing the firmware

```bash
pip install platformio
cd firmware
pio run -e esp32dev -t upload      # or: -e esp32c3, -e esp32s3, -e esp32s3-usb
pio device monitor
```

The bridge advertises as **MSLink**. The LED blinks while it waits, and
flickers on each K-line transaction.

## Status

MS42 identification and live values worked in the car with the previous
combined-board setup. The separate N16R8 server is now being bench tested;
see `bench-test-2026-12-25.md`. The optional OBD ADC requires a wired voltage
divider; a floating ADC reading is not a valid vehicle-voltage measurement.
