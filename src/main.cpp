#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <Wire.h>
#include <sys/time.h>
#include <esp_system.h>
#include "config.h"
#include "Needles.h"
#include "Remote.h"

// ============================================================ hardware
TFT_eSPI tft;
SPIClass touchSpi(VSPI);
XPT2046_Touchscreen ts(TOUCH_CS, TOUCH_IRQ);

// ============================================================ time
// System time survives a software reset but not a power cut (no RTC fitted).
RTC_NOINIT_ATTR uint32_t timeMagic;
const uint32_t TIME_MAGIC = 0x7C10C4A5;

bool timeValid() { return timeMagic == TIME_MAGIC; }

void setClock(int y, int mo, int d, int h, int mi) {
  tm t{};
  t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d;
  t.tm_hour = h; t.tm_min = mi; t.tm_sec = 0;
  timeval tv{mktime(&t), 0};
  settimeofday(&tv, nullptr);
  timeMagic = TIME_MAGIC;
}

// Local wall-clock time as seconds since 1970 (the clock runs with TZ = UTC).
void setClockEpoch(time_t s) {
  timeval tv{s, 0};
  settimeofday(&tv, nullptr);
  timeMagic = TIME_MAGIC;
}

tm nowTm() {
  time_t s = time(nullptr);
  tm t;
  localtime_r(&s, &t);
  return t;
}

int hour12(int h) { return h % 12 ? h % 12 : 12; }
const char* ampm(int h) { return h < 12 ? "AM" : "PM"; }

int daysInMonth(int y, int m) {
  static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  return (m == 2 && leap) ? 29 : d[m - 1];
}

const char* DAY_NAMES[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
const char* MON_NAMES[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// ============================================================ needles <- time
int lastNeedleKey = -1;
bool remoteCal = false;   // phone is calibrating: don't drive needles from the clock

void updateNeedles(bool force) {
  if (remoteCal || !timeValid() || !Needles::calibrated() || Needles::positionLost()) return;
  tm t = nowTm();
  int key = t.tm_yday * 1440 + t.tm_hour * 60 + t.tm_min;
  if (!force && key == lastNeedleKey) return;
  lastNeedleKey = key;

#if HOUR_12H
  // 12:00 -> 11:59 runs zero to full; at 12:00 the move back to zero retraces the dial.
  Needles::moveToFraction(NEEDLE_HOUR, (t.tm_hour % 12 + t.tm_min / 60.0f) / 12.0f);
#else
  Needles::moveToFraction(NEEDLE_HOUR, (t.tm_hour + t.tm_min / 60.0f) / 24.0f);
#endif
  Needles::moveToFraction(NEEDLE_MIN, t.tm_min / 60.0f);
#if FUEL_SHOWS_DATE
  Needles::moveToFraction(NEEDLE_DAY, (t.tm_mday - 1) / 30.0f);
#else
  Needles::moveToFraction(NEEDLE_DAY, ((t.tm_wday + 6) % 7) / 6.0f);  // Mon=0 .. Sun=6
#endif
}

// ============================================================ UI helpers
struct Button {
  int16_t x, y, w, h;
  const char* label;
  uint16_t color;
  uint8_t font;
};

void drawButton(const Button& b, uint16_t color = 0) {
  uint16_t c = color ? color : b.color;
  tft.fillRoundRect(b.x, b.y, b.w, b.h, 6, c);
  tft.setTextColor(TFT_WHITE);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(b.label, b.x + b.w / 2, b.y + b.h / 2 + 1, b.font);
}

bool hit(const Button& b, int x, int y) {
  return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

void clearArea(int x, int y, int w, int h) { tft.fillRect(x, y, w, h, TFT_BLACK); }

enum Screen { SCR_MAIN, SCR_SETTIME, SCR_CALIB };
Screen screen = SCR_MAIN;
void showScreen(Screen s);

const uint16_t C_BTN    = 0x3186;  // dark grey
const uint16_t C_ACCENT = 0x041F;  // blue
const uint16_t C_OK     = 0x0400 | 0x0200;  // green
const uint16_t C_WARN   = 0xA000;  // dark red

// ============================================================ main screen
const Button btnMainSet  = {10, 182, 145, 50, "Set Time", C_ACCENT, 4};
const Button btnMainCal  = {165, 182, 145, 50, "Calibrate", C_BTN, 4};
int lastShownSec = -1;

void drawMainStatus() {
  clearArea(0, 148, 320, 28);
  tft.setTextDatum(MC_DATUM);
  const char* msg = nullptr;
  uint16_t col = TFT_YELLOW;
  if (remoteCal) { msg = "Calibrating from phone"; col = TFT_CYAN; }
  else if (Needles::positionLost()) { msg = "Power lost mid-move: recalibrate"; col = TFT_RED; }
  else if (!Needles::calibrated()) msg = "Needles not calibrated";
  else if (!timeValid()) { msg = "Time not set"; col = TFT_RED; }
  else if (Remote::connected()) { msg = "Phone connected"; col = TFT_CYAN; }
  if (msg) { tft.setTextColor(col); tft.drawString(msg, 160, 162, 2); }
}

void drawMainTime(bool force) {
  tm t = nowTm();
  if (!force && t.tm_sec == lastShownSec) return;
  lastShownSec = t.tm_sec;

  char buf[32];
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextPadding(300);
#if HOUR_12H
  // Font 7 is digits only, so AM/PM is drawn beside it in font 4.
  static int lastLen = -1;
  if (timeValid()) snprintf(buf, sizeof(buf), "%d:%02d:%02d", hour12(t.tm_hour), t.tm_min, t.tm_sec);
  else strcpy(buf, "--:--:--");
  int len = strlen(buf);
  if (force || len != lastLen) { clearArea(0, 30, 320, 62); lastLen = len; }
  tft.setTextPadding(0);
  int w = tft.textWidth(buf, 7), wa = timeValid() ? tft.textWidth("PM", 4) + 8 : 0;
  int x = (320 - w - wa) / 2;
  tft.setTextDatum(ML_DATUM);
  tft.drawString(buf, x, 60, 7);
  if (timeValid()) tft.drawString(ampm(t.tm_hour), x + w + 8, 72, 4);
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(300);
#else
  if (timeValid()) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  else strcpy(buf, "--:--:--");
  tft.drawString(buf, 160, 60, 7);
#endif

  tft.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
  if (timeValid())
    snprintf(buf, sizeof(buf), "%s %d %s %d", DAY_NAMES[t.tm_wday], t.tm_mday,
             MON_NAMES[t.tm_mon], t.tm_year + 1900);
  else buf[0] = 0;
  tft.drawString(buf, 160, 120, 4);
  tft.setTextPadding(0);
}

void drawMain() {
  tft.fillScreen(TFT_BLACK);
  drawMainTime(true);
  drawMainStatus();
  drawButton(btnMainSet);
  drawButton(btnMainCal);
}

void touchMain(int x, int y, bool repeat) {
  if (repeat) return;
  if (hit(btnMainSet, x, y)) showScreen(SCR_SETTIME);
  else if (hit(btnMainCal, x, y)) showScreen(SCR_CALIB);
}

// ============================================================ set-time screen
int stVals[5];   // year, month, day, hour, minute
const char* ST_LABELS[5] = {"Year", "Month", "Day", "Hour", "Min"};
const Button btnStCancel = {10, 190, 145, 44, "Cancel", C_BTN, 4};
const Button btnStSave   = {165, 190, 145, 44, "Save", C_OK, 4};

Button stUp(int i)   { return {(int16_t)(i * 64 + 3), 28, 58, 44, "+", C_BTN, 4}; }
Button stDown(int i) { return {(int16_t)(i * 64 + 3), 132, 58, 44, "-", C_BTN, 4}; }

void drawStValue(int i) {
  char buf[8];
#if HOUR_12H
  if (i == 3) snprintf(buf, sizeof(buf), "%d%s", hour12(stVals[3]), ampm(stVals[3]));
  else
#endif
  snprintf(buf, sizeof(buf), i == 0 ? "%d" : "%02d", stVals[i]);
  clearArea(i * 64, 76, 64, 52);
  tft.setTextColor(TFT_WHITE);
  tft.setTextDatum(MC_DATUM);
  tft.drawString(buf, i * 64 + 32, 102, 4);
}

void drawSetTime() {
  tft.fillScreen(TFT_BLACK);
  for (int i = 0; i < 5; i++) {
    tft.setTextColor(TFT_LIGHTGREY);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(ST_LABELS[i], i * 64 + 32, 12, 2);
    drawButton(stUp(i));
    drawButton(stDown(i));
    drawStValue(i);
  }
  drawButton(btnStCancel);
  drawButton(btnStSave);
}

void stAdjust(int i, int d) {
  static const int lo[] = {2024, 1, 1, 0, 0};
  int hi[] = {2099, 12, daysInMonth(stVals[0], stVals[1]), 23, 59};
  int v = stVals[i] + d;
  if (v > hi[i]) v = lo[i];
  if (v < lo[i]) v = hi[i];
  stVals[i] = v;
  drawStValue(i);
  int dim = daysInMonth(stVals[0], stVals[1]);   // keep day valid
  if (stVals[2] > dim) { stVals[2] = dim; drawStValue(2); }
}

void enterSetTime() {
  if (timeValid()) {
    tm t = nowTm();
    stVals[0] = t.tm_year + 1900; stVals[1] = t.tm_mon + 1; stVals[2] = t.tm_mday;
    stVals[3] = t.tm_hour; stVals[4] = t.tm_min;
  } else {
    stVals[0] = 2026; stVals[1] = 1; stVals[2] = 1; stVals[3] = 12; stVals[4] = 0;
  }
}

void touchSetTime(int x, int y, bool repeat) {
  for (int i = 0; i < 5; i++) {
    if (hit(stUp(i), x, y))   { stAdjust(i, +1); return; }
    if (hit(stDown(i), x, y)) { stAdjust(i, -1); return; }
  }
  if (repeat) return;
  if (hit(btnStSave, x, y)) {
    setClock(stVals[0], stVals[1], stVals[2], stVals[3], stVals[4]);
    showScreen(SCR_MAIN);
  } else if (hit(btnStCancel, x, y)) {
    showScreen(SCR_MAIN);
  }
}

// ============================================================ calibration screen
uint8_t calSel = NEEDLE_HOUR;
const char* CAL_NAMES[3] = {"Hour/tach", "Min/speedo", "Day/fuel"};
const int JOG[6] = {-100, -10, -1, 1, 10, 100};
const char* JOG_LBL[6] = {"-100", "-10", "-1", "+1", "+10", "+100"};
const Button btnCalZero    = {4,   134, 76, 44, "Set Zero", C_ACCENT, 2};
const Button btnCalFull    = {83,  134, 76, 44, "Set Full", C_ACCENT, 2};
const Button btnCalGo0     = {162, 134, 76, 44, "Go 0", C_BTN, 2};
const Button btnCalGoFull  = {241, 134, 75, 44, "Go Full", C_BTN, 2};
const Button btnCalReverse = {4,   186, 150, 48, "Reverse dir", C_BTN, 2};
const Button btnCalDone    = {166, 186, 150, 48, "Done", C_OK, 4};
int32_t calShownPos = INT32_MIN;
const char* calMsg = nullptr;

Button calSelBtn(int i) { return {(int16_t)(4 + i * 105), 4, 102, 36, CAL_NAMES[i], C_BTN, 2}; }
Button calJogBtn(int i) { return {(int16_t)(4 + i * 52), 84, 49, 44, JOG_LBL[i], C_BTN, 2}; }

void drawCalInfo() {
  const NeedleCal& c = Needles::cal(calSel);
  calShownPos = Needles::position(calSel);
  char buf[64];
  clearArea(0, 44, 320, 38);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE);
  snprintf(buf, sizeof(buf), "Pos %ld   Zero %s   Full %s",
           (long)calShownPos, c.zeroSet ? "set" : "--",
           c.fullSet ? String(c.full).c_str() : "--");
  tft.drawString(buf, 6, 46, 2);
  if (calMsg) {
    tft.setTextColor(TFT_YELLOW);
    tft.drawString(calMsg, 6, 64, 2);
  } else if (Needles::positionLost()) {
    tft.setTextColor(TFT_RED);
    tft.drawString("Power lost mid-move: re-zero every needle", 6, 64, 2);
  }
}

void drawCalibrate() {
  tft.fillScreen(TFT_BLACK);
  for (int i = 0; i < 3; i++) drawButton(calSelBtn(i), i == calSel ? C_ACCENT : 0);
  for (int i = 0; i < 6; i++) drawButton(calJogBtn(i));
  drawButton(btnCalZero);
  drawButton(btnCalFull);
  drawButton(btnCalGo0);
  drawButton(btnCalGoFull);
  drawButton(btnCalReverse);
  drawButton(btnCalDone);
  drawCalInfo();
}

void touchCalibrate(int x, int y, bool repeat) {
  for (int i = 0; i < 6; i++)
    if (hit(calJogBtn(i), x, y)) { calMsg = nullptr; Needles::jog(calSel, JOG[i]); return; }
  if (repeat) return;

  for (int i = 0; i < 3; i++)
    if (hit(calSelBtn(i), x, y)) { calSel = i; calMsg = nullptr; drawCalibrate(); return; }

  const NeedleCal& c = Needles::cal(calSel);
  if (hit(btnCalZero, x, y)) {
    if (Needles::busy()) calMsg = "Wait for the needle to stop";
    else { Needles::setZero(calSel); calMsg = "Zero set. Now nudge to full and Set Full"; }
  } else if (hit(btnCalFull, x, y)) {
    if (Needles::busy()) calMsg = "Wait for the needle to stop";
    else calMsg = Needles::setFull(calSel) ? "Full set" : "Set zero first, then nudge to full";
  } else if (hit(btnCalGo0, x, y)) {
    if (c.zeroSet) Needles::moveTo(calSel, 0); else calMsg = "Zero not set";
  } else if (hit(btnCalGoFull, x, y)) {
    if (c.fullSet) Needles::moveTo(calSel, c.full); else calMsg = "Full not set";
  } else if (hit(btnCalReverse, x, y)) {
    if (Needles::busy()) calMsg = "Wait for the needle to stop";
    else { Needles::toggleReverse(calSel); calMsg = "Direction flipped: set zero & full again"; }
  } else if (hit(btnCalDone, x, y)) {
    if (Needles::busy()) { calMsg = "Wait for the needle to stop"; }
    else {
      if (Needles::calibrated() && Needles::positionLost()) Needles::clearPositionLost();
      showScreen(timeValid() ? SCR_MAIN : SCR_SETTIME);
      return;
    }
  } else return;
  drawCalInfo();
}

// ============================================================ screen switching
void showScreen(Screen s) {
  screen = s;
  calMsg = nullptr;
  switch (s) {
    case SCR_MAIN:    drawMain(); updateNeedles(true); break;
    case SCR_SETTIME: enterSetTime(); drawSetTime(); break;
    case SCR_CALIB:   drawCalibrate(); break;
  }
}

// ============================================================ touch input
bool touchDown = false;
uint32_t touchStart = 0, lastRepeat = 0;

void pollTouch() {
  bool down = ts.touched();
  uint32_t now = millis();
  if (!down) { touchDown = false; return; }

  TS_Point p = ts.getPoint();
  if (p.z < 200) { touchDown = false; return; }   // too light / noise
  int x = constrain(map(p.x, TOUCH_X_MIN, TOUCH_X_MAX, 0, 320), 0, 319);
  int y = constrain(map(p.y, TOUCH_Y_MIN, TOUCH_Y_MAX, 0, 240), 0, 239);

  bool repeat;
  if (!touchDown) {
    touchDown = true;
    touchStart = lastRepeat = now;
    repeat = false;
#if TOUCH_DEBUG
    Serial.printf("touch raw %d,%d z%d -> %d,%d\n", p.x, p.y, p.z, x, y);
#endif
  } else if (now - touchStart > 500 && now - lastRepeat > 120) {   // hold-to-repeat
    lastRepeat = now;
    repeat = true;
  } else {
    return;
  }

  switch (screen) {
    case SCR_MAIN:    touchMain(x, y, repeat); break;
    case SCR_SETTIME: touchSetTime(x, y, repeat); break;
    case SCR_CALIB:   touchCalibrate(x, y, repeat); break;
  }
}

// ============================================================ phone commands
// Text commands written by the web app (n = needle 0..2):
//   T <epoch>   set time (local wall-clock seconds since 1970)
//   C           enter calibration mode      D   done (leave calibration)
//   J n <d>     jog by d half-steps         Z n set zero      F n set full
//   G n 0|1     go to zero / full           R n reverse direction
String remoteMsg = "";

void refreshScreen() {
  if (screen == SCR_MAIN) drawMainStatus();
  else if (screen == SCR_CALIB) drawCalInfo();
}

void handleCommand(const char* cmd) {
  char op = cmd[0];
  long a = 0, b = 0;
  sscanf(cmd + 1, "%ld %ld", &a, &b);
  int n = constrain((int)a, 0, NEEDLE_COUNT - 1);
  const NeedleCal& c = Needles::cal(n);
  const bool needIdle = (op == 'Z' || op == 'F' || op == 'R' || op == 'D');

  if (op && strchr("CJZFGR", op) && !remoteCal) {
    remoteCal = true;
    if (screen == SCR_MAIN) drawMainStatus();
  }
  if (needIdle && Needles::busy()) { remoteMsg = "Wait for the needle to stop"; return; }

  switch (op) {
    case 'T':
      setClockEpoch((time_t)a);
      remoteMsg = "Time set";
      if (screen == SCR_SETTIME ||
          (screen == SCR_CALIB && !remoteCal && Needles::calibrated() && !Needles::positionLost()))
        showScreen(SCR_MAIN);
      else if (screen == SCR_MAIN) { drawMainTime(true); drawMainStatus(); updateNeedles(true); }
      return;
    case 'C': remoteMsg = "Calibrating"; break;
    case 'J': Needles::jog(n, b); remoteMsg = ""; break;
    case 'Z': Needles::setZero(n); remoteMsg = "Zero set - now nudge to full and Set Full"; break;
    case 'F': remoteMsg = Needles::setFull(n) ? "Full set" : "Set zero first, then nudge to full"; break;
    case 'G':
      if (b ? c.fullSet : c.zeroSet) { Needles::moveTo(n, b ? c.full : 0); remoteMsg = ""; }
      else remoteMsg = b ? "Full not set" : "Zero not set";
      break;
    case 'R': Needles::toggleReverse(n); remoteMsg = "Direction flipped - set zero & full again"; break;
    case 'D':
      if (Needles::calibrated() && Needles::positionLost()) Needles::clearPositionLost();
      remoteCal = false;
      remoteMsg = !Needles::calibrated() ? "Not all needles calibrated"
                : Needles::positionLost() ? "Re-zero every needle first" : "Calibration saved";
      showScreen(SCR_MAIN);   // never strand the clock on a touch-only screen
      return;
    default: remoteMsg = "Unknown command"; return;
  }
  refreshScreen();
}

// Status: time,timeValid,busy,lost,calMode|pos,zero,full?,full,rev x3|message
String buildStatus() {
  String s;
  s.reserve(160);
  s += (long)time(nullptr); s += ',';
  s += timeValid() ? 1 : 0; s += ',';
  s += Needles::busy() ? 1 : 0; s += ',';
  s += Needles::positionLost() ? 1 : 0; s += ',';
  s += remoteCal ? 1 : 0;
  for (int i = 0; i < NEEDLE_COUNT; i++) {
    const NeedleCal& c = Needles::cal(i);
    s += '|'; s += Needles::position(i);
    s += ','; s += c.zeroSet;
    s += ','; s += c.fullSet;
    s += ','; s += c.full;
    s += ','; s += c.reversed;
  }
  s += '|'; s += remoteMsg;
  return s;
}

void serviceRemote() {
  char cmd[64];
  bool changed = false;
  while (Remote::poll(cmd, sizeof(cmd))) { handleCommand(cmd); changed = true; }

  if (Remote::justDisconnected()) {
    if (remoteCal) {                 // phone left mid-calibration
      remoteCal = false;
      showScreen(SCR_MAIN);
    }
    if (screen == SCR_MAIN) drawMainStatus();
  }

  static bool wasConnected = false;
  if (Remote::connected() != wasConnected) {
    wasConnected = Remote::connected();
    if (screen == SCR_MAIN) drawMainStatus();
  }

  static String last;
  static uint32_t lastSent = 0;
  if (!Remote::connected()) return;
  if (!changed && millis() - lastSent < 200) return;
  String s = buildStatus();
  if (s != last || millis() - lastSent >= 1000) {
    Remote::publish(s);
    last = s;
    lastSent = millis();
  }
}

// ============================================================ setup / loop
void showI2cError() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_RED);
  tft.setTextDatum(TL_DATUM);
  char title[40];
  snprintf(title, sizeof(title), "No MCP23017 at 0x%02X", MCP_ADDR);
  tft.drawString(title, 10, 10, 4);
  tft.setTextColor(TFT_WHITE);
  tft.drawString("I2C devices on SDA 22 / SCL 27:", 10, 50, 2);
  int yy = 72, found = 0;
  for (uint8_t a = 1; a < 127; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      char buf[16];
      snprintf(buf, sizeof(buf), "0x%02X", a);
      tft.drawString(buf, 20, yy, 2);
      Serial.printf("I2C device at %s\n", buf);
      yy += 18; found++;
    }
  }
  if (!found) tft.drawString("none - check wiring/power", 20, yy, 2);
}

void setup() {
  Serial.begin(115200);

  esp_reset_reason_t r = esp_reset_reason();
  if (r == ESP_RST_POWERON || r == ESP_RST_BROWNOUT) timeMagic = 0;

  tft.init();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);

  touchSpi.begin(TOUCH_CLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  ts.begin(touchSpi);
  ts.setRotation(1);

  if (!Needles::begin()) {
    showI2cError();
    while (true) delay(1000);
  }

  Remote::begin();
  Serial.println("BLE started");

  if (Needles::positionLost() || !Needles::calibrated()) showScreen(SCR_CALIB);
  else if (!timeValid()) showScreen(SCR_SETTIME);
  else showScreen(SCR_MAIN);
}

void loop() {
  Needles::update();
  pollTouch();
  serviceRemote();

  static uint32_t lastUi = 0;
  if (millis() - lastUi >= 50) {
    lastUi = millis();
    if (screen == SCR_MAIN) {
      drawMainTime(false);
      updateNeedles(false);
    } else if (screen == SCR_CALIB && Needles::position(calSel) != calShownPos) {
      drawCalInfo();
    }
  }
}
