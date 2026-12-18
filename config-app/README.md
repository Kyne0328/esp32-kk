# KBM XInput Control

Windows desktop configurator for the `s3pad` firmware. The wired Cyclone 2 XInput profile remains connected over USB while this app uses Bluetooth LE only for settings and low-rate telemetry.

## What it controls

- Raw / FPS / Precision profile selection
- WASD smoothing, attack, release and walk magnitude
- Mouse sensitivity divisor and EMA smoothing
- Radial right-stick response curve
- ADS sensitivity and blend time
- Mouse 1-5 and keyboard button mappings
- Wheel up/down mappings and pulse duration
- Live left/right stick and mouse telemetry
- Save to NVS and reset-to-firmware-default actions

Slider changes are sent to the ESP32 after a short debounce and take effect immediately. They are
RAM-only until **Save to device** is pressed.

## Build

The frontend is plain HTML/CSS/JavaScript served directly by Tauri. There is no Node runtime,
package manager or frontend dependency tree.

Requirements on Windows:

- Rust stable toolchain with the MSVC target
- Visual Studio Build Tools / Windows SDK required by Tauri
- Microsoft WebView2 Runtime (normally present on Windows 10/11)
- Bluetooth LE adapter

Build:

```powershell
cd config-app\\src-tauri
cargo build --release
```

The executable is written to:

```text
config-appsrc-tauri	argeteleasekbm-xinput-control.exe
```

For an NSIS bundle, install the Tauri CLI and run `tauri build` from `config-app/src-tauri`.

## First use

1. Flash the new `s3pad` firmware with `CONFIG_APP_BLE_CONFIG=y`.
2. Keep Board B connected to the PC by USB as usual. Windows still sees the Cyclone 2 XInput controller.
3. Start **KBM XInput Control**.
4. The app scans for the custom service and automatically connects when exactly one bridge is found.
5. Move sliders or mappings. Changes apply live.
6. Press **Save to device** to persist all three profiles in NVS.

No CP2102 is required for normal configuration. UART remains useful for firmware logs and
debugging only.

## BLE protocol

See [../docs/BLE-CONFIG.md](../docs/BLE-CONFIG.md). The protocol deliberately keeps every writable
payload at 20 bytes or less so it does not depend on a negotiated large MTU.
