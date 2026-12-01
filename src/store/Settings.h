#pragma once
// Persistent settings in NVS: one "global" namespace plus one per profile.
#include <Arduino.h>

#include "Config.h"
#include "Workout.h"
#include "Zwo.h"

struct BleAddr {
  uint8_t val[6] = {0};
  uint8_t type = 0;
  bool set = false;

  bool matches(const uint8_t other[6]) const { return set && memcmp(val, other, 6) == 0; }
};

struct Profile {
  char name[24] = {0};
  float weightKg = 70.0f;
  float freeRunKmh = kFreeRunStartKmh;
  Plan::ZwoPaces zwo;  // race paces for .zwo workouts from the SD card

  BleAddr hrm;
  char hrmName[24] = {0};

  char icuAthlete[16] = {0};  // e.g. i123456
  char icuKey[48] = {0};

  char stravaClientId[16] = {0};
  char stravaSecret[48] = {0};
  char stravaRefresh[64] = {0};
  char stravaAccess[64] = {0};
  uint32_t stravaExpires = 0;  // unix
  char stravaAthlete[48] = {0};  // display name of the connected account

  bool uploadStrava = true;
  bool uploadIcu = true;

  Plan::Zones zones;  // cached from intervals.icu sport settings

  bool hasIcu() const { return icuAthlete[0] && icuKey[0]; }
  bool hasStravaApp() const { return stravaClientId[0] && stravaSecret[0]; }
  bool stravaConnected() const { return stravaRefresh[0] != 0; }
};

struct GlobalSettings {
  char wifiSsid[33] = {0};
  char wifiPass[65] = {0};
  char tz[48] = {0};
  BleAddr treadmill;
  char treadmillName[24] = {0};
  uint8_t profileCount = kDefaultProfiles;
  // Writes every treadmill BLE frame of a run to the microSD card.
  bool debugLog = false;
};

namespace Settings {

void begin();

// Copies; the caller edits and hands back to save*().
GlobalSettings global();
Profile profile(int index);
int profileCount();

void saveGlobal(const GlobalSettings& g);
void saveProfile(int index, const Profile& p);

// Just the rotating Strava tokens (after every refresh).
void saveStravaTokens(int index, const char* access, const char* refresh, uint32_t expires);
void saveZones(int index, const Plan::Zones& zones);

void factoryReset();

}  // namespace Settings
