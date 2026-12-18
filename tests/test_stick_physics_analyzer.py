import csv
import math
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from compare_input_traces import read_trace
from analyze_stick_physics import (
    analyze_hold,
    analyze_idle,
    analyze_opening,
    analyze_press_release,
    analyze_turn,
    angle_deg,
    extract_samples,
)

FIELDS = ("time_ns", "connected", "packet", "buttons", "lt", "rt", "lx", "ly", "rx", "ry")


def stick_xy(radius_percent: float, angle_deg: float) -> tuple[int, int]:
    radius = 32767.0 * radius_percent / 100.0
    radians = math.radians(angle_deg)
    x = int(round(math.sin(radians) * radius))
    y = int(round(math.cos(radians) * radius))
    return x, y


def write_trace(path: Path, points: list[tuple[int, int, int]]) -> None:
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS)
        writer.writeheader()
        for packet, (time_ns, x, y) in enumerate(points, 1):
            writer.writerow({
                "time_ns": time_ns,
                "connected": 1,
                "packet": packet,
                "buttons": 0,
                "lt": 0,
                "rt": 0,
                "lx": x,
                "ly": y,
                "rx": 0,
                "ry": 0,
            })


class StickPhysicsAnalyzerTests(unittest.TestCase):
    def test_xinput_heading_convention(self):
        self.assertAlmostEqual(angle_deg(0, 32767), 0.0)
        self.assertAlmostEqual(angle_deg(32767, 0), 90.0)
        self.assertAlmostEqual(angle_deg(0, -32767), 180.0)
        self.assertAlmostEqual(angle_deg(-32767, 0), 270.0)

    def test_idle_noise_floor(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "idle.csv"
            points = []
            for index in range(100):
                x = (index % 5 - 2) * 40
                y = ((index * 3) % 5 - 2) * 35
                points.append((index * 1_000_000, x, y))
            write_trace(path, points)
            report = analyze_idle(extract_samples(read_trace(path)))
            self.assertLess(report["center_radius_percent"]["p99"], 1.0)
            self.assertLess(report["recommendations"]["minimum_safe_inner_deadzone_percent"], 1.5)

    def test_hold_reports_stable_radius(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "hold.csv"
            points = []
            time_ns = 0
            for hold_radius in (78.0, 84.0):
                for _ in range(4):
                    points.append((time_ns, 0, 0))
                    time_ns += 100_000_000
                for index in range(12):
                    radius = hold_radius + (0.4 if index % 2 else -0.4)
                    x, y = stick_xy(radius, 0.3 if index % 3 else -0.3)
                    points.append((time_ns, x, y))
                    time_ns += 100_000_000
                for _ in range(4):
                    points.append((time_ns, 0, 0))
                    time_ns += 100_000_000
            write_trace(path, points)
            report = analyze_hold(extract_samples(read_trace(path)))
            self.assertEqual(report["hold_count"], 2)
            observed = report["recommendations"]["observed_radius_range_p10_p90_percent"]
            self.assertGreaterEqual(observed[0], 77.0)
            self.assertLessEqual(observed[1], 85.0)
            self.assertLess(report["recommendations"]["held_radius_drift_x100"], 100)

    def test_hold_recommendation_clamps_fractional_outer_overshoot(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "saturated.csv"
            points = []
            time_ns = 0
            for _ in range(5):
                points.append((time_ns, 0, 0))
                time_ns += 100_000_000
            for _ in range(12):
                points.append((time_ns, 512, 32767))
                time_ns += 100_000_000
            for _ in range(5):
                points.append((time_ns, 0, 0))
                time_ns += 100_000_000
            write_trace(path, points)
            report = analyze_hold(extract_samples(read_trace(path)))
            observed = report["recommendations"]["observed_radius_range_p10_p90_percent"]
            self.assertEqual(observed, [100.0, 100.0])

    def test_opening_angle_and_settle_are_measured(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "opening.csv"
            points = []
            time_ns = 0
            for _cycle in range(2):
                for _ in range(3):
                    points.append((time_ns, 0, 0))
                    time_ns += 100_000_000
                for angle in (8.0, 5.0, 2.0, 1.0, 0.5, 0.2, 0.0, 0.0, 0.0, 0.0):
                    x, y = stick_xy(82.0, angle)
                    points.append((time_ns, x, y))
                    time_ns += 100_000_000
                for _ in range(3):
                    points.append((time_ns, 0, 0))
                    time_ns += 100_000_000
            write_trace(path, points)
            report = analyze_opening(extract_samples(read_trace(path)))
            self.assertEqual(report["cycle_count"], 2)
            self.assertGreater(report["opening_peak_error_deg"]["p50"], 7.0)
            self.assertLess(report["opening_peak_error_deg"]["p50"], 9.0)
            self.assertIsNotNone(report["recommendations"]["wasd_settle_ms_p50"])

    def test_press_release_does_not_count_rebound_as_new_press(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "press-release.csv"
            points = []
            time_ns = 0

            def add(radius, angle=0.0, repeats=1):
                nonlocal time_ns
                for _ in range(repeats):
                    x, y = stick_xy(radius, angle)
                    points.append((time_ns, x, y))
                    time_ns += 10_000_000

            add(0, repeats=20)
            for radius in (10, 30, 55, 75, 92, 100):
                add(radius)
            add(100, repeats=40)
            for radius in (85, 60, 30, 8):
                add(radius)
            # Underdamped release: cross center, rebound opposite, then return.
            for radius in (20, 45, 65, 50, 25):
                add(radius, 180.0)
            for radius in (8, 18, 10, 3):
                add(radius, 0.0)
            add(0, repeats=30)

            write_trace(path, points)
            report = analyze_press_release(extract_samples(read_trace(path)))
            self.assertEqual(report["cycle_count"], 1)
            self.assertGreater(report["first_opposite_rebound_percent"]["p50"], 60.0)
            self.assertLess(report["first_opposite_rebound_percent"]["p50"], 70.0)
            self.assertIsNotNone(report["recommendations"]["measured_attack_ms_p50"])
            self.assertIsNotNone(report["recommendations"]["measured_release_ms_p50"])

    def test_turn_pull_in_recommendation(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "turn.csv"
            points = []
            time_ns = 0
            for _ in range(8):
                x, y = stick_xy(90.0, 0.0)
                points.append((time_ns, x, y))
                time_ns += 100_000_000
            for angle in (20.0, 40.0, 60.0, 80.0, 100.0, 120.0):
                x, y = stick_xy(80.0, angle)
                points.append((time_ns, x, y))
                time_ns += 100_000_000
            for _ in range(8):
                x, y = stick_xy(90.0, 120.0)
                points.append((time_ns, x, y))
                time_ns += 100_000_000
            write_trace(path, points)
            report = analyze_turn(extract_samples(read_trace(path)))
            suggested = report["recommendations"]["APP_WASD_TURN_PULL_IN_PERCENT"]
            self.assertGreaterEqual(suggested, 8)
            self.assertLessEqual(suggested, 12)


if __name__ == "__main__":
    unittest.main()
