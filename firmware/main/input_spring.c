#include "input_spring.h"

#include <math.h>
#include <stddef.h>

#define SPRING_PI 3.14159265358979323846f

static float bound(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float approach(float current, float target, float max_delta)
{
    const float delta = target - current;
    if (delta > max_delta) return current + max_delta;
    if (delta < -max_delta) return current - max_delta;
    return target;
}

static float angle_difference(float goal, float current)
{
    float error = goal - current;
    while (error > SPRING_PI) error -= 2.0f * SPRING_PI;
    while (error < -SPRING_PI) error += 2.0f * SPRING_PI;
    return error;
}

static float stopping_speed(float distance, float acceleration, float speed_limit)
{
    if (distance <= 0.0f || acceleration <= 0.0f || speed_limit <= 0.0f) {
        return 0.0f;
    }
    return bound(sqrtf(2.0f * acceleration * distance), 0.0f, speed_limit);
}

void input_spring_stick_init(input_spring_stick_t *s, int16_t x, int16_t y,
                             int64_t now_us, int16_t max_axis)
{
    if (!s || max_axis <= 0) return;
    const float xx = (float)x / max_axis;
    const float yy = (float)y / max_axis;
    *s = (input_spring_stick_t){
        .heading_rad = (x || y) ? atan2f(yy, xx) : 0.0f,
        .radius = bound(sqrtf(xx * xx + yy * yy), 0.0f, 1.0f),
        .last_us = now_us,
        .initialized = true,
    };
}

void input_spring_stick_step(input_spring_stick_t *s, int16_t target_x,
                             int16_t target_y, int64_t now_us, int16_t max_axis,
                             uint16_t rotation_dps, uint16_t response_ms,
                             uint16_t radial_speed_x100,
                             int16_t *out_x, int16_t *out_y)
{
    if (!s || !out_x || !out_y || max_axis <= 0) return;
    if (!s->initialized) input_spring_stick_init(s, 0, 0, now_us, max_axis);

    const int64_t elapsed = now_us - s->last_us;
    s->last_us = now_us;
    const float dt = bound((float)elapsed * 0.000001f, 0.0f, 0.030f);

    const float x = (float)target_x / max_axis;
    const float y = (float)target_y / max_axis;
    const float desired_radius = bound(sqrtf(x * x + y * y), 0.0f, 1.0f);
    const float target_heading = desired_radius > 0.0001f
                                     ? atan2f(y, x) : s->heading_rad;

    /* From true center, heading has no physical history. Start on the requested
     * heading and let the radial dynamics provide the center->edge motion. */
    if (s->radius < 0.001f && desired_radius > 0.001f && !s->reversing) {
        s->heading_rad = target_heading;
        s->angular_speed_rad_s = 0.0f;
    }

    const float err = angle_difference(target_heading, s->heading_rad);

    /* An approximately opposite target is a reversal, not an instruction to
     * orbit around the outside edge. Decelerate radially to true center first. */
    if (!s->reversing && desired_radius > 0.001f && s->radius > 0.015f &&
        fabsf(err) > 2.45f) {
        s->reversing = true;
    }
    if (s->reversing && fabsf(err) < 0.80f) {
        s->reversing = false;
    }

    float radius_goal = desired_radius;
    if (s->reversing) {
        radius_goal = 0.0f;
        if (s->radius < 0.006f && fabsf(s->radial_speed_s) < 0.20f) {
            s->radius = 0.0f;
            s->radial_speed_s = 0.0f;
            s->heading_rad = target_heading;
            s->angular_speed_rad_s = 0.0f;
            s->reversing = false;
            *out_x = 0;
            *out_y = 0;
            return;
        }
    }

    const float response = bound((float)response_ms * 0.001f, 0.015f, 0.240f);
    const float angular_limit = bound((float)rotation_dps, 90.0f, 1440.0f)
                                * (SPRING_PI / 180.0f);
    const float radial_limit = bound((float)radial_speed_x100 / 100.0f, 1.0f, 12.0f);

    /*
     * Stateful bounded dynamics.
     *
     * response_ms controls how quickly speed itself is allowed to change.
     * A 3x factor makes the default 90 ms / 12x radial configuration reach a
     * full-scale press in roughly the measured ~110 ms range without following
     * an identical precomputed easing curve on every transition.
     */
    const float angular_accel = 3.0f * angular_limit / response;
    const float radial_accel = 3.0f * radial_limit / response;

    if (!s->reversing && desired_radius > 0.0001f) {
        const float error = angle_difference(target_heading, s->heading_rad);
        const float direction = error < 0.0f ? -1.0f : 1.0f;
        const float desired_speed =
            direction * stopping_speed(fabsf(error), angular_accel, angular_limit);
        s->angular_speed_rad_s = approach(s->angular_speed_rad_s, desired_speed,
                                          angular_accel * dt);

        const float step = s->angular_speed_rad_s * dt;
        if (fabsf(step) >= fabsf(error) ||
            (fabsf(error) > 0.00001f && (step > 0.0f) != (error > 0.0f))) {
            s->heading_rad = target_heading;
            s->angular_speed_rad_s = 0.0f;
        } else {
            s->heading_rad += step;
        }
    } else {
        s->angular_speed_rad_s = approach(s->angular_speed_rad_s, 0.0f,
                                          angular_accel * dt);
    }

    const float radial_error = radius_goal - s->radius;
    const float radial_direction = radial_error < 0.0f ? -1.0f : 1.0f;
    const float desired_radial_speed =
        radial_direction * stopping_speed(fabsf(radial_error), radial_accel, radial_limit);
    s->radial_speed_s = approach(s->radial_speed_s, desired_radial_speed,
                                 radial_accel * dt);

    const float radial_step = s->radial_speed_s * dt;
    if (fabsf(radial_step) >= fabsf(radial_error) ||
        (fabsf(radial_error) > 0.00001f &&
         (radial_step > 0.0f) != (radial_error > 0.0f))) {
        s->radius = radius_goal;
        s->radial_speed_s = 0.0f;
    } else {
        s->radius = bound(s->radius + radial_step, 0.0f, 1.0f);
    }

    if (desired_radius < 0.0001f && s->radius < 0.001f &&
        fabsf(s->radial_speed_s) < 0.05f) {
        s->radius = 0.0f;
        s->radial_speed_s = 0.0f;
    }

    float outxf = cosf(s->heading_rad) * s->radius * max_axis;
    float outyf = sinf(s->heading_rad) * s->radius * max_axis;
    if (s->radius == 0.0f) outxf = outyf = 0.0f;
    *out_x = (int16_t)lroundf(bound(outxf, -max_axis, max_axis));
    *out_y = (int16_t)lroundf(bound(outyf, -max_axis, max_axis));
}
