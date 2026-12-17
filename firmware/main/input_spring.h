#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Deterministic rate-limited left-stick dynamics. Targets come from WASD;
 * this model does not inject synthetic human or random input. */
typedef struct {
    float heading_rad;
    float angular_speed_rad_s;
    float radius;
    float radial_speed_s;
    int64_t last_us;
    bool reversing;
    bool initialized;
} input_spring_stick_t;

void input_spring_stick_init(input_spring_stick_t *s, int16_t x, int16_t y,
                             int64_t now_us, int16_t max_axis);
void input_spring_stick_step(input_spring_stick_t *s, int16_t target_x,
                             int16_t target_y, int64_t now_us, int16_t max_axis,
                             uint16_t rotation_dps, uint16_t response_ms,
                             uint16_t radial_speed_x100,
                             int16_t *out_x, int16_t *out_y);
