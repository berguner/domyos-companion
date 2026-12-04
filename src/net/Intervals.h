#pragma once
// intervals.icu API with a personal API key (Settings > Developer settings):
// Basic auth, user "API_KEY", password = the key.
#include <Arduino.h>

#include "Https.h"
#include "Workout.h"
#include "store/Settings.h"

namespace Intervals {

// Today's planned runs (category WORKOUT, type Run/VirtualRun), resolved so
// every step carries an absolute pace.
Https::Result fetchDay(const Profile& p, const String& date, Plan::Workout* out, size_t max, size_t& count);

// Run pace zones, threshold pace and HR zones.
Https::Result fetchZones(const Profile& p, Plan::Zones& out);

// Upload a FIT file. Pairs with the planned workout when eventId != 0.
Https::Result upload(const Profile& p, const String& fitPath, const String& fileName, const String& name, uint32_t eventId,
                     String& activityId);

}  // namespace Intervals
