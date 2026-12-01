#include "SpeedSync.h"

#include <math.h>

namespace Plan {

namespace {
// Signed, so a stamp from the other core a hair "in the future" reads as 0.
uint32_t since(uint32_t now, uint32_t stamp) {
  const int32_t d = (int32_t)(now - stamp);
  return d > 0 ? (uint32_t)d : 0;
}
}  // namespace

void SpeedSync::reset() {
  m_cmd = -1;
  m_prior = 0;
  m_cmdMs = 0;
  m_stable = -1;
  m_stableSinceMs = 0;
  m_resends = 0;
  m_reached = false;
  m_keySeen = false;
}

void SpeedSync::commanded(float kmh, float reportedNow, uint32_t nowMs) {
  if (m_cmd < 0 || fabsf(kmh - m_cmd) >= 0.05f) m_resends = 0;
  m_cmd = kmh;
  m_prior = reportedNow;
  m_cmdMs = nowMs;
  m_reached = false;
  m_keySeen = false;
}

SpeedSync::Verdict SpeedSync::observe(float reported, uint32_t nowMs, float& consoleKmh) {
  if (m_stable < 0 || fabsf(reported - m_stable) >= 0.05f) {
    m_stable = reported;
    m_stableSinceMs = nowMs;
  }
  if (m_cmd < 0) return Verdict::InSync;
  if (fabsf(reported - m_cmd) < kTolerance) {
    m_resends = 0;
    m_reached = true;
    return Verdict::InSync;
  }
  if (since(nowMs, m_stableSinceMs) < kSettleMs) return Verdict::Waiting;
  if (since(nowMs, m_cmdMs) < kCommandGraceMs) return Verdict::Waiting;

  if (!m_reached && !m_keySeen && fabsf(reported - m_prior) < kTolerance && m_resends < kMaxResends) {
    m_resends++;
    m_cmdMs = nowMs;
    return Verdict::Resend;
  }
  // Not where we asked and not where it was: a console key.
  consoleKmh = reported;
  m_cmd = reported;
  m_prior = reported;
  m_resends = 0;
  m_reached = true;
  m_keySeen = false;
  return Verdict::ConsoleOverride;
}

}  // namespace Plan
