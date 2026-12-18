#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
out="$root/.native-test-input-curve"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_curve.c" "$root/tests/test_input_curve.c" -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-input-spring"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_spring.c" "$root/tests/test_input_spring.c" -lm -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-input-variation"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_variation.c" "$root/tests/test_input_variation.c" -lm -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-right-stick"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_right_stick.c" "$root/tests/test_input_right_stick.c" -lm -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-wasd-pipeline"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_curve.c" "$root/firmware/main/input_variation.c" \
  "$root/tests/test_wasd_pipeline.c" -lm -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-wasd-stateful"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/input_curve.c" "$root/firmware/main/input_spring.c" \
  "$root/firmware/main/input_variation.c" "$root/tests/test_wasd_stateful_pipeline.c" \
  -lm -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-link-motion"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/link_motion_backlog.c" "$root/tests/test_link_motion_backlog.c" -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-xinput-codec"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/xinput_report.c" "$root/tests/test_xinput_report.c" -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-link-health"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/tests/test_link_health.c" -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-accumulator"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/tests/test_input_accumulator.c" -o "$out"
"$out"
rm -f "$out"

out="$root/.native-test-hid-parser"
cc -std=c11 -Wall -Wextra -Werror -I"$root/firmware/main" \
  "$root/firmware/main/hid_report_parser.c" "$root/tests/test_hid_report_parser.c" -o "$out"
"$out"
rm -f "$out"

python3 -m py_compile "$root/scripts/capture_xinput.py" "$root/scripts/compare_input_traces.py" \
  "$root/scripts/analyze_stick_physics.py" "$root/scripts/analyze_gameplay_statistics.py" \
  "$root/scripts/calibrate_input.py"
python3 -m unittest discover -s "$root/tests" -p 'test_*analyzer.py' -v
python3 -m unittest discover -s "$root/tests" -p 'test_gameplay_statistics.py' -v
python3 -m unittest discover -s "$root/tests" -p 'test_calibrate_input.py' -v
