#!/usr/bin/env python3
"""Measure API-visible left-stick physics from controlled XInput captures.

This tool is for first-party controller QA. It summarizes real-controller traces
so firmware tuning can be based on measured behavior instead of guessed values.

Examples:
    py scripts/analyze_stick_physics.py idle.csv --scenario idle
    py scripts/analyze_stick_physics.py run-holds.csv --scenario hold
    py scripts/analyze_stick_physics.py press-release.csv --scenario press-release
    py scripts/analyze_stick_physics.py outer-sweep.csv --scenario sweep
    py scripts/analyze_stick_physics.py turns.csv --scenario turn
"""
from __future__ import annotations

import argparse
import json
import math
import statistics
from pathlib import Path

from compare_input_traces import read_trace

AXIS_MAX = 32767.0
DIRECTIONS = (
    "forward", "forward-right", "right", "back-right",
    "back", "back-left", "left", "forward-left",
)


def percentile(values: list[float], q: float) -> float | None:
    if not values:
        return None
    ordered = sorted(values)
    index = max(0, min(len(ordered) - 1, math.ceil(q * len(ordered)) - 1))
    return ordered[index]


def rounded(value: float | None, digits: int = 3) -> float | None:
    return None if value is None else round(value, digits)


def radius_percent(x: int, y: int) -> float:
    return math.hypot(float(x), float(y)) * 100.0 / AXIS_MAX


def angle_deg(x: int, y: int) -> float | None:
    if x == 0 and y == 0:
        return None
    # XInput sThumbLY is positive toward the top/forward direction.
    # Report forward as 0 degrees and right as 90 degrees.
    return math.degrees(math.atan2(float(x), float(y))) % 360.0


def shortest_angle_delta(right: float, left: float) -> float:
    return (right - left + 180.0) % 360.0 - 180.0


def circular_stats(angles: list[float]) -> tuple[float | None, float | None]:
    if not angles:
        return None, None
    radians = [math.radians(value) for value in angles]
    mean_sin = statistics.fmean(math.sin(value) for value in radians)
    mean_cos = statistics.fmean(math.cos(value) for value in radians)
    mean = math.degrees(math.atan2(mean_sin, mean_cos)) % 360.0
    resultant = min(1.0, math.hypot(mean_sin, mean_cos))
    if resultant <= 1e-12:
        return mean, 180.0
    std = math.degrees(math.sqrt(max(0.0, -2.0 * math.log(resultant))))
    return mean, std


def extract_samples(rows: list[dict[str, int | None]]) -> list[dict[str, float | int]]:
    samples: list[dict[str, float | int]] = []
    for row in rows:
        if not row["connected"]:
            continue
        x = int(row["lx"])
        y = int(row["ly"])
        samples.append({
            "time_ns": int(row["time_ns"]),
            "x": x,
            "y": y,
            "radius": radius_percent(x, y),
            "angle": angle_deg(x, y),
        })
    if not samples:
        raise ValueError("trace contains no connected XInput samples")
    return samples


def summarize_values(values: list[float]) -> dict:
    return {
        "count": len(values),
        "min": rounded(min(values) if values else None),
        "p05": rounded(percentile(values, 0.05)),
        "p50": rounded(percentile(values, 0.50)),
        "p95": rounded(percentile(values, 0.95)),
        "p99": rounded(percentile(values, 0.99)),
        "max": rounded(max(values) if values else None),
        "mean": rounded(statistics.fmean(values) if values else None),
        "std": rounded(statistics.pstdev(values) if len(values) > 1 else 0.0 if values else None),
    }


def active_runs(samples: list[dict[str, float | int]], threshold: float) -> list[tuple[int, int]]:
    runs: list[tuple[int, int]] = []
    start: int | None = None
    for index, sample in enumerate(samples):
        active = float(sample["radius"]) >= threshold
        if active and start is None:
            start = index
        elif not active and start is not None:
            runs.append((start, index - 1))
            start = None
    if start is not None:
        runs.append((start, len(samples) - 1))
    return runs


def duration_ms(samples: list[dict[str, float | int]], start: int, end: int) -> float:
    return (int(samples[end]["time_ns"]) - int(samples[start]["time_ns"])) / 1_000_000.0


def analyze_idle(samples: list[dict[str, float | int]]) -> dict:
    xs = [float(sample["x"]) for sample in samples]
    ys = [float(sample["y"]) for sample in samples]
    radii = [float(sample["radius"]) for sample in samples]
    p99 = percentile(radii, 0.99) or 0.0
    return {
        "scenario": "idle",
        "center_x_raw": summarize_values(xs),
        "center_y_raw": summarize_values(ys),
        "center_radius_percent": summarize_values(radii),
        "recommendations": {
            "minimum_safe_inner_deadzone_percent": round(min(20.0, p99 + 0.25), 2),
        },
        "interpretation": (
            "Use the center-radius p99 as a noise floor, not as proof of sensor resolution. "
            "Repeat after controller warm-up and after reconnecting."
        ),
    }


def trim_run(samples: list[dict[str, float | int]], start: int, end: int,
             trim_fraction: float = 0.20) -> tuple[int, int]:
    if end <= start:
        return start, end
    start_t = int(samples[start]["time_ns"])
    end_t = int(samples[end]["time_ns"])
    span = end_t - start_t
    low = start_t + int(span * trim_fraction)
    high = end_t - int(span * trim_fraction)
    left = start
    right = end
    while left < end and int(samples[left]["time_ns"]) < low:
        left += 1
    while right > left and int(samples[right]["time_ns"]) > high:
        right -= 1
    return left, right


def analyze_hold(samples: list[dict[str, float | int]],
                 active_threshold: float = 15.0,
                 min_hold_ms: float = 500.0) -> dict:
    holds = []
    for start, end in active_runs(samples, active_threshold):
        if duration_ms(samples, start, end) < min_hold_ms:
            continue
        steady_start, steady_end = trim_run(samples, start, end)
        steady = samples[steady_start:steady_end + 1]
        radii = [float(sample["radius"]) for sample in steady]
        angles = [
            float(sample["angle"]) for sample in steady
            if sample["angle"] is not None
        ]
        mean_angle, angle_std = circular_stats(angles)
        p05 = percentile(radii, 0.05)
        p95 = percentile(radii, 0.95)
        holds.append({
            "duration_ms": rounded(duration_ms(samples, start, end)),
            "radius_percent": summarize_values(radii),
            "mean_angle_deg": rounded(mean_angle),
            "angle_circular_std_deg": rounded(angle_std),
            "half_p05_p95_radius_span_percent": rounded(
                ((p95 or 0.0) - (p05 or 0.0)) / 2.0
            ),
        })
    if not holds:
        raise ValueError("no hold segments met the active threshold/minimum duration")

    medians = [float(hold["radius_percent"]["p50"]) for hold in holds]
    radial_drifts = [float(hold["half_p05_p95_radius_span_percent"]) for hold in holds]
    angular_drifts = [
        float(hold["angle_circular_std_deg"]) for hold in holds
        if hold["angle_circular_std_deg"] is not None
    ]
    lower = percentile(medians, 0.10) or min(medians)
    upper = percentile(medians, 0.90) or max(medians)
    # XInput vector magnitude can be fractionally above 100% when both signed
    # axes are nonzero near saturation. Clamp only the profile recommendation.
    recommended_lower = max(1.0, min(100.0, lower))
    recommended_upper = max(recommended_lower, min(100.0, upper))
    held_drift = statistics.median(radial_drifts)
    return {
        "scenario": "hold",
        "hold_count": len(holds),
        "holds": holds,
        "hold_radius_medians_percent": summarize_values(medians),
        "recommendations": {
            "observed_radius_range_p10_p90_percent": [
                round(recommended_lower, 2), round(recommended_upper, 2)
            ],
            "held_radius_drift_x100": int(round(held_drift * 100.0)),
            "held_angle_circular_std_deg": rounded(
                statistics.median(angular_drifts) if angular_drifts else None
            ),
        },
        "interpretation": (
            "Capture separate comfortable-run and deliberate-walk sessions. "
            "Do not combine them into one range unless that is actually how you use the stick."
        ),
    }


def crossing_time(samples: list[dict[str, float | int]], indices: range,
                  threshold: float, at_or_above: bool) -> int | None:
    for index in indices:
        value = float(samples[index]["radius"])
        if (value >= threshold) == at_or_above:
            return int(samples[index]["time_ns"])
    return None


def analyze_press_release(samples: list[dict[str, float | int]],
                          active_threshold: float = 5.0,
                          primary_threshold: float = 70.0,
                          min_primary_hold_ms: float = 300.0,
                          rebound_threshold: float = 5.0) -> dict:
    # Require a sustained high-radius hold so short release/rebound lobes are
    # not misclassified as fresh intentional presses.
    primary_holds = [
        (start, end)
        for start, end in active_runs(samples, primary_threshold)
        if duration_ms(samples, start, end) >= min_primary_hold_ms
    ]
    if not primary_holds:
        raise ValueError("no sustained primary press/release cycles were found")

    cycles = []
    for hold_index, (hold_start, hold_end) in enumerate(primary_holds):
        previous_limit = primary_holds[hold_index - 1][1] + 1 if hold_index else 0
        next_limit = (
            primary_holds[hold_index + 1][0] - 1
            if hold_index + 1 < len(primary_holds)
            else len(samples) - 1
        )

        press_start = hold_start
        for index in range(hold_start, previous_limit, -1):
            if float(samples[index - 1]["radius"]) < active_threshold:
                press_start = index
                break

        peak_index = max(
            range(press_start, hold_end + 1),
            key=lambda index: float(samples[index]["radius"]),
        )
        peak = float(samples[peak_index]["radius"])
        rise10 = crossing_time(
            samples, range(press_start, peak_index + 1), peak * 0.10, True
        )
        rise90 = crossing_time(
            samples, range(press_start, peak_index + 1), peak * 0.90, True
        )
        attack_ms = (
            (rise90 - rise10) / 1_000_000.0
            if rise10 is not None and rise90 is not None and rise90 >= rise10
            else None
        )

        fall90_index = next(
            (
                index for index in range(hold_end, hold_start - 1, -1)
                if float(samples[index]["radius"]) >= peak * 0.90
            ),
            None,
        )
        fall90 = (
            int(samples[fall90_index]["time_ns"])
            if fall90_index is not None else None
        )
        fall10 = None
        if fall90_index is not None:
            for index in range(fall90_index + 1, next_limit + 1):
                if float(samples[index]["radius"]) < peak * 0.10:
                    fall10 = int(samples[index]["time_ns"])
                    break
        release_ms = (
            (fall10 - fall90) / 1_000_000.0
            if fall90 is not None and fall10 is not None and fall10 >= fall90
            else None
        )

        hold_end_time = int(samples[hold_end]["time_ns"])
        release_reference_time = fall90 if fall90 is not None else hold_end_time
        direction_window = [
            sample
            for sample in samples[hold_start:hold_end + 1]
            if hold_end_time - int(sample["time_ns"]) <= 200_000_000
        ]
        mean_x = statistics.fmean(float(sample["x"]) for sample in direction_window)
        mean_y = statistics.fmean(float(sample["y"]) for sample in direction_window)
        direction_mag = math.hypot(mean_x, mean_y)

        opposite_peak = None
        opposite_peak_ms = None
        return_peak = None
        return_peak_ms = None
        if direction_mag > 1.0 and hold_end < next_limit:
            unit_x = mean_x / direction_mag
            unit_y = mean_y / direction_mag
            projection = []
            for index in range(hold_end + 1, next_limit + 1):
                elapsed_ms = (
                    int(samples[index]["time_ns"]) - release_reference_time
                ) / 1_000_000.0
                if elapsed_ms > 150.0:
                    break
                signed = (
                    float(samples[index]["x"]) * unit_x
                    + float(samples[index]["y"]) * unit_y
                ) * 100.0 / AXIS_MAX
                projection.append((elapsed_ms, signed))

            crossing = next(
                (position for position, point in enumerate(projection)
                 if point[1] <= -rebound_threshold),
                None,
            )
            if crossing is not None:
                position = crossing
                opposite_lobe = []
                while position < len(projection) and projection[position][1] <= 0.0:
                    opposite_lobe.append(projection[position])
                    position += 1
                if opposite_lobe:
                    point = min(opposite_lobe, key=lambda item: item[1])
                    opposite_peak = abs(point[1])
                    opposite_peak_ms = point[0]

                same_lobe = []
                while position < len(projection) and projection[position][1] >= 0.0:
                    same_lobe.append(projection[position])
                    position += 1
                if same_lobe:
                    point = max(same_lobe, key=lambda item: item[1])
                    return_peak = point[1]
                    return_peak_ms = point[0]

        cycles.append({
            "peak_radius_percent": rounded(peak),
            "primary_hold_ms": rounded(duration_ms(samples, hold_start, hold_end)),
            "attack_10_to_90_ms": rounded(attack_ms),
            "release_90_to_10_ms": rounded(release_ms),
            "first_opposite_rebound_percent": rounded(opposite_peak),
            "first_opposite_rebound_peak_ms": rounded(opposite_peak_ms),
            "first_return_rebound_percent": rounded(return_peak),
            "first_return_rebound_peak_ms": rounded(return_peak_ms),
        })

    attacks = [
        float(cycle["attack_10_to_90_ms"])
        for cycle in cycles if cycle["attack_10_to_90_ms"] is not None
    ]
    releases = [
        float(cycle["release_90_to_10_ms"])
        for cycle in cycles if cycle["release_90_to_10_ms"] is not None
    ]
    opposite_rebounds = [
        float(cycle["first_opposite_rebound_percent"])
        for cycle in cycles if cycle["first_opposite_rebound_percent"] is not None
    ]
    opposite_times = [
        float(cycle["first_opposite_rebound_peak_ms"])
        for cycle in cycles if cycle["first_opposite_rebound_peak_ms"] is not None
    ]

    return {
        "scenario": "press-release",
        "cycle_count": len(cycles),
        "cycles": cycles,
        "attack_10_to_90_ms": summarize_values(attacks),
        "release_90_to_10_ms": summarize_values(releases),
        "first_opposite_rebound_percent": summarize_values(opposite_rebounds),
        "first_opposite_rebound_peak_ms": summarize_values(opposite_times),
        "recommendations": {
            "measured_attack_ms_p50": rounded(
                statistics.median(attacks) if attacks else None
            ),
            "measured_release_ms_p50": rounded(
                statistics.median(releases) if releases else None
            ),
        },
        "interpretation": (
            "Primary presses require a sustained high-radius hold so short spring "
            "rebound lobes are not counted as new presses. Rebound amplitude includes "
            "both the controller mechanism and how the thumb was released; repeat "
            "hands-off and thumb-guided releases before modeling it. Timings are "
            "Windows-observed XInput motion, not USB endpoint latency."
        ),
    }


def axis_step_summary(values: list[int]) -> dict:
    unique = sorted(set(values))
    steps = [
        right - left
        for left, right in zip(unique, unique[1:])
        if right > left
    ]
    return {
        "observed_unique_values": len(unique),
        "minimum_nonzero_step_raw": min(steps) if steps else None,
        "median_nonzero_step_raw": rounded(statistics.median(steps) if steps else None),
    }


def analyze_opening(samples: list[dict[str, float | int]],
                    active_threshold: float = 15.0,
                    min_hold_ms: float = 700.0,
                    opening_window_ms: float = 400.0) -> dict:
    cycles = []
    for start, end in active_runs(samples, active_threshold):
        if duration_ms(samples, start, end) < min_hold_ms:
            continue
        steady_start, steady_end = trim_run(samples, start, end, 0.25)
        steady_angles = [
            float(sample["angle"])
            for sample in samples[steady_start:steady_end + 1]
            if sample["angle"] is not None and float(sample["radius"]) >= 20.0
        ]
        steady_angle, _ = circular_stats(steady_angles)
        if steady_angle is None:
            continue

        start_time = int(samples[start]["time_ns"])
        opening_points = []
        for index in range(start, end + 1):
            sample = samples[index]
            elapsed_ms = (int(sample["time_ns"]) - start_time) / 1_000_000.0
            if elapsed_ms > opening_window_ms:
                break
            if float(sample["radius"]) < 20.0 or sample["angle"] is None:
                continue
            error = abs(shortest_angle_delta(float(sample["angle"]), steady_angle))
            opening_points.append((index, elapsed_ms, error))
        if not opening_points:
            continue

        peak_position = max(range(len(opening_points)), key=lambda i: opening_points[i][2])
        peak_error = opening_points[peak_position][2]
        settle_threshold = max(0.5, peak_error * 0.20)
        settle_ms = None
        for position in range(peak_position, len(opening_points)):
            _, elapsed_ms, error = opening_points[position]
            if error > settle_threshold:
                continue
            horizon = elapsed_ms + 100.0
            following = [
                point[2] for point in opening_points[position:]
                if point[1] <= horizon
            ]
            if following and max(following) <= settle_threshold:
                settle_ms = elapsed_ms
                break

        cycles.append({
            "steady_angle_deg": rounded(steady_angle),
            "opening_peak_error_deg": rounded(peak_error),
            "settle_to_20pct_ms": rounded(settle_ms),
        })

    if not cycles:
        raise ValueError("no opening segments met the hold/angle requirements")

    peaks = [float(cycle["opening_peak_error_deg"]) for cycle in cycles]
    settles = [
        float(cycle["settle_to_20pct_ms"])
        for cycle in cycles if cycle["settle_to_20pct_ms"] is not None
    ]
    p90_peak = percentile(peaks, 0.90) or max(peaks)
    settle_median = statistics.median(settles) if settles else None
    recommended_settle = (
        int(round(max(200.0, min(2000.0, settle_median)) / 50.0) * 50)
        if settle_median is not None else None
    )
    return {
        "scenario": "opening",
        "cycle_count": len(cycles),
        "cycles": cycles,
        "opening_peak_error_deg": summarize_values(peaks),
        "settle_to_20pct_ms": summarize_values(settles),
        "recommendations": {
            "wasd_opening_variation_x100_p90": min(1600, int(round(p90_peak * 100.0))),
            "wasd_settle_ms_p50": recommended_settle,
        },
        "interpretation": (
            "Opening error is measured relative to each hold's later steady heading and ignores "
            "very small radii where direction is poorly defined. It includes thumb motion and "
            "the controller/XInput path, so repeat many presses before using the recommendation."
        ),
    }


def analyze_sweep(samples: list[dict[str, float | int]],
                  active_threshold: float = 30.0) -> dict:
    bins: dict[str, list[float]] = {name: [] for name in DIRECTIONS}
    for sample in samples:
        radius = float(sample["radius"])
        angle = sample["angle"]
        if radius < active_threshold or angle is None:
            continue
        index = int(round(float(angle) / 45.0)) % 8
        bins[DIRECTIONS[index]].append(radius)

    sectors = {
        name: summarize_values(values)
        for name, values in bins.items()
        if values
    }
    outer = [
        float(summary["p95"])
        for summary in sectors.values()
        if summary["p95"] is not None
    ]
    if len(outer) < 4:
        raise ValueError("sweep did not cover enough directions")

    return {
        "scenario": "sweep",
        "sectors": sectors,
        "outer_radius_p95_percent": summarize_values(outer),
        "outer_shape_asymmetry_percent": rounded(max(outer) - min(outer)),
        "axis_step_observation": {
            "lx": axis_step_summary([int(sample["x"]) for sample in samples]),
            "ly": axis_step_summary([int(sample["y"]) for sample in samples]),
        },
        "interpretation": (
            "A slow outer-edge circle reveals direction-dependent saturation or gate shape. "
            "The observed axis-step summary can reveal coarse API-visible quantization, but "
            "it is not a direct measurement of sensor ADC resolution. Large asymmetry should "
            "be measured repeatedly before modeling it."
        ),
    }


def analyze_turn(samples: list[dict[str, float | int]],
                 active_threshold: float = 30.0,
                 steady_dps: float = 30.0,
                 turn_dps: float = 120.0) -> dict:
    steady_radii: list[float] = []
    turning_radii: list[float] = []
    angular_speeds: list[float] = []

    previous = None
    for sample in samples:
        if float(sample["radius"]) < active_threshold or sample["angle"] is None:
            previous = None
            continue
        if previous is None:
            previous = sample
            continue

        dt = (int(sample["time_ns"]) - int(previous["time_ns"])) / 1_000_000_000.0
        if dt <= 0.0002 or dt > 0.100:
            previous = sample
            continue
        speed = abs(shortest_angle_delta(float(sample["angle"]),
                                         float(previous["angle"]))) / dt
        angular_speeds.append(speed)
        radius = (float(sample["radius"]) + float(previous["radius"])) / 2.0
        if speed <= steady_dps:
            steady_radii.append(radius)
        elif speed >= turn_dps:
            turning_radii.append(radius)
        previous = sample

    if not steady_radii or not turning_radii:
        raise ValueError(
            "turn capture needs both steady holds and clear direction changes"
        )

    steady = statistics.median(steady_radii)
    turning = statistics.median(turning_radii)
    pull_in = max(0.0, steady - turning)
    suggested = int(round(min(25.0, pull_in)))
    return {
        "scenario": "turn",
        "angular_speed_deg_s": summarize_values(angular_speeds),
        "steady_radius_percent": summarize_values(steady_radii),
        "turning_radius_percent": summarize_values(turning_radii),
        "measured_turn_pull_in_percentage_points": rounded(pull_in),
        "recommendations": {
            "APP_WASD_TURN_PULL_IN_PERCENT": suggested,
        },
        "interpretation": (
            "The recommendation compares radius during fast heading changes with radius "
            "during steady holds. Leave firmware pull-in at 0 if repeated captures do not "
            "show a consistent positive difference."
        ),
    }


ANALYZERS = {
    "idle": analyze_idle,
    "hold": analyze_hold,
    "press-release": analyze_press_release,
    "opening": analyze_opening,
    "sweep": analyze_sweep,
    "turn": analyze_turn,
}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--scenario", choices=ANALYZERS, required=True)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    rows = read_trace(args.trace)
    samples = extract_samples(rows)
    report = ANALYZERS[args.scenario](samples)
    report["source"] = str(args.trace)
    report["caveat"] = (
        "XInput exposes Windows-observed controller state. Use these measurements "
        "to tune an owned test device, not to infer hardware identity."
    )
    rendered = json.dumps(report, indent=2)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered + "\n", encoding="utf-8")
        print(f"Wrote {args.output}")
    else:
        print(rendered)


if __name__ == "__main__":
    main()
