#!/usr/bin/env python3
"""Analyze XInput gameplay traces as controller-behavior QA data.

This tool compares valid controller trajectories and translation behavior. It is
intended for first-party input-quality and false-positive analysis; it does not
attempt to clone hardware identity or tune a live bridge to evade classification.

Input files use the CSV schema produced by scripts/capture_xinput.py.

Examples:
    py scripts/analyze_gameplay_statistics.py controller.csv bridge.csv
    py scripts/analyze_gameplay_statistics.py controller.csv bridge.csv --output report.json
"""
from __future__ import annotations

import argparse
import itertools
import json
import math
import statistics
from pathlib import Path

from compare_input_traces import read_trace

AXIS_MAX = 32767.0
STICKS = {
    "left": ("lx", "ly"),
    "right": ("rx", "ry"),
}


def percentile(values: list[float], q: float) -> float | None:
    if not values:
        return None
    ordered = sorted(values)
    index = max(0, min(len(ordered) - 1, math.ceil(q * len(ordered)) - 1))
    return ordered[index]


def summary(values: list[float]) -> dict:
    return {
        "count": len(values),
        "p05": round(percentile(values, 0.05), 4) if values else None,
        "p50": round(percentile(values, 0.50), 4) if values else None,
        "p95": round(percentile(values, 0.95), 4) if values else None,
        "p99": round(percentile(values, 0.99), 4) if values else None,
        "mean": round(statistics.fmean(values), 4) if values else None,
        "std": round(statistics.pstdev(values), 4) if len(values) > 1 else 0.0 if values else None,
        "min": round(min(values), 4) if values else None,
        "max": round(max(values), 4) if values else None,
    }


def radius_percent(x: int, y: int) -> float:
    return math.hypot(float(x), float(y)) * 100.0 / AXIS_MAX


def angle_deg(x: int, y: int) -> float | None:
    if x == 0 and y == 0:
        return None
    return math.degrees(math.atan2(float(x), float(y))) % 360.0


def angular_delta(right: float, left: float) -> float:
    return (right - left + 180.0) % 360.0 - 180.0


def distance_to_step(angle: float, step: float) -> float:
    nearest = round(angle / step) * step
    return abs(angular_delta(angle, nearest % 360.0))


def histogram(values: list[float], low: float, high: float, bins: int) -> list[float]:
    counts = [0] * bins
    if not values:
        return [0.0] * bins
    width = (high - low) / bins
    for value in values:
        clipped = min(high - 1e-12, max(low, value))
        index = int((clipped - low) / width)
        counts[min(bins - 1, max(0, index))] += 1
    total = sum(counts)
    return [count / total for count in counts]


def js_divergence(p: list[float], q: list[float]) -> float:
    if len(p) != len(q):
        raise ValueError("histograms must have the same length")
    m = [(a + b) / 2.0 for a, b in zip(p, q)]

    def kl(a: list[float], b: list[float]) -> float:
        total = 0.0
        for av, bv in zip(a, b):
            if av > 0 and bv > 0:
                total += av * math.log2(av / bv)
        return total

    return (kl(p, m) + kl(q, m)) / 2.0


def quantile(values: list[float], q: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    position = q * (len(ordered) - 1)
    left = int(math.floor(position))
    right = int(math.ceil(position))
    if left == right:
        return ordered[left]
    fraction = position - left
    return ordered[left] * (1.0 - fraction) + ordered[right] * fraction


def wasserstein_quantile(a: list[float], b: list[float], points: int = 101) -> float:
    if not a or not b:
        return 0.0
    return statistics.fmean(
        abs(quantile(a, i / (points - 1)) - quantile(b, i / (points - 1)))
        for i in range(points)
    )


def entropy_bits(counts: dict[tuple[int, int], int]) -> float:
    total = sum(counts.values())
    if not total:
        return 0.0
    result = 0.0
    for count in counts.values():
        p = count / total
        result -= p * math.log2(p)
    return result


def autocorrelation(values: list[float], lag: int) -> float | None:
    if lag <= 0 or len(values) <= lag + 2:
        return None
    a = values[:-lag]
    b = values[lag:]
    mean_a = statistics.fmean(a)
    mean_b = statistics.fmean(b)
    numerator = sum((x - mean_a) * (y - mean_b) for x, y in zip(a, b))
    denom_a = math.sqrt(sum((x - mean_a) ** 2 for x in a))
    denom_b = math.sqrt(sum((y - mean_b) ** 2 for y in b))
    if denom_a <= 1e-12 or denom_b <= 1e-12:
        return 0.0
    return numerator / (denom_a * denom_b)


def median_interval_ms(rows: list[dict[str, int | None]]) -> float:
    deltas = [
        (right["time_ns"] - left["time_ns"]) / 1_000_000.0
        for left, right in zip(rows, rows[1:])
        if right["time_ns"] > left["time_ns"]
    ]
    return statistics.median(deltas) if deltas else 1.0


def analyze_stick(rows: list[dict[str, int | None]], xkey: str, ykey: str) -> dict:
    connected = [row for row in rows if row["connected"]]
    samples = []
    for row in connected:
        x = int(row[xkey])
        y = int(row[ykey])
        radius = radius_percent(x, y)
        samples.append({
            "time_ns": int(row["time_ns"]),
            "x": x,
            "y": y,
            "radius": radius,
            "angle": angle_deg(x, y),
        })

    radii = [sample["radius"] for sample in samples]
    active = [sample for sample in samples if sample["radius"] >= 5.0]
    active_angles = [float(sample["angle"]) for sample in active if sample["angle"] is not None]

    radial_velocity: list[float] = []
    angular_velocity: list[float] = []
    vector_velocity: list[tuple[float, float]] = []
    velocity_times: list[float] = []
    previous = None
    for sample in samples:
        if previous is None:
            previous = sample
            continue
        dt = (sample["time_ns"] - previous["time_ns"]) / 1_000_000_000.0
        if dt <= 0 or dt > 0.100:
            previous = sample
            continue
        radial_velocity.append((sample["radius"] - previous["radius"]) / dt)
        vx = ((sample["x"] - previous["x"]) / AXIS_MAX) / dt
        vy = ((sample["y"] - previous["y"]) / AXIS_MAX) / dt
        vector_velocity.append((vx, vy))
        velocity_times.append(dt)
        if (
            sample["radius"] >= 5.0
            and previous["radius"] >= 5.0
            and sample["angle"] is not None
            and previous["angle"] is not None
        ):
            angular_velocity.append(
                angular_delta(float(sample["angle"]), float(previous["angle"])) / dt
            )
        previous = sample

    vector_speed = [math.hypot(vx, vy) for vx, vy in vector_velocity]

    acceleration_vectors: list[tuple[float, float]] = []
    acceleration_times: list[float] = []
    for i in range(1, len(vector_velocity)):
        dt = (velocity_times[i] + velocity_times[i - 1]) / 2.0
        if dt > 0:
            acceleration_vectors.append((
                (vector_velocity[i][0] - vector_velocity[i - 1][0]) / dt,
                (vector_velocity[i][1] - vector_velocity[i - 1][1]) / dt,
            ))
            acceleration_times.append(dt)
    vector_acceleration = [
        math.hypot(ax, ay) for ax, ay in acceleration_vectors
    ]

    jerk_vectors: list[tuple[float, float]] = []
    for i in range(1, len(acceleration_vectors)):
        dt = (acceleration_times[i] + acceleration_times[i - 1]) / 2.0
        if dt > 0:
            jerk_vectors.append((
                (acceleration_vectors[i][0] - acceleration_vectors[i - 1][0]) / dt,
                (acceleration_vectors[i][1] - acceleration_vectors[i - 1][1]) / dt,
            ))
    vector_jerk = [math.hypot(jx, jy) for jx, jy in jerk_vectors]

    reversals = {}
    for key in ("x", "y"):
        count = 0
        last_sign = 0
        for sample in samples:
            value = sample[key] / AXIS_MAX
            sign = 1 if value >= 0.05 else -1 if value <= -0.05 else 0
            if sign and last_sign and sign != last_sign:
                count += 1
            if sign:
                last_sign = sign
        reversals[key] = count

    transitions: dict[tuple[int, int], int] = {}
    last_state = None
    for sample in samples:
        if sample["radius"] < 5.0 or sample["angle"] is None:
            state = 0
        else:
            sector = int(((float(sample["angle"]) + 22.5) % 360.0) // 45.0)
            radius_bin = min(3, int(min(99.999, sample["radius"]) // 25.0))
            state = 1 + sector * 4 + radius_bin
        if last_state is not None and state != last_state:
            transitions[(last_state, state)] = transitions.get((last_state, state), 0) + 1
        last_state = state

    interval_ms = median_interval_ms(connected)
    x_series = [sample["x"] / AXIS_MAX for sample in samples]
    y_series = [sample["y"] / AXIS_MAX for sample in samples]
    ac = {}
    for lag_ms in (100, 250, 500, 750, 1000):
        lag = max(1, round(lag_ms / max(interval_ms, 0.001)))
        xcorr = autocorrelation(x_series, lag)
        ycorr = autocorrelation(y_series, lag)
        values = [value for value in (xcorr, ycorr) if value is not None]
        ac[str(lag_ms)] = round(statistics.fmean(values), 5) if values else None

    duration_min = (
        (samples[-1]["time_ns"] - samples[0]["time_ns"]) / 60_000_000_000.0
        if len(samples) > 1 else 0.0
    )

    spoke = {}
    cardinal = {}
    for tolerance in (2.0, 5.0, 10.0):
        spoke[str(int(tolerance))] = round(
            sum(distance_to_step(angle, 45.0) <= tolerance for angle in active_angles)
            / len(active_angles), 5
        ) if active_angles else 0.0
        cardinal[str(int(tolerance))] = round(
            sum(distance_to_step(angle, 90.0) <= tolerance for angle in active_angles)
            / len(active_angles), 5
        ) if active_angles else 0.0

    return {
        "samples": len(samples),
        "active_fraction": round(len(active) / len(samples), 5) if samples else 0.0,
        "center_dwell_fraction": round(
            sum(radius < 5.0 for radius in radii) / len(radii), 5
        ) if radii else 0.0,
        "outer_dwell_fraction": round(
            sum(radius >= 95.0 for radius in radii) / len(radii), 5
        ) if radii else 0.0,
        "radius_percent": summary(radii),
        "eight_spoke_concentration": spoke,
        "cardinal_concentration": cardinal,
        "radial_velocity_percent_s": summary(radial_velocity),
        "angular_velocity_deg_s": summary(angular_velocity),
        "vector_speed_full_stick_s": summary(vector_speed),
        "vector_acceleration_full_stick_s2": summary(vector_acceleration),
        "vector_jerk_full_stick_s3": summary(vector_jerk),
        "axis_reversals": reversals,
        "axis_reversals_per_minute": {
            key: round(value / duration_min, 3) if duration_min > 0 else 0.0
            for key, value in reversals.items()
        },
        "transition_entropy_bits": round(entropy_bits(transitions), 5),
        "autocorrelation": ac,
        "_radius_hist": histogram(radii, 0.0, 105.0, 21),
        "_angle_hist": histogram(active_angles, 0.0, 360.0, 36),
        "_radii": radii,
        "_speed_hist": histogram(vector_speed, 0.0, max(20.0, percentile(vector_speed, 0.99) or 20.0), 32),
        "_accel_hist": histogram(vector_acceleration, 0.0, max(100.0, percentile(vector_acceleration, 0.99) or 100.0), 32),
        "_speeds": vector_speed,
        "_accelerations": vector_acceleration,
    }


def analyze_trace(path: Path) -> dict:
    rows = read_trace(path)
    return {
        "source": str(path),
        "duration_ms": round((rows[-1]["time_ns"] - rows[0]["time_ns"]) / 1_000_000.0, 3),
        "left": analyze_stick(rows, *STICKS["left"]),
        "right": analyze_stick(rows, *STICKS["right"]),
    }


def public_report(report: dict) -> dict:
    result = json.loads(json.dumps(report))
    for stick in ("left", "right"):
        result[stick].pop("_radius_hist", None)
        result[stick].pop("_angle_hist", None)
        result[stick].pop("_radii", None)
        result[stick].pop("_speed_hist", None)
        result[stick].pop("_accel_hist", None)
        result[stick].pop("_speeds", None)
        result[stick].pop("_accelerations", None)
    return result


def compare(left: dict, right: dict) -> dict:
    result = {}
    for stick in ("left", "right"):
        a = left[stick]
        b = right[stick]
        result[stick] = {
            "radius_js_divergence_bits": round(
                js_divergence(a["_radius_hist"], b["_radius_hist"]), 6
            ),
            "angle_js_divergence_bits": round(
                js_divergence(a["_angle_hist"], b["_angle_hist"]), 6
            ),
            "radius_wasserstein_percent": round(
                wasserstein_quantile(a["_radii"], b["_radii"]), 4
            ),
            "speed_wasserstein_full_stick_s": round(
                wasserstein_quantile(a["_speeds"], b["_speeds"]), 4
            ),
            "acceleration_wasserstein_full_stick_s2": round(
                wasserstein_quantile(a["_accelerations"], b["_accelerations"]), 4
            ),
            "eight_spoke_5deg_difference": round(
                b["eight_spoke_concentration"]["5"]
                - a["eight_spoke_concentration"]["5"], 5
            ),
            "transition_entropy_difference_bits": round(
                b["transition_entropy_bits"] - a["transition_entropy_bits"], 5
            ),
        }
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("traces", nargs="+", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    reports = {str(path): analyze_trace(path) for path in args.traces}
    comparisons = {}
    for first, second in itertools.combinations(reports, 2):
        comparisons[f"{first} :: {second}"] = compare(reports[first], reports[second])

    result = {
        "traces": {name: public_report(report) for name, report in reports.items()},
        "comparisons": comparisons,
        "interpretation": (
            "Distances describe behavioral differences between traces, not hardware identity. "
            "Use multiple genuine-controller sessions as an envelope before calling a candidate "
            "trace unusual, and do not optimize a live translator solely to minimize these distances."
        ),
    }
    rendered = json.dumps(result, indent=2)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered + "\n", encoding="utf-8")
        print(f"Wrote {args.output}")
    else:
        print(rendered)


if __name__ == "__main__":
    main()
