#include "set.h"
#include "set_ruuvi.h"
#include "nd_port.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---- Table ------------------------------------------------------------------- */
#define T_F(id, key, def, mn, mx, unit, desc) \
    [SET_##id] = { key, desc, unit, SET_T_FLOAT, false, 0, (def), (mn), (mx), NULL },
#define T_I(id, key, def, mn, mx, unit, desc) \
    [SET_##id] = { key, desc, unit, SET_T_INT, false, 0, (def), (mn), (mx), NULL },
#define T_B(id, key, def, desc) \
    [SET_##id] = { key, desc, "", SET_T_BOOL, false, 0, (def) ? 1.0 : 0.0, 0, 1, NULL },
#define T_E(id, key, def, count, desc) \
    [SET_##id] = { key, desc, "", SET_T_ENUM, false, 0, (def), 0, (count) - 1, NULL },
#define T_S(id, key, def, maxlen, desc) \
    [SET_##id] = { key, desc, "", SET_T_STRING, false, (maxlen), 0, 0, (maxlen), def },
#define T_X(id, key, len, secret, desc) \
    [SET_##id] = { key, desc, "", SET_T_BLOB, (secret), (len), 0, 0, (len), NULL },

static const set_def_t s_def[SET_COUNT] = {
    SET_LIST(T_F, T_I, T_B, T_E, T_S, T_X)
};

const set_def_t *set_def(set_id_t id)
{
    return ((int)id >= 0 && (int)id < (int)SET_COUNT) ? &s_def[id] : NULL;
}

set_id_t set_id_from_key(const char *key)
{
    if (key) {
        for (int i = 0; i < (int)SET_COUNT; i++) {
            if (strcmp(s_def[i].key, key) == 0) {
                return (set_id_t)i;
            }
        }
    }
    return SET_COUNT;
}

/* ---- State ------------------------------------------------------------------- */
typedef struct {
    union {
        double  num;                       /* bool, int, enum, float */
        char    str[SET_STR_MAX + 1];
        uint8_t blob[SET_BLOB_MAX];
    } u;
} set_val_t;

static nd_mutex_t   *s_mx;
static set_val_t     s_val[SET_COUNT];
static bool          s_dirty[SET_COUNT];
static unsigned      s_ndirty;
static uint32_t      s_gen;
static set_backend_t s_be;
static bool          s_have_be;
static bool          s_flushed_once;
static nd_time_ms_t  s_last_flush;

static bool is_numeric(set_type_t t)
{
    return t == SET_T_BOOL || t == SET_T_INT || t == SET_T_FLOAT || t == SET_T_ENUM;
}

static void set_default(set_id_t id)
{
    const set_def_t *d = &s_def[id];
    memset(&s_val[id], 0, sizeof s_val[id]);
    if (is_numeric(d->type)) {
        s_val[id].u.num = d->def;
    } else if (d->type == SET_T_STRING) {
        strncpy(s_val[id].u.str, d->def_str ? d->def_str : "", SET_STR_MAX);
    }
}

static void mark_dirty(set_id_t id)
{
    if (!s_dirty[id]) {
        s_dirty[id] = true;
        s_ndirty++;
    }
    s_gen++;
}

static void clear_dirty(set_id_t id)
{
    if (s_dirty[id]) {
        s_dirty[id] = false;
        s_ndirty--;
    }
}

static bool num_ok(const set_def_t *d, double v)
{
    if (!isfinite(v)) {
        return false;
    }
    if (d->type != SET_T_FLOAT && v != floor(v)) {
        return false;
    }
    return v >= d->min && v <= d->max;
}

void set_init(void)
{
    if (!s_mx) {
        s_mx = nd_mutex_create();
    }
    nd_mutex_lock(s_mx);
    for (int i = 0; i < (int)SET_COUNT; i++) {
        set_default((set_id_t)i);
        s_dirty[i] = false;
    }
    s_ndirty = 0;
    s_gen++;
    s_flushed_once = false;
    s_last_flush = 0;
    nd_mutex_unlock(s_mx);
}

void set_set_backend(const set_backend_t *be)
{
    nd_mutex_lock(s_mx);
    if (be) {
        s_be = *be;
        s_have_be = true;
    } else {
        memset(&s_be, 0, sizeof s_be);
        s_have_be = false;
    }
    nd_mutex_unlock(s_mx);
}

/* ---- Serialization -------------------------------------------------------------- */
/* bool: 1 byte; int/enum: int32; float: double; string: chars + NUL; blob: len bytes.
 * Encoded size never exceeds 32 bytes. */
static size_t encode(set_id_t id, uint8_t out[SET_STR_MAX + 1])
{
    const set_def_t *d = &s_def[id];
    const set_val_t *v = &s_val[id];
    switch (d->type) {
    case SET_T_BOOL:
        out[0] = v->u.num != 0.0;
        return 1;
    case SET_T_INT:
    case SET_T_ENUM: {
        int32_t i = (int32_t)v->u.num;
        memcpy(out, &i, sizeof i);
        return sizeof i;
    }
    case SET_T_FLOAT:
        memcpy(out, &v->u.num, sizeof v->u.num);
        return sizeof v->u.num;
    case SET_T_STRING: {
        size_t n = strlen(v->u.str);
        memcpy(out, v->u.str, n + 1);
        return n + 1;
    }
    case SET_T_BLOB:
        memcpy(out, v->u.blob, d->len);
        return d->len;
    }
    return 0;
}

/* Returns false if the stored bytes are malformed or out of range. */
static bool decode(set_id_t id, const uint8_t *in, size_t n, set_val_t *out)
{
    const set_def_t *d = &s_def[id];
    memset(out, 0, sizeof *out);
    switch (d->type) {
    case SET_T_BOOL:
        if (n != 1 || in[0] > 1) {
            return false;
        }
        out->u.num = in[0];
        return true;
    case SET_T_INT:
    case SET_T_ENUM: {
        int32_t i;
        if (n != sizeof i) {
            return false;
        }
        memcpy(&i, in, sizeof i);
        if (!num_ok(d, (double)i)) {
            return false;
        }
        out->u.num = i;
        return true;
    }
    case SET_T_FLOAT: {
        double x;
        if (n != sizeof x) {
            return false;
        }
        memcpy(&x, in, sizeof x);
        if (!num_ok(d, x)) {
            return false;
        }
        out->u.num = x;
        return true;
    }
    case SET_T_STRING:
        if (n < 1 || n > (size_t)d->len + 1 || in[n - 1] != 0) {
            return false;
        }
        memcpy(out->u.str, in, n);
        return true;
    case SET_T_BLOB:
        if (n != d->len) {
            return false;
        }
        memcpy(out->u.blob, in, n);
        return true;
    }
    return false;
}

nd_err_t set_load(void)
{
    set_backend_t be;
    nd_mutex_lock(s_mx);
    be = s_be;
    bool have = s_have_be;
    nd_mutex_unlock(s_mx);
    if (!have || !be.read) {
        return ND_ERR_ARG;
    }

    nd_err_t result = ND_OK;
    for (int i = 0; i < (int)SET_COUNT; i++) {
        uint8_t buf[SET_STR_MAX + 1];
        size_t len = 0;
        nd_err_t e = be.read(be.ctx, s_def[i].key, buf, sizeof buf, &len);
        if (e != ND_OK && e != ND_ERR_NOT_FOUND) {
            result = ND_ERR_IO;             /* keep the current value */
            continue;
        }
        set_val_t nv;
        bool ok = e == ND_OK && len <= sizeof buf && decode((set_id_t)i, buf, len, &nv);
        nd_mutex_lock(s_mx);
        if (ok) {
            s_val[i] = nv;
        } else {
            set_default((set_id_t)i);       /* corrupt or out of range */
        }
        clear_dirty((set_id_t)i);
        nd_mutex_unlock(s_mx);
    }
    nd_mutex_lock(s_mx);
    s_gen++;
    nd_mutex_unlock(s_mx);
    return result;
}

/* ---- Getters ---------------------------------------------------------------------- */
static bool valid_id(set_id_t id)
{
    return (int)id >= 0 && (int)id < (int)SET_COUNT;
}

double set_get_f(set_id_t id)
{
    double r = 0.0;
    if (valid_id(id) && is_numeric(s_def[id].type)) {
        nd_mutex_lock(s_mx);
        r = s_val[id].u.num;
        nd_mutex_unlock(s_mx);
    }
    return r;
}

int32_t set_get_i(set_id_t id)
{
    return (int32_t)set_get_f(id);
}

bool set_get_b(set_id_t id)
{
    return set_get_f(id) != 0.0;
}

nd_err_t set_get_str(set_id_t id, char *out, size_t cap)
{
    if (!valid_id(id) || !out || cap == 0 || s_def[id].type != SET_T_STRING) {
        return ND_ERR_ARG;
    }
    nd_mutex_lock(s_mx);
    strncpy(out, s_val[id].u.str, cap - 1);
    out[cap - 1] = '\0';
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

nd_err_t set_get_blob(set_id_t id, uint8_t *out, size_t cap)
{
    if (!valid_id(id) || !out || s_def[id].type != SET_T_BLOB || cap < s_def[id].len) {
        return ND_ERR_ARG;
    }
    nd_mutex_lock(s_mx);
    memcpy(out, s_val[id].u.blob, s_def[id].len);
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

/* ---- Put -------------------------------------------------------------------------- */
static nd_err_t put_num(set_id_t id, bool (*type_ok)(set_type_t), double v)
{
    if (!valid_id(id) || !type_ok(s_def[id].type)) {
        return ND_ERR_ARG;
    }
    if (!num_ok(&s_def[id], v)) {
        return ND_ERR_RANGE;
    }
    nd_mutex_lock(s_mx);
    if (s_val[id].u.num != v) {
        s_val[id].u.num = v;
        mark_dirty(id);
    }
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

static bool ty_float(set_type_t t) { return t == SET_T_FLOAT; }
static bool ty_int(set_type_t t)   { return t == SET_T_INT || t == SET_T_ENUM; }
static bool ty_bool(set_type_t t)  { return t == SET_T_BOOL; }

nd_err_t set_put_f(set_id_t id, double v)  { return put_num(id, ty_float, v); }
nd_err_t set_put_i(set_id_t id, int32_t v) { return put_num(id, ty_int, (double)v); }
nd_err_t set_put_b(set_id_t id, bool v)    { return put_num(id, ty_bool, v ? 1.0 : 0.0); }

nd_err_t set_put_str(set_id_t id, const char *s)
{
    if (!valid_id(id) || !s || s_def[id].type != SET_T_STRING) {
        return ND_ERR_ARG;
    }
    if (strlen(s) > s_def[id].len) {
        return ND_ERR_RANGE;
    }
    nd_mutex_lock(s_mx);
    if (strcmp(s_val[id].u.str, s) != 0) {
        memset(&s_val[id], 0, sizeof s_val[id]);
        strcpy(s_val[id].u.str, s);
        mark_dirty(id);
    }
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

nd_err_t set_put_blob(set_id_t id, const uint8_t *data, size_t len)
{
    if (!valid_id(id) || !data || s_def[id].type != SET_T_BLOB) {
        return ND_ERR_ARG;
    }
    if (len != s_def[id].len) {
        return ND_ERR_RANGE;
    }
    nd_mutex_lock(s_mx);
    if (memcmp(s_val[id].u.blob, data, len) != 0) {
        memset(&s_val[id], 0, sizeof s_val[id]);
        memcpy(s_val[id].u.blob, data, len);
        mark_dirty(id);
    }
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

nd_err_t set_reset(set_id_t id)
{
    if (!valid_id(id)) {
        return ND_ERR_ARG;
    }
    nd_mutex_lock(s_mx);
    set_val_t old = s_val[id];
    set_default(id);
    if (memcmp(&old, &s_val[id], sizeof old) != 0) {
        mark_dirty(id);
    }
    nd_mutex_unlock(s_mx);
    return ND_OK;
}

void set_reset_all(void)
{
    for (int i = 0; i < (int)SET_COUNT; i++) {
        set_reset((set_id_t)i);
    }
    set_ruuvi_clear_all();
}

bool set_dirty(void)
{
    nd_mutex_lock(s_mx);
    bool d = s_ndirty != 0;
    nd_mutex_unlock(s_mx);
    return d || set_ruuvi_dirty();
}

uint32_t set_generation(void)
{
    nd_mutex_lock(s_mx);
    uint32_t g = s_gen;
    nd_mutex_unlock(s_mx);
    return g;
}

/* ---- Flush ------------------------------------------------------------------------ */
static nd_err_t flush_table(nd_time_ms_t now, bool force)
{
    set_backend_t be;

    nd_mutex_lock(s_mx);
    if (!s_have_be || !s_be.write) {
        nd_mutex_unlock(s_mx);
        return ND_ERR_ARG;
    }
    if (s_ndirty == 0) {
        nd_mutex_unlock(s_mx);
        return ND_OK;
    }
    if (!force && s_flushed_once && now >= s_last_flush &&
        (now - s_last_flush) < SET_FLUSH_INTERVAL_MS) {
        nd_mutex_unlock(s_mx);
        return ND_ERR_STATE;
    }
    s_flushed_once = true;
    s_last_flush = now;
    be = s_be;
    nd_mutex_unlock(s_mx);

    bool failed = false;
    bool written[SET_COUNT] = {false};
    for (int i = 0; i < (int)SET_COUNT; i++) {
        uint8_t buf[SET_STR_MAX + 1];
        size_t n;

        nd_mutex_lock(s_mx);
        if (!s_dirty[i]) {
            nd_mutex_unlock(s_mx);
            continue;
        }
        n = encode((set_id_t)i, buf);
        clear_dirty((set_id_t)i);           /* a concurrent put re-marks it */
        nd_mutex_unlock(s_mx);

        if (be.write(be.ctx, s_def[i].key, buf, n) != ND_OK) {
            nd_mutex_lock(s_mx);
            if (!s_dirty[i]) {
                s_dirty[i] = true;
                s_ndirty++;
            }
            nd_mutex_unlock(s_mx);
            failed = true;
        } else {
            written[i] = true;
        }
    }
    if (!failed && be.commit && be.commit(be.ctx) != ND_OK) {
        failed = true;                      /* written but not durable: write again later */
        nd_mutex_lock(s_mx);
        for (int i = 0; i < (int)SET_COUNT; i++) {
            if (written[i] && !s_dirty[i]) {
                s_dirty[i] = true;
                s_ndirty++;
            }
        }
        nd_mutex_unlock(s_mx);
    }
    return failed ? ND_ERR_IO : ND_OK;
}

/* The saved RuuviTags share every flush point of the table (set_ruuvi.h). */
nd_err_t set_flush(nd_time_ms_t now, bool force)
{
    nd_err_t a = flush_table(now, force);
    nd_err_t b = set_ruuvi_flush(now, force);
    return a != ND_OK ? a : b;
}

/* ---- Dump (secrets masked) ---------------------------------------------------------- */
static void put_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *dst = (*pos < cap) ? buf + *pos : NULL;
    size_t room = (*pos < cap) ? cap - *pos : 0;
    int n = vsnprintf(dst, room, fmt, ap);
    va_end(ap);
    if (n > 0) {
        *pos += (size_t)n;
    }
}

size_t set_dump(char *buf, size_t cap)
{
    size_t pos = 0;
    if (buf && cap) {
        buf[0] = '\0';
    }
    nd_mutex_lock(s_mx);
    for (int i = 0; i < (int)SET_COUNT; i++) {
        const set_def_t *d = &s_def[i];
        const set_val_t *v = &s_val[i];
        put_fmt(buf, cap, &pos, "%s=", d->key);
        switch (d->type) {
        case SET_T_BOOL:
            put_fmt(buf, cap, &pos, "%s", v->u.num != 0.0 ? "true" : "false");
            break;
        case SET_T_INT:
        case SET_T_ENUM:
            put_fmt(buf, cap, &pos, "%ld", (long)v->u.num);
            break;
        case SET_T_FLOAT:
            put_fmt(buf, cap, &pos, "%.6g", v->u.num);
            break;
        case SET_T_STRING:
            put_fmt(buf, cap, &pos, "%s", v->u.str);
            break;
        case SET_T_BLOB: {
            bool any = false;
            for (int k = 0; k < d->len; k++) {
                any = any || v->u.blob[k] != 0;
            }
            if (d->secret) {
                put_fmt(buf, cap, &pos, "%s", any ? "<set>" : "<unset>");
            } else {
                for (int k = 0; k < d->len; k++) {
                    put_fmt(buf, cap, &pos, "%02X", v->u.blob[k]);
                }
            }
            break;
        }
        }
        put_fmt(buf, cap, &pos, "\n");
    }
    nd_mutex_unlock(s_mx);
    return pos;
}

/* ---- Helpers ------------------------------------------------------------------------ */
nd_err_t set_parse_hex(const char *s, uint8_t *out, size_t out_len)
{
    size_t digits = 0;
    if (!s || !out) {
        return ND_ERR_ARG;
    }
    for (; *s; s++) {
        int c = (unsigned char)*s, nib;
        if (c == ':' || c == '-' || c == ' ') {
            continue;
        }
        if (c >= '0' && c <= '9') {
            nib = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            nib = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            nib = c - 'A' + 10;
        } else {
            return ND_ERR_FORMAT;
        }
        if (digits >= out_len * 2) {
            return ND_ERR_FORMAT;
        }
        if ((digits & 1) == 0) {
            out[digits / 2] = (uint8_t)(nib << 4);
        } else {
            out[digits / 2] |= (uint8_t)nib;
        }
        digits++;
    }
    return digits == out_len * 2 ? ND_OK : ND_ERR_FORMAT;
}

set_id_t set_vic_mac_id(set_vic_slot_t slot)
{
    switch (slot) {
    case SET_VIC_BMV:   return SET_VIC0_MAC;
    case SET_VIC_ORION: return SET_VIC1_MAC;
    case SET_VIC_IP22:  return SET_VIC2_MAC;
    default:            return SET_COUNT;
    }
}

set_id_t set_vic_key_id(set_vic_slot_t slot)
{
    set_id_t m = set_vic_mac_id(slot);
    return m == SET_COUNT ? SET_COUNT : (set_id_t)(m + 1);   /* key follows MAC in the table */
}

nd_err_t set_put_victron(set_vic_slot_t slot, const char *mac_hex, const char *key_hex)
{
    uint8_t mac[6], key[16];
    if (set_vic_mac_id(slot) == SET_COUNT) {
        return ND_ERR_ARG;
    }
    nd_err_t e = set_parse_hex(mac_hex, mac, sizeof mac);
    if (e != ND_OK) {
        return e;
    }
    e = set_parse_hex(key_hex, key, sizeof key);
    if (e != ND_OK) {
        memset(key, 0, sizeof key);
        return e;
    }
    e = set_put_blob(set_vic_mac_id(slot), mac, sizeof mac);
    if (e == ND_OK) {
        e = set_put_blob(set_vic_key_id(slot), key, sizeof key);
    }
    memset(key, 0, sizeof key);
    return e;
}

/* ---- Router credentials ----------------------------------------------------------------- */
static const set_id_t s_wifi_ssid_ids[2] = {SET_WIFI_SSID0, SET_WIFI_SSID1};
static const set_id_t s_wifi_pw_ids[4] = {SET_WIFI_PW0, SET_WIFI_PW1, SET_WIFI_PW2, SET_WIFI_PW3};

/* Write a zero padded byte string over n consecutive 16-byte blobs. */
static nd_err_t put_padded(const set_id_t *ids, int n, const char *s, size_t len)
{
    for (int i = 0; i < n; i++) {
        uint8_t b[SET_BLOB_MAX] = {0};
        size_t off = (size_t)i * SET_BLOB_MAX;
        if (len > off) {
            memcpy(b, s + off, len - off < SET_BLOB_MAX ? len - off : SET_BLOB_MAX);
        }
        nd_err_t e = set_put_blob(ids[i], b, sizeof b);
        memset(b, 0, sizeof b);
        if (e != ND_OK) {
            return e;
        }
    }
    return ND_OK;
}

/* Read n blobs into out (n*16 bytes), NUL terminate; returns the string length. */
static size_t get_padded(const set_id_t *ids, int n, char *out)
{
    for (int i = 0; i < n; i++) {
        set_get_blob(ids[i], (uint8_t *)out + (size_t)i * SET_BLOB_MAX, SET_BLOB_MAX);
    }
    out[(size_t)n * SET_BLOB_MAX] = '\0';
    return strlen(out);
}

nd_err_t set_put_wifi(const char *ssid, const char *pass)
{
    if (!ssid || !pass) {
        return ND_ERR_ARG;
    }
    size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl < 1 || sl > SET_WIFI_SSID_MAX || pl > SET_WIFI_PW_MAX || (pl > 0 && pl < 8)) {
        return ND_ERR_ARG;
    }
    nd_err_t e = put_padded(s_wifi_ssid_ids, 2, ssid, sl);
    if (e == ND_OK) {
        e = put_padded(s_wifi_pw_ids, 4, pass, pl);
    }
    return e;
}

nd_err_t set_clear_wifi(void)
{
    nd_err_t e = put_padded(s_wifi_ssid_ids, 2, "", 0);
    if (e == ND_OK) {
        e = put_padded(s_wifi_pw_ids, 4, "", 0);
    }
    return e;
}

bool set_wifi_is_set(void)
{
    uint8_t b[SET_BLOB_MAX];
    for (int i = 0; i < 2; i++) {
        if (set_get_blob(s_wifi_ssid_ids[i], b, sizeof b) == ND_OK) {
            for (size_t k = 0; k < sizeof b; k++) {
                if (b[k]) {
                    return true;
                }
            }
        }
    }
    return false;
}

nd_err_t set_get_wifi(char *ssid, size_t ssid_cap, char *pass, size_t pass_cap)
{
    if (!ssid || !pass || ssid_cap < SET_WIFI_SSID_MAX + 1 || pass_cap < SET_WIFI_PW_MAX + 1) {
        return ND_ERR_ARG;
    }
    char sb[2 * SET_BLOB_MAX + 1], pb[4 * SET_BLOB_MAX + 1];
    size_t sl = get_padded(s_wifi_ssid_ids, 2, sb);
    size_t pl = get_padded(s_wifi_pw_ids, 4, pb);
    nd_err_t e = ND_OK;
    if (sl == 0) {
        ssid[0] = pass[0] = '\0';
        e = ND_ERR_NOT_FOUND;
    } else {
        memcpy(ssid, sb, sl + 1);
        memcpy(pass, pb, pl + 1);
    }
    memset(pb, 0, sizeof pb);
    return e;
}
