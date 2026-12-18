/*
 * Keyboard/mouse -> gamepad mapper shared by BLE and USB transports.
 *
 * Input acquisition and pad transport are compile-time seams; shaping and mappings are
 * transport-independent and driven by the active bridge profile.
 */

#include "input_mapper.h"

#if CONFIG_APP_ENABLE_HID_HOST
#include "ble_hid_host.h"
#define IO_TAKE_STATE(p) ble_hid_host_take_state(p)
#define IO_INPUT_BUSY()  ble_hid_host_is_opening()
#else
#include "input_state.h"
#define IO_TAKE_STATE(p) input_state_take(p)
#define IO_INPUT_BUSY()  false
#endif

#if CONFIG_APP_ENABLE_GAMEPAD
#include "ble_gamepad.h"
#define IO_PAD_SEND(p) ble_gamepad_send(p)
#elif CONFIG_APP_USB_PAD
#include "usb_pad.h"
#define IO_PAD_SEND(p) usb_pad_send(p)
#else
#error "input_mapper needs a pad transport"
#endif

#if CONFIG_APP_USB_PASSTHROUGH && CONFIG_APP_USB_PAD
#define IO_SERVICE_MODE()      usb_pad_service_mode()
#define IO_PASSTHROUGH_SEND(p) usb_pad_send_passthrough(p)
#else
#define IO_SERVICE_MODE()      false
#define IO_PASSTHROUGH_SEND(p) ((void)(p))
#endif

#include <inttypes.h>
#include <stdbool.h>
#include <string.h>

#include "bridge_profile.h"
#if CONFIG_APP_BLE_CONFIG
#include "ble_config.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gamepad_state.h"
#include "gamepad_axis.h"
#include "input_curve.h"
#include "input_spring.h"
#include "input_variation.h"
#include "input_right_stick.h"
#include "esp_random.h"
#include "sdkconfig.h"

static const char *TAG = "mapper";

#define AXIS_MAX GAMEPAD_AXIS_MAX
#define EMA_FRAC INPUT_MOUSE_EMA_Q12_ONE

/* USB HID Keyboard/Keypad usages. */
#define KEY_A     0x04
#define KEY_D     0x07
#define KEY_P     0x13
#define KEY_S     0x16
#define KEY_W     0x1A
#define KEY_RIGHT 0x4F
#define KEY_LEFT  0x50
#define KEY_DOWN  0x51
#define KEY_UP    0x52

/* Modifier bitmap from byte 0 of the keyboard report. */
#define MOD_LALT       0x04
#define MOD_CTRL_MASK  0x11
#define MOD_ALT_MASK   0x44

static int32_t s_ema_x;
static int32_t s_ema_y;

static bool key_down(const hid_input_state_t *st, uint8_t keycode)
{
    for (int i = 0; i < HID_KEYS_MAX; i++) {
        if (st->keys[i] == keycode) {
            return true;
        }
    }
    return false;
}

static int16_t clamp_axis(int32_t v)
{
    if (v > AXIS_MAX) return AXIS_MAX;
    if (v < -AXIS_MAX) return -AXIS_MAX;
    return (int16_t)v;
}

static int16_t clamp_i16(int32_t v)
{
    if (v > INT16_MAX) return INT16_MAX;
    if (v < INT16_MIN) return INT16_MIN;
    return (int16_t)v;
}

static int64_t s_last_mouse_tick_us;

static void stick_from_mouse(const hid_input_state_t *st, const bridge_profile_t *profile,
                             int64_t now_us, int16_t *out_x, int16_t *out_y,
                             bool *saturated)
{
    int32_t div = profile->mouse_scale_div;
    if (div < 1) div = 1;

    const uint32_t nominal_us = 1000000u / CONFIG_APP_REPORT_RATE_HZ;
    const int64_t elapsed = s_last_mouse_tick_us ? now_us - s_last_mouse_tick_us
                                                 : (int64_t)nominal_us;
    s_last_mouse_tick_us = now_us;
    const uint32_t elapsed_us = elapsed <= 0 ? 250u :
                                elapsed >= 250000 ? 250000u : (uint32_t)elapsed;
    const int32_t ema_x = input_mouse_ema_step(&s_ema_x, st->mouse_dx,
                                               elapsed_us, nominal_us,
                                               profile->mouse_smoothing_ms);
    const int32_t ema_y = input_mouse_ema_step(&s_ema_y, st->mouse_dy,
                                               elapsed_us, nominal_us,
                                               profile->mouse_smoothing_ms);

    const int64_t denom = (int64_t)div * 400 * EMA_FRAC;
    int64_t raw_x = ((int64_t)ema_x * AXIS_MAX * CONFIG_APP_REPORT_RATE_HZ) / denom;
    int64_t raw_y = ((int64_t)ema_y * AXIS_MAX * CONFIG_APP_REPORT_RATE_HZ) / denom;
    if (saturated) {
        *saturated = raw_x > AXIS_MAX || raw_x < -AXIS_MAX ||
                     raw_y > AXIS_MAX || raw_y < -AXIS_MAX;
    }

    /* Bring both axes into int16 range by the SAME divisor to preserve direction
     * even when one component greatly exceeds full stick deflection. */
    const int64_t max_x = raw_x < 0 ? -raw_x : raw_x;
    const int64_t max_y = raw_y < 0 ? -raw_y : raw_y;
    const int64_t peak = max_x > max_y ? max_x : max_y;
    if (peak > INT16_MAX) {
        raw_x = raw_x * INT16_MAX / peak;
        raw_y = raw_y * INT16_MAX / peak;
    }
    int16_t x = (int16_t)raw_x;
    int16_t y = (int16_t)raw_y;
    input_shape_radial(&x, &y, AXIS_MAX, profile->mouse_curve_strength);
    *out_x = x;
    *out_y = y;
}

static bool binding_active(const bridge_binding_t *binding, const hid_input_state_t *st,
                           bool suppress_keyboard)
{
    switch (binding->kind) {
    case BRIDGE_BIND_KEY:
        return !suppress_keyboard && key_down(st, binding->code);
    case BRIDGE_BIND_MODIFIER:
        return !suppress_keyboard && (st->modifiers & binding->code) != 0;
    case BRIDGE_BIND_MOUSE_BUTTON:
        return (st->mouse_buttons & binding->code) != 0;
    default:
        return false;
    }
}

static uint16_t buttons_from_state(const hid_input_state_t *st, const bridge_profile_t *profile,
                                   bool suppress_keyboard)
{
    uint16_t buttons = 0;
    for (int i = 0; i < BRIDGE_BINDING_COUNT; i++) {
        const bridge_binding_t *binding = &profile->bindings[i];
        if (binding->target_button < 1 || binding->target_button > 12) {
            continue;
        }
        if (binding_active(binding, st, suppress_keyboard)) {
            buttons |= (uint16_t)(1u << (binding->target_button - 1));
        }
    }
    return buttons;
}

static uint8_t dpad_from_keys(const hid_input_state_t *st)
{
    uint8_t d = 0;
    if (key_down(st, KEY_UP)) d |= GAMEPAD_DPAD_UP;
    if (key_down(st, KEY_RIGHT)) d |= GAMEPAD_DPAD_RIGHT;
    if (key_down(st, KEY_DOWN)) d |= GAMEPAD_DPAD_DOWN;
    if (key_down(st, KEY_LEFT)) d |= GAMEPAD_DPAD_LEFT;
    return d;
}

static void set_wasd_axes(const hid_input_state_t *in, const bridge_profile_t *profile,
                          int64_t now_us, input_vector_transition_t *stick,
                          input_spring_stick_t *spring, input_stick_variation_t *variation,
                          uint8_t *model, int16_t *previous_x, int16_t *previous_y,
                          int16_t *out_x, int16_t *out_y)
{
    const bool walk = (in->modifiers & MOD_LALT) != 0;
    /*
     * Smoothed profiles always steer toward a normalized direction. The
     * variation layer then applies the measured radial model: normal movement
     * reaches the outer radius, while Left Alt uses walk_percent as its baseline.
     * Raw mode keeps the same fixed walk percentage and bypasses variation.
     */
    const uint8_t scale =
        profile->wasd_smoothing ? 100 : (walk ? profile->walk_percent : 100);
    int16_t target_x = 0, target_y = 0;
    input_wasd_target(key_down(in, KEY_A), key_down(in, KEY_D), key_down(in, KEY_W),
                      key_down(in, KEY_S), AXIS_MAX, scale, &target_x, &target_y);

    if (*model != profile->wasd_model) {
        /* Preserve the actual stick position across live model switches. */
        input_vector_transition_init(stick, *previous_x, *previous_y);
        input_spring_stick_init(spring, *previous_x, *previous_y, now_us, AXIS_MAX);
        *model = profile->wasd_model;
    }

    int16_t x = target_x, y = target_y;
    if (!profile->wasd_smoothing) {
        input_vector_transition_init(stick, x, y);
        input_spring_stick_init(spring, x, y, now_us, AXIS_MAX);
    } else if (profile->wasd_model == 1) {
        input_spring_stick_step(spring, target_x, target_y, now_us, AXIS_MAX,
                                profile->wasd_rotation_dps,
                                profile->wasd_spring_response_ms,
                                profile->wasd_radial_speed_x100, &x, &y);
    } else {
        const bool previously_centered = stick->target_x == 0 && stick->target_y == 0;
        const uint32_t duration_ms = (target_x == 0 && target_y == 0)
                                         ? profile->wasd_release_ms
                                         : (previously_centered ? profile->wasd_attack_ms
                                                                : profile->wasd_turn_ms);
        input_vector_transition_set_ease(stick, profile->wasd_ease_percent);
        input_vector_transition_set_target(stick, target_x, target_y, now_us, duration_ms);
        input_vector_transition_step(stick, now_us, &x, &y);
    }
    const input_stick_variation_config_t variation_config = {
        .opening_variation_x100 = profile->wasd_opening_variation_x100,
        .settle_ms = profile->wasd_settle_ms,
        .held_drift_x100 = profile->wasd_held_drift_x100,
        .variation_pace_ms = profile->wasd_variation_pace_ms,
        .normal_min_percent = profile->wasd_normal_min_percent,
        .normal_max_percent = profile->wasd_normal_max_percent,
        .walk_min_percent = profile->wasd_walk_min_percent,
        .walk_max_percent = profile->wasd_walk_max_percent,
        .walk_baseline_percent = profile->walk_percent,
        .held_radius_drift_x100 = profile->wasd_held_radius_drift_x100,
        .radius_variation_pace_ms = profile->wasd_radius_variation_pace_ms,
        .turn_pull_in_percent = CONFIG_APP_WASD_TURN_PULL_IN_PERCENT,
    };
    input_stick_variation_apply(variation, profile->wasd_smoothing, walk,
                                target_x, target_y, &variation_config,
                                now_us, AXIS_MAX, &x, &y);
    *out_x = clamp_axis(x);
    *out_y = clamp_axis(y);
    *previous_x = *out_x;
    *previous_y = *out_y;
}

static bool profile_hotkey_down(const hid_input_state_t *in)
{
    return (in->modifiers & MOD_CTRL_MASK) && (in->modifiers & MOD_ALT_MASK) &&
           key_down(in, KEY_P);
}

static uint16_t button_bit(uint8_t button)
{
    return (button >= 1 && button <= 12) ? (uint16_t)(1u << (button - 1)) : 0;
}

static void mapper_task(void *arg)
{
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000 / CONFIG_APP_REPORT_RATE_HZ);
    TickType_t last_wake = xTaskGetTickCount();
    const unsigned achieved = (unsigned)configTICK_RATE_HZ / (unsigned)(period > 0 ? period : 1);

    if (achieved < CONFIG_APP_REPORT_RATE_HZ) {
        ESP_LOGW(TAG, "APP_REPORT_RATE_HZ=%d is not reachable with a %d Hz FreeRTOS tick - "
                      "reports go out at %u Hz",
                 CONFIG_APP_REPORT_RATE_HZ, (int)configTICK_RATE_HZ, achieved);
    } else {
        ESP_LOGI(TAG, "mapping task at %u Hz (FreeRTOS tick %d Hz)", achieved,
                 (int)configTICK_RATE_HZ);
    }

    input_vector_transition_t left_stick;
    input_spring_stick_t spring_stick = {0};
    input_stick_variation_t stick_variation;
    input_right_stick_t right_stick = {0};
    uint8_t steering_model = 0;
    int16_t previous_lx = 0, previous_ly = 0;
    input_transition_t ads, trigger_l, trigger_r;
    input_vector_transition_init(&left_stick, 0, 0);
    const int64_t initial_now = esp_timer_get_time();
    input_spring_stick_init(&spring_stick, 0, 0, initial_now, AXIS_MAX);
    input_stick_variation_init(&stick_variation, esp_random(), initial_now);
    input_right_stick_init(&right_stick, 0, 0, initial_now, AXIS_MAX);
    input_transition_init(&ads, 100);
    input_transition_init(&trigger_l, 0);
    input_transition_init(&trigger_r, 0);

    gamepad_state_t prev_logged = {0};
    int64_t last_log_us = 0;
    int64_t stat_start_us = esp_timer_get_time();
    uint32_t mapper_ticks = 0;
    uint32_t send_busy = 0;
    uint32_t mouse_saturated = 0;
    bool profile_hotkey_was_down = false;
    int64_t wheel_up_until = 0;
    int64_t wheel_down_until = 0;
#if CONFIG_APP_DEBUG_INPUT_TELEMETRY
    int64_t last_cal_us = 0;
#endif

    for (;;) {
        vTaskDelayUntil(&last_wake, period > 0 ? period : 1);
        const int64_t now = esp_timer_get_time();
        mapper_ticks++;

        hid_input_state_t in;
        IO_TAKE_STATE(&in);

        if (IO_SERVICE_MODE()) {
            input_transition_init(&trigger_l, 0);
            input_transition_init(&trigger_r, 0);
            input_vector_transition_init(&left_stick, 0, 0);
            input_spring_stick_init(&spring_stick, 0, 0, now, AXIS_MAX);
            input_stick_variation_init(&stick_variation, esp_random(), now);
            input_right_stick_init(&right_stick, 0, 0, now, AXIS_MAX);
            steering_model = 0;
            previous_lx = previous_ly = 0;
#if CONFIG_APP_BLE_CONFIG
            ble_config_telemetry_t telemetry = {
                .passthrough = true,
                .ads_percent = 100,
            };
            ble_config_set_telemetry(&telemetry);
#endif
            IO_PASSTHROUGH_SEND(&in);
            continue;
        }

        bool profile_combo = profile_hotkey_down(&in);
        if (profile_combo && !profile_hotkey_was_down) {
            esp_err_t err = bridge_profile_cycle();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "profile save failed: %s", esp_err_to_name(err));
            }
        }
        profile_hotkey_was_down = profile_combo;

        bridge_profile_t profile;
        if (bridge_profile_get_active(&profile) != ESP_OK) {
            continue;
        }

        gamepad_state_t out = {0};
        set_wasd_axes(&in, &profile, now, &left_stick, &spring_stick, &stick_variation,
                      &steering_model, &previous_lx, &previous_ly, &out.lx, &out.ly);

        bool saturated = false;
        int16_t aim_target_x = 0, aim_target_y = 0;
        stick_from_mouse(&in, &profile, now, &aim_target_x, &aim_target_y, &saturated);
        mouse_saturated += saturated ? 1u : 0u;

        const int16_t ads_target = (in.mouse_buttons & 0x02) ? profile.ads_percent : 100;
        input_transition_set_target(&ads, ads_target, now, profile.ads_blend_ms);
        int16_t ads_percent = input_transition_step(&ads, now);
        aim_target_x = clamp_axis((int32_t)aim_target_x * ads_percent / 100);
        aim_target_y = clamp_axis((int32_t)aim_target_y * ads_percent / 100);

#if CONFIG_APP_MOUSE_STICK_DYNAMICS
        if (profile.mouse_smoothing_ms > 0) {
            input_right_stick_step(&right_stick, aim_target_x, aim_target_y,
                                   now, AXIS_MAX,
                                   CONFIG_APP_MOUSE_STICK_MAX_SPEED_X100,
                                   CONFIG_APP_MOUSE_STICK_ACCEL_X100,
                                   CONFIG_APP_MOUSE_STICK_RECENTER_SPEED_X100,
                                   CONFIG_APP_MOUSE_STICK_RECENTER_ACCEL_X100,
                                   &out.rx, &out.ry);
        } else {
            /* Raw profile remains immediate. Keep the dynamics state aligned so
             * a live switch back to a smoothed profile starts continuously. */
            out.rx = aim_target_x;
            out.ry = aim_target_y;
            input_right_stick_init(&right_stick, out.rx, out.ry, now, AXIS_MAX);
        }
#else
        out.rx = aim_target_x;
        out.ry = aim_target_y;
#endif

        out.buttons = buttons_from_state(&in, &profile, profile_combo);
        out.dpad = profile_combo ? 0 : dpad_from_keys(&in);

#if CONFIG_APP_DEBUG_INPUT_TELEMETRY
        if (now - last_cal_us >= 100000) {
            last_cal_us = now;
            ESP_LOGI(TAG, "CAL profile=%s raw_dx=%" PRId32 " raw_dy=%" PRId32
                          " ema_x=%" PRId32 " ema_y=%" PRId32
                          " lx=%d ly=%d rx=%d ry=%d ads=%d sat=%d"
                          " var_angle=%.3f open=%.3f drift=%.3f"
                          " radius=%.3f base_radius=%.3f radius_goal=%.3f turn_pull=%.3f"
                          " aim_tx=%d aim_ty=%d aim_vx=%.3f aim_vy=%.3f",
                     profile.name, in.mouse_dx, in.mouse_dy,
                     s_ema_x / EMA_FRAC, s_ema_y / EMA_FRAC,
                     out.lx, out.ly, out.rx, out.ry, ads_percent, saturated,
                     stick_variation.angle_deg,
                     stick_variation.move_offset_deg,
                     stick_variation.drift_goal_deg,
                     stick_variation.radius_percent,
                     stick_variation.move_radius_percent,
                     stick_variation.radius_goal_offset_percent,
                     stick_variation.turn_pull_in_percent,
                     aim_target_x, aim_target_y,
                     right_stick.vx, right_stick.vy);
        }
#endif

#if CONFIG_APP_BLE_CONFIG
        ble_config_telemetry_t telemetry = {
            .lx = gamepad_axis_to_legacy_i8(out.lx),
            .ly = gamepad_axis_to_legacy_i8(out.ly),
            .rx = gamepad_axis_to_legacy_i8(out.rx),
            .ry = gamepad_axis_to_legacy_i8(out.ry),
            .raw_dx = clamp_i16(in.mouse_dx),
            .raw_dy = clamp_i16(in.mouse_dy),
            .ema_x = clamp_i16(s_ema_x / EMA_FRAC),
            .ema_y = clamp_i16(s_ema_y / EMA_FRAC),
            .ads_percent = (uint8_t)ads_percent,
            .saturated = saturated,
            .passthrough = false,
        };
        ble_config_set_telemetry(&telemetry);
#endif

        if (in.mouse_wheel > 0 && profile.wheel_up_button) {
            wheel_up_until = now + (int64_t)profile.wheel_pulse_ms * 1000;
        } else if (in.mouse_wheel < 0 && profile.wheel_down_button) {
            wheel_down_until = now + (int64_t)profile.wheel_pulse_ms * 1000;
        }
        if (now < wheel_up_until) out.buttons |= button_bit(profile.wheel_up_button);
        if (now < wheel_down_until) out.buttons |= button_bit(profile.wheel_down_button);

        const int16_t lt_target = (out.buttons & button_bit(2)) ? UINT8_MAX : 0;
        const int16_t rt_target = (out.buttons & button_bit(1)) ? UINT8_MAX : 0;
        input_transition_set_target(&trigger_l, lt_target, now,
                                    lt_target ? CONFIG_APP_TRIGGER_ATTACK_MS
                                              : CONFIG_APP_TRIGGER_RELEASE_MS);
        input_transition_set_target(&trigger_r, rt_target, now,
                                    rt_target ? CONFIG_APP_TRIGGER_ATTACK_MS
                                              : CONFIG_APP_TRIGGER_RELEASE_MS);
        out.lt = (uint8_t)input_transition_step(&trigger_l, now);
        out.rt = (uint8_t)input_transition_step(&trigger_r, now);

#if CONFIG_APP_DEBUG_PAD_RATE_PROBE
        static bool probe_toggle;
        probe_toggle = !probe_toggle;
        out.lx = probe_toggle ? GAMEPAD_AXIS_MAX : 0;
#endif

        static bool was_opening;
        const bool opening = IO_INPUT_BUSY();
        if (opening) {
            if (!was_opening) {
                gamepad_state_t neutral = {0};
                IO_PAD_SEND(&neutral);
                ESP_LOGI(TAG, "device open in progress - suspending pad reports");
            }
            was_opening = true;
            continue;
        }
        if (was_opening) {
            ESP_LOGI(TAG, "device open finished - resuming pad reports");
            was_opening = false;
        }

        const bool sent = IO_PAD_SEND(&out);
        if (!sent) {
            send_busy++;
        }

        if (sent) {
            const bool changed = memcmp(&out, &prev_logged, sizeof(out)) != 0;
            if (changed && (now - last_log_us) > 250000) {
                last_log_us = now;
                prev_logged = out;
                ESP_LOGI(TAG, "pad[%s]: L(%4d,%4d) R(%4d,%4d) btn=0x%03x dpad=0x%x",
                         profile.name, out.lx, out.ly, out.rx, out.ry, out.buttons, out.dpad);
            }
        }

        if (now - stat_start_us >= 10 * 1000 * 1000) {
            const uint32_t sat_pct = mapper_ticks ? (mouse_saturated * 100u / mapper_ticks) : 0;
            ESP_LOGI(TAG, "stats: ticks=%" PRIu32 " send-busy=%" PRIu32
                          " mouse-saturated=%" PRIu32 "%% profile=%s",
                     mapper_ticks, send_busy, sat_pct, profile.name);
            mapper_ticks = 0;
            send_busy = 0;
            mouse_saturated = 0;
            stat_start_us = now;
        }
    }
}

esp_err_t input_mapper_start(void)
{
    if (xTaskCreate(mapper_task, "mapper", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    bridge_profile_t p;
    ESP_ERROR_CHECK(bridge_profile_get_active(&p));
    ESP_LOGI(TAG, "input mapping enabled (%d Hz, profile=%s, WASD=%s %u/%u ms, "
                  "mouse div=%u EMA=%u ms curve=%u ADS=%u%%)",
             CONFIG_APP_REPORT_RATE_HZ, p.name, p.wasd_smoothing ? "smooth" : "raw",
             p.wasd_attack_ms, p.wasd_release_ms, p.mouse_scale_div,
             p.mouse_smoothing_ms, p.mouse_curve_strength, p.ads_percent);
    ESP_LOGI(TAG, "profile hotkey: Ctrl+Alt+P");
    return ESP_OK;
}
