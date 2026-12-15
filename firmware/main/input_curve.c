#include "input_curve.h"

#include <stddef.h>

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint32_t isqrt_u32(uint32_t n)
{
    uint32_t x = n;
    uint32_t y = (x + 1u) / 2u;
    if (n == 0) {
        return 0;
    }
    while (y < x) {
        x = y;
        y = (x + n / x) / 2u;
    }
    return x;
}

void input_transition_init(input_transition_t *t, int16_t value)
{
    if (!t) {
        return;
    }
    t->start = value;
    t->target = value;
    t->current = value;
    t->start_us = 0;
    t->duration_ms = 0;
    t->active = false;
}

int16_t input_transition_step(input_transition_t *t, int64_t now_us)
{
    if (!t || !t->active) {
        return t ? t->current : 0;
    }

    const int64_t duration_us = (int64_t)t->duration_ms * 1000;
    const int64_t elapsed = now_us - t->start_us;
    if (duration_us <= 0 || elapsed >= duration_us) {
        t->current = t->target;
        t->active = false;
        return t->current;
    }
    if (elapsed <= 0) {
        return t->current;
    }

    int64_t q = elapsed * INPUT_CURVE_Q15_ONE / duration_us;
    if (q < 0) q = 0;
    if (q > INPUT_CURVE_Q15_ONE) q = INPUT_CURVE_Q15_ONE;

    /* smoothstep(t) = 3t^2 - 2t^3, all in Q15 fixed point. */
    const int64_t q2 = q * q / INPUT_CURVE_Q15_ONE;
    const int64_t smooth = q2 * (3 * INPUT_CURVE_Q15_ONE - 2 * q) / INPUT_CURVE_Q15_ONE;
    const int32_t delta = (int32_t)t->target - (int32_t)t->start;
    t->current = (int16_t)((int32_t)t->start +
                           (int32_t)((delta * smooth) / INPUT_CURVE_Q15_ONE));
    return t->current;
}

void input_transition_set_target(input_transition_t *t, int16_t target, int64_t now_us,
                                 uint32_t duration_ms)
{
    if (!t) {
        return;
    }
    (void)input_transition_step(t, now_us);
    if (target == t->target && (t->active || t->current == target)) {
        return;
    }
    t->start = t->current;
    t->target = target;
    t->start_us = now_us;
    t->duration_ms = duration_ms;
    t->active = duration_ms > 0 && t->current != target;
    if (!t->active) {
        t->current = target;
    }
}

void input_shape_radial(int16_t *x, int16_t *y, int16_t max_magnitude,
                        uint8_t strength_percent)
{
    if (!x || !y || max_magnitude <= 0) {
        return;
    }
    if (strength_percent > 100) {
        strength_percent = 100;
    }

    int32_t vx = *x;
    int32_t vy = *y;
    uint32_t mag = isqrt_u32((uint32_t)((int64_t)vx * vx + (int64_t)vy * vy));
    if (mag == 0) {
        return;
    }

    if (mag > (uint32_t)max_magnitude) {
        vx = vx * max_magnitude / (int32_t)mag;
        vy = vy * max_magnitude / (int32_t)mag;
        mag = isqrt_u32((uint32_t)((int64_t)vx * vx + (int64_t)vy * vy));
        if (mag == 0) {
            *x = 0;
            *y = 0;
            return;
        }
    }

    const int32_t quadratic = (int32_t)((uint64_t)mag * mag / (uint32_t)max_magnitude);
    const int32_t shaped =
        ((int32_t)mag * (100 - strength_percent) + quadratic * strength_percent) / 100;

    vx = vx * shaped / (int32_t)mag;
    vy = vy * shaped / (int32_t)mag;
    *x = (int16_t)clamp_i32(vx, -max_magnitude, max_magnitude);
    *y = (int16_t)clamp_i32(vy, -max_magnitude, max_magnitude);
}

void input_wasd_target(bool left, bool right, bool up, bool down, int16_t max_magnitude,
                       uint8_t scale_percent, int16_t *out_x, int16_t *out_y)
{
    if (!out_x || !out_y || max_magnitude <= 0) {
        return;
    }
    if (scale_percent > 100) {
        scale_percent = 100;
    }

    const int xdir = (right ? 1 : 0) - (left ? 1 : 0);
    const int ydir = (down ? 1 : 0) - (up ? 1 : 0);
    int32_t magnitude = (int32_t)max_magnitude * scale_percent / 100;

    if (xdir && ydir) {
        /* 181/256 ~= 1/sqrt(2), avoiding floating point in the 1 kHz path. */
        magnitude = (magnitude * 181 + 128) / 256;
    }

    *out_x = (int16_t)(xdir * magnitude);
    *out_y = (int16_t)(ydir * magnitude);
}
