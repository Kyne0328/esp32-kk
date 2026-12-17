#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../firmware/main/input_spring.h"

static void test_forward_and_release(void)
{
    input_spring_stick_t s = {0};
    int16_t x = 0, y = 0;
    input_spring_stick_init(&s, 0, 0, 0, 32767);
    for (int i = 1; i <= 400; i++) {
        input_spring_stick_step(&s, 0, -32767, (int64_t)i * 1000, 32767,
                                540, 90, 600, &x, &y);
        assert(x == 0);
        assert(y <= 0);
    }
    assert(y < -32000);
    for (int i = 401; i <= 950; i++) {
        input_spring_stick_step(&s, 0, 0, (int64_t)i * 1000, 32767,
                                540, 90, 600, &x, &y);
    }
    assert(x == 0 && y == 0);
}

static void test_reversal_through_center(void)
{
    input_spring_stick_t s = {0};
    int16_t x = 0, y = 0;
    input_spring_stick_init(&s, 0, -32767, 0, 32767);
    int saw_center = 0;
    for (int i = 1; i <= 1200; i++) {
        input_spring_stick_step(&s, 0, 32767, (int64_t)i * 1000, 32767,
                                540, 90, 600, &x, &y);
        assert(x == 0);
        if (y == 0) saw_center = 1;
    }
    assert(saw_center);
    assert(y > 32000);
}

int main(void)
{
    test_forward_and_release();
    test_reversal_through_center();
    puts("spring stick tests passed");
    return 0;
}
