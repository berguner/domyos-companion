#pragma once
// A planned treadmill workout, flattened from an intervals.icu event's
// `workout_doc` as returned by GET .../events?resolve=true.
//
// What the resolved document looks like (checked against both accounts):
//   {"distance": 400.0, "duration": 176, "pace": {...}, "_pace": {"value": 2.27, ...}}
//   {"duration": 2280, "pace": {...}, "_pace": {"value": 2.08, ...}, "_distance": 4750}
//   {"distance": 400, "duration": 182, "ramp": true, "_pace": {"start": 2.11, "end": 2.27}}
//   {"reps": 5, "steps": [ ... ]}
// - A `distance` key makes it a distance step; `duration` is then only an
//   estimate. Without it the step is timed.
// - `_pace` is absolute speed in m/s whether the plan was written as an absolute
//   pace or a % of threshold. For ramps, start/end are the ramp's ends; for
//   steady steps they are only a tolerance band and are ignored.
#include <stddef.h>
#include <stdint.h>

#include <ArduinoJson.h>

namespace Plan {

constexpr size_t kMaxSteps = 120;
constexpr size_t kNameLen = 64;

struct Step {
  enum class Kind : uint8_t { Time, Distance };
  Kind kind = Kind::Time;
  float amount = 0;       // seconds (Time) or metres (Distance)
  float kmhStart = 0;     // target at the start of the step; 0 = no target
  float kmhEnd = 0;       // == kmhStart unless it is a ramp
  float estSeconds = 0;   // how long the step should take, for the chart
  float estMetres = 0;    // how far, for totals
  float incline = -1;     // % set when the step starts; < 0 = leave it (intervals.icu steps)

  bool hasTarget() const { return kmhStart > 0; }
  bool hasIncline() const { return incline >= 0; }
  bool isRamp() const { return kmhEnd != kmhStart; }
};

struct Workout {
  char name[kNameLen] = {0};
  uint32_t eventId = 0;
  Step steps[kMaxSteps];
  size_t count = 0;
  float totalSeconds = 0;  // estimated
  float totalMetres = 0;   // estimated
  bool truncated = false;  // more steps than kMaxSteps

  void clear();
  // Estimated start of step `i`, in seconds from the beginning.
  float startSeconds(size_t i) const;
};

// Speed targets are rounded to the treadmill's 0.1 km/h resolution.
float roundKmh(float kmh);
float mpsToKmh(float mps);

// Flattens `steps` (repeats unrolled) into `out`. Returns false if there was
// nothing runnable in it.
bool parseSteps(JsonArrayConst steps, Workout& out);

// One intervals.icu event object (with `name`, `id`, `workout_doc`).
bool parseEvent(JsonObjectConst event, Workout& out);

// Built-in 2.5 minute walk that changes speed and incline every 30 s, ramp
// down included: for checking the treadmill link (Today screen, "Test").
void diagnosticWorkout(Workout& out);

// ---------------------------------------------------------------------------
// Zones, from GET /api/v1/athlete/{id}/sport-settings/Run:
//   threshold_pace (m/s), pace_zones (upper bounds, % of threshold speed),
//   hr_zones (upper bounds, bpm).
// ---------------------------------------------------------------------------
constexpr size_t kMaxZones = 8;

struct Zones {
  float thresholdMps = 0;
  float pacePct[kMaxZones] = {0};
  uint8_t paceCount = 0;
  uint8_t hrMax[kMaxZones] = {0};
  uint8_t hrCount = 0;

  bool hasPace() const { return thresholdMps > 0 && paceCount > 0; }
  bool hasHr() const { return hrCount > 0; }
  // 0-based zone, or -1 if unknown.
  int paceZone(float kmh) const;
  int hrZone(uint8_t bpm) const;
};

bool parseZones(JsonObjectConst sportSettings, Zones& out);

}  // namespace Plan
