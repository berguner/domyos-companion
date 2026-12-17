#include "Treadmill.h"

#include "Config.h"
#include "ble/Telemetry.h"
#include "ble/BleLink.h"
#include "record/DebugLog.h"

namespace {

NimBLEClient* s_client = nullptr;
// Cleared by onDisconnect on the NimBLE host task; read it once per write.
NimBLERemoteCharacteristic* volatile s_write = nullptr;
DisconnectGate s_gate;
volatile bool s_linkUp = false;

Domyos::StatusAssembler s_assembler;
volatile bool s_replyPending = false;
volatile uint32_t s_incompleteSinceMs = 0;
volatile uint32_t s_statusMs = 0;  // last whole status frame (or the connect)

// Requests, latest wins. Guarded by s_lock.
portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
bool s_wantStart = false;
bool s_wantStop = false;
bool s_wantSpeed = false;
float s_reqKmh = 0;
float s_reqIncline = 0;
Domyos::DisplayValues s_display;

uint32_t s_lastPollMs = 0;
int s_pollCount = 0;
float s_lastKmh = 0;      // last speed the belt reported while moving (QZ lastSpeed)
float s_lastIncline = 0;

void onNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  Dbg::frame('<', data, len);
  if (Domyos::isReply(len)) s_replyPending = false;
  Domyos::Status st;
  const bool wasIncomplete = s_assembler.incomplete();
  if (s_assembler.feed(data, len, st)) {
    s_statusMs = millis();
    Tele::onStatus(st.speedKmh, st.inclinePct);
    if (st.speedKmh > 0) {
      s_lastKmh = st.speedKmh;
      s_lastIncline = st.inclinePct;
    }
    if (st.button != 0) Tele::pushButton(st.button);
  }
  if (s_assembler.incomplete() && !wasIncomplete) s_incompleteSinceMs = millis();
}

class Callbacks : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient*, int reason) override {
    Dbg::printf("[tread] disconnected, reason %d\n", reason);
    s_linkUp = false;
    s_write = nullptr;
    Tele::setTreadmillConnected(false);
    s_gate.signal();
  }
};
Callbacks s_callbacks;

// One BLE write. Frames longer than 20 bytes are sent by the caller as two.
bool send(const uint8_t* data, size_t len, bool waitForReply) {
  NimBLERemoteCharacteristic* const write = s_write;
  if (!s_linkUp || write == nullptr) return false;
  s_replyPending = waitForReply;
  Dbg::frame('>', data, len);
  if (!write->writeValue(data, len, true)) {
    s_replyPending = false;
    Dbg::printf("[tread] write failed\n");
    return false;
  }
  if (waitForReply) {
    const uint32_t start = millis();
    while (s_replyPending && elapsedSince(start) < kReplyTimeoutMs) delay(5);
    s_replyPending = false;
  }
  return true;
}

// 20 bytes, then the tail; QZ waits for the answer after the tail only.
bool sendSplit(const uint8_t* frame, size_t len) {
  if (!send(frame, Domyos::kChunk, false)) return false;
  return send(frame + Domyos::kChunk, len - Domyos::kChunk, true);
}

bool sendSpeedIncline(float kmh, float incline) {
  uint8_t f[Domyos::kSpeedInclineLen];
  Domyos::buildSpeedIncline(kmh, incline, f);
  Dbg::printf("[tread] speed %.1f incline %.1f\n", kmh, incline);
  return sendSplit(f, sizeof(f));
}

// QZ btinit(): the init frames, then for startTape the start sequence.
// "Sync Start (old behaviour)" is off.
void btinit(bool startTape, float kmh, float incline) {
  send(Domyos::kInit1, sizeof(Domyos::kInit1), true);
  send(Domyos::kInit2, sizeof(Domyos::kInit2), true);
  send(Domyos::kInitStart, sizeof(Domyos::kInitStart), true);
  send(Domyos::kInitStart2, sizeof(Domyos::kInitStart2), true);
  send(Domyos::kInitStart3, sizeof(Domyos::kInitStart3), true);
  send(Domyos::kInitStart4, sizeof(Domyos::kInitStart4), true);
  send(Domyos::kInitStart5, sizeof(Domyos::kInitStart5), true);
  if (!startTape) return;
  sendSpeedIncline(kmh, incline);
  send(Domyos::kStart8, sizeof(Domyos::kStart8), false);
  send(Domyos::kStart9, sizeof(Domyos::kStart9), true);
  send(Domyos::kStart10, sizeof(Domyos::kStart10), false);
  send(Domyos::kStart11, sizeof(Domyos::kStart11), true);
  send(Domyos::kStart12, sizeof(Domyos::kStart12), false);
  send(Domyos::kStart13, sizeof(Domyos::kStart13), true);
  sendSpeedIncline(kmh, incline);
}

void hangUp() {
  if (s_client == nullptr || !s_client->isConnected()) return;
  s_gate.arm();
  s_client->disconnect();
  s_gate.wait();
}

}  // namespace

namespace Treadmill {

void requestStart(float kmh, float incline) {
  if (kmh < 0.5f) kmh = 0.5f;
  portENTER_CRITICAL(&s_lock);
  s_wantStart = true;
  s_wantStop = false;
  s_wantSpeed = false;
  s_reqKmh = kmh;
  s_reqIncline = incline;
  portEXIT_CRITICAL(&s_lock);
}

void requestStop() {
  portENTER_CRITICAL(&s_lock);
  s_wantStop = true;
  s_wantStart = false;
  s_wantSpeed = false;
  portEXIT_CRITICAL(&s_lock);
}

void requestSpeedIncline(float kmh, float incline) {
  if (kmh > kMaxSpeedKmh) kmh = kMaxSpeedKmh;
  if (incline > kMaxInclinePct) incline = kMaxInclinePct;
  if (incline < 0) incline = 0;
  portENTER_CRITICAL(&s_lock);
  s_wantSpeed = true;
  s_reqKmh = kmh;
  s_reqIncline = incline;
  portEXIT_CRITICAL(&s_lock);
}

void setDisplay(const Domyos::DisplayValues& v) {
  portENTER_CRITICAL(&s_lock);
  s_display = v;
  portEXIT_CRITICAL(&s_lock);
}

bool connected() { return s_linkUp && s_client != nullptr && s_client->isConnected(); }

bool connect(const NimBLEAddress& addr) {
  if (s_client == nullptr) {
    s_client = NimBLEDevice::createClient();
    s_client->setClientCallbacks(&s_callbacks, false);
    s_client->setConnectTimeout(8000);
  }
  Dbg::printf("[tread] connecting to %s\n", addr.toString().c_str());
  if (!s_client->connect(addr)) {
    Dbg::printf("[tread] connect failed\n");
    return false;
  }
  NimBLERemoteService* svc = s_client->getService(NimBLEUUID(Domyos::kServiceUuid));
  NimBLERemoteCharacteristic* notify =
      svc ? svc->getCharacteristic(NimBLEUUID(Domyos::kNotifyUuid)) : nullptr;
  NimBLERemoteCharacteristic* write = svc ? svc->getCharacteristic(NimBLEUUID(Domyos::kWriteUuid)) : nullptr;
  // Before subscribing: notifications start with it, on the NimBLE host task,
  // and must not meet an assembler being reset.
  s_assembler = Domyos::StatusAssembler();
  s_replyPending = false;
  s_statusMs = millis();
  if (notify == nullptr || write == nullptr || !notify->subscribe(true, onNotify)) {
    Dbg::printf("[tread] not a Domyos treadmill (service/characteristics missing)\n");
    hangUp();
    return false;
  }
  s_write = write;
  s_linkUp = true;
  s_pollCount = 0;
  s_lastPollMs = millis();

  // A start or speed asked for before the drop is stale now. A stop is not:
  // finishing a run while the link was down leaves the belt running.
  portENTER_CRITICAL(&s_lock);
  s_wantStart = s_wantSpeed = false;
  portEXIT_CRITICAL(&s_lock);

  btinit(false, 0, 0);
  Tele::setTreadmillConnected(true);
  Dbg::printf("[tread] ready\n");
  return true;
}

void disconnect() {
  hangUp();
  s_linkUp = false;
  Tele::setTreadmillConnected(false);
}

void release() {
  disconnect();
  if (s_client != nullptr) {
    NimBLEDevice::deleteClient(s_client);
    s_client = nullptr;
  }
  // Nothing carries over to the next time the radio comes on.
  portENTER_CRITICAL(&s_lock);
  s_wantStart = s_wantStop = s_wantSpeed = false;
  portEXIT_CRITICAL(&s_lock);
}

void service() {
  if (!connected()) return;
  const uint32_t now = millis();
  if (elapsedSince(s_lastPollMs) < kPollMs) return;
  s_lastPollMs = now;

  // Every poll is answered with a status frame: at most 1.3 s apart in a
  // 30-minute log, start sequence included. A link that stays up after they
  // stop leaves the run counting a belt it can't see: drop it, so the run
  // pauses and reconnects as for any other drop.
  if (elapsedSince(s_statusMs) > kStatusSilenceMs) {
    Dbg::printf("[tread] no status for %u ms: dropping the link\n", (unsigned)elapsedSince(s_statusMs));
    disconnect();
    return;
  }

  // While a split status frame is half-received, nothing is written (QZ).
  // QZ waits forever; a tail that never comes must not freeze the link.
  if (s_assembler.incomplete() && elapsedSince(s_incompleteSinceMs) < kIncompleteTimeoutMs) return;

  // Five no-ops, then the console display: about every 1.2 s at 200 ms.
  if (s_pollCount++ >= (int)(1000 / kPollMs)) {
    s_pollCount = 0;
    Domyos::DisplayValues v;
    portENTER_CRITICAL(&s_lock);
    v = s_display;
    portEXIT_CRITICAL(&s_lock);
    uint8_t f[Domyos::kDisplayLen];
    Domyos::buildDisplay(v, f);
    sendSplit(f, sizeof(f));
  } else {
    send(Domyos::kNoop, sizeof(Domyos::kNoop), true);
  }

  bool start, stop, speed;
  float kmh, incline;
  portENTER_CRITICAL(&s_lock);
  start = s_wantStart;
  stop = s_wantStop;
  speed = s_wantSpeed;
  kmh = s_reqKmh;
  incline = s_reqIncline;
  s_wantStart = s_wantStop = s_wantSpeed = false;
  portEXIT_CRITICAL(&s_lock);

  if (stop) {
    Dbg::printf("[tread] stop\n");
    send(Domyos::kStop, sizeof(Domyos::kStop), true);
  } else if (start) {
    Dbg::printf("[tread] start at %.1f\n", kmh);
    btinit(true, kmh, incline);
  } else if (speed) {
    sendSpeedIncline(kmh, incline);
  }
}

}  // namespace Treadmill
