#include "ActivityLog.h"

namespace Log {

void Stats::begin(const Entry& e) {
  *this = Stats();
  startT = lastT = lastRunT = e.t;
  startDistM = lastDistM = e.distM;
  startKcal = lastKcal = e.kcal;
  lastAltM = e.altM;
  started = true;
}

void Stats::add(const Entry& e) {
  if (!started) begin(e);
  if (running && e.t > lastRunT) timerS += e.t - lastRunT;
  lastRunT = e.t;
  if (e.kind == kTimerStop) running = false;
  if (e.kind == kTimerStart) running = true;

  if (e.altM > lastAltM) ascentM += e.altM - lastAltM;
  lastAltM = e.altM;

  if (e.kind == kSample) {
    samples++;
    if (e.hr > 0) {
      hrSum += e.hr;
      hrCount++;
      if (e.hr > hrMax) hrMax = e.hr;
    }
    const float kmh = e.speedX100 / 100.0f;
    if (kmh > maxKmh) maxKmh = kmh;
  }
  if (e.t > lastT) lastT = e.t;
  if (e.distM > lastDistM) lastDistM = e.distM;
  if (e.kcal > lastKcal) lastKcal = e.kcal;
}

Summary summarize(EntrySource& src) {
  Summary s;
  s.total.begin(Entry());  // count from zero, not from the first sample
  src.rewind();
  Entry e;
  while (src.next(e)) {
    if (e.kind == kLap) {
      s.laps++;
    } else if (e.kind == kEnd) {
      s.ended = true;
    }
    s.total.add(e);
  }
  return s;
}

}  // namespace Log
