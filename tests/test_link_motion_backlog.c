#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "../firmware/main/link_motion_backlog.h"

static void test_replay_lossless(void)
{
    link_motion_backlog_t backlog = {0};
    link_motion_backlog_add(&backlog, 30000, -28000, 100);
    link_motion_backlog_add(&backlog, 30000, -28000, 100);
    link_motion_packet_t p;
    int64_t dx = 0, dy = 0, wheel = 0;
    int packets = 0;
    while (link_motion_backlog_take(&backlog, &p)) {
        dx += p.dx;
        dy += p.dy;
        wheel += p.wheel;
        packets++;
        assert(packets < 16);
    }
    assert(dx == 60000);
    assert(dy == -56000);
    assert(wheel == 200);
    assert(!link_motion_backlog_has_data(&backlog));
}

static void test_saturation_and_zero(void)
{
    link_motion_backlog_t b = {0};
    link_motion_packet_t p;
    assert(!link_motion_backlog_take(&b, &p));
    assert(p.dx == 0 && p.dy == 0 && p.wheel == 0);

    link_motion_backlog_add(&b, INT32_MAX, INT32_MIN, INT32_MAX);
    link_motion_backlog_add(&b, 1, -1, INT32_MAX);
    assert(b.dx == INT32_MAX);
    assert(b.dy == INT32_MIN);
    assert(b.wheel == INT32_MAX);
    assert(b.clipped_events == 3);
}

int main(void)
{
    test_replay_lossless();
    test_saturation_and_zero();
    puts("link motion backlog tests passed");
    return 0;
}
