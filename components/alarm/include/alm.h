/**
 * @file alm.h
 * @brief Alarm manager: lifecycle, priorities, banner/backlight/page/buzzer outputs.
 *
 * Pure C. No clocks (time is a parameter), no malloc, no hardware. Outputs go
 * through alm_callbacks_t. Not thread safe: call from one task (the alarm task),
 * and do not call alm_* from inside a callback.
 * Rules are documented in README.md (SPEC §8, §6.9, F-AIS-7..9, F-VIC-8/9, F-N2K-7).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "nd_types.h"
#include "nd_events.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Every alarm kind. The instance key (alm_raise key) distinguishes several of one kind. */
typedef enum {
    ND_ALARM_NONE = 0,
    ND_ALARM_AIS_DANGER,        /**< key = MMSI. High */
    ND_ALARM_AIS_PROXIMITY,     /**< key = MMSI. High */
    ND_ALARM_AIS_SART,          /**< key = MMSI (970/972/974). High, cannot be disabled */
    ND_ALARM_GNSS_REJECTED,     /**< High */
    ND_ALARM_GNSS_LOST,         /**< High */
    ND_ALARM_GNSS_SUSPECT,      /**< Medium, visual only */
    ND_ALARM_SHALLOW_WATER,     /**< High */
    ND_ALARM_DEEP_WATER,        /**< F-DEP-2 optional deep alarm. Medium, default off */
    ND_ALARM_BATT_SOC_LOW,      /**< Medium */
    ND_ALARM_BATT_VOLT_LOW,     /**< Medium */
    ND_ALARM_BATT_VOLT_HIGH,    /**< Medium */
    ND_ALARM_STARTER_BATT_LOW,  /**< F-VIC-8. Medium */
    ND_ALARM_VICTRON_ERROR,     /**< key = Victron device index. Medium */
    ND_ALARM_SERVICE_DUE,       /**< F-VIC-9. Low */
    ND_ALARM_N2K_BUS_SILENT,    /**< Medium */
    ND_ALARM_N2K_DEVICE_MISSING,/**< key = registry index. Low, High for the Orca (caller passes) */
    ND_ALARM_DATA_MISSING,      /**< key = nd_field_t that is stale. Low */
    ND_ALARM_HEADING_LOST,      /**< §6.9. High while in EP mode, otherwise Medium (caller passes) */
    ND_ALARM_DR_NOT_POSSIBLE,   /**< §6.9. High */
    ND_ALARM_AIS_UNRELIABLE,    /**< AIS CPA from an EP with large uncertainty (T42a finding). Medium */
    ND_ALARM_TAG_TEMP_LOW,      /**< key = RuuviTag slot 0..7. Medium (SPEC F-RUU-6) */
    ND_ALARM_TAG_TEMP_HIGH,     /**< key = slot 0..7. Medium */
    ND_ALARM_TAG_HUMID_HIGH,    /**< key = slot 0..7. Medium */
    ND_ALARM_TAG_SILENT,        /**< key = slot 0..7. Low: no advert for 15 min */
    ND_ALARM_TAG_BATT_LOW,      /**< key = slot 0..7. Low */
    ND_ALARM_PRESSURE_FALLING,  /**< key 0. barometer, 3 h change. Medium */
    ND_ALARM_COUNT
} nd_alarm_id_t;

typedef enum { ALM_PRIO_LOW = 0, ALM_PRIO_MEDIUM = 1, ALM_PRIO_HIGH = 2 } alm_prio_t;

typedef enum { ALM_PAGE_NONE = 0, ALM_PAGE_AIS, ALM_PAGE_NAV, ALM_PAGE_DASH, ALM_PAGE_ENERGY, ALM_PAGE_WEATHER } alm_page_t;

typedef enum {
    ALM_BUZZER_NONE = 0,
    ALM_BUZZER_FAST_BEEPS,      /**< High, as long as any High alarm is unacked */
    ALM_BUZZER_CHIMES3          /**< Medium, one-shot for ALM_CHIME_MS after a Medium raise */
} alm_buzzer_t;

#define ALM_MAX_ACTIVE        32
#define ALM_TEXT_MAX          48      /**< including NUL */
#define ALM_TOUCH_QUIET_MS    30000u  /**< page jump suppressed this long after a touch */
#define ALM_CHIME_MS          3000u   /**< length of the Medium chime window */

/** One alarm as seen by the UI. */
typedef struct {
    nd_alarm_id_t id;
    uint32_t      key;
    alm_prio_t    prio;
    char          text[ALM_TEXT_MAX];
    nd_time_ms_t  raised_at;
    nd_time_ms_t  acked_at;     /**< 0 if not acknowledged */
    bool          acked;
    bool          active;       /**< condition still present (false = cleared, waiting for ACK) */
} alm_info_t;

/** Banner content. valid=false means no banner. */
typedef struct {
    bool          valid;
    nd_alarm_id_t id;
    uint32_t      key;
    alm_prio_t    prio;
    char          text[ALM_TEXT_MAX];
    bool          acked;        /**< shown but acknowledged: UI should stop flashing */
    bool          active;
    uint8_t       more;         /**< number of other alarms shown */
} alm_banner_t;

typedef struct {
    uint8_t total;
    uint8_t unacked;
    uint8_t high, medium, low;          /**< shown alarms per priority */
    uint8_t high_unacked, medium_unacked, low_unacked;
} alm_counts_t;

/** Output callbacks. Any may be NULL. Called only when the value changes. */
typedef struct {
    void *ctx;
    void (*banner)(void *ctx, const alm_banner_t *b);
    void (*backlight_boost)(void *ctx, bool boost);
    void (*page_jump)(void *ctx, alm_page_t page);
    void (*buzzer_pattern)(void *ctx, alm_buzzer_t pattern);
    nd_event_sink_fn event;             /**< ND_EV_ALARM_RAISED/ACKED/CLEARED; ev.ctx = ctx */
} alm_callbacks_t;

/** Reset all state, enable flags to defaults, and install callbacks (copied; NULL = none). */
void alm_init(const alm_callbacks_t *cb);

/** Default priority per SPEC §8 (for callers that have no better knowledge). */
alm_prio_t alm_default_prio(nd_alarm_id_t id);
const char *alm_id_name(nd_alarm_id_t id);

/** Enable flag. AIS-SART cannot be disabled (returns ND_ERR_STATE and stays enabled).
 *  Disabling removes this alarm's active instances (CLEARED events emitted). */
nd_err_t alm_set_enabled(nd_alarm_id_t id, bool enabled, nd_time_ms_t now);
bool     alm_is_enabled(nd_alarm_id_t id);

/** Condition present. New alarm: raised (event, boost/page jump/buzzer as per prio).
 *  Existing: text and priority updated, ack state kept (see README). Disabled id: ND_ERR_STATE.
 *  Table full: ND_ERR_FULL unless a worse-priority entry can be displaced. */
nd_err_t alm_raise(nd_alarm_id_t id, uint32_t key, alm_prio_t prio, const char *text, nd_time_ms_t now);

/** Condition gone. Removed at once if already acked, else it stays until ACK. ND_ERR_NOT_FOUND if absent. */
nd_err_t alm_clear(nd_alarm_id_t id, uint32_t key, nd_time_ms_t now);

/** User ACK. Still-active alarms stay listed (acked); cleared ones are removed. */
nd_err_t alm_ack(nd_alarm_id_t id, uint32_t key, nd_time_ms_t now);
/** ACK the alarm currently in the banner. */
nd_err_t alm_ack_banner(nd_time_ms_t now);
/** ACK everything. Returns number acknowledged. */
int      alm_ack_all(nd_time_ms_t now);

/** Re-alert an acknowledged alarm (e.g. AIS rule F-AIS-9): clears ack, re-raises it as new
 *  (event, boost, page jump, buzzer). If it is not present, ND_ERR_NOT_FOUND (use alm_raise). */
nd_err_t alm_reraise(nd_alarm_id_t id, uint32_t key, const char *text, nd_time_ms_t now);

/** Call on any touch. Suppresses page jumps for ALM_TOUCH_QUIET_MS. */
void alm_user_activity(nd_time_ms_t now);

/** Night mute: mutes the Medium/Low buzzer output only. */
void alm_set_night_mute(bool mute, nd_time_ms_t now);
bool alm_night_mute(void);

/** Periodic call (2 Hz): ends the Medium chime window. */
void alm_tick(nd_time_ms_t now);

/** Alarms shown, sorted by priority (High first), then raise time, then insertion order. Returns count copied. */
size_t alm_list(alm_info_t *out, size_t max);
void   alm_counts(alm_counts_t *out);
bool   alm_find(nd_alarm_id_t id, uint32_t key, alm_info_t *out);
void   alm_get_banner(alm_banner_t *out);
bool   alm_backlight_boost(void);
alm_buzzer_t alm_buzzer_pattern(void);
/** Number of raises refused or displaced because the table was full. */
uint32_t alm_dropped_count(void);

#ifdef __cplusplus
}
#endif
