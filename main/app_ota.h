/**
 * @file app_ota.h
 * @brief Firmware slots, rollback self-test and slot info (wave 5, O2; SPEC 16 F-OTA-5/6).
 *
 * After an OTA write the bootloader boots the new slot once in state PENDING_VERIFY.
 * app_ota_start() then watches the system and, after 60 s of healthy running, marks the
 * image valid. If the system is not healthy by 90 s it rolls back to the previous slot;
 * a crash or watchdog reset before that makes the bootloader roll back by itself.
 *
 * Healthy means: UI task running, N2K task running (N2K started OK), and the 1 Hz nav
 * loop ran at least 55 times in the first 60 s. Watchdog panics reset the chip, which
 * the bootloader treats as a failed image.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char running_slot[17];    /**< partition label: "ota_0" / "ota_1" */
    char version[32];         /**< running app version (PROJECT_VER) */
    bool pending_verify;      /**< running image not yet marked valid */
    char other_slot[17];      /**< the inactive slot, "" if none */
    bool other_valid;         /**< the inactive slot holds a bootable-looking image */
    char other_version[32];   /**< its version, "" if unknown */
} app_ota_info_t;

/** Call at the end of app_main once UI, nav loop and N2K are started. Starts the checker
 *  task only when the running image is pending verify; always logs the slot state. */
void app_ota_start(void);

/** Serialises every access to the otadata partition (see app_ota.c). app_ota_get_info() takes it itself. */
void app_ota_lock(void);
void app_ota_unlock(void);

/** Slot/version info for the About page (O3). Safe from any task. */
void app_ota_get_info(app_ota_info_t *out);

/** "A" for ota_0, "B" for ota_1, "?" otherwise (user-facing slot name). */
const char *app_ota_slot_letter(const char *label);

/** Incremented by the 1 Hz nav loop on every iteration (health check input). */
uint32_t app_nav_ticks(void);

#ifdef __cplusplus
}
#endif
