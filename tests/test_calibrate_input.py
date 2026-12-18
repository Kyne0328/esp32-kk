import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from calibrate_input import summarize_cal_lines


class CalibrateInputTests(unittest.TestCase):
    def test_new_stick_physics_fields_are_summarized(self):
        lines = [
            "I mapper: CAL profile=FPS raw_dx=2 raw_dy=-3 ema_x=1 ema_y=-1 "
            "lx=20000 ly=-12000 rx=100 ry=-50 ads=100 sat=0 "
            "var_angle=2.500 open=6.000 drift=-0.400 radius=82.300 "
            "base_radius=84.000 radius_goal=-1.200 turn_pull=4.000 "
            "aim_tx=12000 aim_ty=-9000 aim_vx=3.000 aim_vy=-4.000",
            "I mapper: CAL profile=FPS raw_dx=5 raw_dy=1 ema_x=2 ema_y=0 "
            "lx=21000 ly=-11000 rx=200 ry=-100 ads=65 sat=1 "
            "var_angle=1.000 open=6.000 drift=0.300 radius=83.100 "
            "base_radius=84.000 radius_goal=0.800 turn_pull=2.000 "
            "aim_tx=18000 aim_ty=4000 aim_vx=6.000 aim_vy=8.000",
        ]
        report = summarize_cal_lines(lines, every=10, emit=lambda _: None)
        self.assertEqual(report["samples"], 2)
        self.assertEqual(report["physics_samples"], 2)
        self.assertAlmostEqual(report["angle_peak_deg"], 2.5)
        self.assertAlmostEqual(report["radius_min_percent"], 82.3)
        self.assertAlmostEqual(report["radius_max_percent"], 83.1)
        self.assertAlmostEqual(report["turn_pull_peak_percent"], 4.0)
        self.assertEqual(report["aim_samples"], 2)
        self.assertEqual(report["aim_target_peak"], 18000)
        self.assertAlmostEqual(report["aim_velocity_peak"], 10.0)
        self.assertAlmostEqual(report["saturation_percent"], 50.0)

    def test_old_log_format_still_works(self):
        lines = [
            "CAL profile=Raw raw_dx=1 raw_dy=1 ema_x=1 ema_y=1 "
            "lx=0 ly=0 rx=10 ry=20 ads=100 sat=0"
        ]
        report = summarize_cal_lines(lines, every=10, emit=lambda _: None)
        self.assertEqual(report["samples"], 1)
        self.assertEqual(report["physics_samples"], 0)


if __name__ == "__main__":
    unittest.main()
