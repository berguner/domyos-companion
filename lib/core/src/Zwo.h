#pragma once
// Zwift workout files (.zwo) for running, as QZ plays them, into a Plan::Workout.
//
//   <workout_file>
//     <name>5K RBL W02 Short Hills</name>
//     <sportType>run</sportType>
//     <durationType>time</durationType>          (or distance: Duration in metres)
//     <workout>
//       <SteadyState Duration="176" Power="0.7" pace="1"/>
//       <IntervalsT Repeat="5" OnDuration="145" OffDuration="168" OnPower="0.85" OffPower="0.73" pace="1"/>
//       <Ramp Duration="364" PowerLow="0.65" PowerHigh="0.7" pace="1"/>
//     </workout>
//   </workout_file>
//
// For runs, Power is a fraction of the reference *speed* chosen by `pace`:
// 0 = 1 mile, 1 = 5 km, 2 = 10 km, 3 = half marathon, 4 = marathon, as in QZ's
// pace settings. A step without `pace` (or with another value) uses the
// profile's default pace, half marathon unless changed (QZ's default too).
// A reference that is not set is derived from the nearest one that is, with
// Riegel's formula (time ~ distance^1.06).
//
// Elements: SteadyState (Power, or Speed in m/s), IntervalsT (unrolled),
// Ramp / Warmup / Cooldown (PowerLow at the start to PowerHigh at the end, up
// or down - QZ only ramps up), FreeRide / MaxEffort (no target: the belt keeps
// its speed). Incline (a fraction up to 0.40, else %) is set when the step
// starts. Text events, cadence and the rest are ignored.
#include <stddef.h>

#include "Workout.h"

namespace Plan {

constexpr int kZwoPaces = 5;  // the `pace` indexes 0..4

// A runner's reference paces for .zwo files.
struct ZwoPaces {
  float secPerKm[kZwoPaces] = {0, 0, 0, 0, 0};  // 1 mile, 5 km, 10 km, half, marathon; 0 = not set
  int defaultIndex = 3;                         // for steps without `pace`: half marathon, like QZ

  bool any() const;
};

// Short names for the indexes: "mile", "5k", "10k", "HM", "M".
const char* zwoPaceName(int paceIndex);

// Reference pace (s/km) for a `pace` index: the runner's own value if set,
// otherwise derived from the nearest set one by Riegel's formula. Indexes
// outside 0..4 mean the default. 0 if no pace is set at all.
float zwoReferencePace(int paceIndex, const ZwoPaces& paces);

// `xml` must be NUL-terminated. `fallbackName` is used when the file has no
// <name>. `paces` may be empty if the file only uses Speed steps. On failure
// returns false and points `error` at a short reason. `usedPaces`, if given,
// gets a bit per pace index (1 << index) the workout's steps use.
bool parseZwo(const char* xml, const char* fallbackName, const ZwoPaces& paces, Workout& out, const char** error,
              unsigned* usedPaces = nullptr);

}  // namespace Plan
