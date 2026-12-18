# Controller input verification (offline / owned game)

This procedure compares the real GameSir Cyclone 2 with the ESP32 bridge using
Windows' XInput API. It does not clone device identity or claim that XInput
measurements prove hardware equivalence.

## Capture two comparable runs

1. On Windows, connect **only** the real controller. Run its normal connection
   mode, note the XInput slot, then capture a controlled input sequence:
   `py scripts/capture_xinput.py --slot 0 --seconds 60 --output real.csv`.
2. Disconnect the real controller. Connect the USB or BLE bridge, repeat the
   **same** sequence and use the correct XInput slot:
   `py scripts/capture_xinput.py --slot 0 --seconds 60 --output bridge.csv`.
3. Generate a low-level trace summary:
   `py scripts/compare_input_traces.py real.csv bridge.csv --output comparison.json`.
4. Generate gameplay-trajectory statistics:
   `py scripts/analyze_gameplay_statistics.py real.csv bridge.csv --output gameplay-stats.json`.

Run separate captures for idle, held directions, W -> W+D -> D, stick sweeps,
analog trigger press/release, sharp mouse movements, and USB/BLE reconnect.
The sampled inputs are not perfectly repeatable, so record multiple runs.
For movement tests, also record the exact input script or physical procedure.

## Measure physical stick behavior before tuning

For center noise, repeated run/walk holds, press/release timing, outer-edge sweeps, and
turn-radius coupling, use [CONTROLLER-PHYSICS-CAPTURE.md](CONTROLLER-PHYSICS-CAPTURE.md).

A guided Windows workflow is also available:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/capture_controller_physics.ps1 -Slot 0
```

It records raw XInput CSV files and generates JSON reports with
`scripts/analyze_stick_physics.py`. Keep the real controller's calibration and response
settings unchanged across the entire capture set.

## Gameplay-statistics interpretation

`analyze_gameplay_statistics.py` compares left- and right-stick behavior at the trajectory
level. It reports:

- center and outer-radius dwell;
- radius distributions;
- 8-spoke and cardinal angle concentration;
- radial/angular velocity;
- vector acceleration and jerk;
- X/Y reversal rates;
- coarse transition entropy;
- autocorrelation at 100, 250, 500, 750 and 1000 ms;
- Jensen-Shannon and Wasserstein-style distances between traces.

Use several genuine-controller gameplay sessions as the reference envelope. A bridge trace being
different from one real session is not evidence of cheating, and minimizing these distances is
not a production objective. The metrics are regression evidence for translation quality and
anti-cheat false-positive analysis.

The eight-direction concentration metric needs special care: sustained WASD has only eight
digital movement intents by construction. Stateful dynamics make transitions continuous but do
not invent analog intent that the keyboard did not supply. Treat this feature as context, not a
standalone detector.

## Interpreting data correctly

- `poll_interval_ms_p95/p99` measures scheduling and XInput API polling, not
  the USB endpoint's interrupt interval. Do not infer hardware polling from it.
- `packet_changes` excludes unchanged states. A still controller can have
  zero changes during perfectly healthy 1ms USB polling.
- `connection_events` and `disconnect_events` expose recovery failures.
- `observed_unique_values` is only meaningful for a repeatable axis sweep;
  idle captures tell nothing about stick resolution.
- Compare the effect of actual movement and configuration settings before
  attributing differences to the transport.

## Firmware and data-path regression matrix

| Transition | Required outcome |
|---|---|
| USB input unplugged while W held | Left stick returns to center |
| Mouse unplugged while trigger held | Trigger eventually returns to zero |
| UART sender board reset | Receiver watchdog clears remote held inputs |
| UART queue saturation | Relative movement is replayed, or bounded clipping is counted |
| Reconnect and first identical report | First state is emitted to the new USB session |
| Settings disconnect during write | Error is shown; rollback attempted and verified by reconnect |
| Ctrl+Alt+G both directions | USB identity switches; no stale keyboard/mouse state remains |
| Profile switch while smoothing | No invalid or overflowing axes; intended profile takes effect |
| Optional trigger attack/release | Distinct, monotonic 0..255 values and exact endpoints |
| BLE configuration write without encryption | Access denied by GATT |

Firmware CI builds test configurations, but **do not** substitute for these
device-level checks. Keep an actual controller as a baseline to avoid
penalizing legitimate hardware variations in an owned game's anti-cheat.

## Current constraints

The USB transport still represents an Xbox 360-class XInput controller.
Its EP0 and interface layout are not a Cyclone 2 clone. The BLE settings
write characteristics require encryption; NimBLE's Just Works bonding
does not by itself authenticate who paired. Restrict initial pairing in
trusted surroundings and use OS Bluetooth pairing controls.
