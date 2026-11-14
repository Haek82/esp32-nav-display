#include "n2k_name.h"

#include <stddef.h>

typedef struct {
    uint16_t    code;
    const char *name;
} mfr_entry_t;

/* Sorted by code. Generated from canboat MANUFACTURER_CODE (see the .inc header). */
static const mfr_entry_t k_mfr[] = {
#include "n2k_mfr_table.inc"
};

n2k_name_t n2k_name_decode(uint64_t raw)
{
    n2k_name_t n;

    n.unique_number     = (uint32_t)(raw & 0x1FFFFFu);
    n.manufacturer_code = (uint16_t)((raw >> 21) & 0x7FFu);
    n.device_instance   = (uint8_t)((((raw >> 35) & 0x1Fu) << 3) | ((raw >> 32) & 0x07u));
    n.device_function   = (uint8_t)((raw >> 40) & 0xFFu);
    n.reserved          = (uint8_t)((raw >> 48) & 0x01u);
    n.device_class      = (uint8_t)((raw >> 49) & 0x7Fu);
    n.system_instance   = (uint8_t)((raw >> 56) & 0x0Fu);
    n.industry_group    = (uint8_t)((raw >> 60) & 0x07u);
    n.arbitrary_address = ((raw >> 63) & 1u) != 0;
    n.raw               = raw;
    return n;
}

uint64_t n2k_name_encode(const n2k_name_t *n)
{
    uint64_t raw = 0;

    raw |= (uint64_t)(n->unique_number & 0x1FFFFFu);
    raw |= (uint64_t)(n->manufacturer_code & 0x7FFu) << 21;
    raw |= (uint64_t)(n->device_instance & 0x07u) << 32;
    raw |= (uint64_t)((n->device_instance >> 3) & 0x1Fu) << 35;
    raw |= (uint64_t)n->device_function << 40;
    raw |= (uint64_t)(n->reserved & 1u) << 48;
    raw |= (uint64_t)(n->device_class & 0x7Fu) << 49;
    raw |= (uint64_t)(n->system_instance & 0x0Fu) << 56;
    raw |= (uint64_t)(n->industry_group & 0x07u) << 60;
    raw |= (uint64_t)(n->arbitrary_address ? 1u : 0u) << 63;
    return raw;
}

uint64_t n2k_name_from_bytes(const uint8_t b[8])
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) {
        v = (v << 8) | b[i];
    }
    return v;
}

void n2k_name_to_bytes(uint64_t raw, uint8_t b[8])
{
    for (int i = 0; i < 8; i++) {
        b[i] = (uint8_t)(raw >> (8 * i));
    }
}

const char *n2k_manufacturer_name(uint16_t code)
{
    size_t lo = 0;
    size_t hi = sizeof(k_mfr) / sizeof(k_mfr[0]);

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (k_mfr[mid].code == code) {
            return k_mfr[mid].name;
        }
        if (k_mfr[mid].code < code) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

const char *n2k_manufacturer_name_or_unknown(uint16_t code)
{
    const char *n = n2k_manufacturer_name(code);
    return n ? n : "Unknown";
}
