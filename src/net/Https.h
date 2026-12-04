#pragma once
// Small HTTPS helpers over WiFiClientSecure, verified against the root bundle in RootCerts.h.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>

namespace Https {

// Creates the lock that keeps to one TLS session at a time. Call once at boot.
void begin();

struct Result {
  int status = 0;    // HTTP status, or a negative HTTPClient error
  String body;       // response (bounded)
  String error;      // human readable, for the screen and the web page
  bool ok() const { return status >= 200 && status < 300; }
};

struct Field {
  const char* name;
  String value;
};

// GET and parse JSON straight from the stream (with an optional filter).
Result getJson(const String& url, const String& authHeader, JsonDocument& doc,
               const JsonDocument* filter = nullptr);

// application/x-www-form-urlencoded POST.
Result postForm(const String& url, const String& body);

// multipart/form-data POST with text fields and one file, streamed from flash.
Result postMultipart(const String& url, const String& authHeader, const Field* fields, size_t fieldCount,
                     const char* fileField, const String& fileName, const String& filePath);

String urlEncode(const String& s);
String basicAuth(const String& user, const String& password);

}  // namespace Https
