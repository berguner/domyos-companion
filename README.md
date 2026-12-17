# Domyos Companion

A stand-alone controller for **Decathlon Domyos treadmills**, developed on the
Domyos T900C. Domyos is Decathlon's own fitness brand. It runs on a
**[Cheap Yellow Display](https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display)**
(ESP32-2432S028R), a ~€15 ESP32 board with a 2.8" touchscreen, and replaces a
phone or tablet running the **[QZ app](https://www.qzfitness.com/)**
([qdomyos-zwift](https://github.com/cagnulein/qdomyos-zwift)) for structured
treadmill runs:

1. Turn it on and tap who is running.
2. It loads today's planned run from **[intervals.icu](https://intervals.icu)**,
   or you pick a **Zwift `.zwo` workout** from the SD card, or you just run
   freely.
3. It sets the belt **speed and incline** for every interval over Bluetooth.
4. It records speed, incline, distance and heart rate from a **BLE chest
   strap**.
5. At the end the belt stops and the run is uploaded as a FIT file to
   **Strava** (as a *Virtual Run*) and to **intervals.icu** (matched to the
   planned workout).

There is no phone, no app and no cloud service of its own. Each household
member gets a profile with their own heart rate strap, intervals.icu account
and Strava connection.

<p align="center">
  <img src="docs/images/workout-running.jpg" width="360" alt="Domyos Companion on a Domyos T900C, mid-workout, above the treadmill console">
</p>

> **This is a hobby project.** It is not affiliated with Decathlon/Domyos,
> Strava, intervals.icu or QZ. It drives a machine you stand on. Keep the
> treadmill's safety key clipped on, and test it the first time standing on
> the side rails. Use it at your own risk.

## Contents

- [What you need](#what-you-need)
- [Screens](#screens)
- [Getting started](#getting-started)
- [Workouts](#workouts)
- [Coming from QZ](#coming-from-qz)
- [Recordings and uploads](#recordings-and-uploads)
- [Security and privacy](#security-and-privacy)
- [Development](#development)
- [Status and limitations](#status-and-limitations)
- [Credits](#credits)
- [License](#license)

## What you need

| | |
|---|---|
| **Board** | ESP32-2432S028R "Cheap Yellow Display", the **two-USB variant with the ST7789 panel** (micro-USB + USB-C). The single-USB ILI9341 variant needs different TFT_eSPI flags in `platformio.ini`. Pinouts, board variants and where to buy: [ESP32-Cheap-Yellow-Display](https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display). |
| **Treadmill** | A Decathlon Domyos treadmill that advertises over Bluetooth as `Domyos…` and does **not** offer FTMS. Developed and tested on the **T900C**. Others using the same protocol (QZ's `domyostreadmill` driver) will probably work. Check the speed and incline limits in `include/Config.h` first. |
| **Heart rate** | Any standard BLE heart rate strap (Polar H9/H10, Garmin HRM-Dual, Wahoo TICKR, …), or a watch that broadcasts heart rate over Bluetooth. Optional. |
| **microSD card** | Optional, FAT32. Used for the `.zwo` workout library, an archive of every run and a Bluetooth debug log. |
| **Accounts** | Optional: an [intervals.icu](https://intervals.icu) account (planned workouts, zones, upload) and a Strava account with your own free [API application](https://www.strava.com/settings/api). |
| **Software** | [PlatformIO](https://platformio.org/) (`pip install platformio`) to build and flash. |

## Screens

| Workout preview | Running | Paused | Run summary |
|---|---|---|---|
| <img src="docs/images/workout-preview.jpg" width="200" alt="Workout preview with interval bars and Back/Start buttons"> | <img src="docs/images/workout-running.jpg" width="200" alt="Workout screen during a run"> | <img src="docs/images/workout-paused.jpg" width="200" alt="Pause screen with Resume, Skip and Finish"> | <img src="docs/images/run-summary.jpg" width="200" alt="Run summary with Discard, Keep going and Upload"> |

Landscape 320×240:

```
┌───────────────────────────────────────────────┐
│[TM][HR] 5K W05 2mi Threshold     3/5   14:32  │
│ ▂▂▃▃│████████████▁▁▁  interval bars, zone colours
│ km/h             │ bpm                        │
│ goal    11.7     │       168                  │
│ 11.7             │                            │
│ KM    3.42 │ TIME  21:07 │ INCL%  1.0         │
│ LEFT  4:12 │ LEFT m  820 │ NEXT   7.5         │
│ PACE  5:08 │ KCAL    312 │    [   II   ]      │
└───────────────────────────────────────────────┘
```

- **Interval bars:** one bar per step of the workout. Width is the step's
  duration, height its speed. The colour is the runner's intervals.icu
  **pace zone** (Z1 grey, Z2 blue, Z3 green, Z4 yellow, Z5a orange, Z5b red,
  Z5c purple). Finished steps are dimmed, and a white cursor shows where you
  are. The bars blink for the last 5 seconds before the speed changes (or
  the workout ends).
- **Top row:** treadmill and HR strap status, the workout name, the step
  number and the time of day (in the time zone set on the setup page).
- **Heart rate** is coloured by the intervals.icu HR zones.
- **LEFT** shows the time and distance left in the current step. The value
  the step is measured by is white. The other is an estimate and is dimmed.
- **Speed and incline** are changed on the treadmill console (+/- or the
  preset keys). A change overrides the plan **until the next step**. The
  screen has no speed buttons, which leaves room for current **PACE** and
  **KCAL** in the bottom row.
- **Pause:** **II** stops the belt and the timer. The console's Stop key
  works too; the screen follows once the belt has stood still for 3 s. From
  the pause screen you can Resume, Skip a step, or Finish.
- **Lost connection:** if the treadmill's Bluetooth link drops, the timer
  pauses. When the link is back and the belt is still running, the run
  carries on by itself; if the belt stopped, it stays paused. In a workout
  the step's speed is set again then, so a console change made while the
  link was down is undone. Finish while the link is down, and the belt is
  stopped as soon as the link is back (or stop it on the console).
- **Free run:** shows the current pace, the average pace and kcal instead of
  the interval bars.

## Getting started

1. **Build and flash.** Connect the board's **micro-USB** port (the USB-C port
   doesn't work for flashing on this board).
   ```
   pio run -e cyd2usb -t upload
   pio device monitor        # optional: serial log
   ```
   If the board is mounted upside down, set `kDisplayFlipped = true` in
   `include/Config.h`.
2. **Wi-Fi.**
   - On first boot the device opens an access point called
     **DomyosCompanion**.
   - Join it, open `http://192.168.4.1/` and enter your home Wi-Fi. The
     device restarts and joins it.
3. **Setup page.** Open `http://domyos.local/`. The IP address shown on the
   device's **Setup** screen also works. For each profile, set:
   - **Name and weight.** Weight is used for calories.
   - **Free run start speed:** the speed the belt starts at in a free run.
   - **Race paces** (1 mile, 5 km, 10 km, half marathon, marathon, in m:ss
     per km). Only `.zwo` workouts use them; see below. One is enough.
   - **intervals.icu athlete ID and API key**, from intervals.icu → Settings
     → Developer Settings. **Test intervals.icu** checks them and also loads
     the pace and HR zones.
   - **Strava:**
     1. Create an API application at <https://www.strava.com/settings/api>.
     2. Set its *Authorization Callback Domain* to `domyos.local`. If you use
        the IP address for the setup page instead, use the IP.
     3. Paste the Client ID and Client Secret into the profile, save, and
        press **Connect Strava**.
     4. If the phone can't open `domyos.local` after you approve, copy the
        address it tried to open into the box under the button.
     5. New Strava apps may be limited to one athlete. If so, each person
        creates their own app; that's why these fields are per profile.
   - **Time zone** (under *Time*, for the whole device): pick a city from
     the list, or enter a POSIX TZ string under *Other*. Central European
     time is the default. It applies at once and sets the clock on the run
     screen, which day counts as "today" for intervals.icu, and the local
     times in the FIT file.
4. **Heart rate strap.** On the device, pick the profile and tap **HR** at
   the top right. Wear the strap so it advertises, then tap it in the list.
   A watch works too: turn on its heart rate broadcast (on Garmin watches,
   *Broadcast Heart Rate* in the wrist heart rate settings). A watch serves
   one app at a time, so close apps that may be holding it (QZ, Zwift,
   MyWhoosh, …), also in the background. Until it is free the list shows it
   as **busy or off**.
5. **Treadmill.** Nothing to set up. The first time a run starts, the device
   finds the `Domyos…` treadmill and remembers it. You can forget it on the
   setup page.

**Updating:** flash again over USB. Settings are kept. A change to the
LittleFS (`spiffs`) line of `partitions.csv` erases the stored recordings. The firmware version
(`git describe`) is shown on the device and at the bottom of the setup page.

## Workouts

The **Today** screen offers:
- **Start:** today's planned run from intervals.icu. If there are several, you
  pick one; up to three are listed.
- **Free run:** the belt starts at the profile's free-run speed; change it on
  the console.
- **Workouts:** opens the workout library:
  - **Diagnostic test (built-in, 2.5 min):** five 30 s steps that change speed
    and incline: 3 km/h 0 %, 5 km/h 2 %, 7 km/h 4 %, a ramp from 7 down to
    4 km/h at 1 %, then 3 km/h 0 %. Use it to check that the treadmill
    responds. Press **Discard** at the end unless you want it uploaded.
  - **Zwift workout files (`.zwo`)** from the SD card's `/workouts` folder, in
    as many subfolders as you like. For example:
    `/workouts/5K Plan/Week 02/W02 - Short Hills.zwo`. Tap a folder to open
    it and Back to go up. Tap a file to see its intervals, then **Start**.

**intervals.icu workouts** use the absolute pace targets intervals.icu
calculates for the athlete. Supported:
- timed steps and distance steps
- repeats (`5x`)
- ramps, including ramps that slow down

**`.zwo` files** are read the way QZ reads them:
- Only running workouts (`<sportType>run</sportType>`) are accepted; bike
  files are refused.
- `Power` is a fraction of the speed of one of the profile's **race paces**,
  as in QZ. The step's `pace` attribute picks which one: `0` = 1 mile,
  `1` = 5 km, `2` = 10 km, `3` = half marathon, `4` = marathon. For example,
  `Power="0.85" pace="1"` is 85 % of 5 km speed.
- Steps without `pace` use the profile's default pace: half marathon, like
  QZ, unless you change it on the setup page.
- You don't have to enter all five. An empty pace is worked out from the
  nearest one you entered with Riegel's formula, and the setup page shows the
  value it will use. The workout preview lists the paces a file uses; `~`
  marks a worked-out one.
- `Speed` (m/s), `Incline`, `IntervalsT`, `Ramp`/`Warmup`/`Cooldown`,
  `FreeRide` and `durationType` distance are supported.
- The upload is named after the file's `<name>`. It isn't matched to an
  intervals.icu planned workout.

Details: [docs/TECHNICAL.md](docs/TECHNICAL.md#workouts).

## Coming from QZ

| QZ setting | Here |
|---|---|
| Fix distance on display / Distance on console | Always on: the console shows kcal in the first field and distance in the second. QZ's 8-bit overflow (wrong values past 25.5 km or 255 kcal) is fixed. |
| T900 | Not needed. The console handles its own keys, and the firmware follows the speed the treadmill reports. |
| Disable HRM from machinery | Always: the console's grip HR is ignored, and only the chest strap counts. The strap's HR is also shown on the console. |
| Disable kcal / wattage from machinery | Always: kcal is calculated with QZ's formula from the profile weight. No power is written to the FIT file. |
| Strava virtual activity tag | Always: the FIT session is `running / virtual_activity`, so Strava files it as a *Virtual Run*. |

Workout behaviour that differs from QZ:
- intervals.icu repeats (`5x`) are unrolled at the correct pace.
- Ramps that slow down really do slow down.
- Distance steps work.
- The belt stops when the workout ends, so you don't need a closing walk step
  as a stopper.

## Recordings and uploads

- Runs are recorded on the board's internal flash (1.9 MB). An hour takes
  about 90 KB plus a FIT file of about the same size. At every boot and after
  every upload, the oldest runs that have been uploaded are deleted until
  512 KB is free, room for a 3-hour run. Runs that aren't uploaded yet are
  never deleted. If they ever fill the flash, a run doesn't start: the
  screen says the flash is full. If it fills during a run, the title row
  shows *Flash full: not saving* in red and what was recorded until then is
  saved. Uploading the waiting runs (they go at the next start with Wi-Fi)
  makes room again.
- A file Strava refuses while processing it is marked failed rather than
  retried at every start; **Recordings** on the setup page can retry it.
- If the connection drops before an upload is fully sent, it is retried right
  away, up to three times. If Wi-Fi or an upload still fails, the run stays
  queued. It is retried on the next boot, or from **Recordings** on the setup
  page. There you can also download FIT files and delete runs.
- The **Upload log** at the bottom of *Recordings* keeps one line per upload
  attempt (time, service, result or full error, free memory), so a failure
  can be looked into without a PC attached.
- Runs go only to the services that are set up for the runner: without a
  Strava connection, Strava is simply skipped.
- If power is lost mid-run, the next boot offers to save what was recorded.
- The clock is set over Wi-Fi. A run recorded before the board has had Wi-Fi
  since power-on gets its date when Wi-Fi connects as the run is saved.
  If it can't, the run stays on the device (downloadable under
  *Recordings*) and isn't uploaded.
- **microSD card (optional):** every saved run's `.fit` and `.rec` are also
  copied to `/runs` on the card, so they are kept and can be read on a PC.
- **Treadmill debug log:** turn it on under *microSD card* on the setup page.
  Every Bluetooth frame of each run, plus the log lines, is then written to
  `/debug` on the card. Useful when trying a treadmill model that hasn't been
  tested yet.
- `python3 tools/fitcheck.py run.fit` decodes a FIT file. It needs
  `pip install fitdecode`.

## Security and privacy

The device stores your API keys and Strava tokens. Here is what that means.

- **Where your data goes:** only to `intervals.icu` and `www.strava.com` over
  HTTPS, plus NTP time servers. Certificates are checked against root CAs
  built into the firmware (`src/net/RootCerts.h`). There is no telemetry,
  no other server, and nothing is shared with the author.
- **The setup page has no password.** It is plain HTTP, and anyone on your
  Wi-Fi can open it. Use it on a home network you trust.
  - It **never shows stored secrets**: the intervals.icu API key, Strava
    client secret, Strava tokens and Wi-Fi password can be replaced but not
    read back.
  - It can still change settings, delete recordings and download FIT files.
    FIT files contain heart rate, but no GPS.
- **Protection against other websites:**
  - Requests must be addressed to `domyos.local` or the device's IP, which
    blocks DNS rebinding.
  - Forms sent from another site are refused.
  - **Connect Strava** uses a one-time random `state`, so a link made by
    someone else can't connect their Strava account to your profile.
- **The setup access point (`DomyosCompanion`) is open, with no Wi-Fi
  password.** It only runs when no Wi-Fi is configured, or when you start it
  from the device's Setup screen.
- **Secrets are stored unencrypted** in the ESP32's flash. Anyone with the
  board and a USB cable can read them. Before you give a board away, erase it
  with `pio run -e cyd2usb -t erase`, and revoke the intervals.icu key and the
  Strava app's access.
- **Strava:** you use your own API application, so its client secret never
  leaves your device. Uploads ask for the `activity:write,activity:read`
  scopes only.
- The SD card debug log holds treadmill and heart rate frames and log lines.
  It doesn't contain credentials.

Found a security problem? Please report it privately with GitHub's *Report a
vulnerability* button on the Security tab, rather than in a public issue.

## Development

- `pio test -e native` runs the host unit tests:
  - Domyos protocol frames, checked against QZ's bytes
  - workout parsing of real intervals.icu events (`test/fixtures`) and of
    `.zwo` files
  - the interval runner
  - detection of console overrides
  - the FIT encoder
- Set `FIT_OUT=/path/run.fit` to keep the FIT file the tests write, for
  `tools/fitcheck.py`.
- `python3 tools/make_root_certs.py > src/net/RootCerts.h` refreshes the
  trusted root CAs. It needs `pip install certifi cryptography`.
- How it works (Bluetooth protocol, memory budget, uploads, flash layout, log
  tags) and the first-run checklist: [docs/TECHNICAL.md](docs/TECHNICAL.md).

The ESP32 has no PSRAM, and an HTTPS connection needs about 55 KB of heap.
Bluetooth is therefore only started when it is needed, and HTTPS runs on its
own task. Keep that in mind before adding features; see *Memory* in the
technical notes.

## Status and limitations

- **Works on a Domyos T900C:**
  - treadmill control (speed and incline)
  - heart rate strap
  - intervals.icu download and upload
  - Strava upload
  - the SD card
- **Not yet confirmed on real hardware:** the `.zwo` library (it is covered by
  unit tests).
- Only one treadmill model has been tested. Speed is capped at 18 km/h and
  incline at 0-10 % (`include/Config.h`); adjust these for your model.
- The display and touch settings are for the two-USB ST7789 CYD.
- The interface is in English. Units are metric: km/h, km and min/km.

## Credits

- **[QZ](https://www.qzfitness.com/)
  ([qdomyos-zwift](https://github.com/cagnulein/qdomyos-zwift))** by Roberto
  Viola is the reference for the Domyos Bluetooth protocol (start sequence,
  frames, checksums), the calorie formula and how `.zwo` running workouts are
  played. This project wouldn't exist without it. If you want Zwift, a phone
  or tablet app, or support for many more machines, use QZ.
- **[ESP32-Cheap-Yellow-Display](https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display)**
  by Brian Lough and the community documents the board: pins, touch, SD card
  and display variants.
- Libraries:
  [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino),
  [TFT_eSPI](https://github.com/Bodmer/TFT_eSPI) and
  [ArduinoJson](https://arduinojson.org/).

## License

[GPL-3.0](LICENSE), the same license as QZ, from which the treadmill protocol
is derived.
