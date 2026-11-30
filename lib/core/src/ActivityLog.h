#pragma once
// On-device recording format (/runs/<start>.rec) and the summary computed from
// it. Fixed-size entries appended once a second, so a run survives a power cut
// and can be turned into a FIT file afterwards.
#include <stddef.h>
#include <stdint.h>

namespace Log {

constexpr char kMagic[4] = {'D', 'C', 'R', '1'};

struct Header {
  char magic[4] = {'D', 'C', 'R', '1'};
  uint32_t startUnix = 0;   // UTC
  uint32_t eventId = 0;     // intervals.icu planned event, 0 for a free run
  int32_t utcOffsetS = 0;   // local time offset at the start
  uint8_t profile = 0;
  uint8_t reserved[3] = {0, 0, 0};
  char name[64] = {0};      // activity name
};
static_assert(sizeof(Header) == 84, "Header layout is on disk");

enum Kind : uint8_t {
  kSample = 0,      // one per second while the timer runs
  kLap = 1,         // a workout step ended here
  kTimerStop = 2,   // paused
  kTimerStart = 3,  // resumed
  kEnd = 4,         // finished cleanly
};

struct Entry {
  uint32_t t = 0;        // seconds since Header::startUnix
  float distM = 0;       // cumulative
  float altM = 0;        // cumulative climb from incline
  uint16_t speedX100 = 0;  // km/h x 100
  uint8_t hr = 0;        // 0 = none
  uint8_t kind = kSample;
  int16_t inclX10 = 0;   // % x 10
  uint16_t kcal = 0;     // cumulative
};
static_assert(sizeof(Entry) == 20, "Entry layout is on disk");

// Anything that can replay a recording's entries, twice if asked.
class EntrySource {
 public:
  virtual ~EntrySource() = default;
  virtual void rewind() = 0;
  virtual bool next(Entry& e) = 0;
};

// Running totals over a span of entries: a lap, or the whole session.
struct Stats {
  uint32_t startT = 0;
  uint32_t lastT = 0;
  float startDistM = 0;
  float lastDistM = 0;
  uint16_t startKcal = 0;
  uint16_t lastKcal = 0;
  float ascentM = 0;
  float lastAltM = 0;
  uint32_t timerS = 0;
  uint32_t hrSum = 0;
  uint32_t hrCount = 0;
  uint8_t hrMax = 0;
  float maxKmh = 0;
  uint32_t samples = 0;
  uint32_t lastRunT = 0;
  bool running = true;
  bool started = false;

  void begin(const Entry& e);
  void add(const Entry& e);  // a sample, or a timer stop/start

  uint32_t elapsedS() const { return lastT - startT; }
  float distanceM() const { return lastDistM - startDistM; }
  uint16_t kcal() const { return (uint16_t)(lastKcal - startKcal); }
  uint8_t avgHr() const { return hrCount ? (uint8_t)((hrSum + hrCount / 2) / hrCount) : 0; }
  float avgKmh() const { return timerS ? distanceM() / (float)timerS * 3.6f : 0; }
};

struct Summary {
  Stats total;
  uint16_t laps = 0;
  bool ended = false;  // kEnd seen
};

Summary summarize(EntrySource& src);

}  // namespace Log
