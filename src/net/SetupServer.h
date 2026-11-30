#pragma once
// The setup web page at http://domyos.local (or the access point's
// 192.168.4.1): Wi-Fi, profiles, intervals.icu keys, Strava connection and the
// recordings on flash.
#include <Arduino.h>

namespace SetupServer {

void begin();
void loop();

// Set by the page; the app polls and clears them.
bool takeUploadRequest();
bool takeSettingsChanged();

}  // namespace SetupServer
