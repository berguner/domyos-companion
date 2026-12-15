#pragma once
// Everything heard while scanning: the treadmill and heart rate straps.
// Adapted from cyd-virtual-shifter's DeviceRegistry.
#include <Arduino.h>
#include <NimBLEDevice.h>

#include "Config.h"

namespace Registry {

enum class Role : uint8_t { Other = 0, Treadmill, HeartRate };

struct Entry {
  uint8_t addr[6] = {0};
  uint8_t addrType = 0;
  char name[24] = {0};
  int8_t rssi = 0;
  uint32_t lastSeenMs = 0;
  Role role = Role::Other;
  // Its last advertisement accepted connections. A Garmin watch advertises the
  // heart rate service without it while its broadcast is off or another app
  // holds it; connecting then only times out.
  bool connectable = false;
};

constexpr size_t kMaxEntries = 16;
constexpr uint32_t kRecentMs = 15000;

void note(const NimBLEAdvertisedDevice* device);
size_t count();
bool get(size_t index, Entry& out);
bool seenRecently(const uint8_t addr[6], uint32_t withinMs, Entry& out);
// Most recently heard device with this role.
bool newest(Role role, uint32_t withinMs, Entry& out);
// Rows of one role, newest first, for the HR strap picker.
size_t list(Role role, Entry* out, size_t max);

// getVal() bytes are little-endian; the NimBLEAddress(uint8_t[6]) constructor
// expects them written-down order and reverses them. Go through ble_addr_t.
NimBLEAddress addressOf(const uint8_t val[6], uint8_t type);

}  // namespace Registry
