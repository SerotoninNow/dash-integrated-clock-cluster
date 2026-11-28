#include "Needles.h"
#include "config.h"
#include <Wire.h>
#include <Preferences.h>

namespace {

// MCP23017 registers (IOCON.BANK = 0, sequential addressing)
const uint8_t REG_IODIRA = 0x00;
const uint8_t REG_IODIRB = 0x01;
const uint8_t REG_GPPUB  = 0x0D;
const uint8_t REG_OLATA  = 0x14;   // OLATB (0x15) follows

// Half-step coil sequence, bit0..3 = IN1..IN4
const uint8_t HALF_STEP[8] = {0b0001, 0b0011, 0b0010, 0b0110,
                              0b0100, 0b1100, 0b1000, 0b1001};

const uint8_t STATE_VERSION = 1;
const uint8_t CAL_VERSION   = 1;

struct Motor {
  int32_t  pos = 0;
  int32_t  target = 0;
  int32_t  finalTarget = 0;   // used after a backlash overshoot
  bool     hasFinal = false;
  bool     moving = false;
  uint8_t  coils = 0;
  uint32_t stepsDone = 0;
  uint32_t nextAt = 0;
};

struct SavedState {
  uint8_t version;
  uint8_t moving;             // 1 = a move was in progress (power loss detection)
  int32_t pos[NEEDLE_COUNT];
};

struct SavedCal {
  uint8_t version;
  NeedleCal c[NEEDLE_COUNT];
};

Motor     motors[NEEDLE_COUNT];
NeedleCal cals[NEEDLE_COUNT];
Preferences prefs;
bool wasBusy = false;
bool lostFlag = false;
bool movingSaved = false;
uint8_t rezeroed = 0;         // needles zeroed since boot (bitmask)

void writeReg(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MCP_ADDR);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

int readReg(uint8_t reg) {
  Wire.beginTransmission(MCP_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission() != 0 || Wire.requestFrom(MCP_ADDR, 1) != 1) return -1;
  return Wire.read();
}

void writePorts() {
  uint8_t a = motors[0].coils | (motors[1].coils << 4);
  uint8_t b = motors[2].coils;          // B4-B7 are inputs, value ignored
  Wire.beginTransmission(MCP_ADDR);
  Wire.write(REG_OLATA);
  Wire.write(a);
  Wire.write(b);
  Wire.endTransmission();
}

uint8_t phaseFor(uint8_t n) {
  int32_t p = cals[n].reversed ? -motors[n].pos : motors[n].pos;
  return HALF_STEP[((p % 8) + 8) % 8];
}

uint32_t intervalFor(uint32_t done, uint32_t remaining) {
  uint32_t k = min(done, remaining);
  int32_t us = STEP_US_START - (int32_t)(k * RAMP_US_PER_STEP);
  return max(us, (int32_t)STEP_US_MIN);
}

void saveState(bool moving) {
  SavedState s{STATE_VERSION, (uint8_t)(moving || lostFlag), {}};
  for (int i = 0; i < NEEDLE_COUNT; i++) s.pos[i] = motors[i].pos;
  prefs.putBytes("state", &s, sizeof(s));
}

void saveCal() {
  SavedCal c{CAL_VERSION, {}};
  memcpy(c.c, cals, sizeof(cals));
  prefs.putBytes("cal", &c, sizeof(c));
}

void startSegment(Motor& m, int32_t target) {
  m.target = target;
  m.stepsDone = 0;
  m.moving = true;
  if (m.coils == 0) m.nextAt = micros();   // energize on next update
}

}  // namespace

namespace Needles {

bool begin() {
  Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQ);
  Wire.beginTransmission(MCP_ADDR);
  if (Wire.endTransmission() != 0) return false;

  writeReg(REG_IODIRA, 0x00);   // A0-A7 outputs
  writeReg(REG_IODIRB, 0xF0);   // B0-B3 outputs, B4-B7 inputs (spare)
  writeReg(REG_GPPUB,  0xF0);   // pull-ups on spare inputs
  writePorts();                 // all coils off

  // Other chips (e.g. PCF8574 LCD adapters) can sit at this address too:
  // make sure the registers read back what was written.
  int ra = readReg(REG_IODIRA), rb = readReg(REG_IODIRB), rp = readReg(REG_GPPUB);
  bool ok = ra == 0x00 && rb == 0xF0 && rp == 0xF0;
  Serial.printf("I2C 0x%02X registers %02X %02X %02X: %s\n", MCP_ADDR, ra & 0xFF, rb & 0xFF,
                rp & 0xFF, ok ? "MCP23017 OK" : "NOT an MCP23017 / bad wiring");
  if (!ok) return false;

  prefs.begin("gclock", false);

  SavedCal c{};
  if (prefs.getBytes("cal", &c, sizeof(c)) == sizeof(c) && c.version == CAL_VERSION)
    memcpy(cals, c.c, sizeof(cals));
  else
    memset(cals, 0, sizeof(cals));

  SavedState s{};
  if (prefs.getBytes("state", &s, sizeof(s)) == sizeof(s) && s.version == STATE_VERSION) {
    for (int i = 0; i < NEEDLE_COUNT; i++) motors[i].pos = motors[i].target = s.pos[i];
    lostFlag = s.moving;
  }
  return true;
}

void update() {
  uint32_t now = micros();
  bool dirty = false;

  // One needle at a time, to limit the current drawn through the CYD: finish
  // the energized motor before starting the next one waiting.
  int active = -1;
  for (int i = 0; i < NEEDLE_COUNT; i++) {
    if (motors[i].coils) { active = i; break; }
    if (active < 0 && motors[i].moving) active = i;
  }

  for (int i = 0; i < NEEDLE_COUNT; i++) {
    Motor& m = motors[i];
    if (i != active || !m.moving || (int32_t)(now - m.nextAt) < 0) continue;

    if (m.coils == 0) {                         // energize current phase first
      m.coils = phaseFor(i);
      m.nextAt = now + STEP_US_START;
      dirty = true;
      continue;
    }

    if (m.pos == m.target) {
      if (m.hasFinal) {                         // backlash: now come back up
        m.hasFinal = false;
        m.target = m.finalTarget;
        m.stepsDone = 0;
        m.nextAt = now + STEP_US_START;
        continue;
      }
      m.moving = false;                         // done: release coils
      m.coils = 0;
      dirty = true;
      continue;
    }

    m.pos += (m.target > m.pos) ? 1 : -1;
    m.stepsDone++;
    m.coils = phaseFor(i);
    m.nextAt = now + intervalFor(m.stepsDone, abs(m.target - m.pos));
    dirty = true;
  }

  if (dirty) writePorts();

  bool b = busy();
  if (wasBusy && !b) {                          // every move finished: persist
    saveState(false);
    movingSaved = false;
  }
  wasBusy = b;
}

bool busy() {
  for (auto& m : motors) if (m.moving) return true;
  return false;
}

void moveTo(uint8_t n, int32_t target) {
  Motor& m = motors[n];
  int32_t current = m.moving ? (m.hasFinal ? m.finalTarget : m.target) : m.pos;
  if (target == current && !m.moving) return;

  if (!movingSaved) {                           // flag "in motion" once per batch
    saveState(true);
    movingSaved = true;
  }

  int32_t over = target - BACKLASH_STEPS;
  bool canOvershoot = BACKLASH_STEPS > 0 && target < m.pos &&
                      (!cals[n].zeroSet || over >= 0);
  if (canOvershoot) {
    m.hasFinal = true;
    m.finalTarget = target;
    startSegment(m, over);
  } else {
    m.hasFinal = false;
    startSegment(m, target);
  }
  wasBusy = true;
}

void jog(uint8_t n, int32_t delta) {
  Motor& m = motors[n];
  int32_t current = m.moving ? (m.hasFinal ? m.finalTarget : m.target) : m.pos;
  moveTo(n, current + delta);
}

void moveToFraction(uint8_t n, float f) {
  if (!cals[n].zeroSet || !cals[n].fullSet) return;
  f = constrain(f, 0.0f, 1.0f);
  moveTo(n, lroundf(f * cals[n].full));
}

int32_t position(uint8_t n) { return motors[n].pos; }
const NeedleCal& cal(uint8_t n) { return cals[n]; }

void setZero(uint8_t n) {
  if (motors[n].moving) return;
  // Shift the full mark with the zero, unless the position is untrustworthy (power loss):
  // then the old sweep is still right and must be kept.
  if (cals[n].fullSet && !lostFlag) cals[n].full -= motors[n].pos;
  if (cals[n].full <= 0) cals[n].fullSet = 0;
  motors[n].pos = motors[n].target = 0;
  cals[n].zeroSet = 1;
  rezeroed |= 1 << n;
  saveCal();
  saveState(false);
}

bool setFull(uint8_t n) {
  if (motors[n].moving || !cals[n].zeroSet || motors[n].pos == 0) return false;
  if (motors[n].pos < 0 && cals[n].fullSet) return false;   // already calibrated: likely a mis-tap
  if (motors[n].pos < 0) {
    // Needle was nudged with "-" to reach full scale: this motor turns the
    // other way. Flip its direction so full scale is positive. Negating pos
    // together with the reversed flag keeps the coil phase unchanged.
    cals[n].reversed ^= 1;
    motors[n].pos = motors[n].target = -motors[n].pos;
    saveState(false);
  }
  cals[n].full = motors[n].pos;
  cals[n].fullSet = 1;
  saveCal();
  return true;
}

void toggleReverse(uint8_t n) {
  if (motors[n].moving) return;
  cals[n].reversed ^= 1;
  cals[n].zeroSet = cals[n].fullSet = 0;      // direction flipped: old marks invalid
  saveCal();
}

bool calibrated() {
  for (auto& c : cals) if (!c.zeroSet || !c.fullSet) return false;
  return true;
}

bool positionLost() { return lostFlag; }

void clearPositionLost() {
  if (rezeroed != (1 << NEEDLE_COUNT) - 1) return;   // positions still unknown
  lostFlag = false;
  saveState(busy());
}

}  // namespace Needles
