#include "Storage.h"

#include <ArduinoJson.h>
#include <LittleFS.h>

#include <time.h>

#include <algorithm>
#include <vector>

#include "Config.h"
#include "FitWriter.h"
#include "record/DebugLog.h"

namespace {

File s_rec;
String s_base;
bool s_live = false;  // from startRecording() to finishRecording(), even once s_rec closes
bool s_full = false;  // s_rec closed early: the flash filled up
int s_unflushed = 0;
uint32_t s_lastRoomCheckMs = 0;

// Above kFsFloorBytes. A recording only starts with room for about 40 minutes
// of it, and stops with enough left to save the run: its .json (4 KB) and the
// upload log line (8 KB). The FIT file is made later if it doesn't fit then.
constexpr size_t kStartRoom = 64 * 1024;
constexpr size_t kSaveRoom = 12 * 1024;

size_t freeBytes() {
  const size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  return used < total ? total - used : 0;
}

// Room for `bytes` more without going below kFsFloorBytes (see Config.h).
bool room(size_t bytes) {
  if (freeBytes() >= bytes + kFsFloorBytes) return true;
  Serial.printf("[fs] flash full (%u bytes free): not writing\n", (unsigned)freeBytes());
  return false;
}

class FileSource : public Log::EntrySource {
 public:
  explicit FileSource(File& f) : m_f(f) {}
  void rewind() override { m_f.seek(sizeof(Log::Header)); }
  bool next(Log::Entry& e) override {
    return m_f.read(reinterpret_cast<uint8_t*>(&e), sizeof(e)) == sizeof(e);
  }

 private:
  File& m_f;
};

class FileSink : public Fit::ByteSink {
 public:
  explicit FileSink(File& f) : m_f(f) {}
  bool write(const uint8_t* d, size_t n) override {
    // Small writes; batch them so LittleFS is not hit per field.
    while (n > 0) {
      const size_t take = std::min(n, sizeof(m_buf) - m_len);
      memcpy(m_buf + m_len, d, take);
      m_len += take;
      d += take;
      n -= take;
      if (m_len == sizeof(m_buf) && !flush()) return false;
    }
    return true;
  }
  bool flush() {
    if (m_len == 0) return true;
    const bool ok = m_f.write(m_buf, m_len) == m_len;
    m_len = 0;
    return ok;
  }

 private:
  File& m_f;
  uint8_t m_buf[512];
  size_t m_len = 0;
};

String path(const String& base, const char* ext) { return String(kRunsDir) + "/" + base + ext; }

std::vector<String> allBases() {
  std::vector<String> out;
  File dir = LittleFS.open(kRunsDir);
  if (!dir || !dir.isDirectory()) return out;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String n = f.name();
    const int slash = n.lastIndexOf('/');
    if (slash >= 0) n = n.substring(slash + 1);
    if (n.endsWith(".rec")) out.push_back(n.substring(0, n.length() - 4));
  }
  std::sort(out.begin(), out.end(), [](const String& a, const String& b) { return a.toInt() < b.toInt(); });
  return out;
}

const char* stateName(Storage::State s) {
  switch (s) {
    case Storage::State::Pending: return "pending";
    case Storage::State::Done: return "done";
    case Storage::State::Failed: return "failed";
    default: return "off";
  }
}

Storage::State stateFrom(const char* s) {
  if (!s) return Storage::State::Off;
  if (!strcmp(s, "pending")) return Storage::State::Pending;
  if (!strcmp(s, "done")) return Storage::State::Done;
  if (!strcmp(s, "failed")) return Storage::State::Failed;
  return Storage::State::Off;
}

}  // namespace

namespace Storage {

bool begin() {
  if (!LittleFS.begin(true)) {
    Serial.println("[fs] mount failed");
    return false;
  }
  if (!LittleFS.exists(kRunsDir)) LittleFS.mkdir(kRunsDir);
  Serial.printf("[fs] %u / %u bytes used\n", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
  return true;
}

bool startRecording(const Log::Header& header) {
  if (s_rec) s_rec.close();
  // Named after the start. Without a clock that is seconds since power-on,
  // which repeats: never reuse (and truncate) an existing recording's name.
  uint32_t name = header.startUnix;
  while (LittleFS.exists(path(String(name), ".rec"))) name++;
  s_live = false;
  s_full = false;
  if (!room(kStartRoom)) return false;
  s_base = String(name);
  s_rec = LittleFS.open(path(s_base, ".rec"), FILE_WRITE);
  if (!s_rec) {
    Serial.println("[fs] cannot create recording");
    return false;
  }
  s_rec.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header));
  s_rec.flush();
  s_unflushed = 0;
  s_lastRoomCheckMs = millis();
  s_live = true;
  return true;
}

bool roomToRecord() { return room(kStartRoom); }

void append(const Log::Entry& e) {
  if (!s_rec) return;
  s_rec.write(reinterpret_cast<const uint8_t*>(&e), sizeof(e));
  if (++s_unflushed >= 10 || e.kind != Log::kSample) {
    s_rec.flush();
    s_unflushed = 0;
    // Measuring free space walks the whole filesystem: once a minute.
    if (millis() - s_lastRoomCheckMs >= 60000) {
      s_lastRoomCheckMs = millis();
      if (!room(kSaveRoom)) {
        Dbg::printf("[fs] recording stopped here: flash full\n");
        s_rec.close();  // what is recorded so far stays and is saved
        s_full = true;
      }
    }
  }
}

void finishRecording() {
  s_live = false;
  if (s_rec) s_rec.close();
}

void discardRecording() {
  s_live = false;
  if (s_rec) s_rec.close();
  if (s_base.length()) deleteRun(s_base);
  s_base = "";
}

bool setStart(const String& base, uint32_t startUnix) {
  if (!room(8192)) return false;
  File f = LittleFS.open(path(base, ".rec"), "r+");
  if (!f) return false;
  Log::Header h;
  bool ok = f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) == sizeof(h) && memcmp(h.magic, Log::kMagic, 4) == 0;
  if (ok) {
    h.startUnix = startUnix;
    ok = f.seek(0) && f.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) == sizeof(h);
  }
  f.close();
  return ok;
}

bool recording() { return s_live; }
bool stoppedFull() { return s_live && s_full; }
String currentBase() { return s_base; }
String fitPath(const String& base) { return path(base, ".fit"); }
String recPath(const String& base) { return path(base, ".rec"); }

bool readHeader(const String& base, Log::Header& out) {
  File f = LittleFS.open(path(base, ".rec"), FILE_READ);
  if (!f) return false;
  const bool ok = f.read(reinterpret_cast<uint8_t*>(&out), sizeof(out)) == sizeof(out) &&
                  memcmp(out.magic, Log::kMagic, 4) == 0;
  f.close();
  return ok;
}

bool summarize(const String& base, Log::Summary& out) {
  File f = LittleFS.open(path(base, ".rec"), FILE_READ);
  if (!f) return false;
  FileSource src(f);
  out = Log::summarize(src);
  f.close();
  return true;
}

bool exportFit(const String& base) {
  Log::Header header;
  if (!readHeader(base, header)) return false;
  File in = LittleFS.open(path(base, ".rec"), FILE_READ);
  if (!in) return false;
  // The FIT file comes out about 10% bigger than the recording.
  if (!room(in.size() + in.size() / 4 + 4096)) {
    in.close();
    return false;
  }
  File out = LittleFS.open(path(base, ".fit"), FILE_WRITE);
  if (!out) {
    in.close();
    return false;
  }
  FileSource src(in);
  FileSink sink(out);
  const size_t n = Fit::exportActivity(header, src, sink);
  const bool ok = n > 0 && sink.flush();
  in.close();
  out.close();
  if (!ok) LittleFS.remove(path(base, ".fit"));
  Serial.printf("[fs] %s.fit: %u bytes\n", base.c_str(), (unsigned)n);
  return ok;
}

bool findUnfinished(String& base) {
  for (const String& b : allBases()) {
    if (b == s_base && s_live) continue;
    if (!LittleFS.exists(path(b, ".json"))) {
      base = b;
      return true;
    }
  }
  return false;
}

bool createUpload(const String& base, uint8_t profile, bool strava, bool icu) {
  Upload u;
  u.base = base;
  u.profile = profile;
  Log::Header h;
  if (readHeader(base, h)) {
    u.name = h.name;
    u.start = h.startUnix;
  }
  u.strava = strava ? State::Pending : State::Off;
  u.icu = icu ? State::Pending : State::Off;
  return saveUpload(u);
}

bool loadUpload(const String& base, Upload& u) {
  File f = LittleFS.open(path(base, ".json"), FILE_READ);
  if (!f) return false;
  JsonDocument doc;
  const bool ok = !deserializeJson(doc, f);
  f.close();
  if (!ok) return false;
  u.base = base;
  u.profile = doc["profile"] | 0;
  u.name = (const char*)(doc["name"] | "");
  u.start = doc["start"] | 0u;
  u.strava = stateFrom(doc["strava"]);
  u.icu = stateFrom(doc["icu"]);
  u.stravaMsg = (const char*)(doc["stravaMsg"] | "");
  u.icuMsg = (const char*)(doc["icuMsg"] | "");
  return true;
}

bool saveUpload(const Upload& u) {
  JsonDocument doc;
  doc["profile"] = u.profile;
  doc["name"] = u.name;
  doc["start"] = u.start;
  doc["strava"] = stateName(u.strava);
  doc["icu"] = stateName(u.icu);
  doc["stravaMsg"] = u.stravaMsg;
  doc["icuMsg"] = u.icuMsg;
  if (!room(4096)) return false;
  File f = LittleFS.open(path(u.base, ".json"), FILE_WRITE);
  if (!f) return false;
  serializeJson(doc, f);
  f.close();
  return true;
}

size_t pendingUploads(String* bases, size_t max) {
  size_t n = 0;
  for (const String& b : allBases()) {
    if (n >= max) break;
    Upload u;
    if (loadUpload(b, u) && (u.strava == State::Pending || u.icu == State::Pending)) bases[n++] = b;
  }
  return n;
}

size_t listRuns(String* bases, size_t max) {
  std::vector<String> all = allBases();
  size_t n = 0;
  for (auto it = all.rbegin(); it != all.rend() && n < max; ++it) bases[n++] = *it;
  return n;
}

void deleteRun(const String& base) {
  LittleFS.remove(path(base, ".rec"));
  LittleFS.remove(path(base, ".fit"));
  LittleFS.remove(path(base, ".json"));
}

void prune() {
  std::vector<String> all = allBases();
  size_t kept = all.size();
  for (const String& b : all) {
    const bool full = LittleFS.totalBytes() - LittleFS.usedBytes() < kMinFreeBytes;
    if (kept <= kKeepRuns && !full) break;
    if (b == s_base && s_live) continue;
    Upload u;
    if (!loadUpload(b, u)) continue;  // unfinished: keep for recovery
    if (u.strava == State::Pending || u.icu == State::Pending) continue;
    Serial.printf("[fs] pruning %s\n", b.c_str());
    deleteRun(b);
    kept--;
  }
}

constexpr const char* kUploadLog = "/upload.log";
constexpr size_t kUploadLogMax = 8192;
constexpr size_t kUploadLogKeep = 4096;

void logUpload(const String& line) {
  char stamp[24];
  const time_t now = time(nullptr);
  if (now > (time_t)kFirstValidUnix) {
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
  } else {
    snprintf(stamp, sizeof(stamp), "uptime %lus", (unsigned long)(millis() / 1000));
  }
  if (!room(kUploadLogKeep + 4096)) return;
  File f = LittleFS.open(kUploadLog, FILE_APPEND);
  if (!f) return;
  f.printf("%s %s\n", stamp, line.c_str());
  const size_t size = f.size();
  f.close();
  if (size <= kUploadLogMax) return;
  // Too long: keep the newest lines, starting at a line boundary.
  f = LittleFS.open(kUploadLog, FILE_READ);
  if (!f) return;
  f.seek(size - kUploadLogKeep);
  f.readStringUntil('\n');
  const String tail = f.readString();
  f.close();
  f = LittleFS.open(kUploadLog, FILE_WRITE);
  if (f) f.print(tail);
}

String uploadLog() {
  File f = LittleFS.open(kUploadLog, FILE_READ);
  if (!f) return "";
  String s = f.readString();
  f.close();
  return s;
}

}  // namespace Storage
