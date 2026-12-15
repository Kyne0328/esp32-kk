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
    test_smoothstep_transition();
    test_mid_transition_retarget();
    test_radial_shape();
    puts("input_curve tests passed");
    return 0;
}
