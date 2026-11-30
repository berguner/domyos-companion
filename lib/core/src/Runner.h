#pragma once
// Steps through a Plan::Workout as the run progresses.
//
// Fed with cumulative *moving* time (the timer stops while paused) and
// cumulative distance. Timed steps advance on moving time, distance steps on
// distance covered since the step began. Overshoot carries into the next step,
// so a 400 m step that ends 3 m late makes the next one 3 m shorter, not the
// whole workout 3 m longer (QZ's behaviour too).
#include <stddef.h>

#include "Workout.h"

namespace Plan {

struct RunnerState {
  int step = -1;             // current step index, -1 before start / free run
  bool finished = false;
  bool stepChanged = false;  // true on the tick a new step began
  float targetKmh = 0;       // 0 = no target (hold whatever the belt is doing)
  float targetIncline = -1;  // the step's incline; < 0 = none (leave it)
  bool overridden = false;   // targetKmh is the runner's manual choice

  float stepElapsedS = 0;
  float stepDoneM = 0;
  float stepFraction = 0;    // 0..1 through the current step

  // Remaining in the current step. One of the two is exact and the other an
  // estimate from the target (or current) speed.
  float remainingS = 0;
  float remainingM = 0;
  bool remainingSEstimated = false;
  bool remainingMEstimated = false;

  // Position on the workout's estimated timeline (seconds), for the chart.
  float timelineS = 0;
};

class Runner {
 public:
  void begin(const Workout* workout);
  void reset() { begin(nullptr); }
  bool active() const { return m_workout != nullptr && !m_state.finished; }
  const RunnerState& state() const { return m_state; }

  // Call at least once a second. `currentKmh` is the belt speed, used for the
  // remaining-time estimate on distance steps.
  const RunnerState& tick(float movingS, float distanceM, float currentKmh);

  // Speed chosen by hand (screen or console buttons). Holds until the next
  // step starts.
  void setOverride(float kmh);

  // Ends the current step now; the next one starts from here.
  void skip(float movingS, float distanceM);

 private:
  void enter(size_t index, float startS, float startM);
  float rampTarget(const Step& s, float fraction) const;

  const Workout* m_workout = nullptr;
  RunnerState m_state;
  float m_stepStartS = 0;
  float m_stepStartM = 0;
  float m_overrideKmh = 0;
};

}  // namespace Plan
