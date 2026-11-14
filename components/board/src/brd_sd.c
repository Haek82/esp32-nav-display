/* microSD over SPI2 (MOSI 11, SCK 12, MISO 13).
 * CS is on expander IO4, not a GPIO. Decision: the board has a single device on
 * this SPI bus, so CS is simply held low through the expander for as long as the
 * card is mounted, and sdspi is told there is no CS pin (SDSPI_SLOT_NO_CS).
 * Caveat: the card sees the 80 power-up clocks with CS low instead of high; cards
 * accept this in practice (CMD0 still enters SPI mode). HW-1 confirms. */
#include "brd.h"

#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "brd_sd";
#define SD_HOST SPI2_HOST

static sdmmc_card_t *s_card;
static bool s_bus_up;

esp_err_t brd_sd_mount(void)
{
    if (s_card) {
        return ESP_OK;
    }
    esp_err_t e = brd_ioext_set(BRD_IO_SD_CS, false); /* select the card permanently */
    if (e != ESP_OK) {
        return e;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    if (!s_bus_up) {
        const spi_bus_config_t bus = {
            .mosi_io_num = BRD_PIN_SD_MOSI,
            .miso_io_num = BRD_PIN_SD_MISO,
            .sclk_io_num = BRD_PIN_SD_SCK,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = 4096,
        };
        e = spi_bus_initialize(SD_HOST, &bus, SDSPI_DEFAULT_DMA);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(e));
            brd_ioext_set(BRD_IO_SD_CS, true);
            return e;
        }
        s_bus_up = true;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SD_HOST;
    host.max_freq_khz = CONFIG_BRD_SD_FREQ_KHZ;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = SD_HOST;
    slot.gpio_cs = SDSPI_SLOT_NO_CS;
    const esp_vfs_fat_mount_config_t mc = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };
    e = esp_vfs_fat_sdspi_mount(BRD_SD_MOUNT_POINT, &host, &slot, &mc, &s_card);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "mount failed: %s (card inserted, FAT formatted?)", esp_err_to_name(e));
        s_card = NULL;
        brd_ioext_set(BRD_IO_SD_CS, true);
        return e;
    }
    ESP_LOGI(TAG, "mounted %s: %s, %llu MB", BRD_SD_MOUNT_POINT, s_card->cid.name,
             (unsigned long long)brd_sd_capacity_bytes() / (1024 * 1024));
    return ESP_OK;
}

esp_err_t brd_sd_unmount(void)
{
    if (!s_card) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t e = esp_vfs_fat_sdcard_unmount(BRD_SD_MOUNT_POINT, s_card);
    s_card = NULL;
    brd_ioext_set(BRD_IO_SD_CS, true);
    if (s_bus_up) {
        spi_bus_free(SD_HOST);
        s_bus_up = false;
    }
    return e;
}

bool brd_sd_is_mounted(void)
{
    return s_card != NULL;
}

uint64_t brd_sd_capacity_bytes(void)
{
    if (!s_card) {
        return 0;
    }
    return (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
}
