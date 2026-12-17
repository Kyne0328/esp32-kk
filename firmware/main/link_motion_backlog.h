#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Relative movement is an accumulator, never an absolute replayable state.
 * Bound it to int32 to prevent overflow during a stalled UART link. */
typedef struct {
    int64_t dx;
    int64_t dy;
    int64_t wheel;
    uint32_t clipped_events;
} link_motion_backlog_t;

typedef struct {
    int16_t dx;
    int16_t dy;
    int8_t wheel;
} link_motion_packet_t;

void link_motion_backlog_add(link_motion_backlog_t *backlog,
                             int32_t dx, int32_t dy, int32_t wheel);
bool link_motion_backlog_take(link_motion_backlog_t *backlog,
                              link_motion_packet_t *out);
bool link_motion_backlog_has_data(const link_motion_backlog_t *backlog);
