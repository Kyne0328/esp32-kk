import csv
import math
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from analyze_gameplay_statistics import analyze_trace, compare

FIELDS = ("time_ns", "connected", "packet", "buttons", "lt", "rt", "lx", "ly", "rx", "ry")


def stick_xy(radius_percent: float, angle_deg: float) -> tuple[int, int]:
    radius = 32767.0 * radius_percent / 100.0
    radians = math.radians(angle_deg)
    return (
        int(round(math.sin(radians) * radius)),
        int(round(math.cos(radians) * radius)),
    )


def write_trace(path: Path, left_points, right_points=None, dt_ns=10_000_000):
    right_points = right_points or [(0, 0)] * len(left_points)
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=FIELDS)
        writer.writeheader()
        for index, ((lx, ly), (rx, ry)) in enumerate(zip(left_points, right_points), 1):
            writer.writerow({
                "time_ns": (index - 1) * dt_ns,
                "connected": 1,
                "packet": index,
                "buttons": 0,
                "lt": 0,
                "rt": 0,
                "lx": lx,
                "ly": ly,
                "rx": rx,
                "ry": ry,
            })


class GameplayStatisticsTests(unittest.TestCase):
    def test_eight_spoke_concentration_distinguishes_cardinal_trace(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cardinal = root / "cardinal.csv"
            continuous = root / "continuous.csv"

            cardinal_points = []
            for _ in range(20):
                cardinal_points.extend([
                    stick_xy(100, 0),
                    stick_xy(100, 45),
                    stick_xy(100, 90),
                    stick_xy(100, 135),
                ])

            continuous_points = [
                stick_xy(100, (index * 7.0) % 360.0)
                for index in range(len(cardinal_points))
            ]
            write_trace(cardinal, cardinal_points)
            write_trace(continuous, continuous_points)

            cardinal_report = analyze_trace(cardinal)
            continuous_report = analyze_trace(continuous)

            self.assertGreater(
                cardinal_report["left"]["eight_spoke_concentration"]["5"], 0.95
            )
            self.assertLess(
                continuous_report["left"]["eight_spoke_concentration"]["5"], 0.40
            )

    def test_center_and_outer_dwell(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "dwell.csv"
            points = [(0, 0)] * 50 + [stick_xy(100, 0)] * 50
            write_trace(path, points)
            report = analyze_trace(path)["left"]
            self.assertAlmostEqual(report["center_dwell_fraction"], 0.5, places=2)
            self.assertAlmostEqual(report["outer_dwell_fraction"], 0.5, places=2)

    def test_pairwise_comparison_reports_distribution_distance(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            low = root / "low.csv"
            high = root / "high.csv"
            write_trace(low, [stick_xy(40, 0)] * 80)
            write_trace(high, [stick_xy(100, 0)] * 80)

            low_report = analyze_trace(low)
            high_report = analyze_trace(high)
            result = compare(low_report, high_report)["left"]

            self.assertGreater(result["radius_js_divergence_bits"], 0.5)
            self.assertGreater(result["radius_wasserstein_percent"], 50.0)

    def test_transition_entropy_increases_with_variety(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            simple = root / "simple.csv"
            varied = root / "varied.csv"

            simple_points = [stick_xy(100, 0), stick_xy(100, 90)] * 50
            varied_points = [
                stick_xy(25 + (index % 4) * 20, (index * 45) % 360)
                for index in range(100)
            ]
            write_trace(simple, simple_points)
            write_trace(varied, varied_points)

            simple_entropy = analyze_trace(simple)["left"]["transition_entropy_bits"]
            varied_entropy = analyze_trace(varied)["left"]["transition_entropy_bits"]
            self.assertGreater(varied_entropy, simple_entropy)


if __name__ == "__main__":
    unittest.main()
