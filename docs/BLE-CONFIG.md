# BLE Configuration Protocol

The USB pad firmware can expose a small Bluetooth LE service for runtime configuration while its
USB-C connection remains an ordinary Xbox 360 XInput device. BLE carries settings and telemetry
only; game input still travels over the existing USB/UART path.

## Service

| Purpose | UUID |
|---|---|
| Service | `f3641400-00b0-4240-ba50-05ca45bf8abc` |
| Device info | `f3641401-00b0-4240-ba50-05ca45bf8abc` |
| Selected profile tuning | `f3641402-00b0-4240-ba50-05ca45bf8abc` |
| Selected profile bindings | `f3641403-00b0-4240-ba50-05ca45bf8abc` |
| Control | `f3641404-00b0-4240-ba50-05ca45bf8abc` |
| Motion tuning (protocol v2) | `f3641406-00b0-4240-ba50-05ca45bf8abc` |
| Angular variation (protocol v3) | `f3641407-00b0-4240-ba50-05ca45bf8abc` |
| Radial variation (protocol v4) | `f3641408-00b0-4240-ba50-05ca45bf8abc` |
| Telemetry | `f3641405-00b0-4240-ba50-05ca45bf8abc` |

All multi-byte integers are little-endian. Writable payloads are 20 bytes or less, so the
protocol does not depend on negotiating an ATT MTU larger than the BLE default.

## Device info (read, 20 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 1 | protocol version |
| 1 | 1 | profile count |
| 2 | 1 | active profile index |
| 3 | 1 | profile currently selected for editing |
| 4 | 1 | flags: bit 0 unsaved runtime edits, bit 1 telemetry supported |
| 5 | 1 | telemetry rate in Hz |
| 6 | 2 | profile schema version |
| 8 | 12 | zero-padded firmware version string |

## Profile tuning (read/write, 20 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 1 | profile index |
| 1 | 1 | bit 0 WASD smoothing enabled |
| 2 | 2 | WASD attack ms |
| 4 | 2 | WASD release ms |
| 6 | 1 | Left-Alt walk magnitude % |
| 7 | 2 | mouse sensitivity divisor |
| 9 | 2 | mouse EMA ms |
| 11 | 1 | radial response curve strength % |
| 12 | 1 | ADS sensitivity % |
| 13 | 2 | ADS blend ms |
| 15 | 1 | wheel-up target button, 0 disables |
| 16 | 1 | wheel-down target button, 0 disables |
| 17 | 2 | wheel pulse ms |
| 19 | 1 | reserved |

Writes update RAM immediately. They do not write flash.

## Bindings (read/write, 15 bytes)

Byte 0 is the profile index. Bytes 1-14 are target controller numbers for these fixed source
inputs, in order:

1. Mouse 1
2. Mouse 2
3. Mouse 3
4. Mouse 4
5. Mouse 5
6. Space
7. Left Shift
8. Left Ctrl
9. E
10. Q
11. R
12. F
13. Tab
14. Esc

Target 0 disables the mapping. Targets 1-12 use the same controller numbering documented in
[INPUT-PROFILES.md](INPUT-PROFILES.md).

## Control (write, 1-2 bytes)

| Command | Payload | Meaning |
|---:|---|---|
| `0x01` | command, profile | select which profile the read/write characteristics edit |
| `0x02` | command, profile | make a profile active; only the selected index is persisted |
| `0x03` | command | save all current profiles and the active index to NVS |
| `0x04` | command | reset the selected profile to compiled firmware defaults and save |
| `0x05` | command | reset every profile to compiled defaults and save |

## Telemetry (read/notify, 16 bytes)

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 1 | protocol version |
| 1 | 1 | active profile index |
| 2 | 1 | LX, signed int8 |
| 3 | 1 | LY, signed int8 |
| 4 | 1 | RX, signed int8 |
| 5 | 1 | RY, signed int8 |
| 6 | 2 | raw mouse DX, signed int16 |
| 8 | 2 | raw mouse DY, signed int16 |
| 10 | 2 | filtered mouse X, signed int16 |
| 12 | 2 | filtered mouse Y, signed int16 |
| 14 | 1 | current ADS multiplier % |
| 15 | 1 | flags: bit 0 stick saturation, bit 1 USB passthrough |

The default telemetry notification rate is 20 Hz. It is intentionally decoupled from the 1 kHz
mapper and USB report loop.

## Persistence model

Compiled Kconfig values are factory defaults. Once profiles are saved from the desktop app, the
runtime profile blob in NVS becomes the persisted user configuration. **Reset profile** or
**Reset all** restores the currently compiled defaults.

Changing a slider in the app changes RAM immediately. Closing the app without pressing
**Save to device** leaves those values active only until the ESP32 restarts.

## Security scope

Protocol version 1 is a local configuration channel and does not carry credentials, files or
game input. Its GATT characteristics are not application-authenticated. Keep
`APP_BLE_CONFIG=n` if the device will be used in an environment where nearby BLE clients must
not be able to change controller settings. A future protocol revision can add authenticated
pairing without changing the USB controller path.

## Motion tuning extension (BLE protocol v2)

The original 20-byte settings and 15-byte bindings characteristic remain
unchanged. Protocol v2 exposes a separate 11-byte encrypted-write characteristic:

| Offset | Field | Encoding |
|---|---|---|
| 0 | Profile index | u8, 0..2 |
| 1 | WASD steering model | u8, 0 timed arc, 1 spring/speed limit |
| 2–3 | Turn duration | u16 LE, 0..320 ms |
| 4 | Easing blend | u8, 0 linear through 100 smoothstep |
| 5–6 | Maximum turning rate | u16 LE, 90..1440 degrees/second |
| 7–8 | Spring response | u16 LE, 15..240 milliseconds |
| 9–10 | Radial speed | u16 LE, full-stick units/second × 100 (100..1200) |

The Windows app reads this characteristic only when available. Protocol v1
firmware still supports the older settings and mapping controls, while newer
controls are disabled when their characteristic is absent.

## Angular variation extension (BLE protocol v3)

Protocol v3 exposes a separate 9-byte encrypted-write characteristic:

| Offset | Field | Encoding |
|---|---|---|
| 0 | Profile index | u8, 0..2 |
| 1–2 | Opening angular variation | u16 LE, hundredths of a degree |
| 3–4 | Opening settle time | u16 LE, milliseconds |
| 5–6 | Held angular drift | u16 LE, hundredths of a degree |
| 7–8 | Angular drift goal pace | u16 LE, milliseconds |

These values affect the real left-stick report path when WASD smoothing is
enabled. Raw WASD remains unmodified.

## Radial variation extension (BLE protocol v4)

Protocol v4 uses the original range-sampling semantics documented below. Protocol v5 keeps the
same 9-byte characteristic layout but changes how those fields are interpreted by the measured
left-stick model.

Protocol v4 adds another 9-byte encrypted-write characteristic:

| Offset | Field | Encoding |
|---|---|---|
| 0 | Profile index | u8, 0..2 |
| 1 | Normal movement minimum radius | u8 percent |
| 2 | Normal movement maximum radius | u8 percent |
| 3 | Left-Alt walk minimum radius | u8 percent |
| 4 | Left-Alt walk maximum radius | u8 percent |
| 5–6 | Held radius drift | u16 LE, hundredths of a percentage point |
| 7–8 | Held radius goal pace | u16 LE, milliseconds |

Each new smoothed WASD direction samples a radius inside the active normal or
walk range. While held, the output eases toward nearby radius goals and remains
clamped inside that range. Releasing keeps the last radial scale while the
steering model returns to exact zero, preventing an outward jump on key-up.

The default smoothed ranges are 60–100% for normal movement and 20–45% for
Left-Alt walking, with ±1.50 percentage points of held-radius drift and a
650 ms radial goal pace. The legacy `walk_percent` field remains the fixed walk
magnitude for Raw mode.

## Measured radial semantics (BLE protocol v5 / profile schema v7)

Protocol v5 keeps the radial characteristic byte-for-byte compatible, but the runtime semantics
are now measurement-driven:

- normal movement targets the configured normal maximum radius (100% by default);
- normal held radial drift is disabled by default because repeated run captures remained saturated;
- `walk_percent` is the smoothed walk baseline as well as Raw-mode walk magnitude;
- walk min/max fields are safety clamps around that baseline rather than a per-move sampling range;
- held radial drift applies to walking only and defaults to ±2.00 percentage points;
- measured defaults use 110 ms attack, 6.50° opening variation and 200 ms opening settling;
- turn-radius pull-in remains 0%.

Saved v6 profiles migrate to schema v7 without changing manually tuned values. Values that still
match the previous compiled defaults are upgraded to the measured defaults. Older v5/v4/v3
migrations remain supported, and older NVS keys are left intact for recovery.

The BLE settings characteristic and all writable control/configuration
characteristics require an encrypted BLE link; first-time Just Works pairing
still does not authenticate the owner's identity.
