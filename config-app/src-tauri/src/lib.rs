use std::{
    collections::HashMap,
    sync::{
        atomic::{AtomicU64, Ordering},
        Arc,
    },
    time::Duration,
};

use btleplug::{
    api::{Central, Characteristic, Manager as _, Peripheral as _, ScanFilter, WriteType},
    platform::{Adapter, Manager, Peripheral},
};
use futures::StreamExt;
use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Emitter, State};
use tokio::{sync::Mutex, time};
use uuid::Uuid;

const SERVICE_UUID: Uuid = Uuid::from_u128(0xf3641400_00b0_4240_ba50_05ca45bf8abc);
const INFO_UUID: Uuid = Uuid::from_u128(0xf3641401_00b0_4240_ba50_05ca45bf8abc);
const SETTINGS_UUID: Uuid = Uuid::from_u128(0xf3641402_00b0_4240_ba50_05ca45bf8abc);
const BINDINGS_UUID: Uuid = Uuid::from_u128(0xf3641403_00b0_4240_ba50_05ca45bf8abc);
const CONTROL_UUID: Uuid = Uuid::from_u128(0xf3641404_00b0_4240_ba50_05ca45bf8abc);
const TELEMETRY_UUID: Uuid = Uuid::from_u128(0xf3641405_00b0_4240_ba50_05ca45bf8abc);
const MOTION_UUID: Uuid = Uuid::from_u128(0xf3641406_00b0_4240_ba50_05ca45bf8abc);
const VARIATION_UUID: Uuid = Uuid::from_u128(0xf3641407_00b0_4240_ba50_05ca45bf8abc);
const RADIAL_UUID: Uuid = Uuid::from_u128(0xf3641408_00b0_4240_ba50_05ca45bf8abc);

const CTRL_SELECT_EDIT: u8 = 0x01;
const CTRL_ACTIVATE: u8 = 0x02;
const CTRL_SAVE_ALL: u8 = 0x03;
const CTRL_RESET_EDIT: u8 = 0x04;
const CTRL_RESET_ALL: u8 = 0x05;

#[derive(Clone)]
struct BleConnection {
    peripheral: Peripheral,
    info: Characteristic,
    settings: Characteristic,
    bindings: Characteristic,
    motion: Option<Characteristic>,
    variation: Option<Characteristic>,
    radial: Option<Characteristic>,
    control: Characteristic,
    telemetry: Characteristic,
}

#[derive(Clone)]
struct AppState {
    adapter: Arc<Mutex<Option<Adapter>>>,
    devices: Arc<Mutex<HashMap<String, Peripheral>>>,
    connection: Arc<Mutex<Option<BleConnection>>>,
    session: Arc<AtomicU64>,
}

impl Default for AppState {
    fn default() -> Self {
        Self {
            adapter: Arc::new(Mutex::new(None)),
            devices: Arc::new(Mutex::new(HashMap::new())),
            connection: Arc::new(Mutex::new(None)),
            session: Arc::new(AtomicU64::new(0)),
        }
    }
}

#[derive(Debug, Clone, Serialize)]
struct DeviceSummary {
    id: String,
    name: String,
    rssi: Option<i16>,
}

#[derive(Debug, Clone, Serialize)]
struct BridgeInfo {
    protocol_version: u8,
    profile_count: u8,
    active_profile: u8,
    edit_profile: u8,
    dirty: bool,
    telemetry_supported: bool,
    telemetry_hz: u8,
    profile_schema_version: u16,
    firmware_version: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct ProfileConfig {
    index: u8,
    wasd_smoothing: bool,
    wasd_attack_ms: u16,
    wasd_release_ms: u16,
    walk_percent: u8,
    wasd_model: u8,
    wasd_turn_ms: u16,
    wasd_ease_percent: u8,
    wasd_rotation_dps: u16,
    wasd_spring_response_ms: u16,
    wasd_radial_speed_x100: u16,
    wasd_opening_variation_x100: u16,
    wasd_settle_ms: u16,
    wasd_held_drift_x100: u16,
    wasd_variation_pace_ms: u16,
    wasd_normal_min_percent: u8,
    wasd_normal_max_percent: u8,
    wasd_walk_min_percent: u8,
    wasd_walk_max_percent: u8,
    wasd_held_radius_drift_x100: u16,
    wasd_radius_variation_pace_ms: u16,
    mouse_scale_div: u16,
    mouse_smoothing_ms: u16,
    mouse_curve_strength: u8,
    ads_percent: u8,
    ads_blend_ms: u16,
    wheel_up_button: u8,
    wheel_down_button: u8,
    wheel_pulse_ms: u16,
    bindings: Vec<u8>,
}

#[derive(Debug, Clone, Serialize)]
struct Telemetry {
    active_profile: u8,
    lx: i8,
    ly: i8,
    rx: i8,
    ry: i8,
    raw_dx: i16,
    raw_dy: i16,
    ema_x: i16,
    ema_y: i16,
    ads_percent: u8,
    saturated: bool,
    passthrough: bool,
}

fn get_u16(data: &[u8], offset: usize) -> Result<u16, String> {
    let bytes = data
        .get(offset..offset + 2)
        .ok_or_else(|| "short BLE response".to_string())?;
    Ok(u16::from_le_bytes([bytes[0], bytes[1]]))
}

fn put_u16(data: &mut [u8], offset: usize, value: u16) {
    let bytes = value.to_le_bytes();
    data[offset] = bytes[0];
    data[offset + 1] = bytes[1];
}

fn decode_info(data: &[u8]) -> Result<BridgeInfo, String> {
    if data.len() < 8 {
        return Err(format!("device info is only {} bytes", data.len()));
    }

    let firmware_version = if data.len() > 8 {
        let bytes = &data[8..];
        let end = bytes.iter().position(|b| *b == 0).unwrap_or(bytes.len());
        String::from_utf8_lossy(&bytes[..end]).trim().to_string()
    } else {
        String::new()
    };

    Ok(BridgeInfo {
        protocol_version: data[0],
        profile_count: data[1],
        active_profile: data[2],
        edit_profile: data[3],
        dirty: data[4] & 0x01 != 0,
        telemetry_supported: data[4] & 0x02 != 0,
        telemetry_hz: data[5],
        profile_schema_version: get_u16(data, 6)?,
        firmware_version,
    })
}

fn decode_profile(
    settings: &[u8],
    bindings: &[u8],
    motion: Option<&[u8]>,
    variation: Option<&[u8]>,
    radial: Option<&[u8]>,
) -> Result<ProfileConfig, String> {
    if settings.len() != 20 {
        return Err(format!(
            "settings response is {} bytes, expected 20",
            settings.len()
        ));
    }
    if bindings.len() != 15 {
        return Err(format!(
            "bindings response is {} bytes, expected 15",
            bindings.len()
        ));
    }
    if settings[0] != bindings[0] {
        return Err("settings and bindings refer to different profiles".to_string());
    }
    if let Some(data) = motion {
        if data.len() != 11 || data[0] != settings[0] {
            return Err(
                "extended steering data has an invalid length or profile index".to_string(),
            );
        }
    }
    if let Some(data) = variation {
        if data.len() != 9 || data[0] != settings[0] {
            return Err("motion variation data has an invalid length or profile index".to_string());
        }
    }
    if let Some(data) = radial {
        if data.len() != 9 || data[0] != settings[0] {
            return Err("radial variation data has an invalid length or profile index".to_string());
        }
    }

    Ok(ProfileConfig {
        index: settings[0],
        wasd_smoothing: settings[1] & 0x01 != 0,
        wasd_attack_ms: get_u16(settings, 2)?,
        wasd_release_ms: get_u16(settings, 4)?,
        walk_percent: settings[6],
        wasd_model: motion.map_or(0, |m| m[1]),
        wasd_turn_ms: motion.map_or(u16::from_le_bytes([settings[2], settings[3]]), |m| {
            u16::from_le_bytes([m[2], m[3]])
        }),
        wasd_ease_percent: motion.map_or(100, |m| m[4]),
        wasd_rotation_dps: motion.map_or(540, |m| u16::from_le_bytes([m[5], m[6]])),
        wasd_spring_response_ms: motion.map_or(90, |m| u16::from_le_bytes([m[7], m[8]])),
        wasd_radial_speed_x100: motion.map_or(600, |m| u16::from_le_bytes([m[9], m[10]])),
        wasd_opening_variation_x100: variation.map_or(900, |v| u16::from_le_bytes([v[1], v[2]])),
        wasd_settle_ms: variation.map_or(900, |v| u16::from_le_bytes([v[3], v[4]])),
        wasd_held_drift_x100: variation.map_or(80, |v| u16::from_le_bytes([v[5], v[6]])),
        wasd_variation_pace_ms: variation.map_or(750, |v| u16::from_le_bytes([v[7], v[8]])),
        wasd_normal_min_percent: radial.map_or(60, |v| v[1]),
        wasd_normal_max_percent: radial.map_or(100, |v| v[2]),
        wasd_walk_min_percent: radial.map_or(20, |v| v[3]),
        wasd_walk_max_percent: radial.map_or(45, |v| v[4]),
        wasd_held_radius_drift_x100: radial.map_or(150, |v| u16::from_le_bytes([v[5], v[6]])),
        wasd_radius_variation_pace_ms: radial.map_or(650, |v| u16::from_le_bytes([v[7], v[8]])),
        mouse_scale_div: get_u16(settings, 7)?,
        mouse_smoothing_ms: get_u16(settings, 9)?,
        mouse_curve_strength: settings[11],
        ads_percent: settings[12],
        ads_blend_ms: get_u16(settings, 13)?,
        wheel_up_button: settings[15],
        wheel_down_button: settings[16],
        wheel_pulse_ms: get_u16(settings, 17)?,
        bindings: bindings[1..].to_vec(),
    })
}

fn encode_settings(profile: &ProfileConfig) -> Result<[u8; 20], String> {
    validate_profile(profile)?;

    let mut data = [0u8; 20];
    data[0] = profile.index;
    data[1] = u8::from(profile.wasd_smoothing);
    put_u16(&mut data, 2, profile.wasd_attack_ms);
    put_u16(&mut data, 4, profile.wasd_release_ms);
    data[6] = profile.walk_percent;
    put_u16(&mut data, 7, profile.mouse_scale_div);
    put_u16(&mut data, 9, profile.mouse_smoothing_ms);
    data[11] = profile.mouse_curve_strength;
    data[12] = profile.ads_percent;
    put_u16(&mut data, 13, profile.ads_blend_ms);
    data[15] = profile.wheel_up_button;
    data[16] = profile.wheel_down_button;
    put_u16(&mut data, 17, profile.wheel_pulse_ms);
    Ok(data)
}

fn encode_motion(profile: &ProfileConfig) -> Result<[u8; 11], String> {
    validate_profile(profile)?;
    let mut data = [0u8; 11];
    data[0] = profile.index;
    data[1] = profile.wasd_model;
    put_u16(&mut data, 2, profile.wasd_turn_ms);
    data[4] = profile.wasd_ease_percent;
    put_u16(&mut data, 5, profile.wasd_rotation_dps);
    put_u16(&mut data, 7, profile.wasd_spring_response_ms);
    put_u16(&mut data, 9, profile.wasd_radial_speed_x100);
    Ok(data)
}

fn encode_variation(profile: &ProfileConfig) -> Result<[u8; 9], String> {
    validate_profile(profile)?;
    let mut data = [0u8; 9];
    data[0] = profile.index;
    put_u16(&mut data, 1, profile.wasd_opening_variation_x100);
    put_u16(&mut data, 3, profile.wasd_settle_ms);
    put_u16(&mut data, 5, profile.wasd_held_drift_x100);
    put_u16(&mut data, 7, profile.wasd_variation_pace_ms);
    Ok(data)
}

fn encode_radial(profile: &ProfileConfig) -> Result<[u8; 9], String> {
    validate_profile(profile)?;
    let mut data = [0u8; 9];
    data[0] = profile.index;
    data[1] = profile.wasd_normal_min_percent;
    data[2] = profile.wasd_normal_max_percent;
    data[3] = profile.wasd_walk_min_percent;
    data[4] = profile.wasd_walk_max_percent;
    put_u16(&mut data, 5, profile.wasd_held_radius_drift_x100);
    put_u16(&mut data, 7, profile.wasd_radius_variation_pace_ms);
    Ok(data)
}

fn encode_bindings(profile: &ProfileConfig) -> Result<[u8; 15], String> {
    validate_profile(profile)?;
    let mut data = [0u8; 15];
    data[0] = profile.index;
    data[1..].copy_from_slice(&profile.bindings);
    Ok(data)
}

fn validate_profile(profile: &ProfileConfig) -> Result<(), String> {
    if profile.index >= 3
        || profile.wasd_attack_ms > 250
        || profile.wasd_release_ms > 250
        || profile.wasd_model > 1
        || profile.wasd_turn_ms > 320
        || profile.wasd_ease_percent > 100
        || !(90..=1440).contains(&profile.wasd_rotation_dps)
        || !(15..=240).contains(&profile.wasd_spring_response_ms)
        || !(100..=1200).contains(&profile.wasd_radial_speed_x100)
        || profile.wasd_opening_variation_x100 > 1600
        || !(200..=2000).contains(&profile.wasd_settle_ms)
        || profile.wasd_held_drift_x100 > 250
        || !(200..=1500).contains(&profile.wasd_variation_pace_ms)
        || !(1..=100).contains(&profile.wasd_normal_min_percent)
        || !(profile.wasd_normal_min_percent..=100).contains(&profile.wasd_normal_max_percent)
        || !(1..=100).contains(&profile.wasd_walk_min_percent)
        || !(profile.wasd_walk_min_percent..=100).contains(&profile.wasd_walk_max_percent)
        || profile.wasd_held_radius_drift_x100 > 1000
        || !(200..=1500).contains(&profile.wasd_radius_variation_pace_ms)
        || !(1..=100).contains(&profile.walk_percent)
        || (profile.wasd_smoothing
            && !(profile.wasd_walk_min_percent..=profile.wasd_walk_max_percent)
                .contains(&profile.walk_percent))
        || !(1..=512).contains(&profile.mouse_scale_div)
        || profile.mouse_smoothing_ms > 500
        || profile.mouse_curve_strength > 100
        || !(1..=100).contains(&profile.ads_percent)
        || profile.ads_blend_ms > 250
        || profile.wheel_up_button > 12
        || profile.wheel_down_button > 12
        || !(1..=250).contains(&profile.wheel_pulse_ms)
        || profile.bindings.len() != 14
        || profile.bindings.iter().any(|button| *button > 12)
    {
        return Err("profile contains a value outside the firmware limits".to_string());
    }
    Ok(())
}

fn decode_telemetry(data: &[u8]) -> Result<Telemetry, String> {
    if data.len() != 16 {
        return Err(format!("telemetry is {} bytes, expected 16", data.len()));
    }
    Ok(Telemetry {
        active_profile: data[1],
        lx: data[2] as i8,
        ly: data[3] as i8,
        rx: data[4] as i8,
        ry: data[5] as i8,
        raw_dx: i16::from_le_bytes([data[6], data[7]]),
        raw_dy: i16::from_le_bytes([data[8], data[9]]),
        ema_x: i16::from_le_bytes([data[10], data[11]]),
        ema_y: i16::from_le_bytes([data[12], data[13]]),
        ads_percent: data[14],
        saturated: data[15] & 0x01 != 0,
        passthrough: data[15] & 0x02 != 0,
    })
}

fn find_characteristic(
    peripheral: &Peripheral,
    uuid: Uuid,
    label: &str,
) -> Result<Characteristic, String> {
    peripheral
        .characteristics()
        .into_iter()
        .find(|characteristic| characteristic.uuid == uuid)
        .ok_or_else(|| format!("bridge is missing the {label} characteristic"))
}

async fn read_info_from(connection: &BleConnection) -> Result<BridgeInfo, String> {
    let bytes = connection
        .peripheral
        .read(&connection.info)
        .await
        .map_err(|err| format!("cannot read device info: {err}"))?;
    let info = decode_info(&bytes)?;
    if info.protocol_version != 1 && info.protocol_version != 2 {
        return Err(format!(
            "unsupported BLE configuration protocol {}",
            info.protocol_version
        ));
    }
    if info.protocol_version == 2 && connection.motion.is_none() {
        return Err("bridge reports BLE v2 but is missing extended steering settings".to_string());
    }
    Ok(info)
}

async fn send_control(
    connection: &BleConnection,
    command: u8,
    arg: Option<u8>,
) -> Result<(), String> {
    let payload = match arg {
        Some(value) => vec![command, value],
        None => vec![command],
    };
    connection
        .peripheral
        .write(&connection.control, &payload, WriteType::WithResponse)
        .await
        .map_err(|err| format!("configuration command failed: {err}"))
}

#[tauri::command]
async fn scan_bridges(state: State<'_, AppState>) -> Result<Vec<DeviceSummary>, String> {
    let manager = Manager::new()
        .await
        .map_err(|err| format!("cannot initialize Bluetooth: {err}"))?;
    let adapters = manager
        .adapters()
        .await
        .map_err(|err| format!("cannot enumerate Bluetooth adapters: {err}"))?;
    let adapter = adapters
        .into_iter()
        .next()
        .ok_or_else(|| "no Bluetooth adapter is available".to_string())?;

    adapter
        .start_scan(ScanFilter {
            services: vec![SERVICE_UUID],
        })
        .await
        .map_err(|err| format!("cannot start BLE scan: {err}"))?;
    time::sleep(Duration::from_millis(2200)).await;
    let _ = adapter.stop_scan().await;

    let peripherals = adapter
        .peripherals()
        .await
        .map_err(|err| format!("cannot read BLE scan results: {err}"))?;

    let mut summaries = Vec::new();
    let mut devices = HashMap::new();

    for peripheral in peripherals {
        let Some(properties) = peripheral
            .properties()
            .await
            .map_err(|err| format!("cannot read BLE device properties: {err}"))?
        else {
            continue;
        };

        let name = properties
            .local_name
            .clone()
            .unwrap_or_else(|| "KBM XInput Bridge".to_string());
        let service_match = properties.services.iter().any(|uuid| *uuid == SERVICE_UUID);
        let name_match = name.contains("KBM XInput");
        if !service_match && !name_match {
            continue;
        }

        let id = peripheral.id().to_string();
        summaries.push(DeviceSummary {
            id: id.clone(),
            name,
            rssi: properties.rssi,
        });
        devices.insert(id, peripheral);
    }

    summaries.sort_by(|a, b| b.rssi.unwrap_or(i16::MIN).cmp(&a.rssi.unwrap_or(i16::MIN)));
    *state.adapter.lock().await = Some(adapter);
    *state.devices.lock().await = devices;
    Ok(summaries)
}

#[tauri::command]
async fn connect_bridge(
    id: String,
    app: AppHandle,
    state: State<'_, AppState>,
) -> Result<BridgeInfo, String> {
    /* A device-picker reconnect must not leave the previous peripheral subscribed in the
     * background. Invalidate its notification task before establishing the new session. */
    state.session.fetch_add(1, Ordering::SeqCst);
    if let Some(old) = state.connection.lock().await.take() {
        let _ = old.peripheral.unsubscribe(&old.telemetry).await;
        if old.peripheral.is_connected().await.unwrap_or(false) {
            let _ = old.peripheral.disconnect().await;
        }
    }

    let peripheral = state
        .devices
        .lock()
        .await
        .get(&id)
        .cloned()
        .ok_or_else(|| "that device is no longer in the scan results".to_string())?;

    if !peripheral
        .is_connected()
        .await
        .map_err(|err| format!("cannot query connection state: {err}"))?
    {
        peripheral
            .connect()
            .await
            .map_err(|err| format!("cannot connect to bridge: {err}"))?;
    }

    peripheral
        .discover_services()
        .await
        .map_err(|err| format!("cannot discover bridge services: {err}"))?;

    let connection = BleConnection {
        info: find_characteristic(&peripheral, INFO_UUID, "info")?,
        settings: find_characteristic(&peripheral, SETTINGS_UUID, "settings")?,
        bindings: find_characteristic(&peripheral, BINDINGS_UUID, "bindings")?,
        motion: peripheral
            .characteristics()
            .into_iter()
            .find(|ch| ch.uuid == MOTION_UUID),
        variation: peripheral
            .characteristics()
            .into_iter()
            .find(|ch| ch.uuid == VARIATION_UUID),
        radial: peripheral
            .characteristics()
            .into_iter()
            .find(|ch| ch.uuid == RADIAL_UUID),
        control: find_characteristic(&peripheral, CONTROL_UUID, "control")?,
        telemetry: find_characteristic(&peripheral, TELEMETRY_UUID, "telemetry")?,
        peripheral: peripheral.clone(),
    };

    let info = read_info_from(&connection).await?;

    let mut notifications = peripheral
        .notifications()
        .await
        .map_err(|err| format!("cannot open telemetry stream: {err}"))?;
    peripheral
        .subscribe(&connection.telemetry)
        .await
        .map_err(|err| format!("cannot subscribe to telemetry: {err}"))?;

    let session_id = state.session.fetch_add(1, Ordering::SeqCst) + 1;
    *state.connection.lock().await = Some(connection.clone());

    let session = state.session.clone();
    let connection_slot = state.connection.clone();
    let event_app = app.clone();
    tokio::spawn(async move {
        while let Some(notification) = notifications.next().await {
            if session.load(Ordering::SeqCst) != session_id {
                return;
            }
            if notification.uuid == TELEMETRY_UUID {
                if let Ok(telemetry) = decode_telemetry(&notification.value) {
                    let _ = event_app.emit("bridge-telemetry", telemetry);
                }
            }
        }

        if session.load(Ordering::SeqCst) == session_id {
            *connection_slot.lock().await = None;
            let _ = event_app.emit("bridge-disconnected", ());
        }
    });

    let _ = app.emit("bridge-connected", info.clone());
    Ok(info)
}

#[tauri::command]
async fn disconnect_bridge(app: AppHandle, state: State<'_, AppState>) -> Result<(), String> {
    state.session.fetch_add(1, Ordering::SeqCst);
    let connection = state.connection.lock().await.take();
    if let Some(connection) = connection {
        let _ = connection
            .peripheral
            .unsubscribe(&connection.telemetry)
            .await;
        if connection.peripheral.is_connected().await.unwrap_or(false) {
            connection
                .peripheral
                .disconnect()
                .await
                .map_err(|err| format!("cannot disconnect bridge: {err}"))?;
        }
    }
    let _ = app.emit("bridge-disconnected", ());
    Ok(())
}

#[tauri::command]
async fn get_bridge_info(state: State<'_, AppState>) -> Result<BridgeInfo, String> {
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;
    read_info_from(connection).await
}

#[tauri::command]
async fn read_profile(index: u8, state: State<'_, AppState>) -> Result<ProfileConfig, String> {
    if index >= 3 {
        return Err("profile index is out of range".to_string());
    }

    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;

    send_control(connection, CTRL_SELECT_EDIT, Some(index)).await?;
    let settings = connection
        .peripheral
        .read(&connection.settings)
        .await
        .map_err(|err| format!("cannot read profile tuning: {err}"))?;
    let bindings = connection
        .peripheral
        .read(&connection.bindings)
        .await
        .map_err(|err| format!("cannot read profile mappings: {err}"))?;
    let motion = if let Some(ch) = &connection.motion {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read extended steering settings: {err}"))?,
        )
    } else {
        None
    };
    let variation = if let Some(ch) = &connection.variation {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read motion variation settings: {err}"))?,
        )
    } else {
        None
    };
    let radial = if let Some(ch) = &connection.radial {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read radial variation settings: {err}"))?,
        )
    } else {
        None
    };
    decode_profile(
        &settings,
        &bindings,
        motion.as_deref(),
        variation.as_deref(),
        radial.as_deref(),
    )
}

#[tauri::command]
async fn write_profile(profile: ProfileConfig, state: State<'_, AppState>) -> Result<(), String> {
    let settings = encode_settings(&profile)?;
    let bindings = encode_bindings(&profile)?;
    let motion = encode_motion(&profile)?;
    let variation = encode_variation(&profile)?;
    let radial = encode_radial(&profile)?;
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;

    /* A profile uses two GATT characteristics. Snapshot the old values so that
     * a partial write or failed readback cannot silently leave mixed settings. */
    send_control(connection, CTRL_SELECT_EDIT, Some(profile.index)).await?;
    let previous_settings = connection
        .peripheral
        .read(&connection.settings)
        .await
        .map_err(|err| format!("cannot snapshot profile tuning: {err}"))?;
    let previous_bindings = connection
        .peripheral
        .read(&connection.bindings)
        .await
        .map_err(|err| format!("cannot snapshot profile bindings: {err}"))?;
    let previous_motion = if let Some(ch) = &connection.motion {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot snapshot steering values: {err}"))?,
        )
    } else {
        None
    };
    let previous_variation = if let Some(ch) = &connection.variation {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot snapshot variation values: {err}"))?,
        )
    } else {
        None
    };
    let previous_radial = if let Some(ch) = &connection.radial {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot snapshot radial variation values: {err}"))?,
        )
    } else {
        None
    };
    if previous_settings.len() != settings.len()
        || previous_bindings.len() != bindings.len()
        || previous_motion
            .as_ref()
            .is_some_and(|data| data.len() != motion.len())
        || previous_variation
            .as_ref()
            .is_some_and(|data| data.len() != variation.len())
        || previous_radial
            .as_ref()
            .is_some_and(|data| data.len() != radial.len())
    {
        return Err("bridge profile schema differs from desktop app".to_string());
    }

    let apply_result: Result<(), String> = async {
        connection
            .peripheral
            .write(&connection.settings, &settings, WriteType::WithResponse)
            .await
            .map_err(|err| format!("cannot update profile tuning: {err}"))?;
        connection
            .peripheral
            .write(&connection.bindings, &bindings, WriteType::WithResponse)
            .await
            .map_err(|err| format!("cannot update profile mappings: {err}"))?;
        if let Some(ch) = &connection.motion {
            connection
                .peripheral
                .write(ch, &motion, WriteType::WithResponse)
                .await
                .map_err(|err| format!("cannot update steering values: {err}"))?;
        }
        if let Some(ch) = &connection.variation {
            connection
                .peripheral
                .write(ch, &variation, WriteType::WithResponse)
                .await
                .map_err(|err| format!("cannot update variation values: {err}"))?;
        }
        if let Some(ch) = &connection.radial {
            connection
                .peripheral
                .write(ch, &radial, WriteType::WithResponse)
                .await
                .map_err(|err| format!("cannot update radial variation values: {err}"))?;
        }
        let stored_settings = connection
            .peripheral
            .read(&connection.settings)
            .await
            .map_err(|err| format!("cannot verify profile tuning: {err}"))?;
        let stored_bindings = connection
            .peripheral
            .read(&connection.bindings)
            .await
            .map_err(|err| format!("cannot verify profile mappings: {err}"))?;
        let stored_motion = if let Some(ch) = &connection.motion {
            Some(
                connection
                    .peripheral
                    .read(ch)
                    .await
                    .map_err(|err| format!("cannot verify steering values: {err}"))?,
            )
        } else {
            None
        };
        let stored_variation = if let Some(ch) = &connection.variation {
            Some(
                connection
                    .peripheral
                    .read(ch)
                    .await
                    .map_err(|err| format!("cannot verify variation values: {err}"))?,
            )
        } else {
            None
        };
        let stored_radial = if let Some(ch) = &connection.radial {
            Some(
                connection
                    .peripheral
                    .read(ch)
                    .await
                    .map_err(|err| format!("cannot verify radial variation values: {err}"))?,
            )
        } else {
            None
        };
        if stored_settings != settings
            || stored_bindings != bindings
            || stored_motion
                .as_deref()
                .is_some_and(|data| data != motion.as_slice())
            || stored_variation
                .as_deref()
                .is_some_and(|data| data != variation.as_slice())
            || stored_radial
                .as_deref()
                .is_some_and(|data| data != radial.as_slice())
        {
            return Err("bridge returned different values after profile update".to_string());
        }
        Ok(())
    }
    .await;

    if let Err(reason) = apply_result {
        /* Rollback is best effort: the BLE link itself may be gone. Surface a
         * separate error if restoration could not be confirmed. */
        let restore_settings = connection
            .peripheral
            .write(
                &connection.settings,
                &previous_settings,
                WriteType::WithResponse,
            )
            .await;
        let restore_bindings = connection
            .peripheral
            .write(
                &connection.bindings,
                &previous_bindings,
                WriteType::WithResponse,
            )
            .await;
        let restore_motion = if let (Some(ch), Some(data)) = (&connection.motion, &previous_motion)
        {
            connection
                .peripheral
                .write(ch, data, WriteType::WithResponse)
                .await
        } else {
            Ok(())
        };
        let restore_variation =
            if let (Some(ch), Some(data)) = (&connection.variation, &previous_variation) {
                connection
                    .peripheral
                    .write(ch, data, WriteType::WithResponse)
                    .await
            } else {
                Ok(())
            };
        let restore_radial = if let (Some(ch), Some(data)) = (&connection.radial, &previous_radial)
        {
            connection
                .peripheral
                .write(ch, data, WriteType::WithResponse)
                .await
        } else {
            Ok(())
        };
        if restore_settings.is_err()
            || restore_bindings.is_err()
            || restore_motion.is_err()
            || restore_variation.is_err()
            || restore_radial.is_err()
        {
            return Err(format!(
                "{reason}; rollback failed, reconnect and verify the profile"
            ));
        }
        return Err(format!("{reason}; previous profile values were restored"));
    }
    Ok(())
}

#[tauri::command]
async fn activate_profile(index: u8, state: State<'_, AppState>) -> Result<BridgeInfo, String> {
    if index >= 3 {
        return Err("profile index is out of range".to_string());
    }
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;
    send_control(connection, CTRL_ACTIVATE, Some(index)).await?;
    read_info_from(connection).await
}

#[tauri::command]
async fn save_profiles(state: State<'_, AppState>) -> Result<BridgeInfo, String> {
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;
    send_control(connection, CTRL_SAVE_ALL, None).await?;
    read_info_from(connection).await
}

#[tauri::command]
async fn reset_profile(index: u8, state: State<'_, AppState>) -> Result<ProfileConfig, String> {
    if index >= 3 {
        return Err("profile index is out of range".to_string());
    }
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;
    send_control(connection, CTRL_SELECT_EDIT, Some(index)).await?;
    send_control(connection, CTRL_RESET_EDIT, None).await?;

    let settings = connection
        .peripheral
        .read(&connection.settings)
        .await
        .map_err(|err| format!("cannot read reset profile tuning: {err}"))?;
    let bindings = connection
        .peripheral
        .read(&connection.bindings)
        .await
        .map_err(|err| format!("cannot read reset profile mappings: {err}"))?;
    let motion = if let Some(ch) = &connection.motion {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read reset steering values: {err}"))?,
        )
    } else {
        None
    };
    let variation = if let Some(ch) = &connection.variation {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read reset variation values: {err}"))?,
        )
    } else {
        None
    };
    let radial = if let Some(ch) = &connection.radial {
        Some(
            connection
                .peripheral
                .read(ch)
                .await
                .map_err(|err| format!("cannot read reset radial variation values: {err}"))?,
        )
    } else {
        None
    };
    decode_profile(
        &settings,
        &bindings,
        motion.as_deref(),
        variation.as_deref(),
        radial.as_deref(),
    )
}

#[tauri::command]
async fn reset_all_profiles(state: State<'_, AppState>) -> Result<BridgeInfo, String> {
    let guard = state.connection.lock().await;
    let connection = guard
        .as_ref()
        .ok_or_else(|| "bridge is not connected".to_string())?;
    send_control(connection, CTRL_RESET_ALL, None).await?;
    read_info_from(connection).await
}

pub fn run() {
    tauri::Builder::default()
        .manage(AppState::default())
        .invoke_handler(tauri::generate_handler![
            scan_bridges,
            connect_bridge,
            disconnect_bridge,
            get_bridge_info,
            read_profile,
            write_profile,
            activate_profile,
            save_profiles,
            reset_profile,
            reset_all_profiles
        ])
        .run(tauri::generate_context!())
        .expect("error while running KBM XInput Control");
}
