#!/usr/bin/env python3
"""Capture XInput state on Windows for first-party controller QA.

Usage:
    py scripts/capture_xinput.py --slot 0 --seconds 30 --output real.csv
    py scripts/capture_xinput.py --slot 0 --seconds 30 --output bridge.csv

Records attempted reads and packet numbers; it does not inject input or access
other processes. XInput state changes are not raw USB reports, so interpret the
timing as Windows-observed API timing, not hardware interrupt timing.
"""
from __future__ import annotations

import argparse
import csv
import ctypes
import sys
import time
from ctypes import wintypes
from pathlib import Path

FIELDS = (
    "time_ns", "connected", "packet", "buttons", "lt", "rt",
    "lx", "ly", "rx", "ry",
)


class XInputGamepad(ctypes.Structure):
    _fields_ = [
        ("buttons", wintypes.WORD),
        ("left_trigger", ctypes.c_ubyte),
        ("right_trigger", ctypes.c_ubyte),
        ("left_x", ctypes.c_short),
        ("left_y", ctypes.c_short),
        ("right_x", ctypes.c_short),
        ("right_y", ctypes.c_short),
    ]


class XInputState(ctypes.Structure):
    _fields_ = [
        ("packet_number", wintypes.DWORD),
        ("gamepad", XInputGamepad),
    ]


def get_reader():
    if sys.platform != "win32":
        raise RuntimeError("XInput capture requires Windows")
    for dll_name in ("xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"):
        try:
            library = ctypes.WinDLL(dll_name)
            reader = library.XInputGetState
            reader.argtypes = [wintypes.DWORD, ctypes.POINTER(XInputState)]
            reader.restype = wintypes.DWORD
            return reader, dll_name
        except (OSError, AttributeError):
            continue
    raise RuntimeError("No XInput DLL provides XInputGetState on this machine")


def capture(slot: int, seconds: float, interval_ms: float, output: Path,
            countdown: int = 0) -> None:
    reader, library_name = get_reader()
    for remaining in range(max(0, countdown), 0, -1):
        print(f"Capture starts in {remaining}...")
        time.sleep(1)
    interval_ns = max(1, int(interval_ms * 1_000_000))
    duration_ns = max(1, int(seconds * 1_000_000_000))
    state = XInputState()
    start = time.perf_counter_ns()
    deadline = start
    count = 0
    failures = 0

    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS)
        writer.writeheader()
        try:
            while time.perf_counter_ns() - start < duration_ns:
                now = time.perf_counter_ns()
                result = reader(slot, ctypes.byref(state))
                connected = result == 0
                if not connected:
                    failures += 1
                gp = state.gamepad if connected else None
                writer.writerow({
                    "time_ns": now - start,
                    "connected": int(connected),
                    "packet": state.packet_number if connected else "",
                    "buttons": gp.buttons if gp else 0,
                    "lt": gp.left_trigger if gp else 0,
                    "rt": gp.right_trigger if gp else 0,
                    "lx": gp.left_x if gp else 0,
                    "ly": gp.left_y if gp else 0,
                    "rx": gp.right_x if gp else 0,
                    "ry": gp.right_y if gp else 0,
                })
                count += 1
                deadline += interval_ns
                sleep_ns = deadline - time.perf_counter_ns()
                if sleep_ns > 0:
                    time.sleep(sleep_ns / 1_000_000_000)
                else:
                    # Do not busy-loop when Windows falls behind a deadline.
                    deadline = time.perf_counter_ns()
        except KeyboardInterrupt:
            print("Capture interrupted; closing CSV cleanly.", file=sys.stderr)

    print(f"XInput DLL: {library_name}; slot: {slot}; polls: {count}; "
          f"unavailable polls: {failures}; file: {output}")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--slot", type=int, choices=range(4), default=0)
    parser.add_argument("--seconds", type=float, default=30)
    parser.add_argument("--interval-ms", type=float, default=1)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--countdown", type=int, default=0,
                        help="whole seconds to wait before capture starts")
    args = parser.parse_args()
    if args.seconds <= 0 or args.interval_ms <= 0:
        parser.error("--seconds and --interval-ms must be positive")
    if args.countdown < 0:
        parser.error("--countdown must be zero or positive")
    capture(args.slot, args.seconds, args.interval_ms, args.output, args.countdown)


if __name__ == "__main__":
    main()
