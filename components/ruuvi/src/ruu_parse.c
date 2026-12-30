#include "ruu_parse.h"

#include <math.h>
#include <string.h>

#define RUU_FORMAT        5u
#define RUU_PAYLOAD_LEN   24u          /* after the company id */

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

nd_err_t ruu_parse_adv(const uint8_t *mfg, size_t len, ruu_data_t *out)
{
    if (!mfg || !out) return ND_ERR_ARG;
    if (len < 2u + RUU_PAYLOAD_LEN) return ND_ERR_FORMAT;
    if (mfg[0] != (RUU_COMPANY_ID & 0xFFu) || mfg[1] != (RUU_COMPANY_ID >> 8)) {
        return ND_ERR_FORMAT;
    }
    const uint8_t *p = mfg + 2;
    if (p[0] != RUU_FORMAT) return ND_ERR_FORMAT;

    ruu_data_t d;
    d.temp_k = NAN;
    d.rh = NAN;
    d.pressure_pa = NAN;
    d.batt_v = NAN;
    d.tx_dbm = 0;
    d.has_tx_dbm = false;
    d.movement = 0;
    d.has_movement = false;
    d.seq = 0;
    d.has_seq = false;
    memset(d.mac, 0, sizeof d.mac);
    d.has_mac = false;

    /* [1-2] temperature, int16 x 0.005 degC, 0x8000 = n/a */
    uint16_t raw = be16(p + 1);
    if (raw != 0x8000u) {
        int16_t t = (int16_t)raw;
        d.temp_k = (double)t * 0.005 + ND_KELVIN_OFFSET;
    }

    /* [3-4] humidity, uint16 x 0.0025 %, 0xFFFF = n/a */
    raw = be16(p + 3);
    if (raw != 0xFFFFu) {
        d.rh = (double)raw * 0.0025 / 100.0;
    }

    /* [5-6] pressure, uint16 + 50000 Pa, 0xFFFF = n/a */
    raw = be16(p + 5);
    if (raw != 0xFFFFu) {
        d.pressure_pa = (double)raw + 50000.0;
    }

    /* [7-12] acceleration: not used */

    /* [13-14] power: top 11 bits battery mV above 1600 (2047 = n/a),
     *         low 5 bits TX power, -40 + 2 * x dBm (31 = n/a) */
    raw = be16(p + 13);
    uint16_t batt_raw = (uint16_t)(raw >> 5);
    if (batt_raw != 2047u) {
        d.batt_v = (1600.0 + (double)batt_raw) / 1000.0;
    }
    uint16_t tx_raw = raw & 0x1Fu;
    if (tx_raw != 31u) {
        d.tx_dbm = (int8_t)(-40 + 2 * (int)tx_raw);
        d.has_tx_dbm = true;
    }

    /* [15] movement counter, 255 = n/a */
    if (p[15] != 0xFFu) {
        d.movement = p[15];
        d.has_movement = true;
    }

    /* [16-17] sequence, 65535 = n/a */
    raw = be16(p + 16);
    if (raw != 0xFFFFu) {
        d.seq = raw;
        d.has_seq = true;
    }

    /* [18-23] MAC, all 0xFF = n/a */
    bool mac_na = true;
    for (int i = 0; i < 6; i++) {
        if (p[18 + i] != 0xFFu) mac_na = false;
    }
    if (!mac_na) {
        memcpy(d.mac, p + 18, 6);
        d.has_mac = true;
    }

    *out = d;
    return ND_OK;
}

double ruu_dew_point_k(double temp_k, double rh)
{
    if (isnan(temp_k) || isnan(rh) || rh <= 0.0 || rh > 1.0) return NAN;
    const double a = 17.62;
    const double b = 243.12;
    const double t = temp_k - ND_KELVIN_OFFSET;
    const double g = log(rh) + a * t / (b + t);
    const double td = b * g / (a - g);
    return td + ND_KELVIN_OFFSET;
}
