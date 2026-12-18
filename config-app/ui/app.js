(() => {
  "use strict";

  const tauri = window.__TAURI__;
  if (!tauri?.core?.invoke || !tauri?.event?.listen) {
    document.body.innerHTML = "<p style='padding:24px;font-family:sans-serif'>This interface must run inside the Tauri desktop app.</p>";
    return;
  }

  const { invoke } = tauri.core;
  const { listen } = tauri.event;

  const PROFILE_NAMES = ["Raw", "FPS", "Precision"];
  const INPUT_NAMES = [
    "Mouse 1", "Mouse 2", "Mouse 3", "Mouse 4", "Mouse 5",
    "Space", "Left Shift", "Left Ctrl", "E", "Q", "R", "F", "Tab", "Esc"
  ];
  const BUTTON_NAMES = [
    "Disabled", "RT", "LT", "R3", "A", "L3", "B", "X", "Y", "LB", "RB", "View", "Menu"
  ];

  const state = {
    connected: false,
    connecting: false,
    deviceName: "",
    info: null,
    profile: null,
    selectedProfile: 1,
    telemetry: null,
    hydrating: false,
    unsaved: false,
    liveWriteTimer: null,
    writeChain: Promise.resolve(),
    writeEpoch: 0,
    writeRevision: 0,
    toastTimer: null
  };

  const $ = (id) => document.getElementById(id);
  const qsa = (selector) => [...document.querySelectorAll(selector)];

  function showToast(message, error = false) {
    const toast = $("toast");
    toast.textContent = message;
    toast.classList.toggle("is-error", error);
    toast.classList.add("is-visible");
    clearTimeout(state.toastTimer);
    state.toastTimer = setTimeout(() => toast.classList.remove("is-visible"), 2800);
  }

  function errorMessage(error) {
    if (typeof error === "string") return error;
    if (error?.message) return error.message;
    return String(error);
  }

  function setBusy(message) {
    $("live-state").textContent = message;
  }

  // Input Lab runs in an isolated, same-origin iframe. Only explicitly mapped
  // device-backed fields are copied from the preview into a connected bridge.
  function labSend(type, profile = null) {
    const frame = $("lab-frame");
    if (!frame?.contentWindow) return;
    frame.contentWindow.postMessage({ type, profile }, window.location.origin);
  }

  function wireLab() {
    $("lab-frame").addEventListener("load", () => {
      if (state.profile) labSend("lab-load-profile", state.profile);
    });
    $("lab-sync").addEventListener("click", () => {
      if (!state.profile) {
        showToast("Connect a bridge to load its tuning, or use the lab offline.");
        return;
      }
      labSend("lab-load-profile", state.profile);
      showToast("Compatible device tuning loaded into the local preview.");
    });
    $("lab-import").addEventListener("click", () => {
      if (!state.connected || !state.profile) return;
      labSend("lab-export");
    });
    window.addEventListener("message", event => {
      if (event.origin !== window.location.origin ||
          event.source !== $("lab-frame").contentWindow ||
          event.data?.type !== "lab-compatible-tuning") return;
      if (!state.connected || !state.profile) return;
      const tuning = event.data.tuning || {};
      const fields = {
        wasd_attack_ms: "wasd-attack",
        wasd_release_ms: "wasd-release",
        walk_percent: "walk-percent",
        mouse_smoothing_ms: "mouse-smoothing",
        mouse_curve_strength: "curve-strength",
        ads_percent: "ads-percent",
        ...(state.info?.protocol_version >= 2 ? {
          wasd_turn_ms: "wasd-turn",
          wasd_ease_percent: "wasd-ease",
          wasd_rotation_dps: "rotation-rate",
          wasd_spring_response_ms: "spring-response",
          wasd_radial_speed_x100: "radial-speed"
        } : {}),
        ...(state.info?.protocol_version >= 3 ? {
          wasd_opening_variation_x100: "opening-variation",
          wasd_settle_ms: "variation-settle",
          wasd_held_drift_x100: "held-drift",
          wasd_variation_pace_ms: "variation-pace"
        } : {}),
        ...(state.info?.protocol_version >= 5 ? {
          wasd_normal_min_percent: "normal-min-radius",
          wasd_normal_max_percent: "normal-max-radius",
          wasd_walk_min_percent: "walk-min-radius",
          wasd_walk_max_percent: "walk-max-radius",
          wasd_held_radius_drift_x100: "held-radius-drift",
          wasd_radius_variation_pace_ms: "radial-variation-pace"
        } : {})
      };
      for (const [field, id] of Object.entries(fields)) {
        const control = $(id);
        const val = Number(tuning[field]);
        if (!Number.isFinite(val)) continue;
        control.value = String(Math.round(Math.max(Number(control.min),
                                   Math.min(Number(control.max), val))));
      }
      if (state.info?.protocol_version >= 2 && Number.isFinite(Number(tuning.wasd_model))) {
        $("wasd-model").value = String(tuning.wasd_model);
      }
      updateModelUi();
      updateValueLabels();
      queueLiveWrite();
      showToast("Supported tuning, including motion variation when available, is applying to the bridge.");
    });
  }

  function updateConnectionUi() {
    const card = $("connection-card");
    card.classList.toggle("is-connected", state.connected);
    $("connection-title").textContent = state.connected ? state.deviceName || "KBM XInput Bridge" : "Bridge offline";
    $("connection-subtitle").textContent = state.connected
      ? "BLE settings link connected"
      : state.connecting
        ? "Connecting…"
        : "Select to connect over BLE";

    $("offline-banner").classList.toggle("is-hidden", state.connected);
    $("save-profile").disabled = !state.connected || !state.unsaved;
    $("activate-profile").disabled = !state.connected || state.info?.active_profile === state.selectedProfile;
    $("reset-profile").disabled = !state.connected;
    $("lab-import").disabled = !state.connected || !state.profile;

    if (!state.connected) {
      $("live-state").textContent = state.connecting ? "Connecting…" : "Not connected";
    } else if (state.unsaved) {
      $("live-state").textContent = "Unsaved live changes";
    } else {
      $("live-state").textContent = "Synced";
    }

    const disable = !state.connected;
    document.querySelectorAll(".view input, .view select").forEach((control) => {
      control.disabled = disable;
    });
    const motionSupported = state.connected && state.info?.protocol_version >= 2;
    document.querySelectorAll(".motion-v2").forEach(control => {
      control.disabled = !motionSupported;
    });
    $("motion-support").textContent = motionSupported
      ? "Device-backed · saved with profile"
      : "Requires firmware / BLE config v2";
    const variationSupported = state.connected && state.info?.protocol_version >= 3;
    document.querySelectorAll(".variation-v3").forEach(control => {
      control.disabled = !variationSupported;
    });
    $("variation-support").textContent = variationSupported
      ? "Device-backed · saved with profile"
      : "Requires firmware / BLE config v3";
    const radialSupported = state.connected && state.info?.protocol_version >= 4;
    document.querySelectorAll(".radial-v4").forEach(control => {
      control.disabled = !radialSupported;
    });
    $("radial-support").textContent = radialSupported
      ? state.info?.protocol_version >= 5
        ? "Measured model · saved with profile"
        : "Legacy v4 range model"
      : "Requires firmware / BLE config v4";
  }

  function updateInfoUi() {
    const info = state.info;
    if (!info) {
      $("firmware-label").textContent = "Firmware —";
      $("protocol-label").textContent = "BLE protocol —";
      $("diag-telemetry-rate").textContent = "—";
      $("diag-protocol").textContent = "—";
      $("diag-schema").textContent = "—";
      updateProfileTabs();
      return;
    }

    $("firmware-label").textContent = `Firmware ${info.firmware_version || "unknown"}`;
    $("protocol-label").textContent = `BLE protocol v${info.protocol_version}`;
    $("diag-telemetry-rate").textContent = `${info.telemetry_hz} Hz`;
    $("diag-protocol").textContent = `v${info.protocol_version}`;
    $("diag-schema").textContent = `v${info.profile_schema_version}`;
    updateProfileTabs();
  }

  function updateProfileTabs() {
    qsa(".profile-tab").forEach((button) => {
      const index = Number(button.dataset.profile);
      button.classList.toggle("is-selected", index === state.selectedProfile);
      button.classList.toggle("is-active-profile", state.info?.active_profile === index);
      button.setAttribute("aria-selected", String(index === state.selectedProfile));
    });
    $("activate-profile").disabled = !state.connected || state.info?.active_profile === state.selectedProfile;
  }

  function buildButtonOptions(select, selected = 0) {
    select.replaceChildren();
    BUTTON_NAMES.forEach((label, value) => {
      const option = document.createElement("option");
      option.value = String(value);
      option.textContent = label;
      option.selected = value === Number(selected);
      select.append(option);
    });
  }

  function buildMappings() {
    const list = $("mapping-list");
    list.replaceChildren();

    INPUT_NAMES.forEach((inputName, index) => {
      const row = document.createElement("div");
      row.className = "mapping-row";

      const label = document.createElement("label");
      const select = document.createElement("select");
      select.id = `mapping-${index}`;
      label.htmlFor = select.id;
      label.textContent = inputName;

      buildButtonOptions(select, 0);
      select.addEventListener("change", () => {
        if (!state.profile) return;
        state.profile.bindings[index] = Number(select.value);
        queueLiveWrite();
      });

      row.append(label, select);
      list.append(row);
    });

    buildButtonOptions($("wheel-up"), 0);
    buildButtonOptions($("wheel-down"), 0);
  }

  function setOutput(id, value) {
    $(id).textContent = value;
  }

  function updateCurve() {
    const strength = Number($("curve-strength").value) / 100;
    const points = [];
    for (let i = 0; i <= 40; i += 1) {
      const x = i / 40;
      const y = (1 - strength) * x + strength * x * x;
      const px = 20 + x * 280;
      const py = 170 - y * 150;
      points.push(`${i === 0 ? "M" : "L"}${px.toFixed(1)} ${py.toFixed(1)}`);
    }
    $("curve-path").setAttribute("d", points.join(" "));
    setOutput("curve-value", `${Math.round(strength * 100)}%`);
    updateCurveLiveDot();
  }

  function updateCurveLiveDot() {
    const telemetry = state.telemetry;
    if (!telemetry) {
      $("curve-live-dot").setAttribute("cx", "20");
      $("curve-live-dot").setAttribute("cy", "170");
      return;
    }
    const magnitude = Math.min(1, Math.hypot(telemetry.rx, telemetry.ry) / 127);
    const strength = Number($("curve-strength").value) / 100;
    const y = (1 - strength) * magnitude + strength * magnitude * magnitude;
    $("curve-live-dot").setAttribute("cx", String(20 + magnitude * 280));
    $("curve-live-dot").setAttribute("cy", String(170 - y * 150));
  }

  function syncProfileToForm() {
    const p = state.profile;
    if (!p) return;

    state.hydrating = true;
    $("wasd-smoothing").checked = p.wasd_smoothing;
    $("wasd-attack").value = p.wasd_attack_ms;
    $("wasd-release").value = p.wasd_release_ms;
    $("walk-percent").value = p.walk_percent;
    $("wasd-model").value = p.wasd_model ?? 0;
    $("wasd-turn").value = p.wasd_turn_ms ?? 90;
    $("wasd-ease").value = p.wasd_ease_percent ?? 100;
    $("rotation-rate").value = p.wasd_rotation_dps ?? 540;
    $("spring-response").value = p.wasd_spring_response_ms ?? 90;
    $("radial-speed").value = p.wasd_radial_speed_x100 ?? 600;
    $("opening-variation").value = p.wasd_opening_variation_x100 ?? 650;
    $("variation-settle").value = p.wasd_settle_ms ?? 200;
    $("held-drift").value = p.wasd_held_drift_x100 ?? 80;
    $("variation-pace").value = p.wasd_variation_pace_ms ?? 750;
    $("normal-min-radius").value = p.wasd_normal_min_percent ?? 100;
    $("normal-max-radius").value = p.wasd_normal_max_percent ?? 100;
    $("walk-min-radius").value = p.wasd_walk_min_percent ?? 20;
    $("walk-max-radius").value = p.wasd_walk_max_percent ?? 80;
    $("held-radius-drift").value = p.wasd_held_radius_drift_x100 ?? 200;
    $("radial-variation-pace").value = p.wasd_radius_variation_pace_ms ?? 650;
    $("mouse-scale").value = p.mouse_scale_div;
    $("mouse-smoothing").value = p.mouse_smoothing_ms;
    $("curve-strength").value = p.mouse_curve_strength;
    $("ads-percent").value = p.ads_percent;
    $("ads-blend").value = p.ads_blend_ms;
    $("wheel-up").value = p.wheel_up_button;
    $("wheel-down").value = p.wheel_down_button;
    $("wheel-pulse").value = p.wheel_pulse_ms;

    p.bindings.forEach((value, index) => {
      const select = $(`mapping-${index}`);
      if (select) select.value = value;
    });

    updateModelUi();
    updateValueLabels();
    updateCurve();
    state.hydrating = false;
    labSend("lab-load-profile", p);
  }

  function updateModelUi() {
    $("arc-tuning").hidden = $("wasd-model").value !== "0";
    $("spring-tuning").hidden = $("wasd-model").value !== "1";
  }

  function updateValueLabels() {
    setOutput("wasd-attack-value", `${$("wasd-attack").value} ms`);
    setOutput("wasd-release-value", `${$("wasd-release").value} ms`);
    setOutput("walk-percent-value", `${$("walk-percent").value}%`);
    setOutput("wasd-turn-value", `${$("wasd-turn").value} ms`);
    setOutput("wasd-ease-value", `${$("wasd-ease").value}%`);
    setOutput("rotation-rate-value", `${$("rotation-rate").value}°/s`);
    setOutput("spring-response-value", `${$("spring-response").value} ms`);
    setOutput("radial-speed-value", `${(Number($("radial-speed").value) / 100).toFixed(1)}×/s`);
    setOutput("opening-variation-value", `${(Number($("opening-variation").value) / 100).toFixed(2)}°`);
    setOutput("variation-settle-value", `${$("variation-settle").value} ms`);
    setOutput("held-drift-value", `${(Number($("held-drift").value) / 100).toFixed(2)}°`);
    setOutput("variation-pace-value", `${$("variation-pace").value} ms`);
    setOutput("normal-min-radius-value", `${$("normal-min-radius").value}%`);
    setOutput("normal-max-radius-value", `${$("normal-max-radius").value}%`);
    setOutput("walk-min-radius-value", `${$("walk-min-radius").value}%`);
    setOutput("walk-max-radius-value", `${$("walk-max-radius").value}%`);
    setOutput("held-radius-drift-value", `±${(Number($("held-radius-drift").value) / 100).toFixed(2)}%`);
    setOutput("radial-variation-pace-value", `${$("radial-variation-pace").value} ms`);
    setOutput("mouse-scale-value", $("mouse-scale").value);
    setOutput("mouse-smoothing-value", `${$("mouse-smoothing").value} ms`);
    setOutput("ads-percent-value", `${$("ads-percent").value}%`);
    setOutput("ads-blend-value", `${$("ads-blend").value} ms`);
    setOutput("wheel-pulse-value", `${$("wheel-pulse").value} ms`);
    $("mouse-scale-hint").textContent =
      `Full stick at ~${(Number($("mouse-scale").value) * 400).toLocaleString()} counts/s`;
    updateCurve();
  }

  function formToProfile() {
    if (!state.profile) return null;
    return {
      ...state.profile,
      wasd_smoothing: $("wasd-smoothing").checked,
      wasd_attack_ms: Number($("wasd-attack").value),
      wasd_release_ms: Number($("wasd-release").value),
      walk_percent: Number($("walk-percent").value),
      wasd_model: Number($("wasd-model").value),
      wasd_turn_ms: Number($("wasd-turn").value),
      wasd_ease_percent: Number($("wasd-ease").value),
      wasd_rotation_dps: Number($("rotation-rate").value),
      wasd_spring_response_ms: Number($("spring-response").value),
      wasd_radial_speed_x100: Number($("radial-speed").value),
      wasd_opening_variation_x100: Number($("opening-variation").value),
      wasd_settle_ms: Number($("variation-settle").value),
      wasd_held_drift_x100: Number($("held-drift").value),
      wasd_variation_pace_ms: Number($("variation-pace").value),
      wasd_normal_min_percent: Number($("normal-min-radius").value),
      wasd_normal_max_percent: Number($("normal-max-radius").value),
      wasd_walk_min_percent: Number($("walk-min-radius").value),
      wasd_walk_max_percent: Number($("walk-max-radius").value),
      wasd_held_radius_drift_x100: Number($("held-radius-drift").value),
      wasd_radius_variation_pace_ms: Number($("radial-variation-pace").value),
      mouse_scale_div: Number($("mouse-scale").value),
      mouse_smoothing_ms: Number($("mouse-smoothing").value),
      mouse_curve_strength: Number($("curve-strength").value),
      ads_percent: Number($("ads-percent").value),
      ads_blend_ms: Number($("ads-blend").value),
      wheel_up_button: Number($("wheel-up").value),
      wheel_down_button: Number($("wheel-down").value),
      wheel_pulse_ms: Number($("wheel-pulse").value),
      bindings: state.profile.bindings.slice()
    };
  }

  function enqueueProfileWrite(profile) {
    /* Serialize all GATT writes, including requests that are still in flight when
     * a new slider event arrives. Never let an old session write to a new bridge. */
    const epoch = state.writeEpoch;
    const revision = ++state.writeRevision;
    const snapshot = { ...profile, bindings: profile.bindings.slice() };
    const operation = state.writeChain.then(async () => {
      if (!state.connected || epoch !== state.writeEpoch ||
          revision !== state.writeRevision) return false;
      await invoke("write_profile", { profile: snapshot });
      if (epoch !== state.writeEpoch) return false;
      state.unsaved = true;
      updateConnectionUi();
      return true;
    });
    /* Keep the queue usable after errors without hiding errors from the caller. */
    state.writeChain = operation.catch(() => {});
    return operation;
  }

  async function flushLiveWrite() {
    clearTimeout(state.liveWriteTimer);
    state.liveWriteTimer = null;
    if (!state.connected || !state.profile || state.hydrating) return;

    const profile = formToProfile();
    if (!profile) return;
    state.profile = profile;

    await enqueueProfileWrite(profile);
  }

  function queueLiveWrite() {
    if (state.hydrating || !state.connected || !state.profile) return;
    state.profile = formToProfile();
    updateValueLabels();
    clearTimeout(state.liveWriteTimer);
    setBusy("Applying live…");
    state.liveWriteTimer = setTimeout(async () => {
      state.liveWriteTimer = null;
      try {
        await enqueueProfileWrite(state.profile);
      } catch (error) {
        showToast(errorMessage(error), true);
        setBusy("Write failed");
      }
    }, 120);
  }

  async function loadProfile(index, strict = false) {
    if (!state.connected) {
      state.selectedProfile = index;
      updateProfileTabs();
      return;
    }

    try {
      await flushLiveWrite();
      state.hydrating = true;
      setBusy(`Loading ${PROFILE_NAMES[index]}…`);
      const profile = await invoke("read_profile", { index });
      state.profile = profile;
      state.selectedProfile = index;
      syncProfileToForm();
      updateProfileTabs();
      updateConnectionUi();
    } catch (error) {
      if (strict) throw error;
      showToast(errorMessage(error), true);
    } finally {
      state.hydrating = false;
    }
  }

  async function connectDevice(device) {
    if (state.connecting) return;
    state.writeEpoch++;
    state.connecting = true;
    state.deviceName = device.name;
    updateConnectionUi();
    setBusy("Connecting…");

    try {
      const info = await invoke("connect_bridge", { id: device.id });
      state.connected = true;
      state.info = info;
      state.selectedProfile = info.active_profile;
      state.unsaved = info.dirty;
      if ($("device-dialog").open) $("device-dialog").close();
      updateConnectionUi();
      updateInfoUi();
      await loadProfile(info.active_profile, true);
      showToast("Bridge connected. Changes now apply live.");
    } catch (error) {
      state.writeEpoch++;
      await invoke("disconnect_bridge").catch(() => {});
      showToast(`Could not load secure bridge settings: ${errorMessage(error)}. Pair the bridge in Windows Bluetooth settings.`, true);
      state.connected = false;
      state.info = null;
      state.profile = null;
      updateConnectionUi();
    } finally {
      state.connecting = false;
      updateConnectionUi();
    }
  }

  async function disconnectCurrent() {
    state.writeEpoch++;
    clearTimeout(state.liveWriteTimer);
    state.liveWriteTimer = null;
    try {
      await invoke("disconnect_bridge");
    } catch (error) {
      showToast(errorMessage(error), true);
    }
    state.connected = false;
    state.info = null;
    state.profile = null;
    state.unsaved = false;
    updateConnectionUi();
    updateInfoUi();
  }

  function renderDevices(devices) {
    const list = $("device-list");
    list.replaceChildren();

    if (state.connected) {
      const disconnect = document.createElement("button");
      disconnect.type = "button";
      disconnect.className = "device-option";
      const copy = document.createElement("span");
      const title = document.createElement("strong");
      title.textContent = "Disconnect current bridge";
      const sub = document.createElement("small");
      sub.textContent = state.deviceName || "KBM XInput Bridge";
      copy.append(title, sub);
      disconnect.append(copy);
      disconnect.addEventListener("click", async () => {
        await disconnectCurrent();
        $("device-dialog").close();
      });
      list.append(disconnect);
    }

    if (!devices.length) {
      const empty = document.createElement("div");
      empty.className = "empty-state";
      empty.textContent = "No KBM XInput configuration service was found. Make sure the s3pad is powered and BLE configuration is enabled.";
      list.append(empty);
      return;
    }

    devices.forEach((device) => {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "device-option";

      const copy = document.createElement("span");
      const title = document.createElement("strong");
      title.textContent = device.name;
      const sub = document.createElement("small");
      sub.textContent = device.id;
      copy.append(title, sub);

      const rssi = document.createElement("span");
      rssi.className = "rssi";
      rssi.textContent = device.rssi === null || device.rssi === undefined ? "BLE" : `${device.rssi} dBm`;

      button.append(copy, rssi);
      button.addEventListener("click", () => connectDevice(device));
      list.append(button);
    });
  }

  async function scanDevices(showDialog = true, autoConnectSingle = false) {
    const dialog = $("device-dialog");
    if (showDialog && !dialog.open) dialog.showModal();

    $("scan-state").style.display = "flex";
    $("scan-state").lastElementChild.textContent = "Scanning nearby BLE devices…";
    $("device-list").replaceChildren();
    $("rescan-button").disabled = true;

    try {
      const devices = await invoke("scan_bridges");
      renderDevices(devices);
      $("scan-state").style.display = "none";

      if (autoConnectSingle && devices.length === 1 && !state.connected) {
        await connectDevice(devices[0]);
      }
    } catch (error) {
      $("scan-state").style.display = "flex";
      $("scan-state").querySelector(".spinner").style.display = "none";
      $("scan-state").lastElementChild.textContent = errorMessage(error);
      showToast(errorMessage(error), true);
    } finally {
      $("rescan-button").disabled = false;
    }
  }

  function moveStick(dot, x, y) {
    const px = 50 + Math.max(-1, Math.min(1, x / 127)) * 45;
    const py = 50 + Math.max(-1, Math.min(1, y / 127)) * 45;
    dot.style.left = `${px}%`;
    dot.style.top = `${py}%`;
  }

  function updateTelemetry(telemetry) {
    state.telemetry = telemetry;
    moveStick($("left-stick-dot"), telemetry.lx, telemetry.ly);
    moveStick($("diag-left-dot"), telemetry.lx, telemetry.ly);
    moveStick($("diag-right-dot"), telemetry.rx, telemetry.ry);

    $("left-stick-readout").textContent = `${telemetry.lx}, ${telemetry.ly}`;
    $("diag-left-readout").textContent = `${telemetry.lx}, ${telemetry.ly}`;
    $("diag-right-readout").textContent = `${telemetry.rx}, ${telemetry.ry}`;

    $("metric-raw-x").textContent = telemetry.raw_dx;
    $("metric-raw-y").textContent = telemetry.raw_dy;
    $("metric-ema-x").textContent = telemetry.ema_x;
    $("metric-ema-y").textContent = telemetry.ema_y;
    $("metric-ads").textContent = `${telemetry.ads_percent}%`;
    $("metric-saturation").textContent = telemetry.saturated ? "Yes" : "No";
    $("metric-saturation").style.color = telemetry.saturated ? "var(--warning)" : "";

    if (state.info && state.info.active_profile !== telemetry.active_profile) {
      state.info.active_profile = telemetry.active_profile;
      updateProfileTabs();
    }
    updateCurveLiveDot();
  }

  function bindRange(id, field) {
    $(id).addEventListener("input", () => {
      if (!state.profile) return;
      state.profile[field] = Number($(id).value);
      queueLiveWrite();
    });
  }

  function bindRangePair(minId, maxId, minField, maxField) {
    const sync = (changedMin) => {
      if (!state.profile) return;
      let minValue = Number($(minId).value);
      let maxValue = Number($(maxId).value);
      if (minValue > maxValue) {
        if (changedMin) {
          maxValue = minValue;
          $(maxId).value = String(maxValue);
        } else {
          minValue = maxValue;
          $(minId).value = String(minValue);
        }
      }
      state.profile[minField] = minValue;
      state.profile[maxField] = maxValue;
      queueLiveWrite();
    };
    $(minId).addEventListener("input", () => sync(true));
    $(maxId).addEventListener("input", () => sync(false));
  }

  function bindWalkBaseline() {
    $("walk-percent").addEventListener("input", () => {
      if (!state.profile) return;
      const baseline = Number($("walk-percent").value);
      let minValue = Number($("walk-min-radius").value);
      let maxValue = Number($("walk-max-radius").value);
      if (baseline < minValue) {
        minValue = baseline;
        $("walk-min-radius").value = String(minValue);
        state.profile.wasd_walk_min_percent = minValue;
      }
      if (baseline > maxValue) {
        maxValue = baseline;
        $("walk-max-radius").value = String(maxValue);
        state.profile.wasd_walk_max_percent = maxValue;
      }
      state.profile.walk_percent = baseline;
      updateValueLabels();
      queueLiveWrite();
    });
  }

  function bindWalkBounds() {
    const sync = (changedMin) => {
      if (!state.profile) return;
      let minValue = Number($("walk-min-radius").value);
      let maxValue = Number($("walk-max-radius").value);
      if (minValue > maxValue) {
        if (changedMin) {
          maxValue = minValue;
          $("walk-max-radius").value = String(maxValue);
        } else {
          minValue = maxValue;
          $("walk-min-radius").value = String(minValue);
        }
      }
      let baseline = Number($("walk-percent").value);
      baseline = Math.max(minValue, Math.min(maxValue, baseline));
      $("walk-percent").value = String(baseline);
      state.profile.walk_percent = baseline;
      state.profile.wasd_walk_min_percent = minValue;
      state.profile.wasd_walk_max_percent = maxValue;
      updateValueLabels();
      queueLiveWrite();
    };
    $("walk-min-radius").addEventListener("input", () => sync(true));
    $("walk-max-radius").addEventListener("input", () => sync(false));
  }

  function wireUi() {
    buildMappings();
    wireLab();
    updateCurve();

    qsa(".nav-item").forEach((button) => {
      button.addEventListener("click", () => {
        qsa(".nav-item").forEach((item) => item.classList.toggle("is-active", item === button));
        qsa(".view").forEach((view) => view.classList.remove("is-visible"));
        $(`view-${button.dataset.view}`).classList.add("is-visible");
      });
    });

    qsa(".profile-tab").forEach((button) => {
      button.addEventListener("click", () => loadProfile(Number(button.dataset.profile)));
    });

    $("connection-card").addEventListener("click", () => scanDevices(true));
    $("banner-connect").addEventListener("click", () => scanDevices(true));
    $("rescan-button").addEventListener("click", () => scanDevices(false));

    $("wasd-smoothing").addEventListener("change", () => {
      if (!state.profile) return;
      state.profile.wasd_smoothing = $("wasd-smoothing").checked;
      queueLiveWrite();
    });

    bindRange("wasd-attack", "wasd_attack_ms");
    bindRange("wasd-release", "wasd_release_ms");
    bindWalkBaseline();
    for (const [id, field] of [
      ["wasd-turn", "wasd_turn_ms"],
      ["wasd-ease", "wasd_ease_percent"],
      ["rotation-rate", "wasd_rotation_dps"],
      ["spring-response", "wasd_spring_response_ms"],
      ["radial-speed", "wasd_radial_speed_x100"],
      ["opening-variation", "wasd_opening_variation_x100"],
      ["variation-settle", "wasd_settle_ms"],
      ["held-drift", "wasd_held_drift_x100"],
      ["variation-pace", "wasd_variation_pace_ms"],
      ["held-radius-drift", "wasd_held_radius_drift_x100"],
      ["radial-variation-pace", "wasd_radius_variation_pace_ms"]
    ]) bindRange(id, field);
    bindRangePair("normal-min-radius", "normal-max-radius",
                  "wasd_normal_min_percent", "wasd_normal_max_percent");
    bindWalkBounds();
    $("wasd-model").addEventListener("change", () => {
      if (!state.profile) return;
      state.profile.wasd_model = Number($("wasd-model").value);
      updateModelUi();
      queueLiveWrite();
    });
    bindRange("mouse-scale", "mouse_scale_div");
    bindRange("mouse-smoothing", "mouse_smoothing_ms");
    bindRange("curve-strength", "mouse_curve_strength");
    bindRange("ads-percent", "ads_percent");
    bindRange("ads-blend", "ads_blend_ms");
    bindRange("wheel-pulse", "wheel_pulse_ms");

    $("wheel-up").addEventListener("change", () => {
      if (!state.profile) return;
      state.profile.wheel_up_button = Number($("wheel-up").value);
      queueLiveWrite();
    });
    $("wheel-down").addEventListener("change", () => {
      if (!state.profile) return;
      state.profile.wheel_down_button = Number($("wheel-down").value);
      queueLiveWrite();
    });

    $("save-profile").addEventListener("click", async () => {
      try {
        await flushLiveWrite();
        state.info = await invoke("save_profiles");
        state.unsaved = false;
        updateConnectionUi();
        updateInfoUi();
        showToast("Profiles saved to the ESP32.");
      } catch (error) {
        showToast(errorMessage(error), true);
      }
    });

    $("activate-profile").addEventListener("click", async () => {
      try {
        await flushLiveWrite();
        state.info = await invoke("activate_profile", { index: state.selectedProfile });
        updateInfoUi();
        updateConnectionUi();
        showToast(`${PROFILE_NAMES[state.selectedProfile]} is now active.`);
      } catch (error) {
        showToast(errorMessage(error), true);
      }
    });

    $("reset-profile").addEventListener("click", async () => {
      if (!state.connected) return;
      const name = PROFILE_NAMES[state.selectedProfile];
      if (!window.confirm(`Reset ${name} to the firmware defaults? This reset is saved immediately.`)) {
        return;
      }
      try {
        clearTimeout(state.liveWriteTimer);
        state.liveWriteTimer = null;
        state.profile = await invoke("reset_profile", { index: state.selectedProfile });
        state.info = await invoke("get_bridge_info");
        state.unsaved = false;
        syncProfileToForm();
        updateConnectionUi();
        updateInfoUi();
        showToast(`${name} reset to defaults.`);
      } catch (error) {
        showToast(errorMessage(error), true);
      }
    });

    updateConnectionUi();
    updateInfoUi();
  }

  async function bootstrap() {
    wireUi();

    await listen("bridge-telemetry", (event) => {
      updateTelemetry(event.payload);
    });

    await listen("bridge-disconnected", () => {
      state.writeEpoch++;
      clearTimeout(state.liveWriteTimer);
      state.liveWriteTimer = null;
      if (!state.connected && !state.connecting) return;
      state.connected = false;
      state.connecting = false;
      state.info = null;
      state.profile = null;
      state.unsaved = false;
      updateConnectionUi();
      updateInfoUi();
      showToast("BLE settings link disconnected.", true);
    });

    await listen("bridge-connected", (event) => {
      state.info = event.payload;
      updateInfoUi();
    });

    scanDevices(false, true).catch(() => {});
  }

  bootstrap();
})();
