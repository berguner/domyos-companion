#include "Runner.h"

#include <math.h>

namespace Plan {

void Runner::begin(const Workout* workout) {
  m_workout = (workout != nullptr && workout->count > 0) ? workout : nullptr;
  m_state = RunnerState();
  m_overrideKmh = 0;
  m_stepStartS = 0;
  m_stepStartM = 0;
  if (m_workout != nullptr) enter(0, 0, 0);
}

void Runner::enter(size_t index, float startS, float startM) {
  m_state.step = (int)index;
  m_state.stepChanged = true;
  m_state.targetIncline = m_workout->steps[index].incline;
  m_stepStartS = startS;
  m_stepStartM = startM;
  m_overrideKmh = 0;
  m_state.overridden = false;
}

float Runner::rampTarget(const Step& s, float fraction) const {
  if (!s.isRamp()) return s.kmhStart;
  if (fraction < 0) fraction = 0;
  if (fraction > 1) fraction = 1;
  return roundKmh(s.kmhStart + (s.kmhEnd - s.kmhStart) * fraction);
}

void Runner::setOverride(float kmh) {
  if (m_workout == nullptr || m_state.finished) return;
  m_overrideKmh = roundKmh(kmh);
  m_state.overridden = true;
  m_state.targetKmh = m_overrideKmh;
}

void Runner::skip(float movingS, float distanceM) {
  if (!active()) return;
  const size_t next = (size_t)m_state.step + 1;
  if (next >= m_workout->count) {
    m_state.finished = true;
    m_state.targetKmh = 0;
    return;
  }
  enter(next, movingS, distanceM);
}

const RunnerState& Runner::tick(float movingS, float distanceM, float currentKmh) {
  m_state.stepChanged = false;
  if (!active()) return m_state;

  // Advance through every step that has been completed - more than one only
  // if ticks were missed.
  for (;;) {
    const Step& s = m_workout->steps[m_state.step];
    bool done;
    float nextStartS = m_stepStartS;
    float nextStartM = m_stepStartM;
    if (s.kind == Step::Kind::Time) {
      done = (movingS - m_stepStartS) >= s.amount;
      nextStartS = m_stepStartS + s.amount;
      nextStartM = distanceM;
    } else {
      done = (distanceM - m_stepStartM) >= s.amount;
      nextStartM = m_stepStartM + s.amount;
      nextStartS = movingS;
    }
    if (!done) break;
    const size_t next = (size_t)m_state.step + 1;
    if (next >= m_workout->count) {
      m_state.finished = true;
      m_state.stepChanged = true;
      m_state.targetKmh = 0;
      m_state.remainingS = 0;
      m_state.remainingM = 0;
      m_state.stepFraction = 1;
      m_state.timelineS = m_workout->totalSeconds;
      return m_state;
    }
    enter(next, nextStartS, nextStartM);
  }

  const Step& s = m_workout->steps[m_state.step];
  m_state.stepElapsedS = movingS - m_stepStartS;
  m_state.stepDoneM = distanceM - m_stepStartM;

  float fraction;
  if (s.kind == Step::Kind::Time) {
    fraction = s.amount > 0 ? m_state.stepElapsedS / s.amount : 1;
  } else {
    fraction = s.amount > 0 ? m_state.stepDoneM / s.amount : 1;
  }
  if (fraction < 0) fraction = 0;
  if (fraction > 1) fraction = 1;
  m_state.stepFraction = fraction;

  const float planned = rampTarget(s, fraction);
  m_state.targetKmh = m_state.overridden ? m_overrideKmh : planned;

  // For estimates, the speed the runner is actually doing beats the plan.
  float estKmh = currentKmh > 0.5f ? currentKmh : m_state.targetKmh;
  if (estKmh <= 0.5f) estKmh = planned;
  const float estMps = estKmh / 3.6f;

  if (s.kind == Step::Kind::Time) {
    m_state.remainingS = s.amount - m_state.stepElapsedS;
    if (m_state.remainingS < 0) m_state.remainingS = 0;
    m_state.remainingM = estMps > 0 ? m_state.remainingS * estMps : 0;
    m_state.remainingSEstimated = false;
    m_state.remainingMEstimated = true;
  } else {
    m_state.remainingM = s.amount - m_state.stepDoneM;
    if (m_state.remainingM < 0) m_state.remainingM = 0;
    m_state.remainingS = estMps > 0 ? m_state.remainingM / estMps : 0;
    m_state.remainingSEstimated = true;
    m_state.remainingMEstimated = false;
  }

  m_state.timelineS = m_workout->startSeconds((size_t)m_state.step) + fraction * s.estSeconds;
  return m_state;
}

}  // namespace Plan
