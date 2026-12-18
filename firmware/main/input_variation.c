#include "input_variation.h"

#include <math.h>
#include <stddef.h>

#define DEG_TO_RAD 0.01745329251994329577f
#define HALF_PI    1.57079632679489661923f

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

static float clampf_local(float value, float low, float high)
{
    if (value < low) return low;
    if (value > high) return high;
    return value;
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
    state->next_radius_goal_us = 0;
    state->angle_deg = 0.0f;
    state->drift_goal_deg = 0.0f;
    state->move_offset_deg = 0.0f;
    state->move_radius_percent = 100.0f;
    state->radius_percent = 100.0f;
    state->radius_goal_offset_percent = 0.0f;
    state->turn_pull_in_percent = 0.0f;
    state->radial_initialized = false;
}

static void radius_limits(const input_stick_variation_config_t *config, bool walk,
                          float *out_min, float *out_max)
{
    float low = walk ? (float)config->walk_min_percent : (float)config->normal_min_percent;
    float high = walk ? (float)config->walk_max_percent : (float)config->normal_max_percent;
    if (high < low) {
        const float tmp = low;
        low = high;
        high = tmp;
    }
    *out_min = clampf_local(low, 1.0f, 100.0f);
    *out_max = clampf_local(high, *out_min, 100.0f);
}

static float elapsed_response(int64_t elapsed_us, float time_constant_ms)
{
    if (elapsed_us <= 0) return 0.0f;
    if (time_constant_ms < 1.0f) return 1.0f;
    return 1.0f - expf(-((float)elapsed_us / 1000.0f) / time_constant_ms);
}

static void rotate_vector(float angle_deg, float x, float y, float *out_x, float *out_y)
{
    const float radians = angle_deg * DEG_TO_RAD;
    const float c = cosf(radians);
    const float s = sinf(radians);
    *out_x = x * c - y * s;
    *out_y = x * s + y * c;
}

/*
 * Estimate how much the nominal steering path is currently turning relative to
 * the requested direction. The coupling is intentionally deterministic and is
 * disabled by default until a real controller capture provides a measured value.
 *
 * Direct reversals are excluded because both steering models already route them
 * through center; applying another pull-in there would double-count that motion.
 */
static float turn_pull_in(const input_stick_variation_config_t *config,
                          int16_t target_x, int16_t target_y,
                          int16_t x, int16_t y)
{
    if (!config->turn_pull_in_percent ||
        (x == 0 && y == 0) || (target_x == 0 && target_y == 0)) {
        return 0.0f;
    }

    const float fx = (float)x;
    const float fy = (float)y;
    const float tx = (float)target_x;
    const float ty = (float)target_y;
    const float mag = sqrtf(fx * fx + fy * fy);
    const float target_mag = sqrtf(tx * tx + ty * ty);
    if (mag < 1.0f || target_mag < 1.0f) return 0.0f;

    float cosine = (fx * tx + fy * ty) / (mag * target_mag);
    cosine = clampf_local(cosine, -1.0f, 1.0f);
    if (cosine < 0.0f) return 0.0f;

    const float angle = acosf(cosine);
    const float severity = clampf_local(angle / HALF_PI, 0.0f, 1.0f);
    return severity * (float)config->turn_pull_in_percent;
}

void input_stick_variation_init(input_stick_variation_t *state, uint32_t seed,
                                int64_t now_us)
{
    if (!state) return;
    *state = (input_stick_variation_t){
        .rng = seed ? seed : 0x7bdfbf91u,
        .last_update_us = now_us,
        .move_at_us = now_us,
        .move_radius_percent = 100.0f,
        .radius_percent = 100.0f,
    };
}

void input_stick_variation_apply(input_stick_variation_t *state, bool enabled,
                                 bool walk, int16_t target_x, int16_t target_y,
                                 const input_stick_variation_config_t *config,
                                 int64_t now_us, int16_t max_magnitude,
                                 int16_t *x, int16_t *y)
{
    if (!state || !config || !x || !y || max_magnitude <= 0) return;

    const bool was_active = state->target_x != 0 || state->target_y != 0;
    const bool target_active = target_x != 0 || target_y != 0;
    const bool target_changed = target_x != state->target_x || target_y != state->target_y;
    const bool walk_changed = walk != state->walk_last;
    const bool became_enabled = enabled && !state->enabled_last;

    state->target_x = target_x;
    state->target_y = target_y;
    state->walk_last = walk;
    state->enabled_last = enabled;

    if (!enabled) {
        reset_motion(state, now_us);
        return;
    }

    int64_t elapsed_us = now_us - state->last_update_us;
    if (elapsed_us < 0) elapsed_us = 0;
    if (elapsed_us > 100000) elapsed_us = 100000;
    state->last_update_us = now_us;

    /*
     * Release keeps the current radial scaling and lets the angular offset
     * decay continuously while the nominal steering model returns to center.
     * This prevents both an outward radius jump and an angle snap on key-up.
     */
    if (!target_active) {
        state->drift_goal_deg = 0.0f;
        state->move_offset_deg = 0.0f;
        state->next_drift_goal_us = 0;
        state->next_radius_goal_us = 0;
        state->turn_pull_in_percent = 0.0f;
        state->angle_deg += (0.0f - state->angle_deg) *
                            elapsed_response(elapsed_us, 42.0f);

        if (*x == 0 && *y == 0) {
            reset_motion(state, now_us);
            return;
        }

        float release_x = (float)*x;
        float release_y = (float)*y;
        if (state->radial_initialized) {
            const float scale = state->radius_percent / 100.0f;
            release_x *= scale;
            release_y *= scale;
        }

        float rotated_x = release_x;
        float rotated_y = release_y;
        rotate_vector(state->angle_deg, release_x, release_y, &rotated_x, &rotated_y);
        *x = clamp_round(rotated_x, max_magnitude);
        *y = clamp_round(rotated_y, max_magnitude);
        return;
    }

    float radius_min = 100.0f;
    float radius_max = 100.0f;
    radius_limits(config, walk, &radius_min, &radius_max);

    if (target_changed || became_enabled) {
        const float max_opening = (float)config->opening_variation_x100 / 100.0f;
        const float sign = random01(state) < 0.5f ? -1.0f : 1.0f;
        state->move_offset_deg = sign * max_opening * (0.35f + 0.65f * random01(state));
        state->move_at_us = now_us;
        state->next_drift_goal_us = 0;
    }

    if (target_changed || walk_changed || became_enabled) {
        /*
         * Measured model:
         * - normal movement heads to the configured outer radius (100% by default);
         * - walk uses a stable, user-configurable baseline instead of sampling a
         *   fresh wide radius on every direction change.
         */
        const float target_radius =
            walk ? clampf_local((float)config->walk_baseline_percent,
                                radius_min, radius_max)
                 : radius_max;
        state->move_radius_percent = target_radius;
        if (!state->radial_initialized || !was_active || became_enabled) {
            state->radius_percent = target_radius;
        }
        state->radial_initialized = true;
        state->radius_goal_offset_percent = 0.0f;
        state->next_radius_goal_us = 0;
    }

    if (config->held_drift_x100 > 0) {
        if (state->next_drift_goal_us == 0 || now_us >= state->next_drift_goal_us) {
            const float max_drift = (float)config->held_drift_x100 / 100.0f;
            state->drift_goal_deg = (random01(state) * 2.0f - 1.0f) * max_drift;
            state->next_drift_goal_us =
                now_us + (int64_t)config->variation_pace_ms * 1000;
        }
    } else {
        state->drift_goal_deg = 0.0f;
        state->next_drift_goal_us = 0;
    }

    if (walk && config->held_radius_drift_x100 > 0) {
        if (state->next_radius_goal_us == 0 || now_us >= state->next_radius_goal_us) {
            const float max_radius_drift =
                (float)config->held_radius_drift_x100 / 100.0f;
            state->radius_goal_offset_percent =
                (random01(state) * 2.0f - 1.0f) * max_radius_drift;
            state->next_radius_goal_us =
                now_us + (int64_t)config->radius_variation_pace_ms * 1000;
        }
    } else {
        /* Full-run captures stayed pinned at the outer radius; held radial
         * drift is therefore walk-only in the measured model. */
        state->radius_goal_offset_percent = 0.0f;
        state->next_radius_goal_us = 0;
    }

    int64_t age_us = now_us - state->move_at_us;
    if (age_us < 0) age_us = 0;
    const float age_ms = (float)age_us / 1000.0f;
    const float settle = config->settle_ms < 100 ? 100.0f : (float)config->settle_ms;

    /*
     * The sampled opening deviation is largest at the start and decays toward
     * zero. settle_ms is approximately the time to reach five percent of the
     * opening deviation (exp(-3) ~= 0.05). The 42 ms response filter below
     * keeps the actual stick path continuous rather than teleporting to it.
     */
    const float opening =
        state->move_offset_deg * expf(-3.0f * age_ms / settle);
    const float desired_angle = opening + state->drift_goal_deg;
    state->angle_deg += (desired_angle - state->angle_deg) *
                        elapsed_response(elapsed_us, 42.0f);

    const float desired_radius =
        clampf_local(state->move_radius_percent + state->radius_goal_offset_percent,
                     radius_min, radius_max);
    state->radius_percent +=
        (desired_radius - state->radius_percent) *
        elapsed_response(elapsed_us, 160.0f);
    state->radius_percent = clampf_local(state->radius_percent, radius_min, radius_max);

    if (*x == 0 && *y == 0) return;

    state->turn_pull_in_percent =
        turn_pull_in(config, target_x, target_y, *x, *y);
    const float effective_radius =
        state->radius_percent * (1.0f - state->turn_pull_in_percent / 100.0f);
    const float radial_scale = effective_radius / 100.0f;
    const float scaled_x = (float)*x * radial_scale;
    const float scaled_y = (float)*y * radial_scale;

    float rotated_x = scaled_x;
    float rotated_y = scaled_y;
    rotate_vector(state->angle_deg, scaled_x, scaled_y, &rotated_x, &rotated_y);

    if (target_x > 0 && rotated_x < 0.0f) rotated_x = 0.0f;
    if (target_x < 0 && rotated_x > 0.0f) rotated_x = 0.0f;
    if (target_y > 0 && rotated_y < 0.0f) rotated_y = 0.0f;
    if (target_y < 0 && rotated_y > 0.0f) rotated_y = 0.0f;

    *x = clamp_round(rotated_x, max_magnitude);
    *y = clamp_round(rotated_y, max_magnitude);
}
