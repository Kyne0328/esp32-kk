#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "../firmware/main/input_curve.h"
#include "../firmware/main/input_spring.h"
#include "../firmware/main/input_variation.h"

#define AXIS_MAX 32767

static input_stick_variation_config_t variation_config(void)
{
    return (input_stick_variation_config_t){
        .opening_variation_x100 = 0,
        .settle_ms = 200,
        .held_drift_x100 = 0,
        .variation_pace_ms = 750,
        .normal_min_percent = 100,
        .normal_max_percent = 100,
        .walk_min_percent = 20,
        .walk_max_percent = 80,
        .walk_baseline_percent = 45,
        .held_radius_drift_x100 = 0,
        .radius_variation_pace_ms = 650,
        .turn_pull_in_percent = 0,
    };
}

static float magnitude(int16_t x, int16_t y)
{
    return hypotf((float)x, (float)y) / AXIS_MAX;
}

static void step(input_spring_stick_t *spring,
                 input_stick_variation_t *variation,
                 const input_stick_variation_config_t *cfg,
                 int16_t tx, int16_t ty, int64_t now_us,
                 int16_t *x, int16_t *y)
{
    input_spring_stick_step(spring, tx, ty, now_us, AXIS_MAX,
                            540, 90, 1200, x, y);
    input_stick_variation_apply(variation, true, false, tx, ty, cfg,
                                now_us, AXIS_MAX, x, y);
}

static void test_center_to_run_is_stateful_and_fast(void)
{
    input_spring_stick_t spring = {0};
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = variation_config();
    input_spring_stick_init(&spring, 0, 0, 0, AXIS_MAX);
    input_stick_variation_init(&variation, 1, 0);

    int16_t tx = 0, ty = 0, x = 0, y = 0;
    input_wasd_target(false, false, true, false, AXIS_MAX, 100, &tx, &ty);

    float previous = 0.0f;
    int reached_90_at = 0;
    for (int i = 1; i <= 130; ++i) {
        step(&spring, &variation, &cfg, tx, ty, (int64_t)i * 1000, &x, &y);
        const float r = magnitude(x, y);
        assert(x == 0);
        assert(y <= 0);
        assert(r + 0.0002f >= previous);
        if (!reached_90_at && r >= 0.90f) reached_90_at = i;
        previous = r;
    }

    assert(reached_90_at >= 70 && reached_90_at <= 110);
    assert(magnitude(x, y) > 0.999f);
}

static void test_turn_stays_near_outer_radius(void)
{
    input_spring_stick_t spring = {0};
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = variation_config();
    input_spring_stick_init(&spring, 0, -AXIS_MAX, 0, AXIS_MAX);
    input_stick_variation_init(&variation, 2, 0);

    int16_t tx = 0, ty = 0, x = 0, y = -AXIS_MAX;
    input_wasd_target(false, true, true, false, AXIS_MAX, 100, &tx, &ty);

    float min_radius = 2.0f;
    for (int i = 1; i <= 180; ++i) {
        step(&spring, &variation, &cfg, tx, ty, (int64_t)i * 1000, &x, &y);
        const float r = magnitude(x, y);
        if (r < min_radius) min_radius = r;
        assert(x >= 0);
        assert(y <= 0);
    }
    assert(min_radius > 0.97f);
    assert(x > 22000 && y < -22000);
}

static void test_reversal_crosses_center(void)
{
    input_spring_stick_t spring = {0};
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = variation_config();
    input_spring_stick_init(&spring, 0, -AXIS_MAX, 0, AXIS_MAX);
    input_stick_variation_init(&variation, 3, 0);

    int16_t tx = 0, ty = 0, x = 0, y = -AXIS_MAX;
    input_wasd_target(false, false, false, true, AXIS_MAX, 100, &tx, &ty);

    int saw_center = 0;
    for (int i = 1; i <= 350; ++i) {
        step(&spring, &variation, &cfg, tx, ty, (int64_t)i * 1000, &x, &y);
        assert(x == 0);
        if (x == 0 && y == 0) saw_center = 1;
    }
    assert(saw_center);
    assert(y > 32000);
}

static void test_held_state_is_stable_without_timer_drift(void)
{
    input_spring_stick_t spring = {0};
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = variation_config();
    input_spring_stick_init(&spring, 0, -AXIS_MAX, 0, AXIS_MAX);
    input_stick_variation_init(&variation, 4, 0);

    int16_t x = 0, y = 0;
    for (int i = 1; i <= 1000; ++i) {
        step(&spring, &variation, &cfg, 0, -AXIS_MAX,
             (int64_t)i * 1000, &x, &y);
        assert(x == 0);
        assert(y == -AXIS_MAX);
    }
}

static void test_release_returns_exact_zero(void)
{
    input_spring_stick_t spring = {0};
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = variation_config();
    input_spring_stick_init(&spring, 0, -AXIS_MAX, 0, AXIS_MAX);
    input_stick_variation_init(&variation, 5, 0);

    int16_t x = 0, y = -AXIS_MAX;
    float previous = 1.0f;
    for (int i = 1; i <= 250; ++i) {
        step(&spring, &variation, &cfg, 0, 0, (int64_t)i * 1000, &x, &y);
        const float r = magnitude(x, y);
        assert(r <= previous + 0.0002f);
        previous = r;
    }
    assert(x == 0 && y == 0);
}

int main(void)
{
    test_center_to_run_is_stateful_and_fast();
    test_turn_stays_near_outer_radius();
    test_reversal_crosses_center();
    test_held_state_is_stable_without_timer_drift();
    test_release_returns_exact_zero();
    puts("stateful WASD pipeline tests passed");
    return 0;
}
