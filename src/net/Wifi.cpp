#include "Wifi.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <time.h>

#include "Config.h"
#include "store/Settings.h"

namespace {
Net::Mode s_mode = Net::Mode::Off;
DNSServer s_dns;
bool s_dnsUp = false;
bool s_mdnsUp = false;

void startMdns() {
  if (s_mdnsUp) MDNS.end();
  s_mdnsUp = MDNS.begin(kHostname);
  if (s_mdnsUp) {
    MDNS.addService("http", "tcp", 80);
  }
}
}  // namespace

namespace Net {

bool connectStation() {
  const GlobalSettings g = Settings::global();
  if (!g.wifiSsid[0]) return false;
  if (s_dnsUp) {
    s_dns.stop();
    s_dnsUp = false;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(kWifiTxPower);
  WiFi.setHostname(kHostname);
  WiFi.begin(g.wifiSsid, g.wifiPass);
  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && elapsedSince(start) < kWifiConnectTimeoutMs) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("[wifi] could not join %s\n", g.wifiSsid);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    s_mode = Mode::Off;
    return false;
  }
  s_mode = Mode::Station;
  startMdns();
  Serial.printf("[wifi] %s, http://%s.local/\n", WiFi.localIP().toString().c_str(), kHostname);
  return true;
}

void startAccessPoint() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(kApName);
  WiFi.setTxPower(kWifiTxPower);
  delay(100);
  s_dns.setErrorReplyCode(DNSReplyCode::NoError);
  s_dnsUp = s_dns.start(53, "*", WiFi.softAPIP());
  s_mode = Mode::AccessPoint;
  startMdns();
  Serial.printf("[wifi] access point %s at %s\n", kApName, WiFi.softAPIP().toString().c_str());
}

void off() {
  if (s_dnsUp) {
    s_dns.stop();
    s_dnsUp = false;
  }
  if (s_mdnsUp) {
    MDNS.end();
    s_mdnsUp = false;
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  s_mode = Mode::Off;
}

Mode mode() { return s_mode; }

bool online() { return s_mode == Mode::Station && WiFi.status() == WL_CONNECTED; }

String address() {
  if (s_mode == Mode::AccessPoint) return WiFi.softAPIP().toString();
  if (online()) return WiFi.localIP().toString();
  return "";
}

bool timeValid() { return time(nullptr) > (time_t)kFirstValidUnix; }

void applyTimeZone() {
  const GlobalSettings g = Settings::global();
  setenv("TZ", g.tz[0] ? g.tz : kDefaultTz, 1);
  tzset();
}

bool syncTime() {
  const GlobalSettings g = Settings::global();
  configTzTime(g.tz[0] ? g.tz : kDefaultTz, "pool.ntp.org", "time.google.com", "time.cloudflare.com");
  const uint32_t start = millis();
  while (!timeValid() && elapsedSince(start) < kNtpTimeoutMs) delay(100);
  if (timeValid()) {
    char buf[32];
    const time_t now = time(nullptr);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", localtime(&now));
    Serial.printf("[time] %s\n", buf);
  }
  return timeValid();
}

String today() {
  const time_t now = time(nullptr);
  struct tm local;
  localtime_r(&now, &local);
  char buf[16];
  strftime(buf, sizeof(buf), "%Y-%m-%d", &local);
  return buf;
}

int32_t utcOffsetSeconds() {
  const time_t now = time(nullptr);
  struct tm local, utc;
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);
  // Seconds between the two broken-down times, as if both were UTC.
  local.tm_isdst = 0;
  utc.tm_isdst = 0;
  return (int32_t)(mktime(&local) - mktime(&utc));
}

void loop() {
  if (s_dnsUp) s_dns.processNextRequest();
}

}  // namespace Net
