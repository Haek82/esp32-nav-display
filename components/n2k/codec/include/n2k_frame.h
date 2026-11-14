/**
 * @file n2k_frame.h
 * @brief NMEA 2000 CAN identifier decode/encode and the reassembled message type.
 *
 * Pure C, no platform dependencies.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Maximum payload of one NMEA 2000 message (fast packet: 6 + 31 * 7). */
#define N2K_MAX_PAYLOAD   223

/** Destination address meaning "broadcast / global". */
#define N2K_ADDR_GLOBAL   0xFF
/** Source address used while an address claim is not complete (null address). */
#define N2K_ADDR_NULL     0xFE

/**
 * Decoded 29-bit CAN identifier.
 *
 * PDU1 (PF < 240): the PGN does not contain the PS byte; PS is the
 * destination address and the message is addressed.
 * PDU2 (PF >= 240): PS is the group extension and part of the PGN; the
 * message is broadcast (dest = 0xFF).
 */
typedef struct {
    uint8_t  priority;   /**< 0 (highest) .. 7 */
    uint32_t pgn;        /**< 17-bit PGN (data page + PF + PS for PDU2); the reserved bit is ignored */
    uint8_t  source;     /**< source address */
    uint8_t  dest;       /**< destination address; 0xFF for PDU2 / global */
} n2k_id_t;

/** Decode a 29-bit CAN id (bits above 28 are ignored). */
n2k_id_t n2k_id_decode(uint32_t can_id);

/**
 * Encode an id back to a 29-bit CAN id. For PDU1 PGNs the destination goes
 * into the PS byte; for PDU2 PGNs `dest` is ignored.
 */
uint32_t n2k_id_encode(const n2k_id_t *id);

/** True when the PGN is PDU1 format (addressed, PF < 240). */
bool n2k_pgn_is_pdu1(uint32_t pgn);

/** One complete NMEA 2000 message (single frame or reassembled fast packet). */
typedef struct {
    n2k_id_t     id;
    uint8_t      len;                       /**< payload length, <= N2K_MAX_PAYLOAD */
    uint8_t      data[N2K_MAX_PAYLOAD];
    nd_time_ms_t rx_ms;                     /**< receive time of the last frame */
} n2k_msg_t;

#ifdef __cplusplus
}
#endif
