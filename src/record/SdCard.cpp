#include "SdCard.h"

#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>
#include <time.h>

#include <algorithm>
#include <vector>

#include "Config.h"
#include "DebugLog.h"
#include "Storage.h"
#include "net/Wifi.h"
#include "store/Settings.h"

namespace {

SPIClass s_spi(VSPI);
SdCard::Status s_status = SdCard::Status::NoCard;
uint64_t s_cardBytes = 0;

constexpr const char* kRunsDirSd = "/runs";
constexpr const char* kDebugDir = "/debug";

// ---- debug ring (any task -> loop task) ----------------------------------------
// Allocated only while a log is open (a run: Wi-Fi off), so the heap is free
// for HTTPS the rest of the time.
constexpr size_t kRingSize = 16 * 1024;
char* s_ring = nullptr;
size_t s_head = 0;  // write position
size_t s_tail = 0;  // read position
uint32_t s_dropped = 0;
portMUX_TYPE s_ringLock = portMUX_INITIALIZER_UNLOCKED;
volatile bool s_logOpen = false;
uint32_t s_logStartMs = 0;

File s_log;
uint32_t s_lastFlushMs = 0;

void push(const char* text, size_t n) {
  portENTER_CRITICAL(&s_ringLock);
  if (s_ring == nullptr) {
    portEXIT_CRITICAL(&s_ringLock);
    return;
  }
  const size_t used = (s_head - s_tail + kRingSize) % kRingSize;
  if (used + n >= kRingSize - 1) {
    s_dropped++;
  } else {
    for (size_t i = 0; i < n; i++) {
      s_ring[s_head] = text[i];
      s_head = (s_head + 1) % kRingSize;
    }
  }
  portEXIT_CRITICAL(&s_ringLock);
}

void freeRing() {
  portENTER_CRITICAL(&s_ringLock);
  char* r = s_ring;
  s_ring = nullptr;
  s_head = s_tail = 0;
  portEXIT_CRITICAL(&s_ringLock);
  free(r);
}

// Card error: stop using the card until the next restart.
void fail(const char* what) {
  Serial.printf("[sd] %s failed; card disabled until restart\n", what);
  s_logOpen = false;
  if (s_log) s_log.close();
  freeRing();
  s_status = SdCard::Status::Error;
}

bool ready() { return s_status == SdCard::Status::Ready; }

bool ensureDir(const char* dir) { return SD.exists(dir) || SD.mkdir(dir); }

// Flash -> card, through a .part file so a cut-off copy is never taken for
// a complete one.
bool copyFile(const String& from, const String& to) {
  if (SD.exists(to)) return true;
  File in = LittleFS.open(from, "r");
  if (!in) return true;  // nothing to copy (e.g. no .fit yet)
  const String part = to + ".part";
  SD.remove(part);
  File out = SD.open(part, FILE_WRITE);
  if (!out) {
    in.close();
    return false;
  }
  uint8_t buf[512];  // loop task stack; speed doesn't matter here
  bool ok = true;
  while (ok && in.available()) {
    const size_t n = in.read(buf, sizeof(buf));
    ok = n > 0 && out.write(buf, n) == n;
  }
  in.close();
  out.close();
  if (!ok) {
    SD.remove(part);
    return false;
  }
  return SD.rename(part, to);
}

void pruneLogs() {
  String names[kKeepDebugLogs + 16];
  const size_t n = SdCard::listLogs(names, kKeepDebugLogs + 16);
  for (size_t i = kKeepDebugLogs; i < n; i++) SD.remove(SdCard::logPath(names[i]));
}

}  // namespace

// ---- Dbg ------------------------------------------------------------------------

namespace Dbg {

void printf(const char* fmt, ...) {
  char line[160];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if ((size_t)n >= sizeof(line)) n = sizeof(line) - 1;
  Serial.write((const uint8_t*)line, n);
  if (!s_logOpen) return;
  char stamped[180];
  const uint32_t t = millis() - s_logStartMs;
  const int m = snprintf(stamped, sizeof(stamped), "%6lu.%03lu %s", (unsigned long)(t / 1000),
                         (unsigned long)(t % 1000), line);
  push(stamped, std::min((size_t)m, sizeof(stamped) - 1));
}

void frame(char dir, const uint8_t* data, size_t len) {
  if (!s_logOpen) return;
  char line[16 + 3 * 32 + 2];
  const uint32_t t = millis() - s_logStartMs;
  int p = snprintf(line, sizeof(line), "%6lu.%03lu %c", (unsigned long)(t / 1000), (unsigned long)(t % 1000), dir);
  static const char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < len && i < 32; i++) {
    line[p++] = ' ';
    line[p++] = hex[data[i] >> 4];
    line[p++] = hex[data[i] & 15];
  }
  line[p++] = '\n';
  push(line, p);
}

}  // namespace Dbg

// ---- SdCard --------------------------------------------------------------------

namespace SdCard {

void begin() {
  s_spi.begin(kSdSck, kSdMiso, kSdMosi, kSdCs);
  if (!SD.begin(kSdCs, s_spi, kSdHz, "/sd", 3 /* max open files: 4 KB of heap each */, false)) {
    s_status = Status::NoCard;
    s_spi.end();
    Serial.println("[sd] no card");
    return;
  }
  if (SD.cardType() == CARD_NONE) {
    s_status = Status::NoCard;
    SD.end();
    Serial.println("[sd] no card");
    return;
  }
  s_cardBytes = SD.cardSize();
  if (!ensureDir(kRunsDirSd) || !ensureDir(kDebugDir)) {
    fail("mkdir");
    return;
  }
  s_status = Status::Ready;
  Serial.printf("[sd] card ready, %llu MB\n", (unsigned long long)(s_cardBytes >> 20));
}

Status status() { return s_status; }

String statusText() {
  switch (s_status) {
    case Status::Ready: {
      String s = "SD: " + String((float)s_cardBytes / 1e9f, 1) + " GB card, " + String(archivedRuns()) + " runs";
      if (Settings::global().debugLog) s += ", debug log on";
      return s;
    }
    case Status::Error: return "SD: error (check the card, then restart)";
    default: return "SD: no card";
  }
}

bool archive(const String& base) {
  if (!ready()) return false;
  const String dst = String(kRunsDirSd) + "/" + base;
  if (!copyFile(Storage::fitPath(base), dst + ".fit") || !copyFile(Storage::recPath(base), dst + ".rec")) {
    fail("archive");
    return false;
  }
  Serial.printf("[sd] archived %s\n", base.c_str());
  return true;
}

void syncArchive() {
  if (!ready()) return;
  String bases[48];
  const size_t n = Storage::listRuns(bases, 48);
  for (size_t i = 0; i < n && ready(); i++) {
    // Only saved runs: an unfinished one is archived when it is saved.
    if (!LittleFS.exists(Storage::fitPath(bases[i]))) continue;
    if (SD.exists(String(kRunsDirSd) + "/" + bases[i] + ".fit")) continue;
    archive(bases[i]);
  }
}

void openLog() {
  if (!ready() || !Settings::global().debugLog || s_logOpen) return;
  pruneLogs();
  char name[48];
  const time_t now = time(nullptr);
  if (Net::timeValid()) {
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(name, sizeof(name), "/debug/%Y%m%d-%H%M%S.log", &tm);
  } else {
    snprintf(name, sizeof(name), "/debug/boot-%lu.log", (unsigned long)millis());
  }
  char* ring = (char*)malloc(kRingSize);
  if (ring == nullptr) {
    Serial.println("[sd] no memory for the debug log");
    return;
  }
  s_log = SD.open(name, FILE_WRITE);
  if (!s_log) {
    free(ring);
    fail("open log");
    return;
  }
  s_log.printf("# Domyos Companion treadmill log. '>' written, '<' received; times in s.\n");
  portENTER_CRITICAL(&s_ringLock);
  s_ring = ring;
  s_head = s_tail = 0;
  s_dropped = 0;
  portEXIT_CRITICAL(&s_ringLock);
  s_logStartMs = millis();
  s_lastFlushMs = millis();
  s_logOpen = true;
  Serial.printf("[sd] debug log %s\n", name);
}

void closeLog() {
  if (!s_logOpen) return;
  s_logOpen = false;
  loop();  // the rest of the ring
  if (s_log) {
    if (s_dropped) s_log.printf("# %lu lines dropped (buffer full)\n", (unsigned long)s_dropped);
    s_log.close();
  }
  freeRing();
  Serial.println("[sd] debug log closed");
}

bool logging() { return s_logOpen; }

void loop() {
  if (!s_log || s_ring == nullptr) return;
  char chunk[1024];
  for (;;) {
    size_t n = 0;
    portENTER_CRITICAL(&s_ringLock);
    while (s_tail != s_head && n < sizeof(chunk)) {
      chunk[n++] = s_ring[s_tail];
      s_tail = (s_tail + 1) % kRingSize;
    }
    portEXIT_CRITICAL(&s_ringLock);
    if (n == 0) break;
    if (s_log.write((const uint8_t*)chunk, n) != n) {
      fail("log write");
      return;
    }
  }
  // Flushed every 2 s: a power cut loses at most that much of the log.
  if (millis() - s_lastFlushMs > 2000) {
    s_lastFlushMs = millis();
    s_log.flush();
  }
}

size_t listLogs(String* names, size_t max) {
  if (!ready()) return 0;
  File dir = SD.open(kDebugDir);
  if (!dir) return 0;
  std::vector<String> all;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const String name = f.name();  // name only in core 2.x
    if (!f.isDirectory() && name.endsWith(".log")) all.push_back(name);
    f.close();
  }
  dir.close();
  // Newest first: dated logs (YYYYMMDD-HHMMSS) by name, then the undated
  // boot-<millis> ones, which can't be placed in time and are pruned first.
  std::sort(all.begin(), all.end(), [](const String& a, const String& b) {
    const bool bootA = a.startsWith("boot-"), bootB = b.startsWith("boot-");
    if (bootA != bootB) return bootB;
    if (bootA) return a.substring(5).toInt() > b.substring(5).toInt();
    return a > b;
  });
  size_t n = 0;
  for (; n < all.size() && n < max; n++) names[n] = all[n];
  return n;
}

bool validLogName(const String& name) {
  if (name.isEmpty() || name.length() > 40 || !name.endsWith(".log")) return false;
  for (size_t i = 0; i < name.length(); i++) {
    const char c = name[i];
    if (!isalnum((unsigned char)c) && c != '-' && c != '.' && c != '_') return false;
  }
  return true;
}

String logPath(const String& name) { return String(kDebugDir) + "/" + name; }

bool printLog(const String& name, Print& out) {
  if (!ready() || s_logOpen || !validLogName(name)) return false;
  File f = SD.open(logPath(name), FILE_READ);
  if (!f || f.isDirectory()) return false;
  uint8_t buf[512];
  for (;;) {
    const int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    out.write(buf, n);
  }
  f.close();
  return true;
}

bool listDir(const String& path, std::vector<DirEntry>& out, size_t max, const char* ext) {
  out.clear();
  if (!ready()) return false;
  File dir = SD.open(path);
  if (!dir || !dir.isDirectory()) return false;
  String suffix = ext;
  suffix.toLowerCase();
  for (File f = dir.openNextFile(); f && out.size() < max; f = dir.openNextFile()) {
    DirEntry e;
    e.name = f.name();  // name only in core 2.x
    e.dir = f.isDirectory();
    f.close();
    if (e.name.startsWith(".")) continue;  // macOS ._ files, hidden folders
    String lower = e.name;
    lower.toLowerCase();
    if (e.dir || lower.endsWith(suffix)) out.push_back(e);
  }
  dir.close();
  std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) {
    if (a.dir != b.dir) return a.dir;
    return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  return true;
}

bool readFile(const String& path, String& out, size_t maxBytes) {
  out = "";
  if (!ready()) return false;
  File f = SD.open(path, FILE_READ);
  if (!f || f.isDirectory()) return false;
  const size_t size = f.size();
  if (size > maxBytes || !out.reserve(size)) {
    f.close();
    return false;
  }
  char buf[256];
  while (f.available()) {
    const int n = f.read((uint8_t*)buf, sizeof(buf));
    if (n <= 0) break;
    out.concat(buf, n);
  }
  f.close();
  return out.length() == size;
}

size_t archivedRuns() {
  if (!ready()) return 0;
  File dir = SD.open(kRunsDirSd);
  if (!dir) return 0;
  size_t n = 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (String(f.name()).endsWith(".fit")) n++;
    f.close();
  }
  dir.close();
  return n;
}

}  // namespace SdCard
