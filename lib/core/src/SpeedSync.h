#pragma once
// Keeps the commanded belt speed and the speed the treadmill reports in step.
//
// The console's own +/- and preset keys change the belt speed without asking
// us ("domyos buttons" is off, so QZ never handled them either). During a
// workout that must count as a manual override until the next step, not be
// fought back to the plan. But a mismatch can also be a command the treadmill
// never took, or the belt still accelerating. So:
//   - while the reported speed is still moving, or a command was just sent: wait
//   - settled back where it was before our command: the command was lost, resend
//   - settled somewhere else: someone pressed a key on the console
#include <stdint.h>

namespace Plan {

class SpeedSync {
 public:
  enum class Verdict { InSync, Waiting, Resend, ConsoleOverride };

  static constexpr float kTolerance = 0.15f;      // km/h
  static constexpr uint32_t kSettleMs = 2000;     // reported speed unchanged this long
  static constexpr uint32_t kCommandGraceMs = 2500;
  static constexpr int kMaxResends = 2;

  // We just asked for `kmh`; the treadmill was reporting `reportedNow`.
  void commanded(float kmh, float reportedNow, uint32_t nowMs);

  // Feed every status notification. On ConsoleOverride, `consoleKmh` is the
  // new speed and it becomes the commanded one.
  Verdict observe(float reportedKmh, uint32_t nowMs, float& consoleKmh);

  float commandedKmh() const { return m_cmd; }
  void reset();

 private:
  float m_cmd = -1;
  float m_prior = 0;
  uint32_t m_cmdMs = 0;
  float m_stable = -1;
  uint32_t m_stableSinceMs = 0;
  int m_resends = 0;
};

}  // namespace Plan
