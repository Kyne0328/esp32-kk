# Input Profiles, Tuning, and Calibration

The mapper is shared by the BLE and USB transports. Input shaping is based on elapsed time,
so a profile is intended to feel approximately the same at 100 Hz and 1 kHz.

With WASD smoothing enabled, the left stick follows a two-dimensional rotation when
switching between nonzero directions. The measured radial model treats normal
movement and walking differently: normal movement accelerates to the configured
outer radius, while Left Alt uses a configurable walk baseline with small held
radial drift. Releasing the final key ramps the magnitude back to exact zero.
Direct reversals travel through the center, without an arbitrary spin. Raw mode
remains instantaneous and uses the same walk baseline as a fixed magnitude.

## Default profiles

| Profile | WASD | Mouse EMA | Curve | ADS |
|---|---|---:|---:|---:|
| Raw | instant | 0 ms | linear | 100% |
| FPS | smoothstep, 110 ms attack / 10 ms release | 50 ms | 30% | 65% |
| Precision | smoothstep, 115 ms attack / 10 ms release | 80 ms | 55% | 55% |

The compiled FPS values come from menuconfig. Precision is deliberately derived as a slightly
softer variant. Ctrl+Alt+P cycles profiles; only the selected profile index is stored in NVS.
Rebuilding with changed menuconfig values therefore takes effect on the next boot.

## WASD

The target vector is calculated first. Opposite keys cancel. Diagonals are normalized to the
same circular magnitude as cardinal movement. If smoothing is enabled, the two-dimensional
stick vector follows a radius-preserving arc when moving between nonzero directions, while
magnitude ramps apply on press and release. Timing uses smoothstep:

    f(t) = 3t^2 - 2t^3

The measured FPS defaults are:

- attack: 110 ms
- release: 10 ms (kept configurable; release captures were not stable enough to replace it)
- normal held radius: 100%
- Left Alt walk baseline: 45%
- walk lower/upper safety clamps: 20–80%
- walk held-radius drift: ±2.00 percentage points
- held radius goal pace: 650 ms
- opening variation maximum: 6.50°
- opening settling: 200 ms
- turn-radius pull-in: 0%

A direction change in the middle of a transition starts from the current value rather than
restarting at zero. Normal movement no longer samples a random 60–100% radius; repeated
full-run controller captures stayed at the outer edge. Walking no longer samples a wide
per-move range either: `walk_percent` is the user-selected baseline and the radial drift
layer makes only small smooth corrections around it. Diagonal vectors are scaled radially,
so a 45% W+D walk target still has an overall magnitude of 45%, not 45% on each axis.

The 110 ms attack, 6.50° opening cap, 200 ms settling, saturated normal radius, zero turn
pull-in, and approximately ±2% walk held drift are measurement-driven defaults. Release
timing and spring rebound remain intentionally unmodeled because repeated sessions differed
too much to justify treating them as fixed controller constants.

Opening angular variation now starts at the sampled per-move offset and decays toward zero;
the response filter keeps the actual stick path continuous. Releasing the final movement key
preserves the current angular offset while it decays, instead of snapping the heading back to
the exact cardinal/diagonal before the radius reaches center.

`APP_WASD_TURN_PULL_IN_PERCENT` adds deterministic radius loss during non-reversal turns.
Its factory default remains **0** because repeated turn captures showed no measurable pull-in. `scripts/analyze_stick_physics.py --scenario turn` reports a suggested
setting when repeated measurements show a consistent inward radius change.

## Mouse/right stick

The processing order is:

    accumulated HID deltas
      -> elapsed-time EMA (measured microseconds; not idealized task ticks)
      -> sensitivity scaling
      -> circular clamp
      -> radial response curve
      -> ADS multiplier
      -> right stick

APP_MOUSE_SCALE_DIV remains the main sensitivity control. The new FPS profile parameters are:

- APP_MOUSE_SMOOTHING_MS
- APP_MOUSE_CURVE_STRENGTH
- APP_MOUSE_ADS_PERCENT
- APP_MOUSE_ADS_BLEND_MS

Curve strength 0 is linear. 100 is a quadratic soft-center response. Intermediate values blend
the two radially, so diagonal direction is preserved.

## Analog trigger response

Digital bindings mapped to controller button 1 (RT) or 2 (LT) continue to
work. They now pass through explicit 0..255 trigger values in the shared
gamepad state rather than being expanded only at the transport boundary.
By default trigger response remains instantaneous. Optional
`APP_TRIGGER_ATTACK_MS` and `APP_TRIGGER_RELEASE_MS` (0..250 ms) add a
smoothstep ramp in menuconfig without modifying existing profile storage.
This is input shaping, not a physical analog trigger sensor.

## Button mappings

Menuconfig exposes the target gamepad button (0 disables, 1-12 enables) for:

- Mouse 1, 2, 3, 4, 5
- Space
- Left Shift
- Left Ctrl
- E, Q, R, F, Tab, Esc

Wheel up/down can optionally emit a timed gamepad-button pulse. A pulse is held for
APP_WHEEL_PULSE_MS rather than one mapper tick, so it remains visible across USB/BLE scheduling.

The shared button numbers retain the original bridge semantics:

| Button number | XInput meaning |
|---:|---|
| 1 | Right Trigger |
| 2 | Left Trigger |
| 3 | Right Stick click (R3) |
| 4 | A |
| 5 | Left Stick click (L3) |
| 6 | B |
| 7 | X |
| 8 | Y |
| 9 | LB |
| 10 | RB |
| 11 | Back / View |
| 12 | Start / Menu |

## Calibration

Enable CONFIG_APP_DEBUG_INPUT_TELEMETRY=y.

The mapper then emits one CAL line every 100 ms containing raw mouse deltas, EMA values, final
left/right stick positions, ADS percentage, saturation state, active profile, current angular
variation, sampled opening offset, held angular goal, current/base radius, held radial goal,
and active turn pull-in. These extra fields make it possible to explain a left-stick trace
without inferring internal state from the final X/Y values alone.

Live monitor output can be summarized with:

    idf.py monitor | python3 scripts/calibrate_input.py

or save the monitor output and run:

    python3 scripts/calibrate_input.py monitor.log

Useful interpretation:

- high saturation percentage: raise APP_MOUSE_SCALE_DIV or soften the curve;
- right stick never approaches 32767 during fast movement: reduce APP_MOUSE_SCALE_DIV;
- slow aiming feels stepped: increase EMA modestly or increase soft-center curve strength;
- fast turns feel delayed: reduce EMA before changing sensitivity.

Disable telemetry for normal play.

## USB HID compatibility

USB boot keyboards and mice continue to use the existing simple decoder. Report-mode interfaces
are additionally parsed from the HID report descriptor for standard keyboard arrays/modifiers,
up to eight mouse buttons, X/Y axes, wheel, and Report IDs.

The parser intentionally does not claim universal support for vendor-defined gaming reports.
Unsupported consumer/vendor-only interfaces are ignored rather than treated as a keyboard or
mouse. Add a captured descriptor and a regression test before extending the parser for a new
layout.

## Inter-chip link compatibility

The UART wire format now contains an 8-bit sequence number and periodically refreshes absolute
keyboard and mouse-button state. Both chips in a split bridge must therefore run firmware from
this repository/version together; do not mix one new-link image with an old-link image.
