/*
 * Victron BLE scanner. TARGET ONLY, UNCOMPILED (see vic_ble.h).
 *
 * Scan parameters: passive, duplicates NOT filtered (Instant Readout changes
 * the payload about every 1 s and the filter would hide all but the first),
 * interval 320 ms / window 96.25 ms = 30 % radio duty. An advert (~0.4 ms on
 * air, about 1 per second per device) is heard with probability about the
 * duty, i.e. every 3-4 s per device, well inside the 60 s stale limit. Low
 * duty keeps controller load and ISR traffic small for NF-4. No Wi-Fi is used,
 * so the coexistence arbiter is idle; raise the duty at HW-4 only if
 * adverts/min in Settings is too low.
 *
 * All NimBLE callbacks run in the NimBLE host task. The slot table is guarded
 * by s_mu because vic_ble_reconfigure() is called from other tasks.
 */
#include "vic_ble.h"

#include <string.h>

#include "esp_log.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#include "nd_port.h"
#include "set.h"
#include "vic_map.h"
#include "vic_parse.h"

static const char *TAG = "vic_ble";

typedef struct {
    bool    valid;
    uint8_t mac[6];   /* text order, as stored in settings */
    uint8_t key[16];
} cfg_t;

static nd_mutex_t   *s_mu;
static cfg_t         s_cfg[VIC_SLOTS];
static volatile bool s_init;       /* nimble_port_init done */
static volatile bool s_synced;     /* host synced with controller */
static volatile bool s_run;        /* scanning requested */
static uint8_t       s_own_addr_type;
static uint16_t      s_mfg_company;                /* the one other company passed on */
static volatile vic_ble_mfg_cb_t s_mfg_cb;

static bool all_zero(const uint8_t *p, size_t n)
{
    uint8_t a = 0;
    for (size_t i = 0; i < n; i++) a |= p[i];
    return a == 0;
}

esp_err_t vic_ble_reconfigure(void)
{
    cfg_t n[VIC_SLOTS];
    memset(n, 0, sizeof n);
    for (int s = 0; s < VIC_SLOTS; s++) {
        uint8_t mac[6] = {0}, key[16] = {0};
        if (set_get_blob(set_vic_mac_id((set_vic_slot_t)s), mac, sizeof mac) == ND_OK &&
            set_get_blob(set_vic_key_id((set_vic_slot_t)s), key, sizeof key) == ND_OK &&
            !all_zero(mac, 6) && !all_zero(key, 16)) {
            n[s].valid = true;
            memcpy(n[s].mac, mac, 6);
            memcpy(n[s].key, key, 16);
        }
        memset(key, 0, sizeof key);
    }
    if (s_mu) nd_mutex_lock(s_mu);
    memcpy(s_cfg, n, sizeof s_cfg);
    if (s_mu) nd_mutex_unlock(s_mu);
    for (int s = 0; s < VIC_SLOTS; s++) {
        vic_map_set_configured(s, n[s].valid);
        ESP_LOGI(TAG, "slot %d %s", s, n[s].valid ? "configured" : "not configured");
    }
    memset(n, 0, sizeof n);
    return ESP_OK;
}

void vic_ble_set_mfg_handler(uint16_t company, vic_ble_mfg_cb_t cb)
{
    s_mfg_cb = NULL;
    s_mfg_company = company;
    s_mfg_cb = cb;
}

/* NimBLE addr.val is LSB first; settings hold the MAC in text order. */
static bool mac_equal(const uint8_t text_order[6], const uint8_t nimble_val[6])
{
    for (int i = 0; i < 6; i++) {
        if (text_order[i] != nimble_val[5 - i]) return false;
    }
    return true;
}

static void handle_disc(const struct ble_gap_disc_desc *d)
{
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return;
    if (f.mfg_data == NULL || f.mfg_data_len < 2) return;
    if (f.mfg_data[0] != (VIC_COMPANY_ID & 0xFF) || f.mfg_data[1] != (VIC_COMPANY_ID >> 8)) {
        const vic_ble_mfg_cb_t cb = s_mfg_cb;
        if (cb && (uint16_t)(f.mfg_data[0] | (f.mfg_data[1] << 8)) == s_mfg_company) {
            uint8_t mac[6];
            for (int i = 0; i < 6; i++) mac[i] = d->addr.val[5 - i];
            cb(mac, d->rssi, f.mfg_data, f.mfg_data_len);
        }
        return;
    }
    if (f.mfg_data_len < 10) return;

    const nd_time_ms_t now = nd_now_ms();
    uint8_t key[16];
    int slot = -1;

    if (s_mu) nd_mutex_lock(s_mu);
    for (int s = 0; s < VIC_SLOTS; s++) {
        if (s_cfg[s].valid && mac_equal(s_cfg[s].mac, d->addr.val)) {
            slot = s;
            memcpy(key, s_cfg[s].key, sizeof key);
            break;
        }
    }
    if (s_mu) nd_mutex_unlock(s_mu);

    if (slot >= 0) {
        vic_record_t rec;
        nd_err_t e = vic_parse_adv(f.mfg_data, f.mfg_data_len, key, &rec);
        memset(key, 0, sizeof key);
        if (e == ND_OK) {
            (void)vic_map_record(slot, &rec, d->rssi, now);
        } else {
            vic_map_note_error(slot, e, d->rssi, now);
        }
        memset(&rec, 0, sizeof rec);   /* decoded payload: do not leave it on the stack */
        return;
    }

    uint16_t model;
    uint8_t rtype;
    if (vic_peek_adv(f.mfg_data, f.mfg_data_len, &model, &rtype)) {
        uint8_t mac[6];
        for (int i = 0; i < 6; i++) mac[i] = d->addr.val[5 - i];
        vic_map_note_unconfigured(mac, model, rtype, d->rssi, now);
    }
}

static void scan_start(void);

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC:
        handle_disc(&ev->disc);
        break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (s_run) scan_start();       /* should not happen with BLE_HS_FOREVER */
        break;
    default:
        break;
    }
    return 0;
}

static void scan_start(void)
{
    if (!s_synced || !s_run) return;
    struct ble_gap_disc_params p;
    memset(&p, 0, sizeof p);
    p.itvl = VIC_SCAN_ITVL;
    p.window = VIC_SCAN_WINDOW;
    p.passive = 1;
    p.filter_duplicates = 0;           /* Instant Readout: every advert carries new data */
    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "ble_gap_disc rc=%d", rc);
    }
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc == 0) rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "no BLE address rc=%d", rc);
        return;
    }
    s_synced = true;
    scan_start();
}

static void on_reset(int reason)
{
    s_synced = false;
    ESP_LOGW(TAG, "host reset, reason=%d", reason);
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();                 /* returns only on nimble_port_stop() */
    nimble_port_freertos_deinit();
}

esp_err_t vic_ble_start(void)
{
    if (!s_mu) s_mu = nd_mutex_create();
    vic_map_init();
    vic_ble_reconfigure();
    s_run = true;
    if (!s_init) {
        esp_err_t err = nimble_port_init();
        if (err != ESP_OK) {
            s_run = false;
            ESP_LOGE(TAG, "nimble_port_init failed: %d", (int)err);
            return err;
        }
        ble_hs_cfg.reset_cb = on_reset;
        ble_hs_cfg.sync_cb = on_sync;
        s_init = true;
        nimble_port_freertos_init(host_task);
    } else {
        scan_start();
    }
    return ESP_OK;
}

esp_err_t vic_ble_stop(void)
{
    s_run = false;
    if (s_init && s_synced) {
        int rc = ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) return ESP_FAIL;
    }
    return ESP_OK;
}

bool vic_ble_is_running(void)
{
    return s_run && s_synced;
}
