#pragma once
// Minimal FIT activity encoder: just the messages Strava and intervals.icu
// need for a treadmill run.
//
//   file_id, device_info, event(timer start), record x N (1 Hz),
//   event(timer stop/start) around pauses, lap per workout step,
//   session, activity.
//
// Session sport/sub_sport mirror QZ with "Strava virtual activity tag" on
// (it wins over "Strava treadmill tag"): running / virtual_activity, which
// Strava files as a Virtual Run. No power is written ("disable wattage from
// machinery").
#include <stddef.h>
#include <stdint.h>

#include "ActivityLog.h"

namespace Fit {

class ByteSink {
 public:
  virtual ~ByteSink() = default;
  virtual bool write(const uint8_t* data, size_t len) = 0;
};

// Counts bytes only; used for the first of the two passes.
class CountingSink : public ByteSink {
 public:
  bool write(const uint8_t*, size_t len) override {
    count += len;
    return true;
  }
  size_t count = 0;
};

constexpr uint16_t kManufacturerDecathlon = 310;  // what QZ writes for Domyos
constexpr uint16_t kProduct = 1;
constexpr uint32_t kSerial = 12345;
constexpr uint8_t kSportRunning = 1;
constexpr uint8_t kSubSportTreadmill = 1;
constexpr uint8_t kSubSportVirtualActivity = 58;
constexpr uint32_t kFitEpochOffset = 631065600;  // 1989-12-31 vs 1970-01-01

struct Options {
  uint8_t sport = kSportRunning;
  uint8_t subSport = kSubSportVirtualActivity;
};

uint16_t crc16(uint16_t crc, uint8_t byte);

// Writes the whole file. The FIT header carries the data size, so the
// recording is replayed twice: once to measure, once to write. Returns the
// number of bytes written, or 0 on a sink error or an empty recording.
size_t exportActivity(const Log::Header& header, Log::EntrySource& src, ByteSink& out,
                      const Options& options = Options());

}  // namespace Fit
