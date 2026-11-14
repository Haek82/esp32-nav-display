/**
 * @file vic_aes128.h
 * @brief Small portable AES-128 (encrypt only) and the Victron CTR mode.
 *
 * Not constant-time; it is meant for decoding public BLE advertisements
 * with a user-supplied key on a display, not for protecting secrets.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Expanded key schedule. Caller-provided storage, no heap. */
typedef struct {
    uint8_t rk[176];
} vic_aes128_t;

/** Expand a 16-byte key. */
void vic_aes128_init(vic_aes128_t *ctx, const uint8_t key[16]);

/** Encrypt one 16-byte block (in and out may alias). */
void vic_aes128_encrypt_block(const vic_aes128_t *ctx, const uint8_t in[16], uint8_t out[16]);

/**
 * AES-128-CTR as used by Victron Instant Readout: the initial counter block
 * is the 16-bit nonce (advertisement IV, little endian) in bytes 0..1 and
 * zero elsewhere; the block is treated as a 128-bit little-endian counter
 * (as in keshavdv/victron-ble). Encrypt and decrypt are the same operation.
 * in and out may alias.
 */
void vic_aes128_ctr_victron(const uint8_t key[16], uint16_t iv,
                            const uint8_t *in, uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif
