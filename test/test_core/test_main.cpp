// Host-side tests for lib/core: pio test -e native
#include <ArduinoJson.h>
#include <unity.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "ActivityLog.h"
#include "DomyosProtocol.h"
#include "FitWriter.h"
#include "Runner.h"
#include "SpeedSync.h"
#include "Workout.h"
#include "Zwo.h"

void setUp() {}
void tearDown() {}

static std::string fixturePath(const char* name) {
  std::string here = __FILE__;
  const size_t slash = here.rfind('/');
  std::string dir = here.substr(0, slash);           // test/test_core
  dir = dir.substr(0, dir.rfind('/'));                // test
  return dir + "/fixtures/" + name;
}

static std::string readFile(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return "";
  std::string s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}

// ---------------------------------------------------------------------------
// Protocol
// ---------------------------------------------------------------------------

static void checkSealed(const uint8_t* frame, size_t len) {
  TEST_ASSERT_EQUAL_HEX8(Domyos::checksum(frame, len - 1), frame[len - 1]);
}

void test_static_frame_checksums() {
  checkSealed(Domyos::kInit1, sizeof(Domyos::kInit1));
  checkSealed(Domyos::kInit2, sizeof(Domyos::kInit2));
  checkSealed(Domyos::kInitStart, sizeof(Domyos::kInitStart));
  checkSealed(Domyos::kInitStart2, sizeof(Domyos::kInitStart2));
  checkSealed(Domyos::kInitStart3, sizeof(Domyos::kInitStart3));
  checkSealed(Domyos::kInitStart4, sizeof(Domyos::kInitStart4));
  checkSealed(Domyos::kInitStart5, sizeof(Domyos::kInitStart5));
  checkSealed(Domyos::kNoop, sizeof(Domyos::kNoop));
  checkSealed(Domyos::kStop, sizeof(Domyos::kStop));

  // Split frames: checksum over head + tail.
  uint8_t joined[27];
  memcpy(joined, Domyos::kStart8, 20);
  memcpy(joined + 20, Domyos::kStart9, 7);
  checkSealed(joined, 27);
  memcpy(joined, Domyos::kStart10, 20);
  memcpy(joined + 20, Domyos::kStart11, 3);
  checkSealed(joined, 23);
  TEST_ASSERT_EQUAL_HEX8(0x94, joined[22]);
  memcpy(joined, Domyos::kStart12, 20);
  memcpy(joined + 20, Domyos::kStart13, 7);
  checkSealed(joined, 27);
}

void test_speed_incline_frame() {
  uint8_t f[Domyos::kSpeedInclineLen];
  Domyos::buildSpeedIncline(11.7f, 1.5f, f);
  TEST_ASSERT_EQUAL_HEX8(0xf0, f[0]);
  TEST_ASSERT_EQUAL_HEX8(0xad, f[1]);
  TEST_ASSERT_EQUAL_HEX8(0x00, f[4]);
  TEST_ASSERT_EQUAL_HEX8(117, f[5]);
  TEST_ASSERT_EQUAL_HEX8(0x00, f[13]);
  TEST_ASSERT_EQUAL_HEX8(15, f[14]);
  TEST_ASSERT_EQUAL_HEX8(0xff, f[18]);
  checkSealed(f, sizeof(f));

  // Same layout as QZ's start frame 10+11 (0.5 km/h, 0 %) apart from byte 18.
  Domyos::buildSpeedIncline(0.5f, 0.0f, f);
  uint8_t start[23];
  memcpy(start, Domyos::kStart10, 20);
  memcpy(start + 20, Domyos::kStart11, 3);
  for (int i = 0; i < 22; i++) {
    if (i == 18) continue;
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(start[i], f[i], "byte differs from QZ start frame");
  }

  // Incline only moves in 0.5 % steps and never below 0.
  Domyos::buildSpeedIncline(8.0f, 1.3f, f);
  TEST_ASSERT_EQUAL_UINT8(15, f[14]);
  Domyos::buildSpeedIncline(8.0f, -2.0f, f);
  TEST_ASSERT_EQUAL_UINT8(0, f[14]);
  // 7.5 km/h must not round down to 7.4 through float error.
  Domyos::buildSpeedIncline(3600.0f / 480.0f, 0, f);
  TEST_ASSERT_EQUAL_UINT8(75, f[5]);
}

void test_display_frame_no_wrap() {
  Domyos::DisplayValues v;
  v.elapsedS = 6000;  // 1:40:00 -> hh:mm
  v.distanceKm = 30.5f;
  v.kcal = 400;
  v.heartRate = 165;
  v.inclinePct = 2.0f;
  v.speedKmh = 11.7f;
  uint8_t f[Domyos::kDisplayLen];
  Domyos::buildDisplay(v, f);
  TEST_ASSERT_EQUAL_UINT8(1, f[3]);
  TEST_ASSERT_EQUAL_UINT8(40, f[4]);
  TEST_ASSERT_EQUAL_HEX8(0x01, f[7]);  // 400 kcal
  TEST_ASSERT_EQUAL_HEX8(0x90, f[8]);
  TEST_ASSERT_EQUAL_HEX8(0x00, f[9]);
  TEST_ASSERT_EQUAL_UINT8(165, f[12]);
  TEST_ASSERT_EQUAL_UINT8(20, f[16]);
  TEST_ASSERT_EQUAL_UINT8(117, f[20]);
  TEST_ASSERT_EQUAL_HEX8(0x01, f[23]);  // 305 = 30.5 km
  TEST_ASSERT_EQUAL_HEX8(0x31, f[24]);
  checkSealed(f, sizeof(f));

  v.elapsedS = 125;
  Domyos::buildDisplay(v, f);
  TEST_ASSERT_EQUAL_UINT8(2, f[3]);
  TEST_ASSERT_EQUAL_UINT8(5, f[4]);
}

static void makeStatus(uint8_t* b, uint8_t speedX10, uint16_t inclRaw, uint8_t button) {
  memset(b, 0, 26);
  b[0] = 0xf0;
  b[1] = 0xbc;
  b[2] = (uint8_t)(inclRaw >> 8);
  b[3] = (uint8_t)inclRaw;
  b[7] = speedX10;
  b[22] = button;
  Domyos::sealChecksum(b, 26);
}

void test_status_reassembly() {
  uint8_t b[26];
  makeStatus(b, 95, 1000 + 15, 0);
  Domyos::StatusAssembler a;
  Domyos::Status s;
  TEST_ASSERT_FALSE(a.feed(b, 20, s));
  TEST_ASSERT_TRUE(a.incomplete());
  TEST_ASSERT_TRUE(a.feed(b + 20, 6, s));
  TEST_ASSERT_FALSE(a.incomplete());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.5f, s.speedKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.5f, s.inclinePct);

  // Unsplit frame, with the start key.
  makeStatus(b, 0, 1000, 0x06);
  TEST_ASSERT_TRUE(a.feed(b, 26, s));
  TEST_ASSERT_EQUAL_UINT8(0x06, s.button);

  // Below-zero incline encoding reads as 0.
  makeStatus(b, 50, 65500, 0);
  TEST_ASSERT_TRUE(a.feed(b, 26, s));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, s.inclinePct);

  // Init replies are not status.
  TEST_ASSERT_FALSE(a.feed(Domyos::kNoop, 3, s));
}

// ---------------------------------------------------------------------------
// Workouts
// ---------------------------------------------------------------------------

static bool loadEvent(const char* file, const char* name, Plan::Workout& w) {
  const std::string text = readFile(fixturePath(file));
  TEST_ASSERT_TRUE_MESSAGE(!text.empty(), "fixture missing");
  JsonDocument doc;
  TEST_ASSERT_FALSE(deserializeJson(doc, text));
  for (JsonObjectConst e : doc.as<JsonArrayConst>()) {
    if (strcmp(e["name"] | "", name) == 0) return Plan::parseEvent(e, w);
  }
  return false;
}

static Plan::Workout g_w;

void test_parse_timed_workout() {
  TEST_ASSERT_TRUE(loadEvent("events_runner_b.json", "Z2+5K W07 VO2 5x4min", g_w));
  TEST_ASSERT_EQUAL(13, g_w.count);
  const Plan::Step& warm = g_w.steps[0];
  TEST_ASSERT_TRUE(warm.kind == Plan::Step::Kind::Time);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 600, warm.amount);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 7.5f, warm.kmhStart);  // 8:00/km
  TEST_ASSERT_FALSE(warm.isRamp());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.4f, g_w.steps[1].kmhStart);  // 6:23/km
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 240, g_w.steps[1].amount);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.0f, g_w.steps[g_w.count - 1].kmhStart);  // closing walk
}

void test_parse_distance_and_ramp_workout() {
  TEST_ASSERT_TRUE(loadEvent("events_runner_a.json", "5K RBL W05 2mi Threshold", g_w));
  TEST_ASSERT_EQUAL(5, g_w.count);
  TEST_ASSERT_TRUE(g_w.steps[2].kind == Plan::Step::Kind::Distance);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3200, g_w.steps[2].amount);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 11.7f, g_w.steps[2].kmhStart);  // 3:07... 307 s/km
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 982, g_w.steps[2].estSeconds);
  TEST_ASSERT_FLOAT_WITHIN(1.0f, 5650, g_w.totalMetres);

  TEST_ASSERT_TRUE(loadEvent("events_runner_a.json", "5K RBL W06 Short & Sharp", g_w));
  const Plan::Step& r = g_w.steps[0];
  TEST_ASSERT_TRUE(r.isRamp());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 7.6f, r.kmhStart);  // 473 s/km
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 8.2f, r.kmhEnd);    // 439 s/km
}

void test_parse_repeats_unrolled() {
  JsonDocument doc;
  deserializeJson(doc, R"([
    {"duration": 300, "_pace": {"value": 2.0}},
    {"reps": 3, "steps": [
       {"distance": 400, "_pace": {"value": 3.0}},
       {"duration": 60, "pace": {"value": 480, "units": "secs/km"}}
    ]},
    {"text": "until lap"}
  ])");
  TEST_ASSERT_TRUE(Plan::parseSteps(doc.as<JsonArrayConst>(), g_w));
  TEST_ASSERT_EQUAL(7, g_w.count);
  TEST_ASSERT_TRUE(g_w.steps[5].kind == Plan::Step::Kind::Distance);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.8f, g_w.steps[5].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 7.5f, g_w.steps[6].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 133.3f, g_w.steps[1].estSeconds);  // 400 m at 3 m/s
}

void test_zones() {
  JsonDocument doc;
  deserializeJson(doc, R"({"threshold_pace": 3.125, "pace_zones": [77.5, 87.7, 94.4, 100.0, 103.6, 111.5, 999.0],
                           "hr_zones": [131, 152, 168, 182, 189, 195, 202]})");
  Plan::Zones z;
  TEST_ASSERT_TRUE(Plan::parseZones(doc.as<JsonObjectConst>(), z));
  TEST_ASSERT_EQUAL(0, z.paceZone(7.5f));   // 8:00/km, 67 %
  TEST_ASSERT_EQUAL(1, z.paceZone(9.4f));   // 84 %
  TEST_ASSERT_EQUAL(5, z.paceZone(11.7f));  // 104 %: Z5b, as intervals.icu files the 2mi step
  TEST_ASSERT_EQUAL(4, z.paceZone(11.5f));  // 102 %: Z5a
  TEST_ASSERT_EQUAL(6, z.paceZone(16.0f));
  TEST_ASSERT_EQUAL(2, z.hrZone(160));
  TEST_ASSERT_EQUAL(-1, z.hrZone(0));

  // Runner B: 8:00/km is 90 % of a 7:12/km threshold -> Z2.
  deserializeJson(doc, R"({"threshold_pace": 2.3148148, "pace_zones": [77.5, 87.7, 94.3, 100.0, 103.4, 111.5, 999.0]})");
  TEST_ASSERT_TRUE(Plan::parseZones(doc.as<JsonObjectConst>(), z));
  TEST_ASSERT_EQUAL(2, z.paceZone(7.5f));
}

// ---------------------------------------------------------------------------
// Runner
// ---------------------------------------------------------------------------

void test_runner_time_and_distance_steps() {
  JsonDocument doc;
  deserializeJson(doc, R"([
    {"duration": 10, "_pace": {"value": 2.5}},
    {"distance": 50, "duration": 18, "_pace": {"value": 2.7778}},
    {"duration": 5, "_pace": {"value": 1.1111}}
  ])");
  TEST_ASSERT_TRUE(Plan::parseSteps(doc.as<JsonArrayConst>(), g_w));
  Plan::Runner r;
  r.begin(&g_w);
  float t = 0, d = 0;
  Plan::RunnerState s = r.tick(t, d, 0);
  TEST_ASSERT_EQUAL(0, s.step);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, s.targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.0f, s.remainingS);
  TEST_ASSERT_TRUE(s.remainingMEstimated);

  // 9 km/h = 2.5 m/s
  for (int i = 0; i < 10; i++) {
    t += 1;
    d += 2.5f;
    s = r.tick(t, d, 9.0f);
  }
  TEST_ASSERT_EQUAL(1, s.step);
  TEST_ASSERT_TRUE(s.stepChanged);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.0f, s.targetKmh);
  TEST_ASSERT_FALSE(s.remainingMEstimated);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, s.remainingM);

  // Manual override holds until the step ends.
  r.setOverride(10.6f);
  // 10 km/h, 2.7778 m/s, overshoot the 50 m by ~ 0.9 m
  for (int i = 0; i < 18; i++) {
    t += 1;
    d += 2.7778f;
    s = r.tick(t, d, 10.0f);
    if (s.step == 1) TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.6f, s.targetKmh);
  }
  TEST_ASSERT_EQUAL(2, s.step);
  TEST_ASSERT_FALSE(s.overridden);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.0f, s.targetKmh);

  for (int i = 0; i < 5; i++) {
    t += 1;
    d += 1.1f;
    s = r.tick(t, d, 4.0f);
  }
  TEST_ASSERT_TRUE(s.finished);
  TEST_ASSERT_FALSE(r.active());
}

void test_runner_distance_overshoot_carries() {
  JsonDocument doc;
  deserializeJson(doc, R"([
    {"distance": 100, "_pace": {"value": 3.0}},
    {"distance": 100, "_pace": {"value": 2.0}}
  ])");
  TEST_ASSERT_TRUE(Plan::parseSteps(doc.as<JsonArrayConst>(), g_w));
  Plan::Runner r;
  r.begin(&g_w);
  Plan::RunnerState s = r.tick(30, 104, 10.8f);  // 4 m past the end of step 0
  TEST_ASSERT_EQUAL(1, s.step);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 96.0f, s.remainingM);
}

void test_runner_ramp_and_skip() {
  JsonDocument doc;
  deserializeJson(doc, R"([
    {"duration": 100, "ramp": true, "_pace": {"value": 2.2, "start": 2.0, "end": 3.0}},
    {"duration": 100, "_pace": {"value": 2.0}}
  ])");
  TEST_ASSERT_TRUE(Plan::parseSteps(doc.as<JsonArrayConst>(), g_w));
  Plan::Runner r;
  r.begin(&g_w);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 7.2f, r.tick(0, 0, 0).targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, r.tick(50, 120, 9).targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 50.0f, r.state().timelineS);
  r.skip(60, 150);
  Plan::RunnerState s = r.tick(61, 152, 9);
  TEST_ASSERT_EQUAL(1, s.step);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 99.0f, s.remainingS);
}

void test_diagnostic_workout() {
  Plan::diagnosticWorkout(g_w);
  TEST_ASSERT_EQUAL(5, (int)g_w.count);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 150.0f, g_w.totalSeconds);
  Plan::Runner r;
  r.begin(&g_w);
  Plan::RunnerState s = r.tick(0, 0, 0);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.0f, s.targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, s.targetIncline);
  s = r.tick(30, 25, 3);
  TEST_ASSERT_TRUE(s.stepChanged);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 5.0f, s.targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, s.targetIncline);
  s = r.tick(105, 160, 7);  // halfway down the 7 -> 4 km/h ramp (90-120 s)
  TEST_ASSERT_EQUAL(3, s.step);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 5.5f, s.targetKmh);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, s.targetIncline);
  s = r.tick(150, 200, 3);
  TEST_ASSERT_TRUE(s.finished);
}

void test_intervals_steps_leave_incline() {
  JsonDocument doc;
  deserializeJson(doc, R"([{"duration": 60, "_pace": {"value": 2.0}}])");
  TEST_ASSERT_TRUE(Plan::parseSteps(doc.as<JsonArrayConst>(), g_w));
  Plan::Runner r;
  r.begin(&g_w);
  TEST_ASSERT_TRUE(r.tick(0, 0, 0).targetIncline < 0);
}

// Only a 5 km pace set, as most profiles will have.
static Plan::ZwoPaces fiveK(float secPerKm) {
  Plan::ZwoPaces p;
  p.secPerKm[1] = secPerKm;
  return p;
}

void test_zwo_run() {
  // 5 km pace 5:00 /km = 12 km/h, so Power 0.5 = 6 km/h.
  const char* xml = R"(<?xml version="1.0"?>
<workout_file>
  <name>Hills &amp; Reps</name>
  <sportType>run</sportType>
  <durationType>time</durationType>
  <workout>
    <SteadyState Duration="60" Power="0.5" pace="1"/>
    <IntervalsT Repeat="2" OnDuration="30" OffDuration="20" OnPower="1.0" OffPower="0.5" pace="1" Incline="0.02"/>
    <SteadyState Duration="40" Power="0.75" pace="1"><textevent timeoffset="0" message="go"/></SteadyState>
    <Cooldown Duration="100" PowerLow="0.75" PowerHigh="0.5" pace="1" Incline="3"/>
    <FreeRide Duration="10"/>
    <SteadyState Duration="10" Speed="2.5"/>
  </workout>
</workout_file>)";
  const char* err = nullptr;
  TEST_ASSERT_TRUE_MESSAGE(Plan::parseZwo(xml, "file", fiveK(300), g_w, &err), err ? err : "");
  TEST_ASSERT_EQUAL_STRING("Hills & Reps", g_w.name);
  TEST_ASSERT_EQUAL(9, (int)g_w.count);  // 1 + 2x2 + 1 + 1 + 1 + 1
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 6.0f, g_w.steps[0].kmhStart);
  TEST_ASSERT_TRUE(g_w.steps[0].incline < 0);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 12.0f, g_w.steps[1].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, g_w.steps[1].incline);  // 0.02 = 2 %
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 6.0f, g_w.steps[4].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, g_w.steps[5].kmhStart);
  // Cooldown slows down (QZ speeds up here).
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, g_w.steps[6].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 6.0f, g_w.steps[6].kmhEnd);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.0f, g_w.steps[6].incline);
  TEST_ASSERT_FALSE(g_w.steps[7].hasTarget());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.0f, g_w.steps[8].kmhStart);  // 2.5 m/s
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 320.0f, g_w.totalSeconds);
}

void test_zwo_paces() {
  // Own paces win; empty ones come from the nearest set one (Riegel).
  Plan::ZwoPaces p;
  p.secPerKm[1] = 300;  // 5k 5:00
  p.secPerKm[3] = 330;  // HM 5:30
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 330.0f, Plan::zwoReferencePace(3, p));
  // 10k from 5k: 300 * 2^0.06 = 312.7.
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 312.7f, Plan::zwoReferencePace(2, p));
  // Marathon from the half, not the 5k: 330 * 2^0.06 = 344.0.
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 344.0f, Plan::zwoReferencePace(4, p));
  // No pace attribute, or an unknown one: the default (half marathon, as QZ).
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 330.0f, Plan::zwoReferencePace(-1, p));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 330.0f, Plan::zwoReferencePace(7, p));
  p.defaultIndex = 1;
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 300.0f, Plan::zwoReferencePace(-1, p));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, Plan::zwoReferencePace(1, Plan::ZwoPaces()));

  const char* xml = R"(<workout_file><sportType>run</sportType><workout>
    <SteadyState Duration="60" Power="1.0" pace="4"/>
    <SteadyState Duration="60" Power="1.0"/></workout></workout_file>)";
  Plan::ZwoPaces q;
  q.secPerKm[4] = 360;  // marathon 6:00 = 10 km/h
  q.secPerKm[3] = 300;  // half 5:00 = 12 km/h
  const char* err = nullptr;
  unsigned used = 0;
  TEST_ASSERT_TRUE(Plan::parseZwo(xml, "x", q, g_w, &err, &used));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.0f, g_w.steps[0].kmhStart);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 12.0f, g_w.steps[1].kmhStart);  // default: half
  TEST_ASSERT_EQUAL_UINT((1u << 4) | (1u << 3), used);
}

void test_zwo_distance_and_errors() {
  const char* dist = R"(<workout_file><sportType>run</sportType><durationType>distance</durationType>
    <workout><SteadyState Duration="400" Power="1.0" pace="2"/></workout></workout_file>)";
  const char* err = nullptr;
  TEST_ASSERT_TRUE(Plan::parseZwo(dist, "Track 400", fiveK(300), g_w, &err));
  TEST_ASSERT_EQUAL_STRING("Track 400", g_w.name);
  TEST_ASSERT_TRUE(g_w.steps[0].kind == Plan::Step::Kind::Distance);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 400.0f, g_w.steps[0].amount);
  // pace="2" is 10 km pace: Riegel 300 * 2^0.06 = 312.7 s/km -> 11.5 km/h.
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 11.5f, g_w.steps[0].kmhStart);

  const char* bike = R"(<workout_file><sportType>bike</sportType>
    <workout><SteadyState Duration="60" Power="0.5"/></workout></workout_file>)";
  TEST_ASSERT_FALSE(Plan::parseZwo(bike, "b", fiveK(300), g_w, &err));
  TEST_ASSERT_EQUAL_STRING("not a running workout", err);

  // Power steps need the 5 km pace; Speed steps don't.
  TEST_ASSERT_FALSE(Plan::parseZwo(dist, "d", Plan::ZwoPaces(), g_w, &err));
  TEST_ASSERT_EQUAL_STRING("needs a race pace in the profile", err);
  const char* speed = R"(<workout_file><sportType>run</sportType>
    <workout><SteadyState Duration="60" Speed="3"/></workout></workout_file>)";
  TEST_ASSERT_TRUE(Plan::parseZwo(speed, "s", Plan::ZwoPaces(), g_w, &err));

  TEST_ASSERT_FALSE(Plan::parseZwo("hello", "x", fiveK(300), g_w, &err));

  // An absurd Repeat fills the step list and stops instead of looping on.
  const char* huge = R"(<workout_file><sportType>run</sportType><workout>
    <IntervalsT Repeat="1e9" OnDuration="60" OffDuration="60" OnPower="1" OffPower="0.7"/></workout></workout_file>)";
  TEST_ASSERT_TRUE(Plan::parseZwo(huge, "h", fiveK(300), g_w, &err));
  TEST_ASSERT_EQUAL(Plan::kMaxSteps, g_w.count);
  TEST_ASSERT_TRUE(g_w.truncated);
}

void test_speed_sync() {
  Plan::SpeedSync sync;
  float console = 0;
  sync.commanded(9.0f, 7.5f, 0);
  // Belt accelerating: not a mismatch to act on.
  TEST_ASSERT_TRUE(sync.observe(7.8f, 500, console) == Plan::SpeedSync::Verdict::Waiting);
  TEST_ASSERT_TRUE(sync.observe(8.5f, 1000, console) == Plan::SpeedSync::Verdict::Waiting);
  TEST_ASSERT_TRUE(sync.observe(9.0f, 1500, console) == Plan::SpeedSync::Verdict::InSync);
  // Console key: settles at 9.6.
  TEST_ASSERT_TRUE(sync.observe(9.6f, 10000, console) == Plan::SpeedSync::Verdict::Waiting);
  TEST_ASSERT_TRUE(sync.observe(9.6f, 12500, console) == Plan::SpeedSync::Verdict::ConsoleOverride);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 9.6f, console);
  TEST_ASSERT_TRUE(sync.observe(9.6f, 13000, console) == Plan::SpeedSync::Verdict::InSync);

  // Lost command: belt stays where it was.
  sync.commanded(11.0f, 9.6f, 20000);
  TEST_ASSERT_TRUE(sync.observe(9.6f, 21000, console) == Plan::SpeedSync::Verdict::Waiting);
  TEST_ASSERT_TRUE(sync.observe(9.6f, 23000, console) == Plan::SpeedSync::Verdict::Resend);
}

// 2026-12-01 run: 7.5 km/h step, then the 4.0 km/h walk step; the console's
// 8 km/h preset 2 s later, and the belt settled at 7.6 - near the old 7.5. The
// command had arrived (4.0 was shown), so this is the console, not a lost
// command to resend.
void test_speed_sync_preset_near_old_speed() {
  // A real walk step (SD debug log): 4.0 commanded over 7.5, shown, then the
  // console's 8 km/h preset and single +/- presses that end 0.1 from the old
  // speed. That console sends no key codes, so only the speeds tell.
  Plan::SpeedSync sync;
  float console = 0;
  sync.commanded(4.0f, 7.5f, 0);
  struct Change {
    uint32_t ms;
    float kmh;
  };
  const Change changes[] = {{400, 4.0f},  {2300, 8.0f}, {3550, 7.9f}, {3750, 7.8f}, {4150, 7.7f}, {4850, 7.6f},
                            {5000, 7.5f}, {5400, 7.4f}, {6100, 7.5f}, {6300, 7.6f}, {6700, 7.7f}, {7350, 7.6f}};
  size_t next = 0;
  float shown = 7.5f;
  bool overridden = false;
  for (uint32_t t = 200; t <= 12000 && !overridden; t += 200) {  // a status frame every 200 ms
    while (next < sizeof(changes) / sizeof(changes[0]) && changes[next].ms <= t) shown = changes[next++].kmh;
    const Plan::SpeedSync::Verdict v = sync.observe(shown, t, console);
    TEST_ASSERT_TRUE(v != Plan::SpeedSync::Verdict::Resend);
    overridden = v == Plan::SpeedSync::Verdict::ConsoleOverride;
  }
  TEST_ASSERT_TRUE(overridden);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 7.6f, console);

  // Never shown, but the console reported a speed key: no resend either.
  sync.commanded(4.0f, 7.5f, 30000);
  TEST_ASSERT_TRUE(sync.observe(7.5f, 30500, console) == Plan::SpeedSync::Verdict::Waiting);
  sync.consoleKey();
  TEST_ASSERT_TRUE(sync.observe(7.5f, 33000, console) == Plan::SpeedSync::Verdict::ConsoleOverride);
  // Without the key it would have been a lost command.
  sync.commanded(4.0f, 7.5f, 40000);
  TEST_ASSERT_TRUE(sync.observe(7.5f, 40500, console) == Plan::SpeedSync::Verdict::Waiting);
  TEST_ASSERT_TRUE(sync.observe(7.5f, 43000, console) == Plan::SpeedSync::Verdict::Resend);
}

// ---------------------------------------------------------------------------
// FIT
// ---------------------------------------------------------------------------

class VectorSource : public Log::EntrySource {
 public:
  std::vector<Log::Entry> entries;
  size_t pos = 0;
  void rewind() override { pos = 0; }
  bool next(Log::Entry& e) override {
    if (pos >= entries.size()) return false;
    e = entries[pos++];
    return true;
  }
};

class VectorSink : public Fit::ByteSink {
 public:
  std::vector<uint8_t> bytes;
  bool write(const uint8_t* d, size_t n) override {
    bytes.insert(bytes.end(), d, d + n);
    return true;
  }
};

static void buildRun(VectorSource& src) {
  float dist = 0, alt = 0, kcal = 0;
  uint32_t t = 0;
  auto sample = [&](float kmh, uint8_t hr, float incl) {
    dist += kmh / 3.6f;
    alt += kmh / 3.6f * incl / 100.0f;
    kcal += 0.2f;
    Log::Entry e;
    e.t = t++;
    e.distM = dist;
    e.altM = alt;
    e.speedX100 = (uint16_t)lroundf(kmh * 100);
    e.hr = hr;
    e.inclX10 = (int16_t)lroundf(incl * 10);
    e.kcal = (uint16_t)kcal;
    src.entries.push_back(e);
  };
  auto mark = [&](uint8_t kind) {
    Log::Entry e = src.entries.back();
    e.kind = kind;
    e.t = t > 0 ? t - 1 : 0;
    src.entries.push_back(e);
  };
  for (int i = 0; i < 120; i++) sample(9.0f, 140 + i / 10, 1.0f);
  mark(Log::kLap);
  for (int i = 0; i < 60; i++) sample(12.0f, 170, 1.0f);
  mark(Log::kTimerStop);
  t += 30;  // paused 30 s
  {
    Log::Entry e = src.entries.back();
    e.kind = Log::kTimerStart;
    e.t = t;
    src.entries.push_back(e);
  }
  for (int i = 0; i < 60; i++) sample(12.0f, 175, 0.0f);
  mark(Log::kLap);
  for (int i = 0; i < 30; i++) sample(4.0f, 0, 0.0f);
  mark(Log::kEnd);
}

void test_fit_export() {
  VectorSource src;
  buildRun(src);
  Log::Header h;
  h.startUnix = 1795000000;
  h.utcOffsetS = 3600;
  snprintf(h.name, sizeof(h.name), "Test run");

  Log::Summary sum = Log::summarize(src);
  TEST_ASSERT_TRUE(sum.ended);
  TEST_ASSERT_EQUAL(2, sum.laps);
  TEST_ASSERT_EQUAL_UINT32(270, sum.total.samples);
  // 300 s elapsed (270 samples + 30 s pause), minus the pause.
  TEST_ASSERT_EQUAL_UINT32(269 + 30, sum.total.elapsedS());
  TEST_ASSERT_EQUAL_UINT32(269 - 1, sum.total.timerS);

  VectorSink sink;
  const size_t n = Fit::exportActivity(h, src, sink);
  TEST_ASSERT_TRUE(n > 0);
  TEST_ASSERT_EQUAL(n, sink.bytes.size());
  TEST_ASSERT_EQUAL_UINT8(14, sink.bytes[0]);
  TEST_ASSERT_EQUAL_MEMORY(".FIT", &sink.bytes[8], 4);
  const uint32_t dataSize = sink.bytes[4] | (sink.bytes[5] << 8) | (sink.bytes[6] << 16) | (sink.bytes[7] << 24);
  TEST_ASSERT_EQUAL(n - 14 - 2, dataSize);
  // A FIT file's CRC over everything, including the CRC itself, is zero.
  uint16_t crc = 0;
  for (uint8_t b : sink.bytes) crc = Fit::crc16(crc, b);
  TEST_ASSERT_EQUAL_HEX16(0, crc);

  // For tools/fitcheck.py.
  const char* out = getenv("FIT_OUT");
  FILE* f = fopen(out ? out : "test_run.fit", "wb");
  if (f) {
    fwrite(sink.bytes.data(), 1, sink.bytes.size(), f);
    fclose(f);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_static_frame_checksums);
  RUN_TEST(test_speed_incline_frame);
  RUN_TEST(test_display_frame_no_wrap);
  RUN_TEST(test_status_reassembly);
  RUN_TEST(test_parse_timed_workout);
  RUN_TEST(test_parse_distance_and_ramp_workout);
  RUN_TEST(test_parse_repeats_unrolled);
  RUN_TEST(test_zones);
  RUN_TEST(test_runner_time_and_distance_steps);
  RUN_TEST(test_runner_distance_overshoot_carries);
  RUN_TEST(test_runner_ramp_and_skip);
  RUN_TEST(test_diagnostic_workout);
  RUN_TEST(test_intervals_steps_leave_incline);
  RUN_TEST(test_zwo_run);
  RUN_TEST(test_zwo_paces);
  RUN_TEST(test_zwo_distance_and_errors);
  RUN_TEST(test_speed_sync);
  RUN_TEST(test_speed_sync_preset_near_old_speed);
  RUN_TEST(test_fit_export);
  return UNITY_END();
}
