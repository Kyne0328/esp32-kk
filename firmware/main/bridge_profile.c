#include "bridge_profile.h"

#include <string.h>
#include <stddef.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "sdkconfig.h"

#define KEY_E     0x08
#define KEY_F     0x09
#define KEY_Q     0x14
#define KEY_R     0x15
#define KEY_ESC   0x29
#define KEY_TAB   0x2B
#define KEY_SPACE 0x2C

#define MOD_LCTRL  0x01
#define MOD_LSHIFT 0x02

static const char *TAG = "profile";
static const char *NVS_NS = "bridge_cfg";
static const char *NVS_PROFILES = "profiles_v8";
static const char *NVS_PROFILES_V7 = "profiles_v7";
static const char *NVS_PROFILES_V6 = "profiles_v6";
static const char *NVS_PROFILES_V5 = "profiles_v5";
static const char *NVS_PROFILES_V4 = "profiles_v4";
static const char *NVS_PROFILES_V3 = "profiles_v3";

typedef struct {
    uint32_t version;
    bridge_profile_t profiles[BRIDGE_PROFILE_COUNT];
} profile_store_t;

/* Exact persisted v3 layout, before the motion fields were appended. */
typedef struct {
    char name[12];
    bool wasd_smoothing;
    uint16_t wasd_attack_ms;
    uint16_t wasd_release_ms;
    uint8_t walk_percent;
    uint16_t mouse_scale_div;
    uint16_t mouse_smoothing_ms;
    uint8_t mouse_curve_strength;
    uint8_t ads_percent;
    uint16_t ads_blend_ms;
    uint8_t wheel_up_button;
    uint8_t wheel_down_button;
    uint16_t wheel_pulse_ms;
    bridge_binding_t bindings[BRIDGE_BINDING_COUNT];
} bridge_profile_v3_t;

typedef struct {
    uint32_t version;
    bridge_profile_v3_t profiles[BRIDGE_PROFILE_COUNT];
} profile_store_v3_t;

/* Exact persisted v4 layout, before the motion-variation fields were appended. */
typedef struct {
    char name[12];
    bool wasd_smoothing;
    uint16_t wasd_attack_ms;
    uint16_t wasd_release_ms;
    uint8_t walk_percent;
    uint16_t mouse_scale_div;
    uint16_t mouse_smoothing_ms;
    uint8_t mouse_curve_strength;
    uint8_t ads_percent;
    uint16_t ads_blend_ms;
    uint8_t wheel_up_button;
    uint8_t wheel_down_button;
    uint16_t wheel_pulse_ms;
    bridge_binding_t bindings[BRIDGE_BINDING_COUNT];
    uint8_t wasd_model;
    uint16_t wasd_turn_ms;
    uint8_t wasd_ease_percent;
    uint16_t wasd_rotation_dps;
    uint16_t wasd_spring_response_ms;
    uint16_t wasd_radial_speed_x100;
} bridge_profile_v4_t;

typedef struct {
    uint32_t version;
    bridge_profile_v4_t profiles[BRIDGE_PROFILE_COUNT];
} profile_store_v4_t;

/* Exact persisted v5 layout, before radial variation fields were appended. */
typedef struct {
    char name[12];
    bool wasd_smoothing;
    uint16_t wasd_attack_ms;
    uint16_t wasd_release_ms;
    uint8_t walk_percent;
    uint16_t mouse_scale_div;
    uint16_t mouse_smoothing_ms;
    uint8_t mouse_curve_strength;
    uint8_t ads_percent;
    uint16_t ads_blend_ms;
    uint8_t wheel_up_button;
    uint8_t wheel_down_button;
    uint16_t wheel_pulse_ms;
    bridge_binding_t bindings[BRIDGE_BINDING_COUNT];
    uint8_t wasd_model;
    uint16_t wasd_turn_ms;
    uint8_t wasd_ease_percent;
    uint16_t wasd_rotation_dps;
    uint16_t wasd_spring_response_ms;
    uint16_t wasd_radial_speed_x100;
    uint16_t wasd_opening_variation_x100;
    uint16_t wasd_settle_ms;
    uint16_t wasd_held_drift_x100;
    uint16_t wasd_variation_pace_ms;
} bridge_profile_v5_t;

typedef struct {
    uint32_t version;
    bridge_profile_v5_t profiles[BRIDGE_PROFILE_COUNT];
} profile_store_v5_t;

_Static_assert(offsetof(bridge_profile_t, wasd_model) >= sizeof(bridge_profile_v3_t),
               "v3 profile size must fit in current profile layout");
_Static_assert(offsetof(bridge_profile_t, wasd_opening_variation_x100) >=
                   sizeof(bridge_profile_v4_t),
               "v4 profile size must fit before variation fields");
_Static_assert(offsetof(bridge_profile_t, wasd_normal_min_percent) >=
                   sizeof(bridge_profile_v5_t),
               "v5 profile size must fit before radial variation fields");

static profile_store_t s_store;
static uint8_t s_active;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

#define BIND(kind_, code_, btn_) { .kind=(kind_), .code=(code_), .target_button=(btn_) }

static bridge_profile_t make_profile(const char *name, bool wasd_smoothing,
                                     uint16_t attack_ms, uint16_t release_ms,
                                     uint8_t walk_percent, uint16_t mouse_scale_div,
                                     uint16_t mouse_smoothing_ms, uint8_t curve,
                                     uint8_t ads_percent)
{
    bridge_profile_t p = {
        .wasd_smoothing = wasd_smoothing,
        .wasd_attack_ms = attack_ms,
        .wasd_release_ms = release_ms,
        .walk_percent = walk_percent,
        .mouse_scale_div = mouse_scale_div,
        .mouse_smoothing_ms = mouse_smoothing_ms,
        .mouse_curve_strength = curve,
        .ads_percent = ads_percent,
        .ads_blend_ms = CONFIG_APP_MOUSE_ADS_BLEND_MS,
        .wheel_up_button = CONFIG_APP_WHEEL_UP_BUTTON,
        .wheel_down_button = CONFIG_APP_WHEEL_DOWN_BUTTON,
        .wheel_pulse_ms = CONFIG_APP_WHEEL_PULSE_MS,
        .wasd_model = wasd_smoothing ? 1 : 0,
        /* Timed-arc settings remain for backward compatibility and live A/B tests.
         * Smoothed defaults use the stateful spring/rate-limited model. */
        .wasd_turn_ms = 90,
        .wasd_ease_percent = 100,
        .wasd_rotation_dps = 540,
        .wasd_spring_response_ms = 90,
        .wasd_radial_speed_x100 = 1200,
        .wasd_opening_variation_x100 = CONFIG_APP_WASD_OPENING_VARIATION_X100,
        .wasd_settle_ms = CONFIG_APP_WASD_SETTLE_MS,
        .wasd_held_drift_x100 = CONFIG_APP_WASD_HELD_DRIFT_X100,
        .wasd_variation_pace_ms = CONFIG_APP_WASD_VARIATION_PACE_MS,
        .wasd_normal_min_percent = CONFIG_APP_WASD_NORMAL_MIN_PERCENT,
        .wasd_normal_max_percent = CONFIG_APP_WASD_NORMAL_MAX_PERCENT,
        .wasd_walk_min_percent = CONFIG_APP_WASD_WALK_MIN_PERCENT,
        .wasd_walk_max_percent = CONFIG_APP_WASD_WALK_MAX_PERCENT,
        .wasd_held_radius_drift_x100 = CONFIG_APP_WASD_HELD_RADIUS_DRIFT_X100,
        .wasd_radius_variation_pace_ms = CONFIG_APP_WASD_RADIUS_VARIATION_PACE_MS,
        .bindings = {
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x01, CONFIG_APP_BIND_MOUSE1_BUTTON),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x02, CONFIG_APP_BIND_MOUSE2_BUTTON),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x04, CONFIG_APP_BIND_MOUSE3_BUTTON),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x08, CONFIG_APP_BIND_MOUSE4_BUTTON),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x10, CONFIG_APP_BIND_MOUSE5_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_SPACE, CONFIG_APP_BIND_SPACE_BUTTON),
            BIND(BRIDGE_BIND_MODIFIER, MOD_LSHIFT, CONFIG_APP_BIND_LSHIFT_BUTTON),
            BIND(BRIDGE_BIND_MODIFIER, MOD_LCTRL, CONFIG_APP_BIND_LCTRL_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_E, CONFIG_APP_BIND_E_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_Q, CONFIG_APP_BIND_Q_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_R, CONFIG_APP_BIND_R_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_F, CONFIG_APP_BIND_F_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_TAB, CONFIG_APP_BIND_TAB_BUTTON),
            BIND(BRIDGE_BIND_KEY, KEY_ESC, CONFIG_APP_BIND_ESC_BUTTON),
        },
    };
    strncpy(p.name, name, sizeof(p.name) - 1);
    p.name[sizeof(p.name) - 1] = '\0';
    return p;
}

static bridge_profile_t make_default_profile(uint8_t index)
{
    switch (index) {
    case 0:
        return make_profile("Raw", false, 0, 0,
                            CONFIG_APP_WASD_WALK_PERCENT,
                            CONFIG_APP_MOUSE_SCALE_DIV,
                            0, 0, 100);
    case 2:
        return make_profile("Precision", true,
                            CONFIG_APP_WASD_ATTACK_MS + 5,
                            CONFIG_APP_WASD_RELEASE_MS,
                            CONFIG_APP_WASD_WALK_PERCENT > 5
                                ? CONFIG_APP_WASD_WALK_PERCENT - 5
                                : CONFIG_APP_WASD_WALK_PERCENT,
                            CONFIG_APP_MOUSE_SCALE_DIV,
                            CONFIG_APP_MOUSE_SMOOTHING_MS + 30,
                            CONFIG_APP_MOUSE_CURVE_STRENGTH < 75
                                ? CONFIG_APP_MOUSE_CURVE_STRENGTH + 25
                                : 100,
                            CONFIG_APP_MOUSE_ADS_PERCENT > 10
                                ? CONFIG_APP_MOUSE_ADS_PERCENT - 10
                                : CONFIG_APP_MOUSE_ADS_PERCENT);
    case 1:
    default:
        return make_profile("FPS", true,
                            CONFIG_APP_WASD_ATTACK_MS,
                            CONFIG_APP_WASD_RELEASE_MS,
                            CONFIG_APP_WASD_WALK_PERCENT,
                            CONFIG_APP_MOUSE_SCALE_DIV,
                            CONFIG_APP_MOUSE_SMOOTHING_MS,
                            CONFIG_APP_MOUSE_CURVE_STRENGTH,
                            CONFIG_APP_MOUSE_ADS_PERCENT);
    }
}

static void load_defaults(void)
{
    profile_store_t defaults = {
        .version = BRIDGE_PROFILE_VERSION,
    };
    for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; i++) {
        defaults.profiles[i] = make_default_profile(i);
    }

    taskENTER_CRITICAL(&s_mux);
    s_store = defaults;
    s_active = 1;
    taskEXIT_CRITICAL(&s_mux);
}

static void migrate_v7_stateful_defaults(bridge_profile_t *p)
{
    if (!p || !p->wasd_smoothing) {
        return;
    }

    /* Upgrade only the exact old compiled defaults. A user who changed any of
     * the steering parameters keeps the explicit timed-arc choice. */
    if (p->wasd_model == 0 &&
        p->wasd_turn_ms == 90 &&
        p->wasd_ease_percent == 100 &&
        p->wasd_rotation_dps == 540 &&
        p->wasd_spring_response_ms == 90 &&
        p->wasd_radial_speed_x100 == 600) {
        p->wasd_model = 1;
        p->wasd_radial_speed_x100 = 1200;
    }

    /* Timer-driven held variation is no longer part of the default live model.
     * Keep non-default values because they may be intentional experiments. */
    if (p->wasd_held_drift_x100 == 80 && p->wasd_variation_pace_ms == 750) {
        p->wasd_held_drift_x100 = 0;
    }
    if (p->wasd_held_radius_drift_x100 == 200 &&
        p->wasd_radius_variation_pace_ms == 650) {
        p->wasd_held_radius_drift_x100 = 0;
    }
}

static void migrate_v6_measured_defaults(bridge_profile_t *p, uint8_t index)
{
    if (!p || !p->wasd_smoothing) {
        return;
    }

    const uint16_t old_attack_ms = index == 2 ? 25 : 20;
    if (p->wasd_attack_ms == old_attack_ms) {
        p->wasd_attack_ms = index == 2 ? 115 : 110;
    }
    if (p->wasd_opening_variation_x100 == 900) {
        p->wasd_opening_variation_x100 = 650;
    }
    if (p->wasd_settle_ms == 900) {
        p->wasd_settle_ms = 200;
    }
    if (p->wasd_normal_min_percent == 60 &&
        p->wasd_normal_max_percent == 100) {
        p->wasd_normal_min_percent = 100;
        p->wasd_normal_max_percent = 100;
    }
    if (p->wasd_walk_min_percent == 20 &&
        p->wasd_walk_max_percent == 45) {
        p->wasd_walk_min_percent = 20;
        p->wasd_walk_max_percent = 80;
    }
    if (p->wasd_held_radius_drift_x100 == 150) {
        p->wasd_held_radius_drift_x100 = 200;
    }
}

static bool profile_valid(const bridge_profile_t *p)
{
    if (!p ||
        p->wasd_attack_ms > 250 ||
        p->wasd_release_ms > 250 ||
        p->walk_percent < 1 || p->walk_percent > 100 ||
        p->mouse_scale_div < 1 || p->mouse_scale_div > 512 ||
        p->mouse_smoothing_ms > 500 ||
        p->mouse_curve_strength > 100 ||
        p->ads_percent < 1 || p->ads_percent > 100 ||
        p->ads_blend_ms > 250 ||
        p->wheel_up_button > 12 ||
        p->wheel_down_button > 12 ||
        p->wheel_pulse_ms < 1 || p->wheel_pulse_ms > 250 ||
        p->wasd_model > 1 ||
        p->wasd_turn_ms > 320 ||
        p->wasd_ease_percent > 100 ||
        p->wasd_rotation_dps < 90 || p->wasd_rotation_dps > 1440 ||
        p->wasd_spring_response_ms < 15 || p->wasd_spring_response_ms > 240 ||
        p->wasd_radial_speed_x100 < 100 || p->wasd_radial_speed_x100 > 1200 ||
        p->wasd_opening_variation_x100 > 1600 ||
        p->wasd_settle_ms < 200 || p->wasd_settle_ms > 2000 ||
        p->wasd_held_drift_x100 > 250 ||
        p->wasd_variation_pace_ms < 200 || p->wasd_variation_pace_ms > 1500 ||
        p->wasd_normal_min_percent < 1 || p->wasd_normal_min_percent > 100 ||
        p->wasd_normal_max_percent < p->wasd_normal_min_percent ||
        p->wasd_normal_max_percent > 100 ||
        p->wasd_walk_min_percent < 1 || p->wasd_walk_min_percent > 100 ||
        p->wasd_walk_max_percent < p->wasd_walk_min_percent ||
        p->wasd_walk_max_percent > 100 ||
        (p->wasd_smoothing &&
         (p->walk_percent < p->wasd_walk_min_percent ||
          p->walk_percent > p->wasd_walk_max_percent)) ||
        p->wasd_held_radius_drift_x100 > 1000 ||
        p->wasd_radius_variation_pace_ms < 200 ||
        p->wasd_radius_variation_pace_ms > 1500) {
        return false;
    }

    for (uint8_t i = 0; i < BRIDGE_BINDING_COUNT; i++) {
        if (p->bindings[i].target_button > 12) {
            return false;
        }
    }
    return true;
}

static bool store_valid(const profile_store_t *store)
{
    if (!store || store->version != BRIDGE_PROFILE_VERSION) {
        return false;
    }
    for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; i++) {
        if (!profile_valid(&store->profiles[i])) {
            return false;
        }
    }
    return true;
}

static esp_err_t save_active_index(uint8_t active)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, "active", active);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t bridge_profiles_save(void)
{
    profile_store_t snapshot;
    uint8_t active;

    taskENTER_CRITICAL(&s_mux);
    snapshot = s_store;
    active = s_active;
    taskEXIT_CRITICAL(&s_mux);

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_blob(h, NVS_PROFILES, &snapshot, sizeof(snapshot));
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "active", active);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

esp_err_t bridge_profiles_init(void)
{
    load_defaults();

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "no saved runtime profiles; using firmware defaults");
        return bridge_profiles_save();
    }
    if (err != ESP_OK) {
        return err;
    }

    profile_store_t candidate;
    size_t size = sizeof(candidate);
    const esp_err_t read_result = nvs_get_blob(h, NVS_PROFILES, &candidate, &size);
    const bool store_loaded = read_result == ESP_OK &&
                              size == sizeof(candidate) && store_valid(&candidate);
    bool migrated = false;
    if (store_loaded) {
        taskENTER_CRITICAL(&s_mux);
        s_store = candidate;
        taskEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "loaded runtime profiles from NVS");
    } else if (read_result == ESP_ERR_NVS_NOT_FOUND) {
        /* v8 keeps the v7 binary layout but changes only default behavior. */
        profile_store_t legacy_v7;
        size_t v7_size = sizeof(legacy_v7);
        if (nvs_get_blob(h, NVS_PROFILES_V7, &legacy_v7, &v7_size) == ESP_OK &&
            v7_size == sizeof(legacy_v7) && legacy_v7.version == 7) {
            legacy_v7.version = BRIDGE_PROFILE_VERSION;
            for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; ++i) {
                migrate_v7_stateful_defaults(&legacy_v7.profiles[i]);
            }
            if (store_valid(&legacy_v7)) {
                taskENTER_CRITICAL(&s_mux);
                s_store = legacy_v7;
                taskEXIT_CRITICAL(&s_mux);
                migrated = true;
                ESP_LOGI(TAG, "migrated saved v7 profiles to v8 stateful defaults");
            }
        }

        /*
         * v7 keeps the v6 binary layout but changes radial semantics and adopts
         * measured defaults. Migrate known old default values while preserving
         * user-edited values.
         */
        profile_store_t legacy_v6;
        size_t v6_size = sizeof(legacy_v6);
        if (!migrated &&
            nvs_get_blob(h, NVS_PROFILES_V6, &legacy_v6, &v6_size) == ESP_OK &&
            v6_size == sizeof(legacy_v6) && legacy_v6.version == 6) {
            legacy_v6.version = BRIDGE_PROFILE_VERSION;
            for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; ++i) {
                migrate_v6_measured_defaults(&legacy_v6.profiles[i], i);
                migrate_v7_stateful_defaults(&legacy_v6.profiles[i]);
            }
            if (store_valid(&legacy_v6)) {
                taskENTER_CRITICAL(&s_mux);
                s_store = legacy_v6;
                taskEXIT_CRITICAL(&s_mux);
                migrated = true;
                ESP_LOGI(TAG, "migrated saved v6 profiles to v8 measured defaults");
            }
        }

        profile_store_v5_t legacy_v5;
        size_t v5_size = sizeof(legacy_v5);
        if (!migrated &&
            nvs_get_blob(h, NVS_PROFILES_V5, &legacy_v5, &v5_size) == ESP_OK &&
            v5_size == sizeof(legacy_v5) && legacy_v5.version == 5) {
            profile_store_t restored;
            taskENTER_CRITICAL(&s_mux);
            restored = s_store; /* start from valid v8 defaults */
            taskEXIT_CRITICAL(&s_mux);
            for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; ++i) {
                memcpy(&restored.profiles[i], &legacy_v5.profiles[i],
                       sizeof(bridge_profile_v5_t));
                migrate_v7_stateful_defaults(&restored.profiles[i]);
            }
            if (store_valid(&restored)) {
                taskENTER_CRITICAL(&s_mux);
                s_store = restored;
                taskEXIT_CRITICAL(&s_mux);
                migrated = true;
                ESP_LOGI(TAG, "migrated saved v5 profiles to v8 measured defaults");
            }
        }

        profile_store_v4_t legacy_v4;
        size_t v4_size = sizeof(legacy_v4);
        if (!migrated &&
            nvs_get_blob(h, NVS_PROFILES_V4, &legacy_v4, &v4_size) == ESP_OK &&
            v4_size == sizeof(legacy_v4) && legacy_v4.version == 4) {
            profile_store_t restored;
            taskENTER_CRITICAL(&s_mux);
            restored = s_store; /* start from valid v8 defaults */
            taskEXIT_CRITICAL(&s_mux);
            for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; ++i) {
                memcpy(&restored.profiles[i], &legacy_v4.profiles[i],
                       sizeof(bridge_profile_v4_t));
                migrate_v7_stateful_defaults(&restored.profiles[i]);
            }
            if (store_valid(&restored)) {
                taskENTER_CRITICAL(&s_mux);
                s_store = restored;
                taskEXIT_CRITICAL(&s_mux);
                migrated = true;
                ESP_LOGI(TAG, "migrated saved v4 profiles to v8 defaults");
            }
        }

        if (!migrated) {
            profile_store_v3_t legacy_v3;
            size_t v3_size = sizeof(legacy_v3);
            if (nvs_get_blob(h, NVS_PROFILES_V3, &legacy_v3, &v3_size) == ESP_OK &&
                v3_size == sizeof(legacy_v3) && legacy_v3.version == 3) {
                profile_store_t restored;
                taskENTER_CRITICAL(&s_mux);
                restored = s_store; /* start from valid v8 defaults */
                taskEXIT_CRITICAL(&s_mux);
                for (uint8_t i = 0; i < BRIDGE_PROFILE_COUNT; ++i) {
                    memcpy(&restored.profiles[i], &legacy_v3.profiles[i],
                           sizeof(bridge_profile_v3_t));
                    migrate_v7_stateful_defaults(&restored.profiles[i]);
                }
                if (store_valid(&restored)) {
                    taskENTER_CRITICAL(&s_mux);
                    s_store = restored;
                    taskEXIT_CRITICAL(&s_mux);
                    migrated = true;
                    ESP_LOGI(TAG, "migrated saved v3 profiles to v8 defaults");
                }
            }
        }
    }

    if (!store_loaded && !migrated) {
        /* An incompatible or corrupted blob is left untouched. */
        ESP_LOGW(TAG, "saved profiles unavailable/incompatible (err=%s, size=%u); "
                      "using firmware defaults",
                 esp_err_to_name(read_result), (unsigned)size);
    }

    uint8_t active = 1;
    if ((store_loaded || migrated) &&
        nvs_get_u8(h, "active", &active) == ESP_OK &&
        active < BRIDGE_PROFILE_COUNT) {
        taskENTER_CRITICAL(&s_mux);
        s_active = active;
        taskEXIT_CRITICAL(&s_mux);
    }
    nvs_close(h);

    if (migrated) {
        /* Keep legacy keys for recovery; write an independent v8 blob. */
        const esp_err_t save_err = bridge_profiles_save();
        if (save_err != ESP_OK) {
            ESP_LOGW(TAG, "legacy profile migration loaded but v8 save failed: %s",
                     esp_err_to_name(save_err));
        }
    }

    bridge_profile_t profile;
    bridge_profile_get_active(&profile);
    ESP_LOGI(TAG, "active profile %u/%u: %s", (unsigned)(bridge_profile_active_index() + 1),
             (unsigned)BRIDGE_PROFILE_COUNT, profile.name);
    return ESP_OK;
}

esp_err_t bridge_profile_get(uint8_t index, bridge_profile_t *out)
{
    if (!out || index >= BRIDGE_PROFILE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL(&s_mux);
    *out = s_store.profiles[index];
    taskEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

esp_err_t bridge_profile_get_active(bridge_profile_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL(&s_mux);
    *out = s_store.profiles[s_active];
    taskEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

uint8_t bridge_profile_active_index(void)
{
    uint8_t active;
    taskENTER_CRITICAL(&s_mux);
    active = s_active;
    taskEXIT_CRITICAL(&s_mux);
    return active;
}

esp_err_t bridge_profile_set(uint8_t index, const bridge_profile_t *profile)
{
    if (index >= BRIDGE_PROFILE_COUNT || !profile_valid(profile)) {
        return ESP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL(&s_mux);
    /* Names and source binding identities are firmware-owned. BLE configuration changes only
     * tuning values and target controls, never the meaning/order of an input slot. */
    bridge_profile_t next = *profile;
    memcpy(next.name, s_store.profiles[index].name, sizeof(next.name));
    for (uint8_t i = 0; i < BRIDGE_BINDING_COUNT; i++) {
        next.bindings[i].kind = s_store.profiles[index].bindings[i].kind;
        next.bindings[i].code = s_store.profiles[index].bindings[i].code;
        next.bindings[i].reserved = 0;
    }
    s_store.profiles[index] = next;
    taskEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

esp_err_t bridge_profile_reset(uint8_t index)
{
    if (index >= BRIDGE_PROFILE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    bridge_profile_t profile = make_default_profile(index);
    taskENTER_CRITICAL(&s_mux);
    s_store.profiles[index] = profile;
    taskEXIT_CRITICAL(&s_mux);
    return ESP_OK;
}

esp_err_t bridge_profiles_reset_all(void)
{
    load_defaults();
    return ESP_OK;
}

esp_err_t bridge_profile_set_active(uint8_t index)
{
    if (index >= BRIDGE_PROFILE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    taskENTER_CRITICAL(&s_mux);
    s_active = index;
    taskEXIT_CRITICAL(&s_mux);

    const esp_err_t err = save_active_index(index);
    bridge_profile_t profile;
    bridge_profile_get(index, &profile);
    ESP_LOGI(TAG, "profile -> %u/%u: %s", (unsigned)(index + 1),
             (unsigned)BRIDGE_PROFILE_COUNT, profile.name);
    return err;
}

esp_err_t bridge_profile_cycle(void)
{
    return bridge_profile_set_active((uint8_t)((bridge_profile_active_index() + 1) %
                                               BRIDGE_PROFILE_COUNT));
}
