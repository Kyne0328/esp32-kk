#include "link_motion_backlog.h"

#include <limits.h>
#include <stddef.h>

static int64_t saturating_sum(int64_t current, int32_t delta, uint32_t *clipped)
{
    const int64_t candidate = current + (int64_t)delta;
    if (candidate > INT32_MAX) {
        ++*clipped;
        return INT32_MAX;
    }
    if (candidate < INT32_MIN) {
        ++*clipped;
        return INT32_MIN;
    }
    return candidate;
}

void link_motion_backlog_add(link_motion_backlog_t *backlog,
                             int32_t dx, int32_t dy, int32_t wheel)
{
    if (!backlog) return;
    backlog->dx = saturating_sum(backlog->dx, dx, &backlog->clipped_events);
    backlog->dy = saturating_sum(backlog->dy, dy, &backlog->clipped_events);
    backlog->wheel = saturating_sum(backlog->wheel, wheel, &backlog->clipped_events);
}

static int32_t clamp_packet(int64_t amount, int32_t lo, int32_t hi)
{
    if (amount < lo) return lo;
    if (amount > hi) return hi;
    return (int32_t)amount;
}

bool link_motion_backlog_has_data(const link_motion_backlog_t *backlog)
{
    return backlog && (backlog->dx || backlog->dy || backlog->wheel);
}

bool link_motion_backlog_take(link_motion_backlog_t *backlog,
                              link_motion_packet_t *out)
{
    if (!backlog || !out) return false;
    const int32_t dx = clamp_packet(backlog->dx, INT16_MIN, INT16_MAX);
    const int32_t dy = clamp_packet(backlog->dy, INT16_MIN, INT16_MAX);
    const int32_t wheel = clamp_packet(backlog->wheel, INT8_MIN, INT8_MAX);
    out->dx = (int16_t)dx;
    out->dy = (int16_t)dy;
    out->wheel = (int8_t)wheel;
    backlog->dx -= dx;
    backlog->dy -= dy;
    backlog->wheel -= wheel;
    return dx != 0 || dy != 0 || wheel != 0;
}
