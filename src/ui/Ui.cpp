#include "Ui.h"

#include <SPI.h>
#include <TFT_eSPI.h>

#include "Config.h"
#include "SoftTouch.h"
#include "WorkoutChart.h"

namespace {

constexpr uint16_t kBg = TFT_BLACK;
constexpr uint16_t kLabel = 0x9CD3;  // light grey
constexpr uint16_t kDim = 0x6B4D;    // estimated values
constexpr uint16_t kGood = 0x0560;
constexpr uint16_t kBad = 0x6000;

constexpr int16_t kBarY = 194;  // bottom button row
constexpr int16_t kBarH = 44;

TFT_eSPI tft;
// Software SPI: VSPI belongs to the microSD card.
SoftTouch touch(kTouchSck, kTouchMiso, kTouchMosi, kTouchCs);

// ---- touch ----------------------------------------------------------------

struct Hit {
  int16_t x, y, w, h;
  uint8_t id;
};
constexpr int kMaxHits = 16;
Hit s_hits[kMaxHits];
int s_hitCount = 0;

uint8_t s_held = 0;
bool s_ignoreUntilRelease = false;
uint32_t s_lastTouchLog = 0;

void clearHits() {
  s_hitCount = 0;
  s_held = 0;
  // The finger that changed screens must not press whatever is under it next,
  // however long it stays down (II sits where Finish and then Upload appear).
  s_ignoreUntilRelease = true;
}

void addHit(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t id) {
  if (s_hitCount < kMaxHits && id != Ui::kNone) s_hits[s_hitCount++] = Hit{x, y, w, h, id};
}

// ---- drawing helpers --------------------------------------------------------

void button(int16_t x, int16_t y, int16_t w, int16_t h, const char* label, uint16_t color, uint8_t id,
            uint8_t font = 2) {
  tft.fillRoundRect(x, y, w, h, 6, color);
  tft.setTextColor(TFT_WHITE, color);
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(0);
  tft.drawString(label, x + w / 2, y + h / 2, font);
  addHit(x - 2, y - 4, w + 4, h + 8, id);
}

void buttonRow(const Ui::Button* b, int n) {
  tft.fillRect(0, kBarY - 2, kScreenW, kScreenH - kBarY + 2, kBg);
  if (n <= 0) return;
  const int16_t gap = 6;
  const int16_t w = (kScreenW - 4 - gap * (n - 1)) / n;
  // The big font unless a label doesn't fit (four buttons in a row).
  int font = 4;
  for (int i = 0; i < n; i++) {
    if (tft.textWidth(b[i].label, 4) > w - 8) font = 2;
  }
  for (int i = 0; i < n; i++) {
    button(2 + i * (w + gap), kBarY, w, kBarH, b[i].label, b[i].color, b[i].id, font);
  }
}

void title(const String& text) {
  tft.fillScreen(kBg);
  tft.setTextColor(TFT_WHITE, kBg);
  tft.setTextDatum(TC_DATUM);
  tft.setTextPadding(0);
  tft.drawString(text, kScreenW / 2, 6, 4);
}

void chip(int16_t x, const char* label, bool on) {
  const uint16_t c = on ? kGood : kBad;
  tft.fillRoundRect(x, 2, 30, 17, 4, c);
  tft.setTextColor(TFT_WHITE, c);
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(0);
  tft.drawString(label, x + 15, 11, 2);
}

// Truncate to fit `maxW` pixels in `font`.
String fit(const String& s, int16_t maxW, uint8_t font) {
  if (tft.textWidth(s, font) <= maxW) return s;
  String t = s;
  while (t.length() > 1 && tft.textWidth(t + "..", font) > maxW) t.remove(t.length() - 1);
  return t + "..";
}

// ---- run screen state ---------------------------------------------------------

TFT_eSprite s_chart(&tft);
bool s_chartReady = false;
const Plan::Workout* s_wk = nullptr;
Plan::Zones s_zones;
constexpr int16_t kChartX = 2, kChartY = 23, kChartW = 316, kChartH = 40;

struct RunCache {
  String text[16];
  uint16_t color[16];
  int mode = -1;
  int tm = -1, hr = -1;
  int chartSecond = -2;
  bool chartBlank = false;
};
RunCache s_run;

// The step ends within 5 s and the next one runs at another speed (or the
// workout ends there).
bool paceChangeSoon(const Ui::RunView& v) {
  if (!v.workout || v.mode != Ui::RunMode::Running || v.step < 0 || v.finished) return false;
  if (v.remainingS <= 0 || v.remainingS > 5) return false;
  if (v.nextKmh == 0) return false;  // no target: the belt keeps its speed
  return v.nextKmh < 0 || fabsf(v.nextKmh - v.targetKmh) >= 0.05f;
}

enum Field {
  fSpeed, fTarget, fTargetLabel, fHr, fDist, fTime, fIncl, fRow2a, fRow2b, fRow2c, fRow3a, fRow3b, fStep, fTitle,
  fClock, fCount
};

// Draws `text` only if it (or its colour) changed since last time.
void field(Field f, const String& text, int16_t x, int16_t y, uint8_t datum, uint8_t font, uint16_t color,
           int16_t pad) {
  if (s_run.text[f] == text && s_run.color[f] == color) return;
  s_run.text[f] = text;
  s_run.color[f] = color;
  tft.setTextDatum(datum);
  tft.setTextColor(color, kBg);
  tft.setTextPadding(pad);
  tft.drawString(text, x, y, font);
  tft.setTextPadding(0);
}

constexpr int16_t kRow1Y = 122, kRow2Y = 156, kRow3Y = 190, kRowH = 30, kCellW = 106;
// While running, row 3 shares the bottom bar with the pause button (column 2).

void cellLabel(int col, int16_t rowY, const char* label) {
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kLabel, kBg);
  tft.setTextPadding(0);
  tft.drawString(label, col * kCellW + 4, rowY + 8, 2);
}

void cellValue(Field f, int col, int16_t rowY, const String& v, uint16_t color) {
  field(f, v, col * kCellW + kCellW - 6, rowY + kRowH / 2, MR_DATUM, 4, color, 62);
}

void drawRunButtons(const Ui::RunView& v) {
  // The bar only changes with the mode - and, before the start, with whether
  // the treadmill is there to start.
  const bool waiting = v.mode == Ui::RunMode::Connecting || v.mode == Ui::RunMode::Ready;
  const int mode = (int)v.mode * 2 + (waiting && v.treadmill ? 1 : 0) + (v.finished ? 100 : 0);
  if (s_run.mode == mode) return;
  s_hitCount = 0;
  // START sits where PAUSE appears; a resting finger must not press it.
  s_held = 0;
  s_ignoreUntilRelease = true;
  tft.fillRect(0, kRow3Y - 2, kScreenW, kScreenH - kRow3Y + 2, kBg);
  s_run.text[fRow3a] = s_run.text[fRow3b] = "\x01";  // redraw row 3 when it comes back
  switch (v.mode) {
    case Ui::RunMode::Connecting:
    case Ui::RunMode::Ready: {
      button(2, kBarY, 96, kBarH, "Back", Ui::kGrey, Ui::kBack, 4);
      if (v.treadmill) {
        button(104, kBarY, 214, kBarH, "START", Ui::kGreen, Ui::kStart, 4);
      } else {
        tft.fillRoundRect(104, kBarY, 214, kBarH, 6, Ui::kGrey);
        tft.setTextColor(kLabel, Ui::kGrey);
        tft.setTextDatum(MC_DATUM);
        tft.drawString("Looking for treadmill...", 104 + 107, kBarY + kBarH / 2, 2);
      }
      break;
    }
    case Ui::RunMode::Countdown:
      button(2, kBarY, 96, kBarH, "Cancel", Ui::kGrey, Ui::kCancel, 4);
      break;
    case Ui::RunMode::Running:
      // Speed and incline are changed on the console; the screen only pauses.
      button(2 * kCellW + 2, kBarY, kScreenW - 2 * kCellW - 4, kBarH, "II", Ui::kAmber, Ui::kPause, 4);
      if (v.workout) {
        tft.drawFastHLine(0, kRow3Y - 2, 2 * kCellW, 0x2104);
        cellLabel(0, kRow3Y, "PACE");
        cellLabel(1, kRow3Y, "KCAL");
      }
      break;
    case Ui::RunMode::Paused:
      if (v.workout && !v.finished) {
        button(2, kBarY, 102, kBarH, "Resume", Ui::kGreen, Ui::kResume, 4);
        button(109, kBarY, 102, kBarH, "Skip", Ui::kBlue, Ui::kSkip, 4);
        button(216, kBarY, 102, kBarH, "Finish", Ui::kRed, Ui::kFinish, 4);
      } else {
        button(2, kBarY, 154, kBarH, "Resume", Ui::kGreen, Ui::kResume, 4);
        button(164, kBarY, 154, kBarH, "Finish", Ui::kRed, Ui::kFinish, 4);
      }
      break;
  }
  s_run.mode = mode;
}

float avgPace(const Ui::RunView& v) { return v.distanceKm > 0.01f ? v.movingS / v.distanceKm : 0; }

uint16_t hrColor(int zone) {
  if (zone < 0) return TFT_WHITE;
  return Chart::zoneColor(zone);
}

}  // namespace

namespace Ui {

String formatDuration(uint32_t s) {
  char buf[16];
  if (s >= 3600) {
    snprintf(buf, sizeof(buf), "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
  } else {
    snprintf(buf, sizeof(buf), "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
  }
  return buf;
}

String formatPace(float secPerKm) {
  if (secPerKm <= 0 || secPerKm > 3600) return "-:--";
  const uint32_t s = (uint32_t)lroundf(secPerKm);
  char buf[12];
  snprintf(buf, sizeof(buf), "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
  return buf;
}

void begin() {
  tft.init();
  tft.setRotation(kDisplayFlipped ? 3 : 1);
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, TFT_BACKLIGHT_ON);
  tft.fillScreen(kBg);

  touch.begin();  // the flip, if any, is done in the mapping below
}

uint8_t pollTouch() {
  const uint32_t now = millis();
  if (!touch.touched()) {
    s_held = 0;
    s_ignoreUntilRelease = false;
    return kNone;
  }
  if (s_ignoreUntilRelease) return kNone;

  struct {
    int16_t x, y, z;
  } p;
  touch.read(p.x, p.y, p.z);
  int16_t x, y;
  if (kDisplayFlipped) {
    x = (int16_t)map(p.x, kTouchMaxX, kTouchMinX, 0, kScreenW);
    y = (int16_t)map(p.y, kTouchMaxY, kTouchMinY, 0, kScreenH);
  } else {
    x = (int16_t)map(p.x, kTouchMinX, kTouchMaxX, 0, kScreenW);
    y = (int16_t)map(p.y, kTouchMinY, kTouchMaxY, 0, kScreenH);
  }
  if (now - s_lastTouchLog > 250) {
    s_lastTouchLog = now;
    Serial.printf("[touch] raw %d,%d z=%d -> %d,%d\n", p.x, p.y, p.z, x, y);
  }

  uint8_t id = kNone;
  for (int i = 0; i < s_hitCount; i++) {
    const Hit& h = s_hits[i];
    if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) {
      id = h.id;
      break;
    }
  }
  if (id == kNone) {
    s_held = 0;
    return kNone;
  }
  if (id != s_held) {
    s_held = id;
    return id;
  }
  return kNone;
}

// ---------------------------------------------------------------------------

void message(const String& t, const String* lines, int n, const Button* buttons, int nb, const uint16_t* colors) {
  clearHits();
  title(t);
  for (int i = 0; i < n; i++) messageLine(i, lines[i], colors ? colors[i] : TFT_WHITE);
  buttonRow(buttons, nb);
}

void messageLine(int i, const String& text, uint16_t color) {
  const int16_t y = 42 + i * 22;
  tft.fillRect(0, y, kScreenW, 20, kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(color, kBg);
  tft.setTextPadding(0);
  tft.drawString(fit(text, kScreenW - 12, 2), 6, y + 2, 2);
}

void profiles(const String* names, int n, const String& footer, int pending) {
  clearHits();
  title("Who's running?");
  if (n <= 2) {
    for (int i = 0; i < n; i++) {
      button(8 + i * 156, 46, 148, 112, fit(names[i], 140, 4).c_str(), i == 0 ? kBlue : 0x8010, kProfile0 + i, 4);
    }
  } else {
    for (int i = 0; i < n && i < kMaxProfiles; i++) {
      button(8 + (i % 2) * 156, 42 + (i / 2) * 64, 148, 58, fit(names[i], 140, 4).c_str(),
             (i % 2) ? 0x8010 : kBlue, kProfile0 + i, 4);
    }
  }
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(0);
  if (pending > 0) {
    tft.setTextColor(kAmber, kBg);
    tft.drawString(String(pending) + (pending == 1 ? " run" : " runs") + " waiting to upload", 6, 172, 2);
  }
  tft.setTextColor(kLabel, kBg);
  tft.drawString(fit(footer, 236, 2), 6, 206, 2);
  button(248, 194, 70, 44, "Setup", kGrey, kSettings, 2);
}

void today(const String& header, const Plan::Workout* w, size_t n, int selected, const String& note,
           const Plan::Zones& zones, const String& hrLabel) {
  clearHits();
  tft.fillScreen(kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, kBg);
  tft.drawString(fit(header, 180, 4), 4, 2, 4);
  button(190, 2, 128, 24, fit(hrLabel, 120, 2).c_str(), kGrey, kPairHr, 2);

  int16_t y = 32;
  for (size_t i = 0; i < n; i++) {
    const bool sel = (int)i == selected;
    const uint16_t c = sel ? kBlue : 0x2104;
    tft.fillRoundRect(2, y, 316, 26, 4, c);
    tft.setTextColor(TFT_WHITE, c);
    tft.setTextDatum(ML_DATUM);
    tft.drawString(fit(w[i].name, 196, 2), 8, y + 13, 2);
    tft.setTextDatum(MR_DATUM);
    char right[32];
    snprintf(right, sizeof(right), "%.1f km  %s", w[i].totalMetres / 1000.0f,
             formatDuration((uint32_t)w[i].totalSeconds).c_str());
    tft.drawString(right, 312, y + 13, 2);
    addHit(2, y, 316, 26, kWorkout0 + i);
    y += 29;
  }

  if (n > 0 && selected >= 0 && (size_t)selected < n) {
    const int16_t top = y + 4;
    const int16_t h = kBarY - 8 - top;
    if (h > 20) Chart::draw(tft, 2, top, 316, h, w[selected], zones, -1);
  } else {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(kLabel, kBg);
    tft.drawString("No run planned for today", kScreenW / 2, 90, 4);
    if (note.length()) {
      tft.setTextColor(kAmber, kBg);
      tft.drawString(fit(note, 300, 2), kScreenW / 2, 124, 2);
    }
  }

  if (n > 0) {
    const Button b[] = {{"Back", kBack, kGrey},
                        {"Workouts", kLibrary, kGrey},
                        {"Free run", kFreeRun, 0x8010},
                        {"Start", kStartWorkout, kGreen}};
    buttonRow(b, 4);
  } else {
    const Button b[] = {{"Back", kBack, kGrey}, {"Workouts", kLibrary, kGrey}, {"Free run", kFreeRun, kGreen}};
    buttonRow(b, 3);
  }
}

void library(const String& t, const String* rows, const bool* folder, int n, int page, int pages,
             const String& note) {
  clearHits();
  tft.fillScreen(kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, kBg);
  tft.drawString(fit(t, pages > 1 ? 250 : 312, 4), 4, 2, 4);
  if (pages > 1) {
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(kLabel, kBg);
    tft.drawString(String(page + 1) + "/" + String(pages), 316, 8, 2);
  }
  int16_t y = 32;
  for (int i = 0; i < n && i < kLibRows; i++) {
    const uint16_t c = folder[i] ? 0x0A69 : 0x2104;  // folders teal
    tft.fillRoundRect(2, y, 316, 26, 4, c);
    tft.setTextColor(TFT_WHITE, c);
    tft.setTextDatum(ML_DATUM);
    tft.drawString(fit(rows[i], 300, 2), 8, y + 13, 2);
    addHit(2, y, 316, 26, kLibRow0 + i);
    y += 29;
  }
  if (note.length()) {
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(kAmber, kBg);
    tft.drawString(fit(note, 312, 2), 4, y + 2, 2);
  }
  if (pages > 1) {
    const Button b[] = {{"Back", kBack, kGrey}, {"Prev", kPrevPage, kGrey}, {"Next", kNextPage, kGrey}};
    buttonRow(b, 3);
  } else {
    const Button b[] = {{"Back", kBack, kGrey}};
    buttonRow(b, 1);
  }
}

void workoutPreview(const Plan::Workout& w, const Plan::Zones& zones, const String& note) {
  clearHits();
  tft.fillScreen(kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, kBg);
  tft.drawString(fit(w.name, 312, 4), 4, 2, 4);
  char line[64];
  snprintf(line, sizeof(line), "%.1f km   %s   %u steps%s", w.totalMetres / 1000.0f,
           formatDuration((uint32_t)w.totalSeconds).c_str(), (unsigned)w.count, w.truncated ? " (cut short)" : "");
  tft.setTextColor(kLabel, kBg);
  tft.drawString(line, 4, 30, 2);
  if (note.length()) {
    tft.setTextDatum(TR_DATUM);
    tft.drawString(fit(note, 150, 2), 316, 30, 2);
  }
  const int16_t top = 52;
  Chart::draw(tft, 2, top, 316, kBarY - 8 - top, w, zones, -1);
  const Button b[] = {{"Back", kBack, kGrey}, {"Start", kStartWorkout, kGreen}};
  buttonRow(b, 2);
}

void hrPicker(const Registry::Entry* rows, size_t n, const String& current) {
  clearHits();
  tft.fillScreen(kBg);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, kBg);
  tft.drawString("Heart rate strap", 4, 2, 4);
  tft.setTextColor(kLabel, kBg);
  tft.drawString(fit("Now: " + current + "   (wear it so it advertises)", 312, 2), 4, 30, 2);
  int16_t y = 50;
  for (size_t i = 0; i < n && i < 5; i++) {
    tft.fillRoundRect(2, y, 316, 26, 4, 0x2104);
    tft.setTextColor(TFT_WHITE, 0x2104);
    tft.setTextDatum(ML_DATUM);
    tft.drawString(fit(rows[i].name, rows[i].connectable ? 240 : 210, 2), 8, y + 13, 2);
    tft.setTextDatum(MR_DATUM);
    if (rows[i].connectable) {
      tft.drawString(String(rows[i].rssi) + " dBm", 312, y + 13, 2);
    } else {
      // A watch: broadcast off, or another app (QZ, Zwift) has it.
      tft.setTextColor(kAmber, 0x2104);
      tft.drawString("busy or off", 312, y + 13, 2);
    }
    addHit(2, y, 316, 26, kHrRow0 + i);
    y += 28;
  }
  if (n == 0) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(kLabel, kBg);
    tft.drawString("Scanning...", kScreenW / 2, 110, 4);
  }
  const Button b[] = {{"None", kHrNone, kRed}, {"Back", kBack, kGrey}};
  buttonRow(b, 2);
}

// ---------------------------------------------------------------------------

void runBegin(const RunView& v, const Plan::Workout* wk, const Plan::Zones& zones) {
  clearHits();
  s_run = RunCache();
  s_wk = wk;
  s_zones = zones;
  tft.fillScreen(kBg);

  if (wk != nullptr && !s_chartReady) {
    s_chart.setColorDepth(16);
    s_chartReady = s_chart.createSprite(kChartW, kChartH) != nullptr;
    if (!s_chartReady) Serial.println("[ui] no memory for the chart sprite");
  }

  // Big number captions.
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(kLabel, kBg);
  tft.drawString("km/h", 4, 68, 2);
  tft.drawString("bpm", 166, 68, 2);
  tft.drawFastVLine(160, 68, 50, 0x2104);

  cellLabel(0, kRow1Y, "KM");
  cellLabel(1, kRow1Y, "TIME");
  cellLabel(2, kRow1Y, "INCL%");
  if (v.workout) {
    cellLabel(0, kRow2Y, "LEFT");
    cellLabel(1, kRow2Y, "LEFT m");
    cellLabel(2, kRow2Y, "NEXT");
  } else {
    cellLabel(0, kRow2Y, "PACE");
    cellLabel(1, kRow2Y, "AVG");
    cellLabel(2, kRow2Y, "KCAL");
  }
  tft.drawFastHLine(0, kRow1Y - 2, kScreenW, 0x2104);
  tft.drawFastHLine(0, kRow2Y - 2, kScreenW, 0x2104);

  if (!v.workout) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(0x8010, kBg);
    tft.drawString("FREE RUN", kScreenW / 2, kChartY + kChartH / 2, 4);
  }
  runUpdate(v);
}

void runUpdate(const RunView& v) {
  // Title row: link chips, name, step counter, clock.
  if (s_run.tm != (int)v.treadmill) {
    chip(2, "TM", v.treadmill);
    s_run.tm = v.treadmill;
  }
  const int hrState = v.hrExpected ? (int)v.hrStrap : 2;
  if (s_run.hr != hrState) {
    if (v.hrExpected) {
      chip(34, "HR", v.hrStrap);
    } else {
      tft.fillRect(34, 2, 30, 17, kBg);
    }
    s_run.hr = hrState;
  }
  String status = v.title;
  uint16_t statusColor = TFT_WHITE;
  if (v.alert.length()) {
    status = v.alert;
    statusColor = TFT_RED;
  }
  if (v.mode == RunMode::Paused) {
    status = "PAUSED";
    statusColor = kAmber;
  }
  if (v.mode == RunMode::Countdown) {
    status = "Starting...";
    statusColor = TFT_WHITE;
  }
  field(fTitle, fit(status, 150, 2), 68, 3, TL_DATUM, 2, statusColor, 156);
  String step = v.workout && v.step >= 0 ? String(v.step + 1) + "/" + String(v.steps) : "";
  if (v.finished) step = "done";
  field(fStep, step, 270, 3, TR_DATUM, 2, kLabel, 44);
  field(fClock, v.clock, 318, 3, TR_DATUM, 2, TFT_WHITE, 44);

  // Chart, once a second; it blinks for the last 5 s before the pace changes.
  if (s_wk != nullptr && s_chartReady) {
    const int second = (int)v.timelineS;
    const bool blank = paceChangeSoon(v) && ((millis() / 400) & 1);
    if (second != s_run.chartSecond || blank != s_run.chartBlank) {
      s_run.chartSecond = second;
      s_run.chartBlank = blank;
      if (blank) {
        s_chart.fillSprite(kBg);
      } else {
        Chart::draw(s_chart, 0, 0, kChartW, kChartH, *s_wk, s_zones, v.timelineS);
      }
      s_chart.pushSprite(kChartX, kChartY);
    }
  } else if (s_wk != nullptr && s_run.chartSecond == -2) {
    s_run.chartSecond = -1;
    Chart::draw(tft, kChartX, kChartY, kChartW, kChartH, *s_wk, s_zones, -1);
  }

  // Speed and heart rate.
  char buf[24];
  if (v.mode == RunMode::Countdown) {
    field(fSpeed, String(v.countdown), 156, 94, MR_DATUM, 7, kAmber, 112);
  } else {
    snprintf(buf, sizeof(buf), "%.1f", v.speedKmh);
    field(fSpeed, buf, 156, 94, MR_DATUM, 7, TFT_WHITE, 112);
  }
  // Target under the caption, left of the digits (which start at x 44).
  String target, targetLabel;
  uint16_t targetColor = kLabel;
  if (v.targetKmh > 0 && (v.mode == RunMode::Running || v.mode == RunMode::Ready)) {
    snprintf(buf, sizeof(buf), "%.1f", v.targetKmh);
    target = buf;
    targetLabel = v.overridden ? "man." : "goal";
    if (v.overridden) targetColor = kAmber;
  }
  field(fTargetLabel, targetLabel, 4, 88, TL_DATUM, 2, targetColor, 38);
  field(fTarget, target, 4, 104, TL_DATUM, 2, targetColor, 38);
  field(fHr, v.hr ? String(v.hr) : String("--"), 312, 94, MR_DATUM, 7, hrColor(v.hrZone), 118);

  // Row 1
  snprintf(buf, sizeof(buf), "%.2f", v.distanceKm);
  cellValue(fDist, 0, kRow1Y, buf, TFT_WHITE);
  cellValue(fTime, 1, kRow1Y, formatDuration(v.movingS), TFT_WHITE);
  snprintf(buf, sizeof(buf), "%.1f", v.inclinePct);
  cellValue(fIncl, 2, kRow1Y, buf, TFT_WHITE);

  // Row 2
  if (v.workout) {
    if (v.step >= 0 && !v.finished) {
      cellValue(fRow2a, 0, kRow2Y, formatDuration((uint32_t)lroundf(v.remainingS)),
                v.remainingSEstimated ? kDim : TFT_WHITE);
      cellValue(fRow2b, 1, kRow2Y, String((int)lroundf(v.remainingM)), v.remainingMEstimated ? kDim : TFT_WHITE);
      if (v.nextKmh > 0) {
        snprintf(buf, sizeof(buf), "%.1f", v.nextKmh);
        cellValue(fRow2c, 2, kRow2Y, buf, Chart::speedColor(v.nextKmh, s_zones, 0));
      } else {
        cellValue(fRow2c, 2, kRow2Y, v.nextKmh == 0 ? "free" : "end", kLabel);
      }
    } else {
      cellValue(fRow2a, 0, kRow2Y, "-", kLabel);
      cellValue(fRow2b, 1, kRow2Y, "-", kLabel);
      cellValue(fRow2c, 2, kRow2Y, "-", kLabel);
    }
  } else {
    cellValue(fRow2a, 0, kRow2Y, formatPace(v.paceSecPerKm), TFT_WHITE);
    cellValue(fRow2b, 1, kRow2Y, formatPace(avgPace(v)), TFT_WHITE);
    cellValue(fRow2c, 2, kRow2Y, String(v.kcal), TFT_WHITE);
  }

  drawRunButtons(v);
  // Row 3 (after the bar, which clears it on a mode change).
  if (v.workout && v.mode == RunMode::Running) {
    cellValue(fRow3a, 0, kRow3Y, formatPace(v.paceSecPerKm), TFT_WHITE);
    cellValue(fRow3b, 1, kRow3Y, String(v.kcal), TFT_WHITE);
  }
}

void runEnd() {
  if (s_chartReady) {
    s_chart.deleteSprite();
    s_chartReady = false;
  }
  s_wk = nullptr;
}

void summary(const String& t, const Log::Summary& s, bool canKeepRunning) {
  clearHits();
  title(fit(t, 310, 4));
  const Log::Stats& st = s.total;
  struct Row {
    const char* label;
    String value;
  };
  char dist[16];
  snprintf(dist, sizeof(dist), "%.2f km", st.distanceM() / 1000.0f);
  const float pace = st.distanceM() > 10 ? st.timerS / (st.distanceM() / 1000.0f) : 0;
  const Row rows[] = {
      {"Distance", dist},
      {"Time", formatDuration(st.timerS)},
      {"Avg pace", formatPace(pace) + " /km"},
      {"Heart rate", st.hrCount ? String(st.avgHr()) + " avg, " + String(st.hrMax) + " max" : String("-")},
      {"Energy", String(st.kcal()) + " kcal"},
      {"Climb", String((int)lroundf(st.ascentM)) + " m"},
  };
  for (int i = 0; i < 6; i++) {
    const int16_t y = 40 + i * 24;
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(kLabel, kBg);
    tft.drawString(rows[i].label, 16, y + 4, 2);
    tft.setTextColor(TFT_WHITE, kBg);
    tft.drawString(rows[i].value, 120, y, 4);
  }
  if (canKeepRunning) {
    const Button b[] = {{"Discard", kDiscard, kRed}, {"Keep going", kKeepRunning, kBlue}, {"Upload", kUpload, kGreen}};
    buttonRow(b, 3);
  } else {
    const Button b[] = {{"Discard", kDiscard, kRed}, {"Upload", kUpload, kGreen}};
    buttonRow(b, 2);
  }
}

}  // namespace Ui
