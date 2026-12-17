#pragma once
// TFT_eSPI screens for the CYD, landscape 320x240. Screens register their
// buttons; pollTouch() hit-tests them and returns the pressed button's id.
#include <Arduino.h>

#include "ActivityLog.h"
#include "Workout.h"
#include "ble/Registry.h"

namespace Ui {

// Button ids. 0 = nothing.
enum Id : uint8_t {
  kNone = 0,
  kProfile0 = 1,  // ..kProfile0 + kMaxProfiles - 1
  kSettings = 10,
  kBack,
  kFreeRun,
  kStartWorkout,
  kWorkout0,      // ..+2: pick one of today's workouts
  kPairHr = 20,
  kHrRow0,        // ..+4
  kHrNone = 30,
  kStart,
  kPause,
  kResume,
  kSkip,
  kFinish,
  kUpload = 45,
  kKeepRunning,
  kDiscard,
  kConfirm,
  kCancel,
  kDone,
  kRecover,
  kRetry,
  kAccessPoint,
  kForgetTreadmill,
  kReboot,
  kLibrary,       // Today: workout library (built-in test + SD card)
  kLibRow0,       // ..+4: a row of the library
  kPrevPage = kLibRow0 + 5,
  kNextPage,
};

struct Button {
  const char* label;
  uint8_t id;
  uint16_t color;
};

constexpr uint16_t kBlue = 0x2A7F;
constexpr uint16_t kGreen = 0x0560;
constexpr uint16_t kRed = 0x9000;
constexpr uint16_t kGrey = 0x4208;
constexpr uint16_t kAmber = 0xC3A0;

void begin();

// Fires once per press (and repeats on the +/- buttons while held).
uint8_t pollTouch();

// A title, lines of text and a row of up to 3 buttons along the bottom.
void message(const String& title, const String* lines, int n, const Button* buttons, int nb,
             const uint16_t* colors = nullptr);
// Replace one line of the current message screen.
void messageLine(int i, const String& text, uint16_t color);

void profiles(const String* names, int n, const String& footer, int pendingUploads);

void today(const String& header, const Plan::Workout* workouts, size_t n, int selected, const String& note,
           const Plan::Zones& zones, const String& hrLabel);

void hrPicker(const Registry::Entry* rows, size_t n, const String& current);

// Workout library: one page of rows (folders end in "/"). Rows are kLibRow0 + i.
constexpr int kLibRows = 5;
void library(const String& title, const String* rows, const bool* folder, int n, int page, int pages,
             const String& note);
// A workout picked from the library: name, totals, chart, Back / Start.
void workoutPreview(const Plan::Workout& w, const Plan::Zones& zones, const String& note);

// ---- run screen -----------------------------------------------------------
enum class RunMode : uint8_t { Connecting, Ready, Countdown, Running, Paused };

struct RunView {
  String title;
  RunMode mode = RunMode::Connecting;
  int countdown = 0;
  bool treadmill = false;
  bool hrStrap = false;
  bool hrExpected = false;

  bool workout = false;  // false = free run
  int step = -1;
  int steps = 0;
  bool finished = false;

  float speedKmh = 0;
  float targetKmh = 0;
  bool overridden = false;
  uint8_t hr = 0;
  int hrZone = -1;
  float distanceKm = 0;
  uint32_t movingS = 0;
  float inclinePct = 0;
  float paceSecPerKm = 0;  // free run: current pace (from the belt speed)
  uint16_t kcal = 0;

  float remainingS = 0;
  float remainingM = 0;
  bool remainingSEstimated = false;
  bool remainingMEstimated = false;
  float nextKmh = -1;
  float timelineS = -1;
  String clock;  // local time "HH:MM", empty while the clock isn't set
  String alert;  // shown in red in place of the title, e.g. the flash filled up
};

// Draws the static parts. `wk` may be null (free run).
void runBegin(const RunView& v, const Plan::Workout* wk, const Plan::Zones& zones);
// Redraws what changed.
void runUpdate(const RunView& v);
void runEnd();  // frees the chart sprite

void summary(const String& title, const Log::Summary& s, bool canKeepRunning);

String formatDuration(uint32_t seconds);
String formatPace(float secPerKm);

}  // namespace Ui
