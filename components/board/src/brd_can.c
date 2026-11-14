/* Minimal TWAI listen-only bring-up (250 kbit/s) for HW-1. The real N2K stack is T21. */
#include "brd.h"

#include <string.h>

#include "esp_log.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "brd_can";

static twai_node_handle_t s_node;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static brd_can_stats_t s_stats;
static uint8_t s_rx_buf[8];

static bool on_rx_done(twai_node_handle_t h, const twai_rx_done_event_data_t *ed, void *ctx)
{
    (void)ed;
    (void)ctx;
    twai_frame_t f = {.buffer = s_rx_buf, .buffer_len = sizeof s_rx_buf};
    if (twai_node_receive_from_isr(h, &f) == ESP_OK) {
        portENTER_CRITICAL_ISR(&s_mux);
        s_stats.frames++;
        bool known = false;
        for (uint8_t i = 0; i < s_stats.id_count; i++) {
            if (s_stats.id[i] == f.header.id) {
                known = true;
                break;
            }
        }
        if (!known && s_stats.id_count < BRD_CAN_ID_SLOTS) {
            s_stats.id[s_stats.id_count++] = f.header.id;
        }
        portEXIT_CRITICAL_ISR(&s_mux);
    }
    return false;
}

static bool on_error(twai_node_handle_t h, const twai_error_event_data_t *ed, void *ctx)
{
    (void)h;
    (void)ed;
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    s_stats.bus_errors++;
    portEXIT_CRITICAL_ISR(&s_mux);
    return false;
}

esp_err_t brd_can_select(bool can)
{
    return brd_ioext_set(BRD_IO_CAN_SEL, can);
}

esp_err_t brd_can_listen_start(void)
{
    if (s_node) {
        return ESP_OK;
    }
    esp_err_t e = brd_can_select(true);
    if (e != ESP_OK) {
        return e;
    }
    memset(&s_stats, 0, sizeof s_stats);
    const twai_onchip_node_config_t cfg = {
        .io_cfg = {.tx = BRD_PIN_CAN_TX, .rx = BRD_PIN_CAN_RX, .quanta_clk_out = -1, .bus_off_indicator = -1},
        .bit_timing = {.bitrate = 250000, .sp_permill = 800},
        .fail_retry_cnt = 0,
        .tx_queue_depth = 1,
        .intr_priority = 0,
        .flags = {.enable_listen_only = 1},
    };
    e = twai_new_node_onchip(&cfg, &s_node);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "twai_new_node_onchip: %s", esp_err_to_name(e));
        s_node = NULL;
        return e;
    }
    const twai_event_callbacks_t cbs = {.on_rx_done = on_rx_done, .on_error = on_error};
    e = twai_node_register_event_callbacks(s_node, &cbs, NULL);
    if (e == ESP_OK) {
        e = twai_node_enable(s_node);
    }
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "TWAI start: %s", esp_err_to_name(e));
        twai_node_delete(s_node);
        s_node = NULL;
    }
    return e;
}

esp_err_t brd_can_listen_stop(void)
{
    if (!s_node) {
        return ESP_ERR_INVALID_STATE;
    }
    twai_node_disable(s_node);
    esp_err_t e = twai_node_delete(s_node);
    s_node = NULL;
    return e;
}

void brd_can_get_stats(brd_can_stats_t *out)
{
    if (!out) {
        return;
    }
    portENTER_CRITICAL(&s_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_mux);
}
