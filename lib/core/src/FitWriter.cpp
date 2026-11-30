#include "FitWriter.h"

#include <math.h>
#include <string.h>

namespace Fit {

namespace {

constexpr uint8_t kEnum = 0x00;
constexpr uint8_t kU8 = 0x02;
constexpr uint8_t kS16 = 0x83;
constexpr uint8_t kU16 = 0x84;
constexpr uint8_t kU32 = 0x86;
constexpr uint8_t kU32z = 0x8C;

constexpr uint16_t kMesgFileId = 0;
constexpr uint16_t kMesgSession = 18;
constexpr uint16_t kMesgLap = 19;
constexpr uint16_t kMesgRecord = 20;
constexpr uint16_t kMesgEvent = 21;
constexpr uint16_t kMesgDeviceInfo = 23;
constexpr uint16_t kMesgActivity = 34;

constexpr uint8_t kEventTimer = 0;
constexpr uint8_t kEventSession = 8;
constexpr uint8_t kEventLap = 9;
constexpr uint8_t kEventActivity = 26;
constexpr uint8_t kEventTypeStart = 0;
constexpr uint8_t kEventTypeStop = 1;
constexpr uint8_t kEventTypeStopAll = 4;
constexpr uint8_t kLapTriggerManual = 0;
constexpr uint8_t kLapTriggerSessionEnd = 7;

enum Local : uint8_t { kLFileId, kLDeviceInfo, kLEvent, kLRecord, kLLap, kLSession, kLActivity };

struct FieldDef {
  uint8_t num;
  uint8_t size;
  uint8_t type;
};

class Encoder {
 public:
  explicit Encoder(ByteSink& sink) : m_sink(sink) {}

  void raw(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) m_crc = crc16(m_crc, p[i]);
    if (!m_sink.write(p, n)) m_ok = false;
    m_bytes += n;
  }
  void u8(uint8_t v) { raw(&v, 1); }
  void u16(uint16_t v) {
    const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    raw(b, 2);
  }
  void u32(uint32_t v) {
    const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    raw(b, 4);
  }

  void define(uint8_t local, uint16_t global, const FieldDef* fields, uint8_t n) {
    u8(0x40 | local);
    u8(0);     // reserved
    u8(0);     // little endian
    u16(global);
    u8(n);
    for (uint8_t i = 0; i < n; i++) {
      u8(fields[i].num);
      u8(fields[i].size);
      u8(fields[i].type);
    }
  }
  void data(uint8_t local) { u8(local); }

  uint16_t crc() const { return m_crc; }
  void resetCrc() { m_crc = 0; }
  size_t bytes() const { return m_bytes; }
  bool ok() const { return m_ok; }

 private:
  ByteSink& m_sink;
  uint16_t m_crc = 0;
  size_t m_bytes = 0;
  bool m_ok = true;
};

const FieldDef kFileIdFields[] = {
    {0, 1, kEnum}, {1, 2, kU16}, {2, 2, kU16}, {3, 4, kU32z}, {4, 4, kU32}};
const FieldDef kDeviceInfoFields[] = {
    {253, 4, kU32}, {0, 1, kU8}, {2, 2, kU16}, {3, 4, kU32z}, {4, 2, kU16}, {5, 2, kU16}};
const FieldDef kEventFields[] = {{253, 4, kU32}, {0, 1, kEnum}, {1, 1, kEnum}};
const FieldDef kRecordFields[] = {
    {253, 4, kU32},  // timestamp
    {5, 4, kU32},    // distance, m x 100
    {73, 4, kU32},   // enhanced_speed, m/s x 1000
    {6, 2, kU16},    // speed, m/s x 1000
    {78, 4, kU32},   // enhanced_altitude, (m + 500) x 5
    {9, 2, kS16},    // grade, % x 100
    {3, 1, kU8},     // heart_rate
};
const FieldDef kLapFields[] = {
    {253, 4, kU32},  // timestamp
    {2, 4, kU32},    // start_time
    {7, 4, kU32},    // total_elapsed_time, s x 1000
    {8, 4, kU32},    // total_timer_time, s x 1000
    {9, 4, kU32},    // total_distance, m x 100
    {110, 4, kU32},  // enhanced_avg_speed
    {111, 4, kU32},  // enhanced_max_speed
    {254, 2, kU16},  // message_index
    {11, 2, kU16},   // total_calories
    {21, 2, kU16},   // total_ascent
    {0, 1, kEnum},   // event
    {1, 1, kEnum},   // event_type
    {15, 1, kU8},    // avg_heart_rate
    {16, 1, kU8},    // max_heart_rate
    {24, 1, kEnum},  // lap_trigger
    {25, 1, kEnum},  // sport
    {39, 1, kEnum},  // sub_sport
};
const FieldDef kSessionFields[] = {
    {253, 4, kU32},  // timestamp
    {2, 4, kU32},    // start_time
    {7, 4, kU32},    // total_elapsed_time
    {8, 4, kU32},    // total_timer_time
    {9, 4, kU32},    // total_distance
    {124, 4, kU32},  // enhanced_avg_speed
    {125, 4, kU32},  // enhanced_max_speed
    {254, 2, kU16},  // message_index
    {11, 2, kU16},   // total_calories
    {22, 2, kU16},   // total_ascent
    {23, 2, kU16},   // total_descent
    {25, 2, kU16},   // first_lap_index
    {26, 2, kU16},   // num_laps
    {0, 1, kEnum},   // event
    {1, 1, kEnum},   // event_type
    {5, 1, kEnum},   // sport
    {6, 1, kEnum},   // sub_sport
    {16, 1, kU8},    // avg_heart_rate
    {17, 1, kU8},    // max_heart_rate
    {28, 1, kEnum},  // trigger
};
const FieldDef kActivityFields[] = {
    {253, 4, kU32}, {0, 4, kU32}, {5, 4, kU32}, {1, 2, kU16}, {2, 1, kEnum}, {3, 1, kEnum}, {4, 1, kEnum}};

template <size_t N>
constexpr uint8_t countOf(const FieldDef (&)[N]) {
  return (uint8_t)N;
}

uint32_t ms(uint32_t seconds) { return seconds * 1000u; }
uint32_t cm(float metres) { return metres > 0 ? (uint32_t)lroundf(metres * 100.0f) : 0; }
uint32_t mmps(float kmh) { return kmh > 0 ? (uint32_t)lroundf(kmh / 3.6f * 1000.0f) : 0; }
uint8_t hrOrInvalid(uint8_t hr) { return hr ? hr : 0xFF; }

void writeLap(Encoder& enc, const Log::Stats& lap, uint32_t fitStart, uint16_t index, uint8_t trigger,
              const Options& opt) {
  enc.data(kLLap);
  enc.u32(fitStart + lap.lastT);
  enc.u32(fitStart + lap.startT);
  enc.u32(ms(lap.elapsedS()));
  enc.u32(ms(lap.timerS));
  enc.u32(cm(lap.distanceM()));
  enc.u32(mmps(lap.avgKmh()));
  enc.u32(mmps(lap.maxKmh));
  enc.u16(index);
  enc.u16(lap.kcal());
  enc.u16((uint16_t)lroundf(lap.ascentM));
  enc.u8(kEventLap);
  enc.u8(kEventTypeStop);
  enc.u8(lap.hrCount ? lap.avgHr() : 0xFF);
  enc.u8(lap.hrCount ? lap.hrMax : 0xFF);
  enc.u8(trigger);
  enc.u8(opt.sport);
  enc.u8(0);  // generic, as QZ does for laps
}

// The body: everything between the 14-byte header and the trailing CRC.
bool writeBody(Encoder& enc, const Log::Header& header, Log::EntrySource& src, const Options& opt) {
  const uint32_t fitStart = header.startUnix - kFitEpochOffset;

  enc.define(kLFileId, kMesgFileId, kFileIdFields, countOf(kFileIdFields));
  enc.data(kLFileId);
  enc.u8(4);  // activity
  enc.u16(kManufacturerDecathlon);
  enc.u16(kProduct);
  enc.u32(kSerial);
  enc.u32(fitStart);

  enc.define(kLDeviceInfo, kMesgDeviceInfo, kDeviceInfoFields, countOf(kDeviceInfoFields));
  enc.data(kLDeviceInfo);
  enc.u32(fitStart);
  enc.u8(0);  // creator
  enc.u16(kManufacturerDecathlon);
  enc.u32(kSerial);
  enc.u16(kProduct);
  enc.u16(100);  // software 1.00

  enc.define(kLEvent, kMesgEvent, kEventFields, countOf(kEventFields));
  enc.data(kLEvent);
  enc.u32(fitStart);
  enc.u8(kEventTimer);
  enc.u8(kEventTypeStart);

  enc.define(kLRecord, kMesgRecord, kRecordFields, countOf(kRecordFields));
  enc.define(kLLap, kMesgLap, kLapFields, countOf(kLapFields));

  Log::Stats total, lap;
  uint16_t laps = 0;
  bool running = true;
  bool any = false;
  src.rewind();
  Log::Entry e;
  while (src.next(e)) {
    if (!any) {
      // Totals count from the start of the recording, not the first sample.
      const Log::Entry origin;
      total.begin(origin);
      lap.begin(origin);
      any = true;
    }
    if (e.kind == Log::kEnd) {
      total.add(e);
      lap.add(e);
      break;
    }
    total.add(e);
    lap.add(e);

    switch (e.kind) {
      case Log::kSample: {
        const float kmh = e.speedX100 / 100.0f;
        enc.data(kLRecord);
        enc.u32(fitStart + e.t);
        enc.u32(cm(e.distM));
        enc.u32(mmps(kmh));
        const uint32_t s = mmps(kmh);
        enc.u16(s > 0xFFFE ? 0xFFFE : (uint16_t)s);
        float alt = e.altM;
        if (alt < -500) alt = -500;
        enc.u32((uint32_t)lroundf((alt + 500.0f) * 5.0f));
        enc.u16((uint16_t)(int16_t)(e.inclX10 * 10));
        enc.u8(hrOrInvalid(e.hr));
        break;
      }
      case Log::kTimerStop:
      case Log::kTimerStart:
        if ((e.kind == Log::kTimerStop) != running) break;  // duplicate
        running = e.kind == Log::kTimerStart;
        enc.data(kLEvent);
        enc.u32(fitStart + e.t);
        enc.u8(kEventTimer);
        enc.u8(running ? kEventTypeStart : kEventTypeStopAll);
        break;
      case Log::kLap:
        if (lap.elapsedS() > 0) {
          writeLap(enc, lap, fitStart, laps++, kLapTriggerManual, opt);
        }
        lap.begin(e);
        lap.running = running;
        break;
      default:
        break;
    }
  }
  if (!any || total.samples == 0) return false;

  if (running) {
    enc.data(kLEvent);
    enc.u32(fitStart + total.lastT);
    enc.u8(kEventTimer);
    enc.u8(kEventTypeStopAll);
  }
  if (lap.elapsedS() > 0 || laps == 0) {
    writeLap(enc, lap, fitStart, laps++, kLapTriggerSessionEnd, opt);
  }

  enc.define(kLSession, kMesgSession, kSessionFields, countOf(kSessionFields));
  enc.data(kLSession);
  enc.u32(fitStart + total.lastT);
  enc.u32(fitStart + total.startT);
  enc.u32(ms(total.elapsedS()));
  enc.u32(ms(total.timerS));
  enc.u32(cm(total.distanceM()));
  enc.u32(mmps(total.avgKmh()));
  enc.u32(mmps(total.maxKmh));
  enc.u16(0);
  enc.u16(total.kcal());
  enc.u16((uint16_t)lroundf(total.ascentM));
  enc.u16(0);
  enc.u16(0);
  enc.u16(laps);
  enc.u8(kEventSession);
  enc.u8(kEventTypeStop);
  enc.u8(opt.sport);
  enc.u8(opt.subSport);
  enc.u8(total.hrCount ? total.avgHr() : 0xFF);
  enc.u8(total.hrCount ? total.hrMax : 0xFF);
  enc.u8(0);  // activity_end

  enc.define(kLActivity, kMesgActivity, kActivityFields, countOf(kActivityFields));
  enc.data(kLActivity);
  enc.u32(fitStart + total.lastT);
  enc.u32(ms(total.timerS));
  enc.u32((uint32_t)((int32_t)(fitStart + total.lastT) + header.utcOffsetS));
  enc.u16(1);
  enc.u8(0);  // manual
  enc.u8(kEventActivity);
  enc.u8(kEventTypeStop);
  return enc.ok();
}

}  // namespace

uint16_t crc16(uint16_t crc, uint8_t byte) {
  static const uint16_t kTable[16] = {0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
                                      0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400};
  uint16_t tmp = kTable[crc & 0xF];
  crc = (crc >> 4) & 0x0FFF;
  crc = crc ^ tmp ^ kTable[byte & 0xF];
  tmp = kTable[crc & 0xF];
  crc = (crc >> 4) & 0x0FFF;
  crc = crc ^ tmp ^ kTable[(byte >> 4) & 0xF];
  return crc;
}

size_t exportActivity(const Log::Header& header, Log::EntrySource& src, ByteSink& out,
                      const Options& options) {
  CountingSink counter;
  Encoder measure(counter);
  if (!writeBody(measure, header, src, options)) return 0;
  const uint32_t dataSize = (uint32_t)counter.count;

  Encoder enc(out);
  uint8_t h[14] = {14, 0x20, 0, 0, 0, 0, 0, 0, '.', 'F', 'I', 'T', 0, 0};
  const uint16_t profile = 2140;  // 21.40
  h[2] = (uint8_t)profile;
  h[3] = (uint8_t)(profile >> 8);
  h[4] = (uint8_t)dataSize;
  h[5] = (uint8_t)(dataSize >> 8);
  h[6] = (uint8_t)(dataSize >> 16);
  h[7] = (uint8_t)(dataSize >> 24);
  uint16_t hcrc = 0;
  for (int i = 0; i < 12; i++) hcrc = crc16(hcrc, h[i]);
  h[12] = (uint8_t)hcrc;
  h[13] = (uint8_t)(hcrc >> 8);
  enc.raw(h, sizeof(h));
  if (!writeBody(enc, header, src, options)) return 0;
  const uint16_t fileCrc = enc.crc();
  enc.u16(fileCrc);
  return enc.ok() ? enc.bytes() : 0;
}

}  // namespace Fit
