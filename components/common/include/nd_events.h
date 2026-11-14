/**
 * @file nd_events.h
 * @brief Discrete events passed from logic modules to the rest of the system.
 *
 * Logic modules never touch queues or tasks. They report events through an
 * nd_event_sink_fn callback given to them at init. On the target the sink
 * posts to a FreeRTOS queue (main/, T40); in host tests the sink records
 * events for assertions.
 *
 * Owned by the orchestrator (T00).
 */
#pragma once

#include "nd_types.h"
#include "nd_fields.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ND_EV_NONE = 0,

    /* navcore */
    ND_EV_INTEGRITY_CHANGED,   /**< a = old nd_integrity_t, b = new, c = check bits (nc_check_bits) */
    ND_EV_LOG_FAILED,          /**< STW log suspected fouled (§6.2) */
    ND_EV_HEADING_LOST,
    ND_EV_HEADING_RESTORED,
    ND_EV_MANUAL_FIX,          /**< pos = fix, f = accuracy m */
    ND_EV_DR_LEG_DONE,         /**< f = error m, g = distance run m */

    /* ais */
    ND_EV_AIS_RISK_CHANGED,    /**< u = MMSI, a = old level, b = new level */
    ND_EV_AIS_SART,            /**< u = MMSI */

    /* alarm */
    ND_EV_ALARM_RAISED,        /**< a = nd_alarm_id_t, b = priority */
    ND_EV_ALARM_ACKED,
    ND_EV_ALARM_CLEARED,

    /* engine */
    ND_EV_ENGINE_START,
    ND_EV_ENGINE_STOP,         /**< a = Orion off-reason bits, f = run seconds */
    ND_EV_SERVICE_DUE,
    ND_EV_SERVICE_DONE,

    /* n2k bus */
    ND_EV_N2K_DEVICE_NEW,      /**< a = registry index */
    ND_EV_N2K_DEVICE_GONE,     /**< a = registry index */
    ND_EV_N2K_ADDRESS_CHANGED, /**< a = registry index, b = old addr, c = new addr */

    /* settings */
    ND_EV_SETTING_CHANGED,     /**< a = setting id */

    ND_EV_COUNT
} nd_event_type_t;

typedef struct {
    nd_event_type_t type;
    nd_time_ms_t    time;
    int32_t         a, b, c;
    uint32_t        u;
    double          f, g;
    nd_pos_t        pos;
} nd_event_t;

/** Callback a logic module calls to report an event. Must not block. */
typedef void (*nd_event_sink_fn)(const nd_event_t *ev, void *ctx);

#ifdef __cplusplus
}
#endif
