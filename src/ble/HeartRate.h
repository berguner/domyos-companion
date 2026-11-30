#pragma once
// Standard BLE heart rate strap (0x180D / 0x2A37), e.g. Polar H9.
#include <Arduino.h>
#include <NimBLEDevice.h>

namespace HeartRate {

bool connect(const NimBLEAddress& addr);  // BLE task
void disconnect();
void release();  // disconnect and free the client (before the BLE stack stops)
bool connected();

}  // namespace HeartRate
