#pragma once
// Domyos treadmill BLE protocol (T900C and siblings), transcribed from
// qdomyos-zwift src/devices/domyostreadmill/domyostreadmill.cpp.
//
// Everything here is pure: frame builders and parsers with no BLE or Arduino
// dependency, so it runs under the native unit tests.
#include <stddef.h>
#include <stdint.h>

namespace Domyos {

// Microchip "transparent UART" service.
constexpr const char* kServiceUuid = "49535343-fe7d-4ae5-8fa9-9fafd205e455";
constexpr const char* kWriteUuid = "49535343-8841-43f4-a8d4-ecbe34729bb3";
constexpr const char* kNotifyUuid = "49535343-1e4d-4bd9-ba61-23c647249616";
constexpr const char* kNamePrefix = "Domyos";

// BLE writes are at most 20 bytes; longer frames go out as 20 + tail.
constexpr size_t kChunk = 20;

// A frame plus whether the queue should wait for the treadmill's answer
// (any notification whose length is not 20) before sending the next one.
struct Frame {
  uint8_t bytes[27];
  uint8_t len;
  bool waitForReply;
};

// Last byte = 8-bit sum of all earlier bytes.
uint8_t checksum(const uint8_t* data, size_t lenWithoutChecksum);
void sealChecksum(uint8_t* frame, size_t len);

// ---- static frames ---------------------------------------------------------
extern const uint8_t kInit1[4];       // f0 c8 01 b9   speed/incline to 0
extern const uint8_t kInit2[3];       // f0 c9 b9
extern const uint8_t kInitStart[3];   // f0 a3 93
extern const uint8_t kInitStart2[3];  // f0 a4 94
extern const uint8_t kInitStart3[3];  // f0 a5 95
extern const uint8_t kInitStart4[3];  // f0 ab 9b
extern const uint8_t kInitStart5[4];  // f0 c4 03 b7
extern const uint8_t kStart8[20];     // f0 cb ... (27-byte frame, first part)
extern const uint8_t kStart9[7];      //            tail, "power on bt word"
extern const uint8_t kStart10[20];    // f0 ad ... (23-byte frame, 0.5 km/h)
extern const uint8_t kStart11[3];     //            tail, "start tape"
extern const uint8_t kStart12[20];    // f0 cb ...
extern const uint8_t kStart13[7];
extern const uint8_t kNoop[3];        // f0 ac 9c
extern const uint8_t kStop[4];        // f0 c8 00 b8

// ---- built frames ----------------------------------------------------------
constexpr size_t kSpeedInclineLen = 23;
constexpr size_t kDisplayLen = 27;

// Speed in km/h (0..22), incline in % (0..20, 0.5 steps). Both are always sent
// together; the caller passes the current value of the one not being changed.
void buildSpeedIncline(float speedKmh, float inclinePct, uint8_t out[kSpeedInclineLen]);

struct DisplayValues {
  uint32_t elapsedS = 0;
  float distanceKm = 0;
  uint16_t kcal = 0;
  uint8_t heartRate = 0;
  float inclinePct = 0;
  float speedKmh = 0;
};

// Console display frame. The two QZ settings this firmware always has on are
// "Distance on Console" (fields enabled) and "Fix Distance on Display" (fields
// swapped: kcal in bytes 7-8, distance x10 in bytes 23-24). QZ casts to uint8_t
// before shifting, which wraps distance past 25.5 km and kcal past 255; this
// does not.
void buildDisplay(const DisplayValues& v, uint8_t out[kDisplayLen]);

// ---- notifications ---------------------------------------------------------
enum class Button : uint8_t {
  None = 0,
  Start = 0x06,
  Stop = 0x07,
  SpeedUp = 0x08,
  SpeedDown = 0x09,
  FanDown = 0x0a,
  FanUp = 0x0b,
  InclineUp = 0x0c,
  InclineDown = 0x0d,
};

struct Status {
  float speedKmh = 0;
  float inclinePct = 0;
  uint8_t button = 0;  // raw byte 22
  uint8_t heartRate = 0;  // console grips; ignored ("disable HRM from machinery")
};

// True for the notifications the write queue treats as "reply received".
inline bool isReply(size_t len) { return len != 20; }

// Joins the T900's split status frames (20 + 6 for f0 bc, 20 + 7 for f0 db)
// and hands back complete 26-byte frames.
class StatusAssembler {
 public:
  // Returns true and fills `status` when `data` completes a 26-byte frame.
  bool feed(const uint8_t* data, size_t len, Status& status);
  // While true, nothing may be written (QZ's incompletePackets semaphore).
  bool incomplete() const { return m_incomplete; }

 private:
  uint8_t m_last[32] = {0};
  size_t m_lastLen = 0;
  bool m_incomplete = false;
};

bool parseStatus(const uint8_t* frame, size_t len, Status& out);

}  // namespace Domyos
