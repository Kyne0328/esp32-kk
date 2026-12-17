import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from compare_input_traces import read_trace, summarize


class TraceTests(unittest.TestCase):
    def test_connected_then_disconnected(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "trace.csv"
            file.write_text(
                "time_ns,connected,packet,buttons,lt,rt,lx,ly,rx,ry\n"
                "0,1,10,0,0,0,0,0,0,0\n"
                "1000000,1,10,0,0,0,0,0,0,0\n"
                "2000000,1,11,1,0,255,32767,0,0,0\n"
                "3000000,0,,0,0,0,0,0,0,0\n"
                "4000000,1,12,0,0,0,0,0,0,0\n",
                encoding="utf-8",
            )
            report = summarize(read_trace(file))
            self.assertEqual(report["polls"], 5)
            self.assertEqual(report["unavailable_polls"], 1)
            self.assertEqual(report["connection_events"], 2)
            self.assertEqual(report["disconnect_events"], 1)
            self.assertEqual(report["packet_changes"], 1)
            self.assertEqual(report["poll_interval_ms_p95"], 1.0)
            self.assertEqual(report["axes"]["lx"]["max"], 32767)

    def test_out_of_order_time_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            file = Path(directory) / "bad.csv"
            file.write_text(
                "time_ns,connected,packet,buttons,lt,rt,lx,ly,rx,ry\n"
                "100,1,0,0,0,0,0,0,0,0\n"
                "100,1,0,0,0,0,0,0,0,0\n",
                encoding="utf-8",
            )
            with self.assertRaisesRegex(ValueError, "timestamps must increase"):
                read_trace(file)


if __name__ == "__main__":
    unittest.main()
