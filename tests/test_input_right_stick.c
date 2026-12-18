#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "../firmware/main/input_right_stick.h"

#define AXIS_MAX 32767

static float mag(int16_t x, int16_t y)
{
    return hypotf((float)x, (float)y) / AXIS_MAX;
}

static void test_tracking_is_bounded_and_continuous(void)
{
    input_right_stick_t state = {0};
    int16_t x = 0, y = 0;
    input_right_stick_init(&state, 0, 0, 0, AXIS_MAX);

    float previous = 0.0f;
    for (int i = 1; i <= 120; ++i) {
        input_right_stick_step(&state, AXIS_MAX, 0, (int64_t)i * 1000,
                               AXIS_MAX, 2000, 40000, 2400, 48000,
                               &x, &y);
        assert(y == 0);
        const float current = mag(x, y);
        assert(current + 0.0001f >= previous);
        assert(current <= 1.0001f);
        previous = current;
    }
    assert(x > 32000);
}

static void test_recenter_returns_exact_zero(void)
{
    input_right_stick_t state = {0};
    int16_t x = AXIS_MAX, y = 0;
    input_right_stick_init(&state, AXIS_MAX, 0, 0, AXIS_MAX);

    for (int i = 1; i <= 200; ++i) {
        input_right_stick_step(&state, 0, 0, (int64_t)i * 1000,
                               AXIS_MAX, 2000, 40000, 2400, 48000,
                               &x, &y);
        assert(y == 0);
    }
    assert(x == 0 && y == 0);
}

static void test_retarget_keeps_velocity_state(void)
{
    input_right_stick_t state = {0};
    int16_t x = 0, y = 0;
    input_right_stick_init(&state, 0, 0, 0, AXIS_MAX);

    for (int i = 1; i <= 25; ++i) {
        input_right_stick_step(&state, AXIS_MAX, 0, (int64_t)i * 1000,
                               AXIS_MAX, 2000, 40000, 2400, 48000,
                               &x, &y);
    }
    const int16_t before_x = x;
    const float before_vx = state.vx;
    assert(before_x > 0);
    assert(before_vx > 0.0f);

    input_right_stick_step(&state, 0, AXIS_MAX, 26000,
                           AXIS_MAX, 2000, 40000, 2400, 48000,
                           &x, &y);
    /* Retargeting does not teleport to the new axis or zero velocity. */
    assert(x > 0);
    assert(y >= 0);
    assert(state.vx > -20.0f);
}

static void test_unit_circle_is_never_exceeded(void)
{
    input_right_stick_t state = {0};
    int16_t x = 0, y = 0;
    input_right_stick_init(&state, 0, 0, 0, AXIS_MAX);

    for (int i = 1; i <= 300; ++i) {
        input_right_stick_step(&state, AXIS_MAX, AXIS_MAX, (int64_t)i * 1000,
                               AXIS_MAX, 2000, 40000, 2400, 48000,
                               &x, &y);
        assert(mag(x, y) <= 1.001f);
    }
}

int main(void)
{
    test_tracking_is_bounded_and_continuous();
    test_recenter_returns_exact_zero();
    test_retarget_keeps_velocity_state();
    test_unit_circle_is_never_exceeded();
    puts("right-stick dynamics tests passed");
    return 0;
}
