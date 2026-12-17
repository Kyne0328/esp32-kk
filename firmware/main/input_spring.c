#include "input_spring.h"

#include <math.h>
#include <stddef.h>

#define SPRING_PI 3.14159265358979323846f

static float bound(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float angle_difference(float goal, float current)
{
    float error = goal - current;
    while (error > SPRING_PI) error -= 2.0f * SPRING_PI;
    while (error < -SPRING_PI) error += 2.0f * SPRING_PI;
    return error;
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
    /* When moving from center, begin directly on the requested heading.
     * Otherwise a fresh W press would briefly point right from the
     * uninitialized resting angle before it reaches forward. */
    if (s->radius < 0.001f && desired_radius > 0.001f && !s->reversing) {
        s->heading_rad = target_heading;
        s->angular_speed_rad_s = 0.0f;
    }
    const float err = angle_difference(target_heading, s->heading_rad);

    /* Opposite cardinal input takes the route through center, not an
     * unpredictable clockwise or counterclockwise orbit. */
    if (!s->reversing && desired_radius > 0.001f && s->radius > 0.015f &&
        fabsf(err) > 2.45f) {
        s->reversing = true;
    }
    if (s->reversing && fabsf(err) < 0.80f) {
        /* The player returned to the original direction before reversing. */
        s->reversing = false;
    }
    float radius_goal = desired_radius;
    if (s->reversing) {
        radius_goal = 0.0f;
        if (s->radius < 0.012f) {
            s->radius = 0.0f;
            s->radial_speed_s = 0.0f;
            s->heading_rad = target_heading;
            s->angular_speed_rad_s = 0.0f;
            s->reversing = false;
            /* Deliberately emit the true center before moving the other way. */
            *out_x = 0;
            *out_y = 0;
            return;
        }
    }

    const float response = bound((float)response_ms * .001f, .015f, .240f);
    const float angular_limit = bound((float)rotation_dps, 90.0f, 1440.0f)
                                * (SPRING_PI / 180.0f);
    const float radial_limit = bound((float)radial_speed_x100 / 100.0f, 1.0f, 12.0f);

    if (!s->reversing && desired_radius > 0.0001f) {
        const float error = angle_difference(target_heading, s->heading_rad);
        const float requested_rate = bound(error * 4.0f / response,
                                           -angular_limit, angular_limit);
        const float gain = bound(dt / response, 0.0f, 1.0f);
        s->angular_speed_rad_s += (requested_rate - s->angular_speed_rad_s) * gain;
        const float step = s->angular_speed_rad_s * dt;
        if (fabsf(step) >= fabsf(error) || (step > 0) != (error > 0)) {
            s->heading_rad = target_heading;
            s->angular_speed_rad_s = 0.0f;
        } else {
            s->heading_rad += step;
        }
    } else {
        s->angular_speed_rad_s = 0.0f;
    }

    const float requested_radial_speed = bound((radius_goal - s->radius) * 12.0f,
                                               -radial_limit, radial_limit);
    const float radial_gain = bound(dt / (response * 0.55f), 0.0f, 1.0f);
    s->radial_speed_s += (requested_radial_speed - s->radial_speed_s) * radial_gain;
    const float radial_step = s->radial_speed_s * dt;
    if (fabsf(radial_step) >= fabsf(radius_goal - s->radius) ||
        (radial_step > 0) != (radius_goal > s->radius)) {
        s->radius = radius_goal;
        s->radial_speed_s = 0.0f;
    } else {
        s->radius = bound(s->radius + radial_step, 0.0f, 1.0f);
    }
    if (desired_radius < 0.0001f && s->radius < 0.001f) {
        s->radius = 0.0f;
        s->radial_speed_s = 0.0f;
    }

    /* Source-only direction: physical dynamics never create a sustained
     * opposite direction and always return to the exact center. */
    float outxf = cosf(s->heading_rad) * s->radius * max_axis;
    float outyf = sinf(s->heading_rad) * s->radius * max_axis;
    if (s->radius == 0) outxf = outyf = 0.0f;
    *out_x = (int16_t)lroundf(bound(outxf, -max_axis, max_axis));
    *out_y = (int16_t)lroundf(bound(outyf, -max_axis, max_axis));
}
