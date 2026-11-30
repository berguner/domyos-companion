#include "DomyosProtocol.h"

#include <math.h>
#include <string.h>

namespace Domyos {

const uint8_t kInit1[4] = {0xf0, 0xc8, 0x01, 0xb9};
const uint8_t kInit2[3] = {0xf0, 0xc9, 0xb9};
const uint8_t kInitStart[3] = {0xf0, 0xa3, 0x93};
const uint8_t kInitStart2[3] = {0xf0, 0xa4, 0x94};
const uint8_t kInitStart3[3] = {0xf0, 0xa5, 0x95};
const uint8_t kInitStart4[3] = {0xf0, 0xab, 0x9b};
const uint8_t kInitStart5[4] = {0xf0, 0xc4, 0x03, 0xb7};
const uint8_t kStart8[20] = {0xf0, 0xcb, 0x02, 0x00, 0x08, 0xff, 0xff, 0xff, 0xff, 0xff,
                             0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01, 0x00};
const uint8_t kStart9[7] = {0x00, 0x01, 0xff, 0xff, 0xff, 0xff, 0xb6};
const uint8_t kStart10[20] = {0xf0, 0xad, 0xff, 0xff, 0x00, 0x05, 0xff, 0xff, 0xff, 0xff,
                              0xff, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0x01, 0xff};
const uint8_t kStart11[3] = {0xff, 0xff, 0x94};
const uint8_t kStart12[20] = {0xf0, 0xcb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                              0xff, 0xff, 0xff, 0xff, 0x01, 0x00, 0x14, 0x01, 0xff, 0xff};
const uint8_t kStart13[7] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xbd};
const uint8_t kNoop[3] = {0xf0, 0xac, 0x9c};
const uint8_t kStop[4] = {0xf0, 0xc8, 0x00, 0xb8};

uint8_t checksum(const uint8_t* data, size_t n) {
  uint8_t sum = 0;
  for (size_t i = 0; i < n; i++) sum = (uint8_t)(sum + data[i]);
  return sum;
}

void sealChecksum(uint8_t* frame, size_t len) { frame[len - 1] = checksum(frame, len - 1); }

static uint16_t tenths(float v) {
  if (v <= 0) return 0;
  return (uint16_t)lroundf(v * 10.0f);
}

void buildSpeedIncline(float speedKmh, float inclinePct, uint8_t out[kSpeedInclineLen]) {
  static const uint8_t kTemplate[kSpeedInclineLen] = {
      0xf0, 0xad, 0xff, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
  memcpy(out, kTemplate, kSpeedInclineLen);
  if (speedKmh > 22.0f) speedKmh = 22.0f;
  if (inclinePct < 0) inclinePct = 0;
  if (inclinePct > 20.0f) inclinePct = 20.0f;
  inclinePct = roundf(inclinePct * 2.0f) / 2.0f;  // the deck moves in 0.5 % steps
  const uint16_t s = tenths(speedKmh);
  const uint16_t i = tenths(inclinePct);
  out[4] = (uint8_t)(s >> 8);
  out[5] = (uint8_t)(s & 0xff);
  out[13] = (uint8_t)(i >> 8);
  out[14] = (uint8_t)(i & 0xff);
  sealChecksum(out, kSpeedInclineLen);
}

void buildDisplay(const DisplayValues& v, uint8_t out[kDisplayLen]) {
  static const uint8_t kTemplate[kDisplayLen] = {
      0xf0, 0xcb, 0x03, 0x00, 0x00, 0xff, 0x01, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00,
      0x01, 0x00, 0x05, 0x01, 0x01, 0x00, 0x0c, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00};
  memcpy(out, kTemplate, kDisplayLen);

  if (v.elapsedS > 5999) {  // past 99:59 the clock shows hh:mm
    out[3] = (uint8_t)((v.elapsedS / 60) / 60);
    out[4] = (uint8_t)((v.elapsedS / 60) % 60);
  } else {
    out[3] = (uint8_t)(v.elapsedS / 60);
    out[4] = (uint8_t)(v.elapsedS % 60);
  }

  // "Fix Distance on Display": kcal in the first field, no decimals...
  out[7] = (uint8_t)(v.kcal >> 8);
  out[8] = (uint8_t)(v.kcal & 0xff);
  out[9] = 0x00;

  out[12] = v.heartRate;
  out[16] = (uint8_t)(tenths(v.inclinePct) & 0xff);
  out[20] = (uint8_t)(tenths(v.speedKmh) & 0xff);

  // ...and distance x10 in the second.
  const uint16_t d = tenths(v.distanceKm);
  out[23] = (uint8_t)(d >> 8);
  out[24] = (uint8_t)(d & 0xff);

  sealChecksum(out, kDisplayLen);
}

bool parseStatus(const uint8_t* b, size_t len, Status& out) {
  if (len != 26 || b[0] != 0xf0 || (b[1] != 0xbc && b[1] != 0xdb)) return false;
  out.speedKmh = b[7] / 10.0f;
  const uint16_t raw = (uint16_t)((b[2] << 8) | b[3]);
  float incline = raw > 10000 ? ((float)raw - 65512.0f) / 10.0f : ((float)raw - 1000.0f) / 10.0f;
  out.inclinePct = incline < 0 ? 0 : incline;
  out.heartRate = b[18];
  out.button = b[22];
  return true;
}

bool StatusAssembler::feed(const uint8_t* data, size_t len, Status& status) {
  uint8_t joined[32];
  const uint8_t* frame = data;
  size_t frameLen = len;

  const bool lastWasHeadBC = m_lastLen == 20 && m_last[0] == 0xf0 && m_last[1] == 0xbc;
  const bool lastWasHeadDB = m_lastLen == 20 && m_last[0] == 0xf0 && m_last[1] == 0xdb;
  if ((lastWasHeadBC && len == 6) || (lastWasHeadDB && len == 7)) {
    memcpy(joined, m_last, 20);
    memcpy(joined + 20, data, len);
    frame = joined;
    frameLen = 20 + len;
    m_incomplete = false;
  }

  if (frameLen <= sizeof(m_last)) {
    memcpy(m_last, frame, frameLen);
    m_lastLen = frameLen;
  } else {
    m_lastLen = 0;
  }

  if (frameLen != 26) {
    if (frameLen == 20 && frame[0] == 0xf0 && (frame[1] == 0xbc || frame[1] == 0xdb)) {
      m_incomplete = true;
    }
    return false;
  }
  return parseStatus(frame, frameLen, status);
}

}  // namespace Domyos
