#pragma once
#include <Arduino.h>

enum : uint8_t { NEEDLE_HOUR = 0, NEEDLE_MIN = 1, NEEDLE_DAY = 2, NEEDLE_COUNT = 3 };

struct NeedleCal {
  int32_t full;      // half-steps from zero mark to full-scale mark
  uint8_t zeroSet;
  uint8_t fullSet;
  uint8_t reversed;
};

namespace Needles {
  bool begin();                         // false if MCP23017 not found
  void update();                        // call every loop()
  bool busy();

  void moveTo(uint8_t n, int32_t target);       // absolute half-steps
  void jog(uint8_t n, int32_t delta);
  void moveToFraction(uint8_t n, float f);      // 0..1 of calibrated range

  int32_t position(uint8_t n);
  const NeedleCal& cal(uint8_t n);
  void setZero(uint8_t n);
  bool setFull(uint8_t n);              // false if zero not set or pos <= 0
  void toggleReverse(uint8_t n);

  bool calibrated();                    // all needles have zero + full
  bool positionLost();                  // power died mid-move last time
  void clearPositionLost();
}
