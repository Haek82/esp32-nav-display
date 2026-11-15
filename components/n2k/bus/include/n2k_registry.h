/**
 * @file n2k_registry.h
 * @brief Device registry keyed by 64-bit NAME (SPEC 3.4, F-N2K-2/3/4/7).
 *
 * Pure C, fixed tables, time passed in. The registry index (0..N2K_REG_MAX-1)
 * is the stable device handle: use ND_SRC_N2K(index) as the boat-data source.
 * It does not change when the device changes its bus address.
 *
 * A device heard without an address claim gets a *provisional* entry keyed by
 * its source address. When its claim arrives the same entry is promoted (the
 * index stays). If the claim shows that the NAME already has an entry (the
 * device moved), the provisional entry is dropped and its slot is reused.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nd_events.h"
#include "n2k_name.h"
#include "n2k_pgn.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef N2K_REG_MAX
#define N2K_REG_MAX          64     /**< devices (F-N2K-2) */
#endif
#ifndef N2K_DEV_MAX_PGNS
#define N2K_DEV_MAX_PGNS     40     /**< distinct PGNs remembered per device */
#endif
#define N2K_EXPECTED_MAX     16

#define N2K_SILENT_MS        10000u /**< no message for more than this: silent */
#define N2K_GONE_MS          60000u /**< ... more than this: gone */
#define N2K_RATE_WINDOW_MS   2000u  /**< window of the messages/s figures */
#define N2K_EXPECTED_GRACE_MS 60000u/**< never-heard expected device is reported after this */

typedef enum {
    N2K_DEV_ONLINE = 0,
    N2K_DEV_SILENT,
    N2K_DEV_GONE
} n2k_dev_state_t;

typedef struct {
    uint32_t     pgn;
    uint32_t     count;
    nd_time_ms_t last_ms;
    uint32_t     interval_ms;   /**< time between the last two messages */
    uint32_t     win_count;
    nd_time_ms_t win_start;
    float        rate_hz;
} n2k_dev_pgn_t;

typedef struct {
    bool            used;
    bool            has_name;       /**< false = provisional (no address claim heard yet) */
    bool            is_self;        /**< this display ("THIS") */
    uint64_t        name;
    n2k_name_t      name_info;      /**< decoded NAME (valid when has_name) */
    uint8_t         address;        /**< current address; 254 = none / cannot claim */
    uint8_t         last_addr;      /**< last real address (254 = none yet) */
    uint32_t        address_changes;
    nd_time_ms_t    addr_change_ms;
    nd_time_ms_t    first_heard;
    nd_time_ms_t    last_heard;
    n2k_dev_state_t state;
    uint32_t        msg_count;
    uint32_t        win_count;
    nd_time_ms_t    win_start;
    float           msg_rate_hz;
    bool            has_product;
    n2k_product_info_t product;
    uint8_t         n_pgns;
    bool            pgns_overflow;
    n2k_dev_pgn_t   pgn[N2K_DEV_MAX_PGNS];   /**< sorted by PGN */
    int8_t          expected;       /**< index in the expected list, -1 none */
} n2k_device_t;

/** One installed device that must be on the bus (F-N2K-7). Zero criteria fields are wildcards. */
typedef struct {
    char     label[24];          /**< "GST 43" */
    uint64_t name;               /**< exact NAME, 0 = any */
    uint16_t mfr_code;           /**< manufacturer code, 0 = any */
    char     model_prefix[16];   /**< case-insensitive prefix of the 126996 model id, "" = any */
    bool     critical;           /**< High priority (Orca Core 2) */
} n2k_expected_t;

/**
 * Called when an expected device becomes missing (missing = true, reg_index
 * = the gone device, or -1 if it was never heard) or is back (missing = false).
 */
typedef void (*n2k_expected_fn)(int expected_index, const n2k_expected_t *e, bool missing,
                                int reg_index, nd_time_ms_t now, void *ctx);

typedef struct {
    n2k_device_t     dev[N2K_REG_MAX];
    uint8_t          by_addr[256];   /**< address -> index, 0xFF = none */
    int              count;
    uint32_t         overflow;       /**< devices dropped because the table was full */
    nd_event_sink_fn sink;
    void            *sink_ctx;
    n2k_expected_t   expected[N2K_EXPECTED_MAX];
    bool             exp_missing[N2K_EXPECTED_MAX];
    uint8_t          n_expected;
    nd_time_ms_t     exp_start;
    n2k_expected_fn  exp_cb;
    void            *exp_ctx;
    nd_time_ms_t     last_tick;
} n2k_registry_t;

/** Clear everything. sink may be NULL. */
void n2k_reg_init(n2k_registry_t *r, nd_event_sink_fn sink, void *sink_ctx);

/** A message from `src` with `pgn` was received. Creates a provisional entry if needed. Returns the index or -1. */
int n2k_reg_on_message(n2k_registry_t *r, uint8_t src, uint32_t pgn, nd_time_ms_t now);

/**
 * An address claim (60928) from `src` (254 = cannot claim) with `name`.
 * Merges provisional entries, tracks address changes (ND_EV_N2K_ADDRESS_CHANGED).
 * Returns the index or -1 when the table is full.
 */
int n2k_reg_on_claim(n2k_registry_t *r, uint8_t src, uint64_t name, nd_time_ms_t now);

/** 126996 from `src`. Returns the index or -1. */
int n2k_reg_on_product_info(n2k_registry_t *r, uint8_t src, const n2k_product_info_t *p, nd_time_ms_t now);

/** Mark the entry for our own NAME/address (listed as "THIS"). Returns the index or -1. */
int n2k_reg_set_self(n2k_registry_t *r, uint64_t name, uint8_t address, nd_time_ms_t now);
/** Product info of this display. */
void n2k_reg_set_self_product(n2k_registry_t *r, int idx, const n2k_product_info_t *p);

int  n2k_reg_find_by_addr(const n2k_registry_t *r, uint8_t addr);
int  n2k_reg_find_by_name(const n2k_registry_t *r, uint64_t name);
const n2k_device_t *n2k_reg_get(const n2k_registry_t *r, int idx);
int  n2k_reg_count(const n2k_registry_t *r);

/** Install the expected-device list (F-N2K-7). `now` starts the grace period for never-heard devices. */
void n2k_reg_set_expected(n2k_registry_t *r, const n2k_expected_t *list, int n,
                          n2k_expected_fn cb, void *ctx, nd_time_ms_t now);

/** Update states (online/silent/gone), rates, events and the expected check. Call about once per second. */
void n2k_reg_tick(n2k_registry_t *r, nd_time_ms_t now);

/** Online / silent / gone for a device at `now` (does not modify). */
n2k_dev_state_t n2k_reg_state_at(const n2k_device_t *d, nd_time_ms_t now);

/**
 * "0x05 - sends 127257, 129025... (Orca Core 2?)" (F-N2K-3): a guess from the PGNs
 * a device sends, for devices without product information. Returns the length written.
 */
size_t n2k_reg_guess_text(const n2k_device_t *d, char *buf, size_t n);

/** Just the guessed device type ("Orca Core 2?"), or NULL if the PGN set says nothing. */
const char *n2k_reg_guess_type(const n2k_device_t *d);

#ifdef __cplusplus
}
#endif
