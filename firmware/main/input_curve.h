#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define INPUT_CURVE_Q15_ONE 32768
#define INPUT_MOUSE_EMA_Q12_ONE 4096

/* Apply a mouse EMA using measured elapsed time instead of assuming ideal task
 * cadence. current_q is in nominal-mapper-tick counts, Q12 fixed point. */
int32_t input_mouse_ema_step(int32_t *current_q, int32_t delta,
                              uint32_t elapsed_us, uint32_t nominal_us,
                              uint16_t smoothing_ms);

typedef struct {
    int16_t start;
    int16_t target;
    int16_t current;
    int64_t start_us;
    uint32_t duration_ms;
    bool active;
} input_transition_t;

void input_transition_init(input_transition_t *t, int16_t value);
void input_transition_set_target(input_transition_t *t, int16_t target, int64_t now_us,
                                 uint32_t duration_ms);
int16_t input_transition_step(input_transition_t *t, int64_t now_us);

/* Two-dimensional stick transition. While changing between nonzero directions, the
 * stick follows a circular arc rather than interpolating each axis independently.
 * Startup/release remain magnitude ramps; exact opposite directions travel through
 * the center rather than choosing an arbitrary clockwise/counterclockwise turn.
 * No synthetic jitter is introduced into a held direction.
 */
typedef struct {
    int16_t start_x;
    int16_t start_y;
    int16_t target_x;
    int16_t target_y;
    int16_t current_x;
    int16_t current_y;
    int64_t start_us;
    uint32_t duration_ms;
    uint8_t ease_percent;
    bool active;
} input_vector_transition_t;

void input_vector_transition_init(input_vector_transition_t *t, int16_t x, int16_t y);
void input_vector_transition_set_ease(input_vector_transition_t *t, uint8_t percent);
void input_vector_transition_set_target(input_vector_transition_t *t, int16_t x, int16_t y,
                                        int64_t now_us, uint32_t duration_ms);
void input_vector_transition_step(input_vector_transition_t *t, int64_t now_us,
                                  int16_t *out_x, int16_t *out_y);

/* Shapes a vector radially. strength_percent=0 is linear, 100 is quadratic/soft-center.
 * The vector is first clamped to max_magnitude, so diagonals can never exceed the stick circle. */
void input_shape_radial(int16_t *x, int16_t *y, int16_t max_magnitude,
                        uint8_t strength_percent);

/* Digital WASD target with circular diagonal normalization and optional walk scaling. */
void input_wasd_target(bool left, bool right, bool up, bool down, int16_t max_magnitude,
                       uint8_t scale_percent, int16_t *out_x, int16_t *out_y);

#ifdef __cplusplus
}
#endif
