#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../firmware/main/input_curve.h"

static int abs_i(int v) { return v < 0 ? -v : v; }

static void test_wasd_targets(void)
{
    int16_t x = 0, y = 0;
    input_wasd_target(false, false, true, false, 127, 100, &x, &y);
    assert(x == 0 && y == -127);

    input_wasd_target(false, true, true, false, 127, 100, &x, &y);
    assert(x >= 89 && x <= 90);
    assert(y <= -89 && y >= -90);

    input_wasd_target(true, true, true, false, 127, 100, &x, &y);
    assert(x == 0 && y == -127);

    input_wasd_target(false, false, true, false, 127, 45, &x, &y);
    assert(y == -57);
}

static void test_elapsed_time_mouse_filter(void)
{
    int32_t ema = 0;
    assert(input_mouse_ema_step(&ema, 1, 1000, 1000, 0) ==
           INPUT_MOUSE_EMA_Q12_ONE);
    /* Two counts received over 2ms represent the same nominal velocity. */
    assert(input_mouse_ema_step(&ema, 2, 2000, 1000, 0) ==
           INPUT_MOUSE_EMA_Q12_ONE);
    ema = 0;
    input_mouse_ema_step(&ema, 50, 1000, 1000, 50);
    const int32_t after_one_ms = ema;
    assert(after_one_ms > 0 && after_one_ms < 2 * INPUT_MOUSE_EMA_Q12_ONE);
    input_mouse_ema_step(&ema, 100, 2000, 1000, 50);
    assert(ema > after_one_ms);
    input_mouse_ema_step(&ema, 0, 250000, 1000, 50);
    assert(ema == 0);
}

static void test_high_resolution_wasd(void)
{
    int16_t x = 0, y = 0;
    input_wasd_target(false, true, false, false, 32767, 100, &x, &y);
    assert(x == 32767 && y == 0);
    input_wasd_target(false, true, true, false, 32767, 100, &x, &y);
    assert(x >= 23160 && x <= 23180);
    assert(y == -x);

    input_vector_transition_t t;
    input_vector_transition_init(&t, 0, -32767);
    input_vector_transition_set_target(&t, 23168, -23168, 0, 20);
    input_vector_transition_step(&t, 10000, &x, &y);
    assert(x > 11000 && x < 15000);
    assert(y < -29000 && y > -32000);
    input_vector_transition_step(&t, 20000, &x, &y);
    assert(x == 23168 && y == -23168);
}

static void test_smoothstep_transition(void)
{
    input_transition_t t;
    input_transition_init(&t, 0);
    input_transition_set_target(&t, 127, 1000000, 20);

    assert(input_transition_step(&t, 1000000) == 0);
    const int mid = input_transition_step(&t, 1010000);
    assert(mid >= 62 && mid <= 64);
    assert(input_transition_step(&t, 1020000) == 127);
    assert(!t.active);

    input_transition_set_target(&t, 0, 1020000, 10);
    assert(input_transition_step(&t, 1025000) >= 62);
    assert(input_transition_step(&t, 1030000) == 0);
}

static void test_mid_transition_retarget(void)
{
    input_transition_t t;
    input_transition_init(&t, -127);
    input_transition_set_target(&t, 127, 0, 20);
    const int16_t centerish = input_transition_step(&t, 10000);
    assert(abs_i(centerish) <= 2);

    input_transition_set_target(&t, -50, 10000, 20);
    assert(t.start == centerish);
    assert(input_transition_step(&t, 30000) == -50);
}

static void test_wasd_rotation_arc(void)
{
    input_vector_transition_t t;
    int16_t x, y;
    input_vector_transition_init(&t, 0, 0);

    /* From center to W: magnitude ramps up without choosing a false heading. */
    input_vector_transition_set_target(&t, 0, -127, 0, 20);
    input_vector_transition_step(&t, 10000, &x, &y);
    assert(x == 0 && y <= -62 && y >= -64);
    input_vector_transition_step(&t, 20000, &x, &y);
    assert(x == 0 && y == -127);

    /* Adding D rotates from north to northeast around the stick rim. */
    input_vector_transition_set_target(&t, 90, -90, 20000, 20);
    input_vector_transition_step(&t, 30000, &x, &y);
    assert(x >= 45 && x <= 54);
    assert(y <= -114 && y >= -121);
    assert(x * x + y * y >= 124 * 124);
    input_vector_transition_step(&t, 40000, &x, &y);
    assert(x == 90 && y == -90);

    /* Releasing W then rotates from northeast to right. */
    input_vector_transition_set_target(&t, 127, 0, 40000, 20);
    input_vector_transition_step(&t, 50000, &x, &y);
    assert(x >= 114 && y <= -45 && y >= -54);
    input_vector_transition_step(&t, 60000, &x, &y);
    assert(x == 127 && y == 0);
}

static void test_wasd_reversal_and_retarget(void)
{
    input_vector_transition_t t;
    int16_t x, y;
    input_vector_transition_init(&t, 0, -127);

    /* Exactly opposite input has no implied clockwise/counterclockwise direction. */
    input_vector_transition_set_target(&t, 0, 127, 0, 20);
    input_vector_transition_step(&t, 10000, &x, &y);
    assert(x == 0 && abs_i(y) <= 1);

    /* Retargeting starts at the current position, with no discontinuity. */
    input_vector_transition_set_target(&t, 90, -90, 10000, 20);
    input_vector_transition_step(&t, 10000, &x, &y);
    assert(x == 0 && abs_i(y) <= 1);
    input_vector_transition_step(&t, 30000, &x, &y);
    assert(x == 90 && y == -90);
    input_vector_transition_set_target(&t, 0, 0, 30000, 10);
    input_vector_transition_step(&t, 40000, &x, &y);
    assert(x == 0 && y == 0);
}

static void test_radial_shape(void)
{
    int16_t x = 127, y = 127;
    input_shape_radial(&x, &y, 127, 0);
    assert(x >= 88 && x <= 90);
    assert(y >= 88 && y <= 90);

    x = 64;
    y = 0;
    input_shape_radial(&x, &y, 127, 100);
    assert(x >= 31 && x <= 33);
    assert(y == 0);

    /* Saturation is radial: a 10:1 input stays close to 10:1 rather than being
     * bent toward a 45-degree diagonal by per-axis clipping. */
    x = 300;
    y = 30;
    input_shape_radial(&x, &y, 127, 0);
    assert(x >= 125 && x <= 127);
    assert(y >= 11 && y <= 13);
}

int main(void)
{
    test_wasd_targets();
    test_high_resolution_wasd();
    test_elapsed_time_mouse_filter();
    test_smoothstep_transition();
    test_mid_transition_retarget();
    test_wasd_rotation_arc();
    test_wasd_reversal_and_retarget();
    test_radial_shape();
    puts("input_curve tests passed");
    return 0;
}
