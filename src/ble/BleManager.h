#pragma once
// Owns the BLE task: scanning, connecting/reconnecting the treadmill and the
// profile's heart rate strap, and pumping the treadmill's write queue.
// The NimBLE stack itself only runs while something needs it (heap).
#include <Arduino.h>

#include "store/Settings.h"

namespace BleManager {

void begin();

// What should be connected. The task does the rest, including reconnects.
void want(bool treadmill, const BleAddr& hrm);
void releaseAll();  // disconnect everything and stop the BLE stack (before TLS work)
// True while the BLE stack is stopped. It starts when something is wanted and
// stops a few seconds after nothing is.
bool stackOff();

// Keep scanning for the HR strap picker even when nothing is missing.
void setPickerScan(bool on);

// Set once the treadmill has been found by name for the first time.
bool takeDiscoveredTreadmill(BleAddr& out, char* name, size_t nameLen);

// Fewest bytes of the BLE task's stack ever left unused (diagnostics).
uint32_t stackLeft();

}  // namespace BleManager
