/**
 * @file n2k_node.h
 * @brief This display as an NMEA 2000 node: ISO address claim state machine,
 *        ISO request responses, heartbeat, "ask everyone" requests (SPEC 4.1, F-N2K-3).
 *
 * Pure C. Frames leave through a transmit callback. NF-8: in listen-only mode
 * no function of this module ever calls the callback (single choke point
 * node_send(); blocked attempts are only counted).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "nd_types.h"
#include "n2k_encode.h"

#ifdef __cplusplus
extern "C" {
#endif

#define N2K_CLAIM_WAIT_MS   250u    /**< wait for a conflicting claim before using the address */
#define N2K_HEARTBEAT_MS    60000u

/** Transmit one frame. Returns false if it could not be queued. Must not block. */
typedef bool (*n2k_tx_fn)(const n2k_can_frame_t *f, void *ctx);

typedef enum {
    N2K_NODE_OFF = 0,      /**< normal mode, not started */
    N2K_NODE_CLAIMING,     /**< claim sent, waiting N2K_CLAIM_WAIT_MS */
    N2K_NODE_CLAIMED,      /**< address in use */
    N2K_NODE_CANNOT_CLAIM, /**< lost and no free address / not arbitrary-capable */
    N2K_NODE_LISTEN_ONLY   /**< never transmits */
} n2k_node_state_t;

typedef struct {
    bool     listen_only;
    uint8_t  preferred_address;     /**< 128..247 */
    bool     arbitrary_address;     /**< may move to another address after a conflict */
    uint32_t unique_number;         /**< 21 bit, per unit */
    uint16_t manufacturer_code;     /**< 11 bit; see README (default 2047, unregistered) */
    uint8_t  device_instance;
    uint8_t  system_instance;
    uint8_t  device_class;          /**< 120 = Display */
    uint8_t  device_function;       /**< 130 */
    bool     request_all_on_claim;  /**< F-N2K-3: ask everyone once the address is ours */
    uint32_t heartbeat_ms;
    n2k_product_info_t product;     /**< answer to 126996 requests */
} n2k_node_config_t;

typedef struct {
    n2k_node_config_t cfg;
    n2k_tx_fn         tx;
    void             *tx_ctx;
    n2k_node_state_t  state;
    uint8_t           address;      /**< 254 while none */
    uint64_t          name;
    nd_time_ms_t      claim_ms;
    nd_time_ms_t      hb_next;
    uint8_t           hb_seq;
    uint8_t           fp_seq;
    uint8_t           used[32];     /**< addresses seen in claims of others */
    uint32_t          tx_frames;
    uint32_t          tx_failed;
    uint32_t          tx_blocked;   /**< attempts suppressed by listen-only (never sent) */
    uint32_t          conflicts;
    uint32_t          address_moves;
} n2k_node_t;

/** Defaults per SPEC 4.1: marine, class 120 Display, function 130, address 0x80. */
void n2k_node_config_default(n2k_node_config_t *cfg);

/** Build the NAME for a config (industry group 4). */
uint64_t n2k_node_name(const n2k_node_config_t *cfg);

void n2k_node_init(n2k_node_t *n, const n2k_node_config_t *cfg, n2k_tx_fn tx, void *tx_ctx);

/** Switch mode at run time. Entering listen-only drops the claim; leaving it needs n2k_node_start(). */
void n2k_node_set_listen_only(n2k_node_t *n, bool listen_only);

/** Send the first claim. ND_ERR_STATE in listen-only mode (nothing is sent). */
nd_err_t n2k_node_start(n2k_node_t *n, nd_time_ms_t now);

/** Timers: end of the claim wait, heartbeat. Call at 10 Hz or faster. */
void n2k_node_tick(n2k_node_t *n, nd_time_ms_t now);

/** Another node's address claim (src 254 = cannot claim). */
void n2k_node_on_claim(n2k_node_t *n, uint8_t src, uint64_t name, nd_time_ms_t now);

/** An ISO request (59904) from `src` to `dest` for `pgn`. */
void n2k_node_on_request(n2k_node_t *n, uint8_t src, uint8_t dest, uint32_t pgn, nd_time_ms_t now);

/** Ask everyone: request 60928 and 126996 to address 255. ND_ERR_STATE unless claimed. */
nd_err_t n2k_node_request_all(n2k_node_t *n, nd_time_ms_t now);
/** Ask one device (dest) or everyone (255) for one PGN. */
nd_err_t n2k_node_request(n2k_node_t *n, uint8_t dest, uint32_t pgn, nd_time_ms_t now);

static inline n2k_node_state_t n2k_node_state(const n2k_node_t *n) { return n->state; }
static inline uint8_t         n2k_node_address(const n2k_node_t *n) { return n->address; }

#ifdef __cplusplus
}
#endif
