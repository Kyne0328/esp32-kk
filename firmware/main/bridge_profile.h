#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BRIDGE_PROFILE_COUNT 3
#define BRIDGE_BINDING_COUNT 14
#define BRIDGE_PROFILE_VERSION 2

typedef enum {
    BRIDGE_BIND_KEY = 1,
    BRIDGE_BIND_MODIFIER = 2,
    BRIDGE_BIND_MOUSE_BUTTON = 3,
} bridge_binding_kind_t;

typedef struct {
    uint8_t kind;
    uint8_t code;          /* HID keycode, modifier bit mask, or mouse button bit mask */
    uint8_t target_button; /* 1..12 */
    uint8_t reserved;
} bridge_binding_t;

typedef struct {
    char name[12];

    bool wasd_smoothing;
    uint16_t wasd_attack_ms;
    uint16_t wasd_release_ms;
    uint8_t walk_percent;

    uint16_t mouse_smoothing_ms;
    uint8_t mouse_curve_strength; /* 0 linear .. 100 quadratic */
    uint8_t ads_percent;
    uint16_t ads_blend_ms;

    uint8_t wheel_up_button;   /* 0 disabled, 1..12 gamepad button */
    uint8_t wheel_down_button; /* 0 disabled, 1..12 gamepad button */
    uint16_t wheel_pulse_ms;

    bridge_binding_t bindings[BRIDGE_BINDING_COUNT];
} bridge_profile_t;

esp_err_t bridge_profiles_init(void);
const bridge_profile_t *bridge_profile_active(void);
uint8_t bridge_profile_active_index(void);
esp_err_t bridge_profile_set_active(uint8_t index);
esp_err_t bridge_profile_cycle(void);
esp_err_t bridge_profiles_save(void);

#ifdef __cplusplus
}
#endif
