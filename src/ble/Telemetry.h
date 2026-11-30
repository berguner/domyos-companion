#pragma once
// Live readings written by BLE callbacks (NimBLE host task / bleTask) and read
// by the UI loop. Always copied out under the lock.
#include <Arduino.h>

struct Telemetry {
  bool treadmillConnected = false;
  bool hrConnected = false;
  float speedKmh = 0;     // as reported by the treadmill
  float inclinePct = 0;
  uint32_t statusMs = 0;  // last status frame
  uint8_t hr = 0;         // chest strap only ("disable HRM from machinery")
  uint32_t hrMs = 0;
  double odometerM = 0;   // integrated from reported speed, like QZ
  double climbM = 0;      // integrated from incline
};

namespace Tele {

Telemetry snapshot();

// Writers
void setTreadmillConnected(bool on);
void setHrConnected(bool on);
void onStatus(float speedKmh, float inclinePct);
void onHeartRate(uint8_t bpm);

// Console keys, oldest first.
void pushButton(uint8_t code);
bool popButton(uint8_t& code);

}  // namespace Tele
