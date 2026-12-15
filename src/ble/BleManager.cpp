#include "BleManager.h"

#include <NimBLEDevice.h>

#include "HeartRate.h"
#include "Registry.h"
#include "domyos/Treadmill.h"

namespace {

portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
bool s_wantTreadmill = false;
BleAddr s_wantHrm;
volatile bool s_releaseAll = false;
volatile bool s_picker = false;
TaskHandle_t s_task = nullptr;

// The NimBLE stack (about 26 KB of heap) only runs while something needs it:
// an HTTPS request needs about 45 KB and does not fit next to it and Wi-Fi.
constexpr uint32_t kIdleOffMs = 5000;
volatile bool s_up = false;
uint32_t s_lastNeededMs = 0;

bool s_discovered = false;
BleAddr s_discoveredAddr;
char s_discoveredName[24] = {0};

// The controller reports each device once per scan, so a scan that runs on
// and on stops hearing a device that went quiet and came back (the treadmill
// re-advertising after a dropped link, a watch whose broadcast was switched
// on). Scans run in slices instead; manage() starts the next one within a
// second, and every device is heard again, well inside Registry::kRecentMs.
constexpr uint32_t kScanSliceMs = 5000;

class ScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override { Registry::note(d); }
};
ScanCallbacks s_scanCallbacks;

void scan(bool on) {
  NimBLEScan* s = NimBLEDevice::getScan();
  if (on && !s->isScanning()) {
    s->start(kScanSliceMs, false, true);
  } else if (!on && s->isScanning()) {
    s->stop();
  }
}

// Connecting while scanning is unreliable; pause the scan around it.
template <typename F>
bool withScanPaused(F fn) {
  const bool was = NimBLEDevice::getScan()->isScanning();
  scan(false);
  const bool ok = fn();
  if (was) scan(true);
  return ok;
}

void stackUp() {
  NimBLEDevice::init("DomyosCompanion");
  NimBLEScan* s = NimBLEDevice::getScan();
  s->setScanCallbacks(&s_scanCallbacks, false);
  s->setActiveScan(true);
  s->setInterval(100);
  s->setWindow(60);
  s_up = true;
  Serial.printf("[ble] on, heap free %u\n", (unsigned)ESP.getFreeHeap());
}

void stackDown() {
  if (!s_up) return;
  scan(false);
  Treadmill::release();
  HeartRate::release();
  NimBLEDevice::deinit(true);
  s_up = false;
  Serial.printf("[ble] off, heap free %u\n", (unsigned)ESP.getFreeHeap());
}

void manage() {
  bool wantT;
  BleAddr hrm;
  portENTER_CRITICAL(&s_lock);
  wantT = s_wantTreadmill;
  hrm = s_wantHrm;
  portEXIT_CRITICAL(&s_lock);

  if (s_releaseAll) {
    s_releaseAll = false;
    stackDown();
    return;
  }

  if (!wantT && !hrm.set && !s_picker) {
    if (s_up && millis() - s_lastNeededMs > kIdleOffMs) stackDown();
    if (!s_up) return;
  } else {
    s_lastNeededMs = millis();
    if (!s_up) stackUp();
  }

  if (!wantT && Treadmill::connected()) Treadmill::disconnect();
  if (!hrm.set && HeartRate::connected()) HeartRate::disconnect();

  if (wantT && !Treadmill::connected()) {
    const GlobalSettings g = Settings::global();
    Registry::Entry e;
    bool found = false;
    if (g.treadmill.set) {
      found = Registry::seenRecently(g.treadmill.val, Registry::kRecentMs, e);
    } else {
      found = Registry::newest(Registry::Role::Treadmill, Registry::kRecentMs, e);
    }
    if (found && e.connectable) {
      const bool ok = withScanPaused([&] { return Treadmill::connect(Registry::addressOf(e.addr, e.addrType)); });
      if (ok && !g.treadmill.set) {
        portENTER_CRITICAL(&s_lock);
        memcpy(s_discoveredAddr.val, e.addr, 6);
        s_discoveredAddr.type = e.addrType;
        s_discoveredAddr.set = true;
        strlcpy(s_discoveredName, e.name, sizeof(s_discoveredName));
        s_discovered = true;
        portEXIT_CRITICAL(&s_lock);
      }
    }
  }

  if (hrm.set && !HeartRate::connected()) {
    Registry::Entry e;
    // Each try blocks this task (and the treadmill's polling) for up to the
    // connect timeout, so only try what accepts connections.
    if (Registry::seenRecently(hrm.val, Registry::kRecentMs, e) && e.connectable) {
      withScanPaused([&] { return HeartRate::connect(Registry::addressOf(e.addr, e.addrType)); });
    }
  }

  const bool missing = (wantT && !Treadmill::connected()) || (hrm.set && !HeartRate::connected());
  scan(missing || s_picker);
}

void bleTask(void*) {
  uint32_t lastManage = 0;
  for (;;) {
    if (s_up) Treadmill::service();
    if (millis() - lastManage > 1000 || s_releaseAll) {
      lastManage = millis();
      manage();
    }
    delay(10);
  }
}

}  // namespace

namespace BleManager {

void begin() {
  xTaskCreatePinnedToCore(bleTask, "ble", 6144, nullptr, 2, &s_task, 1);
}

void want(bool treadmill, const BleAddr& hrm) {
  portENTER_CRITICAL(&s_lock);
  s_wantTreadmill = treadmill;
  s_wantHrm = hrm;
  portEXIT_CRITICAL(&s_lock);
}

void releaseAll() {
  want(false, BleAddr());
  s_releaseAll = true;
}

void setPickerScan(bool on) { s_picker = on; }

uint32_t stackLeft() { return s_task ? uxTaskGetStackHighWaterMark(s_task) : 0; }

bool stackOff() { return !s_up; }

bool takeDiscoveredTreadmill(BleAddr& out, char* name, size_t nameLen) {
  portENTER_CRITICAL(&s_lock);
  const bool any = s_discovered;
  if (any) {
    out = s_discoveredAddr;
    strlcpy(name, s_discoveredName, nameLen);
    s_discovered = false;
  }
  portEXIT_CRITICAL(&s_lock);
  return any;
}

}  // namespace BleManager
