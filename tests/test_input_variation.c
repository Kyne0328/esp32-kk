#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "../firmware/main/input_variation.h"

#define AXIS_MAX 32767

static input_stick_variation_config_t base_config(void)
{
    return (input_stick_variation_config_t){
        .opening_variation_x100 = 650,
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

static float magnitude_percent(int16_t x, int16_t y)
{
    return hypotf((float)x, (float)y) * 100.0f / (float)AXIS_MAX;
}

static void test_disabled_is_passthrough(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    input_stick_variation_init(&state, 1, 0);

    int16_t x = 12345;
    int16_t y = -23456;
    input_stick_variation_apply(&state, false, false, AXIS_MAX, 0,
                                &config, 1000, AXIS_MAX, &x, &y);
    assert(x == 12345);
    assert(y == -23456);
}

static void test_normal_radius_stays_at_outer_saturation(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    input_stick_variation_init(&state, 0x12345678u, 0);

    int64_t now = 1000;
    for (int i = 0; i < 8; ++i) {
        int16_t x = AXIS_MAX;
        int16_t y = 0;
        input_stick_variation_apply(&state, true, false, AXIS_MAX, 0,
                                    &config, now, AXIS_MAX, &x, &y);
        assert(magnitude_percent(x, y) >= 99.9f);
        assert(magnitude_percent(x, y) <= 100.1f);
        assert(fabsf(state.move_radius_percent - 100.0f) < 0.001f);

        x = 0;
        y = 0;
        now += 1000;
        input_stick_variation_apply(&state, true, false, 0, 0,
                                    &config, now, AXIS_MAX, &x, &y);
        assert(x == 0 && y == 0);
        now += 1000;
    }
}

static void test_walk_radius_stays_in_range(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    input_stick_variation_init(&state, 0x87654321u, 0);

    for (int i = 0; i < 6; ++i) {
        int16_t x = 0;
        int16_t y = -AXIS_MAX;
        const int64_t now = 1000 + (int64_t)i * 3000;
        input_stick_variation_apply(&state, true, true, 0, -AXIS_MAX,
                                    &config, now, AXIS_MAX, &x, &y);
        const float percent = magnitude_percent(x, y);
        assert(percent >= 44.9f && percent <= 45.1f);
        assert(fabsf(state.move_radius_percent - 45.0f) < 0.001f);
        assert(y <= 0);

        x = 0;
        y = 0;
        input_stick_variation_apply(&state, true, true, 0, 0,
                                    &config, now + 1000, AXIS_MAX, &x, &y);
    }
}

static void test_walk_held_radius_moves_smoothly_around_baseline(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.held_radius_drift_x100 = 200;
    config.radius_variation_pace_ms = 200;
    input_stick_variation_init(&state, 0x0badc0deu, 0);

    float min_seen = 101.0f;
    float max_seen = -1.0f;

    for (int i = 0; i <= 30; ++i) {
        int16_t x = AXIS_MAX;
        int16_t y = 0;
        input_stick_variation_apply(&state, true, true, AXIS_MAX, 0,
                                    &config, (int64_t)i * 100000,
                                    AXIS_MAX, &x, &y);
        const float percent = magnitude_percent(x, y);
        if (percent < min_seen) min_seen = percent;
        if (percent > max_seen) max_seen = percent;
        assert(percent >= 42.9f && percent <= 47.1f);
    }

    assert(max_seen - min_seen > 0.05f);
}

static void test_normal_radius_ignores_walk_drift(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.held_radius_drift_x100 = 500;
    config.radius_variation_pace_ms = 200;
    input_stick_variation_init(&state, 0x5eedu, 0);

    for (int i = 0; i <= 20; ++i) {
        int16_t x = AXIS_MAX;
        int16_t y = 0;
        input_stick_variation_apply(&state, true, false, AXIS_MAX, 0,
                                    &config, (int64_t)i * 100000,
                                    AXIS_MAX, &x, &y);
        assert(magnitude_percent(x, y) >= 99.9f);
        assert(magnitude_percent(x, y) <= 100.1f);
        assert(state.radius_goal_offset_percent == 0.0f);
    }
}

static void test_walk_toggle_resamples_radius_without_reopening_angle(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.opening_variation_x100 = 900;
    input_stick_variation_init(&state, 0xabcdef01u, 0);

    int16_t x = 0;
    int16_t y = -AXIS_MAX;
    input_stick_variation_apply(&state, true, false, 0, -AXIS_MAX,
                                &config, 1000, AXIS_MAX, &x, &y);
    const float opening = state.move_offset_deg;
    const int64_t move_at = state.move_at_us;
    const float normal_radius = state.move_radius_percent;

    x = 0;
    y = -AXIS_MAX;
    input_stick_variation_apply(&state, true, true, 0, -AXIS_MAX,
                                &config, 2000, AXIS_MAX, &x, &y);

    assert(state.move_offset_deg == opening);
    assert(state.move_at_us == move_at);
    assert(state.move_radius_percent != normal_radius);
    assert(fabsf(state.move_radius_percent - 45.0f) < 0.001f);
}

static void test_opening_is_largest_early_then_settles(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.normal_min_percent = 100;
    config.normal_max_percent = 100;
    config.opening_variation_x100 = 1600;
    input_stick_variation_init(&state, 0xfeedbeefu, 0);

    float early = 0.0f;
    for (int i = 1; i <= 10; ++i) {
        int16_t x = 0;
        int16_t y = -AXIS_MAX;
        input_stick_variation_apply(&state, true, false, 0, -AXIS_MAX,
                                    &config, (int64_t)i * 10000,
                                    AXIS_MAX, &x, &y);
        if (i == 10) early = fabsf(state.angle_deg);
    }
    assert(early > 0.1f);

    for (int i = 11; i <= 90; ++i) {
        int16_t x = 0;
        int16_t y = -AXIS_MAX;
        input_stick_variation_apply(&state, true, false, 0, -AXIS_MAX,
                                    &config, (int64_t)i * 10000,
                                    AXIS_MAX, &x, &y);
    }
    assert(fabsf(state.angle_deg) < early * 0.35f);
}

static void test_release_angle_decays_without_snap(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.normal_min_percent = 100;
    config.normal_max_percent = 100;
    config.opening_variation_x100 = 1200;
    input_stick_variation_init(&state, 0x123456u, 0);

    for (int i = 1; i <= 8; ++i) {
        int16_t x = 0;
        int16_t y = -AXIS_MAX;
        input_stick_variation_apply(&state, true, false, 0, -AXIS_MAX,
                                    &config, (int64_t)i * 10000,
                                    AXIS_MAX, &x, &y);
    }
    const float before = state.angle_deg;
    assert(fabsf(before) > 0.1f);

    int16_t x = 0;
    int16_t y = -24000;
    input_stick_variation_apply(&state, true, false, 0, 0,
                                &config, 90000, AXIS_MAX, &x, &y);
    assert(fabsf(state.angle_deg) > 0.01f);
    assert(fabsf(state.angle_deg) < fabsf(before));
    assert(x != 0);

    for (int i = 10; i <= 40; ++i) {
        x = 0;
        y = -12000;
        input_stick_variation_apply(&state, true, false, 0, 0,
                                    &config, (int64_t)i * 10000,
                                    AXIS_MAX, &x, &y);
    }
    assert(fabsf(state.angle_deg) < 0.05f);

    x = 0;
    y = 0;
    input_stick_variation_apply(&state, true, false, 0, 0,
                                &config, 410000, AXIS_MAX, &x, &y);
    assert(x == 0 && y == 0);
}

static void test_measured_turn_pull_in_is_deterministic(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.normal_min_percent = 100;
    config.normal_max_percent = 100;
    config.turn_pull_in_percent = 10;
    input_stick_variation_init(&state, 0x777u, 0);

    int16_t x = 0;
    int16_t y = -AXIS_MAX;
    input_stick_variation_apply(&state, true, false, AXIS_MAX, 0,
                                &config, 1000, AXIS_MAX, &x, &y);
    const float magnitude = magnitude_percent(x, y);
    assert(state.turn_pull_in_percent > 9.9f);
    assert(state.turn_pull_in_percent <= 10.0f);
    assert(magnitude >= 89.8f && magnitude <= 90.2f);

    x = 0;
    y = -AXIS_MAX;
    input_stick_variation_apply(&state, true, false, 0, AXIS_MAX,
                                &config, 2000, AXIS_MAX, &x, &y);
    assert(state.turn_pull_in_percent == 0.0f);
}

static void test_release_does_not_jump_outward(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    input_stick_variation_init(&state, 0x1234u, 0);

    int16_t x = AXIS_MAX;
    int16_t y = 0;
    input_stick_variation_apply(&state, true, false, AXIS_MAX, 0,
                                &config, 1000, AXIS_MAX, &x, &y);
    const int16_t held = x;

    x = 30000;
    y = 0;
    input_stick_variation_apply(&state, true, false, 0, 0,
                                &config, 2000, AXIS_MAX, &x, &y);
    assert(x >= 0);
    assert(x <= held);

    x = 0;
    y = 0;
    input_stick_variation_apply(&state, true, false, 0, 0,
                                &config, 3000, AXIS_MAX, &x, &y);
    assert(x == 0 && y == 0);
}

static void test_angular_variation_preserves_requested_quadrant(void)
{
    input_stick_variation_t state;
    input_stick_variation_config_t config = base_config();
    config.opening_variation_x100 = 1600;
    config.held_drift_x100 = 250;
    config.variation_pace_ms = 200;
    input_stick_variation_init(&state, 0xcafebabeu, 0);

    for (int i = 0; i < 20; ++i) {
        int16_t x = 23170;
        int16_t y = -23170;
        input_stick_variation_apply(&state, true, false, 23170, -23170,
                                    &config, (int64_t)i * 50000,
                                    AXIS_MAX, &x, &y);
        assert(x >= 0);
        assert(y <= 0);
        assert(magnitude_percent(x, y) <= 100.1f);
    }
}

int main(void)
{
    test_disabled_is_passthrough();
    test_normal_radius_stays_at_outer_saturation();
    test_walk_radius_stays_in_range();
    test_walk_held_radius_moves_smoothly_around_baseline();
    test_normal_radius_ignores_walk_drift();
    test_walk_toggle_resamples_radius_without_reopening_angle();
    test_opening_is_largest_early_then_settles();
    test_release_angle_decays_without_snap();
    test_measured_turn_pull_in_is_deterministic();
    test_release_does_not_jump_outward();
    test_angular_variation_preserves_requested_quadrant();
    puts("input variation tests passed");
    return 0;
}
