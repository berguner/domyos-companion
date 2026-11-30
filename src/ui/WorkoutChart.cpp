#include "WorkoutChart.h"

namespace Chart {

namespace {
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

constexpr uint16_t kZones[7] = {
    rgb(150, 150, 150),  // Z1 recovery: grey
    rgb(40, 120, 255),   // Z2 endurance: blue
    rgb(40, 200, 90),    // Z3 tempo: green
    rgb(250, 210, 0),    // Z4 threshold: yellow
    rgb(255, 140, 0),    // Z5a: orange
    rgb(240, 40, 40),    // Z5b: red
    rgb(170, 60, 230),   // Z5c: purple
};
constexpr uint16_t kNoTarget = rgb(70, 70, 70);
constexpr uint16_t kCursor = TFT_WHITE;

struct Lookup {
  size_t step;
  float kmh;
  bool boundary;
};

// Which step is under time `t` and its target there.
Lookup at(const Plan::Workout& wk, float t, float colSeconds) {
  float start = 0;
  for (size_t i = 0; i < wk.count; i++) {
    const Plan::Step& s = wk.steps[i];
    const float end = start + s.estSeconds;
    if (t < end || i + 1 == wk.count) {
      float f = s.estSeconds > 0 ? (t - start) / s.estSeconds : 0;
      if (f < 0) f = 0;
      if (f > 1) f = 1;
      Lookup l;
      l.step = i;
      l.kmh = s.kmhStart + (s.kmhEnd - s.kmhStart) * f;
      l.boundary = i > 0 && (t - start) < colSeconds;  // first column of a step
      return l;
    }
    start = end;
  }
  return Lookup{0, 0, false};
}
}  // namespace

uint16_t zoneColor(int zone) {
  if (zone < 0) return kNoTarget;
  if (zone > 6) zone = 6;
  return kZones[zone];
}

uint16_t dimmed(uint16_t c) {
  // A third of each channel.
  const uint16_t r = ((c >> 11) & 0x1F) / 3, g = ((c >> 5) & 0x3F) / 3, b = (c & 0x1F) / 3;
  return (uint16_t)((r << 11) | (g << 5) | b);
}

uint16_t speedColor(float kmh, const Plan::Zones& zones, float maxKmh) {
  if (kmh <= 0) return kNoTarget;
  if (zones.hasPace()) return zoneColor(zones.paceZone(kmh));
  // No zones: spread over Z1..Z5b relative to the fastest step.
  if (maxKmh <= 0) return kZones[1];
  const float f = kmh / maxKmh;
  if (f < 0.75f) return kZones[0];
  if (f < 0.85f) return kZones[1];
  if (f < 0.92f) return kZones[2];
  if (f < 0.97f) return kZones[3];
  return kZones[5];
}

void draw(TFT_eSPI& gfx, int16_t x, int16_t y, int16_t w, int16_t h, const Plan::Workout& wk,
          const Plan::Zones& zones, float progressS) {
  gfx.fillRect(x, y, w, h, TFT_BLACK);
  if (wk.count == 0 || wk.totalSeconds <= 0) return;

  float lo = 1e9f, hi = 0;
  for (size_t i = 0; i < wk.count; i++) {
    const Plan::Step& s = wk.steps[i];
    if (!s.hasTarget()) continue;
    lo = min(lo, min(s.kmhStart, s.kmhEnd));
    hi = max(hi, max(s.kmhStart, s.kmhEnd));
  }
  if (hi <= 0) {
    lo = 0;
    hi = 1;
  }
  // Keep the slowest step visible but let the differences show.
  lo = max(0.0f, lo - max(1.5f, (hi - lo) * 0.35f));
  const float span = max(0.5f, hi - lo);

  const float colSeconds = wk.totalSeconds / w;
  int16_t cursorX = -1;
  if (progressS >= 0) cursorX = x + (int16_t)min((float)(w - 1), progressS / colSeconds);

  for (int16_t col = 0; col < w; col++) {
    const float t = (col + 0.5f) * colSeconds;
    const Lookup l = at(wk, t, colSeconds);
    if (l.boundary) continue;  // 1 px gap between steps
    int16_t barH;
    uint16_t color;
    if (l.kmh > 0) {
      barH = (int16_t)(4 + (l.kmh - lo) / span * (h - 5));
      color = speedColor(l.kmh, zones, hi);
    } else {
      barH = 4;
      color = kNoTarget;
    }
    if (barH > h) barH = h;
    if (cursorX >= 0 && x + col < cursorX) color = dimmed(color);
    gfx.drawFastVLine(x + col, y + h - barH, barH, color);
  }
  if (cursorX >= 0) {
    gfx.drawFastVLine(cursorX, y, h, kCursor);
    if (cursorX + 1 < x + w) gfx.drawFastVLine(cursorX + 1, y, h, kCursor);
  }
}

}  // namespace Chart
