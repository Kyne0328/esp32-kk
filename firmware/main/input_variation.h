#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t rng;
    int16_t target_x;
    int16_t target_y;
    int64_t move_at_us;
    int64_t last_update_us;
    int64_t next_drift_goal_us;
    float angle_deg;
    float drift_goal_deg;
    float move_offset_deg;
    bool enabled_last;
} input_stick_variation_t;

void input_stick_variation_init(input_stick_variation_t *state, uint32_t seed,
                                int64_t now_us);

void input_stick_variation_apply(input_stick_variation_t *state, bool enabled,
                                 int16_t target_x, int16_t target_y,
                                 uint16_t opening_variation_x100,
                                 uint16_t settle_ms,
                                 uint16_t held_drift_x100,
                                 uint16_t variation_pace_ms,
                                 int64_t now_us, int16_t max_magnitude,
                                 int16_t *x, int16_t *y);

#ifdef __cplusplus
}
#endif
