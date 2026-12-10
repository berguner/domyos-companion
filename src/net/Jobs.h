#pragma once
// Network work on its own task so the screen stays responsive: fetching the
// day's plan, and uploads (one run, or every pending one).
#include <Arduino.h>

#include <functional>

#include "Workout.h"

namespace Jobs {

constexpr size_t kMaxWorkouts = 3;
constexpr int kLines = 5;

enum class Kind : uint8_t { None, FetchDay, Upload };

struct Status {
  Kind kind = Kind::None;
  bool running = false;
  bool done = false;
  bool ok = false;
  String lines[kLines];
  uint16_t colors[kLines] = {0};
  int lineCount = 0;
  uint32_t revision = 0;  // bumped on every line change, so a rewritten line is redrawn
};

struct Day {
  Plan::Workout workouts[kMaxWorkouts];
  size_t count = 0;
  String error;
};

void begin();
bool busy();
Status status();
void acknowledge();  // clears `done`

// Results land in day(); read it only once status().done.
bool fetchDay(int profile);
Day& day();

// base empty = everything pending.
bool upload(const String& base);

// Runs fn on the jobs task (deep stack, BLE stopped first) and waits for it.
// For HTTPS from the web server's handlers. False if a job is running.
bool call(const std::function<void()>& fn);

}  // namespace Jobs
