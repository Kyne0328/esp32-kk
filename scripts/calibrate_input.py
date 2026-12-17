#!/usr/bin/env python3
"""Summarize APP_DEBUG_INPUT_TELEMETRY output.

Examples:
  idf.py monitor | python3 scripts/calibrate_input.py
  python3 scripts/calibrate_input.py monitor.log

The firmware emits one "CAL ..." line every 100 ms when
CONFIG_APP_DEBUG_INPUT_TELEMETRY=y. This tool extracts those lines and prints
rolling peaks and saturation/ADS information without requiring extra packages.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

FIELD_RE = re.compile(r"(\w+)=([^\s]+)")

def lines_from(path: str | None):
    if path:
        yield from Path(path).read_text(errors="replace").splitlines()
    else:
        yield from sys.stdin

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("log", nargs="?", help="saved monitor log; omit to read stdin")
    ap.add_argument("--every", type=int, default=10,
                    help="print a summary every N calibration samples (default: 10)")
    args = ap.parse_args()

    count = 0
    raw_peak = 0
    stick_peak = 0
    sat_count = 0
    ads_count = 0
    profile = "?"

    for line in lines_from(args.log):
        if "CAL " not in line:
            continue
        fields = dict(FIELD_RE.findall(line.split("CAL ", 1)[1]))
        try:
            raw_peak = max(raw_peak, abs(int(fields["raw_dx"])), abs(int(fields["raw_dy"])))
            stick_peak = max(stick_peak, abs(int(fields["rx"])), abs(int(fields["ry"])))
            sat_count += int(fields["sat"]) != 0
            ads_count += int(fields["ads"]) < 100
            profile = fields.get("profile", profile)
        except (KeyError, ValueError):
            continue

        count += 1
        if count % max(args.every, 1) == 0:
            print(
                f"samples={count:5d} profile={profile:<10} "
                f"raw_peak={raw_peak:6d} stick_peak={stick_peak:5d}/32767 "
                f"saturation={100*sat_count/count:5.1f}% "
                f"ADS_samples={100*ads_count/count:5.1f}%"
            )

    if count == 0:
        print("No CAL lines found. Build with CONFIG_APP_DEBUG_INPUT_TELEMETRY=y.",
              file=sys.stderr)
        return 1

    print(
        f"final: samples={count} profile={profile} raw_peak={raw_peak} "
        f"stick_peak={stick_peak}/32767 saturation={100*sat_count/count:.1f}%"
    )
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
