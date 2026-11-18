/* Pure parts of the firmware update (wave 5, O3). See fwu.h. */
#include "fwu.h"

#include <stdio.h>
#include <string.h>

/* esp_image_header_t (24 bytes): magic u8, segment_count u8, spi_mode u8, spi_speed_size u8,
 * entry_addr u32, wp_pin u8, spi_pin_drv u8[3], chip_id u16 (offset 12), min_chip_rev u8, ...
 * Then the first esp_image_segment_header_t (8 bytes) and, in every ESP-IDF app, the
 * esp_app_desc_t (256 bytes) at the start of its data (file offset 32). */
#define IMG_MAGIC        0xE9
#define OFF_SEGMENTS     1
#define OFF_CHIP_ID      12
#define OFF_DESC         32
#define DESC_MAGIC       0xABCD5432u
#define DESC_OFF_VERSION 16
#define DESC_OFF_PROJECT 48
#define DESC_OFF_TIME    80
#define DESC_OFF_DATE    96
#define MAX_SEGMENTS     16

const char FWU_PW_ALPHABET[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";   /* 31 symbols */

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void copy_str(char *dst, size_t dst_n, const uint8_t *src, size_t src_n)
{
    size_t n = 0;
    while (n < src_n && src[n] != 0 && n < dst_n - 1) {
        n++;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

fwu_result_t fwu_check_header(const uint8_t *buf, size_t have, size_t total, size_t slot_size,
                              fwu_info_t *info)
{
    if (info) {
        memset(info, 0, sizeof *info);
    }
    if (!buf || have < FWU_HEADER_BYTES || total < FWU_HEADER_BYTES) {
        return FWU_ERR_TOO_SHORT;
    }
    if (buf[0] != IMG_MAGIC) {
        return FWU_ERR_MAGIC;
    }
    uint16_t chip = (uint16_t)(buf[OFF_CHIP_ID] | (buf[OFF_CHIP_ID + 1] << 8));
    if (info) {
        info->chip_id = chip;
    }
    if (buf[OFF_SEGMENTS] == 0 || buf[OFF_SEGMENTS] > MAX_SEGMENTS) {
        return FWU_ERR_SEGMENTS;
    }
    if (chip != FWU_CHIP_ID_ESP32S3) {
        return FWU_ERR_CHIP;
    }
    const uint8_t *d = buf + OFF_DESC;
    if (rd32(d) != DESC_MAGIC) {
        return FWU_ERR_APP_DESC;
    }
    if (info) {
        copy_str(info->version, sizeof info->version, d + DESC_OFF_VERSION, 32);
        copy_str(info->project, sizeof info->project, d + DESC_OFF_PROJECT, 32);
        copy_str(info->time, sizeof info->time, d + DESC_OFF_TIME, 16);
        copy_str(info->date, sizeof info->date, d + DESC_OFF_DATE, 16);
    }
    char proj[33];
    copy_str(proj, sizeof proj, d + DESC_OFF_PROJECT, 32);
    if (strcmp(proj, FWU_PROJECT_NAME) != 0) {
        return FWU_ERR_PROJECT;
    }
    if (total > slot_size) {
        return FWU_ERR_TOO_BIG;
    }
    return FWU_OK;
}

const char *fwu_result_text(fwu_result_t r)
{
    switch (r) {
    case FWU_OK:            return "OK";
    case FWU_ERR_TOO_SHORT: return "The file is too short to be a firmware image";
    case FWU_ERR_MAGIC:     return "This is not an ESP32 firmware file";
    case FWU_ERR_SEGMENTS:  return "The firmware header is damaged";
    case FWU_ERR_CHIP:      return "This firmware is for another chip (needs ESP32-S3)";
    case FWU_ERR_APP_DESC:  return "The firmware has no application description";
    case FWU_ERR_PROJECT:   return "This firmware is for another project (needs nav_display)";
    case FWU_ERR_TOO_BIG:   return "The file is larger than the firmware slot";
    }
    return "Unknown error";
}

void fwu_ssid_from_mac(const uint8_t mac[6], char out[FWU_SSID_BUF])
{
    snprintf(out, FWU_SSID_BUF, "NavDisplay-%02X%02X", mac[4], mac[5]);
}

void fwu_gen_password(uint32_t (*rnd)(void), char out[FWU_PASSWORD_BUF])
{
    const uint32_t n = (uint32_t)(sizeof FWU_PW_ALPHABET - 1);
    const uint32_t limit = UINT32_MAX - (UINT32_MAX % n) - 1u;   /* values above limit are redrawn */
    int k = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t v;
        do {
            v = rnd();
        } while (v > limit);
        if (i == 4) {
            out[k++] = '-';
        }
        out[k++] = FWU_PW_ALPHABET[v % n];
    }
    out[k] = 0;
}

uint32_t fwu_idle_left_s(uint32_t last_activity_ms, uint32_t now_ms, uint32_t timeout_ms)
{
    uint32_t el = now_ms - last_activity_ms;   /* wraps correctly */
    if (el >= timeout_ms) {
        return 0;
    }
    return (timeout_ms - el + 999u) / 1000u;
}
