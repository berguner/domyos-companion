#include "HeartRate.h"

#include "BleLink.h"
#include "Config.h"
#include "record/DebugLog.h"
#include "Telemetry.h"

namespace {

NimBLEClient* s_client = nullptr;
DisconnectGate s_gate;
volatile bool s_linkUp = false;

// Heart Rate Measurement: flags u8; bit 0 = value is u16 rather than u8.
void onMeasurement(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  if (len < 2) return;
  uint16_t bpm = data[1];
  if ((data[0] & 0x01) && len >= 3) bpm = (uint16_t)(data[1] | (data[2] << 8));
  Tele::onHeartRate(bpm > 255 ? 255 : (uint8_t)bpm);
}

class Callbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*, int reason) override {
    Dbg::printf("[hr] disconnected, reason %d\n", reason);
    s_linkUp = false;
    Tele::setHrConnected(false);
    s_gate.signal();
  }
};
Callbacks s_callbacks;

void hangUp() {
  if (s_client == nullptr || !s_client->isConnected()) return;
  s_gate.arm();
  s_client->disconnect();
  s_gate.wait();
}

}  // namespace

namespace HeartRate {

bool connected() { return s_linkUp && s_client != nullptr && s_client->isConnected(); }

bool connect(const NimBLEAddress& addr) {
  if (s_client == nullptr) {
    s_client = NimBLEDevice::createClient();
    s_client->setClientCallbacks(&s_callbacks, false);
    s_client->setConnectTimeout(8000);
  }
  Dbg::printf("[hr] connecting to %s\n", addr.toString().c_str());
  if (!s_client->connect(addr)) {
    Dbg::printf("[hr] connect failed\n");
    return false;
  }
  NimBLERemoteService* svc = s_client->getService(NimBLEUUID(UUID_SVC_HEART_RATE));
  NimBLERemoteCharacteristic* chr = svc ? svc->getCharacteristic(NimBLEUUID(UUID_CHR_HR_MEASUREMENT)) : nullptr;
  if (chr == nullptr || !chr->canNotify() || !chr->subscribe(true, onMeasurement)) {
    Dbg::printf("[hr] no heart rate measurement\n");
    hangUp();
    return false;
  }
  s_linkUp = true;
  Tele::setHrConnected(true);
  Dbg::printf("[hr] ready\n");
  return true;
}

void disconnect() {
  hangUp();
  s_linkUp = false;
  Tele::setHrConnected(false);
}

void release() {
  disconnect();
  if (s_client != nullptr) {
    NimBLEDevice::deleteClient(s_client);
    s_client = nullptr;
  }
}

}  // namespace HeartRate
