#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BRIDGE_PROFILE_COUNT 3
#define BRIDGE_BINDING_COUNT 14
#define BRIDGE_PROFILE_VERSION 7

typedef enum {
    BRIDGE_BIND_KEY = 1,
    BRIDGE_BIND_MODIFIER = 2,
    BRIDGE_BIND_MOUSE_BUTTON = 3,
} bridge_binding_kind_t;

typedef struct {
    uint8_t kind;
    uint8_t code;          /* HID keycode, modifier bit mask, or mouse button bit mask */
    uint8_t target_button; /* 0 disables, 1..12 selects the virtual controller control */
    uint8_t reserved;
} bridge_binding_t;

typedef struct {
    char name[12];

    bool wasd_smoothing;
    uint16_t wasd_attack_ms;
    uint16_t wasd_release_ms;
    uint8_t walk_percent;

    uint16_t mouse_scale_div;
    uint16_t mouse_smoothing_ms;
    uint8_t mouse_curve_strength; /* 0 linear .. 100 quadratic */
    uint8_t ads_percent;
    uint16_t ads_blend_ms;

    uint8_t wheel_up_button;   /* 0 disabled, 1..12 gamepad button */
    uint8_t wheel_down_button; /* 0 disabled, 1..12 gamepad button */
    uint16_t wheel_pulse_ms;

    bridge_binding_t bindings[BRIDGE_BINDING_COUNT];

    /* Protocol v2 motion tuning; appended to preserve the v3 layout prefix. */
    uint8_t wasd_model;            /* 0 = timed arc, 1 = spring / speed limit */
    uint16_t wasd_turn_ms;        /* rotation time for timed arc */
    uint8_t wasd_ease_percent;    /* 0 = linear, 100 = smoothstep */
    uint16_t wasd_rotation_dps;   /* spring-mode angular velocity cap */
    uint16_t wasd_spring_response_ms;
    uint16_t wasd_radial_speed_x100; /* units of full stick per second x100 */

    /* Protocol v3 angular variation. Angles are stored in hundredths of a degree. */
    uint16_t wasd_opening_variation_x100; /* 0..1600 = 0.00..16.00 degrees */
    uint16_t wasd_settle_ms;              /* opening variation decay */
    uint16_t wasd_held_drift_x100;        /* 0..250 = 0.00..2.50 degrees */
    uint16_t wasd_variation_pace_ms;      /* interval between held-drift goals */

    /* Protocol v4 radial variation. Percent drift is stored in hundredths of a percent. */
    uint8_t wasd_normal_min_percent;       /* normal held-radius lower clamp */
    uint8_t wasd_normal_max_percent;       /* normal held-radius target / upper clamp */
    uint8_t wasd_walk_min_percent;         /* walk baseline lower safety clamp */
    uint8_t wasd_walk_max_percent;         /* walk baseline upper safety clamp */
    uint16_t wasd_held_radius_drift_x100;  /* walk-only +/- percentage points x100 */
    uint16_t wasd_radius_variation_pace_ms;/* interval between held-radius goals */
} bridge_profile_t;

esp_err_t bridge_profiles_init(void);

/* Snapshot APIs are safe while the BLE configuration service updates profiles live. */
esp_err_t bridge_profile_get(uint8_t index, bridge_profile_t *out);
esp_err_t bridge_profile_get_active(bridge_profile_t *out);
uint8_t bridge_profile_active_index(void);

/* Runtime edits take effect immediately but are not persistent until bridge_profiles_save(). */
esp_err_t bridge_profile_set(uint8_t index, const bridge_profile_t *profile);
esp_err_t bridge_profile_reset(uint8_t index);
esp_err_t bridge_profiles_reset_all(void);

/* Profile selection is persisted independently so switching profiles does not accidentally
 * save unsaved live tuning. */
esp_err_t bridge_profile_set_active(uint8_t index);
esp_err_t bridge_profile_cycle(void);

/* Persist all profile values and the selected profile to NVS. */
esp_err_t bridge_profiles_save(void);

#ifdef __cplusplus
}
#endif
