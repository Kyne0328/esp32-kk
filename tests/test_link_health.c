#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../firmware/main/link_health.h"

int main(void)
{
    assert(!link_peer_recent(0, 100, 50));
    assert(link_peer_recent(100, 149, 50));
    assert(!link_peer_recent(100, 150, 50));
    assert(link_peer_recent(UINT32_MAX - 3u, 2, 10));
    assert(!link_peer_recent(UINT32_MAX - 3u, 10, 10));
    puts("link health watchdog tests passed");
    return 0;
}
