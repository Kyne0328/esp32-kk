#include "input_right_stick.h"

#include <math.h>
#include <stddef.h>

static float bound(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void clamp_vector(float *x, float *y, float limit)
{
    const float mag = sqrtf((*x) * (*x) + (*y) * (*y));
    if (mag <= limit || mag <= 0.000001f) {
        return;
    }
    const float scale = limit / mag;
    *x *= scale;
    *y *= scale;
}

static int16_t axis_from_normalized(float value, int16_t max_axis)
{
    const float scaled = bound(value, -1.0f, 1.0f) * max_axis;
    return (int16_t)lroundf(scaled);
}

void input_right_stick_init(input_right_stick_t *state, int16_t x, int16_t y,
                            int64_t now_us, int16_t max_axis)
{
    if (!state || max_axis <= 0) return;
    *state = (input_right_stick_t){
        .x = bound((float)x / max_axis, -1.0f, 1.0f),
        .y = bound((float)y / max_axis, -1.0f, 1.0f),
        .last_us = now_us,
        .initialized = true,
    };
    clamp_vector(&state->x, &state->y, 1.0f);
}

void input_right_stick_step(input_right_stick_t *state,
                            int16_t target_x, int16_t target_y,
                            int64_t now_us, int16_t max_axis,
                            uint16_t max_speed_x100,
                            uint16_t max_accel_x100,
                            uint16_t recenter_speed_x100,
                            uint16_t recenter_accel_x100,
                            int16_t *out_x, int16_t *out_y)
{
    if (!state || !out_x || !out_y || max_axis <= 0) return;
    if (!state->initialized) input_right_stick_init(state, 0, 0, now_us, max_axis);

    const int64_t elapsed = now_us - state->last_us;
    state->last_us = now_us;
    const float dt = bound((float)elapsed * 0.000001f, 0.0f, 0.030f);

    float tx = bound((float)target_x / max_axis, -1.0f, 1.0f);
    float ty = bound((float)target_y / max_axis, -1.0f, 1.0f);
    clamp_vector(&tx, &ty, 1.0f);

    const float target_mag = sqrtf(tx * tx + ty * ty);
    const bool recentering = target_mag < 0.0005f;
    const float speed_limit =
        bound((float)(recentering ? recenter_speed_x100 : max_speed_x100) / 100.0f,
              1.0f, 40.0f);
    const float accel_limit =
        bound((float)(recentering ? recenter_accel_x100 : max_accel_x100) / 100.0f,
              10.0f, 600.0f);

    const float ex = tx - state->x;
    const float ey = ty - state->y;
    const float distance = sqrtf(ex * ex + ey * ey);

    float desired_vx = 0.0f;
    float desired_vy = 0.0f;
    if (distance > 0.000001f) {
        /* Choose a speed that can still brake to the target under the configured
         * acceleration bound. This gives smooth deceleration without a fixed
         * easing duration or a precomputed trajectory. */
        const float stop_speed = sqrtf(2.0f * accel_limit * distance);
        const float speed = bound(stop_speed, 0.0f, speed_limit);
        desired_vx = ex / distance * speed;
        desired_vy = ey / distance * speed;
    }

    float dvx = desired_vx - state->vx;
    float dvy = desired_vy - state->vy;
    clamp_vector(&dvx, &dvy, accel_limit * dt);
    state->vx += dvx;
    state->vy += dvy;
    clamp_vector(&state->vx, &state->vy, speed_limit);

    const float old_ex = ex;
    const float old_ey = ey;
    state->x += state->vx * dt;
    state->y += state->vy * dt;

    const float new_ex = tx - state->x;
    const float new_ey = ty - state->y;
    if (old_ex * new_ex + old_ey * new_ey <= 0.0f &&
        distance > 0.000001f) {
        state->x = tx;
        state->y = ty;
        state->vx = 0.0f;
        state->vy = 0.0f;
    }

    const float radius = sqrtf(state->x * state->x + state->y * state->y);
    if (radius > 1.0f) {
        const float nx = state->x / radius;
        const float ny = state->y / radius;
        state->x = nx;
        state->y = ny;

        /* Remove only outward velocity at the boundary so tangential motion can
         * continue smoothly around the stick circle. */
        const float radial_v = state->vx * nx + state->vy * ny;
        if (radial_v > 0.0f) {
            state->vx -= radial_v * nx;
            state->vy -= radial_v * ny;
        }
    }

    if (recentering &&
        sqrtf(state->x * state->x + state->y * state->y) < 0.0005f &&
        sqrtf(state->vx * state->vx + state->vy * state->vy) < 0.02f) {
        state->x = 0.0f;
        state->y = 0.0f;
        state->vx = 0.0f;
        state->vy = 0.0f;
    }

    *out_x = axis_from_normalized(state->x, max_axis);
    *out_y = axis_from_normalized(state->y, max_axis);
}
