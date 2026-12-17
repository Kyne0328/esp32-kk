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

int32_t input_mouse_ema_step(int32_t *current_q, int32_t delta,
                              uint32_t elapsed_us, uint32_t nominal_us,
                              uint16_t smoothing_ms)
{
    if (!current_q) return 0;
    if (elapsed_us < 250u) elapsed_us = 250u;
    if (elapsed_us > 250000u) elapsed_us = 250000u;
    if (!nominal_us) nominal_us = 1000u;

    /* Cap implausible input bursts before multiplying through the fixed-point
     * pipeline. The remaining representable range still exceeds full stick deflection. */
    const int64_t max_target = (int64_t)65536 * INPUT_MOUSE_EMA_Q12_ONE;
    int64_t target = ((int64_t)delta * INPUT_MOUSE_EMA_Q12_ONE *
                      nominal_us) / elapsed_us;
    if (target > max_target) target = max_target;
    if (target < -max_target) target = -max_target;

    if (smoothing_ms == 0) {
        *current_q = (int32_t)target;
    } else {
        int64_t alpha = (int64_t)elapsed_us * INPUT_CURVE_Q15_ONE /
                        ((int64_t)smoothing_ms * 1000);
        if (alpha > INPUT_CURVE_Q15_ONE) alpha = INPUT_CURVE_Q15_ONE;
        const int64_t difference = target - *current_q;
        *current_q += (int32_t)(difference * alpha / INPUT_CURVE_Q15_ONE);
        if (delta == 0 && *current_q > -INPUT_MOUSE_EMA_Q12_ONE &&
            *current_q < INPUT_MOUSE_EMA_Q12_ONE) {
            *current_q = 0;
        }
    }
    return *current_q;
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

static int32_t lerp_q15(int32_t start, int32_t target, int64_t progress)
{
    return start + (int32_t)(((int64_t)(target - start) * progress) /
                             INPUT_CURVE_Q15_ONE);
}

/* Reuse the same ease-in/out timing as the existing scalar transitions. */
static int64_t smooth_progress_q15(int64_t elapsed_us, uint32_t duration_ms, uint8_t ease)
{
    const int64_t duration_us = (int64_t)duration_ms * 1000;
    if (duration_us <= 0 || elapsed_us >= duration_us) {
        return INPUT_CURVE_Q15_ONE;
    }
    if (elapsed_us <= 0) {
        return 0;
    }
    const int64_t q = elapsed_us * INPUT_CURVE_Q15_ONE / duration_us;
    const int64_t q2 = q * q / INPUT_CURVE_Q15_ONE;
    const int64_t smoothed = q2 * (3 * INPUT_CURVE_Q15_ONE - 2 * q) /
                              INPUT_CURVE_Q15_ONE;
    if (ease > 100) ease = 100;
    return (smoothed * ease + q * (100 - ease)) / 100;
}

void input_vector_transition_init(input_vector_transition_t *t, int16_t x, int16_t y)
{
    if (!t) return;
    *t = (input_vector_transition_t){
        .start_x = x, .start_y = y, .target_x = x, .target_y = y,
        .current_x = x, .current_y = y,
        .ease_percent = 100,
    };
}

void input_vector_transition_set_ease(input_vector_transition_t *t, uint8_t percent)
{
    if (!t) return;
    t->ease_percent = percent > 100 ? 100 : percent;
}

void input_vector_transition_step(input_vector_transition_t *t, int64_t now_us,
                                  int16_t *out_x, int16_t *out_y)
{
    if (!t || !out_x || !out_y) return;

    if (t->active) {
        const int64_t elapsed_us = now_us - t->start_us;
        if (elapsed_us >= (int64_t)t->duration_ms * 1000) {
            t->current_x = t->target_x;
            t->current_y = t->target_y;
            t->active = false;
        } else if (elapsed_us > 0) {
            const int64_t progress = smooth_progress_q15(elapsed_us, t->duration_ms, t->ease_percent);
            const int32_t from_mag = (int32_t)isqrt_u32(
                (uint32_t)((int32_t)t->start_x * t->start_x +
                           (int32_t)t->start_y * t->start_y));
            const int32_t to_mag = (int32_t)isqrt_u32(
                (uint32_t)((int32_t)t->target_x * t->target_x +
                           (int32_t)t->target_y * t->target_y));
            int32_t x = lerp_q15(t->start_x, t->target_x, progress);
            int32_t y = lerp_q15(t->start_y, t->target_y, progress);
            const int32_t cross = (int32_t)t->start_x * t->target_y -
                                  (int32_t)t->start_y * t->target_x;
            const int32_t dot = (int32_t)t->start_x * t->target_x +
                                (int32_t)t->start_y * t->target_y;

            /* Normalize the interpolated heading onto an interpolated radius.
             * This is a low-cost normalized lerp (nlerp) of the direction vectors.
             * It preserves near-constant stick deflection while the direction rotates.
             * For a 180-degree reversal, take the straight route through center.
             */
            if (from_mag > 0 && to_mag > 0 && (cross != 0 || dot >= 0)) {
                const int32_t mixed_mag = (int32_t)isqrt_u32((uint32_t)(x * x + y * y));
                if (mixed_mag > 0) {
                    const int32_t radius = lerp_q15(from_mag, to_mag, progress);
                    x = x * radius / mixed_mag;
                    y = y * radius / mixed_mag;
                }
            }
            t->current_x = (int16_t)x;
            t->current_y = (int16_t)y;
        }
    }
    *out_x = t->current_x;
    *out_y = t->current_y;
}

void input_vector_transition_set_target(input_vector_transition_t *t, int16_t x, int16_t y,
                                        int64_t now_us, uint32_t duration_ms)
{
    if (!t) return;
    int16_t current_x, current_y;
    input_vector_transition_step(t, now_us, &current_x, &current_y);
    if (x == t->target_x && y == t->target_y &&
        (t->active || (current_x == x && current_y == y))) {
        return;
    }

    t->start_x = current_x;
    t->start_y = current_y;
    t->target_x = x;
    t->target_y = y;
    t->start_us = now_us;
    t->duration_ms = duration_ms;
    t->active = duration_ms > 0 && (current_x != x || current_y != y);
    if (!t->active) {
        t->current_x = x;
        t->current_y = y;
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
