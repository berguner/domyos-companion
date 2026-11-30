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
// 0 = 1 mile, 1 = 5 km, 2 = 10 km, 3 = half marathon, 4 = marathon (QZ's
// settings of the same names). Here every reference comes from one 5 km pace:
// the others follow from Riegel's formula (time ~ distance^1.06). No `pace`
// attribute means 5 km.
//
// Elements: SteadyState (Power, or Speed in m/s), IntervalsT (unrolled),
// Ramp / Warmup / Cooldown (PowerLow at the start to PowerHigh at the end, up
// or down - QZ only ramps up), FreeRide / MaxEffort (no target: the belt keeps
// its speed). Incline (a fraction up to 0.40, else %) is set when the step
// starts. Text events, cadence and the rest are ignored.
#include <stddef.h>

#include "Workout.h"

namespace Plan {

// Reference pace (s/km) for a ZWO `pace` index, from the 5 km pace.
float zwoReferencePace(int paceIndex, float pace5kSecPerKm);

// `xml` must be NUL-terminated. `fallbackName` is used when the file has no
// <name>. pace5kSecPerKm may be 0 if the file only uses Speed steps. On
// failure returns false and points `error` at a short reason.
bool parseZwo(const char* xml, const char* fallbackName, float pace5kSecPerKm, Workout& out, const char** error);

}  // namespace Plan
