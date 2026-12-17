#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Modulo unsigned ticks remain valid across FreeRTOS tick-counter wrap. */
static inline bool link_peer_recent(uint32_t last_tick, uint32_t current_tick,
                                    uint32_t timeout_ticks)
{
    if (last_tick == 0 || timeout_ticks == 0) return false;
    return (uint32_t)(current_tick - last_tick) < timeout_ticks;
}
