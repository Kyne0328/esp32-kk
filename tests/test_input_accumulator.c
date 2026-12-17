#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../firmware/main/input_accumulator.h"

int main(void)
{
    assert(input_accum_saturating_add(10, -15) == -5);
    assert(input_accum_saturating_add(INT32_MAX, 1) == INT32_MAX);
    assert(input_accum_saturating_add(INT32_MIN, -1) == INT32_MIN);
    assert(input_accum_saturating_add(INT32_MAX, INT32_MIN) == -1);
    assert(input_accum_saturating_add(INT32_MIN, INT32_MAX) == -1);
    puts("input accumulator tests passed");
    return 0;
}
