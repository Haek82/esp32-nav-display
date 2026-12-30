/**
 * @file app_ruuvi.h
 * @brief RuuviTags (SPEC 18): target glue around components/ruuvi (ruu_svc).
 *
 * Every function is thread safe (UI task, nav loop, NimBLE host task). A change
 * takes effect immediately, without a restart; it is stored by the nav loop's
 * set_flush() (at most once per 60 s), so no function here writes flash and all
 * may be called from a task with a PSRAM stack.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "ruu_svc.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Load the saved tags into the table and register with the BLE scan. After bd_init() and settings. */
void app_ruuvi_init(void);
/** 1 Hz (nav loop): apply changes made directly in the settings (Reset all). */
void app_ruuvi_step(nd_time_ms_t now);

/**
 * Add a tag (name may be NULL or "": "Ruuvi XXXX"). The use is taken from any
 * other tag. The first tag becomes the barometer.
 * @return ND_OK (*slot set, slot may be NULL); ND_ERR_FULL; ND_ERR_STATE (already added); ND_ERR_ARG.
 */
nd_err_t app_ruuvi_add(const uint8_t mac[6], const char *name, set_ruuvi_use_t use, int *slot);
/**
 * Store a changed record (start from app_ruuvi_get().cfg). Setting a use or the
 * barometer removes it from the tag that had it.
 * @return ND_OK; ND_ERR_NOT_FOUND (empty slot); ND_ERR_ARG; ND_ERR_RANGE; ND_ERR_STATE (MAC in another slot).
 */
nd_err_t app_ruuvi_update(int slot, const set_ruuvi_tag_t *cfg);
/** Remove a tag. ND_ERR_NOT_FOUND for an empty slot. */
nd_err_t app_ruuvi_remove(int slot);
/** Record, live values and freshness of one slot (0..7). out->cfg.used = false for an empty slot. */
bool app_ruuvi_get(int slot, ruu_info_t *out);
/** Tags heard but not added, strongest first. @return number written (<= max, <= RUU_NEAR_MAX). */
int app_ruuvi_nearby(ruu_near_t *out, int max);
/** Added tags and how many of them were heard in the last 3 min (status bar). */
void app_ruuvi_count(nd_time_ms_t now, int *heard, int *added);

#if CONFIG_ND_PERF
/**
 * "PERF RUUDEMO 1|0" (replay build only): synthetic data-format-5 adverts for
 * Cabin, Outside, Fridge and two unconfigured tags (one moves). The three demo
 * tags are added as transient slots: never written to NVS, removed by "0" (or
 * a restart). They do not take a use away from a real tag.
 */
void app_ruuvi_perf_demo(bool on);
#endif

#ifdef __cplusplus
}
#endif
