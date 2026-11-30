#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>

// From cyd-virtual-shifter: NimBLEClient::disconnect() returns before the link
// is down, and reconnecting in that window fails with BLE_HS_EDONE. The
// disconnect callback is the only reliable "gone" signal, so arm this before
// hanging up and wait on it afterwards.
class DisconnectGate {
 public:
  void arm() { m_pending = true; }
  void signal() { m_pending = false; }
  void wait(uint32_t timeoutMs = 2000) {
    const uint32_t start = millis();
    while (m_pending && (millis() - start) < timeoutMs) delay(10);
    m_pending = false;
  }

 private:
  volatile bool m_pending = false;
};
