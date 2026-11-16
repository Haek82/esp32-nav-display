/* TWAI platform layer for the NMEA 2000 bus (target only).
 *
 * Uses the ESP-IDF 5.5 "new" TWAI driver (esp_driver_twai: esp_twai.h, esp_twai_onchip.h),
 * the same API as components/board/src/brd_can.c.
 *
 * NOT COMPILED in the restricted root build when this file was written (T21): review against
 * the real build first. API points checked against C:/esp/v5.5.4/esp-idf/components/esp_driver_twai.
 *
 * Data path: ISR on_rx_done -> FreeRTOS queue (frames, default 256, NF-3 asks >= 64) -> RX task
 * -> n2k_core_on_frame(). Frames the queue cannot take are counted (dropped_frames, F-N2K-1).
 * TX: the driver queues POINTERS to frames, so frames live in a static pool; a slot is free
 * again when on_tx_done has run (in-flight counter).
 */
#include "n2k_twai.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nd_port.h"

static const char *TAG = "n2k_twai";

#define TX_POOL_MAX     64
#define RX_BATCH        32
#define LOOP_MS         50
#define BUSOFF_RETRY_MS 250

enum { CMD_REQUEST_INFO = 1, CMD_LISTEN_ONLY, CMD_NORMAL };

static n2k_bus_config_t   s_cfg;
static n2k_core_t        *s_core;
static nd_mutex_t        *s_lock;
static twai_node_handle_t s_node;
static QueueHandle_t      s_rxq;
static QueueHandle_t      s_cmdq;
static TaskHandle_t       s_task;
static volatile bool      s_run;
static volatile bool      s_task_done;
static bool               s_enabled;
static bool               s_virtual;      /* T42b: no TWAI node, frames are injected */

static n2k_raw_hook_fn    s_hook;
static void              *s_hook_ctx;

/* Written from ISR context. */
static volatile uint32_t  s_dropped;
static volatile uint32_t  s_bus_errors;
static volatile uint32_t  s_bus_off_events;
static volatile uint32_t  s_state = TWAI_ERROR_BUS_OFF;
static volatile uint32_t  s_inflight;
static uint32_t           s_rxq_hwm;      /* most frames ever waiting in the RX queue (T41) */

static twai_frame_t       s_txf[TX_POOL_MAX];
static uint8_t            s_txb[TX_POOL_MAX][8];
static uint32_t           s_tx_head;
static uint32_t           s_tx_depth;
static nd_time_ms_t       s_busoff_since;

/* ---- ISR callbacks (in IRAM, no logging, no flash access) ------------------------------ */

static bool IRAM_ATTR on_rx_done(twai_node_handle_t h, const twai_rx_done_event_data_t *ed, void *ctx)
{
    (void)ed;
    (void)ctx;
    n2k_raw_frame_t r;
    twai_frame_t    f = { .buffer = r.data, .buffer_len = sizeof r.data };

    if (twai_node_receive_from_isr(h, &f) != ESP_OK) {
        return false;
    }
    if (!f.header.ide || f.header.rtr) {
        return false;                       /* N2K uses extended data frames only */
    }
    uint16_t len = twaifd_dlc2len(f.header.dlc);
    r.ts_us = (uint64_t)esp_timer_get_time();
    r.id    = f.header.id;
    r.dlc   = (uint8_t)(len > 8 ? 8 : len);
    r.tx    = false;

    BaseType_t hp = pdFALSE;
    if (xQueueSendFromISR(s_rxq, &r, &hp) != pdTRUE) {
        s_dropped++;
    }
    return hp == pdTRUE;
}

static bool IRAM_ATTR on_tx_done(twai_node_handle_t h, const twai_tx_done_event_data_t *ed, void *ctx)
{
    (void)h;
    (void)ed;
    (void)ctx;
    if (__atomic_load_n(&s_inflight, __ATOMIC_RELAXED) > 0) {
        __atomic_fetch_sub(&s_inflight, 1, __ATOMIC_RELAXED);
    }
    return false;
}

static bool IRAM_ATTR on_error(twai_node_handle_t h, const twai_error_event_data_t *ed, void *ctx)
{
    (void)h;
    (void)ed;
    (void)ctx;
    s_bus_errors++;
    return false;
}

static bool IRAM_ATTR on_state_change(twai_node_handle_t h, const twai_state_change_event_data_t *ed, void *ctx)
{
    (void)h;
    (void)ctx;
    s_state = (uint32_t)ed->new_sta;
    if (ed->new_sta == TWAI_ERROR_BUS_OFF) {
        s_bus_off_events++;
    }
    return false;
}

/* ---- node open / close ---------------------------------------------------------------------- */

static esp_err_t node_open(bool listen_only)
{
    const twai_onchip_node_config_t ncfg = {
        .io_cfg = { .tx = s_cfg.tx_gpio, .rx = s_cfg.rx_gpio, .quanta_clk_out = -1, .bus_off_indicator = -1 },
        .bit_timing = { .bitrate = s_cfg.core.bitrate ? s_cfg.core.bitrate : 250000, .sp_permill = 800 },
        .fail_retry_cnt = 3,
        /* Always >= 1: IDF 5.5.4 accepts depth 0 in listen-only mode but then
         * twai_node_get_info() asserts on the missing TX queue (seen at boot on
         * the board). The controller is in listen-only mode and the n2k_node TX
         * gate refuses all frames, so nothing can be sent (NF-8). */
        .tx_queue_depth = s_tx_depth,
        .intr_priority = 0,
        .flags = { .enable_listen_only = listen_only ? 1 : 0 },
    };
    esp_err_t e = twai_new_node_onchip(&ncfg, &s_node);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "twai_new_node_onchip: %s", esp_err_to_name(e));
        s_node = NULL;
        return e;
    }
    const twai_event_callbacks_t cbs = {
        .on_rx_done = on_rx_done,
        .on_tx_done = on_tx_done,
        .on_error = on_error,
        .on_state_change = on_state_change,
    };
    e = twai_node_register_event_callbacks(s_node, &cbs, NULL);
    if (e == ESP_OK) {
        s_inflight = 0;
        s_state    = TWAI_ERROR_ACTIVE;
        e = twai_node_enable(s_node);
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "TWAI start: %s", esp_err_to_name(e));
        twai_node_delete(s_node);
        s_node = NULL;
        return e;
    }
    s_enabled = true;
    return ESP_OK;
}

static void node_close(void)
{
    if (s_node == NULL) {
        return;
    }
    s_enabled = false;
    twai_node_disable(s_node);
    twai_node_delete(s_node);
    s_node = NULL;
    s_state = TWAI_ERROR_BUS_OFF;
    s_inflight = 0;
}

/* ---- TX (called by the core with the lock held, from the RX task) ------------------------------ */

static bool bus_tx(const n2k_can_frame_t *f, void *ctx)
{
    (void)ctx;
    if (s_node == NULL || !s_enabled || s_inflight >= s_tx_depth) {
        return false;
    }
    uint32_t slot = s_tx_head % s_tx_depth;
    memcpy(s_txb[slot], f->data, f->len);
    memset(&s_txf[slot], 0, sizeof s_txf[slot]);
    s_txf[slot].header.id  = f->id;
    s_txf[slot].header.dlc = f->len;
    s_txf[slot].header.ide = 1;
    s_txf[slot].buffer     = s_txb[slot];
    s_txf[slot].buffer_len = f->len;
    __atomic_fetch_add(&s_inflight, 1, __ATOMIC_RELAXED);
    if (twai_node_transmit(s_node, &s_txf[slot], 0) != ESP_OK) {
        __atomic_fetch_sub(&s_inflight, 1, __ATOMIC_RELAXED);
        return false;
    }
    s_tx_head++;
    if (s_hook != NULL) {
        n2k_raw_frame_t r;
        memset(&r, 0, sizeof r);
        r.ts_us = (uint64_t)esp_timer_get_time();
        r.id    = f->id;
        r.dlc   = f->len;
        memcpy(r.data, f->data, f->len);
        r.tx    = true;
        s_hook(&r, s_hook_ctx);
    }
    return true;
}

/* ---- RX task ------------------------------------------------------------------------------------- */

static void update_hw_status(void)
{
    n2k_hw_status_t hw;
    twai_node_status_t st = { 0 };
    twai_node_record_t rec = { 0 };

    memset(&hw, 0, sizeof hw);
    if (s_node != NULL && twai_node_get_info(s_node, &st, &rec) == ESP_OK) {
        hw.rx_err_count = st.rx_error_count;
        hw.tx_err_count = st.tx_error_count;
    }
    switch ((twai_error_state_t)s_state) {
    case TWAI_ERROR_ACTIVE:  hw.state = N2K_HW_ERROR_ACTIVE;  break;
    case TWAI_ERROR_WARNING: hw.state = N2K_HW_ERROR_WARNING; break;
    case TWAI_ERROR_PASSIVE: hw.state = N2K_HW_ERROR_PASSIVE; break;
    default:                 hw.state = N2K_HW_BUS_OFF;       break;
    }
    hw.bus_errors     = s_bus_errors;
    hw.bus_off_events = s_bus_off_events;
    hw.dropped_frames = s_dropped;
    n2k_stats_set_hw(&s_core->stats, &hw);
}

static void handle_cmd(uint8_t cmd, nd_time_ms_t now)
{
    if (s_virtual && cmd != CMD_REQUEST_INFO) {
        return;                              /* no controller to reconfigure */
    }
    switch (cmd) {
    case CMD_REQUEST_INFO:
        (void)n2k_core_request_device_info(s_core, now);
        break;
    case CMD_LISTEN_ONLY:
        node_close();
        n2k_core_set_listen_only(s_core, true);
        (void)node_open(true);
        break;
    case CMD_NORMAL:
        node_close();
        if (node_open(false) == ESP_OK) {
            n2k_core_set_listen_only(s_core, false);
            (void)n2k_core_start(s_core, now);
        }
        break;
    default:
        break;
    }
}

static void rx_task(void *arg)
{
    (void)arg;
    esp_task_wdt_add(NULL);   /* NF-6: the loop runs at least every LOOP_MS */
    while (s_run) {
        esp_task_wdt_reset();
        n2k_raw_frame_t r;
        if (xQueueReceive(s_rxq, &r, pdMS_TO_TICKS(LOOP_MS)) == pdTRUE) {
            uint32_t waiting = (uint32_t)uxQueueMessagesWaiting(s_rxq) + 1;
            if (waiting > s_rxq_hwm) {
                s_rxq_hwm = waiting;
            }
            nd_mutex_lock(s_lock);
            int n = 0;
            do {
                if (s_hook != NULL) {
                    s_hook(&r, s_hook_ctx);
                }
                n2k_core_on_frame(s_core, r.id, r.data, r.dlc, (nd_time_ms_t)(r.ts_us / 1000u));
            } while (++n < RX_BATCH && xQueueReceive(s_rxq, &r, 0) == pdTRUE);
            nd_mutex_unlock(s_lock);
        }

        nd_time_ms_t now = nd_now_ms();
        nd_mutex_lock(s_lock);
        uint8_t cmd;
        while (xQueueReceive(s_cmdq, &cmd, 0) == pdTRUE) {
            handle_cmd(cmd, now);
        }
        update_hw_status();
        n2k_core_tick(s_core, now);
        nd_mutex_unlock(s_lock);

        /* Bus-off recovery: wait, then ask the controller to recover (128 x 11 recessive bits). */
        if (s_enabled && (twai_error_state_t)s_state == TWAI_ERROR_BUS_OFF) {
            if (s_busoff_since == 0) {
                s_busoff_since = now;
            } else if (now - s_busoff_since >= BUSOFF_RETRY_MS) {
                esp_err_t e = twai_node_recover(s_node);
                ESP_LOGW(TAG, "bus-off, recover: %s", esp_err_to_name(e));
                s_busoff_since = now;
            }
        } else {
            s_busoff_since = 0;
        }
    }
    esp_task_wdt_delete(NULL);
    s_task_done = true;
    vTaskDelete(NULL);
}

/* ---- public API ------------------------------------------------------------------------------------ */

void n2k_bus_config_default(n2k_bus_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->tx_gpio        = 20;
    cfg->rx_gpio        = 19;
    n2k_core_config_default(&cfg->core);
    cfg->rx_queue_len   = 256;
    cfg->tx_queue_depth = 32;
    cfg->task_priority  = 10;
    cfg->task_stack     = 6144;
    cfg->task_core      = -1;
}

esp_err_t n2k_bus_init(const n2k_bus_config_t *cfg)
{
    if (s_core != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;
    s_virtual = cfg->virtual_bus;
    if (s_virtual) {
        s_cfg.core.node.listen_only = true;  /* nothing can be sent: the node TX gate stays closed */
    }
    if (s_cfg.rx_queue_len < 64) {
        s_cfg.rx_queue_len = 64;
    }
    if (s_cfg.tx_queue_depth < 2 || s_cfg.tx_queue_depth > TX_POOL_MAX) {
        s_cfg.tx_queue_depth = s_cfg.tx_queue_depth < 2 ? 2 : TX_POOL_MAX;
    }
    s_tx_depth = s_cfg.tx_queue_depth;
    s_dropped = s_bus_errors = s_bus_off_events = 0;
    s_tx_head = 0;
    s_busoff_since = 0;

    s_core = heap_caps_calloc(1, sizeof(n2k_core_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_core == NULL) {
        s_core = heap_caps_calloc(1, sizeof(n2k_core_t), MALLOC_CAP_8BIT);
    }
    if (s_core == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (s_lock == NULL) {
        s_lock = nd_mutex_create();
    }
    s_rxq  = xQueueCreate(s_cfg.rx_queue_len, sizeof(n2k_raw_frame_t));
    s_cmdq = xQueueCreate(4, sizeof(uint8_t));
    if (s_lock == NULL || s_rxq == NULL || s_cmdq == NULL) {
        n2k_bus_deinit();
        return ESP_ERR_NO_MEM;
    }

    n2k_core_config_t cc = s_cfg.core;
    cc.tx = bus_tx;
    cc.tx_ctx = NULL;
    n2k_core_init(s_core, &cc);

    esp_err_t e = s_virtual ? ESP_OK : node_open(cc.node.listen_only);
    if (s_virtual) {
        s_state = TWAI_ERROR_ACTIVE;         /* status shows a healthy bus */
    }
    if (e != ESP_OK) {
        n2k_bus_deinit();
        return e;
    }
    if (!cc.node.listen_only) {
        (void)n2k_core_start(s_core, nd_now_ms());
    }

    s_run = true;
    s_task_done = false;
    BaseType_t ok = xTaskCreatePinnedToCore(rx_task, "n2k_rx", s_cfg.task_stack, NULL, s_cfg.task_priority,
                                            &s_task, s_cfg.task_core < 0 ? tskNO_AFFINITY : s_cfg.task_core);
    if (ok != pdPASS) {
        n2k_bus_deinit();
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "NMEA 2000 bus up, %s",
             s_virtual ? "virtual (frames injected)" : cc.node.listen_only ? "listen-only" : "normal mode");
    return ESP_OK;
}

esp_err_t n2k_bus_deinit(void)
{
    if (s_task != NULL) {
        s_run = false;
        while (!s_task_done) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        s_task = NULL;
    }
    node_close();
    if (s_rxq != NULL) {
        vQueueDelete(s_rxq);
        s_rxq = NULL;
    }
    if (s_cmdq != NULL) {
        vQueueDelete(s_cmdq);
        s_cmdq = NULL;
    }
    if (s_core != NULL) {
        heap_caps_free(s_core);
        s_core = NULL;
    }
    return ESP_OK;
}

n2k_core_t *n2k_bus_lock(void)
{
    if (s_core == NULL || s_lock == NULL) {
        return NULL;
    }
    nd_mutex_lock(s_lock);
    return s_core;
}

void n2k_bus_unlock(void)
{
    nd_mutex_unlock(s_lock);
}

static esp_err_t post_cmd(uint8_t cmd)
{
    if (s_cmdq == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return xQueueSend(s_cmdq, &cmd, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t n2k_bus_request_device_info(void)
{
    return post_cmd(CMD_REQUEST_INFO);
}

esp_err_t n2k_bus_set_listen_only(bool listen_only)
{
    return post_cmd(listen_only ? CMD_LISTEN_ONLY : CMD_NORMAL);
}

esp_err_t n2k_bus_inject_frame(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    if (s_rxq == NULL || !s_run || dlc > 8) {
        return ESP_ERR_INVALID_STATE;
    }
    n2k_raw_frame_t r;
    memset(&r, 0, sizeof r);
    r.ts_us = (uint64_t)nd_now_ms() * 1000u;   /* app clock (scaled in replay fast-forward) */
    r.id    = id & 0x1FFFFFFFu;
    r.dlc   = dlc;
    if (data != NULL) {
        memcpy(r.data, data, dlc);
    }
    if (xQueueSend(s_rxq, &r, 0) != pdTRUE) {
        __atomic_fetch_add(&s_dropped, 1, __ATOMIC_RELAXED);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

uint32_t n2k_bus_rxq_hwm(void)
{
    return s_rxq_hwm;
}

void n2k_bus_set_raw_hook(n2k_raw_hook_fn fn, void *ctx)
{
    /* The hook pointer is written before the context is read by the task; set ctx first. */
    s_hook_ctx = ctx;
    s_hook     = fn;
}
