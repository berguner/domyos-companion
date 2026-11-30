#include "SoftTouch.h"

namespace {

constexpr int kZThreshold = 400;  // XPT2046_Touchscreen Z_THRESHOLD
constexpr uint32_t kMinIntervalMs = 3;

// Of three samples, the average of the two closest (XPT2046_Touchscreen).
int16_t bestTwoAvg(int16_t a, int16_t b, int16_t c) {
  const int16_t da = abs(a - b), db = abs(a - c), dc = abs(c - b);
  if (da <= db && da <= dc) return (a + b) >> 1;
  if (db <= da && db <= dc) return (a + c) >> 1;
  return (b + c) >> 1;
}

}  // namespace

void SoftTouch::begin() {
  pinMode(sck_, OUTPUT);
  pinMode(mosi_, OUTPUT);
  pinMode(miso_, INPUT);  // GPIO 39 is input-only
  pinMode(cs_, OUTPUT);
  digitalWrite(sck_, LOW);
  digitalWrite(cs_, HIGH);
}

// SPI mode 0, MSB first. delayMicroseconds keeps the clock well under the
// controller's 2.5 MHz limit (about 400 kHz); a full read takes about 0.4 ms.
uint8_t SoftTouch::transfer(uint8_t out) {
  uint8_t in = 0;
  for (int i = 7; i >= 0; i--) {
    digitalWrite(mosi_, (out >> i) & 1);
    delayMicroseconds(1);
    digitalWrite(sck_, HIGH);
    in = (uint8_t)((in << 1) | digitalRead(miso_));
    delayMicroseconds(1);
    digitalWrite(sck_, LOW);
  }
  return in;
}

uint16_t SoftTouch::transfer16(uint16_t out) {
  const uint8_t hi = transfer((uint8_t)(out >> 8));
  const uint8_t lo = transfer((uint8_t)out);
  return (uint16_t)((hi << 8) | lo);
}

void SoftTouch::update() {
  const uint32_t now = millis();
  if (now - lastReadMs_ < kMinIntervalMs) return;

  int16_t d[6] = {0};
  digitalWrite(cs_, LOW);
  transfer(0xB1 /* Z1 */);
  const int16_t z1 = (int16_t)(transfer16(0xC1 /* Z2 */) >> 3);
  int z = z1 + 4095;
  const int16_t z2 = (int16_t)(transfer16(0x91 /* X */) >> 3);
  z -= z2;
  if (z >= kZThreshold) {
    transfer16(0x91);  // the first X is always noisy
    d[0] = (int16_t)(transfer16(0xD1 /* Y */) >> 3);
    d[1] = (int16_t)(transfer16(0x91 /* X */) >> 3);
    d[2] = (int16_t)(transfer16(0xD1 /* Y */) >> 3);
    d[3] = (int16_t)(transfer16(0x91 /* X */) >> 3);
  }
  d[4] = (int16_t)(transfer16(0xD0 /* Y, power down */) >> 3);
  d[5] = (int16_t)(transfer16(0) >> 3);
  digitalWrite(cs_, HIGH);

  if (z < kZThreshold) {
    z_ = 0;
    return;
  }
  lastReadMs_ = now;
  z_ = (int16_t)z;
  x_ = bestTwoAvg(d[0], d[2], d[4]);  // rotation 1: no swap
  y_ = bestTwoAvg(d[1], d[3], d[5]);
}

bool SoftTouch::touched() {
  update();
  return z_ >= kZThreshold;
}

void SoftTouch::read(int16_t& x, int16_t& y, int16_t& z) {
  update();
  x = x_;
  y = y_;
  z = z_;
}
