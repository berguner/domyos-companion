#pragma once
// XPT2046 touch controller read by toggling GPIOs (software SPI), so the VSPI
// peripheral is free for the microSD card. Sampling, averaging and the
// pressure threshold are the same as PaulStoffregen's XPT2046_Touchscreen
// (rotation 1), so the calibration constants in Config.h still apply.
#include <Arduino.h>

class SoftTouch {
 public:
  SoftTouch(uint8_t sck, uint8_t miso, uint8_t mosi, uint8_t cs) : sck_(sck), miso_(miso), mosi_(mosi), cs_(cs) {}

  void begin();
  bool touched();
  // Raw 12-bit coordinates of the last good read, and its pressure.
  void read(int16_t& x, int16_t& y, int16_t& z);

 private:
  void update();
  uint8_t transfer(uint8_t out);
  uint16_t transfer16(uint16_t out);

  uint8_t sck_, miso_, mosi_, cs_;
  uint32_t lastReadMs_ = 0;
  int16_t x_ = 0, y_ = 0, z_ = 0;
};
