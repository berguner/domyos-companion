#include "Workout.h"

#include <math.h>
#include <string.h>

namespace Plan {

void Workout::clear() {
  name[0] = 0;
  eventId = 0;
  count = 0;
  totalSeconds = 0;
  totalMetres = 0;
  truncated = false;
}

float Workout::startSeconds(size_t i) const {
  float s = 0;
  for (size_t k = 0; k < i && k < count; k++) s += steps[k].estSeconds;
  return s;
}

float roundKmh(float kmh) { return roundf(kmh * 10.0f) / 10.0f; }
float mpsToKmh(float mps) { return mps * 3.6f; }

namespace {

// Absolute speed for a pace object written as secs/km (or min/km), used only
// if the document was not resolved.
float kmhFromPace(JsonObjectConst pace, const char* key) {
  if (!pace[key].is<float>()) return 0;
  const float v = pace[key].as<float>();
  const char* units = pace["units"] | "";
  if (v <= 0) return 0;
  if (strcmp(units, "secs/km") == 0) return 3600.0f / v;
  if (strcmp(units, "mins/km") == 0) return 60.0f / v;
  if (strcmp(units, "secs/mile") == 0) return 3600.0f * 1.609344f / v;
  return 0;  // % of threshold needs resolve=true
}

void targetOf(JsonObjectConst step, bool ramp, float& start, float& end) {
  start = end = 0;
  JsonObjectConst resolved = step["_pace"];
  if (!resolved.isNull()) {
    if (ramp && resolved["start"].is<float>() && resolved["end"].is<float>()) {
      start = mpsToKmh(resolved["start"].as<float>());
      end = mpsToKmh(resolved["end"].as<float>());
    } else if (resolved["value"].is<float>()) {
      start = end = mpsToKmh(resolved["value"].as<float>());
    }
  }
  if (start <= 0) {
    JsonObjectConst pace = step["pace"];
    if (!pace.isNull()) {
      if (ramp) {
        start = kmhFromPace(pace, "start");
        end = kmhFromPace(pace, "end");
      } else {
        start = end = kmhFromPace(pace, "value");
      }
    }
  }
  if (start <= 0 || end <= 0) {
    start = end = 0;
    return;
  }
  start = roundKmh(start);
  end = roundKmh(end);
}

void append(Workout& out, const Step& s) {
  if (out.count >= kMaxSteps) {
    out.truncated = true;
    return;
  }
  out.steps[out.count++] = s;
  out.totalSeconds += s.estSeconds;
  out.totalMetres += s.estMetres;
}

void walk(JsonArrayConst steps, Workout& out, int depth) {
  if (depth > 4) return;
  for (JsonObjectConst step : steps) {
    JsonArrayConst nested = step["steps"];
    if (!nested.isNull()) {
      const int reps = step["reps"] | 1;
      for (int r = 0; r < reps && r < 100; r++) walk(nested, out, depth + 1);
      continue;
    }

    const bool ramp = step["ramp"] | false;
    Step s;
    targetOf(step, ramp, s.kmhStart, s.kmhEnd);
    const float avgMps = (s.kmhStart + s.kmhEnd) / 2.0f / 3.6f;

    if (step["distance"].is<float>() && step["distance"].as<float>() > 0) {
      s.kind = Step::Kind::Distance;
      s.amount = step["distance"].as<float>();
      s.estMetres = s.amount;
      if (step["duration"].is<float>()) {
        s.estSeconds = step["duration"].as<float>();
      } else if (avgMps > 0) {
        s.estSeconds = s.amount / avgMps;
      }
    } else if (step["duration"].is<float>() && step["duration"].as<float>() > 0) {
      s.kind = Step::Kind::Time;
      s.amount = step["duration"].as<float>();
      s.estSeconds = s.amount;
      if (step["_distance"].is<float>()) {
        s.estMetres = step["_distance"].as<float>();
      } else {
        s.estMetres = s.amount * avgMps;
      }
    } else {
      continue;  // open-ended ("until lap press"): nothing a treadmill can time
    }
    append(out, s);
  }
}

}  // namespace

bool parseSteps(JsonArrayConst steps, Workout& out) {
  out.count = 0;
  out.totalSeconds = 0;
  out.totalMetres = 0;
  out.truncated = false;
  walk(steps, out, 0);
  return out.count > 0;
}

void diagnosticWorkout(Workout& out) {
  struct Row {
    float kmhStart, kmhEnd, incline;
  };
  static const Row kRows[] = {
      {3.0f, 3.0f, 0.0f},  // start slow and flat
      {5.0f, 5.0f, 2.0f},  // speed up, incline up
      {7.0f, 7.0f, 4.0f},  // again
      {7.0f, 4.0f, 1.0f},  // ramp down, incline down
      {3.0f, 3.0f, 0.0f},  // back to the start
  };
  constexpr float kStepS = 30;
  out.clear();
  strncpy(out.name, "Diagnostic test", kNameLen - 1);
  for (const Row& r : kRows) {
    Step& s = out.steps[out.count++];
    s = Step();
    s.kind = Step::Kind::Time;
    s.amount = kStepS;
    s.kmhStart = r.kmhStart;
    s.kmhEnd = r.kmhEnd;
    s.incline = r.incline;
    s.estSeconds = kStepS;
    s.estMetres = (r.kmhStart + r.kmhEnd) / 2 / 3.6f * kStepS;
    out.totalSeconds += s.estSeconds;
    out.totalMetres += s.estMetres;
  }
}

bool parseEvent(JsonObjectConst event, Workout& out) {
  out.clear();
  const char* name = event["name"] | "Workout";
  strncpy(out.name, name, kNameLen - 1);
  out.name[kNameLen - 1] = 0;
  out.eventId = event["id"] | 0u;
  return parseSteps(event["workout_doc"]["steps"], out);
}

int Zones::paceZone(float kmh) const {
  if (!hasPace() || kmh <= 0) return -1;
  const float pct = (kmh / 3.6f) / thresholdMps * 100.0f;
  for (uint8_t i = 0; i < paceCount; i++) {
    if (pct <= pacePct[i]) return i;
  }
  return paceCount - 1;
}

int Zones::hrZone(uint8_t bpm) const {
  if (!hasHr() || bpm == 0) return -1;
  for (uint8_t i = 0; i < hrCount; i++) {
    if (bpm <= hrMax[i]) return i;
  }
  return hrCount - 1;
}

bool parseZones(JsonObjectConst s, Zones& out) {
  out = Zones();
  out.thresholdMps = s["threshold_pace"] | 0.0f;
  for (JsonVariantConst v : s["pace_zones"].as<JsonArrayConst>()) {
    if (out.paceCount >= kMaxZones) break;
    out.pacePct[out.paceCount++] = v.as<float>();
  }
  for (JsonVariantConst v : s["hr_zones"].as<JsonArrayConst>()) {
    if (out.hrCount >= kMaxZones) break;
    const int bpm = v.as<int>();
    out.hrMax[out.hrCount++] = (uint8_t)(bpm > 255 ? 255 : bpm);
  }
  return out.hasPace() || out.hasHr();
}

}  // namespace Plan
