/**
 * @file vic_parse.c
 * @brief Victron Instant Readout record decoding.
 *
 * Sources: Victron "Extra manufacturer data" (wiki, 2022-12-14) and
 * keshavdv/victron-ble (see README.md). Bit fields are packed LSB first.
 */
#include "vic_parse.h"

#include <string.h>

#include "vic_aes128.h"

#define HDR_LEN        10   /* bytes before the encrypted payload */
#define MAX_PAYLOAD    16   /* one AES block; all supported records fit */

/* Minimum payload bytes (after key-check byte) per record. */
#define NEED_BMV       15   /* 118 bits */
#define NEED_CHARGER   13   /* 104 bits */
#define NEED_ORION     14   /* 112 bits */

/** Read n (<= 32) bits starting at bit position pos, LSB first. */
static uint32_t rd(const uint8_t *b, unsigned pos, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned p = pos + i;
        v |= (uint32_t)((b[p >> 3] >> (p & 7)) & 1u) << i;
    }
    return v;
}

static int32_t sext(uint32_t v, unsigned n)
{
    return (v & (1u << (n - 1))) ? (int32_t)v - (int32_t)(1u << n) : (int32_t)v;
}

static double scaled_u(uint32_t raw, uint32_t na, double scale)
{
    return raw == na ? (double)NAN : (double)raw * scale;
}

static void decode_bmv(const uint8_t *p, vic_bmv_t *o)
{
    uint32_t ttg = rd(p, 0, 16);
    uint32_t v = rd(p, 16, 16);
    uint32_t aux = rd(p, 48, 16);
    uint32_t cur = rd(p, 66, 22);
    uint32_t cah = rd(p, 88, 20);
    uint32_t soc = rd(p, 108, 10);

    o->ttg_s = ttg == 0xFFFF ? (double)NAN : (double)ttg * 60.0;
    o->voltage_v = v == 0x7FFF ? (double)NAN : (double)sext(v, 16) * 0.01;
    o->alarm = (uint16_t)rd(p, 32, 16);
    o->aux_mode = (vic_aux_mode_t)rd(p, 64, 2);
    o->starter_v = o->midpoint_v = o->temperature_k = (double)NAN;
    switch (o->aux_mode) {
    case VIC_AUX_STARTER_VOLTAGE:  o->starter_v = (double)sext(aux, 16) * 0.01; break;
    case VIC_AUX_MIDPOINT_VOLTAGE: o->midpoint_v = (double)aux * 0.01; break;
    case VIC_AUX_TEMPERATURE:      o->temperature_k = (double)aux * 0.01; break;
    default: break;
    }
    o->current_a = cur == 0x3FFFFF ? (double)NAN : (double)sext(cur, 22) * 0.001;
    o->consumed_ah = cah == 0xFFFFF ? (double)NAN : -(double)cah * 0.1;
    o->soc_pct = soc == 0x3FF ? (double)NAN : (double)soc * 0.1;
}

static void decode_charger(const uint8_t *p, vic_charger_t *o)
{
    uint32_t t, ac;
    o->state = (uint8_t)rd(p, 0, 8);
    o->error = (uint8_t)rd(p, 8, 8);
    for (unsigned i = 0; i < 3; i++) {
        o->batt_v[i] = scaled_u(rd(p, 16 + 24 * i, 13), 0x1FFF, 0.01);
        o->batt_a[i] = scaled_u(rd(p, 29 + 24 * i, 11), 0x7FF, 0.1);
    }
    t = rd(p, 88, 7);
    ac = rd(p, 95, 9);
    o->temperature_k = t == 0x7F ? (double)NAN : (double)t - 40.0 + ND_KELVIN_OFFSET;
    o->ac_a = scaled_u(ac, 0x1FF, 0.1);
}

static void decode_orion(const uint8_t *p, vic_orion_t *o)
{
    o->state = (uint8_t)rd(p, 0, 8);
    o->error = (uint8_t)rd(p, 8, 8);
    o->output_v = scaled_u(rd(p, 16, 16), 0xFFFF, 0.01);
    o->output_a = scaled_u(rd(p, 32, 16), 0xFFFF, 0.1);
    o->input_v = scaled_u(rd(p, 48, 16), 0xFFFF, 0.01);
    o->input_a = scaled_u(rd(p, 64, 16), 0xFFFF, 0.1);
    o->off_reason = rd(p, 80, 32);
}

nd_err_t vic_parse_adv(const uint8_t *m, size_t len, const uint8_t key[16], vic_record_t *out)
{
    uint8_t plain[MAX_PAYLOAD];
    uint8_t cipher[MAX_PAYLOAD] = {0};
    size_t need;
    size_t avail;
    uint8_t rtype;
    uint16_t iv;

    if (!m || !key || !out) {
        return ND_ERR_ARG;
    }
    if (len < HDR_LEN || (uint16_t)(m[0] | (m[1] << 8)) != VIC_COMPANY_ID || m[2] != 0x10) {
        return ND_ERR_FORMAT;
    }
    rtype = m[6];
    switch (rtype) {
    case VIC_REC_BATTERY_MONITOR: need = NEED_BMV; break;
    case VIC_REC_AC_CHARGER:      need = NEED_CHARGER; break;
    case VIC_REC_ORION_XS:        need = NEED_ORION; break;
    default: return ND_ERR_FORMAT;
    }
    avail = len - HDR_LEN;
    if (avail < need) {
        return ND_ERR_FORMAT;
    }
    if (m[9] != key[0]) {
        return ND_ERR_STATE;
    }
    iv = (uint16_t)(m[7] | (m[8] << 8));
    if (avail > MAX_PAYLOAD) {
        avail = MAX_PAYLOAD;   /* records may grow; extra bytes are ignored */
    }
    memcpy(cipher, &m[HDR_LEN], avail);
    vic_aes128_ctr_victron(key, iv, cipher, plain, MAX_PAYLOAD);

    memset(out, 0, sizeof *out);
    out->type = (vic_rec_type_t)rtype;
    out->model_id = (uint16_t)(m[4] | (m[5] << 8));
    out->iv = iv;
    switch (rtype) {
    case VIC_REC_BATTERY_MONITOR: decode_bmv(plain, &out->u.bmv); break;
    case VIC_REC_AC_CHARGER:      decode_charger(plain, &out->u.charger); break;
    default:                      decode_orion(plain, &out->u.orion); break;
    }
    memset(plain, 0, sizeof plain);
    memset(cipher, 0, sizeof cipher);
    return ND_OK;
}
