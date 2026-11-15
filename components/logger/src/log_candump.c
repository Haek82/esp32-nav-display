#include "log_candump.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

size_t log_candump_format(const log_can_frame_t *fr, const char *iface, char *buf, size_t cap)
{
    if (!fr || !iface || !buf || fr->dlc > 8 || (fr->ext ? fr->id > 0x1FFFFFFFu : fr->id > 0x7FFu)) {
        return 0;
    }
    int n = snprintf(buf, cap, "(%" PRIu64 ".%06u) %s ", fr->t_us / 1000000u,
                     (unsigned)(fr->t_us % 1000000u), iface);
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    size_t len = (size_t)n;
    int m = fr->ext ? snprintf(buf + len, cap - len, "%08" PRIX32 "#", fr->id)
                    : snprintf(buf + len, cap - len, "%03" PRIX32 "#", fr->id);
    if (m < 0 || len + (size_t)m >= cap) {
        return 0;
    }
    len += (size_t)m;
    if (len + 2u * fr->dlc + 2 > cap) {
        return 0;
    }
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < fr->dlc; i++) {
        buf[len++] = hex[fr->data[i] >> 4];
        buf[len++] = hex[fr->data[i] & 15];
    }
    buf[len++] = '\n';
    buf[len] = '\0';
    return len;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

nd_err_t log_candump_parse(const char *line, size_t len, log_can_frame_t *out,
                           char *iface, size_t iface_cap)
{
    if (!line || !out) {
        return ND_ERR_ARG;
    }
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
        len--;
    }
    if (len == 0) {
        return ND_ERR_INCOMPLETE;
    }
    size_t i = 0;
    if (line[i++] != '(') {
        return ND_ERR_FORMAT;
    }
    uint64_t sec = 0, usec = 0;
    size_t d = 0;
    while (i < len && line[i] >= '0' && line[i] <= '9') {
        sec = sec * 10 + (uint64_t)(line[i++] - '0');
        if (++d > 12) {
            return ND_ERR_FORMAT;
        }
    }
    if (d == 0 || i >= len || line[i++] != '.') {
        return ND_ERR_FORMAT;
    }
    d = 0;
    while (i < len && line[i] >= '0' && line[i] <= '9') {
        usec = usec * 10 + (uint64_t)(line[i++] - '0');
        d++;
    }
    if (d != 6 || i >= len || line[i++] != ')' || i >= len || line[i++] != ' ') {
        return ND_ERR_FORMAT;
    }
    size_t is = i;
    while (i < len && line[i] != ' ') {
        i++;
    }
    if (i == is || i >= len) {
        return ND_ERR_FORMAT;
    }
    if (iface && iface_cap) {
        size_t n = i - is;
        if (n >= iface_cap) {
            return ND_ERR_FORMAT;
        }
        memcpy(iface, line + is, n);
        iface[n] = '\0';
    }
    i++;
    uint32_t id = 0;
    d = 0;
    while (i < len && hexval(line[i]) >= 0) {
        id = (id << 4) | (uint32_t)hexval(line[i++]);
        if (++d > 8) {
            return ND_ERR_FORMAT;
        }
    }
    if (i >= len || line[i++] != '#' || !(d == 3 || d == 8)) {
        return ND_ERR_FORMAT;
    }
    bool ext = (d == 8);
    if ((ext && id > 0x1FFFFFFFu) || (!ext && id > 0x7FFu)) {
        return ND_ERR_FORMAT;
    }
    size_t nhex = len - i;
    if ((nhex & 1u) || nhex > 16) {
        return ND_ERR_FORMAT;
    }
    log_can_frame_t fr;
    memset(&fr, 0, sizeof fr);
    for (size_t k = 0; k < nhex / 2; k++) {
        int hi = hexval(line[i + 2 * k]), lo = hexval(line[i + 2 * k + 1]);
        if (hi < 0 || lo < 0) {
            return ND_ERR_FORMAT;
        }
        fr.data[k] = (uint8_t)(hi << 4 | lo);
    }
    fr.dlc = (uint8_t)(nhex / 2);
    fr.id = id;
    fr.ext = ext;
    fr.t_us = sec * 1000000u + usec;
    *out = fr;
    return ND_OK;
}
