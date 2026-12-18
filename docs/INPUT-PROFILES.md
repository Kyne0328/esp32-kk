# Input Profiles, Tuning, and Calibration

The mapper is shared by the BLE and USB transports. Input shaping is based on elapsed time,
so a profile is intended to feel approximately the same at 100 Hz and 1 kHz.

With WASD smoothing enabled, FPS and Precision use a stateful stick dynamics model.
The mapper preserves position, radial velocity and angular velocity across direction
changes instead of restarting a fixed easing curve. Normal movement accelerates to
the configured outer radius, while Left Alt uses a configurable walk baseline.
Direct reversals decelerate through the exact center before accelerating in the
opposite direction. Raw mode remains instantaneous and uses the same walk baseline
as a fixed magnitude.

## Default profiles

| Profile | WASD | Mouse EMA | Curve | ADS |
|---|---|---:|---:|---:|
| Raw | instant | 0 ms | linear | 100% |
| FPS | stateful dynamics | 50 ms | 30% | 65% |
| Precision | stateful dynamics | 80 ms | 55% | 55% |

The compiled FPS values come from menuconfig. Precision is deliberately derived as a slightly
softer variant. Ctrl+Alt+P cycles profiles; only the selected profile index is stored in NVS.
Rebuilding with changed menuconfig values therefore takes effect on the next boot.

## WASD

The keyboard source still supplies only eight nonzero directional intents: four cardinals and
four diagonals. The production mapper does not invent additional held directions. Instead, the
stateful dynamics engine makes the path between intents continuous.

For FPS and Precision, the state contains:

- current heading;
- angular velocity;
- current radius;
- radial velocity;
- reversal state.

Each mapper step computes a bounded speed that can still brake to the target under the configured
acceleration limit. Velocity then changes by at most that acceleration times elapsed time.
Consequently a W -> W+D retarget preserves the motion already in progress rather than beginning
a new precomputed curve.

Default stateful tuning is:

- maximum turning rate: 540 deg/s;
- steering response: 90 ms;
- maximum radial speed: 12 full-stick units/s;
- normal held radius: 100%;
- Left Alt walk baseline: 45%;
- walk lower/upper safety clamps: 20-80%;
- opening angular variation maximum: 6.50 degrees;
- opening settling: 200 ms;
- turn-radius pull-in: 0%;
- periodic held angular drift: **0** by default;
- periodic held walk-radius drift: **0** by default.

The older timed-arc model remains available for A/B testing and compatibility. Its attack,
release, turn-duration and easing controls still work, but it is no longer the default model.
`APP_WASD_ATTACK_MS` is therefore a timed-arc fallback setting rather than the production
stateful response time.

Opening variation remains a bounded per-direction offset that decays toward the requested
heading. Timer-driven held angular/radial variation remains available as an explicit experiment,
but the production defaults do not create movement merely because a timer expired.

Normal movement no longer samples a random 60-100% radius; repeated full-run controller captures
stayed at the outer edge. Walking uses `walk_percent` as an explicit translation feature rather
than guessing a new thumb pressure on every key press. Diagonal targets remain circularly
normalized, so a 45% W+D walk target has 45% total radius, not 45% on each axis.

Release and direct reversal are state transitions rather than special random behaviors. Releasing
all movement keys decelerates to exact zero. An approximately opposite intent such as W -> S
travels through the exact center rather than orbiting around the rim.

The main statistical limitation remains the source itself: sustained keyboard input has only
eight directional intents. Stateful dynamics improve trajectory continuity and diversity, but
they do not pretend that four digital keys contain arbitrary analog thumb position.


## Mouse/right stick

The smoothed mouse path is now:

    accumulated HID deltas
      -> elapsed-time EMA
      -> sensitivity scaling
      -> circular clamp
      -> radial response curve
      -> ADS multiplier
      -> desired right-stick target
      -> bounded position/velocity dynamics
      -> right stick

The right-stick follower keeps its own X/Y position and velocity. It limits both tracking speed
and acceleration, uses stopping-distance braking near a target, preserves tangential velocity
when constrained by the unit circle, and deterministically recenters to exact zero when mouse
input stops. No random or periodic aim movement is introduced.

The Raw profile keeps the old immediate mapping path by using zero mouse smoothing; the stateful
right-stick follower is bypassed and kept synchronized so switching profiles does not cause a
jump.

The global menuconfig controls are:

- `APP_MOUSE_STICK_DYNAMICS`
- `APP_MOUSE_STICK_MAX_SPEED_X100` (default 20 full-stick units/s)
- `APP_MOUSE_STICK_ACCEL_X100` (default 400 full-stick units/s^2)
- `APP_MOUSE_STICK_RECENTER_SPEED_X100` (default 24 full-stick units/s)
- `APP_MOUSE_STICK_RECENTER_ACCEL_X100` (default 480 full-stick units/s^2)

Existing profile controls still define the desired aim target:

- `APP_MOUSE_SMOOTHING_MS`
- `APP_MOUSE_CURVE_STRENGTH`
- `APP_MOUSE_ADS_PERCENT`
- `APP_MOUSE_ADS_BLEND_MS`

Curve strength 0 is linear. 100 is a quadratic soft-center response. Intermediate values blend
the two radially while preserving direction.

These dynamics improve continuity; they are not calibrated to copy a particular controller
fingerprint. Gameplay capture should be used to tune camera-response quality and to verify that
speed/acceleration distributions stay inside a reasonable controller envelope.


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
active turn pull-in, desired right-stick target, and current right-stick X/Y velocity. These
extra fields make it possible to explain a trace without inferring internal state from the
final output coordinates alone.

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

For longer gameplay captures, use:

    py scripts/analyze_gameplay_statistics.py controller.csv bridge.csv --output gameplay-stats.json

The report calculates center/outer dwell, radius distributions, 8-spoke/cardinal concentration,
radial/angular velocity, vector acceleration/jerk, reversal rates, transition entropy,
autocorrelation, and pairwise distribution distances. Treat multiple genuine-controller sessions
as an envelope; a single distance value is not proof of input type or hardware identity.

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
