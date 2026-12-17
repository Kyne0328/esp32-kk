#pragma once

#include <stdint.h>

/* Callback-safe saturating accumulation: signed overflow in C is undefined and
 * a burst must not turn movement abruptly into the opposite sign. */
static inline int32_t input_accum_saturating_add(int32_t current, int32_t delta)
{
    const int64_t result = (int64_t)current + delta;
    if (result > INT32_MAX) return INT32_MAX;
    if (result < INT32_MIN) return INT32_MIN;
    return (int32_t)result;
}
