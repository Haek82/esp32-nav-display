/* nav_display: scaffold entry point. Prints board info, then idles. */
#include <stdint.h>
#include <stdio.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sdkconfig.h"
#if CONFIG_ND_SELFTEST
#include "brd.h"
#endif

static const char *TAG = "nav";

void app_main(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);

    uint32_t flash_size = 0;
    if (esp_flash_get_size(NULL, &flash_size) != ESP_OK) {
        flash_size = 0;
    }

    ESP_LOGI(TAG, "nav_display scaffold");
    ESP_LOGI(TAG, "chip: %s, %d core(s), rev v%d.%d", CONFIG_IDF_TARGET, info.cores,
             info.revision / 100, info.revision % 100);
    ESP_LOGI(TAG, "flash: %u MB", (unsigned)(flash_size / (1024 * 1024)));
    ESP_LOGI(TAG, "internal RAM free: %u B (largest block %u B)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "PSRAM free: %u B (total %u B)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));

#if CONFIG_ND_SELFTEST
    int failed = brd_selftest_run();
    ESP_LOGI(TAG, "board self-test finished, %d failed step(s)", failed);
#endif

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
