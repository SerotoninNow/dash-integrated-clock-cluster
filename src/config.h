#pragma once

// ---------- I2C / MCP23017 ----------
#define I2C_SDA        22
#define I2C_SCL        27
#define I2C_FREQ       400000
#define MCP_ADDR       0x27   // this board has A0-A2 high

// ---------- Touch (XPT2046, own SPI bus) ----------
#define TOUCH_CLK      25
#define TOUCH_MOSI     32
#define TOUCH_MISO     39
#define TOUCH_CS       33
#define TOUCH_IRQ      36
// Raw-to-screen mapping. If taps land in the wrong place, set TOUCH_DEBUG 1,
// watch the serial monitor while tapping the corners and adjust these.
#define TOUCH_X_MIN    200
#define TOUCH_X_MAX    3700
#define TOUCH_Y_MIN    240
#define TOUCH_Y_MAX    3800
#define TOUCH_DEBUG    0

// ---------- Steppers (28BYJ-48, half-step, 4096 steps/rev) ----------
#define STEP_US_START     4000   // first/last step interval (slow = quiet start/stop)
#define STEP_US_MIN       1500   // cruise interval (~10 RPM)
#define RAMP_US_PER_STEP  50     // interval change per step while ramping
// Gear backlash compensation: needles always approach a target from below
// by overshooting this many half-steps when moving down. 0 disables.
#define BACKLASH_STEPS    20

// ---------- Clock ----------
// Hour needle: 1 = 12 h (zero = 12 o'clock, full = 12 o'clock again; at noon and
// midnight the needle sweeps back to zero the way it came), 0 = 24 h.
#define HOUR_12H          1
// Fuel gauge: 0 = day of week (Sun at E, Sat at F), 1 = date of month (1 at E, 31 at F)
#define FUEL_SHOWS_DATE   0

// ---------- Bluetooth (phone web app) ----------
// UUIDs must match web/index.html
#define BLE_NAME          "Gauge Clock"
#define BLE_SVC_UUID      "6e3a0001-5c1b-4b8e-9f3d-2a7c1e0b9d41"
#define BLE_CMD_UUID      "6e3a0002-5c1b-4b8e-9f3d-2a7c1e0b9d41"
#define BLE_STATUS_UUID   "6e3a0003-5c1b-4b8e-9f3d-2a7c1e0b9d41"
