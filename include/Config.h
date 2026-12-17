#pragma once
#include <Arduino.h>

// Age of a millis() timestamp, never negative. Timestamps are written from BLE
// callbacks on one core and read on the other, so one can sit a hair ahead of
// the reader's "now"; unsigned subtraction would turn that into ~49 days.
inline uint32_t elapsedSince(uint32_t stamp) {
  const int32_t delta = (int32_t)(millis() - stamp);
  return delta > 0 ? (uint32_t)delta : 0;
}

// ---------------------------------------------------------------------------
// Display. Landscape; set kDisplayFlipped if the board is mounted upside down.
// ---------------------------------------------------------------------------
constexpr bool kDisplayFlipped = false;
constexpr int16_t kScreenW = 320;
constexpr int16_t kScreenH = 240;

// XPT2046 touch, read in software (SoftTouch).
constexpr uint8_t kTouchSck = 25;
constexpr uint8_t kTouchMiso = 39;
constexpr uint8_t kTouchMosi = 32;
constexpr uint8_t kTouchCs = 33;
// Raw span. Watch "[touch] raw" in the serial log while tapping the corners.
constexpr int kTouchMinX = 200;
constexpr int kTouchMaxX = 3700;
constexpr int kTouchMinY = 240;
constexpr int kTouchMaxY = 3800;

// Wi-Fi transmit power. Full power (19.5 dBm) bursts brown out the CYD on
// weaker USB supplies; 11 dBm is still plenty within a home.
#define kWifiTxPower WIFI_POWER_11dBm

// microSD slot, on VSPI (touch is read in software). Slow and safe: the
// data rate is tiny and a low clock is the usual cure for flaky cards.
constexpr uint8_t kSdCs = 5;
constexpr uint8_t kSdSck = 18;
constexpr uint8_t kSdMiso = 19;
constexpr uint8_t kSdMosi = 23;
constexpr uint32_t kSdHz = 4000000;
constexpr size_t kKeepDebugLogs = 20;  // newest treadmill logs kept on the card
constexpr const char* kSdWorkoutsDir = "/workouts";  // .zwo files, in folders if you like

// Before this (Nov 2023) the clock has not been set: time() is seconds since
// power-on.
constexpr uint32_t kFirstValidUnix = 1700000000;

// ---------------------------------------------------------------------------
// Treadmill
// ---------------------------------------------------------------------------
constexpr float kMaxSpeedKmh = 18.0f;    // Domyos T900C top speed
constexpr float kMinSpeedKmh = 1.0f;
constexpr float kMaxInclinePct = 10.0f;  // T900C deck range
constexpr float kFreeRunStartKmh = 5.0f;
constexpr uint32_t kPollMs = 200;          // QZ's default poll period
constexpr uint32_t kReplyTimeoutMs = 300;  // write queue waits this long for an answer
constexpr uint32_t kIncompleteTimeoutMs = 600;
constexpr uint32_t kStatusSilenceMs = 5000;  // no status frame this long: drop the link
constexpr uint32_t kStartCountdownMs = 3000;

// ---------------------------------------------------------------------------
// Profiles and storage
// ---------------------------------------------------------------------------
constexpr int kMaxProfiles = 4;
constexpr int kDefaultProfiles = 2;
constexpr const char* kRunsDir = "/runs";
constexpr size_t kKeepRuns = 30;              // uploaded recordings kept on flash
// Prune old runs below this. A run takes about 2.5 KB a minute (recording
// plus FIT file): this leaves room for a 3-hour run, and it is checked at
// boot as well as after uploads, so a run always starts with that much free.
constexpr size_t kMinFreeBytes = 512 * 1024;
// LittleFS crashes (divide by zero in lfs_alloc) when a write finds the
// partition completely full, instead of failing. Nothing writes below this.
constexpr size_t kFsFloorBytes = 32 * 1024;

// ---------------------------------------------------------------------------
// Network
// ---------------------------------------------------------------------------
constexpr const char* kHostname = "domyos";  // http://domyos.local
constexpr const char* kApName = "DomyosCompanion";
constexpr const char* kUserAgent = "domyos-companion/1.0";  // Cloudflare blocks default agents
constexpr const char* kDefaultTz = "CET-1CEST,M3.5.0,M10.5.0/3";  // Central European Time
constexpr uint32_t kWifiConnectTimeoutMs = 15000;
constexpr uint32_t kNtpTimeoutMs = 10000;

// BLE service UUIDs
#define UUID_SVC_HEART_RATE ((uint16_t)0x180D)
#define UUID_CHR_HR_MEASUREMENT ((uint16_t)0x2A37)
#define UUID_SVC_FTMS ((uint16_t)0x1826)
