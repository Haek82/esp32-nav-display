#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_lcd_panel_ops.h"
typedef struct { int unused; } esp_lcd_rgb_panel_event_data_t;
typedef bool (*sim_lcd_cb_t)(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_data_t *e, void *ctx);
typedef struct {
    sim_lcd_cb_t on_vsync, on_frame_buf_complete;
} esp_lcd_rgb_panel_event_callbacks_t;
esp_err_t esp_lcd_rgb_panel_get_frame_buffer(esp_lcd_panel_handle_t p, uint32_t n, void **fb0, ...);
esp_err_t esp_lcd_rgb_panel_register_event_callbacks(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_callbacks_t *cbs, void *ctx);
static inline esp_err_t esp_lcd_rgb_panel_restart(esp_lcd_panel_handle_t p) { (void)p; return ESP_OK; }
