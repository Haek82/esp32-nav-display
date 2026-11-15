/* Threshold alarms (T40b): glue between the nav loop and the pure-C monitor component.
 *
 * Called from the nav task with app_lock() held (app_monitor_step) and from app_cfg_reload.
 */
#include "app.h"
#include "app_cfg.h"
#include "mon.h"

static mon_t s_mon;

void app_monitor_init(void)
{
    mon_config_t c;
    app_cfg_monitor(&c);
    mon_init(&s_mon, &c);
}

void app_monitor_reconfigure(const mon_config_t *c, nd_time_ms_t now)
{
    mon_set_config(&s_mon, c, now);
}

/* Bus activity counter without touching the N2K bus lock: the RX task holds that lock while it
 * calls into app_lock() (AIS callback), so taking it here under app_lock() could deadlock.
 * Instead, the newest timestamp of any N2K-sourced field changes whenever a decoded frame
 * updates a field, which is all "bus silent" needs. */
static uint32_t n2k_activity(const bd_snapshot_t *snap)
{
    nd_time_ms_t newest = 0;
    for (int f = 0; f < ND_F_COUNT; f++) {
        const nd_value_t *v = &snap->f[f];
        if (v->t != 0 && ND_SRC_IS_N2K(v->src) && v->t > newest) newest = v->t;
    }
    return (uint32_t)newest;
}

void app_monitor_step(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    mon_step(&s_mon, snap, n2k_activity(snap), now);
}
