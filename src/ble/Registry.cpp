#include "Registry.h"

#include "DomyosProtocol.h"

namespace {

Registry::Entry s_entries[Registry::kMaxEntries];
size_t s_count = 0;
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

bool startsWith(const std::string& s, const char* prefix, bool ignoreCase) {
  const size_t n = strlen(prefix);
  if (s.size() < n) return false;
  for (size_t i = 0; i < n; i++) {
    char a = s[i], b = prefix[i];
    if (ignoreCase) {
      a = (char)toupper((unsigned char)a);
      b = (char)toupper((unsigned char)b);
    }
    if (a != b) return false;
  }
  return true;
}

// Same rule as QZ's bluetooth.cpp: a "Domyos..." name that is not one of the
// bikes/rowers and does not advertise FTMS (those use the generic driver).
Registry::Role classify(const NimBLEAdvertisedDevice* d, const std::string& name) {
  if (startsWith(name, Domyos::kNamePrefix, false) && !startsWith(name, "DomyosBr", false) &&
      !startsWith(name, "DOMYOS-BIKE", true) && !startsWith(name, "DOMYOS-BIKING", true) &&
      !startsWith(name, "DOMYOS-ROW", true) && !d->isAdvertisingService(NimBLEUUID(UUID_SVC_FTMS))) {
    return Registry::Role::Treadmill;
  }
  if (d->isAdvertisingService(NimBLEUUID(UUID_SVC_HEART_RATE))) return Registry::Role::HeartRate;
  return Registry::Role::Other;
}

}  // namespace

namespace Registry {

void note(const NimBLEAdvertisedDevice* device) {
  const std::string name = device->getName();
  const Role role = classify(device, name);
  if (role == Role::Other) return;  // nothing else is any use here

  Entry c;
  memcpy(c.addr, device->getAddress().getVal(), 6);
  c.addrType = device->getAddress().getType();
  c.rssi = device->getRSSI();
  c.lastSeenMs = millis();
  c.role = role;
  c.connectable = device->isConnectable();
  snprintf(c.name, sizeof(c.name), "%s", name.empty() ? device->getAddress().toString().c_str() : name.c_str());

  portENTER_CRITICAL(&s_lock);
  for (size_t i = 0; i < s_count; i++) {
    if (memcmp(s_entries[i].addr, c.addr, 6) == 0) {
      s_entries[i].rssi = c.rssi;
      s_entries[i].lastSeenMs = c.lastSeenMs;
      s_entries[i].role = role;
      s_entries[i].connectable = c.connectable;
      if (!name.empty()) memcpy(s_entries[i].name, c.name, sizeof(c.name));
      portEXIT_CRITICAL(&s_lock);
      return;
    }
  }
  if (s_count < kMaxEntries) {
    s_entries[s_count++] = c;
  } else {
    size_t victim = 0;
    uint32_t oldest = 0;
    for (size_t i = 0; i < s_count; i++) {
      const uint32_t age = c.lastSeenMs - s_entries[i].lastSeenMs;
      if (age >= oldest) {
        oldest = age;
        victim = i;
      }
    }
    s_entries[victim] = c;
  }
  portEXIT_CRITICAL(&s_lock);
}

size_t count() {
  portENTER_CRITICAL(&s_lock);
  const size_t n = s_count;
  portEXIT_CRITICAL(&s_lock);
  return n;
}

bool get(size_t index, Entry& out) {
  portENTER_CRITICAL(&s_lock);
  const bool ok = index < s_count;
  if (ok) out = s_entries[index];
  portEXIT_CRITICAL(&s_lock);
  return ok;
}

bool seenRecently(const uint8_t addr[6], uint32_t withinMs, Entry& out) {
  bool found = false;
  portENTER_CRITICAL(&s_lock);
  for (size_t i = 0; i < s_count; i++) {
    if (memcmp(s_entries[i].addr, addr, 6) == 0 && elapsedSince(s_entries[i].lastSeenMs) < withinMs) {
      out = s_entries[i];
      found = true;
      break;
    }
  }
  portEXIT_CRITICAL(&s_lock);
  return found;
}

bool newest(Role role, uint32_t withinMs, Entry& out) {
  bool found = false;
  uint32_t bestAge = UINT32_MAX;
  portENTER_CRITICAL(&s_lock);
  for (size_t i = 0; i < s_count; i++) {
    const uint32_t age = elapsedSince(s_entries[i].lastSeenMs);
    if (s_entries[i].role == role && age < withinMs && age < bestAge) {
      bestAge = age;
      out = s_entries[i];
      found = true;
    }
  }
  portEXIT_CRITICAL(&s_lock);
  return found;
}

size_t list(Role role, Entry* out, size_t max) {
  size_t n = 0;
  portENTER_CRITICAL(&s_lock);
  for (size_t i = 0; i < s_count && n < max; i++) {
    if (s_entries[i].role == role) out[n++] = s_entries[i];
  }
  portEXIT_CRITICAL(&s_lock);
  // newest first
  for (size_t i = 1; i < n; i++) {
    for (size_t j = i; j > 0 && out[j].lastSeenMs > out[j - 1].lastSeenMs; j--) {
      Entry t = out[j];
      out[j] = out[j - 1];
      out[j - 1] = t;
    }
  }
  return n;
}

NimBLEAddress addressOf(const uint8_t val[6], uint8_t type) {
  ble_addr_t raw;
  raw.type = type;
  memcpy(raw.val, val, sizeof(raw.val));
  return NimBLEAddress(raw);
}

}  // namespace Registry
