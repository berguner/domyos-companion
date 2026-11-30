#include "Telemetry.h"

#include "Config.h"

namespace {
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
Telemetry s_t;

constexpr int kQueueLen = 8;
uint8_t s_buttons[kQueueLen];
int s_head = 0;
int s_count = 0;
}  // namespace

namespace Tele {

Telemetry snapshot() {
  portENTER_CRITICAL(&s_lock);
  Telemetry copy = s_t;
  portEXIT_CRITICAL(&s_lock);
  // Readings that stopped arriving are not current any more.
  if (copy.hrConnected && elapsedSince(copy.hrMs) > 5000) copy.hr = 0;
  return copy;
}

void setTreadmillConnected(bool on) {
  portENTER_CRITICAL(&s_lock);
  s_t.treadmillConnected = on;
  if (!on) s_t.speedKmh = 0;
  portEXIT_CRITICAL(&s_lock);
}

void setHrConnected(bool on) {
  portENTER_CRITICAL(&s_lock);
  s_t.hrConnected = on;
  if (!on) s_t.hr = 0;
  portEXIT_CRITICAL(&s_lock);
}

void onStatus(float speedKmh, float inclinePct) {
  const uint32_t now = millis();
  portENTER_CRITICAL(&s_lock);
  if (s_t.statusMs != 0) {
    uint32_t dt = (uint32_t)((int32_t)(now - s_t.statusMs) > 0 ? now - s_t.statusMs : 0);
    if (dt > 1000) dt = 1000;  // a gap is not distance we can vouch for
    // QZ integrates the *previous* reading over the gap.
    const double metres = s_t.speedKmh / 3.6 * dt / 1000.0;
    s_t.odometerM += metres;
    s_t.climbM += metres * s_t.inclinePct / 100.0;
  }
  s_t.speedKmh = speedKmh;
  s_t.inclinePct = inclinePct;
  s_t.statusMs = now;
  portEXIT_CRITICAL(&s_lock);
}

void onHeartRate(uint8_t bpm) {
  portENTER_CRITICAL(&s_lock);
  s_t.hr = bpm;
  s_t.hrMs = millis();
  portEXIT_CRITICAL(&s_lock);
}

void pushButton(uint8_t code) {
  portENTER_CRITICAL(&s_lock);
  if (s_count < kQueueLen) {
    s_buttons[(s_head + s_count) % kQueueLen] = code;
    s_count++;
  }
  portEXIT_CRITICAL(&s_lock);
}

bool popButton(uint8_t& code) {
  portENTER_CRITICAL(&s_lock);
  const bool any = s_count > 0;
  if (any) {
    code = s_buttons[s_head];
    s_head = (s_head + 1) % kQueueLen;
    s_count--;
  }
  portEXIT_CRITICAL(&s_lock);
  return any;
}

}  // namespace Tele
