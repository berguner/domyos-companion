#include "Intervals.h"

namespace {

const char* kBase = "https://intervals.icu/api/v1/athlete/";

String auth(const Profile& p) { return Https::basicAuth("API_KEY", p.icuKey); }

}  // namespace

namespace Intervals {

Https::Result fetchDay(const Profile& p, const String& date, Plan::Workout* out, size_t max, size_t& count) {
  count = 0;
  if (!p.hasIcu()) {
    Https::Result r;
    r.error = "intervals.icu not set up";
    return r;
  }
  JsonDocument filter;
  JsonObject f = filter.add<JsonObject>();
  f["id"] = true;
  f["name"] = true;
  f["type"] = true;
  f["workout_doc"]["steps"] = true;

  JsonDocument doc;
  const String url = String(kBase) + p.icuAthlete + "/events?oldest=" + date + "&newest=" + date +
                     "&category=WORKOUT&resolve=true";
  Https::Result r = Https::getJson(url, auth(p), doc, &filter);
  if (!r.ok()) return r;

  for (JsonObjectConst e : doc.as<JsonArrayConst>()) {
    if (count >= max) break;
    const char* type = e["type"] | "";
    if (strcmp(type, "Run") != 0 && strcmp(type, "VirtualRun") != 0) continue;
    if (Plan::parseEvent(e, out[count])) {
      Serial.printf("[icu] %s: %u steps, %.0f s, %.0f m\n", out[count].name, (unsigned)out[count].count,
                    out[count].totalSeconds, out[count].totalMetres);
      count++;
    }
  }
  return r;
}

Https::Result fetchZones(const Profile& p, Plan::Zones& out) {
  JsonDocument filter;
  filter["threshold_pace"] = true;
  filter["pace_zones"] = true;
  filter["hr_zones"] = true;
  JsonDocument doc;
  Https::Result r = Https::getJson(String(kBase) + p.icuAthlete + "/sport-settings/Run", auth(p), doc, &filter);
  if (r.ok() && !Plan::parseZones(doc.as<JsonObjectConst>(), out)) r.error = "no zones";
  return r;
}

Https::Result upload(const Profile& p, const String& fitPath, const String& fileName, const String& name, uint32_t eventId,
                     String& activityId) {
  String url = String(kBase) + p.icuAthlete + "/activities?name=" + Https::urlEncode(name) +
               "&external_id=" + Https::urlEncode(fileName) + "&device_name=" + Https::urlEncode("Domyos Companion");
  if (eventId) url += "&paired_event_id=" + String(eventId);
  Https::Result r = Https::postMultipart(url, auth(p), nullptr, 0, "file", fileName, fitPath);
  if (r.ok()) {
    JsonDocument doc;
    if (!deserializeJson(doc, r.body)) activityId = (const char*)(doc["id"] | "");
  }
  return r;
}

}  // namespace Intervals
