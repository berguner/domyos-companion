#!/usr/bin/env python3
"""Decode a FIT file the firmware wrote and print what Strava/intervals.icu will see.

    pip install fitdecode
    python3 tools/fitcheck.py run.fit

Exits non-zero if the CRC is bad or the session is not a running/virtual_activity.
Download recordings from the device's setup page (http://domyos.local/runs).
"""
import sys

import fitdecode


def main(path: str) -> int:
    counts = {}
    session = None
    laps = []
    records = []
    with fitdecode.FitReader(path, check_crc=fitdecode.CrcCheck.RAISE) as fit:
        for frame in fit:
            if frame.frame_type != fitdecode.FIT_FRAME_DATA:
                continue
            counts[frame.name] = counts.get(frame.name, 0) + 1
            if frame.name == "session":
                session = frame
            elif frame.name == "lap":
                laps.append(frame)
            elif frame.name == "record":
                records.append(frame)

    print("messages:", counts)
    if session is None:
        print("FAIL: no session")
        return 1

    def v(frame, name):
        return frame.get_value(name, fallback=None)

    print(f"session: sport={v(session, 'sport')} sub_sport={v(session, 'sub_sport')} "
          f"start={v(session, 'start_time')} elapsed={v(session, 'total_elapsed_time')} s "
          f"timer={v(session, 'total_timer_time')} s distance={v(session, 'total_distance')} m "
          f"avg_hr={v(session, 'avg_heart_rate')} max_hr={v(session, 'max_heart_rate')} "
          f"kcal={v(session, 'total_calories')} ascent={v(session, 'total_ascent')} m "
          f"avg_speed={v(session, 'enhanced_avg_speed')} m/s laps={v(session, 'num_laps')}")
    for i, lap in enumerate(laps):
        print(f"  lap {i}: {v(lap, 'total_timer_time')} s, {v(lap, 'total_distance')} m, "
              f"avg hr {v(lap, 'avg_heart_rate')}, avg {v(lap, 'enhanced_avg_speed')} m/s")
    if records:
        first, last = records[0], records[-1]
        print(f"records: {len(records)} from {v(first, 'timestamp')} to {v(last, 'timestamp')}, "
              f"last distance {v(last, 'distance')} m, last altitude {v(last, 'enhanced_altitude')} m")

    ok = v(session, "sport") == "running" and v(session, "sub_sport") == "virtual_activity"
    print("OK" if ok else "FAIL: expected running / virtual_activity")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
