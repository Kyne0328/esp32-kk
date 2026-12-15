#include "bridge_profile.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#define KEY_E     0x08
#define KEY_F     0x09
#define KEY_P     0x13
#define KEY_Q     0x14
#define KEY_R     0x15
#define KEY_ESC   0x29
#define KEY_TAB   0x2B
#define KEY_SPACE 0x2C

#define MOD_LCTRL  0x01
#define MOD_LSHIFT 0x02

static const char *TAG = "profile";
static const char *NVS_NS = "bridge_cfg";

typedef struct {
    uint32_t version;
    bridge_profile_t profiles[BRIDGE_PROFILE_COUNT];
} profile_store_t;

static profile_store_t s_store;
static uint8_t s_active;

#define BIND(kind_, code_, btn_) { .kind=(kind_), .code=(code_), .target_button=(btn_) }

static bridge_profile_t make_profile(const char *name, bool wasd_smoothing,
                                     uint16_t attack_ms, uint16_t release_ms,
                                     uint8_t walk_percent, uint16_t mouse_smoothing_ms,
                                     uint8_t curve, uint8_t ads_percent)
{
    bridge_profile_t p = {
        .wasd_smoothing = wasd_smoothing,
        .wasd_attack_ms = attack_ms,
        .wasd_release_ms = release_ms,
        .walk_percent = walk_percent,
        .mouse_smoothing_ms = mouse_smoothing_ms,
        .mouse_curve_strength = curve,
        .ads_percent = ads_percent,
        .ads_blend_ms = 20,
        .wheel_up_button = 0,
        .wheel_down_button = 0,
        .wheel_pulse_ms = 30,
        .bindings = {
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x01, 1),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x02, 2),
            BIND(BRIDGE_BIND_MOUSE_BUTTON, 0x04, 3),
            BIND(BRIDGE_BIND_KEY, KEY_SPACE, 4),
            BIND(BRIDGE_BIND_MODIFIER, MOD_LSHIFT, 5),
            BIND(BRIDGE_BIND_MODIFIER, MOD_LCTRL, 6),
            BIND(BRIDGE_BIND_KEY, KEY_E, 7),
            BIND(BRIDGE_BIND_KEY, KEY_Q, 8),
            BIND(BRIDGE_BIND_KEY, KEY_R, 9),
            BIND(BRIDGE_BIND_KEY, KEY_F, 10),
            BIND(BRIDGE_BIND_KEY, KEY_TAB, 11),
            BIND(BRIDGE_BIND_KEY, KEY_ESC, 12),
        },
    };
    strncpy(p.name, name, sizeof(p.name) - 1);
    return p;
}

static void load_defaults(void)
{
    memset(&s_store, 0, sizeof(s_store));
    s_store.version = BRIDGE_PROFILE_VERSION;
    s_store.profiles[0] = make_profile("Raw", false, 0, 0, 45, 20, 0, 100);
    s_store.profiles[1] = make_profile("FPS", true, 20, 10, 45, 50, 30, 65);
    s_store.profiles[2] = make_profile("Precision", true, 25, 10, 40, 80, 55, 55);
    s_active = 1;
}

esp_err_t bridge_profiles_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, "profiles", &s_store, sizeof(s_store));
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "active", s_active);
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
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }

    profile_store_t candidate;
    size_t size = sizeof(candidate);
    if (nvs_get_blob(h, "profiles", &candidate, &size) == ESP_OK &&
        size == sizeof(candidate) && candidate.version == BRIDGE_PROFILE_VERSION) {
        s_store = candidate;
    }

    uint8_t active = s_active;
    if (nvs_get_u8(h, "active", &active) == ESP_OK && active < BRIDGE_PROFILE_COUNT) {
        s_active = active;
    }
    nvs_close(h);

    /* Write defaults/upgrade result back so future boots have one canonical schema. */
    err = bridge_profiles_save();
    ESP_LOGI(TAG, "active profile %u/%u: %s", (unsigned)(s_active + 1),
             (unsigned)BRIDGE_PROFILE_COUNT, s_store.profiles[s_active].name);
    return err;
}

const bridge_profile_t *bridge_profile_active(void)
{
    return &s_store.profiles[s_active];
}

uint8_t bridge_profile_active_index(void)
{
    return s_active;
}

esp_err_t bridge_profile_set_active(uint8_t index)
{
    if (index >= BRIDGE_PROFILE_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    s_active = index;
    const esp_err_t err = bridge_profiles_save();
    ESP_LOGI(TAG, "profile -> %u/%u: %s", (unsigned)(s_active + 1),
             (unsigned)BRIDGE_PROFILE_COUNT, s_store.profiles[s_active].name);
    return err;
}

esp_err_t bridge_profile_cycle(void)
{
    return bridge_profile_set_active((uint8_t)((s_active + 1) % BRIDGE_PROFILE_COUNT));
}
