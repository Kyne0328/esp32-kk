#!/usr/bin/env python3
"""Summarize Windows-observed XInput traces for offline compatibility QA.

The metrics characterize API-visible samples and connection behavior. They are
not proof of hardware identity or a reliable classifier of player input type.

    python scripts/compare_input_traces.py real.csv bridge.csv
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import statistics
from pathlib import Path

FIELDS = ("time_ns", "connected", "packet", "buttons", "lt", "rt", "lx", "ly", "rx", "ry")
AXES = ("lx", "ly", "rx", "ry")


def read_trace(path: Path) -> list[dict[str, int | None]]:
    with path.open(newline="", encoding="utf-8") as handle:
        reader = csv.DictReader(handle)
        if not set(FIELDS).issubset(reader.fieldnames or ()):
            raise ValueError(f"{path}: missing required CSV columns")
        rows = []
        last_time = -1
        for number, raw in enumerate(reader, 2):
            try:
                data = {
                    key: (None if key == "packet" and not raw[key] else int(raw[key]))
                    for key in FIELDS
                }
            except (TypeError, ValueError) as exc:
                raise ValueError(f"{path}:{number}: invalid integer") from exc
            if data["connected"] not in (0, 1):
                raise ValueError(f"{path}:{number}: connected must be 0 or 1")
            if data["time_ns"] <= last_time:
                raise ValueError(f"{path}:{number}: timestamps must increase")
            if data["connected"] and data["packet"] is None:
                raise ValueError(f"{path}:{number}: missing packet number")
            last_time = data["time_ns"]
            rows.append(data)
    if not rows:
        raise ValueError(f"{path}: empty trace")
    return rows


def percentile(values: list[float], proportion: float) -> float | None:
    if not values:
        return None
    ordered = sorted(values)
    # Explicit nearest-rank percentile, stable for very small traces.
    index = max(0, min(len(ordered) - 1, math.ceil(proportion * len(ordered)) - 1))
    return round(ordered[index], 3)


def summarize(rows: list[dict[str, int | None]]) -> dict:
    duration_ms = (rows[-1]["time_ns"] - rows[0]["time_ns"]) / 1_000_000
    poll_deltas = [
        (right["time_ns"] - left["time_ns"]) / 1_000_000
        for left, right in zip(rows, rows[1:])
    ]
    connected = [row for row in rows if row["connected"]]
    unavailable = len(rows) - len(connected)
    connect_events = sum(
        int(row["connected"] and (i == 0 or not rows[i - 1]["connected"]))
        for i, row in enumerate(rows)
    )
    disconnect_events = sum(
        int(not row["connected"] and i > 0 and rows[i - 1]["connected"])
        for i, row in enumerate(rows)
    )
    packet_changes = 0
    packet_change_deltas = []
    last_packet = None
    last_packet_time = None
    for row in rows:
        if not row["connected"]:
            last_packet = None
            last_packet_time = None
            continue
        if row["packet"] != last_packet:
            if last_packet_time is not None:
                packet_change_deltas.append(
                    (row["time_ns"] - last_packet_time) / 1_000_000
                )
            if last_packet is not None:
                packet_changes += 1
            last_packet = row["packet"]
            last_packet_time = row["time_ns"]

    axes = {
        axis: {
            "observed_unique_values": len({row[axis] for row in connected}),
            "min": min((row[axis] for row in connected), default=None),
            "max": max((row[axis] for row in connected), default=None),
        }
        for axis in AXES
    }
    return {
        "polls": len(rows),
        "duration_ms": round(duration_ms, 3),
        "unavailable_polls": unavailable,
        "connection_events": connect_events,
        "disconnect_events": disconnect_events,
        "poll_interval_ms_p50": percentile(poll_deltas, 0.50),
        "poll_interval_ms_p95": percentile(poll_deltas, 0.95),
        "poll_interval_ms_p99": percentile(poll_deltas, 0.99),
        "packet_changes": packet_changes,
        "packet_change_interval_ms_p50": percentile(packet_change_deltas, 0.50),
        "distinct_button_states": len({row["buttons"] for row in connected}),
        "axes": axes,
        "caveat": (
            "Repeated packets can reflect unchanged controls, not missing USB polls. "
            "XInput API samples cannot independently establish hardware identity."
        ),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("traces", nargs="+", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()

    result = {str(path): summarize(read_trace(path)) for path in args.traces}
    output = json.dumps(result, indent=2)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(output + "\n", encoding="utf-8")
    else:
        print(output)


if __name__ == "__main__":
    main()
