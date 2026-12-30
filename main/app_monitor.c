/* Threshold alarms (T40b): glue between the nav loop and the pure-C monitor component.
 *
 * Called from the nav task with app_lock() held (app_monitor_step) and from app_cfg_reload.
 */
#include <math.h>
#include <string.h>

#include "esp_attr.h"

#include "app.h"
#include "app_cfg.h"
#include "app_ruuvi.h"
#include "mon.h"
#include "ruu_tab.h"

static EXT_RAM_BSS_ATTR mon_t s_mon;          /* nav task only; PSRAM: internal RAM is scarce */
/* Static, not on the nav task stack: one ruu_info_t is read at a time (~250 bytes). */
static EXT_RAM_BSS_ATTR mon_ruu_tag_t s_tags[MON_RUU_SLOTS];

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

/* Copy the RuuviTag slots into the monitor's plain input structs (one slot at a time). */
static void ruu_inputs(nd_time_ms_t now)
{
    for (int i = 0; i < MON_RUU_SLOTS; i++) {
        mon_ruu_tag_t *t = &s_tags[i];
        ruu_info_t r;
        memset(t, 0, sizeof *t);
        if (!app_ruuvi_get(i, &r) || !r.cfg.used) continue;

        t->used = true;
        memcpy(t->mac, r.cfg.mac, sizeof t->mac);
        strncpy(t->name, r.cfg.name, sizeof t->name - 1);
        t->name[sizeof t->name - 1] = '\0';
        t->lo_en = r.cfg.lo_en;  t->lo_c = r.cfg.lo_c;
        t->hi_en = r.cfg.hi_en;  t->hi_c = r.cfg.hi_c;
        t->rh_en = r.cfg.rh_en;  t->rh_limit_pct = r.cfg.rh_pct;
        /* NAN from ruu_svc when the value is not fresh (F-RUU-7). */
        t->fresh_temp = !isnan(r.temp_k);
        t->temp_c = t->fresh_temp ? r.temp_k - 273.15 : 0.0;
        t->fresh_rh = !isnan(r.rh);
        t->rh_pct = t->fresh_rh ? r.rh * 100.0 : 0.0;
        t->fresh_batt = ruu_fresh(r.live.batt_at, now) && !isnan(r.live.batt_v);
        t->batt_v = t->fresh_batt ? r.live.batt_v : 0.0;
        t->last_seen = r.live.last_seen;
    }
}

void app_monitor_step(const bd_snapshot_t *snap, nd_time_ms_t now)
{
    mon_step(&s_mon, snap, n2k_activity(snap), now);
    ruu_inputs(now);
    mon_ruu_step(&s_mon, s_tags, MON_RUU_SLOTS, now);
}
