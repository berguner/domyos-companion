# Domyos Companion: technical notes

## Layout

```
lib/core/src/            pure C++, unit-tested on the host (pio test -e native)
  DomyosProtocol.*       frames, checksum, status parsing (from QZ domyostreadmill.cpp)
  Workout.*              intervals.icu workout_doc -> flat steps; pace/HR zones
  Runner.*               step progression, ramps, overrides, remaining time/distance
  SpeedSync.*            commanded vs reported speed: console key vs lost command
  ActivityLog.*          on-flash recording format + summary
  FitWriter.*            minimal FIT activity encoder
src/
  main.cpp               screens + run state machine (loop task, core 1)
  ble/BleManager.*       BLE task: scan, connect/reconnect, treadmill write queue
  ble/Registry.*         devices heard while scanning
  ble/HeartRate.*        0x180D client
  ble/Telemetry.*        live readings shared between tasks (portMUX)
  domyos/Treadmill.*     Domyos client: init, 200 ms poll, start/stop/speed
  net/Wifi.*             station/AP, mDNS domyos.local, NTP
  net/Https.*            TLS (one session at a time), JSON GET, form POST, multipart
  net/Intervals.*        events?resolve=true, sport-settings/Run, activity upload
  net/Strava.*           OAuth code exchange, token refresh, upload + poll
  net/Jobs.*             job task (core 0): fetch day, uploads
  net/SetupServer.*      web setup page
  record/Storage.*       LittleFS: .rec / .fit / .json per run
  record/SdCard.*        optional microSD: run archive, treadmill debug log
  record/DebugLog.h      Dbg::printf / Dbg::frame (Serial + card, any task)
  store/Settings.*       NVS: global + prof0..prof3
  ui/Ui.*, WorkoutChart.*  TFT_eSPI screens, interval bar chart
  ui/SoftTouch.*         XPT2046 over bit-banged SPI (frees VSPI for the card)
tools/                   fitcheck.py, make_root_certs.py
```

## Domyos protocol

From `qdomyos-zwift/src/devices/domyostreadmill/domyostreadmill.cpp`; the
unit tests check the frames against QZ's bytes.

**BLE**
- Service `49535343-fe7d-4ae5-8fa9-9fafd205e455`, write `…-8841-…`,
  notify `…-1e4d-…`.
- Discovery: the name starts with `Domyos` and the device does not advertise
  FTMS `0x1826`.

**Frames**
- Checksum: the last byte is the 8-bit sum of all earlier bytes.
- Frames longer than 20 bytes go out as 20 bytes plus a tail. The queue waits
  for a reply (any notification whose length is not 20, 300 ms timeout) after
  the tail.

**On connect:** `f0c801b9 f0c9b9 f0a393 f0a494 f0a595 f0ab9b f0c403b7`, each
waiting for a reply.

**Start:** the connect frames, then:
1. speed/incline frame
2. `f0cb…` (27 bytes)
3. `f0ad…0005…01ff ffff94` (start at 0.5 km/h)
4. `f0cb…` (27 bytes)
5. speed/incline frame

This is QZ's `btinit(true)` with "sync start" off.

**Stop:** `f0c800b8`.

**Speed/incline frame:** 23 bytes, `f0 ad ff ff SS SS ff … II II … cks`.
- Speed is km/h × 10, big-endian, at bytes 4-5.
- Incline is % × 10, big-endian, at bytes 13-14, in 0.5 steps.
- Speed and incline are always sent together.

**Poll** (every 200 ms):
- `f0ac9c` (no-op), with a display frame every 6th tick.
- Nothing is written while a split status frame is half-received. QZ waits
  forever for the tail; here the wait gives up after 600 ms.

**Display frame:** 27 bytes.

| Byte(s) | Content |
|---|---|
| 3-4 | mm:ss (hh:mm past 99:59) |
| 7-8 | kcal |
| 12 | HR |
| 16 | incline × 10 |
| 20 | speed × 10 |
| 23-24 | distance km × 10 |

This is QZ's "Fix distance on display" layout, computed in 16 bits so values
don't wrap.

**Status:** 26 bytes, `f0 bc`. The T900 splits it into 20 + 6 bytes, which
are joined back together.
- speed = `b[7]/10`
- incline = `(b2<<8|b3)`, then −1000 (or −65512 if above 10000), ÷10,
  clamped at ≥ 0
- console key = `b[22]`: 06 start, 07 stop (per QZ). The T900C tested here
  leaves it at 00 for every key (Start, Stop, +/-, presets), so console use
  shows up only as speed changes.
- `f0 bd` (23 bytes) is the reply to a speed/incline command and echoes the
  speed; it is not a key event.

**Distance and climb** are integrated from the reported speed and incline,
the same way QZ does it.

**Link loss:** the belt keeps running when the BLE link drops. The run
pauses (`[run] treadmill link lost`). Telemetry speed reads 0 from the drop
until the new link's first status frame; if that shows the belt moving, the
run resumes without a tap and without the start sequence. If the belt
stopped, the run stays paused.
- A different belt speed at that point is not taken as a console change: the
  reconnect drops any command not yet sent, the belt may still be getting to
  the last one, and console keys aren't seen while the link is down. In a
  workout step with a speed, the step's speed and incline are sent again
  (`[run] belt at X after the link came back: back to Y`). In a free run or
  a step without a speed, the belt's speed is kept.
- Finish while the link is down: the belt is still running, so a stop is
  queued. `Treadmill::connect()` drops a queued start or speed but keeps a
  stop, and the summary screen keeps the treadmill wanted, so the stop goes
  out once the link is back. Turning the radio off drops it.
- A link that stays up while the status frames stop is dropped after
  `kStatusSilenceMs` (5 s, `[tread] no status for N ms`), so the run pauses
  and reconnects as above. The longest gap in a 30-minute log was 1.3 s,
  during the start sequence.
- The status assembler is reset before subscribing, so the first
  notifications of a new link never meet a reset in progress.

**Scanning** (`ble/BleManager.cpp`):
- The scan only runs while the treadmill or the strap is missing, or the
  strap picker is open, and is paused around each connect.
- The controller reports each device once per scan. Scans therefore run in
  5 s slices, so a device that went quiet and came back (the treadmill after
  a dropped link, a watch whose broadcast was switched on) is heard again
  within `Registry::kRecentMs` (15 s), which a connect needs.
- Only connectable advertisers are tried. A connect blocks the BLE task, and
  with it the treadmill polling, for up to the 8 s timeout. A Garmin watch
  advertises the heart rate service non-connectably while its broadcast is
  off or another app holds it; the picker shows it as "busy or off".

## Workouts

`GET /api/v1/athlete/{id}/events?oldest=D&newest=D&category=WORKOUT&resolve=true`

Only events of type Run/VirtualRun are used. In `workout_doc.steps`:
- **`distance` present:** a distance step. Its `duration` is only an estimate,
  used for the chart.
- **No `distance`:** a timed step (`duration` in s).
- **`_pace.value`:** the absolute target in m/s, even when the plan was written
  as a % of threshold.
- **`ramp: true`:** the ramp ends are `_pace.start` / `_pace.end`.
- **`reps` + nested `steps`:** unrolled.

The runner advances:
- timed steps on **moving** time, so a pause doesn't eat the interval;
- distance steps on distance covered since the step began.

Overshoot carries into the next step. Speed targets are rounded to 0.1 km/h.

**Incline:** intervals.icu steps carry no incline, so they leave it alone
(`Step::incline < 0`). A step with an incline sets it once, when the step
starts; the screen and console buttons can change it after that. The
built-in diagnostic workout (`Plan::diagnosticWorkout`) and `.zwo` files with
an `Incline` attribute use it.

**`.zwo` files** (`lib/core/src/Zwo.*`, a small hand-written XML scanner, no
XML library):
- `<sportType>` must contain `run`; `<durationType>distance` makes every
  `Duration` a distance in metres.
- Speed = Power × reference speed (`3600 / pace`), as QZ's `speedFromPace`.
  The reference is the profile's race pace for the step's `pace` index:
  0 = mile, 1 = 5 km, 2 = 10 km, 3 = half, 4 = marathon. No `pace`, or
  another value, uses the profile's default pace (half marathon, QZ's
  default `pace_default`).
- A pace left empty is derived from the set pace nearest in distance (by
  distance ratio, ties to the shorter) with Riegel:
  `pace₂ = pace₁ × (d₂/d₁)^0.06`.
- NVS keys per profile: `pacemile`, `pace5k`, `pace10k`, `pacehalf`,
  `pacemar` (s/km, 0 = not set), `pacedef` (index).
- The preview shows the paces the file uses, e.g. `5k 5:00  HM ~5:30`; `~`
  marks a derived one.
- SteadyState (`Power`, or `PowerLow`, or `Speed` in m/s), IntervalsT
  (unrolled into on/off steps), Ramp/Warmup/Cooldown (PowerLow at the start,
  PowerHigh at the end, either way), FreeRide/MaxEffort (no target).
- `Incline`: a fraction up to 0.40, otherwise % (QZ's rule).
- Checked against a library of 54 running `.zwo` files (the 50 bike files
  in it are refused). The step counts and distances match the same
  workouts as intervals.icu resolves them.
- Library: `SdCard::listDir` of `/workouts/...`, folders first, at most 64
  entries per folder, 5 per page. The list is freed when the library is left.
  A file is read whole (at most 32 KB) and parsed into the run's workout.

**Manual overrides:**
- Speed and incline are only changed on the console (the screen has no
  buttons for them). A console speed change holds until the next step.
- Console +/- is detected by `SpeedSync`. The reported speed must settle (2 s
  unchanged) at a value that is neither what was commanded nor what it was
  before, and only after the 2.5 s command grace period. Then it becomes the
  step's override.
- A command that the belt ignores (speed stays where it was) is resent up to
  twice, but only while the commanded speed has not been reported yet. Once
  it has, any later change is the runner's own, even one that ends up next to
  the old speed (e.g. a preset and a few - presses).

**Zones:** `GET /api/v1/athlete/{id}/sport-settings/Run` → `threshold_pace`
(m/s), `pace_zones` (upper bounds, % of threshold speed) and `hr_zones`. They
are cached per profile in NVS, so the chart still has its colours offline.

## Recording and FIT

`/runs/<unix start>.rec`:
- an 84-byte header (start, event id, UTC offset, profile, name);
- then 20-byte entries, one sample per second of moving time;
- plus lap (step end), timer stop/start (pause) and end markers.

The file is flushed every 10 samples and at every marker, so a power cut loses
at most 10 s.

**FIT file**, written when the run is saved:
- **file_id:** activity, manufacturer Decathlon (310), product 1, as QZ writes
  for Domyos.
- **records:** distance, enhanced_speed/speed, enhanced_altitude (climb from
  incline), grade, heart rate.
- **events:** timer start / stop_all at pauses.
- **laps:** one per workout step.
- **session:** running / **virtual_activity** (Strava → "Virtual Run"), with
  totals.
- **activity.**

The encoder makes two passes (measure, then write) because the header holds
the data size.

## Uploads

**intervals.icu**
- `POST /api/v1/athlete/{id}/activities?name=…&external_id=…&paired_event_id=…`
- multipart `file`, Basic auth `API_KEY:<key>`, User-Agent
  `domyos-companion/1.0` (Cloudflare blocks default agents).

**Strava**
- Connect: `/strava/connect` makes a random 64-bit `state` (RAM only) and
  redirects to Strava's authorize page. The callback, or a pasted callback
  URL, is accepted only with that state, and uses it up. A restart in between
  means pressing Connect again.
- Tokens: refresh when they expire within 5 minutes, then save the rotated
  refresh token.
- Upload: `POST /api/v3/uploads` (`data_type=fit`, `name`, `external_id`,
  `file`).
- Then poll `GET /uploads/{id}` every 5 s for up to a minute. "duplicate of"
  counts as success.

**Setup page requests**
- Every handler is wrapped by `guarded()`:
  - The `Host` header must be `domyos.local` or the device's IP, which stops
    DNS rebinding. In access point mode other hosts are redirected to the
    portal instead.
  - A POST whose `Origin` header names another site is refused (403), which
    stops cross-site forms.
- Stored secrets (API key, Strava secret and tokens, Wi-Fi password) are never
  written into a page.

**Retries**
- An upload that cannot have reached the server whole (HTTPClient errors
  -1..-4: no connection, headers or file not fully sent) is retried at once,
  up to 3 attempts, 5 s and 10 s apart. Each failed attempt goes to the upload
  log.
- Network errors, 401, 408 and 429 then stay *pending* and are retried on the
  next boot or from the web page.
- Other 4xx errors are marked *failed*.
- The FIT file is opened by `Https::postMultipart` itself, right before the
  request. A handle opened earlier by the caller came back unusable after a
  Strava token refresh (`seek` failed with EBADF), so only the multipart
  header was sent and the upload timed out.

**TLS**
- Roots in `src/net/RootCerts.h`, as an ESP-IDF certificate bundle
  (`setCACertBundle`): GTS R1-R4, GlobalSign Root CA and R3, ISRG X1/X2,
  GoDaddy G2, Starfield G2, DigiCert, Baltimore, Amazon, USERTrust, SSL.com.
  The bundle stays in flash; only the root that signed the chain is read.
  (`setCACert` with PEMs parses every root into the heap on each connection.)
- The bundle verifier checks the topmost certificate the server sends against
  its issuer. intervals.icu sends GTS Root R4 cross-signed by GlobalSign Root
  CA, so that root must stay in the list.

**Memory**
- There is no PSRAM, and the core's mbedtls has fixed 16 KB in and out
  buffers: one HTTPS request needs about 55 KB of heap, with two 17 KB blocks.
- Measured on the board, Wi-Fi + web server + mDNS (+ OTA, since removed) took about 72 KB,
  the SD card mount about 20 KB (3 open files, 4 KB each).
- So the NimBLE stack (about 26 KB) only runs while something needs it:
  connecting, the run, the HR strap picker. The BLE task starts it, and stops
  it 5 s after nothing is wanted, or at once on `releaseAll()`.
- HTTPS runs on the jobs task (12 KB stack), which waits up to 3 s for the BLE
  stack to stop first. The setup page's Test and Strava connect hand their
  requests to it with `Jobs::call()`; the loop task's 8 KB stack is too small.
- The debug-log ring (16 KB) is allocated only while a log is open (a run,
  Wi-Fi off).
- With all that, about 83 KB is free before a request and about 22 KB at its
  lowest. Boot logs `[heap] free, largest block`; any failed allocation logs
  `[heap] alloc of N failed`.
- Wi-Fi is off during a run.

## Flash layout

`partitions.csv`, 4 MB. There is no OTA: updates go over USB.

| Partition | Size | Use |
|---|---|---|
| nvs | 20 KB | settings |
| app0 (factory) | 1.94 MB | firmware (about 1.57 MB) |
| coredump | 64 KB | the last crash (see Crashes) |
| spiffs | 1.94 MB | LittleFS recordings |

Changing the `spiffs` line moves LittleFS, which is then formatted on the
next boot (`LittleFS.begin(true)`); NVS stays where it is, so settings
survive. The core dump area was taken from the end of `app0`, so adding it
left LittleFS where it was.

**Space** (`record/Storage.cpp`, `Config.h`):
- `Storage::prune()` runs at boot (before anything is written) and after
  uploads. It deletes the oldest fully-uploaded runs until `kMinFreeBytes`
  (512 KB) is free, room for a 3-hour run (recording + FIT about 2.5 KB a
  minute).
- Nothing writes below `kFsFloorBytes` (32 KB free). This LittleFS crashes
  with a divide by zero in `lfs_alloc` when a write finds the partition
  completely full, instead of returning an error. Once that happened, every
  boot crashed again while logging the restart to `/upload.log`.
- A recording only starts with 64 KB free above the floor, about 40
  minutes of it; otherwise the run screen doesn't open and the device says
  the flash is full. It checks free space once a minute (measuring walks the
  whole filesystem) and stops with 12 KB above the floor left, so the run's
  `.json` and its upload log line still fit when it is saved. The title row
  then shows *Flash full: not saving*. `Storage::recording()` stays true
  until the run is finished, so the setup page and recovery still treat its
  files as the live run.
- Saving prunes first. If the `.json` still doesn't fit, the device says the
  run could not be saved; the `.rec` stays and is offered for recovery at
  the next boot. A FIT file that doesn't fit is made by a later upload.
- Strava's processing errors (`Strava::kRejected`) mark the run failed for
  Strava. Left pending, such a run would be retried at every start and never
  pruned.

## microSD card

**Buses**
- HSPI drives the display, and VSPI (pins 5/18/19/23) drives the card.
- The touch controller is read with software SPI (`SoftTouch`, pins
  25/39/32/33, about 400 kHz). It uses the same sampling, averaging and
  pressure threshold as `XPT2046_Touchscreen`, so the calibration is
  unchanged.
- This is the community's standard fix for "touch stops working when SD is
  added" on the CYD.

**Robustness** (following common ESP32/CYD advice)
- The card runs at 4 MHz, the library default; a low clock is the usual cure
  for flaky cards.
- It is mounted once at boot. There is no card-detect pin. Any card error
  disables the card until the next restart (`SD: error` on screen), and the
  device carries on without it.
- The recording stays on LittleFS, which tolerates power loss. FAT does not.
  The card only receives finished files, copied through a `.part` file and
  then renamed.
- The debug log is flushed every 2 s. A power cut loses at most that much,
  and can damage the open file.

**Debug log**
- `Dbg::frame()` and `Dbg::printf()` can be called from any task, including
  NimBLE callbacks. They push lines into a 16 KB RAM ring under a portMUX
  (allocated while the log is open).
- `SdCard::loop()` (the loop task) writes the ring to the card. All card
  access happens on the loop task.
- If the ring fills, lines are dropped and the count is noted at the end of
  the log.
- About 2 MB per hour; the newest 20 logs are kept.

## Serial log tags

| Tag | What |
|---|---|
| `[tread]` | treadmill connect, start/stop, every speed/incline command |
| `[hr]` | strap connect/disconnect |
| `[run]` | step changes, pauses, console keys, console overrides, resends |
| `[icu]` | workouts found today |
| `[zwo]` | a `.zwo` file picked from the library: steps, or why it was refused |
| `[job]` | upload progress and errors (results also go to `/upload.log` on LittleFS, about 8 KB kept, shown on the Recordings page) |
| `[ble]` | BLE stack on/off, with free heap |
| `[heap]` | free heap at boot, failed allocations |
| `[mem]` | during a run, once a minute: free heap, largest block, lowest free heap since boot, and the least stack the loop and BLE tasks have had left (bytes) |
| `[boot] reset reason` | why the last restart happened (ESP-IDF `esp_reset_reason_t`) |
| `[sd]` | card mount, archive copies, debug log open/close, card errors |
| `[wifi]` `[time]` `[fs]` | network, clock, flash |
| `[touch] raw x,y` | touch calibration (adjust `kTouch*` in `Config.h`) |

## Crashes

After a crash (panic), a watchdog reset or a brownout, the next boot writes a
line to `/upload.log` (shown on the Recordings page), for example
`restarted after a crash (panic), core dump saved (21924 bytes), firmware
173f101`. A panic also saves a core dump to the `coredump` partition, where it
stays until the next crash overwrites it.

**Reading it** (with the board on USB, from the project folder):

```sh
esptool.py --chip esp32 --port /dev/ttyUSB0 read_flash 0x200000 0x10000 core.bin
pip install esp-coredump   # needs xtensa-esp32-elf-gdb on PATH
esp-coredump info_corefile --core core.bin --core-format raw <firmware.elf>
```

The ELF must be the one that was running. The panic message on serial shows
the first 16 hex digits of its SHA-256 (`ELF file SHA256: ...`). Keep a copy
of `.pio/build/cyd2usb/firmware.elf` for each build you put on the device.

**USB serial commands** (115200 baud, one per line, not during a run):

| Command | Prints |
|---|---|
| `logs` | the SD card's debug logs, newest first |
| `log <name>` | one of them, between `---begin` and `---end` lines |
| `flashlog` | `/upload.log` |
| `stack` | the least stack the loop and BLE tasks have had left |

Setting DTR/RTS when opening the port can reset the board. Open it with
pyserial's defaults, wait a moment, then send.

## First run checklist

Safety key clipped on; stand on the side rails, not on the belt.

1. `pio device monitor`. Pick a profile, then **Free run**. Expect
   `[ble] on`, `[tread] ready` and the TM chip turning green.
2. Set the profile's free-run speed to about 2 km/h on the setup page. Press
   **START**. After the countdown the belt should start, and the console
   should show time / kcal / distance / HR.
3. Press +/- on the console. A `[run] console set` line should appear once
   the speed settles.
4. Press the console's Stop key. The belt stops and the screen shows PAUSED.
   Resume. Finish → Upload.
5. Check Strava (Virtual Run, with HR) and intervals.icu, then delete the test
   activities.
6. **Workouts → Diagnostic test** on the Today screen: the belt should follow all five steps, speed
   and incline, with a `[run] step` line for each. Watch that the ramp slows
   the belt down in 0.1 km/h steps.

If the belt never starts, compare the `[tread]` log with a QZ debug log of the
same treadmill. The start sequence is the part most likely to differ between
Domyos models.
