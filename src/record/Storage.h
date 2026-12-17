#pragma once
// Recordings on LittleFS:
//   /runs/<start>.rec   raw 1 Hz log (ActivityLog format), appended live
//   /runs/<start>.fit   FIT export, made when the run ends (or is recovered)
//   /runs/<start>.json  upload status per target
#include <Arduino.h>

#include "ActivityLog.h"

namespace Storage {

bool begin();

// ---- live recording --------------------------------------------------------
// Fails when the flash is too full (see roomToRecord).
bool startRecording(const Log::Header& header);
void append(const Log::Entry& e);  // flushed every 10 entries
void finishRecording();            // closes (the caller logs kEnd first)
void discardRecording();
// A run is being recorded: true from start to finish, also after
// stoppedFull(), so its files are never taken for an unfinished run.
bool recording();
// The flash filled up during this recording: nothing after that point is kept.
bool stoppedFull();
// Enough free flash to start a recording.
bool roomToRecord();
String currentBase();  // "<start>"

// ---- after the run ---------------------------------------------------------
bool readHeader(const String& base, Log::Header& out);
// Rewrites the start time in a closed recording's header.
bool setStart(const String& base, uint32_t startUnix);
bool summarize(const String& base, Log::Summary& out);
// Writes <base>.fit from <base>.rec (a run cut off without kEnd exports fine).
bool exportFit(const String& base);
String fitPath(const String& base);
String recPath(const String& base);

// A .rec without a .json next to it: the run never reached the summary
// screen (power cut, crash).
bool findUnfinished(String& base);

// ---- upload status ---------------------------------------------------------
enum class Target : uint8_t { Strava = 0, Intervals = 1 };
enum class State : uint8_t { Off = 0, Pending = 1, Done = 2, Failed = 3 };

struct Upload {
  String base;
  uint8_t profile = 0;
  String name;
  State strava = State::Off;
  State icu = State::Off;
  String stravaMsg;  // activity id or error
  String icuMsg;
  uint32_t start = 0;
};

bool createUpload(const String& base, uint8_t profile, bool strava, bool icu);
bool loadUpload(const String& base, Upload& out);
bool saveUpload(const Upload& u);
// Runs with something still Pending, oldest first.
size_t pendingUploads(String* bases, size_t max);
// All runs, newest first (for the web page).
size_t listRuns(String* bases, size_t max);

void deleteRun(const String& base);
// Keeps flash from filling: drops the oldest fully-uploaded runs.
void prune();

// ---- upload log ------------------------------------------------------------
// One line per upload attempt in /upload.log (newest last, a few KB kept),
// shown on the Recordings page: the board is rarely on a PC when it uploads.
void logUpload(const String& line);
String uploadLog();

}  // namespace Storage
