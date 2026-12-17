#include "Jobs.h"

#include <LittleFS.h>

#include <functional>

#include "Config.h"
#include "Intervals.h"
#include "Strava.h"
#include "Wifi.h"
#include "ble/BleManager.h"
#include "record/Storage.h"
#include "store/Settings.h"

namespace {

constexpr uint16_t kOk = 0x07E0;
constexpr uint16_t kFail = 0xF800;
constexpr uint16_t kInfo = 0xFFFF;

SemaphoreHandle_t s_lock = nullptr;
TaskHandle_t s_task = nullptr;
Jobs::Status s_status;
Jobs::Day s_day;

Jobs::Kind s_kind = Jobs::Kind::None;
int s_profile = 0;
String s_base;

// Jobs::call(): a function from another task, run here for the deep stack.
const std::function<void()>* s_call = nullptr;
SemaphoreHandle_t s_callDone = nullptr;

// TLS needs about 45 KB of heap, which is only free with the BLE stack off.
// releaseAll() stops it within a few ms; don't wait for a stack still in use.
void waitForBleOff() {
  const uint32_t start = millis();
  while (!BleManager::stackOff() && millis() - start < 3000) delay(20);
  Serial.printf("[job] heap free %u, largest block %u%s\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap(), BleManager::stackOff() ? "" : " (BLE still on)");
}

struct Guard {
  Guard() { xSemaphoreTake(s_lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(s_lock); }
};

void line(int i, const String& text, uint16_t color = kInfo) {
  Guard g;
  if (i < 0 || i >= Jobs::kLines) return;
  s_status.lines[i] = text;
  s_status.colors[i] = color;
  if (i + 1 > s_status.lineCount) s_status.lineCount = i + 1;
  s_status.revision++;
  Serial.printf("[job] %s\n", text.c_str());
}

// Network errors are worth retrying later; a 4xx that is not about auth or
// rate limits will fail the same way every time.
bool permanent(const Https::Result& r) {
  return r.status >= 400 && r.status < 500 && r.status != 401 && r.status != 408 && r.status != 429;
}

bool runFetchDay() {
  s_day.count = 0;
  s_day.error = "";
  const Profile p = Settings::profile(s_profile);
  if (!p.hasIcu()) {
    s_day.error = "intervals.icu is not set up for this profile";
    return false;
  }
  if (!Net::online() || !Net::timeValid()) {
    s_day.error = "offline";
    return false;
  }
  line(0, "Fetching today's plan...");
  Https::Result r = Intervals::fetchDay(p, Net::today(), s_day.workouts, Jobs::kMaxWorkouts, s_day.count);
  if (!r.ok()) {
    s_day.error = r.error;
    return false;
  }
  Plan::Zones z;
  if (Intervals::fetchZones(p, z).ok()) Settings::saveZones(s_profile, z);
  return true;
}

// Heap when the current attempt began (see withRetries).
uint32_t s_freeBefore = 0, s_blockBefore = 0;

// Kept on flash (Recordings page) as well as on serial.
void logResult(const String& base, const char* service, const Https::Result& r, const String& msg) {
  char tail[96];
  snprintf(tail, sizeof(tail), " (heap free %u, largest block %u; before: %u, %u)", (unsigned)ESP.getFreeHeap(),
           (unsigned)ESP.getMaxAllocHeap(), (unsigned)s_freeBefore, (unsigned)s_blockBefore);
  const String text = base + " " + service + ": " +
                      (r.ok() ? "OK " + msg : "FAILED status " + String(r.status) + " " + msg) + tail;
  Serial.printf("[job] %s\n", text.c_str());
  Storage::logUpload(text);
}

// The request never reached the server whole (no connection, or it broke
// while the headers or file were being sent), so sending it again cannot make
// a duplicate. A safety net for network trouble.
bool unsent(const Https::Result& r) { return r.status <= -1 && r.status >= -4; }
constexpr int kAttempts = 3;

// Runs `attempt` until it succeeds, fails for good, or kAttempts are used.
template <typename F>
Https::Result withRetries(const String& base, const char* service, int row, F attempt) {
  for (int i = 1;; i++) {
    s_freeBefore = ESP.getFreeHeap();
    s_blockBefore = ESP.getMaxAllocHeap();
    Https::Result r = attempt();
    if (r.ok() || !unsent(r) || i == kAttempts) return r;
    logResult(base, service, r, r.error + " (will retry)");
    line(row, String(service) + ": retrying (" + String(i + 1) + "/" + String(kAttempts) + ")...");
    delay(5000 * i);
  }
}

void uploadOne(const String& base, int& row) {
  Storage::Upload u;
  if (!Storage::loadUpload(base, u)) {
    line(row++, base + ": not saved, nothing to upload", kFail);
    return;
  }
  const Profile p = Settings::profile(u.profile);
  Log::Header h;
  Storage::readHeader(base, h);
  const String title = u.name.length() ? u.name : base;

  // Recorded before the clock was set, on an earlier power-up: its FIT file
  // would be dated around 2105. Kept on the device (and downloadable).
  if (h.startUnix <= kFirstValidUnix) {
    const String why = "no date: recorded before the clock was set";
    if (u.icu == Storage::State::Pending) {
      u.icu = Storage::State::Failed;
      u.icuMsg = why;
    }
    if (u.strava == Storage::State::Pending) {
      u.strava = Storage::State::Failed;
      u.stravaMsg = why;
    }
    Storage::saveUpload(u);
    Storage::logUpload(base + " " + why);
    line(row++, title + ": " + why, kFail);
    return;
  }

  if (!LittleFS.exists(Storage::fitPath(base)) && !Storage::exportFit(base)) {
    line(row++, title + ": no FIT file", kFail);
    return;
  }
  // Each upload opens the file itself (see Https::postMultipart).
  const String fitPath = Storage::fitPath(base);
  const String fileName = "domyos-" + base + ".fit";

  if (u.icu == Storage::State::Pending) {
    line(row, "intervals.icu: uploading...");
    if (!p.hasIcu()) {
      u.icu = Storage::State::Failed;
      u.icuMsg = "not set up";
    } else {
      String id;
      Https::Result r = withRetries(base, "intervals.icu", row,
                                    [&] { return Intervals::upload(p, fitPath, fileName, title, h.eventId, id); });
      if (r.ok()) {
        u.icu = Storage::State::Done;
        u.icuMsg = id;
      } else {
        u.icuMsg = r.error;
        if (permanent(r)) u.icu = Storage::State::Failed;
      }
      logResult(base, "intervals.icu", r, u.icuMsg);
    }
    Storage::saveUpload(u);
    line(row++, "intervals.icu: " + String(u.icu == Storage::State::Done ? "OK " : "FAILED ") + u.icuMsg,
         u.icu == Storage::State::Done ? kOk : kFail);
  }

  if (u.strava == Storage::State::Pending) {
    line(row, "Strava: uploading...");
    if (!p.stravaConnected()) {
      u.strava = Storage::State::Failed;
      u.stravaMsg = "not connected";
    } else {
      String id;
      Https::Result r =
          withRetries(base, "Strava", row, [&] { return Strava::upload(u.profile, fitPath, fileName, title, id); });
      if (r.ok()) {
        u.strava = Storage::State::Done;
        u.stravaMsg = id;
      } else {
        u.stravaMsg = r.error;
        // Left pending, a refused file would be retried at every start and
        // never pruned, until such runs fill the flash.
        if (permanent(r) || r.status == Strava::kRejected) u.strava = Storage::State::Failed;
      }
      logResult(base, "Strava", r, u.stravaMsg);
    }
    Storage::saveUpload(u);
    line(row++, "Strava: " + String(u.strava == Storage::State::Done ? "OK " : "FAILED ") + u.stravaMsg,
         u.strava == Storage::State::Done ? kOk : kFail);
  }
}

bool runUpload() {
  if (!Net::online()) {
    line(0, "No Wi-Fi: saved, will upload later", kFail);
    return false;
  }
  String bases[8];
  size_t n = 0;
  if (s_base.length()) {
    bases[n++] = s_base;
  } else {
    n = Storage::pendingUploads(bases, 8);
  }
  int row = 0;
  for (size_t i = 0; i < n; i++) uploadOne(bases[i], row);
  Storage::prune();
  // OK only if nothing is left pending for what we were asked to do.
  for (size_t i = 0; i < n; i++) {
    Storage::Upload u;
    if (!Storage::loadUpload(bases[i], u)) return false;  // never saved
    if (u.strava != Storage::State::Done && u.strava != Storage::State::Off ||
        u.icu != Storage::State::Done && u.icu != Storage::State::Off) {
      return false;
    }
  }
  return true;
}

void task(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    waitForBleOff();
    if (s_call != nullptr) {
      (*s_call)();
      s_call = nullptr;
      xSemaphoreGive(s_callDone);
      continue;
    }
    bool ok = false;
    if (s_kind == Jobs::Kind::FetchDay) ok = runFetchDay();
    if (s_kind == Jobs::Kind::Upload) ok = runUpload();
    Guard g;
    s_status.running = false;
    s_status.done = true;
    s_status.ok = ok;
  }
}

bool start(Jobs::Kind kind) {
  {
    Guard g;
    if (s_status.running) return false;
    s_status = Jobs::Status();
    s_status.kind = kind;
    s_status.running = true;
  }
  s_kind = kind;
  xTaskNotifyGive(s_task);
  return true;
}

}  // namespace

namespace Jobs {

void begin() {
  s_lock = xSemaphoreCreateMutex();
  s_callDone = xSemaphoreCreateBinary();
  // TLS needs a deep stack.
  xTaskCreatePinnedToCore(task, "jobs", 12288, nullptr, 1, &s_task, 0);
}

bool busy() {
  Guard g;
  return s_status.running || s_call != nullptr;
}

bool call(const std::function<void()>& fn) {
  {
    Guard g;
    if (s_status.running || s_call != nullptr) return false;
    s_call = &fn;
  }
  xTaskNotifyGive(s_task);
  xSemaphoreTake(s_callDone, portMAX_DELAY);
  return true;
}

Status status() {
  Guard g;
  return s_status;
}

void acknowledge() {
  Guard g;
  s_status.done = false;
}

bool fetchDay(int profile) {
  if (busy()) return false;
  s_profile = profile;
  return start(Kind::FetchDay);
}

Day& day() { return s_day; }

bool upload(const String& base) {
  if (busy()) return false;
  s_base = base;
  return start(Kind::Upload);
}


}  // namespace Jobs
