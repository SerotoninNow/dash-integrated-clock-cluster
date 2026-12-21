# Gauge Clock: Project Handoff

A clock built from a salvaged car dash cluster (faceplate part no. FS-0386-002). Three gauge needles (tach, speedo, fuel faces) are driven by 28BYJ-48 steppers to show time and, if possible, the date. A CYD (Cheap Yellow Display, ESP32-2432S028) is both the controller and the touchscreen UI for setting and adjusting time/date.

Hardware decisions are final (see below). The work now is the firmware.

## Hardware

| Part | Notes |
|---|---|
| CYD (ESP32-2432S028) | Controller + 2.8" ILI9341 touchscreen (XPT2046 touch) |
| 3× 28BYJ-48 (5 V) + ULN2003 boards | One per gauge face, replacing the original air-core motors |
| MCP23017 I/O expander | Drives all 12 stepper lines over I²C |
| 5 V 2 A adapter | Powers CYD + all three ULN2003 boards, common ground |

No homing switches. MCP23017 pins B4–B7 are left free in case they get added later.

The cluster's built-in segment LCD is **not** being used (custom glass, no datasheet).

## Wiring / Pin map

| From | To |
|---|---|
| CYD GPIO 22 | MCP23017 SDA |
| CYD GPIO 27 | MCP23017 SCL |
| MCP23017 A0–A3 | Stepper 1 ULN2003 IN1–IN4 |
| MCP23017 A4–A7 | Stepper 2 ULN2003 IN1–IN4 |
| MCP23017 B0–B3 | Stepper 3 ULN2003 IN1–IN4 |
| MCP23017 B4–B7 | Spare (future homing switches) |

MCP23017 address is 0x27 (found by I²C scan; A0–A2 high). Set in `src/config.h`.

CYD notes: the touch controller (XPT2046) is on its own SPI bus (CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36), separate from the display. The backlight is GPIO 21. Don't reuse those pins.

## Firmware requirements

1. **Needle control**
   - 28BYJ-48 is about 2048 steps/rev in full-step mode (4096 half-step). Half-step gives smoother motion.
   - Write the coil patterns to the MCP23017 port registers (one I²C write per step for a port is fine).
   - **De-energize all coils after every move** (heat/power). The gearing holds position.
   - Moves happen roughly once a minute, so speed isn't critical. Keep motion smooth and quiet.
2. **Position tracking (no homing hardware)**
   - Track each needle's absolute step position in software.
   - Save positions to flash (ESP32 `Preferences`/NVS) after each move. Minimize wear, e.g. only write when a move completes.
   - On boot, restore the saved positions.
3. **Zero / calibration screen (touch UI)**
   - First-run and on-demand: per-needle jog buttons (fine/coarse) to bring each needle to its zero mark, then "Set zero."
   - Also calibrate each face's full-scale point (the sweep angle differs per face; measure it, don't assume).
4. **Timekeeping**
   - Set time/date from the touchscreen.
   - Optional: NTP over WiFi when available. A battery-backed RTC isn't fitted; keep that in mind for power loss (prompt to re-set the time if NTP is unavailable).
5. **Main screen**
   - Show digital time/date plus buttons to get to set-time and calibration screens.

## Open questions (ask the user)

- Which face shows what? e.g. hours on tach, minutes on speedo, date/day on fuel. The faces have different sweep angles and scales.
- 12 h or 24 h? Should the hour needle move continuously or jump?
- WiFi/NTP wanted, or touchscreen-only?

## Suggested stack

- PlatformIO (Arduino framework), board `esp32dev`
- Display: `TFT_eSPI` (with the CYD setup) or `LovyanGFX`; touch: `XPT2046_Touchscreen`
- Optional UI: LVGL
- `Adafruit MCP23017` library (or raw `Wire` register writes)
- `Preferences` for NVS

## Dev environment

The user is on CachyOS (Arch-based Linux). Serial port is likely `/dev/ttyUSB0` (CH340); the user may need to be in the `uucp` group.

## Working style

The user prefers short, simple answers unless more detail is needed.

## Decisions (2026-11-26)

- Tach = hours (12 h since 2026-12-20, `HOUR_12H` in `config.h`; zero and full are both 12 o'clock, and at noon/midnight the needle sweeps back to zero the way it came; moves a little every minute), speedo = minutes, fuel = day of week (Mon=E, Sun=F; `FUEL_SHOWS_DATE` in `src/config.h` switches to date of month).
- No WiFi/NTP. Time-set and calibration from a phone over BLE via a Web Bluetooth page (no Android app: APK changes). Touchscreen UI kept as fallback.
- The CYD mounts about 1" behind the empty segment-LCD window, which is 2" x 0.5". That exposes roughly 282 x 70 px head-on; a 10 degree viewing angle shifts the view about 25 px. Content still undecided.

## Firmware status

- `src/Needles.*`: half-step driver over raw MCP23017 writes, accel ramp, backlash overshoot, only one motor energized at a time (the ULN2003s are fed from the CYD's VIN), coils off after each move, NVS save at move end plus a "moving" flag (power loss mid-move forces recalibration).
- `src/main.cpp`: main / set-time / calibrate screens (TFT_eSPI + XPT2046), plus phone command handling (`handleCommand`, `buildStatus`).
- `src/Remote.*`: NimBLE peripheral "Gauge Clock". Write text commands to CMD char; STATUS char notifies `time,tv,busy,lost,cal|pos,zero,fullSet,full,rev x3|msg`. UUIDs in `config.h` must match `web/index.html`.
- `web/`: Web Bluetooth page (installable PWA), live at https://serotoninnow.github.io/dash-integrated-clock-cluster/ — auto-deploys from `web/` on push to main (`.github/workflows/pages.yml`). Repo: https://github.com/SerotoninNow/dash-integrated-clock-cluster Works in Chrome on Android/desktop; iPhone needs the Bluefy app.
- Phone sends local wall-clock time as epoch (device runs TZ=UTC). Calibration from phone pauses clock-driven needle moves until Done or disconnect.
- Web page style: Windows 95 look with the W95FA font (SIL OFL, bundled in `web/fonts/`). Needles are labelled left / center / right on the page. Time always syncs on connect.
- No Reverse button on the phone: if a needle reaches full scale with "-", `Needles::setFull` flips that motor's direction automatically. The touchscreen still has Reverse.
- Hardware: CYD, MCP23017 at 0x27, phone BLE and the Hours motor confirmed working (2026-11-28). Minutes and Day motors, needles and calibration not yet tested.
