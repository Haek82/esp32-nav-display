#include "n2k_encode.h"

#include <math.h>
#include <string.h>

#include "n2k_name.h"

n2k_can_frame_t n2k_frame_make(uint8_t prio, uint32_t pgn, uint8_t src, uint8_t dest,
                               const uint8_t *data, uint8_t len)
{
    n2k_can_frame_t f;
    n2k_id_t id = { .priority = prio, .pgn = pgn, .source = src, .dest = dest };

    memset(&f, 0xFF, sizeof f);
    f.id  = n2k_id_encode(&id);
    f.len = len > 8 ? 8 : len;
    if (data != NULL && f.len > 0) {
        memcpy(f.data, data, f.len);
    }
    return f;
}

size_t n2k_fp_encode(uint8_t prio, uint32_t pgn, uint8_t src, uint8_t dest, uint8_t seq,
                     const uint8_t *payload, size_t len, n2k_can_frame_t *out, size_t max_frames)
{
    if (payload == NULL || out == NULL || len == 0 || len > N2K_MAX_PAYLOAD) {
        return 0;
    }
    size_t frames = len <= 6 ? 1 : 1 + (len - 6 + 6) / 7;
    if (frames > max_frames) {
        return 0;
    }
    size_t pos = 0;
    for (size_t i = 0; i < frames; i++) {
        uint8_t d[8];
        memset(d, 0xFF, sizeof d);
        d[0] = (uint8_t)(((seq & 7u) << 5) | (i & 0x1Fu));
        size_t off, room;
        if (i == 0) {
            d[1] = (uint8_t)len;
            off = 2;
            room = 6;
        } else {
            off = 1;
            room = 7;
        }
        size_t n = len - pos < room ? len - pos : room;
        memcpy(d + off, payload + pos, n);
        pos += n;
        out[i] = n2k_frame_make(prio, pgn, src, dest, d, 8);
    }
    return frames;
}

size_t n2k_enc_iso_request(uint8_t out[3], uint32_t requested_pgn)
{
    out[0] = (uint8_t)(requested_pgn & 0xFF);
    out[1] = (uint8_t)((requested_pgn >> 8) & 0xFF);
    out[2] = (uint8_t)((requested_pgn >> 16) & 0xFF);
    return 3;
}

size_t n2k_enc_address_claim(uint8_t out[8], uint64_t name)
{
    n2k_name_to_bytes(name, out);
    return 8;
}

size_t n2k_enc_heartbeat(uint8_t out[8], uint32_t interval_ms, uint8_t seq,
                         uint8_t ctrl1, uint8_t ctrl2, uint8_t equipment_status)
{
    if (interval_ms > 65532u) {
        interval_ms = 65532u;
    }
    memset(out, 0xFF, 8);
    out[0] = (uint8_t)(interval_ms & 0xFF);
    out[1] = (uint8_t)(interval_ms >> 8);
    out[2] = seq;
    out[3] = (uint8_t)((ctrl1 & 3u) | ((ctrl2 & 3u) << 2) | ((equipment_status & 3u) << 4) | 0xC0u);
    return 8;
}

size_t n2k_enc_iso_ack(uint8_t out[8], uint8_t control, uint32_t pgn)
{
    memset(out, 0xFF, 8);
    out[0] = control;
    out[1] = 0xFF;   /* group function: not applicable */
    out[5] = (uint8_t)(pgn & 0xFF);
    out[6] = (uint8_t)((pgn >> 8) & 0xFF);
    out[7] = (uint8_t)((pgn >> 16) & 0xFF);
    return 8;
}

static void put_str32(uint8_t *dst, const char *s)
{
    size_t l = s != NULL ? strlen(s) : 0;
    if (l > 32) {
        l = 32;
    }
    memset(dst, 0xFF, 32);
    memcpy(dst, s, l);
}

size_t n2k_enc_product_info(uint8_t out[N2K_PRODUCT_INFO_LEN], const n2k_product_info_t *p)
{
    uint32_t ver = isnan(p->n2k_version) ? 0xFFFFu : (uint32_t)(p->n2k_version * 1000.0 + 0.5);
    uint32_t pc  = p->product_code_valid ? p->product_code : 0xFFFFu;

    out[0] = (uint8_t)(ver & 0xFF);
    out[1] = (uint8_t)((ver >> 8) & 0xFF);
    out[2] = (uint8_t)(pc & 0xFF);
    out[3] = (uint8_t)((pc >> 8) & 0xFF);
    put_str32(out + 4,   p->model_id);
    put_str32(out + 36,  p->software_version);
    put_str32(out + 68,  p->model_version);
    put_str32(out + 100, p->serial);
    out[132] = p->certification_level;
    out[133] = p->load_equivalency;
    return N2K_PRODUCT_INFO_LEN;
}

size_t n2k_enc_pgn_list(uint8_t out[N2K_MAX_PAYLOAD], uint8_t function_code, const uint32_t *pgns, size_t n)
{
    size_t max = (N2K_MAX_PAYLOAD - 1) / 3;
    if (n > max) {
        n = max;
    }
    out[0] = function_code;
    for (size_t i = 0; i < n; i++) {
        out[1 + 3 * i] = (uint8_t)(pgns[i] & 0xFF);
        out[2 + 3 * i] = (uint8_t)((pgns[i] >> 8) & 0xFF);
        out[3 + 3 * i] = (uint8_t)((pgns[i] >> 16) & 0xFF);
    }
    return 1 + 3 * n;
}
