#include "Strava.h"

#include <time.h>

#include "store/Settings.h"

namespace {

const char* kTokenUrl = "https://www.strava.com/oauth/token";
const char* kUploadUrl = "https://www.strava.com/api/v3/uploads";

Https::Result storeTokens(int index, const Https::Result& r) {
  Https::Result out = r;
  JsonDocument doc;
  if (deserializeJson(doc, r.body)) {
    out.status = -100;
    out.error = "bad token response";
    return out;
  }
  const char* access = doc["access_token"] | "";
  const char* refresh = doc["refresh_token"] | "";
  const uint32_t expires = doc["expires_at"] | 0u;
  if (!access[0] || !refresh[0]) {
    out.status = -100;
    out.error = "no token in response";
    return out;
  }
  Settings::saveStravaTokens(index, access, refresh, expires);
  return out;
}

// A valid access token, refreshing it if it is (nearly) expired.
Https::Result ensureToken(int index, String& access) {
  Profile p = Settings::profile(index);
  Https::Result r;
  if (!p.hasStravaApp() || !p.stravaConnected()) {
    r.error = "Strava not connected";
    return r;
  }
  const uint32_t now = (uint32_t)time(nullptr);
  if (p.stravaAccess[0] && p.stravaExpires > now + 300) {
    access = p.stravaAccess;
    r.status = 200;
    return r;
  }
  const String body = String("client_id=") + Https::urlEncode(p.stravaClientId) +
                      "&client_secret=" + Https::urlEncode(p.stravaSecret) +
                      "&grant_type=refresh_token&refresh_token=" + Https::urlEncode(p.stravaRefresh);
  r = Https::postForm(kTokenUrl, body);
  if (!r.ok()) {
    r.error = "token refresh: " + r.error;
    return r;
  }
  r = storeTokens(index, r);
  access = Settings::profile(index).stravaAccess;
  return r;
}

bool isDuplicate(const char* error, String& activityId) {
  // "fit_123.fit duplicate of <a href='/activities/16123123123' ...>"
  const char* d = strstr(error, "duplicate of");
  if (!d) return false;
  const char* a = strstr(d, "/activities/");
  if (a) {
    a += strlen("/activities/");
    activityId = "";
    while (isdigit((unsigned char)*a)) activityId += *a++;
  }
  return true;
}

}  // namespace

namespace Strava {

String authorizeUrl(int profile, const String& redirectUri, const String& state) {
  const Profile p = Settings::profile(profile);
  return String("https://www.strava.com/oauth/authorize?client_id=") + Https::urlEncode(p.stravaClientId) +
         "&response_type=code&approval_prompt=force&scope=activity:write,activity:read" +
         "&redirect_uri=" + Https::urlEncode(redirectUri) + "&state=" + Https::urlEncode(state);
}

Https::Result exchangeCode(int index, const String& code) {
  const Profile p = Settings::profile(index);
  const String body = String("client_id=") + Https::urlEncode(p.stravaClientId) +
                      "&client_secret=" + Https::urlEncode(p.stravaSecret) + "&code=" + Https::urlEncode(code) +
                      "&grant_type=authorization_code";
  Https::Result r = Https::postForm(kTokenUrl, body);
  if (!r.ok()) return r;
  r = storeTokens(index, r);
  if (r.ok()) {
    JsonDocument doc;
    if (!deserializeJson(doc, r.body)) {
      Profile q = Settings::profile(index);
      snprintf(q.stravaAthlete, sizeof(q.stravaAthlete), "%s %s", (const char*)(doc["athlete"]["firstname"] | ""),
               (const char*)(doc["athlete"]["lastname"] | ""));
      Settings::saveProfile(index, q);
    }
  }
  return r;
}

Https::Result upload(int index, const String& fitPath, const String& fileName, const String& name, String& activityId) {
  String access;
  Https::Result r = ensureToken(index, access);
  if (!r.ok()) return r;

  const String bearer = "Bearer " + access;
  const Https::Field fields[] = {
      {"data_type", "fit"},
      {"name", name},
      {"external_id", fileName},
  };
  r = Https::postMultipart(kUploadUrl, bearer, fields, 3, "file", fileName, fitPath);
  if (!r.ok()) return r;

  JsonDocument doc;
  if (deserializeJson(doc, r.body)) {
    r.status = -100;
    r.error = "bad upload response";
    return r;
  }
  const uint64_t uploadId = doc["id"] | 0ull;
  // Strava processes uploads asynchronously; poll until it says which
  // activity it became (or why not).
  for (int attempt = 0; attempt < 12; attempt++) {
    const char* error = doc["error"] | "";
    if (error[0]) {
      if (isDuplicate(error, activityId)) {
        r.status = 200;
        r.error = "";
        return r;
      }
      r.status = kRejected;
      r.error = String("Strava: ") + error;
      return r;
    }
    const uint64_t activity = doc["activity_id"] | 0ull;
    if (activity) {
      activityId = String((unsigned long long)activity);
      r.status = 200;
      return r;
    }
    delay(5000);
    doc.clear();
    Https::Result poll = Https::getJson(String(kUploadUrl) + "/" + String((unsigned long long)uploadId), bearer, doc);
    if (!poll.ok()) {
      // Strava already has the file. Marking the run failed would upload it
      // again later (it then comes back as a duplicate); count it as done.
      Serial.printf("[strava] status check failed (%d %s); upload %llu counts as done\n", poll.status,
                    poll.error.c_str(), (unsigned long long)uploadId);
      activityId = "processing (status check: " + poll.error + ")";
      r.status = 200;
      r.error = "";
      return r;
    }
  }
  // Still processing: it will most likely appear; don't upload it again.
  activityId = "processing";
  r.status = 200;
  return r;
}

}  // namespace Strava
