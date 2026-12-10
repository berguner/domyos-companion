#pragma once
#include <Arduino.h>

namespace Net {

enum class Mode { Off, Station, AccessPoint };

// Station mode with the saved network. False if none is saved or it timed out.
bool connectStation();
// Setup access point "DomyosCompanion" with a captive portal.
void startAccessPoint();
void off();

Mode mode();
bool online();  // station and connected
String address();  // IP to show on screen

// NTP + time zone. Needed for "today" and the FIT timestamps.
bool syncTime();
// The saved time zone, at once (no restart needed).
void applyTimeZone();
bool timeValid();
// Local calendar date, "YYYY-MM-DD".
String today();
int32_t utcOffsetSeconds();

void loop();  // captive portal DNS

}  // namespace Net
