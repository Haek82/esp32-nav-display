/* Streamed ZIP writer (STORED) and CRC-32. See zip_store.h. Pure C, host-tested. */
#include "zip_store.h"

#include <string.h>

#define SIG_LOCAL   0x04034b50u
#define SIG_DESC    0x08074b50u
#define SIG_CENTRAL 0x02014b50u
#define SIG_END     0x06054b50u
#define FLAG_DESC   0x0008u     /* sizes and CRC in a data descriptor after the data */
#define VERSION_20  20u         /* 2.0: STORED, data descriptor */
#define VERSION_MADE_BY 0x0014u /* MS-DOS host, spec 2.0 */
#define EOCD_BYTES  22u

/* ---- CRC-32 -------------------------------------------------------------------------------- */
static uint32_t s_tbl[256];
static bool     s_tbl_ready;

static void crc_init(void)
{
    /* Computed once; a second caller computing the same values is harmless. */
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        s_tbl[i] = c;
    }
    s_tbl_ready = true;
}

uint32_t zip_crc32_update(uint32_t crc, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    if (!s_tbl_ready) {
        crc_init();
    }
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c = s_tbl[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t zip_crc32(const void *data, size_t n)
{
    return zip_crc32_update(0, data, n);
}

/* ---- DOS time ------------------------------------------------------------------------------ */
static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

uint16_t zip_dos_time(int hour, int minute, int second)
{
    hour = clampi(hour, 0, 23);
    minute = clampi(minute, 0, 59);
    second = clampi(second, 0, 59);
    return (uint16_t)((hour << 11) | (minute << 5) | (second / 2));
}

uint16_t zip_dos_date(int year, int month, int day)
{
    year = clampi(year, 1980, 2107);
    month = clampi(month, 1, 12);
    day = clampi(day, 1, 31);
    return (uint16_t)(((year - 1980) << 9) | (month << 5) | day);
}

/* ---- Little-endian output ------------------------------------------------------------------- */
static zip_err_t emit(zip_writer_t *w, const void *p, size_t n)
{
    if (w->err != ZIP_OK) {
        return w->err;
    }
    if (n == 0) {
        return ZIP_OK;
    }
    if (w->sink(w->ctx, p, n) != 0) {
        w->err = ZIP_ERR_SINK;
        return w->err;
    }
    w->written += n;
    return ZIP_OK;
}

static uint8_t *put16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    return b + 2;
}

static uint8_t *put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
    return b + 4;
}

static bool dots_only(const char *p, size_t n)
{
    return (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.');
}

static bool name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n > ZIP_MAX_NAME_LEN) {
        return false;
    }
    size_t seg = 0;                                  /* start of the current path part */
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (c == '/') {
            if (i == seg || dots_only(name + seg, i - seg)) {
                return false;                        /* empty part (leading '/', "//"), "." or ".." */
            }
            seg = i + 1;
            continue;
        }
        bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  c == '.' || c == '-' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return n > seg && !dots_only(name + seg, n - seg);   /* no trailing '/', last part not "." / ".." */
}

/* ---- Writer -------------------------------------------------------------------------------- */
void zip_begin(zip_writer_t *w, zip_sink_fn sink, void *ctx)
{
    memset(w, 0, sizeof *w);
    w->sink = sink;
    w->ctx = ctx;
    w->err = ZIP_OK;
}

zip_err_t zip_file_begin(zip_writer_t *w, const char *name, uint16_t dos_time, uint16_t dos_date)
{
    if (w->err != ZIP_OK) {
        return w->err;
    }
    if (w->open) {
        return (w->err = ZIP_ERR_STATE);
    }
    if (w->n >= ZIP_MAX_ENTRIES) {
        return (w->err = ZIP_ERR_TOO_MANY);
    }
    if (!name_ok(name)) {
        return (w->err = ZIP_ERR_NAME);
    }
    size_t nl = strlen(name);
    /* local header (30) + name + descriptor (16) + central header (46) + name, plus the data */
    if (w->written + 30 + nl + 16 + 46 + nl + EOCD_BYTES > ZIP_MAX_BYTES) {
        return (w->err = ZIP_ERR_TOO_BIG);
    }

    memset(&w->cur, 0, sizeof w->cur);
    strcpy(w->cur.name, name);
    w->cur.dos_time = dos_time;
    w->cur.dos_date = dos_date;
    w->cur.offset = (uint32_t)w->written;

    uint8_t h[30];
    uint8_t *p = h;
    p = put32(p, SIG_LOCAL);
    p = put16(p, VERSION_20);
    p = put16(p, FLAG_DESC);
    p = put16(p, 0);                 /* method: STORED */
    p = put16(p, dos_time);
    p = put16(p, dos_date);
    p = put32(p, 0);                 /* CRC: in the descriptor */
    p = put32(p, 0);                 /* compressed size: in the descriptor */
    p = put32(p, 0);                 /* uncompressed size: in the descriptor */
    p = put16(p, (uint16_t)nl);
    p = put16(p, 0);                 /* extra length */
    zip_err_t e = emit(w, h, sizeof h);
    if (e == ZIP_OK) {
        e = emit(w, name, nl);
    }
    w->open = (e == ZIP_OK);
    return e;
}

zip_err_t zip_file_data(zip_writer_t *w, const void *data, size_t n)
{
    if (w->err != ZIP_OK) {
        return w->err;
    }
    if (!w->open) {
        return (w->err = ZIP_ERR_STATE);
    }
    if (w->written + n > ZIP_MAX_BYTES) {
        return (w->err = ZIP_ERR_TOO_BIG);
    }
    w->cur.crc = zip_crc32_update(w->cur.crc, data, n);
    w->cur.size += (uint32_t)n;
    return emit(w, data, n);
}

zip_err_t zip_file_end(zip_writer_t *w)
{
    if (w->err != ZIP_OK) {
        return w->err;
    }
    if (!w->open) {
        return (w->err = ZIP_ERR_STATE);
    }
    uint8_t d[16];
    uint8_t *p = d;
    p = put32(p, SIG_DESC);
    p = put32(p, w->cur.crc);
    p = put32(p, w->cur.size);       /* compressed = uncompressed (STORED) */
    p = put32(p, w->cur.size);
    zip_err_t e = emit(w, d, sizeof d);
    if (e != ZIP_OK) {
        return e;
    }
    w->ent[w->n++] = w->cur;
    w->open = false;
    return ZIP_OK;
}

zip_err_t zip_finish(zip_writer_t *w)
{
    if (w->err != ZIP_OK) {
        return w->err;
    }
    if (w->open) {
        return (w->err = ZIP_ERR_STATE);
    }
    uint64_t cd_start = w->written;
    for (uint16_t i = 0; i < w->n; i++) {
        const zip_entry_t *en = &w->ent[i];
        size_t nl = strlen(en->name);
        uint8_t h[46];
        uint8_t *p = h;
        p = put32(p, SIG_CENTRAL);
        p = put16(p, VERSION_MADE_BY);
        p = put16(p, VERSION_20);
        p = put16(p, FLAG_DESC);
        p = put16(p, 0);             /* method: STORED */
        p = put16(p, en->dos_time);
        p = put16(p, en->dos_date);
        p = put32(p, en->crc);
        p = put32(p, en->size);
        p = put32(p, en->size);
        p = put16(p, (uint16_t)nl);
        p = put16(p, 0);             /* extra */
        p = put16(p, 0);             /* comment */
        p = put16(p, 0);             /* disk number */
        p = put16(p, 0);             /* internal attributes */
        p = put32(p, 0);             /* external attributes */
        p = put32(p, en->offset);
        zip_err_t e = emit(w, h, sizeof h);
        if (e == ZIP_OK) {
            e = emit(w, en->name, nl);
        }
        if (e != ZIP_OK) {
            return e;
        }
    }
    uint64_t cd_size = w->written - cd_start;
    uint8_t x[EOCD_BYTES];
    uint8_t *p = x;
    p = put32(p, SIG_END);
    p = put16(p, 0);                 /* this disk */
    p = put16(p, 0);                 /* disk with the central directory */
    p = put16(p, w->n);              /* entries on this disk */
    p = put16(p, w->n);              /* entries in total */
    p = put32(p, (uint32_t)cd_size);
    p = put32(p, (uint32_t)cd_start);
    p = put16(p, 0);                 /* comment length */
    return emit(w, x, sizeof x);
}

/* ---- Size prediction ----------------------------------------------------------------------- */
uint64_t zip_expected_size(size_t count, const char *const *names, const uint64_t *sizes)
{
    uint64_t total = EOCD_BYTES;
    for (size_t i = 0; i < count; i++) {
        uint64_t nl = strlen(names[i]);
        total += 30 + nl + sizes[i] + 16 + 46 + nl;
    }
    return total;
}
