#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Deterministic Cartesian stick follower for mouse->right-stick translation.
 * Position and velocity are stateful; no random or periodic input is added. */
typedef struct {
    float x;
    float y;
    float vx;
    float vy;
    int64_t last_us;
    bool initialized;
} input_right_stick_t;

void input_right_stick_init(input_right_stick_t *state, int16_t x, int16_t y,
                            int64_t now_us, int16_t max_axis);

void input_right_stick_step(input_right_stick_t *state,
                            int16_t target_x, int16_t target_y,
                            int64_t now_us, int16_t max_axis,
                            uint16_t max_speed_x100,
                            uint16_t max_accel_x100,
                            uint16_t recenter_speed_x100,
                            uint16_t recenter_accel_x100,
                            int16_t *out_x, int16_t *out_y);

#ifdef __cplusplus
}
#endif
