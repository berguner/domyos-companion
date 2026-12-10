#include "SetupServer.h"

#include <LittleFS.h>
#include <SD.h>
#include <WebServer.h>
#include <esp_random.h>
#include <time.h>

#include <functional>
#include <memory>
#include <new>

#include "Intervals.h"
#include "Jobs.h"
#include "Version.h"
#include "Strava.h"
#include "Wifi.h"
#include "record/SdCard.h"
#include "record/Storage.h"
#include "store/Settings.h"

namespace {

WebServer s_server(80);
volatile bool s_uploadRequest = false;
volatile bool s_settingsChanged = false;
// Strava connect in progress: the random `state` sent to Strava and the
// profile it is for. The callback must bring the same state back, so a link
// made by someone else cannot connect their Strava account to a profile.
String s_stravaState;
int s_stravaProfile = 0;

// s/km -> "m:ss"
String formatPaceMs(float secPerKm) {
  const unsigned s = (unsigned)lroundf(secPerKm);
  char buf[12];
  snprintf(buf, sizeof(buf), "%u:%02u", s / 60, s % 60);
  return buf;
}

// Common time zones as POSIX TZ strings (what the C library needs; the
// device has no zone database). "Other" takes any POSIX TZ string.
struct Zone {
  const char* label;
  const char* tz;
};
const Zone kZones[] = {
    {"UTC-10 Honolulu", "HST10"},
    {"UTC-9 Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"UTC-8 Los Angeles, Vancouver", "PST8PDT,M3.2.0,M11.1.0"},
    {"UTC-7 Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"UTC-7 Phoenix", "MST7"},
    {"UTC-6 Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"UTC-6 Mexico City", "CST6"},
    {"UTC-5 New York, Toronto", "EST5EDT,M3.2.0,M11.1.0"},
    {"UTC-5 Bogota, Lima", "<-05>5"},
    {"UTC-4 Halifax", "AST4ADT,M3.2.0,M11.1.0"},
    {"UTC-3 Sao Paulo, Buenos Aires", "<-03>3"},
    {"UTC Reykjavik", "GMT0"},
    {"UTC", "UTC0"},
    {"UTC+0 London, Dublin", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"UTC+0 Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"UTC+1 Berlin, Vienna, Paris, Rome, Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"UTC+1 Lagos", "WAT-1"},
    {"UTC+2 Athens, Helsinki, Kyiv, Bucharest", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"UTC+2 Cairo", "EET-2EEST,M4.5.5/0,M10.5.4/24"},
    {"UTC+2 Jerusalem", "IST-2IDT,M3.4.4/26,M10.5.0"},
    {"UTC+2 Johannesburg", "SAST-2"},
    {"UTC+3 Istanbul", "<+03>-3"},
    {"UTC+3 Moscow", "MSK-3"},
    {"UTC+3 Nairobi", "EAT-3"},
    {"UTC+3:30 Tehran", "<+0330>-3:30"},
    {"UTC+4 Dubai", "<+04>-4"},
    {"UTC+5 Karachi", "PKT-5"},
    {"UTC+5:30 India", "IST-5:30"},
    {"UTC+6 Dhaka", "<+06>-6"},
    {"UTC+7 Bangkok, Jakarta", "<+07>-7"},
    {"UTC+8 Beijing, Hong Kong, Singapore, Perth", "<+08>-8"},
    {"UTC+9 Tokyo, Seoul", "<+09>-9"},
    {"UTC+9:30 Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
    {"UTC+10 Brisbane", "AEST-10"},
    {"UTC+10 Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"UTC+12 Auckland", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};

// Letters, digits and + - : , . / < > only, as POSIX TZ strings use.
bool validTz(const String& tz) {
  if (tz.length() < 3 || tz.length() >= sizeof(GlobalSettings::tz)) return false;
  for (size_t i = 0; i < tz.length(); i++) {
    const char c = tz[i];
    if (!isalnum((unsigned char)c) && !strchr("+-:,./<>", c)) return false;
  }
  return true;
}

String esc(const String& s) {
  String o;
  o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    const char c = s[i];
    if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '&') o += "&amp;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else o += c;
  }
  return o;
}

String page(const String& title, const String& body) {
  String h;
  h.reserve(body.length() + 1200);
  h += F("<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
         "<title>Domyos Companion</title><style>"
         "body{font-family:system-ui,sans-serif;max-width:640px;margin:0 auto;padding:12px;background:#111;color:#eee}"
         "a{color:#6af}h1{font-size:1.4em}h2{font-size:1.1em;margin-top:1.6em;border-bottom:1px solid #333}"
         "label{display:block;margin:.6em 0 .2em;color:#aaa;font-size:.9em}"
         "input[type=text],input[type=password],input[type=number],input[type=url],select{width:100%;box-sizing:border-box;"
         "padding:8px;background:#222;color:#eee;border:1px solid #444;border-radius:6px}"
         "button,.btn{display:inline-block;margin:.6em .4em 0 0;padding:8px 14px;background:#2a6;color:#fff;border:0;"
         "border-radius:6px;text-decoration:none;font-size:1em}.warn{background:#a33}.grey{background:#555}"
         "table{width:100%;border-collapse:collapse}td,th{padding:6px 4px;border-bottom:1px solid #333;text-align:left;"
         "font-size:.9em}.ok{color:#5d5}.bad{color:#e66}.muted{color:#888;font-size:.9em}code{color:#fc6}pre{white-space:pre-wrap;word-break:break-word;font-size:.8em}"
         "form.inline{display:inline}</style></head><body>");
  h += "<h1>" + esc(title) + "</h1>";
  h += body;
  h += F("<p class=muted><a href='/'>Home</a> &middot; <a href='/runs'>Recordings</a> &middot; ");
  h += esc(firmwareVersion());
  h += F("</p></body></html>");
  return h;
}

void send(const String& title, const String& body) { s_server.send(200, "text/html", page(title, body)); }

void redirect(const String& to) {
  s_server.sendHeader("Location", to);
  s_server.send(303, "text/plain", "");
}

int profileArg() {
  const int i = s_server.arg("i").toInt();
  return (i >= 0 && i < kMaxProfiles) ? i : 0;
}

String host() {
  String h = s_server.hostHeader();
  if (h.isEmpty()) h = String(kHostname) + ".local";
  return h;
}

String stateText(Storage::State st, const String& msg) {
  switch (st) {
    case Storage::State::Done: return "<span class=ok>done</span> " + esc(msg);
    case Storage::State::Pending: return "<span>pending</span> <span class=muted>" + esc(msg) + "</span>";
    case Storage::State::Failed: return "<span class=bad>failed</span> " + esc(msg);
    default: return "<span class=muted>-</span>";
  }
}

// ---- pages ------------------------------------------------------------------

void handleIndex() {
  const GlobalSettings g = Settings::global();
  String b;
  b += "<p>Wi-Fi: " + (Net::online() ? "<span class=ok>" + esc(g.wifiSsid) + "</span> " + Net::address()
                                      : String("<span class=bad>not connected</span>")) + "</p>";
  b += "<p>Treadmill: " + (g.treadmill.set ? esc(g.treadmillName) : String("not found yet")) + "</p>";

  b += "<h2>Profiles</h2><table>";
  for (int i = 0; i < g.profileCount; i++) {
    const Profile p = Settings::profile(i);
    b += "<tr><td><a href='/profile?i=" + String(i) + "'>" + esc(p.name) + "</a></td><td>";
    b += p.hasIcu() ? "<span class=ok>intervals.icu</span>" : "<span class=bad>no intervals.icu</span>";
    b += " &middot; ";
    b += p.stravaConnected() ? "<span class=ok>Strava</span>" : "<span class=bad>no Strava</span>";
    b += " &middot; HR: " + (p.hrm.set ? esc(p.hrmName) : String("none"));
    b += "</td></tr>";
  }
  b += "</table><form method=post action='/profiles'><label>Number of profiles</label>"
       "<input type=number name=n min=1 max=" + String(kMaxProfiles) + " value=" + String(g.profileCount) +
       "><button>Save</button></form>";

  b += "<h2>Wi-Fi</h2><form method=post action='/wifi'>"
       "<label>Network name</label><input type=text name=ssid value=\"" + esc(g.wifiSsid) + "\">"
       "<label>Password (leave empty to keep)</label><input type=password name=pass>"
       "<button>Save and restart</button></form>";

  b += "<h2>Time</h2><p>Device time: ";
  if (Net::timeValid()) {
    const time_t now = time(nullptr);
    char buf[40];
    strftime(buf, sizeof(buf), "%a %d %b %Y, %H:%M (%Z)", localtime(&now));
    b += String(buf);
  } else {
    b += "<span class=bad>not set yet (set over Wi-Fi)</span>";
  }
  b += "</p><form method=post action='/time'><label>Time zone</label><select name=zone>";
  const String current = g.tz[0] ? String(g.tz) : String(kDefaultTz);
  bool listed = false;
  for (const Zone& z : kZones) {
    const bool sel = current == z.tz;
    listed = listed || sel;
    b += "<option value=\"" + esc(z.tz) + "\"" + (sel ? " selected" : "") + ">" + esc(z.label) + "</option>";
  }
  b += String("<option value=other") + (listed ? "" : " selected") + ">Other (POSIX TZ below)</option></select>"
       "<label>Other: POSIX TZ string, e.g. <code>CET-1CEST,M3.5.0,M10.5.0/3</code></label>"
       "<input type=text name=other value=\"" + (listed ? String() : esc(current)) + "\">"
       "<button>Save</button></form>";

  b += "<h2>microSD card</h2><p>" + esc(SdCard::statusText()) + "</p>";
  if (SdCard::status() == SdCard::Status::Ready) {
    b += "<p class=muted>Saved runs are copied to <code>/runs</code> on the card.</p>"
         "<form method=post action='/sd/settings'><label><input type=checkbox name=dbg" +
         String(g.debugLog ? " checked" : "") +
         "> Treadmill debug log: every BLE frame of each run to <code>/debug</code></label>"
         "<button>Save</button></form><p><a href='/sd'>Debug logs</a></p>";
  } else {
    b += "<p class=muted>Optional. Use a FAT32 card (4-32 GB) and restart; runs are then also archived there.</p>";
  }

  b += "<h2>Device</h2><form method=post action='/forget-treadmill' class=inline>"
       "<button class=grey>Forget treadmill</button></form>"
       "<form method=post action='/reboot' class=inline><button class=grey>Restart</button></form>";
  b += "<p class=muted>Storage: " + String(LittleFS.usedBytes() / 1024) + " / " +
       String(LittleFS.totalBytes() / 1024) + " KB used</p>";
  send("Domyos Companion", b);
}

void handleProfilesCount() {
  GlobalSettings g = Settings::global();
  const int n = s_server.arg("n").toInt();
  if (n >= 1 && n <= kMaxProfiles) {
    g.profileCount = n;
    Settings::saveGlobal(g);
    s_settingsChanged = true;
  }
  redirect("/");
}

void handleWifi() {
  GlobalSettings g = Settings::global();
  strlcpy(g.wifiSsid, s_server.arg("ssid").c_str(), sizeof(g.wifiSsid));
  if (s_server.arg("pass").length()) strlcpy(g.wifiPass, s_server.arg("pass").c_str(), sizeof(g.wifiPass));
  Settings::saveGlobal(g);
  send("Saved", "<p>Restarting and joining <b>" + esc(g.wifiSsid) + "</b>. Then open <a href='http://" +
                    String(kHostname) + ".local/'>http://" + kHostname + ".local/</a>.</p>");
  delay(500);
  ESP.restart();
}

void handleTime() {
  String tz = s_server.arg("zone");
  if (tz == "other") tz = s_server.arg("other");
  tz.trim();
  if (!validTz(tz)) {
    send("Time zone", "<p class=bad>That is not a POSIX TZ string (letters, digits and <code>+-:,./&lt;&gt;</code>, "
                      "for example <code>CET-1CEST,M3.5.0,M10.5.0/3</code>).</p><p><a href='/'>Back</a></p>");
    return;
  }
  GlobalSettings g = Settings::global();
  strlcpy(g.tz, tz.c_str(), sizeof(g.tz));
  Settings::saveGlobal(g);
  Net::applyTimeZone();
  s_settingsChanged = true;
  redirect("/");
}

void handleForgetTreadmill() {
  GlobalSettings g = Settings::global();
  g.treadmill = BleAddr();
  g.treadmillName[0] = 0;
  Settings::saveGlobal(g);
  redirect("/");
}

void handleReboot() {
  send("Restarting", "<p>Back in a few seconds.</p>");
  delay(500);
  ESP.restart();
}

void handleProfileGet() {
  const int i = profileArg();
  const Profile p = Settings::profile(i);
  const String redirectUri = "http://" + host() + "/strava/callback";
  String b;
  b += "<form method=post action='/profile?i=" + String(i) + "'>";
  b += "<label>Name</label><input type=text name=name maxlength=23 value=\"" + esc(p.name) + "\">";
  b += "<label>Weight (kg, for calories)</label><input type=number step=0.1 name=weight value=" +
       String(p.weightKg, 1) + ">";
  b += "<label>Free run start speed (km/h)</label><input type=number step=0.1 name=freekmh value=" +
       String(p.freeRunKmh, 1) + ">";

  // Race paces, as QZ's pace settings.
  static const char* kPaceLabels[Plan::kZwoPaces] = {"1 mile", "5 km", "10 km", "Half marathon", "Marathon"};
  b += "<h2>Race paces (.zwo workouts)</h2><p class=muted>Speeds in <code>.zwo</code> files from the SD card are a "
       "fraction of one of these paces, picked by the step's <code>pace</code> attribute (0 = 1 mile &hellip; 4 = "
       "marathon), as in QZ. Enter m:ss per km. A pace left empty is worked out from the nearest one you did "
       "enter (Riegel's formula); the grey value shows what would be used.</p>";
  for (int k = 0; k < Plan::kZwoPaces; k++) {
    const float own = p.zwo.secPerKm[k];
    const float derived = own > 0 ? 0 : Plan::zwoReferencePace(k, p.zwo);
    b += "<label>" + String(kPaceLabels[k]) + " pace</label><input type=text name=pace" + String(k) +
         " placeholder='" + (derived > 0 ? formatPaceMs(derived) : String("m:ss")) + "' value=\"" +
         (own > 0 ? formatPaceMs(own) : String()) + "\">";
  }
  b += "<label>Steps without a <code>pace</code> attribute use</label><select name=pacedef>";
  for (int k = 0; k < Plan::kZwoPaces; k++) {
    b += "<option value=" + String(k) + (p.zwo.defaultIndex == k ? " selected" : "") + ">" + kPaceLabels[k] +
         " pace</option>";
  }
  b += "</select>";

  b += "<h2>intervals.icu</h2><p class=muted>Settings &rarr; Developer Settings on intervals.icu shows the athlete "
       "ID and API key.</p>";
  b += "<label>Athlete ID (e.g. i123456)</label><input type=text name=icuid value=\"" + esc(p.icuAthlete) + "\">";
  b += "<label>API key " + String(p.icuKey[0] ? "(set; leave empty to keep)" : "") +
       "</label><input type=password name=icukey>";
  b += "<label><input type=checkbox name=upicu value=1" + String(p.uploadIcu ? " checked" : "") +
       "> Upload runs to intervals.icu</label>";

  b += "<h2>Strava</h2><p class=muted>Create an API application at "
       "<a href='https://www.strava.com/settings/api' target=_blank>strava.com/settings/api</a> and set its "
       "<b>Authorization Callback Domain</b> to <code>" + esc(host()) + "</code>. New Strava apps may be limited to "
       "one athlete, in which case each person needs their own app.</p>";
  b += "<label>Client ID</label><input type=text name=stcid value=\"" + esc(p.stravaClientId) + "\">";
  b += "<label>Client secret " + String(p.stravaSecret[0] ? "(set; leave empty to keep)" : "") +
       "</label><input type=password name=stsec>";
  b += "<label><input type=checkbox name=upstrava value=1" + String(p.uploadStrava ? " checked" : "") +
       "> Upload runs to Strava</label>";
  b += "<button>Save</button></form>";

  b += "<h2>Connections</h2>";
  if (p.hasIcu()) b += "<p><a class=btn href='/icu/test?i=" + String(i) + "'>Test intervals.icu</a></p>";
  if (p.stravaConnected()) {
    b += "<p>Strava: <span class=ok>connected</span> " + esc(p.stravaAthlete) + "</p>";
  }
  if (p.hasStravaApp()) {
    b += "<p><a class=btn href='/strava/connect?i=" + String(i) + "'>" +
         String(p.stravaConnected() ? "Reconnect Strava" : "Connect Strava") + "</a></p>";
    b += "<p class=muted>If the browser cannot open " + esc(redirectUri) +
         " after approving (some phones do not resolve .local names), copy the address it tried to open and "
         "paste it here:</p><form method=post action='/strava/paste?i=" + String(i) +
         "'><input type=url name=url placeholder='http://...code=...'><button class=grey>Use this link</button></form>";
  }
  if (p.stravaConnected()) {
    b += "<form method=post action='/strava/disconnect?i=" + String(i) +
         "'><button class=warn>Disconnect Strava</button></form>";
  }
  b += "<p class=muted>The heart rate strap is paired on the device: pick the profile, then the HR button.</p>";
  send(p.name, b);
}

void copyArg(const char* name, char* out, size_t n, bool keepIfEmpty) {
  const String v = s_server.arg(name);
  if (keepIfEmpty && v.isEmpty()) return;
  String t = v;
  t.trim();
  strlcpy(out, t.c_str(), n);
}

void handleProfilePost() {
  const int i = profileArg();
  Profile p = Settings::profile(i);
  const String oldClient = p.stravaClientId;
  copyArg("name", p.name, sizeof(p.name), true);
  const float w = s_server.arg("weight").toFloat();
  if (w > 20 && w < 250) p.weightKg = w;
  const float f = s_server.arg("freekmh").toFloat();
  if (f >= 1 && f <= kMaxSpeedKmh) p.freeRunKmh = f;
  for (int k = 0; k < Plan::kZwoPaces; k++) {
    // "m:ss" (or plain seconds); empty clears it.
    String v = s_server.arg("pace" + String(k));
    v.trim();
    const int colon = v.indexOf(':');
    const float s = colon >= 0 ? v.substring(0, colon).toInt() * 60.0f + v.substring(colon + 1).toFloat() : v.toFloat();
    if (v.isEmpty()) {
      p.zwo.secPerKm[k] = 0;
    } else if (s >= 120 && s <= 1200) {  // 2:00 to 20:00 per km
      p.zwo.secPerKm[k] = s;
    }
  }
  if (s_server.hasArg("pacedef")) {
    const int d = s_server.arg("pacedef").toInt();
    if (d >= 0 && d < Plan::kZwoPaces) p.zwo.defaultIndex = d;
  }
  copyArg("icuid", p.icuAthlete, sizeof(p.icuAthlete), false);
  copyArg("icukey", p.icuKey, sizeof(p.icuKey), true);
  copyArg("stcid", p.stravaClientId, sizeof(p.stravaClientId), false);
  copyArg("stsec", p.stravaSecret, sizeof(p.stravaSecret), true);
  p.uploadIcu = s_server.hasArg("upicu");
  p.uploadStrava = s_server.hasArg("upstrava");
  if (oldClient != p.stravaClientId) {
    // Tokens belong to the old app.
    p.stravaAccess[0] = p.stravaRefresh[0] = p.stravaAthlete[0] = 0;
    p.stravaExpires = 0;
  }
  Settings::saveProfile(i, p);
  s_settingsChanged = true;
  redirect("/profile?i=" + String(i));
}

const char kBusy[] = "<p class=bad>The device is busy with an upload or download; try again in a minute.</p>";

void handleIcuTest() {
  const int i = profileArg();
  const Profile p = Settings::profile(i);
  String b;
  // HTTPS on the jobs task: this one's stack is too small for TLS.
  const bool ran = Jobs::call([&] {
    Plan::Zones z;
    Https::Result r = Intervals::fetchZones(p, z);
    if (!r.ok()) {
      b += "<p class=bad>" + esc(r.error) + "</p>";
      return;
    }
    Settings::saveZones(i, z);
    String pace = "not set";
    if (z.thresholdMps > 0) {
      const unsigned s = (unsigned)lroundf(1000.0f / z.thresholdMps);
      char buf[40];
      snprintf(buf, sizeof(buf), "%u:%02u /km (%.1f km/h)", s / 60, s % 60, z.thresholdMps * 3.6f);
      pace = buf;
    }
    b += "<p class=ok>Connected.</p><p>Threshold pace: " + pace +
         ", " + String(z.paceCount) + " pace zones, " + String(z.hrCount) + " HR zones.</p>";
    // A Workout is a few KB: keep it off the stack.
    std::unique_ptr<Plan::Workout> w(new (std::nothrow) Plan::Workout);
    size_t n = 0;
    if (w && Net::timeValid() && Intervals::fetchDay(p, Net::today(), w.get(), 1, n).ok()) {
      b += "<p>Today: " + (n ? esc(w->name) : String("no run planned")) + "</p>";
    }
  });
  if (!ran) b = kBusy;
  b += "<p><a href='/profile?i=" + String(i) + "'>Back</a></p>";
  send("intervals.icu", b);
}

void handleStravaConnect() {
  const int i = profileArg();
  char state[17];
  snprintf(state, sizeof(state), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
  s_stravaState = state;
  s_stravaProfile = i;
  redirect(Strava::authorizeUrl(i, "http://" + host() + "/strava/callback", s_stravaState));
}

void finishStrava(int i, const String& code, const String& error) {
  String b;
  if (error.length() || code.isEmpty()) {
    b = "<p class=bad>Strava did not authorize: " + esc(error.length() ? error : String("no code")) + "</p>";
  } else {
    Https::Result r;
    if (!Jobs::call([&] { r = Strava::exchangeCode(i, code); })) r.error = "The device is busy; try connecting again in a minute.";
    if (r.ok()) {
      b = "<p class=ok>Connected as " + esc(Settings::profile(i).stravaAthlete) + ".</p>";
      s_settingsChanged = true;
    } else {
      b = "<p class=bad>" + esc(r.error) + "</p>";
    }
  }
  b += "<p><a href='/profile?i=" + String(i) + "'>Back</a></p>";
  send("Strava", b);
}

// Checks the state Strava sent back against the one from handleStravaConnect
// and uses it up.
bool takeStravaState(const String& state) {
  const bool ok = !s_stravaState.isEmpty() && state == s_stravaState;
  s_stravaState = "";
  return ok;
}

const char* kStaleStrava = "<p class=bad>This Strava link does not belong to the last <b>Connect Strava</b> on this "
                           "device (or the device restarted since). Press Connect Strava again.</p>";

void handleStravaCallback() {
  if (!takeStravaState(s_server.arg("state"))) {
    send("Strava", kStaleStrava);
    return;
  }
  finishStrava(s_stravaProfile, s_server.arg("code"), s_server.arg("error"));
}

// Pulls `key`'s value out of a pasted URL.
String queryValue(const String& url, const String& key) {
  int at = url.indexOf("?" + key + "=");
  if (at < 0) at = url.indexOf("&" + key + "=");
  if (at < 0) return "";
  at += key.length() + 2;
  int end = url.indexOf('&', at);
  if (end < 0) end = url.length();
  return url.substring(at, end);
}

void handleStravaPaste() {
  const String url = s_server.arg("url");
  if (!takeStravaState(queryValue(url, "state"))) {
    send("Strava", kStaleStrava);
    return;
  }
  finishStrava(s_stravaProfile, queryValue(url, "code"), queryValue(url, "error"));
}

void handleStravaDisconnect() {
  const int i = profileArg();
  Profile p = Settings::profile(i);
  p.stravaAccess[0] = p.stravaRefresh[0] = p.stravaAthlete[0] = 0;
  p.stravaExpires = 0;
  Settings::saveProfile(i, p);
  redirect("/profile?i=" + String(i));
}

void handleRuns() {
  String bases[40];
  const size_t n = Storage::listRuns(bases, 40);
  String b = "<form method=post action='/runs/retry'><button>Upload pending now</button></form><table>"
             "<tr><th>Run</th><th>intervals.icu</th><th>Strava</th><th></th></tr>";
  for (size_t i = 0; i < n; i++) {
    Storage::Upload u;
    const bool has = Storage::loadUpload(bases[i], u);
    Log::Header h;
    Storage::readHeader(bases[i], h);
    char when[24] = "?";
    const time_t t = h.startUnix;
    if (t) strftime(when, sizeof(when), "%a %d %b %H:%M", localtime(&t));
    const String profile = Settings::profile(has ? u.profile : h.profile).name;
    b += "<tr><td>" + esc(h.name[0] ? String(h.name) : bases[i]) + "<br><span class=muted>" + when + " &middot; " +
         esc(profile) + "</span></td>";
    if (has) {
      b += "<td>" + stateText(u.icu, u.icuMsg) + "</td><td>" + stateText(u.strava, u.stravaMsg) + "</td>";
    } else {
      b += "<td colspan=2 class=muted>unfinished (resolve on the device)</td>";
    }
    b += "<td>";
    if (LittleFS.exists(Storage::fitPath(bases[i]))) {
      b += "<a href='/runs/file?b=" + bases[i] + "'>FIT</a> ";
    }
    b += "<form method=post class=inline action='/runs/retry?b=" + bases[i] +
         "'><button class=grey>Retry</button></form>"
         "<form method=post class=inline action='/runs/delete?b=" + bases[i] +
         "' onsubmit=\"return confirm('Delete this run?')\"><button class=warn>Delete</button></form></td></tr>";
  }
  b += "</table>";
  if (n == 0) b += "<p class=muted>No recordings.</p>";
  const String log = Storage::uploadLog();
  b += "<h2>Upload log</h2>";
  b += log.length() ? "<pre>" + esc(log) + "</pre>" : String("<p class=muted>No uploads yet.</p>");
  send("Recordings", b);
}

bool validBase(const String& b) {
  if (b.isEmpty() || b.length() > 12) return false;
  for (size_t i = 0; i < b.length(); i++) {
    if (!isdigit((unsigned char)b[i])) return false;
  }
  return true;
}

void handleRunFile() {
  const String b = s_server.arg("b");
  if (!validBase(b)) {
    s_server.send(400, "text/plain", "bad run");
    return;
  }
  File f = LittleFS.open(Storage::fitPath(b), FILE_READ);
  if (!f) {
    s_server.send(404, "text/plain", "no FIT file");
    return;
  }
  s_server.sendHeader("Content-Disposition", "attachment; filename=domyos-" + b + ".fit");
  s_server.streamFile(f, "application/octet-stream");
  f.close();
}

void handleRunRetry() {
  const String b = s_server.arg("b");
  if (validBase(b)) {
    Storage::Upload u;
    if (Storage::loadUpload(b, u)) {
      const Profile p = Settings::profile(u.profile);
      // Failed targets get another go; ones switched off since stay off.
      if (u.icu == Storage::State::Failed || (u.icu == Storage::State::Off && p.uploadIcu && p.hasIcu())) {
        u.icu = Storage::State::Pending;
      }
      if (u.strava == Storage::State::Failed ||
          (u.strava == Storage::State::Off && p.uploadStrava && p.stravaConnected())) {
        u.strava = Storage::State::Pending;
      }
      Storage::saveUpload(u);
    }
  }
  s_uploadRequest = true;
  redirect("/runs");
}

void handleRunDelete() {
  const String b = s_server.arg("b");
  // Not the recording still being written, and not while an upload may be
  // reading the files.
  if (validBase(b) && !(Storage::recording() && b == Storage::currentBase()) && !Jobs::busy()) {
    Storage::deleteRun(b);
  }
  redirect("/runs");
}

void handleSdSettings() {
  GlobalSettings g = Settings::global();
  g.debugLog = s_server.hasArg("dbg");
  Settings::saveGlobal(g);
  redirect("/");
}

void handleSdLogs() {
  String names[kKeepDebugLogs + 4];
  const size_t n = SdCard::listLogs(names, kKeepDebugLogs + 4);
  String b = "<p class=muted>One file per run, newest first. Lines: time in s, then <code>&gt;</code> written "
             "or <code>&lt;</code> received and the frame in hex, or a log line.</p><table>";
  for (size_t i = 0; i < n; i++) {
    File f = SD.open(SdCard::logPath(names[i]));
    const size_t kb = f ? (f.size() + 1023) / 1024 : 0;
    if (f) f.close();
    b += "<tr><td><a href='/sd/file?f=" + esc(names[i]) + "'>" + esc(names[i]) + "</a></td><td>" + String(kb) +
         " KB</td><td><form method=post action='/sd/delete' class=inline><input type=hidden name=f value='" +
         esc(names[i]) + "'><button class=warn>Delete</button></form></td></tr>";
  }
  if (n == 0) b += "<tr><td class=muted>No logs yet.</td></tr>";
  b += "</table>";
  send("Debug logs", b);
}

void handleSdFile() {
  const String name = s_server.arg("f");
  if (!SdCard::validLogName(name) || SdCard::status() != SdCard::Status::Ready) {
    s_server.send(400, "text/plain", "bad name");
    return;
  }
  File f = SD.open(SdCard::logPath(name));
  if (!f || SdCard::logging()) {
    // The open log of a run in progress is still being written.
    if (f) f.close();
    s_server.send(404, "text/plain", "not available");
    return;
  }
  s_server.sendHeader("Content-Disposition", "attachment; filename=" + name);
  s_server.streamFile(f, "text/plain");
  f.close();
}

void handleSdDelete() {
  const String name = s_server.arg("f");
  if (SdCard::validLogName(name) && SdCard::status() == SdCard::Status::Ready && !SdCard::logging()) {
    SD.remove(SdCard::logPath(name));
  }
  redirect("/sd");
}

// Requests must be addressed to this device by name or IP. A web page whose
// own host name is made to resolve to the device (DNS rebinding) is refused.
bool hostAllowed() {
  String h = s_server.hostHeader();
  const int colon = h.indexOf(':');
  if (colon >= 0) h = h.substring(0, colon);
  h.toLowerCase();
  return h.isEmpty() || h == String(kHostname) + ".local" || h == Net::address();
}

// Every page goes through this. Besides the host check, a form sent from
// another site (its Origin is not this device) is refused, so a web page
// cannot change settings or delete runs through the visitor's browser.
std::function<void()> guarded(void (*fn)()) {
  return [fn] {
    if (!hostAllowed()) {
      if (Net::mode() == Net::Mode::AccessPoint) {
        redirect("http://" + Net::address() + "/");  // captive portal
      } else {
        s_server.send(403, "text/plain", "use http://" + String(kHostname) + ".local/ or the device's IP");
      }
      return;
    }
    if (s_server.method() != HTTP_GET) {
      const String origin = s_server.header("Origin");
      if (origin.length() && origin != "http://" + s_server.hostHeader()) {
        s_server.send(403, "text/plain", "cross-site request refused");
        return;
      }
    }
    fn();
  };
}

void handleNotFound() {
  if (Net::mode() == Net::Mode::AccessPoint) {
    // Captive portal: everything leads to the setup page.
    redirect("http://" + Net::address() + "/");
    return;
  }
  s_server.send(404, "text/plain", "not found");
}

}  // namespace

namespace SetupServer {

void begin() {
  s_server.on("/", HTTP_GET, guarded(handleIndex));
  s_server.on("/profiles", HTTP_POST, guarded(handleProfilesCount));
  s_server.on("/wifi", HTTP_POST, guarded(handleWifi));
  s_server.on("/time", HTTP_POST, guarded(handleTime));
  s_server.on("/forget-treadmill", HTTP_POST, guarded(handleForgetTreadmill));
  s_server.on("/reboot", HTTP_POST, guarded(handleReboot));
  s_server.on("/profile", HTTP_GET, guarded(handleProfileGet));
  s_server.on("/profile", HTTP_POST, guarded(handleProfilePost));
  s_server.on("/icu/test", HTTP_GET, guarded(handleIcuTest));
  s_server.on("/strava/connect", HTTP_GET, guarded(handleStravaConnect));
  s_server.on("/strava/callback", HTTP_GET, guarded(handleStravaCallback));
  s_server.on("/strava/paste", HTTP_POST, guarded(handleStravaPaste));
  s_server.on("/strava/disconnect", HTTP_POST, guarded(handleStravaDisconnect));
  s_server.on("/runs", HTTP_GET, guarded(handleRuns));
  s_server.on("/runs/file", HTTP_GET, guarded(handleRunFile));
  s_server.on("/runs/retry", HTTP_POST, guarded(handleRunRetry));
  s_server.on("/runs/delete", HTTP_POST, guarded(handleRunDelete));
  s_server.on("/sd", HTTP_GET, guarded(handleSdLogs));
  s_server.on("/sd/settings", HTTP_POST, guarded(handleSdSettings));
  s_server.on("/sd/file", HTTP_GET, guarded(handleSdFile));
  s_server.on("/sd/delete", HTTP_POST, guarded(handleSdDelete));
  s_server.onNotFound(handleNotFound);
  static const char* kHeaders[] = {"Origin"};
  s_server.collectHeaders(kHeaders, 1);
  s_server.begin();
}

void loop() { s_server.handleClient(); }

bool takeUploadRequest() {
  const bool r = s_uploadRequest;
  s_uploadRequest = false;
  return r;
}

bool takeSettingsChanged() {
  const bool r = s_settingsChanged;
  s_settingsChanged = false;
  return r;
}

}  // namespace SetupServer
