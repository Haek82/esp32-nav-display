/* Host implementation of nd_port.h for the PC test harness.
 * Mutexes are no-ops (tests are single-threaded); the clock is set by tests. */
#include "nd_port.h"
#include "nd_port_host.h"

#include <stdlib.h>

struct nd_mutex {
    unsigned char dummy;
};

static nd_time_ms_t s_now_ms;

nd_mutex_t *nd_mutex_create(void)
{
    return malloc(sizeof(struct nd_mutex));
}

void nd_mutex_lock(nd_mutex_t *m)
{
    (void)m;
}

void nd_mutex_unlock(nd_mutex_t *m)
{
    (void)m;
}

nd_time_ms_t nd_now_ms(void)
{
    return s_now_ms;
}

void nd_port_host_set_now(nd_time_ms_t now)
{
    s_now_ms = now;
}
