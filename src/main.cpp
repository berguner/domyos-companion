// Domyos Companion: drives a Domyos T900C from intervals.icu workouts on a
// Cheap Yellow Display and uploads the run to Strava and intervals.icu.
//
// Tasks: loop() runs the screens and the workout (core 1); the BLE task talks
// to the treadmill and the HR strap (core 1, higher priority); the job task
// does HTTPS (core 0).
#include <Arduino.h>
#include <LittleFS.h>
#include <esp_core_dump.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <rom/ets_sys.h>
#include <time.h>

#include <vector>

#include "ActivityLog.h"
#include "Config.h"
#include "record/DebugLog.h"
#include "Runner.h"
#include "SpeedSync.h"
#include "Workout.h"
#include "Zwo.h"
#include "ble/BleManager.h"
#include "ble/Registry.h"
#include "ble/Telemetry.h"
#include "domyos/Treadmill.h"
#include "net/Https.h"
#include "net/Jobs.h"
#include "net/SetupServer.h"
#include "net/Wifi.h"
#include "record/SdCard.h"
#include "record/Storage.h"
#include "store/Settings.h"
#include "ui/Ui.h"
#include "Version.h"

namespace {

enum class State {
  Boot, Recover, Profiles, Fetching, Today, Library, Preview, HrPicker, Settings, Run, Summary, ConfirmDiscard,
  Uploading, WaitJob, Notice
};

State s_state = State::Boot;
State s_noticeNext = State::Today;  // where the Notice screen's button leads

// ---- who and what --------------------------------------------------------------
int s_profileIndex = 0;
Profile s_profile;
Plan::Workout s_workout;  // copy of the chosen one; Jobs::day() may be refetched
bool s_isWorkout = false;
int s_selected = 0;
String s_recoverBase;
// What Today shows. The workouts themselves are in Jobs::day(), which only the
// fetch writes; it is read only when a fetch has finished (count > 0).
size_t s_dayCount = 0;
String s_dayNote;

// A run or the HR picker needs the radio and the heap a background job holds;
// they wait for it on the WaitJob screen.
enum class After : uint8_t { Run, FreeRun, PairHr };
After s_after = After::FreeRun;
const Plan::Workout* s_afterWorkout = nullptr;

// ---- workout library (built-in test + .zwo files on the SD card) -----------------
String s_libPath;  // folder under kSdWorkoutsDir, "" = top
std::vector<SdCard::DirEntry> s_libEntries;
int s_libPage = 0;
String s_libNote;
String s_previewNote;  // under the preview's title

// ---- the run ------------------------------------------------------------------
Plan::Runner s_runner;
Plan::SpeedSync s_sync;
Ui::RunMode s_mode = Ui::RunMode::Connecting;
uint32_t s_countdownStartMs = 0;
bool s_recording = false;
uint32_t s_wallStartMs = 0;   // recording t = seconds since this
uint32_t s_stampMs = 0;       // while a moving second is processed: its scheduled time
uint32_t s_movingS = 0;
uint32_t s_lastSecondMs = 0;
double s_baseOdo = 0;
double s_baseClimb = 0;
double s_kcal = 0;
float s_cmdKmh = 0;
float s_cmdIncline = 0;
uint32_t s_startCmdMs = 0;
uint32_t s_inclineCmdMs = 0;     // last incline change we asked for
float s_inclSeen = -1;           // console incline tracking
uint32_t s_inclSeenSinceMs = 0;
bool s_fetchStarted = false;
uint32_t s_beltStoppedSinceMs = 0;
uint32_t s_lastStatusMs = 0;
bool s_wasTreadmill = false;
// Paused only because the link dropped: the belt itself keeps going.
bool s_resumeOnLink = false;
uint32_t s_lastMemLogMs = 0;  // 0: log at the next pass

// ---- screens --------------------------------------------------------------------
uint32_t s_lastUiMs = 0;
size_t s_hrRowsShown = SIZE_MAX;
Registry::Entry s_hrRows[5];
size_t s_hrRowCount = 0;
bool s_backgroundUpload = false;
uint32_t s_uploadRevShown = 0;
String s_uploadBase;          // the run the Uploading screen is for
bool s_uploadStarted = false;  // its job has been started (else waiting for another)

String s_line[6];

// ---------------------------------------------------------------------------------

String dayHeader() {
  if (!Net::timeValid()) return s_profile.name;
  const time_t now = time(nullptr);
  char buf[24];
  strftime(buf, sizeof(buf), "%a %d %b", localtime(&now));
  return String(s_profile.name) + " - " + buf;
}

String hrLabel() { return s_profile.hrm.set ? String("HR: ") + s_profile.hrmName : String("HR: none"); }

int pendingCount() {
  String bases[8];
  return (int)Storage::pendingUploads(bases, 8);
}

void showProfiles() {
  s_state = State::Profiles;
  String names[kMaxProfiles];
  const int n = Settings::profileCount();
  for (int i = 0; i < n; i++) names[i] = Settings::profile(i).name;
  String footer;
  if (Net::online()) {
    footer = "Setup: http://" + String(kHostname) + ".local  " + Net::address();
  } else if (Net::mode() == Net::Mode::AccessPoint) {
    footer = "Setup: Wi-Fi " + String(kApName) + ", " + Net::address();
  } else {
    footer = "Offline";
  }
  Ui::profiles(names, n, footer, pendingCount());
}

void ensureWifi() {
  if (Net::mode() != Net::Mode::Off) return;
  if (!Settings::global().wifiSsid[0]) return;
  s_line[0] = "Joining Wi-Fi " + String(Settings::global().wifiSsid) + "...";
  Ui::message("Wi-Fi", s_line, 1, nullptr, 0);
  if (Net::connectStation() && !Net::timeValid()) Net::syncTime();
}

void showToday() {
  s_state = State::Today;
  if (s_selected >= (int)s_dayCount) s_selected = 0;
  Ui::today(dayHeader(), Jobs::day().workouts, s_dayCount, s_dayCount ? s_selected : -1, s_dayNote,
            s_profile.zones, hrLabel());
}

// A message with one button, which goes on to `next` (Today or Profiles).
// The lines are in s_line.
void showNotice(const String& title, int lines, State next) {
  s_state = State::Notice;
  s_noticeNext = next;
  const Ui::Button b[] = {{"OK", Ui::kDone, Ui::kGrey}};
  Ui::message(title, s_line, lines, b, 1);
}

// Too little flash to record. Said before the run, not found out after it.
void showNoRoom() {
  s_line[0] = "No room on the device to record a run.";
  s_line[1] = "Runs waiting to upload: " + String(pendingCount()) + ". They upload at";
  s_line[2] = "the next start with Wi-Fi, which frees the room;";
  s_line[3] = "or delete runs on the setup page.";
  showNotice("Flash full", 4, State::Today);
}

void selectProfile(int i) {
  s_profileIndex = i;
  s_profile = Settings::profile(i);
  s_selected = 0;
  s_dayCount = 0;
  s_dayNote = "";
  if (!s_profile.hasIcu()) {
    s_dayNote = "intervals.icu is not set up (see the setup page)";
    showToday();
    return;
  }
  if (!Net::online() || !Net::timeValid()) {
    s_dayNote = "Offline: no plan";
    showToday();
    return;
  }
  s_state = State::Fetching;
  s_fetchStarted = false;
  s_line[0] = "Checking today's plan for " + String(s_profile.name) + "...";
  const Ui::Button b[] = {{"Skip", Ui::kCancel, Ui::kGrey}};
  Ui::message("intervals.icu", s_line, 1, b, 1);
}

// ---- workout library ----------------------------------------------------------------

String withoutZwo(const String& name) {
  return name.length() > 4 && name.substring(name.length() - 4).equalsIgnoreCase(".zwo")
             ? name.substring(0, name.length() - 4)
             : name;
}

String libFullPath(const String& rel) { return String(kSdWorkoutsDir) + (rel.length() ? "/" + rel : ""); }

void showLibrary() {
  s_state = State::Library;
  const bool top = s_libPath.isEmpty();
  const int extra = top ? 1 : 0;  // the built-in test
  const int total = (int)s_libEntries.size() + extra;
  const int pages = max(1, (total + Ui::kLibRows - 1) / Ui::kLibRows);
  s_libPage = constrain(s_libPage, 0, pages - 1);
  String rows[Ui::kLibRows];
  bool folder[Ui::kLibRows] = {false};
  int n = 0;
  for (int i = s_libPage * Ui::kLibRows; i < total && n < Ui::kLibRows; i++, n++) {
    if (top && i == 0) {
      rows[n] = "Diagnostic test (built-in, 2.5 min)";
      continue;
    }
    const SdCard::DirEntry& e = s_libEntries[i - extra];
    rows[n] = e.dir ? e.name + "/" : withoutZwo(e.name);
    folder[n] = e.dir;
  }
  const int slash = s_libPath.lastIndexOf('/');
  const String title = top ? String("Workouts") : s_libPath.substring(slash + 1);
  Ui::library(title, rows, folder, n, s_libPage, pages, s_libNote);
}

void openLibrary(const String& rel) {
  s_libPath = rel;
  s_libPage = 0;
  s_libNote = "";
  if (SdCard::status() != SdCard::Status::Ready) {
    s_libEntries.clear();
    s_libNote = "No SD card: .zwo files go in /workouts on the card";
  } else if (!SdCard::listDir(libFullPath(rel), s_libEntries, 64, ".zwo")) {
    s_libEntries.clear();
    s_libNote = rel.isEmpty() ? "No /workouts folder on the SD card" : "Can't read this folder";
  } else if (s_libEntries.empty()) {
    s_libNote = "No .zwo files here";
  }
  showLibrary();
}

void closeLibrary() { std::vector<SdCard::DirEntry>().swap(s_libEntries); }

void showPreview() {
  s_state = State::Preview;
  Ui::workoutPreview(s_workout, s_profile.zones, s_previewNote);
}

void pickZwo(const String& rel, const String& fileName) {
  String xml;
  if (!SdCard::readFile(libFullPath(rel), xml, 32 * 1024)) {
    s_libNote = "Can't read " + fileName;
    showLibrary();
    return;
  }
  const char* err = nullptr;
  unsigned used = 0;
  const bool ok =
      Plan::parseZwo(xml.c_str(), withoutZwo(fileName).c_str(), s_profile.zwo, s_workout, &err, &used);
  xml = String();
  if (!ok) {
    Serial.printf("[zwo] %s: %s\n", rel.c_str(), err);
    s_libNote = withoutZwo(fileName) + ": " + err;
    if (!s_profile.zwo.any()) s_libNote += " (setup page)";
    showLibrary();
    return;
  }
  Serial.printf("[zwo] %s: %u steps, %.0f s, %.0f m\n", rel.c_str(), (unsigned)s_workout.count,
                s_workout.totalSeconds, s_workout.totalMetres);
  // The reference paces the steps use, "~" where derived from another one.
  s_previewNote = "";
  for (int k = 0; k < Plan::kZwoPaces; k++) {
    if (!(used & (1u << k))) continue;
    if (s_previewNote.length()) s_previewNote += "  ";
    s_previewNote += String(Plan::zwoPaceName(k)) + (s_profile.zwo.secPerKm[k] > 0 ? " " : " ~") +
                     Ui::formatPace(Plan::zwoReferencePace(k, s_profile.zwo));
  }
  showPreview();
}

// ---- run ----------------------------------------------------------------------------

float clampSpeed(float k) { return constrain(k, kMinSpeedKmh, kMaxSpeedKmh); }

Ui::RunView runView() {
  const Telemetry t = Tele::snapshot();
  Ui::RunView v;
  v.title = s_isWorkout ? String(s_workout.name) : String("Free run");
  v.mode = s_mode;
  v.countdown = (int)((kStartCountdownMs - min(kStartCountdownMs, elapsedSince(s_countdownStartMs)) + 999) / 1000);
  v.treadmill = t.treadmillConnected;
  v.hrStrap = t.hrConnected;
  v.hrExpected = s_profile.hrm.set;
  v.workout = s_isWorkout;
  v.speedKmh = t.speedKmh;
  v.inclinePct = t.inclinePct;
  v.hr = t.hr;
  v.hrZone = s_profile.zones.hrZone(t.hr);
  v.movingS = s_movingS;
  const double dist = s_recording ? t.odometerM - s_baseOdo : 0;
  v.distanceKm = (float)(dist / 1000.0);
  v.kcal = (uint16_t)s_kcal;
  // Current pace from the belt speed, so it always matches the km/h shown.
  v.paceSecPerKm = t.speedKmh >= 0.5f ? 3600.0f / t.speedKmh : 0;
  if (Storage::stoppedFull()) v.alert = "Flash full: not saving";
  if (Net::timeValid()) {
    const time_t now = time(nullptr);
    struct tm local;
    localtime_r(&now, &local);
    char hhmm[8];
    strftime(hhmm, sizeof(hhmm), "%H:%M", &local);
    v.clock = hhmm;
  }

  if (s_isWorkout) {
    const Plan::RunnerState& r = s_runner.state();
    v.step = r.step;
    v.steps = (int)s_workout.count;
    v.finished = r.finished;
    v.targetKmh = r.targetKmh;
    v.overridden = r.overridden;
    v.remainingS = r.remainingS;
    v.remainingM = r.remainingM;
    v.remainingSEstimated = r.remainingSEstimated;
    v.remainingMEstimated = r.remainingMEstimated;
    v.timelineS = s_recording ? r.timelineS : -1;
    if (r.step >= 0 && (size_t)r.step + 1 < s_workout.count) {
      v.nextKmh = s_workout.steps[r.step + 1].kmhStart;
    } else {
      v.nextKmh = -1;
    }
    if (!s_recording && s_workout.count) v.targetKmh = s_workout.steps[0].kmhStart;
  } else {
    v.targetKmh = s_cmdKmh;
  }
  return v;
}

void command(float kmh, float incline) {
  const Telemetry t = Tele::snapshot();
  s_cmdKmh = clampSpeed(kmh);
  incline = constrain(incline, 0.0f, kMaxInclinePct);
  if (fabsf(incline - s_cmdIncline) >= 0.25f) s_inclineCmdMs = millis();
  s_cmdIncline = incline;
  Treadmill::requestSpeedIncline(s_cmdKmh, s_cmdIncline);
  s_sync.commanded(s_cmdKmh, t.speedKmh, millis());
}

void logEntry(uint8_t kind) {
  if (!s_recording) return;
  const Telemetry t = Tele::snapshot();
  Log::Entry e;
  // Samples are stamped with their second's scheduled time, not when the loop
  // got to it: otherwise a late loop pass repeats one second and skips the next.
  const uint32_t at = s_stampMs ? s_stampMs : millis();
  const int32_t sinceStart = (int32_t)(at - s_wallStartMs);
  e.t = sinceStart > 0 ? (uint32_t)sinceStart / 1000 : 0;
  e.distM = (float)(t.odometerM - s_baseOdo);
  e.altM = (float)(t.climbM - s_baseClimb);
  e.speedX100 = (uint16_t)lroundf(t.speedKmh * 100);
  e.hr = t.hr;
  e.kind = kind;
  e.inclX10 = (int16_t)lroundf(t.inclinePct * 10);
  e.kcal = (uint16_t)s_kcal;
  Storage::append(e);
}

// Console keys pressed before this run (or on the summary screen) mean nothing now.
void drainConsoleKeys() {
  uint8_t key;
  while (Tele::popButton(key)) {
  }
}

// workout nullptr = free run.
void enterRun(const Plan::Workout* workout) {
  if (!Storage::roomToRecord()) {
    showNoRoom();
    return;
  }
  drainConsoleKeys();
  s_isWorkout = workout != nullptr;
  if (workout != nullptr && workout != &s_workout) s_workout = *workout;
  s_state = State::Run;
  s_mode = Ui::RunMode::Connecting;
  s_resumeOnLink = false;
  s_recording = false;
  s_movingS = 0;
  s_kcal = 0;
  // A new run starts at its own speed (free run: the profile's start speed),
  // never at the last run's.
  s_cmdKmh = 0;
  s_inclSeen = -1;
  s_runner.reset();
  s_sync.reset();
  s_lastMemLogMs = 0;
  if (s_isWorkout) s_runner.begin(&s_workout);
  // Radio and heap to BLE for the run; Wi-Fi comes back for the upload.
  Net::off();
  BleManager::setPickerScan(false);
  BleManager::want(true, s_profile.hrm);
  SdCard::openLog();
  Ui::runBegin(runView(), s_isWorkout ? &s_workout : nullptr, s_profile.zones);
}

void leaveRun() {
  Ui::runEnd();
  BleManager::want(false, BleAddr());
  SdCard::closeLog();
}

void startCountdown() {
  s_resumeOnLink = false;
  s_mode = Ui::RunMode::Countdown;
  s_countdownStartMs = millis();
}

// Belt on, timer running.
void beginMoving() {
  const Telemetry t = Tele::snapshot();
  if (!s_recording) {
    Log::Header h;
    h.startUnix = (uint32_t)time(nullptr);
    h.eventId = s_isWorkout ? s_workout.eventId : 0;
    h.utcOffsetS = Net::utcOffsetSeconds();
    h.profile = (uint8_t)s_profileIndex;
    strlcpy(h.name, s_isWorkout ? s_workout.name : "Treadmill run", sizeof(h.name));
    if (!Net::timeValid()) Dbg::printf("[run] no clock: the recording's date will be wrong\n");
    s_recording = Storage::startRecording(h);
    if (!s_recording) {
      // Checked when the run screen opened; the belt doesn't start unrecorded.
      Dbg::printf("[run] can't start a recording: not starting\n");
      s_mode = Ui::RunMode::Ready;
      leaveRun();
      showNoRoom();
      return;
    }
    s_wallStartMs = millis();
    s_baseOdo = t.odometerM;
    s_baseClimb = t.climbM;
    s_movingS = 0;
    s_kcal = 0;
    s_lastSecondMs = millis();
  } else {
    logEntry(Log::kTimerStart);
  }

  float kmh = s_profile.freeRunKmh;
  float incline = t.inclinePct;
  if (s_isWorkout && s_runner.active()) {
    const Plan::RunnerState& r = s_runner.tick(s_movingS, (float)(t.odometerM - s_baseOdo), 0);
    if (r.targetKmh > 0) kmh = r.targetKmh;
    if (r.targetIncline >= 0) incline = r.targetIncline;
  } else if (s_cmdKmh > 0) {
    kmh = s_cmdKmh;  // resuming a free run
  }
  s_cmdKmh = clampSpeed(kmh);
  s_cmdIncline = constrain(incline, 0.0f, kMaxInclinePct);
  s_inclineCmdMs = millis();
  Treadmill::requestStart(s_cmdKmh, s_cmdIncline);
  s_sync.commanded(s_cmdKmh, t.speedKmh, millis());
  s_startCmdMs = millis();
  s_beltStoppedSinceMs = 0;
  s_lastSecondMs = millis();
  s_mode = Ui::RunMode::Running;
  Dbg::printf("[run] moving at %.1f km/h\n", s_cmdKmh);
}

void pause(bool sendStop) {
  if (s_mode != Ui::RunMode::Running) return;
  if (sendStop) Treadmill::requestStop();
  logEntry(Log::kTimerStop);
  s_mode = Ui::RunMode::Paused;
  s_resumeOnLink = false;
  Dbg::printf("[run] paused\n");
}

// The link is back and the belt never stopped: carry on without a tap. No
// start sequence: it is moving.
void resumeAfterLinkLoss(const Telemetry& t) {
  s_resumeOnLink = false;
  logEntry(Log::kTimerStart);
  if (s_isWorkout && s_runner.state().targetKmh > 0) {
    // A different belt speed now can't be read as a console change: the
    // reconnect dropped any command not yet sent, the belt may still be
    // getting to the last one, and console keys aren't seen while the link
    // is down. Put the step's speed and incline back, as at a step change;
    // console keys from here on are followed as usual.
    if (fabsf(t.speedKmh - s_cmdKmh) >= Plan::SpeedSync::kTolerance) {
      Dbg::printf("[run] belt at %.1f after the link came back: back to %.1f\n", t.speedKmh, s_cmdKmh);
    }
    command(s_cmdKmh, s_cmdIncline);
  } else {
    // Free run, or a step without a speed: nothing to go back to, the belt's
    // speed is the one to keep (SpeedSync follows it if it was still changing).
    s_cmdKmh = clampSpeed(t.speedKmh);
    s_sync.commanded(s_cmdKmh, t.speedKmh, millis());
  }
  s_startCmdMs = millis();
  s_beltStoppedSinceMs = 0;
  s_lastSecondMs = millis();
  s_mode = Ui::RunMode::Running;
  Dbg::printf("[run] treadmill back with the belt moving: resumed\n");
}

void showSummary() {
  s_state = State::Summary;
  Log::Summary sum;
  Storage::summarize(Storage::currentBase(), sum);
  const String title = s_isWorkout ? String(s_workout.name) : String("Run complete");
  Ui::runEnd();
  Ui::summary(title, sum, true);
}

void finishRun() {
  if (s_mode == Ui::RunMode::Running) pause(true);
  if (s_resumeOnLink) {
    // Paused by a dropped link: the belt is still running. The stop goes out
    // when the link is back (the treadmill stays wanted on the summary).
    s_resumeOnLink = false;
    Treadmill::requestStop();
    Dbg::printf("[run] finished with the link down: stopping the belt once it is back\n");
  }
  if (!s_recording) {
    leaveRun();
    showToday();
    return;
  }
  showSummary();
}

void keepRunning() {
  // Same recording, carrying on as a free run.
  drainConsoleKeys();
  s_isWorkout = false;
  s_runner.reset();
  s_state = State::Run;
  s_mode = Ui::RunMode::Paused;
  Ui::runBegin(runView(), nullptr, s_profile.zones);
  startCountdown();
}

void secondTick() {
  const Telemetry t = Tele::snapshot();
  s_movingS++;
  const float dist = (float)(t.odometerM - s_baseOdo);

  // QZ's model: watts from speed and incline, then kcal per second.
  if (t.speedKmh > 0) {
    const double w = s_profile.weightKg;
    const double pace = 60.0 / t.speedKmh;
    const double watts = 75.0 * (210.0 / pace) * w / 1000.0 + 9.8 * w * t.inclinePct / 100.0;
    s_kcal += ((0.048 * watts + 1.19) * w * 3.5 / 200.0) / 60.0;
  }

  if (s_isWorkout && s_runner.active()) {
    const int before = s_runner.state().step;
    const Plan::RunnerState& r = s_runner.tick(s_movingS, dist, t.speedKmh);
    if (r.stepChanged) {
      logEntry(Log::kLap);
      if (r.finished) {
        Dbg::printf("[run] workout complete\n");
        logEntry(Log::kSample);
        finishRun();
        return;
      }
      Dbg::printf("[run] step %d -> %d, target %.1f km/h, incline %.1f\n", before + 1, r.step + 1, r.targetKmh,
                  r.targetIncline);
    }
    // A step's incline is set when it starts; after that the screen and
    // console buttons may change it.
    const float incline = (r.stepChanged && r.targetIncline >= 0) ? r.targetIncline : s_cmdIncline;
    // Clamped as command() will, or a target past the limits is re-sent every
    // second and console changes never stick.
    const float kmh = r.targetKmh > 0 ? clampSpeed(r.targetKmh) : s_cmdKmh;
    if (fabsf(kmh - s_cmdKmh) >= 0.05f || fabsf(incline - s_cmdIncline) >= 0.05f) command(kmh, incline);
  }
  logEntry(Log::kSample);
}

void updateDisplayFrame() {
  const Telemetry t = Tele::snapshot();
  Domyos::DisplayValues v;
  v.elapsedS = s_movingS;
  v.distanceKm = s_recording ? (float)((t.odometerM - s_baseOdo) / 1000.0) : 0;
  v.kcal = (uint16_t)s_kcal;
  v.heartRate = t.hr;
  v.inclinePct = t.inclinePct;
  v.speedKmh = t.speedKmh;
  Treadmill::setDisplay(v);
}

void runLoop(uint8_t touchId) {
  const Telemetry t = Tele::snapshot();
  const uint32_t now = millis();

  // Treadmill link
  if (!t.treadmillConnected && s_wasTreadmill && s_mode == Ui::RunMode::Running) {
    Dbg::printf("[run] treadmill link lost\n");
    pause(false);
    s_resumeOnLink = true;
  }
  s_wasTreadmill = t.treadmillConnected;
  // Speed reads 0 from the drop until the new link's first status frame.
  if (s_resumeOnLink && s_mode == Ui::RunMode::Paused && t.treadmillConnected && t.speedKmh > 0) {
    resumeAfterLinkLoss(t);
  }
  if (s_mode == Ui::RunMode::Connecting && t.treadmillConnected) s_mode = Ui::RunMode::Ready;
  if (s_mode == Ui::RunMode::Ready && !t.treadmillConnected) s_mode = Ui::RunMode::Connecting;

  // Console keys
  uint8_t key;
  while (Tele::popButton(key)) {
    Dbg::printf("[run] console key 0x%02x\n", key);
    // Speed +/- and the preset keys (0x0e and up: speed and incline presets).
    if (key == (uint8_t)Domyos::Button::SpeedUp || key == (uint8_t)Domyos::Button::SpeedDown || key >= 0x0e) {
      s_sync.consoleKey();
    }
    if (key == (uint8_t)Domyos::Button::Start &&
        (s_mode == Ui::RunMode::Ready || s_mode == Ui::RunMode::Paused)) {
      startCountdown();
    } else if (key == (uint8_t)Domyos::Button::Stop) {
      if (s_mode == Ui::RunMode::Running) pause(true);
      if (s_mode == Ui::RunMode::Countdown) s_mode = s_recording ? Ui::RunMode::Paused : Ui::RunMode::Ready;
    }
  }

  // Touch
  switch (touchId) {
    case Ui::kBack:
      leaveRun();
      showToday();
      return;
    case Ui::kStart:
    case Ui::kResume:
      if (t.treadmillConnected) startCountdown();
      break;
    case Ui::kCancel:
      s_mode = s_recording ? Ui::RunMode::Paused : Ui::RunMode::Ready;
      break;
    case Ui::kPause:
      pause(true);
      break;
    case Ui::kSkip:
      if (s_isWorkout && s_runner.active()) {
        s_runner.skip(s_movingS, (float)(t.odometerM - s_baseOdo));
        logEntry(Log::kLap);
        s_runner.tick(s_movingS, (float)(t.odometerM - s_baseOdo), 0);
        if (s_runner.state().finished) {
          finishRun();
          return;
        }
      }
      break;
    case Ui::kFinish:
      finishRun();
      return;
    default:
      break;
  }

  if (s_mode == Ui::RunMode::Countdown && elapsedSince(s_countdownStartMs) >= kStartCountdownMs) {
    if (t.treadmillConnected) {
      beginMoving();
      if (s_state != State::Run) return;
    } else {
      s_mode = s_recording ? Ui::RunMode::Paused : Ui::RunMode::Connecting;
    }
  }

  if (s_mode == Ui::RunMode::Running) {
    // Every second of moving time.
    while (elapsedSince(s_lastSecondMs) >= 1000 && s_state == State::Run && s_mode == Ui::RunMode::Running) {
      s_lastSecondMs += 1000;
      s_stampMs = s_lastSecondMs;
      secondTick();
      s_stampMs = 0;
    }
    if (s_state != State::Run) return;

    // Console +/- and lost commands.
    if (t.statusMs != s_lastStatusMs) {
      s_lastStatusMs = t.statusMs;
      if (t.speedKmh > 0) {
        float console = 0;
        switch (s_sync.observe(t.speedKmh, now, console)) {
          case Plan::SpeedSync::Verdict::Resend:
            Dbg::printf("[run] resending %.1f\n", s_cmdKmh);
            Treadmill::requestSpeedIncline(s_cmdKmh, s_cmdIncline);
            break;
          case Plan::SpeedSync::Verdict::ConsoleOverride:
            Dbg::printf("[run] console set %.1f\n", console);
            s_cmdKmh = console;
            if (s_isWorkout) s_runner.setOverride(console);
            break;
          default:
            break;
        }
      }
      // Incline set on the console is followed - once it has settled, and
      // not while the deck is still moving to an incline we asked for.
      if (s_inclSeen < 0 || fabsf(t.inclinePct - s_inclSeen) >= 0.1f) {
        s_inclSeen = t.inclinePct;
        s_inclSeenSinceMs = now;
      }
      if (fabsf(t.inclinePct - s_cmdIncline) >= 0.5f && elapsedSince(s_inclineCmdMs) > 20000 &&
          elapsedSince(s_inclSeenSinceMs) > 3000) {
        Dbg::printf("[run] console incline %.1f\n", t.inclinePct);
        s_cmdIncline = t.inclinePct;
      }
    }

    // Belt stopped by something else (safety key, console power): pause.
    if (t.speedKmh <= 0 && elapsedSince(s_startCmdMs) > 8000) {
      if (s_beltStoppedSinceMs == 0) s_beltStoppedSinceMs = now;
      if (elapsedSince(s_beltStoppedSinceMs) > 3000) pause(false);
    } else {
      s_beltStoppedSinceMs = 0;
    }
  }

  if (s_state == State::Run) {
    // Heap and stack headroom, once a minute, into the debug log.
    if (s_lastMemLogMs == 0 || elapsedSince(s_lastMemLogMs) >= 60000) {
      s_lastMemLogMs = now | 1;
      Dbg::printf("[mem] heap free %u, largest %u, lowest %u; stack left: loop %u, ble %u\n",
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(), (unsigned)ESP.getMinFreeHeap(),
                  (unsigned)uxTaskGetStackHighWaterMark(nullptr), (unsigned)BleManager::stackLeft());
    }
    updateDisplayFrame();
    if (elapsedSince(s_lastUiMs) >= 200) {
      s_lastUiMs = now;
      Ui::runUpdate(runView());
    }
  }
}

// ---- after the run ----------------------------------------------------------------

// A run recorded before the clock was set has seconds since power-on as its
// start, which would date the FIT file around 2105. Once Wi-Fi has set the
// clock, a run from this power-up gets its real start back.
void fixUndatedStart(const String& base) {
  Log::Header h;
  if (!Storage::readHeader(base, h) || h.startUnix > kFirstValidUnix || !Net::timeValid()) return;
  if (!s_recording || base != Storage::currentBase()) return;  // an earlier power-up: unknown
  const uint32_t start = (uint32_t)time(nullptr) - elapsedSince(s_wallStartMs) / 1000;
  if (Storage::setStart(base, start)) Dbg::printf("[run] undated run %s now starts at %u\n", base.c_str(), start);
}

// Starts the run's upload once no other job is running.
void startUploadJob() {
  if (s_uploadStarted || s_uploadBase.isEmpty() || Jobs::busy()) return;
  if (s_backgroundUpload) {
    Jobs::acknowledge();  // its result is in the recordings list
    s_backgroundUpload = false;
  }
  s_uploadStarted = Jobs::upload(s_uploadBase);
  s_uploadRevShown = 0;
}

void showUploading() {
  s_state = State::Uploading;
  s_uploadStarted = false;
  s_line[0] = "Connecting...";
  Ui::message("Uploading", s_line, 1, nullptr, 0);
  startUploadJob();
  if (!s_uploadStarted) Ui::messageLine(0, "Waiting for an upload already running...", Ui::kAmber);
}

void saveAndUpload(const String& base, uint8_t profile) {
  BleManager::releaseAll();
  SdCard::closeLog();
  delay(300);
  ensureWifi();
  // Room for the run's files, if uploaded runs can make it.
  Storage::prune();
  fixUndatedStart(base);
  // Only services that are set up: the others would fail every time.
  const Profile p = Settings::profile(profile);
  if (!Storage::createUpload(base, profile, p.uploadStrava && p.stravaConnected(), p.uploadIcu && p.hasIcu())) {
    Dbg::printf("[run] %s: can't save the upload status, flash full\n", base.c_str());
    s_recording = false;
    s_line[0] = "The device is full: the run could not be saved.";
    s_line[1] = "Its recording is kept, and offered again at the";
    s_line[2] = "next start. Runs waiting to upload: " + String(pendingCount()) + ".";
    s_line[3] = "They upload with Wi-Fi, which frees the room;";
    s_line[4] = "or delete runs on the setup page.";
    showNotice("Not saved", 5, State::Profiles);
    return;
  }
  // If it doesn't fit, the upload tries again and says so.
  Storage::exportFit(base);
  SdCard::archive(base);
  s_uploadBase = base;
  showUploading();
}

void uploadLoop(uint8_t touchId) {
  startUploadJob();
  const Jobs::Status st = Jobs::status();
  if (s_uploadStarted && st.revision != s_uploadRevShown && !st.done) {
    for (int i = 0; i < st.lineCount; i++) Ui::messageLine(i, st.lines[i], st.colors[i]);
    s_uploadRevShown = st.revision;
  }
  if (s_uploadStarted && st.done && st.kind == Jobs::Kind::Upload) {
    Jobs::acknowledge();
    s_uploadStarted = false;  // shown; a later job's result is not this one's
    s_uploadBase = "";
    const Ui::Button b[] = {{"Done", Ui::kDone, Ui::kGreen}};
    // Keep the lines, add the button.
    Ui::message(st.ok ? "Uploaded" : "Upload incomplete", st.lines, st.lineCount, b, 1, st.colors);
    if (!st.ok) {
      Ui::messageLine(st.lineCount, "Saved on the device; it retries on the next start.", Ui::kAmber);
    } else if (st.lineCount == 0) {
      Ui::messageLine(0, "Saved on the device (no upload is set up).", 0xFFFF);
    }
  }
  if (touchId == Ui::kDone) {
    s_recording = false;
    showProfiles();
  }
}

// ---- boot ---------------------------------------------------------------------------

void checkRecovery() {
  String base;
  if (!Storage::findUnfinished(base)) {
    showProfiles();
    return;
  }
  s_recoverBase = base;
  Log::Header h;
  Log::Summary sum;
  Storage::readHeader(base, h);
  Storage::summarize(base, sum);
  char when[32] = "";
  const time_t t = h.startUnix;
  strftime(when, sizeof(when), "%a %d %b %H:%M", localtime(&t));
  s_state = State::Recover;
  s_line[0] = "A run was cut off before it was saved:";
  s_line[1] = String(h.name) + " (" + Settings::profile(h.profile).name + ")";
  s_line[2] = String(when);
  s_line[3] = String(sum.total.distanceM() / 1000.0f, 2) + " km in " + Ui::formatDuration(sum.total.timerS);
  const Ui::Button b[] = {{"Delete", Ui::kDiscard, Ui::kRed}, {"Save", Ui::kRecover, Ui::kGreen}};
  Ui::message("Unfinished run", s_line, 4, b, 2);
}

// Why the last restart happened; a crash or watchdog also goes in the flash log.
__attribute__((noinline)) void noteResetReason() {
  const esp_reset_reason_t r = esp_reset_reason();
  const char* why = nullptr;
  switch (r) {
    case ESP_RST_PANIC: why = "crash (panic)"; break;
    case ESP_RST_INT_WDT: why = "interrupt watchdog"; break;
    case ESP_RST_TASK_WDT: why = "task watchdog"; break;
    case ESP_RST_WDT: why = "watchdog"; break;
    case ESP_RST_BROWNOUT: why = "brownout (supply voltage dropped)"; break;
    default: break;
  }
  Serial.printf("[boot] reset reason %d%s%s\n", (int)r, why ? ": " : "", why ? why : "");
  if (why == nullptr) return;
  size_t addr = 0, size = 0;
  const bool dump = esp_core_dump_image_get(&addr, &size) == ESP_OK;
  Storage::logUpload(String("restarted after a ") + why +
                     (dump ? ", core dump saved (" + String((unsigned)size) + " bytes)" : String("")) + ", firmware " +
                     firmwareVersion());
}

// USB serial commands, for reading logs on a PC without the setup page:
//   logs        the debug logs on the SD card, newest first
//   log <name>  one of them
//   flashlog    the upload and restart log on flash
//   stack       the least stack the loop and BLE tasks have had left
// Not inlined: loop()'s frame is under every recording write during a run.
__attribute__((noinline)) void serialCommands() {
  static String line;
  while (Serial.available()) {
    const char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (line.length() < 64) line += c;
      continue;
    }
    line.trim();
    if (line == "logs") {
      String names[24];
      const size_t n = SdCard::listLogs(names, 24);
      Serial.printf("---begin logs (%u)\n", (unsigned)n);
      for (size_t i = 0; i < n; i++) Serial.println(names[i]);
      Serial.println("---end");
    } else if (line.startsWith("log ")) {
      Serial.println("---begin " + line.substring(4));
      if (!SdCard::printLog(line.substring(4), Serial)) Serial.println("(can't read it)");
      Serial.println("---end");
    } else if (line == "stack") {
      Serial.printf("stack left: loop %u, ble %u\n", (unsigned)uxTaskGetStackHighWaterMark(nullptr),
                    (unsigned)BleManager::stackLeft());
    } else if (line == "flashlog") {
      Serial.println("---begin flashlog");
      Serial.print(Storage::uploadLog());
      Serial.println("---end");
    } else if (line.length()) {
      Serial.println("commands: logs, log <name>, flashlog, stack");
    }
    line = "";
  }
}

void boot() {
  s_line[0] = "Starting...";
  Ui::message("Domyos Companion", s_line, 1, nullptr, 0);
  Settings::begin();
  Net::applyTimeZone();
  Storage::begin();
  SdCard::begin();
  if (SdCard::status() == SdCard::Status::Ready) {
    s_line[0] = "Copying runs to the SD card...";
    Ui::message("Domyos Companion", s_line, 1, nullptr, 0);
    SdCard::syncArchive();
  }
  // Before anything writes: a full flash crashes LittleFS (see Config.h).
  Storage::prune();
  Https::begin();
  BleManager::begin();
  Jobs::begin();

  const GlobalSettings g = Settings::global();
  if (g.wifiSsid[0]) {
    s_line[0] = "Joining Wi-Fi " + String(g.wifiSsid) + "...";
    Ui::message("Domyos Companion", s_line, 1, nullptr, 0);
    if (Net::connectStation()) {
      s_line[1] = "Setting the clock...";
      Ui::message("Domyos Companion", s_line, 2, nullptr, 0);
      Net::syncTime();
    }
  }
  if (!Net::online() && !g.wifiSsid[0]) {
    Net::startAccessPoint();
  }
  SetupServer::begin();
  noteResetReason();

  if (Net::mode() == Net::Mode::AccessPoint) {
    s_state = State::Settings;
    s_line[0] = "First-time setup:";
    s_line[1] = "1. Join the Wi-Fi network \"" + String(kApName) + "\"";
    s_line[2] = "2. Open http://" + Net::address() + "/";
    s_line[3] = "3. Enter your Wi-Fi; the device restarts";
    const Ui::Button b[] = {{"Continue offline", Ui::kBack, Ui::kGrey}};
    Ui::message("Setup", s_line, 4, b, 1);
    return;
  }
  Serial.printf("[heap] %u free, largest block %u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  if (!Net::online()) Serial.println("[boot] offline");
  checkRecovery();
  if (Net::online() && pendingCount() > 0 && Jobs::upload("")) s_backgroundUpload = true;
}

void showSettings() {
  s_state = State::Settings;
  const GlobalSettings g = Settings::global();
  s_line[0] = "Wi-Fi: " + (Net::online() ? String(g.wifiSsid) + "  " + Net::address()
                                         : Net::mode() == Net::Mode::AccessPoint
                                               ? "setup network " + String(kApName)
                                               : String("offline"));
  s_line[1] = Net::online() ? "Setup page: http://" + String(kHostname) + ".local/"
                            : "Setup page: http://" + Net::address() + "/";
  s_line[2] = "Treadmill: " + (g.treadmill.set ? String(g.treadmillName) : String("found on first run"));
  s_line[3] = "Storage: " + String(LittleFS.usedBytes() / 1024) + " of " + String(LittleFS.totalBytes() / 1024) +
              " KB, " + String(pendingCount()) + " to upload";
  s_line[4] = SdCard::statusText();
  s_line[5] = "Firmware: " + String(firmwareVersion());
  const Ui::Button b[] = {{"Back", Ui::kBack, Ui::kGrey}, {"Setup Wi-Fi", Ui::kAccessPoint, Ui::kBlue},
                          {"Restart", Ui::kReboot, Ui::kRed}};
  Ui::message("Device", s_line, 6, b, 3);
}

void refreshHrPicker(bool force) {
  Registry::Entry rows[5];
  const size_t n = Registry::list(Registry::Role::HeartRate, rows, 5);
  bool same = !force && n == s_hrRowsShown;
  for (size_t i = 0; same && i < n; i++) {
    same = strcmp(rows[i].name, s_hrRows[i].name) == 0 && rows[i].connectable == s_hrRows[i].connectable;
  }
  if (same) return;
  memcpy(s_hrRows, rows, sizeof(rows));
  s_hrRowCount = n;
  s_hrRowsShown = n;
  Ui::hrPicker(s_hrRows, n, s_profile.hrm.set ? String(s_profile.hrmName) : String("none"));
}

void doAfterJob() {
  switch (s_after) {
    case After::Run:
      enterRun(s_afterWorkout);
      break;
    case After::FreeRun:
      enterRun(nullptr);
      break;
    case After::PairHr:
      s_state = State::HrPicker;
      BleManager::setPickerScan(true);
      refreshHrPicker(true);
      break;
  }
}

// Runs `what` now, or once the background job (an upload) has finished.
void whenJobIdle(After what, const Plan::Workout* workout) {
  s_after = what;
  s_afterWorkout = workout;
  if (!Jobs::busy()) {
    doAfterJob();
    return;
  }
  s_state = State::WaitJob;
  s_line[0] = "Finishing a background upload or download...";
  const Ui::Button b[] = {{"Back", Ui::kBack, Ui::kGrey}};
  Ui::message("One moment", s_line, 1, b, 1);
}

}  // namespace

// HTTPS only just fits in the heap; a failed allocation is worth a log line.
static void onAllocFail(size_t size, uint32_t caps, const char* fn) {
  ets_printf("[heap] alloc of %u (caps 0x%x) failed in %s; free %u, largest %u\n", (unsigned)size, (unsigned)caps, fn,
                 (unsigned)heap_caps_get_free_size(caps), (unsigned)heap_caps_get_largest_free_block(caps));
}

void setup() {
  heap_caps_register_failed_alloc_callback(onAllocFail);
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[boot] Domyos Companion %s\n", firmwareVersion());
  Ui::begin();
  boot();
}

void loop() {
  const uint8_t touchId = Ui::pollTouch();
  Net::loop();
  SdCard::loop();
  if (s_state != State::Run) {
    SetupServer::loop();
    serialCommands();
  }

  BleAddr found;
  char foundName[24];
  if (BleManager::takeDiscoveredTreadmill(found, foundName, sizeof(foundName))) {
    GlobalSettings g = Settings::global();
    g.treadmill = found;
    strlcpy(g.treadmillName, foundName, sizeof(g.treadmillName));
    Settings::saveGlobal(g);
    Serial.printf("[boot] treadmill saved: %s\n", foundName);
  }

  // Saved on the setup page: keep the chosen profile's copy current (race
  // paces, Strava tokens, zones), so nothing saves an old copy over it.
  if (s_state != State::Run && SetupServer::takeSettingsChanged()) {
    s_profile = Settings::profile(s_profileIndex);
    if (s_state == State::Profiles) showProfiles();
  }

  // Not during a run (Wi-Fi is off) or while a run's own upload is shown.
  if (s_state != State::Run && s_state != State::Uploading && SetupServer::takeUploadRequest() && !Jobs::busy()) {
    s_backgroundUpload = Jobs::upload("");
  }
  if (s_backgroundUpload && s_state != State::Uploading) {
    const Jobs::Status st = Jobs::status();
    if (st.done && st.kind == Jobs::Kind::Upload) {
      Jobs::acknowledge();
      s_backgroundUpload = false;
      if (s_state == State::Profiles) showProfiles();  // pending count changed
    }
  }

  switch (s_state) {
    case State::Boot:
      break;

    case State::Recover:
      if (touchId == Ui::kDiscard) {
        Storage::deleteRun(s_recoverBase);
        checkRecovery();
      } else if (touchId == Ui::kRecover) {
        Log::Header h;
        Storage::readHeader(s_recoverBase, h);
        saveAndUpload(s_recoverBase, h.profile);
      }
      break;

    case State::Profiles:
      if (touchId >= Ui::kProfile0 && touchId < Ui::kProfile0 + kMaxProfiles) {
        selectProfile(touchId - Ui::kProfile0);
      } else if (touchId == Ui::kSettings) {
        showSettings();
      }
      break;

    case State::Fetching: {
      if (!s_fetchStarted) {
        // A background upload may still be running; the fetch waits for it.
        if (!Jobs::busy()) {
          if (s_backgroundUpload) {
            s_backgroundUpload = false;  // its result is in the recordings list
            Jobs::acknowledge();
          }
          s_fetchStarted = Jobs::fetchDay(s_profileIndex);
        }
      } else {
        const Jobs::Status st = Jobs::status();
        if (st.done && st.kind == Jobs::Kind::FetchDay) {
          Jobs::acknowledge();
          s_fetchStarted = false;
          s_dayCount = Jobs::day().count;
          s_dayNote = Jobs::day().error;
          s_profile = Settings::profile(s_profileIndex);  // zones may have been updated
          showToday();
          break;
        }
      }
      if (touchId == Ui::kCancel) {
        // The fetch carries on into Jobs::day(); its late result is never
        // shown (s_dayCount stays 0) and the next fetch waits for it.
        s_fetchStarted = false;
        s_dayCount = 0;
        s_dayNote = "Skipped";
        showToday();
      }
      break;
    }

    case State::Library:
      if (touchId >= Ui::kLibRow0 && touchId < Ui::kLibRow0 + Ui::kLibRows) {
        const int extra = s_libPath.isEmpty() ? 1 : 0;
        const int i = s_libPage * Ui::kLibRows + (touchId - Ui::kLibRow0) - extra;
        if (i < 0) {
          Plan::diagnosticWorkout(s_workout);
          s_previewNote = "";
          showPreview();
        } else if (i < (int)s_libEntries.size()) {
          const SdCard::DirEntry e = s_libEntries[i];
          const String rel = s_libPath.isEmpty() ? e.name : s_libPath + "/" + e.name;
          if (e.dir) {
            openLibrary(rel);
          } else {
            pickZwo(rel, e.name);
          }
        }
      } else if (touchId == Ui::kPrevPage) {
        s_libPage--;
        showLibrary();
      } else if (touchId == Ui::kNextPage) {
        s_libPage++;
        showLibrary();
      } else if (touchId == Ui::kBack) {
        if (s_libPath.isEmpty()) {
          closeLibrary();
          showToday();
        } else {
          const int slash = s_libPath.lastIndexOf('/');
          openLibrary(slash < 0 ? String() : s_libPath.substring(0, slash));
        }
      }
      break;

    case State::Preview:
      if (touchId == Ui::kStartWorkout) {
        closeLibrary();
        whenJobIdle(After::Run, &s_workout);
      } else if (touchId == Ui::kBack) {
        showLibrary();
      }
      break;

    case State::Today:
      if (touchId >= Ui::kWorkout0 && touchId < Ui::kWorkout0 + Jobs::kMaxWorkouts) {
        s_selected = touchId - Ui::kWorkout0;
        showToday();
      } else if (touchId == Ui::kStartWorkout && s_dayCount > 0) {
        whenJobIdle(After::Run, &Jobs::day().workouts[s_selected]);
      } else if (touchId == Ui::kFreeRun) {
        whenJobIdle(After::FreeRun, nullptr);
      } else if (touchId == Ui::kLibrary) {
        openLibrary("");
      } else if (touchId == Ui::kPairHr) {
        whenJobIdle(After::PairHr, nullptr);
      } else if (touchId == Ui::kBack) {
        ensureWifi();
        showProfiles();
      }
      break;

    case State::HrPicker:
      if (elapsedSince(s_lastUiMs) > 2000) {
        s_lastUiMs = millis();
        refreshHrPicker(false);
      }
      if (touchId >= Ui::kHrRow0 && touchId < Ui::kHrRow0 + 5 && (size_t)(touchId - Ui::kHrRow0) < s_hrRowCount) {
        // Only the strap changes, on what is saved now (the setup page may
        // have changed the rest since the profile was picked).
        const Registry::Entry& e = s_hrRows[touchId - Ui::kHrRow0];
        Profile p = Settings::profile(s_profileIndex);
        memcpy(p.hrm.val, e.addr, 6);
        p.hrm.type = e.addrType;
        p.hrm.set = true;
        strlcpy(p.hrmName, e.name, sizeof(p.hrmName));
        Settings::saveProfile(s_profileIndex, p);
        s_profile = p;
      } else if (touchId == Ui::kHrNone) {
        Profile p = Settings::profile(s_profileIndex);
        p.hrm = BleAddr();
        p.hrmName[0] = 0;
        Settings::saveProfile(s_profileIndex, p);
        s_profile = p;
      }
      if (touchId == Ui::kBack || touchId == Ui::kHrNone ||
          (touchId >= Ui::kHrRow0 && touchId < Ui::kHrRow0 + 5)) {
        BleManager::setPickerScan(false);
        s_hrRowsShown = SIZE_MAX;
        showToday();
      }
      break;

    case State::Settings:
      if (touchId == Ui::kBack) {
        showProfiles();
      } else if (touchId == Ui::kAccessPoint) {
        Net::off();
        Net::startAccessPoint();
        showSettings();
      } else if (touchId == Ui::kReboot) {
        ESP.restart();
      }
      break;

    case State::Run:
      runLoop(touchId);
      break;

    case State::Summary:
      if (touchId == Ui::kUpload) {
        logEntry(Log::kEnd);
        Storage::finishRecording();
        saveAndUpload(Storage::currentBase(), (uint8_t)s_profileIndex);
      } else if (touchId == Ui::kKeepRunning) {
        keepRunning();
      } else if (touchId == Ui::kDiscard) {
        s_state = State::ConfirmDiscard;
        s_line[0] = "The run will be deleted and not uploaded.";
        const Ui::Button b[] = {{"Keep it", Ui::kCancel, Ui::kGrey}, {"Delete", Ui::kConfirm, Ui::kRed}};
        Ui::message("Discard run?", s_line, 1, b, 2);
      }
      break;

    case State::ConfirmDiscard:
      if (touchId == Ui::kConfirm) {
        Storage::discardRecording();
        s_recording = false;
        BleManager::releaseAll();
        SdCard::closeLog();
        ensureWifi();
        showProfiles();
      } else if (touchId == Ui::kCancel) {
        showSummary();
      }
      break;

    case State::Uploading:
      uploadLoop(touchId);
      break;

    case State::Notice:
      if (touchId == Ui::kDone) {
        if (s_noticeNext == State::Profiles) {
          showProfiles();
        } else {
          showToday();
        }
      }
      break;

    case State::WaitJob:
      if (touchId == Ui::kBack) {
        showToday();
      } else if (!Jobs::busy()) {
        if (s_backgroundUpload) {
          Jobs::acknowledge();  // its result is in the recordings list
          s_backgroundUpload = false;
        }
        doAfterJob();
      }
      break;
  }

  delay(5);
}
