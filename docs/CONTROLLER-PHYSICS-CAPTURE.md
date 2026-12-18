# Measuring Controller Physical Characteristics

Use this procedure to characterize a real controller through Windows XInput before changing
controller-physics parameters in the bridge. The goal is to replace guessed values with repeated
measurements from your own controller.

These captures measure **Windows-observed XInput state**, not raw Hall/TMR sensor ADC values or
USB interrupt packets. They are still useful for controller feel: center stability, held radius,
press/release timing, outer-radius shape, and radius loss during turns.

## Before recording

1. Connect only the real controller you want to characterize.
2. Use its normal firmware/settings and leave those settings unchanged for the entire session.
3. Disable Steam Input or any other remapper that changes stick response.
4. Do not change controller deadzones, response curves, calibration, or connection mode between
   captures.
5. Place the controller on a stable surface for the idle test.
6. Use the same XInput slot for every capture.

Find the slot with your normal controller test or by trying slot 0 first.

## Capture set

Create a folder such as `captures/cyclone2-2026-12-18`.

### 1. Idle / center noise

Do not touch the controller for 20 seconds:

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 20 --countdown 3 --output captures/cyclone2/idle.csv
py scripts/analyze_stick_physics.py captures/cyclone2/idle.csv --scenario idle --output captures/cyclone2/idle.json
```

Record this once immediately after connection and again after 10–15 minutes of use. The useful
result is `center_radius_percent.p99`. Do not copy that number directly into a game deadzone;
treat it as the observed center-noise floor.

### 2. Comfortable running holds

For about 45 seconds, repeat:

- push the left stick forward the way you naturally would for normal running;
- hold for about 3 seconds;
- release fully for about 1 second;
- repeat 8–10 times.

Do not deliberately try to hit an exact percentage.

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 45 --countdown 3 --output captures/cyclone2/run-holds.csv
py scripts/analyze_stick_physics.py captures/cyclone2/run-holds.csv --scenario hold --output captures/cyclone2/run-holds.json
```

Important fields:

- `observed_radius_range_p10_p90_percent`
- `held_radius_drift_x100`
- `held_angle_circular_std_deg`

These describe what your hand/controller actually does during repeated forward holds.

### 3. Deliberate walking holds

Repeat the previous procedure, but deliberately hold the stick at the partial deflection you
would use for walking:

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 45 --countdown 3 --output captures/cyclone2/walk-holds.csv
py scripts/analyze_stick_physics.py captures/cyclone2/walk-holds.csv --scenario hold --output captures/cyclone2/walk-holds.json
```

Keep run and walk captures separate. They should not be forced into one distribution.

### 4. Press and release response

For 30 seconds, repeatedly:

- begin at exact center;
- push forward promptly to a comfortable running deflection;
- hold about 1 second;
- release completely;
- pause about 1 second.

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 30 --countdown 3 --output captures/cyclone2/press-release.csv
py scripts/analyze_stick_physics.py captures/cyclone2/press-release.csv --scenario press-release --output captures/cyclone2/press-release.json
```

Useful fields:

- `measured_attack_ms_p50`
- `measured_release_ms_p50`
- `first_opposite_rebound_percent`
- `first_opposite_rebound_peak_ms`

The analyzer requires a sustained high-radius hold for a primary press. Short
opposite-side spring/rebound lobes after release are reported separately instead
of being counted as new presses.

Run the same CSV through the opening-angle analyzer too:

```powershell
py scripts/analyze_stick_physics.py captures/cyclone2/press-release.csv --scenario opening --output captures/cyclone2/opening.json
```

That report measures the early heading error relative to each press's later steady heading and
returns `wasd_opening_variation_x100_p90` plus `wasd_settle_ms_p50`.

These timings and angles include your thumb motion and XInput observation. They are not
controller USB latency or direct sensor measurements.

If the rebound fields are large, do a second press/release capture where you deliberately
remove your thumb cleanly at release, then another where you keep normal light thumb contact.
A rebound that appears consistently in both sessions is stronger evidence of the controller's
spring/mechanical response. A rebound that changes sharply with thumb contact should be treated
as user/controller interaction rather than a fixed controller constant.

### 5. Outer sweep / gate shape

Push the stick against its outer edge and slowly make 5–8 complete circles in both directions.
Keep contact with the outer edge without forcing it harder than normal:

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 25 --countdown 3 --output captures/cyclone2/outer-sweep.csv
py scripts/analyze_stick_physics.py captures/cyclone2/outer-sweep.csv --scenario sweep --output captures/cyclone2/outer-sweep.json
```

Look at the per-direction `p95` radius and `outer_shape_asymmetry_percent`. The report also
includes `axis_step_observation`, which summarizes API-visible X/Y value steps during the slow
sweep. Treat that only as an observation of the XInput output path, not as the controller
sensor's native ADC/TMR resolution. Repeat the sweep if one direction looks very different; one
imperfect circle is not enough evidence to model directional asymmetry.

### 6. Direction changes / turn-radius coupling

For about 30 seconds, repeatedly make controlled turns while staying away from center:

- forward -> forward-right -> right;
- right -> back-right -> back;
- then reverse the sequence;
- include short steady holds between turns.

Do not intentionally pull inward during the turn.

```powershell
py scripts/capture_xinput.py --slot 0 --seconds 30 --countdown 3 --output captures/cyclone2/turns.csv
py scripts/analyze_stick_physics.py captures/cyclone2/turns.csv --scenario turn --output captures/cyclone2/turns.json
```

The report compares steady radius with radius during fast heading changes and emits:

`APP_WASD_TURN_PULL_IN_PERCENT`

The firmware default is **0**. Only enable a nonzero value if repeated real-controller captures
show a consistent inward radius change during turns.

## Repeatability

Do at least **three complete capture sets** on different sessions before treating a value as a
controller characteristic. Prefer the median of repeated results.

Useful repeat checks:

- cold controller vs warmed-up controller;
- wired vs wireless, if you actually use both;
- controller app open vs closed;
- after recalibration/reconnect;
- same movement on different days.

If results change substantially between sessions, preserve that uncertainty instead of tuning
the bridge to one unusually clean trace.

## What to send back for tuning

The most useful files are the generated JSON reports:

- `idle.json`
- `run-holds.json`
- `walk-holds.json`
- `press-release.json`
- `opening.json`
- `outer-sweep.json`
- `turns.json`

The raw CSV files are even better if you want the analysis checked.

Do **not** summarize the results manually before sharing them; the raw traces preserve timing and
outliers that a short summary can hide.
