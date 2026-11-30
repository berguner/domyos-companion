#pragma once
// BLE client for the Domyos treadmill. Requests come from the UI loop and are
// carried out on the BLE task, the way QZ's domyostreadmill::update() drains
// requestSpeed / requestInclination / requestStart / requestStop each poll.
#include <Arduino.h>
#include <NimBLEDevice.h>

#include "DomyosProtocol.h"

namespace Treadmill {

// ---- UI side (any task) ----------------------------------------------------
// Starts the belt (QZ btinit(true)) at this speed; at least 0.5 km/h.
void requestStart(float kmh, float inclinePct);
void requestStop();
// Speed and incline always travel together; pass the current incline when
// only the speed changes and vice versa.
void requestSpeedIncline(float kmh, float inclinePct);
// What the console shows; sent every ~1.2 s.
void setDisplay(const Domyos::DisplayValues& v);

// ---- BLE task --------------------------------------------------------------
bool connect(const NimBLEAddress& addr);  // includes the init sequence
void service();                           // call every ~10-20 ms
void disconnect();
void release();  // disconnect and free the client (before the BLE stack stops)
bool connected();

}  // namespace Treadmill
