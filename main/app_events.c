/* Event router (T40): logic-module events -> alarms + events.csv. */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "app.h"
#include "log_csv.h"
#include "log_sd.h"
#include "n2k_registry.h"

static const char *TAG = "app_ev";
static QueueHandle_t s_q;
static uint32_t s_dropped;
static uint32_t s_hwm;          /* most events ever waiting (T41) */

void app_event_sink(const nd_event_t *ev, void *ctx)
{
    (void)ctx;
    if (!s_q || !ev) return;
    if (xQueueSend(s_q, ev, 0) != pdTRUE) {
        s_dropped++;   /* never block a logic module */
    }
    uint32_t w = (uint32_t)uxQueueMessagesWaiting(s_q);
    if (w > s_hwm) {
        s_hwm = w;
    }
}

void app_events_stats(uint32_t *dropped, uint32_t *hwm)
{
    *dropped = s_dropped;
    *hwm = s_hwm;
}

static bool ep_mode(nd_integrity_t s)
{
    return s == ND_INTEGRITY_REJECTED || s == ND_INTEGRITY_LOST || s == ND_INTEGRITY_EP_INVALID;
}

/* SPEC §8 / §6.6 / §6.9: GNSS state -> alarms. */
static void route_integrity(const nd_event_t *ev)
{
    nd_integrity_t s = (nd_integrity_t)ev->b;
    nd_time_ms_t now = ev->time;
    char txt[96];

    if (s == ND_INTEGRITY_REJECTED) {
        nd_pos_t ep; double r = NAN;
        nc_get_ep(&g_app.nc, &ep, &r);
        snprintf(txt, sizeof txt, "GNSS rejected. Using EP (+-%.2f NM)", r / 1852.0);
        alm_raise(ND_ALARM_GNSS_REJECTED, 0, ALM_PRIO_HIGH, txt, now);
    } else {
        alm_clear(ND_ALARM_GNSS_REJECTED, 0, now);
    }
    if (s == ND_INTEGRITY_LOST) {
        alm_raise(ND_ALARM_GNSS_LOST, 0, ALM_PRIO_HIGH, "GNSS lost. Using EP", now);
    } else {
        alm_clear(ND_ALARM_GNSS_LOST, 0, now);
    }
    if (s == ND_INTEGRITY_SUSPECT) {
        alm_raise(ND_ALARM_GNSS_SUSPECT, 0, ALM_PRIO_MEDIUM, "GNSS position suspect", now);
    } else {
        alm_clear(ND_ALARM_GNSS_SUSPECT, 0, now);
    }
    if (s == ND_INTEGRITY_EP_INVALID) {
        alm_raise(ND_ALARM_DR_NOT_POSSIBLE, 0, ALM_PRIO_HIGH,
                  "DR not possible: no heading. Enter a manual fix", now);
    } else {
        alm_clear(ND_ALARM_DR_NOT_POSSIBLE, 0, now);
    }
}

/* SPEC §7 F-AIS-7..9: risk level -> alarms (key = MMSI). */
static void route_ais(const nd_event_t *ev)
{
    uint32_t mmsi = ev->u;
    ais_risk_t lvl = (ais_risk_t)ev->b;
    nd_time_ms_t now = ev->time;
    const ais_target_t *t = ais_find(&g_app.ais, mmsi);
    const char *name = (t && t->name[0]) ? t->name : NULL;
    char txt[96];

    if (ev->c == 1 && lvl != AIS_RISK_NONE) {   /* F-AIS-9 re-trigger after ack */
        snprintf(txt, sizeof txt, "%s CPA %.2f NM in %.0f min",
                 name ? name : "AIS target", ev->f / 1852.0, ev->g / 60.0);
        alm_reraise(lvl == AIS_RISK_PROXIMITY ? ND_ALARM_AIS_PROXIMITY : ND_ALARM_AIS_DANGER,
                    mmsi, txt, now);
        return;
    }
    switch (lvl) {
    case AIS_RISK_DANGER:
    case AIS_RISK_WARNING:
        snprintf(txt, sizeof txt, "%s CPA %.2f NM in %.0f min",
                 name ? name : "AIS target", ev->f / 1852.0, ev->g / 60.0);
        alm_raise(ND_ALARM_AIS_DANGER, mmsi,
                  lvl == AIS_RISK_DANGER ? ALM_PRIO_HIGH : ALM_PRIO_MEDIUM, txt, now);
        alm_clear(ND_ALARM_AIS_PROXIMITY, mmsi, now);
        break;
    case AIS_RISK_PROXIMITY:
        snprintf(txt, sizeof txt, "%s within proximity range", name ? name : "AIS target");
        alm_raise(ND_ALARM_AIS_PROXIMITY, mmsi, ALM_PRIO_HIGH, txt, now);
        alm_clear(ND_ALARM_AIS_DANGER, mmsi, now);
        break;
    case AIS_RISK_SART:
        break;   /* raised by ND_EV_AIS_SART */
    default:
        alm_clear(ND_ALARM_AIS_DANGER, mmsi, now);
        alm_clear(ND_ALARM_AIS_PROXIMITY, mmsi, now);
        break;
    }
}

static void route(const nd_event_t *ev)
{
    nd_time_ms_t now = ev->time;
    char txt[96];

    app_lock();
    switch (ev->type) {
    case ND_EV_INTEGRITY_CHANGED:
        route_integrity(ev);
        break;
    case ND_EV_HEADING_LOST:
        alm_raise(ND_ALARM_HEADING_LOST, 0,
                  ep_mode(nc_state(&g_app.nc)) ? ALM_PRIO_HIGH : ALM_PRIO_MEDIUM,
                  "Heading lost (Orca Core 2)", now);
        break;
    case ND_EV_HEADING_RESTORED:
        alm_clear(ND_ALARM_HEADING_LOST, 0, now);
        break;
    case ND_EV_LOG_FAILED:
        alm_raise(ND_ALARM_DATA_MISSING, ND_F_STW, ALM_PRIO_LOW,
                  "Speed log failed? Using GNSS-derived water speed", now);
        break;
    case ND_EV_AIS_RISK_CHANGED:
        route_ais(ev);
        break;
    case ND_EV_AIS_SART: {
        snprintf(txt, sizeof txt, "AIS-SART / MOB / EPIRB %09lu", (unsigned long)ev->u);
        alm_raise(ND_ALARM_AIS_SART, ev->u, ALM_PRIO_HIGH, txt, now);
        break;
    }
    case ND_EV_SERVICE_DUE:
        alm_raise(ND_ALARM_SERVICE_DUE, 0, ALM_PRIO_LOW, "Engine service due", now);
        break;
    case ND_EV_SERVICE_DONE:
        alm_clear(ND_ALARM_SERVICE_DUE, 0, now);
        break;
    case ND_EV_N2K_DEVICE_GONE:
        if (ev->b >= 0) {   /* an expected device (F-N2K-7) */
            snprintf(txt, sizeof txt, "N2K device %ld not heard", (long)ev->a);
            alm_raise(ND_ALARM_N2K_DEVICE_MISSING, (uint32_t)ev->a,
                      ev->c ? ALM_PRIO_HIGH : ALM_PRIO_LOW, txt, now);
        }
        break;
    case ND_EV_N2K_DEVICE_NEW:
        alm_clear(ND_ALARM_N2K_DEVICE_MISSING, (uint32_t)ev->a, now);
        break;
    default:
        break;
    }
    app_unlock();
}

static void log_event(const nd_event_t *ev)
{
    if (!g_app.sd_ok) return;
    char line[256];
    log_row_meta_t m = {
        .utc_ms = app_utc_now(ev->time),
        .uptime_ms = ev->time,
        .pos_source = LOG_POS_NONE,
    };
    size_t n = log_csv_row_event(&m, ev, line, sizeof line);
    if (n > 0) {
        log_sd_post(LOG_FILE_EVENTS, m.utc_ms, line, n);
    }
}

static void ev_task(void *arg)
{
    (void)arg;
    nd_event_t ev;
    esp_task_wdt_add(NULL);   /* NF-6: a hang (e.g. a lock-order deadlock) reboots in 10 s */
    for (;;) {
        esp_task_wdt_reset();
        if (xQueueReceive(s_q, &ev, pdMS_TO_TICKS(2000)) == pdTRUE) {
            route(&ev);
            log_event(&ev);
        }
    }
}

static void alm_task(void *arg)
{
    (void)arg;
    uint32_t last_dropped = 0;
    esp_task_wdt_add(NULL);
    for (;;) {
        esp_task_wdt_reset();
        nd_time_ms_t now = nd_now_ms();
        app_lock();
        alm_tick(now);
        app_unlock();
        if (s_dropped != last_dropped) {
            ESP_LOGW(TAG, "event queue full: %lu event(s) dropped", (unsigned long)s_dropped);
            last_dropped = s_dropped;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void app_events_start(void)
{
    s_q = xQueueCreate(64, sizeof(nd_event_t));
    xTaskCreatePinnedToCore(ev_task, "app_ev", 6144, NULL, 6, NULL, 1);
    xTaskCreatePinnedToCore(alm_task, "app_alm", 3072, NULL, 5, NULL, 1);
}
