# ESP32 KBM → Cyclone 2 XInput Bridge

A production-oriented ESP32 bridge that converts **keyboard and mouse input into a wired XInput controller**, using a measured **GameSir Cyclone 2 USB profile** and a configurable analog-motion engine instead of fixed WASD stick coordinates.

The USB build uses two ESP32-S3 boards: one reads the keyboard/mouse as a USB host, the other presents the controller to Windows. A separate BLE configuration link lets the Windows app tune profiles live without disconnecting the USB controller.

> The project is built for controller-input research, compatibility work, and first-party anti-cheat evaluation. Device identity, transport behavior, and input behavior are kept as separate layers so they can be measured independently.

## Configuration app

The repository includes **KBM XInput Control**, a Tauri-based Windows application for live tuning and telemetry. The captures below use the current app design and the measured/default profile values used by the firmware.

### Movement

![KBM XInput Control — Movement](docs/images/config-app-movement.svg)

### Aim

![KBM XInput Control — Aim](docs/images/config-app-aim.svg)

### Diagnostics

![KBM XInput Control — Diagnostics](docs/images/config-app-diagnostics.svg)

The app can edit WASD response, motion variation, walk/run behavior, mouse response, ADS, mappings and profiles over BLE. USB XInput stays connected while settings are changed. Slider changes apply live; **Save to device** persists profiles to NVS.

See [config-app/README.md](config-app/README.md) and [docs/BLE-CONFIG.md](docs/BLE-CONFIG.md).

---

## What makes this bridge different

Most simple KBM-to-controller adapters map keys to fixed stick coordinates. That creates very artificial movement: exact cardinals, exact diagonals, instantaneous acceleration and identical repeated transitions.

This project instead treats keyboard input as a **target direction** and generates a continuous analog-stick trajectory toward it.

- **Stateful WASD dynamics** — persistent position/velocity state, bounded acceleration, through-center reversals, measured opening/settling and exact-zero release.
- **Measured radial behavior** — normal movement targets the outer radius; Walk uses a configurable deterministic baseline. Timer-driven held drift is off by default.
- **Mouse → right stick dynamics** — sensitivity, EMA smoothing, radial response, ADS, bounded velocity/acceleration and deterministic recentering.
- **Profiles** — Raw, FPS and Precision, with persistent NVS storage.
- **Live BLE configuration** — tune the bridge without reflashing or disconnecting XInput.
- **Cyclone 2 USB profile** — the main USB build uses the measured <code>3537:1053</code> Cyclone 2 identity and two-interface USB layout.
- **Auxiliary Cyclone HID channel** — includes the public 214-byte HID report descriptor and the observed <code>0x0F / 0x10 / 0x12</code> vendor-report path.
- **1 kHz USB path** — 1 ms XInput IN interval and 1 kHz mapper target on the S3 USB build.
- **Keyboard/mouse passthrough** — <code>Ctrl+Alt+G</code> swaps the USB identity to plain HID keyboard + mouse.
- **Measurement tooling** — XInput capture, stick-physics analysis, gameplay trajectory statistics, trace comparison and built-binary USB descriptor validation.
- **CI coverage** — host-side tests plus firmware builds for the supported ESP32 roles.

---

## Architecture

### USB / Cyclone 2 path

~~~text
Keyboard / Mouse
       │
       ▼
┌───────────────────────┐
│ ESP32-S3 #1           │
│ USB Host + HID parser │
└──────────┬────────────┘
           │ UART
           ▼
┌───────────────────────────────┐
│ ESP32-S3 #2                   │
│ Input mapper + motion engine  │
│ Cyclone 2 USB device profile  │
└──────────┬────────────────────┘
           │ USB
           ▼
      Windows / XInput
~~~

Configuration is deliberately separate:

~~~text
KBM XInput Control
        ⇅ BLE
    ESP32-S3 #2
        │
  profiles / tuning
        │
USB XInput remains connected
~~~

The input pipeline is:

~~~text
keyboard / mouse
       │
       ├──────── WASD ────────► target direction/radius
       │                              │
       │                              ▼
       │                     stateful left-stick dynamics
       │                     position + velocity + bounded
       │                     acceleration + center reversal
       │                              │
       │                              ▼
       │                            LX / LY
       │
       └──────── mouse ───────► EMA + radial response + ADS
                                      │
                                      ▼
                               desired aim target
                                      │
                                      ▼
                              bounded right-stick dynamics
                              position + velocity + recenter
                                      │
                                      ▼
                                    RX / RY
~~~


---

## Quick start — USB build

The full bench setup is documented in [docs/WIRING-USB.md](docs/WIRING-USB.md).

Build and flash the input-side S3:

~~~powershell
scripts\build-native-win.ps1 esp32s3 s3input
scripts\flash-win.ps1 COM<n> esp32s3 s3input
~~~

Build and flash the controller-side S3:

~~~powershell
scripts\build-native-win.ps1 esp32s3 s3pad
scripts\flash-win.ps1 COM<m> esp32s3 s3pad
~~~

For normal settings changes you do **not** need a CP2102/USB-UART connection. The <code>s3pad</code> exposes its configuration service over BLE while remaining connected to the PC as the wired controller. UART is still useful for logs and low-level debugging.

Build the Windows configuration app:

~~~powershell
cd config-app\src-tauri
cargo build --release
~~~

The release executable is generated under:

~~~text
config-app\src-tauri\target\release\
~~~

---

## Cyclone 2 USB profile

The current main USB profile is based on the owner's physical GameSir Cyclone 2 in wired XInput mode.

| Property | Main USB profile |
|---|---|
| VID | <code>0x3537</code> |
| PID | <code>0x1053</code> |
| Device revision | <code>0x0352</code> |
| USB version | <code>2.00</code> |
| EP0 | 64 bytes |
| Device class | <code>00 / 00 / 00</code> |
| Product string | <code>Xbox 360 Controller for Windows</code> |
| Configurations | 1 |
| Interfaces | 2 |
| XUSB interface | <code>FF / 5D / 01</code> |
| XInput IN | <code>0x82</code>, 32 B, 1 ms |
| XInput OUT | <code>0x02</code>, 32 B, 8 ms |
| Auxiliary HID IN | <code>0x84</code>, 64 B, 1 ms |
| Auxiliary HID OUT | <code>0x04</code>, 64 B, 5 ms |
| Auxiliary HID report descriptor | 214 bytes |

The **80-byte USB configuration layout and 16-byte XUSB <code>0x21</code> descriptor were captured from the physical controller**. The 214-byte auxiliary HID report descriptor comes from public GameSir/Cyclone reverse-engineering data and was cross-checked against the controller's observed interface layout and report traffic.

The built <code>s3pad</code> image is checked by [scripts/check_xinput_descriptor.py](scripts/check_xinput_descriptor.py), so descriptor drift is caught in CI instead of relying on source inspection.

### Auxiliary HID behavior currently implemented

The secondary HID interface supports the observed/documented vendor path:

- <code>0x0F</code> host → controller commands
- <code>0x10</code> controller responses
- <code>0x12</code> live state reports
- <code>0xF2</code> heartbeat handling
- measured approximately 2-second live-stream timeout after heartbeat stops
- profile Get/Set response framing
- documented auxiliary rumble command
- live control state and timestamp fields

Unknown firmware-specific register contents are not invented. The bridge also has no physical IMU, so unverified gyro/accelerometer fields are kept neutral rather than filled with arbitrary noise.

---

## Human-like left-stick motion

The FPS profile is designed around measured controller movement rather than exact digital-to-analog jumps.

### Current measured defaults

| Setting | Default |
|---|---:|
| Normal held radius | 100% |
| Walk baseline | 45% |
| Walk clamp | 20–80% |
| Walk held-radius drift | ±2.00 percentage points |
| Attack | 110 ms |
| Opening variation max | 6.50° |
| Opening settling | 200 ms |
| Ongoing angular drift | 0.80° |
| Variation pace | 750 ms |
| Turn pull-in | 0% |

Release remains configurable because the available real-controller captures were not stable enough to treat it as a fixed controller constant.

### What the controls mean

- **Attack** — time from center toward the requested movement magnitude.
- **Release** — return behavior when an axis is released.
- **Opening variation** — a fresh bounded angular offset when a new movement begins.
- **Settling** — how gradually that opening offset fades toward the requested direction.
- **Ongoing drift** — small angular movement that continues while the direction is held.
- **Variation pace** — how often the held-drift target changes.
- **Walk baseline** — target magnitude while Walk is active.
- **Held-radius drift** — small smooth magnitude changes around the Walk baseline.

The direction guards prevent the variation layer from reversing the direction actually requested by the player.

A fixed adapter might repeatedly emit:

~~~text
W → (0, 32767)
W → (0, 32767)
W → (0, 32767)
~~~

The motion engine instead produces a continuous trajectory that approaches and moves around the intended target while remaining bounded by the configured profile.

Raw mode bypasses the motion-variation layer when deterministic output is required.

---

## Mouse → right-stick model

Mouse motion is mapped radially onto the right stick with:

- configurable sensitivity divisor
- EMA smoothing expressed in time
- radial soft-center response shaping
- circular clamping
- right-mouse-button ADS scale
- configurable ADS blend time

The configuration app previews the response curve and exposes low-rate BLE telemetry without replacing the latency-sensitive USB path.

---

## Input mapping

The default XInput mapping is:

| Input | Controller output |
|---|---|
| <code>W / A / S / D</code> | Left stick |
| Arrow keys | D-pad |
| Mouse movement | Right stick |
| Mouse 1 | RT |
| Mouse 2 | LT |
| Mouse 3 | R3 |
| <code>Space</code> | A |
| Left <code>Shift</code> | L3 |
| Left <code>Ctrl</code> | B |
| <code>E</code> | X |
| <code>Q</code> | Y |
| <code>R</code> | LB |
| <code>F</code> | RB |
| <code>Tab</code> | View |
| <code>Esc</code> | Menu |

Mouse 1–5, keyboard buttons and wheel pulses can be remapped through the profile system.

---

## Controller measurement & validation

The project intentionally separates **measurement** from **modeling**. Constants should come from captures where practical rather than from guessed “humanization” values.

| Tool | Purpose |
|---|---|
| [scripts/capture_xinput.py](scripts/capture_xinput.py) | Capture Windows-observed XInput state and packet changes |
| [scripts/analyze_stick_physics.py](scripts/analyze_stick_physics.py) | Analyze center, held radius/angle, opening, turns, press/release and sweeps |
| [scripts/compare_input_traces.py](scripts/compare_input_traces.py) | Compare controller/API traces |
| [scripts/check_xinput_descriptor.py](scripts/check_xinput_descriptor.py) | Validate the USB identity in the built firmware image |
| [scripts/xinput_rumble.py](scripts/xinput_rumble.py) | Verify XInput state and host → controller rumble traffic |

Capture procedures are documented in:

- [docs/CONTROLLER-PHYSICS-CAPTURE.md](docs/CONTROLLER-PHYSICS-CAPTURE.md)
- [docs/CONTROLLER-VALIDATION.md](docs/CONTROLLER-VALIDATION.md)
- [docs/INPUT-PROFILES.md](docs/INPUT-PROFILES.md)

The USBPcap work used for the Cyclone profile also separates endpoint polling frequency from actual completed reports. A 1 ms endpoint interval does not imply that an unchanged XInput state must be retransmitted every millisecond.

---

## Current fidelity status

### Implemented / evidence-backed

- Cyclone 2 <code>3537:1053</code>, revision <code>0352</code>
- EP0 and device/configuration layout
- two-interface XUSB + auxiliary HID structure
- captured endpoint addresses, sizes and intervals
- captured 16-byte XUSB vendor descriptor
- public 214-byte Cyclone/GameSir auxiliary HID descriptor
- normal 20-byte XInput state reports
- change-driven XInput publication behavior
- auxiliary HID <code>0x0F / 0x10 / 0x12</code> transport
- heartbeat-controlled live-state streaming
- measured 1 ms auxiliary report cadence while active
- measured WASD attack/opening/settling/radial defaults
- BLE configuration protocol and Windows UI

### Still being measured / refined

- exact Cyclone stick output quantization
- center offset and idle-noise distribution
- positive/negative and X/Y quantization asymmetry
- return hysteresis
- complete GameSir register map
- firmware-specific auxiliary commands
- real IMU behavior
- any remaining raw USB packet quirks not visible through the current captures

Those items remain explicit instead of being replaced with invented behavior.

---

## Bluetooth LE transport

The project also retains the original one-chip BLE transport. In that mode the ESP32 acts as a BLE central for the keyboard and mouse and as a BLE gamepad peripheral toward the PC.

~~~text
BLE keyboard ─┐
              ├─→ ESP32 ─→ BLE gamepad ─→ Windows
BLE mouse   ──┘
~~~

The BLE and USB transports share the mapper and profile logic, but they have different transport constraints. USB is the primary path for the Cyclone 2 profile and 1 kHz controller work.

---

## Hardware

### USB configuration

- 2× ESP32-S3 boards
- powered USB hub for keyboard/mouse input
- USB-C/OTG connection as appropriate for the host board
- UART connection between the S3 boards
- common ground
- optional USB-UART adapter for logs/flashing workflow

See [docs/WIRING-USB.md](docs/WIRING-USB.md) for the current bench wiring and flashing notes.

### BLE configuration

A single supported ESP32 can run the BLE-only bridge. See the build defaults under <code>firmware/sdkconfig.defaults.*</code> and the detailed engineering notes in [AGENTS.md](AGENTS.md).

---

## Passthrough mode

<code>Ctrl+Alt+G</code> switches the USB device between the controller identity and plain keyboard/mouse passthrough.

| Mode | USB identity | Windows behavior |
|---|---|---|
| Controller | <code>3537:1053</code> | Cyclone 2 XUSB + auxiliary HID |
| Passthrough | <code>303A:4004</code> | Standard HID keyboard + mouse |

Switching identity requires USB re-enumeration, so XInput temporarily disconnects while passthrough mode is active.

---

## Repository layout

~~~text
firmware/       ESP-IDF firmware and per-role defaults
config-app/     Windows/Tauri BLE configuration application
scripts/        build, flash, capture, validation and analysis tools
tests/          host-side regression tests
docs/           wiring, protocol, profiles and measurement documentation
AGENTS.md       engineering notes and evidence behind implementation decisions
~~~

---

## Research scope

This repository is used as a **first-party controller-input and anti-cheat evaluation platform**.

The useful distinction is not simply “real controller vs emulator.” The project keeps three things separable:

1. **USB identity** — descriptors, interfaces, endpoints and strings.
2. **Transport behavior** — timing, heartbeat, change publication and auxiliary reports.
3. **Input behavior** — stick trajectories, radial behavior, variation and mouse shaping.

That makes it possible to test whether a detector is reacting to a genuine behavioral signal or merely to a simplistic fingerprint such as exact 45° angles, fixed radii, VID/PID, or endpoint interval.

---

## Known limitations

- Windows/XInput is the primary target.
- Exact Cyclone stick quantization and idle-center statistics are still being measured.
- The auxiliary HID implementation intentionally does not fabricate unknown GameSir register values or IMU data.
- BLE hardware/connection behavior varies across ESP32 controller families; see [AGENTS.md](AGENTS.md) and [docs/CONTROLLER-VALIDATION.md](docs/CONTROLLER-VALIDATION.md).
- The configuration app requires BLE for settings even though game input itself can remain entirely USB.

---

## License and attribution

This project is released under the MIT License — see [LICENSE](LICENSE).

Third-party code, captured descriptor provenance and upstream licenses are documented in [THIRD-PARTY.md](THIRD-PARTY.md).

The project is not affiliated with or endorsed by GameSir, Microsoft or Espressif. Product names and protocol identifiers are used for interoperability, measurement and compatibility research.
