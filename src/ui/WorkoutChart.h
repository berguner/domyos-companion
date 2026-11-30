#pragma once
// The interval bar plot: one bar per step across the full width, width in
// proportion to the step's (estimated) duration, height in proportion to the
// target speed, coloured by the athlete's intervals.icu pace zone. Ramps come
// out sloped because every column is drawn at its own moment's target.
#include <TFT_eSPI.h>

#include "Workout.h"

namespace Chart {

// Zone colours Z1..Z7 (Z5a/b/c in intervals.icu's naming).
uint16_t zoneColor(int zone);
uint16_t dimmed(uint16_t color);

// Colour of a speed: by pace zone, or relative to the workout's fastest step
// when there are no zones.
uint16_t speedColor(float kmh, const Plan::Zones& zones, float maxKmh);

// Draws on any TFT_eSPI surface (the screen or a sprite). `progressS` < 0
// means nothing done yet (preview); otherwise columns before it are dimmed and
// a cursor marks it.
void draw(TFT_eSPI& gfx, int16_t x, int16_t y, int16_t w, int16_t h, const Plan::Workout& wk,
          const Plan::Zones& zones, float progressS);

}  // namespace Chart
