#pragma once
#include <Arduino.h>

// BLE link to the phone web app. BLE callbacks run on another task, so
// incoming commands are queued and handled from loop().
namespace Remote {
  void begin();
  bool poll(char* out, size_t len);     // pop one command, false if none
  void publish(const String& status);   // update + notify status characteristic
  bool connected();
  bool justDisconnected();              // true once after a disconnect
}
