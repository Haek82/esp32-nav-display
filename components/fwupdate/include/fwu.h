/**
 * @file fwu.h
 * @brief Pure parts of the firmware update (wave 5, O3; SPEC 16 F-OTA-3/4/7).
 *
 * - Pre-check of an uploaded image from its first bytes, BEFORE anything is written to flash.
 * - Wi-Fi network name and random password for the update access point.
 * - Inactivity countdown.
 *
 * No ESP-IDF headers: the random source is passed in, time comes in as milliseconds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Image pre-check ------------------------------------------------------------------ */
/** Bytes needed from the start of the file for fwu_check_header(): ESP image header (24) +
 *  first segment header (8) + esp_app_desc_t (256). */
#define FWU_HEADER_BYTES 288

#define FWU_CHIP_ID_ESP32S3 9
#define FWU_PROJECT_NAME    "nav_display"

typedef enum {
    FWU_OK = 0,
    FWU_ERR_TOO_SHORT,     /**< fewer than FWU_HEADER_BYTES available / declared */
    FWU_ERR_MAGIC,         /**< first byte is not 0xE9: not an ESP-IDF app image */
    FWU_ERR_SEGMENTS,      /**< implausible segment count */
    FWU_ERR_CHIP,          /**< image is for another chip */
    FWU_ERR_APP_DESC,      /**< no app descriptor where an app image has it */
    FWU_ERR_PROJECT,       /**< project name is not nav_display */
    FWU_ERR_TOO_BIG,       /**< larger than the slot */
} fwu_result_t;

typedef struct {
    char     version[32];       /**< app_desc version, 0-terminated */
    char     project[32];
    char     date[17];          /**< build date, e.g. "Nov 17 2026" */
    char     time[17];
    uint16_t chip_id;
} fwu_info_t;

/** Check the first bytes of an uploaded file. `have` = bytes in `buf`, `total` = full size of
 *  the file (Content-Length), `slot_size` = size of the target partition. `info` may be NULL;
 *  it is filled as far as the header is valid. */
fwu_result_t fwu_check_header(const uint8_t *buf, size_t have, size_t total, size_t slot_size,
                              fwu_info_t *info);

/** Short English reason, suitable for the page and the display. */
const char *fwu_result_text(fwu_result_t r);

/* ---- Access point name and password --------------------------------------------------- */
#define FWU_PASSWORD_BUF 10    /**< "XXXX-XXXX" + 0 */
#define FWU_SSID_BUF     20

/** Alphabet of the password: upper-case letters and digits without 0 O 1 I L (hard to tell apart). */
extern const char FWU_PW_ALPHABET[];

/** "NavDisplay-XXXX": XXXX = last two MAC bytes in upper-case hex. */
void fwu_ssid_from_mac(const uint8_t mac[6], char out[FWU_SSID_BUF]);

/** Random 8-character password "XXXX-XXXX". `rnd` returns 32 random bits (esp_random on target);
 *  unbiased (rejection sampling). */
void fwu_gen_password(uint32_t (*rnd)(void), char out[FWU_PASSWORD_BUF]);

/* ---- Inactivity --------------------------------------------------------------------- */
#define FWU_IDLE_TIMEOUT_MS (10u * 60u * 1000u)

/** Seconds left (rounded up) before the timeout, 0 when expired. */
uint32_t fwu_idle_left_s(uint32_t last_activity_ms, uint32_t now_ms, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
