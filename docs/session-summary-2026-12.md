# MSLink session summary (December 2026)

> Historical notes. See the [shared handoff](../AGENTS.md) for the current
> setup. The new N16R8 runs the server and the original board keeps the display.

## Where things stand

- The bridge and the gauge run together on the one ESP32-S3 (env
  `esp32s3-usb-display`, firmware 1.4). It reads the MS42 (part 7500255) in
  the car.
- **Open problem:** if the K+DCAN cable stays in the OBD socket while the car
  is off, the bridge doesn't detect the cable at the next start. Pulling it out
  of the OBD socket fixes it. Until there's a hardware fix, unplug it when
  parking.
- **Not committed:** one CLAUDE.md note about that cable problem.

## What was done

### 1. Gauge display (commit `9819a85`)

- The bridge-only env was flashed onto the board with the display by mistake,
  which turned the screen black. Fixed by moving the gauge code into this repo
  and adding a one-board env, `esp32s3-usb-display`.
- The board has no PSRAM. To stop the sluggish redraws and flicker, the moving
  parts are drawn smoothed in two small RAM buffers and sent to the screen in
  one go.
- Three screens:
  - **Classic:** styled after the Sorek gauge pod, with the owner's
    calibration (30 / 60 / 95–102 / 107 / 110 / 120), oil and battery
    readouts, and coolant colours: blue below 60, yellow from 107, red
    from 115.
  - **Digital:** coolant, oil, intake air and battery in white digits, with no
    grey segments behind them.
  - **RPM:** a ring gauge with the rpm and speed.
- Screens are switched with the web page's Classic / Digital / RPM buttons or
  the BOOT button (hold it for demo mode). The web page's Demo button replays a
  real MS42 log.

### 2. CLAUDE.md for a new laptop (commit `71d6133`)

Setup, ports, the `pio` path, power in the car, quirks and next steps, so
another machine can pick up from here.

### 3. "DME does not respond" (commit `8d931bf`)

- **Cause:** a firmware bug. The firmware set the FTDI cable to odd parity
  instead of even, and the DME ignores frames with the wrong parity. The cable
  still echoed every request back, which hid the problem.
- **Proof:** with the cable on the Mac, odd parity got only the echo and even
  parity got the DME's answer.
- **Result:** after the fix the board prints
  `dme: part 7500255, MS42, gauge feed on` in the car.

### 4. Cable stops working after the car has been off

- **Cause:** OBD pin 16 is always live, so the cable's OBD side stays powered
  while the ESP, and with it the cable's USB chip, is off. The chip is left
  half-powered and stuck.
- **Symptom in the log:** `HUB: Stage failed: CHECK_SHORT_DEV_DESC` and no
  `usb: cable` line.
- **Tests on 2026-12-19:**
  - replugging the cable's USB end: still stuck (9 tries)
  - replugging the OBD end: works straight away
- **Conclusion:** firmware can't fix this; it needs a hardware change.

## Options for the cable problem

1. **For now:** unplug the cable from the OBD socket when parking.
2. **OBD extension with an on/off switch** on pin 16. No wiring, but it has
   to be switched by hand.
3. **Automatic:** an adapter that feeds the cable's pin 16 from OBD pin 1,
   which should be ignition-switched on BMWs. Measure it first: about 12 V at
   key position 2, 0 V with the key out.
4. **Open the cable:**
   - **A:** tap the K-line behind the dash and power the cable's board from an
     ignition-switched wire. No firmware change needed.
   - **B:** remove the USB chip and wire the cable's K-line chip straight to
     the ESP on GPIO 17/18. Check the voltage first (ESP pins take 3.3 V max),
     power it from ignition, and add a pull-up on the ESP's transmit line.
     This needs a new firmware env.

## Next steps

- **Cable fix:** photograph both sides of the cable's board to identify the
  chips and where to connect.
- **Road speed:** record a drive at a few steady speeds (web page: Live →
  Start → Record → Save log) to find the byte that tracks the speedometer.
- **iOS app:** add the gauge screen buttons.
- **Second board** (updated 2026-12-25) — `esp32s3-usb` on the new N16R8,
  `gauge` on the original display board.
- **Commit** the CLAUDE.md note about the cable problem.
