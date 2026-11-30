#pragma once
// Log lines that go to Serial and, while a treadmill debug log is open on the
// microSD card, to the card as well. Safe to call from any task (including
// NimBLE callbacks): lines are buffered in RAM and written by SdCard::loop().
#include <Arduino.h>

namespace Dbg {

void printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// One BLE frame: dir '>' written to the treadmill, '<' received. Card only.
void frame(char dir, const uint8_t* data, size_t len);

}  // namespace Dbg
