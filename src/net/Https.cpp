#include "Https.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFiClientSecure.h>
#include <base64.h>

#include "Config.h"
#include "RootCerts.h"

namespace {

constexpr uint16_t kTimeoutMs = 20000;

// One TLS session at a time: a handshake needs ~45 KB and there is no PSRAM.
// The setup page's handlers (main loop) and the job task both make requests.
SemaphoreHandle_t s_tls = nullptr;
struct TlsGuard {
  TlsGuard() { xSemaphoreTakeRecursive(s_tls, portMAX_DELAY); }
  ~TlsGuard() { xSemaphoreGiveRecursive(s_tls); }
};

// prefix + file + suffix, read by HTTPClient as one body.
class MultipartStream : public Stream {
 public:
  MultipartStream(const String& prefix, File& file, const String& suffix)
      : m_prefix(prefix), m_file(file), m_suffix(suffix), m_fileSize(file.size()) {}

  size_t size() const { return m_prefix.length() + m_fileSize + m_suffix.length(); }
  size_t sent() const { return m_pos; }  // bytes handed to HTTPClient so far
  int available() override { return (int)(size() - m_pos); }
  int read() override {
    uint8_t c;
    return readBytes(reinterpret_cast<char*>(&c), 1) == 1 ? c : -1;
  }
  int peek() override { return -1; }
  size_t write(uint8_t) override { return 0; }

  size_t readBytes(char* buf, size_t len) override {
    size_t n = 0;
    while (n < len && m_pos < size()) {
      const size_t pre = m_prefix.length();
      if (m_pos < pre) {
        const size_t take = min(len - n, pre - m_pos);
        memcpy(buf + n, m_prefix.c_str() + m_pos, take);
        n += take;
        m_pos += take;
      } else if (m_pos < pre + m_fileSize) {
        const size_t take = min(len - n, pre + m_fileSize - m_pos);
        const size_t got = m_file.read(reinterpret_cast<uint8_t*>(buf + n), take);
        if (got == 0) break;
        n += got;
        m_pos += got;
      } else {
        const size_t off = m_pos - pre - m_fileSize;
        const size_t take = min(len - n, m_suffix.length() - off);
        memcpy(buf + n, m_suffix.c_str() + off, take);
        n += take;
        m_pos += take;
      }
    }
    return n;
  }

 private:
  const String& m_prefix;
  File& m_file;
  const String& m_suffix;
  size_t m_fileSize;
  size_t m_pos = 0;
};

void setup(WiFiClientSecure& client, HTTPClient& http) {
  client.setCACertBundle(kRootCertBundle);
  client.setTimeout(kTimeoutMs / 1000);
  http.setTimeout(kTimeoutMs);
  http.setConnectTimeout(kTimeoutMs);
  http.setUserAgent(kUserAgent);
  http.setReuse(false);
}

void finish(HTTPClient& http, Https::Result& r, int code) {
  r.status = code;
  if (code < 0) {
    r.error = HTTPClient::errorToString(code);
    return;
  }
  if (r.body.isEmpty()) {
    // getString() has read it all already, so the cap saves nothing at the
    // peak. It is generous: Strava's token response carries the athlete's
    // whole profile (bio, city, photo URLs) and must parse.
    r.body = http.getString();
    if (r.body.length() > 8192) r.body = r.body.substring(0, 8192);
  }
  if (!r.ok()) r.error = "HTTP " + String(code) + ": " + r.body.substring(0, 160);
}

}  // namespace

namespace Https {

void begin() {
  if (s_tls == nullptr) s_tls = xSemaphoreCreateRecursiveMutex();
}

String urlEncode(const String& s) {
  static const char* hex = "0123456789ABCDEF";
  String out;
  out.reserve(s.length() * 3);
  for (size_t i = 0; i < s.length(); i++) {
    const uint8_t c = (uint8_t)s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

String basicAuth(const String& user, const String& password) {
  return "Basic " + base64::encode(user + ":" + password);
}

Result getJson(const String& url, const String& auth, JsonDocument& doc, const JsonDocument* filter) {
  TlsGuard guard;
  Result r;
  WiFiClientSecure client;
  HTTPClient http;
  setup(client, http);
  http.useHTTP10(true);  // no chunked encoding, so the stream is plain JSON
  if (!http.begin(client, url)) {
    r.error = "bad URL";
    return r;
  }
  if (auth.length()) http.addHeader("Authorization", auth);
  http.addHeader("Accept", "application/json");
  const int code = http.GET();
  if (code >= 200 && code < 300) {
    DeserializationError err = filter ? deserializeJson(doc, http.getStream(), DeserializationOption::Filter(*filter))
                                      : deserializeJson(doc, http.getStream());
    r.status = code;
    if (err) {
      r.status = -100;
      r.error = String("JSON: ") + err.c_str();
    }
  } else {
    finish(http, r, code);
  }
  http.end();
  return r;
}

Result postForm(const String& url, const String& body) {
  TlsGuard guard;
  Result r;
  WiFiClientSecure client;
  HTTPClient http;
  setup(client, http);
  if (!http.begin(client, url)) {
    r.error = "bad URL";
    return r;
  }
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  const int code = http.POST(body);
  finish(http, r, code);
  http.end();
  return r;
}

Result postMultipart(const String& url, const String& auth, const Field* fields, size_t count,
                     const char* fileField, const String& fileName, const String& filePath) {
  TlsGuard guard;
  Result r;
  // Opened here, right before the request. A handle the caller opened before
  // a Strava token refresh came back unusable (seek failed with EBADF), so
  // only the form header went out and the upload timed out.
  File file = LittleFS.open(filePath, FILE_READ);
  if (!file) {
    r.status = -100;
    r.error = "cannot open " + filePath;
    return r;
  }
  const String boundary = "----domyoscompanion" + String((uint32_t)esp_random(), HEX);
  String prefix;
  for (size_t i = 0; i < count; i++) {
    prefix += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + fields[i].name + "\"\r\n\r\n" +
              fields[i].value + "\r\n";
  }
  prefix += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + fileField + "\"; filename=\"" +
            fileName + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
  const String suffix = "\r\n--" + boundary + "--\r\n";

  MultipartStream body(prefix, file, suffix);
  const uint32_t blockAtStart = ESP.getMaxAllocHeap();

  WiFiClientSecure client;
  HTTPClient http;
  setup(client, http);
  if (!http.begin(client, url)) {
    r.error = "bad URL";
    return r;
  }
  if (auth.length()) http.addHeader("Authorization", auth);
  http.addHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
  const uint32_t start = millis();
  const int code = http.sendRequest("POST", &body, body.size());
  finish(http, r, code);
  if (code < 0) {
    // Where it broke tells a stalled network (late, after a 20 s timeout)
    // from a dropped or refused connection.
    char where[96];
    snprintf(where, sizeof(where), " after %u of %u bytes, %.1f s (largest block at start %u)",
             (unsigned)body.sent(), (unsigned)body.size(), (millis() - start) / 1000.0f, (unsigned)blockAtStart);
    r.error += where;
  }
  http.end();
  return r;
}

}  // namespace Https
