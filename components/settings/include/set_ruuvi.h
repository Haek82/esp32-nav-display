/**
 * @file set_ruuvi.h
 * @brief Saved RuuviTags (SPEC 18): 8 slots, one versioned record per slot. Pure C.
 *
 * Kept out of the set.h table on purpose (no flood in Settings -> Advanced, no
 * RAM per field). Persistence uses the same set_backend_t, keys "ruu0".."ruu7".
 *
 * Writes are deferred like the other settings: nothing is written by put/clear.
 * set_flush() also calls set_ruuvi_flush() (at most one attempt per 60 s unless
 * forced), so every existing flush point covers the tags. set_reset_all()
 * (Settings "Reset all") also clears them.
 *
 * Rules enforced by put: a MAC is in one slot only; at most one tag per use and
 * at most one barometer (setting it on one tag removes it from the other, and
 * the other slot is reported); a tag added to an empty slot becomes the
 * barometer when no tag is one.
 *
 * Missing, corrupt or unknown-version records read as empty.
 * Thread safety: one nd_mutex_t; backend calls are made without holding it.
 */
#pragma once

#include "set.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SET_RUUVI_SLOTS      8
#define SET_RUUVI_NAME_MAX   23      /**< bytes of UTF-8, without the NUL */
#define SET_RUUVI_REC_LEN    40      /**< stored record size, version 1 */

#define SET_RUUVI_CORR_MAX   20.0    /**< hPa, +/- */
#define SET_RUUVI_TEMP_MIN  (-40.0)  /**< alarm limits, degC */
#define SET_RUUVI_TEMP_MAX    85.0
#define SET_RUUVI_RH_MIN       1.0   /**< alarm limit, % */
#define SET_RUUVI_RH_MAX     100.0

typedef enum { SET_RUUVI_USE_NONE = 0, SET_RUUVI_USE_OUTSIDE = 1, SET_RUUVI_USE_CABIN = 2 } set_ruuvi_use_t;

/** One saved tag. Numbers are stored in steps of 0.1 (humidity limit: 1 %). */
typedef struct {
    bool    used;
    uint8_t mac[6];                        /**< text order */
    char    name[SET_RUUVI_NAME_MAX + 1];
    uint8_t use;                           /**< set_ruuvi_use_t */
    bool    baro;                          /**< this tag is the barometer */
    double  corr_hpa;                      /**< added to the barometer reading, hPa */
    bool    lo_en, hi_en, rh_en;           /**< alarms, all off for a new tag */
    double  lo_c, hi_c;                    /**< degC */
    double  rh_pct;                        /**< % */
} set_ruuvi_tag_t;

/** Zeroed record with the default limits (3 degC, 30 degC, 80 %, correction 0); used = false. */
void set_ruuvi_defaults(set_ruuvi_tag_t *t);
/** Copy a name, cut to SET_RUUVI_NAME_MAX bytes at a UTF-8 character boundary. */
void set_ruuvi_name_cut(char dst[SET_RUUVI_NAME_MAX + 1], const char *src);

/** Empty every slot and clear dirty flags (keeps the backend). Creates the mutex. */
void set_ruuvi_init(void);
/** Use this backend (copied) and read all slots from it. ND_ERR_IO if a read failed. */
nd_err_t set_ruuvi_load(const set_backend_t *be);

/** Copy of a slot (used = false when empty). false only for a bad slot or NULL. */
bool set_ruuvi_get(int slot, set_ruuvi_tag_t *out);
/** Slot holding this MAC, or -1. */
int set_ruuvi_find(const uint8_t mac[6]);
/** Lowest empty slot, or -1. */
int set_ruuvi_first_free(void);

/**
 * Store t in slot (t->used is ignored: the slot becomes used). An empty name
 * becomes "Ruuvi XXXX" (last two MAC bytes); a long one is cut.
 * @param others  optional: bit n set when slot n lost its use or barometer
 * @return ND_OK; ND_ERR_ARG (slot, NULL, zero MAC, unknown use); ND_ERR_RANGE
 *         (a number out of range); ND_ERR_STATE (MAC is in another slot).
 */
nd_err_t set_ruuvi_put(int slot, const set_ruuvi_tag_t *t, uint8_t *others);
/**
 * As put, but the slot is never written to storage (test/demo tags). It stays
 * transient through later puts, until it is cleared.
 */
nd_err_t set_ruuvi_put_transient(int slot, const set_ruuvi_tag_t *t, uint8_t *others);
bool set_ruuvi_is_transient(int slot);

nd_err_t set_ruuvi_clear(int slot);
void     set_ruuvi_clear_all(void);

/** Incremented on every change (put, clear, load, init). */
uint32_t set_ruuvi_generation(void);
bool     set_ruuvi_dirty(void);
/** Same contract as set_flush(). ND_OK when nothing is dirty. Call from an internal-RAM stack only. */
nd_err_t set_ruuvi_flush(nd_time_ms_t now, bool force);

#ifdef __cplusplus
}
#endif
