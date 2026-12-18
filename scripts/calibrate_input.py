#!/usr/bin/env python3
"""Summarize APP_DEBUG_INPUT_TELEMETRY output.

Examples:
  idf.py monitor | python3 scripts/calibrate_input.py
  python3 scripts/calibrate_input.py monitor.log

The firmware emits one "CAL ..." line every 100 ms when
CONFIG_APP_DEBUG_INPUT_TELEMETRY=y. This tool extracts those lines and prints
rolling mouse/right-stick metrics plus left-stick motion-model state when the
newer firmware fields are present.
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


def parse_cal_fields(line: str) -> dict[str, str] | None:
    if "CAL " not in line:
        return None
    return dict(FIELD_RE.findall(line.split("CAL ", 1)[1]))


def summarize_cal_lines(lines, every: int = 10, emit=print) -> dict:
    count = 0
    raw_peak = 0
    stick_peak = 0
    left_peak = 0
    sat_count = 0
    ads_count = 0
    profile = "?"

    angle_peak = 0.0
    opening_peak = 0.0
    drift_peak = 0.0
    radius_min = None
    radius_max = None
    base_radius_min = None
    base_radius_max = None
    radial_goal_peak = 0.0
    turn_pull_peak = 0.0
    physics_samples = 0
    aim_samples = 0
    aim_target_peak = 0
    aim_velocity_peak = 0.0

    for line in lines:
        fields = parse_cal_fields(line)
        if fields is None:
            continue
        try:
            raw_peak = max(raw_peak, abs(int(fields["raw_dx"])), abs(int(fields["raw_dy"])))
            stick_peak = max(stick_peak, abs(int(fields["rx"])), abs(int(fields["ry"])))
            left_peak = max(left_peak, abs(int(fields["lx"])), abs(int(fields["ly"])))
            sat_count += int(fields["sat"]) != 0
            ads_count += int(fields["ads"]) < 100
            profile = fields.get("profile", profile)
        except (KeyError, ValueError):
            continue

        try:
            angle = float(fields["var_angle"])
            opening = float(fields["open"])
            drift = float(fields["drift"])
            radius = float(fields["radius"])
            base_radius = float(fields["base_radius"])
            radial_goal = float(fields["radius_goal"])
            turn_pull = float(fields["turn_pull"])
        except (KeyError, ValueError):
            pass
        else:
            physics_samples += 1
            angle_peak = max(angle_peak, abs(angle))
            opening_peak = max(opening_peak, abs(opening))
            drift_peak = max(drift_peak, abs(drift))
            radial_goal_peak = max(radial_goal_peak, abs(radial_goal))
            turn_pull_peak = max(turn_pull_peak, abs(turn_pull))
            radius_min = radius if radius_min is None else min(radius_min, radius)
            radius_max = radius if radius_max is None else max(radius_max, radius)
            base_radius_min = (
                base_radius if base_radius_min is None else min(base_radius_min, base_radius)
            )
            base_radius_max = (
                base_radius if base_radius_max is None else max(base_radius_max, base_radius)
            )

        try:
            aim_tx = int(fields["aim_tx"])
            aim_ty = int(fields["aim_ty"])
            aim_vx = float(fields["aim_vx"])
            aim_vy = float(fields["aim_vy"])
        except (KeyError, ValueError):
            pass
        else:
            aim_samples += 1
            aim_target_peak = max(aim_target_peak, abs(aim_tx), abs(aim_ty))
            aim_velocity_peak = max(aim_velocity_peak, (aim_vx * aim_vx + aim_vy * aim_vy) ** 0.5)

        count += 1
        if count % max(every, 1) == 0:
            message = (
                f"samples={count:5d} profile={profile:<10} "
                f"raw_peak={raw_peak:6d} right_peak={stick_peak:5d}/32767 "
                f"left_peak={left_peak:5d}/32767 "
                f"saturation={100*sat_count/count:5.1f}% "
                f"ADS_samples={100*ads_count/count:5.1f}%"
            )
            if physics_samples:
                message += (
                    f" angle_peak={angle_peak:5.2f}deg "
                    f"radius={radius_min:5.1f}-{radius_max:5.1f}% "
                    f"base={base_radius_min:5.1f}-{base_radius_max:5.1f}% "
                    f"turn_pull_peak={turn_pull_peak:4.1f}%"
                )
            if aim_samples:
                message += (
                    f" aim_target_peak={aim_target_peak:5d}/32767 "
                    f"aim_velocity_peak={aim_velocity_peak:5.2f}/s"
                )
            emit(message)

    if count == 0:
        return {"samples": 0}

    result = {
        "samples": count,
        "profile": profile,
        "raw_peak": raw_peak,
        "right_stick_peak": stick_peak,
        "left_stick_peak": left_peak,
        "saturation_percent": 100 * sat_count / count,
        "ads_sample_percent": 100 * ads_count / count,
        "physics_samples": physics_samples,
        "aim_samples": aim_samples,
        "aim_target_peak": aim_target_peak,
        "aim_velocity_peak": aim_velocity_peak,
    }
    if physics_samples:
        result.update({
            "angle_peak_deg": angle_peak,
            "opening_peak_deg": opening_peak,
            "held_angle_goal_peak_deg": drift_peak,
            "radius_min_percent": radius_min,
            "radius_max_percent": radius_max,
            "base_radius_min_percent": base_radius_min,
            "base_radius_max_percent": base_radius_max,
            "held_radius_goal_peak_percent": radial_goal_peak,
            "turn_pull_peak_percent": turn_pull_peak,
        })
    return result


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("log", nargs="?", help="saved monitor log; omit to read stdin")
    ap.add_argument("--every", type=int, default=10,
                    help="print a summary every N calibration samples (default: 10)")
    args = ap.parse_args()

    result = summarize_cal_lines(lines_from(args.log), every=args.every)

    if result["samples"] == 0:
        print("No CAL lines found. Build with CONFIG_APP_DEBUG_INPUT_TELEMETRY=y.",
              file=sys.stderr)
        return 1

    final = (
        f"final: samples={result['samples']} profile={result['profile']} "
        f"raw_peak={result['raw_peak']} "
        f"right_peak={result['right_stick_peak']}/32767 "
        f"left_peak={result['left_stick_peak']}/32767 "
        f"saturation={result['saturation_percent']:.1f}%"
    )
    if result["physics_samples"]:
        final += (
            f" angle_peak={result['angle_peak_deg']:.2f}deg "
            f"opening_peak={result['opening_peak_deg']:.2f}deg "
            f"radius={result['radius_min_percent']:.1f}-{result['radius_max_percent']:.1f}% "
            f"base_radius={result['base_radius_min_percent']:.1f}-"
            f"{result['base_radius_max_percent']:.1f}% "
            f"radial_goal_peak={result['held_radius_goal_peak_percent']:.2f}% "
            f"turn_pull_peak={result['turn_pull_peak_percent']:.2f}%"
        )
    if result["aim_samples"]:
        final += (
            f" aim_target_peak={result['aim_target_peak']}/32767"
            f" aim_velocity_peak={result['aim_velocity_peak']:.2f}/s"
        )
    print(final)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
