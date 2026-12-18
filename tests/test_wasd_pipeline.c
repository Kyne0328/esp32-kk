#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "../firmware/main/input_curve.h"
#include "../firmware/main/input_variation.h"

#define AXIS_MAX 32767

static input_stick_variation_config_t config(void)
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
        .held_radius_drift_x100 = 200,
        .radius_variation_pace_ms = 650,
        .turn_pull_in_percent = 0,
    };
}

static void apply(input_vector_transition_t *motion,
                  input_stick_variation_t *variation,
                  const input_stick_variation_config_t *cfg,
                  int16_t target_x, int16_t target_y,
                  int64_t now_us, int16_t *out_x, int16_t *out_y)
{
    input_vector_transition_step(motion, now_us, out_x, out_y);
    input_stick_variation_apply(variation, true, false,
                                target_x, target_y, cfg,
                                now_us, AXIS_MAX, out_x, out_y);
}

static float magnitude(int16_t x, int16_t y)
{
    return hypotf((float)x, (float)y);
}

static void test_measured_attack_reaches_outer_radius_in_110ms(void)
{
    input_vector_transition_t motion;
    input_stick_variation_t variation;
    input_stick_variation_config_t cfg = config();
    cfg.opening_variation_x100 = 0;
    cfg.held_radius_drift_x100 = 0;
    int16_t x = 0, y = 0;

    input_vector_transition_init(&motion, 0, 0);
    input_stick_variation_init(&variation, 0x42u, 0);

    int16_t tx, ty;
    input_wasd_target(false, false, true, false, AXIS_MAX, 100, &tx, &ty);
    input_vector_transition_set_target(&motion, tx, ty, 0, 110);

    apply(&motion, &variation, &cfg, tx, ty, 55000, &x, &y);
    const float halfway = magnitude(x, y) / AXIS_MAX;
    assert(halfway > 0.45f && halfway < 0.55f);

    apply(&motion, &variation, &cfg, tx, ty, 110000, &x, &y);
    const float settled = magnitude(x, y) / AXIS_MAX;
    assert(settled > 0.999f && settled <= 1.001f);
}

static void test_turn_sequence_and_release(void)
{
    input_vector_transition_t motion;
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = config();
    int16_t x = 0, y = 0;

    input_vector_transition_init(&motion, 0, 0);
    input_stick_variation_init(&variation, 0x1234u, 0);

    int16_t wx, wy;
    input_wasd_target(false, false, true, false, AXIS_MAX, 100, &wx, &wy);
    input_vector_transition_set_target(&motion, wx, wy, 0, 20);

    for (int i = 1; i <= 100; ++i) {
        apply(&motion, &variation, &cfg, wx, wy, (int64_t)i * 1000, &x, &y);
        assert(y <= 0);
    }
    assert(magnitude(x, y) > AXIS_MAX * 0.75f);

    int16_t dx, dy;
    input_wasd_target(false, true, true, false, AXIS_MAX, 100, &dx, &dy);
    input_vector_transition_set_target(&motion, dx, dy, 100000, 90);
    for (int i = 101; i <= 220; ++i) {
        apply(&motion, &variation, &cfg, dx, dy, (int64_t)i * 1000, &x, &y);
        assert(x >= 0);
        assert(y <= 0);
    }

    int16_t rx, ry;
    input_wasd_target(false, true, false, false, AXIS_MAX, 100, &rx, &ry);
    input_vector_transition_set_target(&motion, rx, ry, 220000, 90);
    for (int i = 221; i <= 350; ++i) {
        apply(&motion, &variation, &cfg, rx, ry, (int64_t)i * 1000, &x, &y);
        assert(x >= 0);
    }

    input_vector_transition_set_target(&motion, 0, 0, 350000, 20);
    float previous = magnitude(x, y);
    for (int i = 351; i <= 410; ++i) {
        apply(&motion, &variation, &cfg, 0, 0, (int64_t)i * 1000, &x, &y);
        const float current = magnitude(x, y);
        assert(current <= previous + 2.0f);
        previous = current;
    }
    assert(x == 0 && y == 0);
}

static void test_reversal_passes_center(void)
{
    input_vector_transition_t motion;
    input_stick_variation_t variation;
    input_stick_variation_config_t cfg = config();
    cfg.opening_variation_x100 = 0;
    int16_t x = 0, y = -AXIS_MAX;

    input_vector_transition_init(&motion, 0, -AXIS_MAX);
    input_stick_variation_init(&variation, 0x55u, 0);

    int16_t sx, sy;
    input_wasd_target(false, false, false, true, AXIS_MAX, 100, &sx, &sy);
    input_vector_transition_set_target(&motion, sx, sy, 0, 40);

    int saw_center = 0;
    for (int i = 1; i <= 80; ++i) {
        apply(&motion, &variation, &cfg, sx, sy, (int64_t)i * 1000, &x, &y);
        assert(x == 0);
        if (x == 0 && y == 0) saw_center = 1;
        assert(y >= 0 || saw_center == 0);
    }
    assert(saw_center);
    assert(y > 0);
}

static void test_mid_turn_retarget_stays_in_requested_quadrant(void)
{
    input_vector_transition_t motion;
    input_stick_variation_t variation;
    const input_stick_variation_config_t cfg = config();
    int16_t x = 0, y = -AXIS_MAX;

    input_vector_transition_init(&motion, 0, -AXIS_MAX);
    input_stick_variation_init(&variation, 0xa5a5u, 0);

    int16_t tx, ty;
    input_wasd_target(false, true, false, false, AXIS_MAX, 100, &tx, &ty);
    input_vector_transition_set_target(&motion, tx, ty, 0, 100);

    for (int i = 1; i <= 25; ++i) {
        apply(&motion, &variation, &cfg, tx, ty, (int64_t)i * 1000, &x, &y);
        assert(x >= 0);
    }

    input_wasd_target(false, true, true, false, AXIS_MAX, 100, &tx, &ty);
    input_vector_transition_set_target(&motion, tx, ty, 25000, 80);
    for (int i = 26; i <= 140; ++i) {
        apply(&motion, &variation, &cfg, tx, ty, (int64_t)i * 1000, &x, &y);
        assert(x >= 0);
        assert(y <= 0);
    }
}

int main(void)
{
    test_measured_attack_reaches_outer_radius_in_110ms();
    test_turn_sequence_and_release();
    test_reversal_passes_center();
    test_mid_turn_retarget_stays_in_requested_quadrant();
    puts("WASD pipeline tests passed");
    return 0;
}
