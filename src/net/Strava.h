#pragma once
// Strava API with the athlete's own API application (strava.com/settings/api).
// Tokens are per profile; the refresh token rotates and is saved every time.
#include <Arduino.h>

#include "Https.h"

namespace Strava {

// Builds the authorize URL the setup page sends the browser to. `state` comes
// back unchanged on the callback; the setup page uses a one-time random value.
String authorizeUrl(int profile, const String& redirectUri, const String& state);

// OAuth callback: trade the code for tokens and remember the athlete.
Https::Result exchangeCode(int profile, const String& code);

// Status for a file Strava took but refused while processing it ("Error
// processing file"): sending it again gets the same answer.
constexpr int kRejected = -101;

// Upload a FIT file and wait (up to ~60 s) for Strava to process it.
// A "duplicate of activity" answer counts as success.
Https::Result upload(int profile, const String& fitPath, const String& fileName, const String& name, String& activityId);

}  // namespace Strava
