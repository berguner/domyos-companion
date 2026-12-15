#pragma once
// Optional microSD card (VSPI, pins in Config.h).
//
// Recording always happens on internal flash (LittleFS survives power cuts;
// FAT on a card does not). The card is an extra:
//   - archive: every saved run's .fit and .rec are copied to /runs on the card,
//     so they outlive flash pruning and can be read on a PC
//   - debug log: with "Treadmill debug log" on, every BLE frame and the
//     [tread]/[hr]/[run] log lines of a run go to /debug/<date>.log
//
// Mounted once at boot. A missing or failing card never stops the device:
// card errors only disable the card until the next restart.
//
// All card access happens on the loop task (Arduino loop, web server). Other
// tasks only hand lines to Dbg (DebugLog.h), which buffers them in RAM.
#include <Arduino.h>

#include <vector>

namespace SdCard {

enum class Status : uint8_t { NoCard, Ready, Error };

void begin();
Status status();
String statusText();  // one line for the device screen / setup page

// Copies <base>.fit and <base>.rec from flash. Skips files already there.
bool archive(const String& base);
// Archives every saved run that isn't on the card yet (card added later).
void syncArchive();

// Debug log for one run (no-op unless the setting is on and a card is ready).
void openLog();
void closeLog();
bool logging();
// Writes what Dbg buffered; call often from loop().
void loop();

// Workout library (/workouts). Folders first, then files ending in `ext`,
// each sorted by name; `max` entries at most. False if the folder can't be read.
struct DirEntry {
  String name;
  bool dir = false;
};
bool listDir(const String& path, std::vector<DirEntry>& out, size_t max, const char* ext);
// Reads a whole file of at most maxBytes.
bool readFile(const String& path, String& out, size_t maxBytes);

// For the setup page: /debug logs, newest first.
size_t listLogs(String* names, size_t max);
bool validLogName(const String& name);
String logPath(const String& name);
// Copies a closed debug log to `out` (USB serial). False if it can't be read.
bool printLog(const String& name, Print& out);
size_t archivedRuns();

}  // namespace SdCard
