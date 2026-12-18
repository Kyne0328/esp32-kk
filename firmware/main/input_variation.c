#include "input_variation.h"

#include <math.h>
#include <stddef.h>

#define DEG_TO_RAD 0.01745329251994329577f

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state ? *state : 0x7bdfbf91u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static float random01(input_stick_variation_t *state)
{
    return (float)(xorshift32(&state->rng) >> 8) * (1.0f / 16777216.0f);
}

static int16_t clamp_round(float value, int16_t limit)
{
    if (value > (float)limit) value = (float)limit;
    if (value < (float)-limit) value = (float)-limit;
    return (int16_t)(value >= 0.0f ? value + 0.5f : value - 0.5f);
}

static void reset_motion(input_stick_variation_t *state, int64_t now_us)
{
    state->move_at_us = now_us;
    state->last_update_us = now_us;
    state->next_drift_goal_us = 0;
    state->angle_deg = 0.0f;
    state->drift_goal_deg = 0.0f;
    state->move_offset_deg = 0.0f;
}

void input_stick_variation_init(input_stick_variation_t *state, uint32_t seed,
                                int64_t now_us)
{
    if (!state) return;
    *state = (input_stick_variation_t){
        .rng = seed ? seed : 0x7bdfbf91u,
        .last_update_us = now_us,
        .move_at_us = now_us,
    };
}

void input_stick_variation_apply(input_stick_variation_t *state, bool enabled,
                                 int16_t target_x, int16_t target_y,
                                 uint16_t opening_variation_x100,
                                 uint16_t settle_ms,
                                 uint16_t held_drift_x100,
                                 uint16_t variation_pace_ms,
                                 int64_t now_us, int16_t max_magnitude,
                                 int16_t *x, int16_t *y)
{
    if (!state || !x || !y || max_magnitude <= 0) return;

    const bool target_active = target_x != 0 || target_y != 0;
    const bool target_changed = target_x != state->target_x || target_y != state->target_y;
    const bool became_enabled = enabled && !state->enabled_last;
    state->target_x = target_x;
    state->target_y = target_y;
    state->enabled_last = enabled;

    if (!enabled || !target_active) {
        reset_motion(state, now_us);
        return;
    }

    if (target_changed || became_enabled) {
        const float max_opening = (float)opening_variation_x100 / 100.0f;
        const float sign = random01(state) < 0.5f ? -1.0f : 1.0f;
        state->move_offset_deg = sign * max_opening * (0.35f + 0.65f * random01(state));
        state->move_at_us = now_us;
        state->next_drift_goal_us = 0;
    }

    if (held_drift_x100 > 0) {
        if (state->next_drift_goal_us == 0 || now_us >= state->next_drift_goal_us) {
            const float max_drift = (float)held_drift_x100 / 100.0f;
            state->drift_goal_deg = (random01(state) * 2.0f - 1.0f) * max_drift;
            state->next_drift_goal_us = now_us + (int64_t)variation_pace_ms * 1000;
        }
    } else {
        state->drift_goal_deg = 0.0f;
        state->next_drift_goal_us = 0;
    }

    int64_t elapsed_us = now_us - state->last_update_us;
    if (elapsed_us < 0) elapsed_us = 0;
    if (elapsed_us > 100000) elapsed_us = 100000;
    state->last_update_us = now_us;

    int64_t age_us = now_us - state->move_at_us;
    if (age_us < 0) age_us = 0;
    const float age_ms = (float)age_us / 1000.0f;
    const float settle = settle_ms < 100 ? 100.0f : (float)settle_ms;
    const float onset = 1.0f - expf(-age_ms / 55.0f);
    const float envelope = onset * expf(-age_ms / (settle * 0.38f));
    const float opening = state->move_offset_deg * envelope;
    const float desired = opening + state->drift_goal_deg;
    const float response = 1.0f - expf(-((float)elapsed_us / 1000.0f) / 42.0f);
    state->angle_deg += (desired - state->angle_deg) * response;

    if (*x == 0 && *y == 0) return;

    const float radians = state->angle_deg * DEG_TO_RAD;
    const float c = cosf(radians);
    const float s = sinf(radians);
    float rotated_x = (float)*x * c - (float)*y * s;
    float rotated_y = (float)*x * s + (float)*y * c;

    if (target_x > 0 && rotated_x < 0.0f) rotated_x = 0.0f;
    if (target_x < 0 && rotated_x > 0.0f) rotated_x = 0.0f;
    if (target_y > 0 && rotated_y < 0.0f) rotated_y = 0.0f;
    if (target_y < 0 && rotated_y > 0.0f) rotated_y = 0.0f;

    *x = clamp_round(rotated_x, max_magnitude);
    *y = clamp_round(rotated_y, max_magnitude);
}
