/**
 * @file nd_port.h
 * @brief The only platform services logic modules may use.
 *
 * Implemented twice:
 *  - target: components/common/src/nd_port_idf.c (FreeRTOS, esp_timer)
 *  - host:   test/host/nd_port_host.c (no-op locks, settable fake clock)
 *
 * Logic modules use only the mutex functions (e.g. boatdata). The clock is
 * for platform glue code; logic takes `now` as a parameter (nd_types.h).
 *
 * Owned by the orchestrator (T00).
 */
#pragma once

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nd_mutex nd_mutex_t;

nd_mutex_t  *nd_mutex_create(void);
void         nd_mutex_lock(nd_mutex_t *m);
void         nd_mutex_unlock(nd_mutex_t *m);

/** Monotonic ms since boot. */
nd_time_ms_t nd_now_ms(void);

#ifdef __cplusplus
}
#endif
