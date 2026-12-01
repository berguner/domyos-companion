#include "Settings.h"

#include <Preferences.h>

namespace {

// NVS keys of the .zwo race paces, by `pace` index. "pace5k" predates the
// others and keeps its name so saved values survive.
const char* const kPaceKeys[Plan::kZwoPaces] = {"pacemile", "pace5k", "pace10k", "pacehalf", "pacemar"};

SemaphoreHandle_t s_lock = nullptr;
GlobalSettings s_global;
Profile s_profiles[kMaxProfiles];

struct Guard {
  Guard() { xSemaphoreTake(s_lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(s_lock); }
};

void nsFor(int index, char* out, size_t n) { snprintf(out, n, "prof%d", index); }

void getStr(Preferences& p, const char* key, char* out, size_t n) {
  if (!p.isKey(key)) return;  // avoids NVS "not found" log spam
  p.getString(key, out, n);
}

void getAddr(Preferences& p, const char* key, BleAddr& a) {
  if (!p.isKey(key)) return;
  uint8_t raw[7];
  if (p.getBytes(key, raw, sizeof(raw)) == sizeof(raw)) {
    memcpy(a.val, raw, 6);
    a.type = raw[6];
    a.set = true;
  }
}

void putAddr(Preferences& p, const char* key, const BleAddr& a) {
  if (!a.set) {
    p.remove(key);
    return;
  }
  uint8_t raw[7];
  memcpy(raw, a.val, 6);
  raw[6] = a.type;
  p.putBytes(key, raw, sizeof(raw));
}

void loadProfile(int index, Profile& out) {
  out = Profile();
  snprintf(out.name, sizeof(out.name), "Runner %d", index + 1);
  char ns[8];
  nsFor(index, ns, sizeof(ns));
  Preferences p;
  if (!p.begin(ns, true)) return;  // never saved: defaults
  getStr(p, "name", out.name, sizeof(out.name));
  if (p.isKey("weight")) out.weightKg = p.getFloat("weight", out.weightKg);
  if (p.isKey("freekmh")) out.freeRunKmh = p.getFloat("freekmh", out.freeRunKmh);
  for (int i = 0; i < Plan::kZwoPaces; i++) {
    if (p.isKey(kPaceKeys[i])) out.zwo.secPerKm[i] = p.getFloat(kPaceKeys[i], 0);
  }
  if (p.isKey("pacedef")) out.zwo.defaultIndex = p.getUChar("pacedef", 3);
  getAddr(p, "hrm", out.hrm);
  getStr(p, "hrmname", out.hrmName, sizeof(out.hrmName));
  getStr(p, "icuid", out.icuAthlete, sizeof(out.icuAthlete));
  getStr(p, "icukey", out.icuKey, sizeof(out.icuKey));
  getStr(p, "stcid", out.stravaClientId, sizeof(out.stravaClientId));
  getStr(p, "stsec", out.stravaSecret, sizeof(out.stravaSecret));
  getStr(p, "strefresh", out.stravaRefresh, sizeof(out.stravaRefresh));
  getStr(p, "staccess", out.stravaAccess, sizeof(out.stravaAccess));
  if (p.isKey("stexp")) out.stravaExpires = p.getUInt("stexp", 0);
  getStr(p, "stname", out.stravaAthlete, sizeof(out.stravaAthlete));
  if (p.isKey("upstrava")) out.uploadStrava = p.getBool("upstrava", true);
  if (p.isKey("upicu")) out.uploadIcu = p.getBool("upicu", true);
  if (p.isKey("zones") && p.getBytesLength("zones") == sizeof(Plan::Zones)) {
    p.getBytes("zones", &out.zones, sizeof(Plan::Zones));
  }
  p.end();
}

void storeProfile(int index, const Profile& in) {
  char ns[8];
  nsFor(index, ns, sizeof(ns));
  Preferences p;
  if (!p.begin(ns, false)) return;
  p.putString("name", in.name);
  p.putFloat("weight", in.weightKg);
  p.putFloat("freekmh", in.freeRunKmh);
  for (int i = 0; i < Plan::kZwoPaces; i++) p.putFloat(kPaceKeys[i], in.zwo.secPerKm[i]);
  p.putUChar("pacedef", (uint8_t)in.zwo.defaultIndex);
  putAddr(p, "hrm", in.hrm);
  p.putString("hrmname", in.hrmName);
  p.putString("icuid", in.icuAthlete);
  p.putString("icukey", in.icuKey);
  p.putString("stcid", in.stravaClientId);
  p.putString("stsec", in.stravaSecret);
  p.putString("strefresh", in.stravaRefresh);
  p.putString("staccess", in.stravaAccess);
  p.putUInt("stexp", in.stravaExpires);
  p.putString("stname", in.stravaAthlete);
  p.putBool("upstrava", in.uploadStrava);
  p.putBool("upicu", in.uploadIcu);
  p.putBytes("zones", &in.zones, sizeof(Plan::Zones));
  p.end();
}

}  // namespace

namespace Settings {

void begin() {
  s_lock = xSemaphoreCreateMutex();
  Guard g;
  s_global = GlobalSettings();
  strncpy(s_global.tz, kDefaultTz, sizeof(s_global.tz) - 1);
  Preferences p;
  if (p.begin("global", true)) {
    getStr(p, "ssid", s_global.wifiSsid, sizeof(s_global.wifiSsid));
    getStr(p, "pass", s_global.wifiPass, sizeof(s_global.wifiPass));
    getStr(p, "tz", s_global.tz, sizeof(s_global.tz));
    getAddr(p, "tread", s_global.treadmill);
    getStr(p, "treadname", s_global.treadmillName, sizeof(s_global.treadmillName));
    if (p.isKey("profiles")) s_global.profileCount = p.getUChar("profiles", kDefaultProfiles);
    s_global.debugLog = p.getBool("dbglog", false);
    p.end();
  }
  if (s_global.profileCount < 1 || s_global.profileCount > kMaxProfiles) {
    s_global.profileCount = kDefaultProfiles;
  }
  for (int i = 0; i < kMaxProfiles; i++) loadProfile(i, s_profiles[i]);
}

GlobalSettings global() {
  Guard g;
  return s_global;
}

Profile profile(int index) {
  Guard g;
  if (index < 0 || index >= kMaxProfiles) return Profile();
  return s_profiles[index];
}

int profileCount() {
  Guard g;
  return s_global.profileCount;
}

void saveGlobal(const GlobalSettings& in) {
  Guard g;
  s_global = in;
  Preferences p;
  if (!p.begin("global", false)) return;
  p.putString("ssid", in.wifiSsid);
  p.putString("pass", in.wifiPass);
  p.putString("tz", in.tz);
  putAddr(p, "tread", in.treadmill);
  p.putString("treadname", in.treadmillName);
  p.putUChar("profiles", in.profileCount);
  p.putBool("dbglog", in.debugLog);
  p.end();
}

void saveProfile(int index, const Profile& in) {
  if (index < 0 || index >= kMaxProfiles) return;
  Guard g;
  s_profiles[index] = in;
  storeProfile(index, in);
}

void saveStravaTokens(int index, const char* access, const char* refresh, uint32_t expires) {
  if (index < 0 || index >= kMaxProfiles) return;
  Guard g;
  Profile& p = s_profiles[index];
  strlcpy(p.stravaAccess, access, sizeof(p.stravaAccess));
  strlcpy(p.stravaRefresh, refresh, sizeof(p.stravaRefresh));
  p.stravaExpires = expires;
  storeProfile(index, p);
}

void saveZones(int index, const Plan::Zones& zones) {
  if (index < 0 || index >= kMaxProfiles) return;
  Guard g;
  if (memcmp(&s_profiles[index].zones, &zones, sizeof(zones)) == 0) return;
  s_profiles[index].zones = zones;
  storeProfile(index, s_profiles[index]);
}

void factoryReset() {
  Guard g;
  Preferences p;
  p.begin("global", false);
  p.clear();
  p.end();
  for (int i = 0; i < kMaxProfiles; i++) {
    char ns[8];
    nsFor(i, ns, sizeof(ns));
    p.begin(ns, false);
    p.clear();
    p.end();
  }
}

}  // namespace Settings
