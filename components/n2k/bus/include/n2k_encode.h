/**
 * @file n2k_encode.h
 * @brief Encoders for the frames this display transmits (address claim, ISO
 *        request / acknowledge, heartbeat, product information, PGN lists)
 *        and the fast-packet splitter.
 *
 * Pure C. Payload layouts follow canboat 9.2.0 and match the codec decoders.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "n2k_pgn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define N2K_PGN_ISO_ACK        59392u
#define N2K_PGN_ISO_REQUEST    59904u
#define N2K_PGN_ADDRESS_CLAIM  60928u
#define N2K_PGN_PGN_LIST       126464u
#define N2K_PGN_HEARTBEAT      126993u
#define N2K_PGN_PRODUCT_INFO   126996u

/** Payload length of 126996. */
#define N2K_PRODUCT_INFO_LEN   134

/** One classic CAN frame with a 29-bit id. */
typedef struct {
    uint32_t id;
    uint8_t  len;
    uint8_t  data[8];
} n2k_can_frame_t;

/** Build a single frame (len <= 8, missing bytes are not padded). */
n2k_can_frame_t n2k_frame_make(uint8_t prio, uint32_t pgn, uint8_t src, uint8_t dest,
                               const uint8_t *data, uint8_t len);

/**
 * Split a payload into fast-packet frames.
 * @return number of frames written, 0 if len is 0 / > 223 or out is too small.
 */
size_t n2k_fp_encode(uint8_t prio, uint32_t pgn, uint8_t src, uint8_t dest, uint8_t seq,
                     const uint8_t *payload, size_t len, n2k_can_frame_t *out, size_t max_frames);

/** 59904 payload (3 bytes). Returns 3. */
size_t n2k_enc_iso_request(uint8_t out[3], uint32_t requested_pgn);
/** 60928 payload (8 bytes). */
size_t n2k_enc_address_claim(uint8_t out[8], uint64_t name);
/** 126993 payload (8 bytes). interval_ms <= 65532. */
size_t n2k_enc_heartbeat(uint8_t out[8], uint32_t interval_ms, uint8_t seq,
                         uint8_t ctrl1, uint8_t ctrl2, uint8_t equipment_status);
/** 59392 ISO Acknowledgement (8 bytes). control: 0 ACK, 1 NAK, 2 access denied, 3 busy. */
size_t n2k_enc_iso_ack(uint8_t out[8], uint8_t control, uint32_t pgn);
/** 126996 payload (134 bytes). Strings padded with 0xFF. */
size_t n2k_enc_product_info(uint8_t out[N2K_PRODUCT_INFO_LEN], const n2k_product_info_t *p);
/** 126464 payload: function code (0 transmit list, 1 receive list) + 3 bytes per PGN. Returns length (<= 223). */
size_t n2k_enc_pgn_list(uint8_t out[N2K_MAX_PAYLOAD], uint8_t function_code, const uint32_t *pgns, size_t n);

#ifdef __cplusplus
}
#endif
