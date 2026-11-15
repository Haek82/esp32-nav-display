#include "n2k_registry.h"

#include <stdio.h>
#include <string.h>

#include "n2k_encode.h"

#define NO_IDX 0xFFu

/* ---- helpers ---------------------------------------------------------------- */

static void emit(n2k_registry_t *r, nd_event_type_t type, nd_time_ms_t now, int a, int b, int c)
{
    if (r->sink == NULL) {
        return;
    }
    nd_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.time = now;
    ev.a = a;
    ev.b = b;
    ev.c = c;
    r->sink(&ev, r->sink_ctx);
}

static void rate_update(uint32_t *cnt, nd_time_ms_t *ws, float *rate, nd_time_ms_t now, bool add)
{
    if (add) {
        (*cnt)++;
    }
    if (now >= *ws && now - *ws >= N2K_RATE_WINDOW_MS) {
        *rate = (float)((double)*cnt * 1000.0 / (double)(now - *ws));
        *cnt  = 0;
        *ws   = now;
    }
}

static int alloc_slot(n2k_registry_t *r)
{
    for (int i = 0; i < N2K_REG_MAX; i++) {
        if (!r->dev[i].used) {
            return i;
        }
    }
    return -1;
}

static void init_device(n2k_device_t *d, nd_time_ms_t now)
{
    memset(d, 0, sizeof *d);
    d->used        = true;
    d->address     = N2K_ADDR_NULL;
    d->last_addr   = N2K_ADDR_NULL;
    d->first_heard = now;
    d->last_heard  = now;
    d->win_start   = now;
    d->state       = N2K_DEV_ONLINE;
    d->expected    = -1;
}

static void unbind(n2k_registry_t *r, int idx)
{
    n2k_device_t *d = &r->dev[idx];
    if (d->address < N2K_ADDR_NULL && r->by_addr[d->address] == (uint8_t)idx) {
        r->by_addr[d->address] = NO_IDX;
    }
    d->address = N2K_ADDR_NULL;
}

static void free_slot(n2k_registry_t *r, int idx)
{
    unbind(r, idx);
    memset(&r->dev[idx], 0, sizeof r->dev[idx]);
    r->count--;
}

static int create(n2k_registry_t *r, nd_time_ms_t now)
{
    int i = alloc_slot(r);
    if (i < 0) {
        r->overflow++;
        return -1;
    }
    init_device(&r->dev[i], now);
    r->count++;
    emit(r, ND_EV_N2K_DEVICE_NEW, now, i, 0, 0);
    return i;
}

static void pgn_touch(n2k_device_t *d, uint32_t pgn, nd_time_ms_t now)
{
    int pos = 0;
    while (pos < d->n_pgns && d->pgn[pos].pgn < pgn) {
        pos++;
    }
    if (pos < d->n_pgns && d->pgn[pos].pgn == pgn) {
        n2k_dev_pgn_t *p = &d->pgn[pos];
        p->interval_ms = (uint32_t)(now >= p->last_ms ? now - p->last_ms : 0);
        p->last_ms     = now;
        p->count++;
        rate_update(&p->win_count, &p->win_start, &p->rate_hz, now, true);
        return;
    }
    if (d->n_pgns >= N2K_DEV_MAX_PGNS) {
        d->pgns_overflow = true;
        return;
    }
    memmove(&d->pgn[pos + 1], &d->pgn[pos], (size_t)(d->n_pgns - pos) * sizeof d->pgn[0]);
    memset(&d->pgn[pos], 0, sizeof d->pgn[0]);
    d->pgn[pos].pgn       = pgn;
    d->pgn[pos].count     = 1;
    d->pgn[pos].win_count = 1;
    d->pgn[pos].win_start = now;
    d->pgn[pos].last_ms   = now;
    d->n_pgns++;
}

static void touch(n2k_device_t *d, uint32_t pgn, nd_time_ms_t now)
{
    d->last_heard = now;
    d->state      = N2K_DEV_ONLINE;
    d->msg_count++;
    rate_update(&d->win_count, &d->win_start, &d->msg_rate_hz, now, true);
    pgn_touch(d, pgn, now);
}

/* ---- public API ------------------------------------------------------------------- */

void n2k_reg_init(n2k_registry_t *r, nd_event_sink_fn sink, void *sink_ctx)
{
    memset(r, 0, sizeof *r);
    memset(r->by_addr, NO_IDX, sizeof r->by_addr);
    r->sink     = sink;
    r->sink_ctx = sink_ctx;
}

int n2k_reg_on_message(n2k_registry_t *r, uint8_t src, uint32_t pgn, nd_time_ms_t now)
{
    if (src >= N2K_ADDR_NULL) {
        return -1;
    }
    int idx = r->by_addr[src] == NO_IDX ? -1 : (int)r->by_addr[src];
    if (idx < 0) {
        idx = create(r, now);
        if (idx < 0) {
            return -1;
        }
        r->dev[idx].address   = src;
        r->dev[idx].last_addr = src;
        r->by_addr[src]       = (uint8_t)idx;
    }
    touch(&r->dev[idx], pgn, now);
    return idx;
}

int n2k_reg_on_claim(n2k_registry_t *r, uint8_t src, uint64_t name, nd_time_ms_t now)
{
    if (src == N2K_ADDR_GLOBAL) {
        return -1;
    }
    int i = n2k_reg_find_by_name(r, name);

    if (src == N2K_ADDR_NULL) {          /* cannot claim an address */
        if (i < 0) {
            i = create(r, now);
            if (i < 0) {
                return -1;
            }
            r->dev[i].has_name  = true;
            r->dev[i].name      = name;
            r->dev[i].name_info = n2k_name_decode(name);
        } else {
            unbind(r, i);
        }
        touch(&r->dev[i], N2K_PGN_ADDRESS_CLAIM, now);
        return i;
    }

    int o = r->by_addr[src] == NO_IDX ? -1 : (int)r->by_addr[src];
    if (i < 0) {
        if (o >= 0 && !r->dev[o].has_name) {
            i = o;                         /* promote the provisional entry */
        } else {
            i = create(r, now);
            if (i < 0) {
                return -1;
            }
        }
        r->dev[i].has_name  = true;
        r->dev[i].name      = name;
        r->dev[i].name_info = n2k_name_decode(name);
    }
    if (o >= 0 && o != i) {
        if (!r->dev[o].has_name) {
            free_slot(r, o);               /* same device, already known by NAME */
        } else {
            unbind(r, o);                  /* displaced: it lost this address */
        }
    }

    n2k_device_t *d = &r->dev[i];
    uint8_t old = d->last_addr;
    if (d->address != src) {
        unbind(r, i);
    }
    d->address      = src;
    r->by_addr[src] = (uint8_t)i;
    d->last_addr    = src;
    if (old < N2K_ADDR_NULL && old != src) {
        d->address_changes++;
        d->addr_change_ms = now;
        emit(r, ND_EV_N2K_ADDRESS_CHANGED, now, i, old, src);
    }
    touch(d, N2K_PGN_ADDRESS_CLAIM, now);
    return i;
}

int n2k_reg_on_product_info(n2k_registry_t *r, uint8_t src, const n2k_product_info_t *p, nd_time_ms_t now)
{
    int i = n2k_reg_on_message(r, src, N2K_PGN_PRODUCT_INFO, now);
    if (i >= 0 && p != NULL) {
        r->dev[i].product     = *p;
        r->dev[i].has_product = true;
    }
    return i;
}

int n2k_reg_set_self(n2k_registry_t *r, uint64_t name, uint8_t address, nd_time_ms_t now)
{
    int i = n2k_reg_on_claim(r, address, name, now);
    if (i >= 0) {
        r->dev[i].is_self = true;
    }
    return i;
}

void n2k_reg_set_self_product(n2k_registry_t *r, int idx, const n2k_product_info_t *p)
{
    if (idx >= 0 && idx < N2K_REG_MAX && r->dev[idx].used && p != NULL) {
        r->dev[idx].product     = *p;
        r->dev[idx].has_product = true;
    }
}

int n2k_reg_find_by_addr(const n2k_registry_t *r, uint8_t addr)
{
    return r->by_addr[addr] == NO_IDX ? -1 : (int)r->by_addr[addr];
}

int n2k_reg_find_by_name(const n2k_registry_t *r, uint64_t name)
{
    for (int i = 0; i < N2K_REG_MAX; i++) {
        if (r->dev[i].used && r->dev[i].has_name && r->dev[i].name == name) {
            return i;
        }
    }
    return -1;
}

const n2k_device_t *n2k_reg_get(const n2k_registry_t *r, int idx)
{
    if (idx < 0 || idx >= N2K_REG_MAX || !r->dev[idx].used) {
        return NULL;
    }
    return &r->dev[idx];
}

int n2k_reg_count(const n2k_registry_t *r)
{
    return r->count;
}

/* ---- expected devices -------------------------------------------------------------- */

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool prefix_match(const char *prefix, const char *s)
{
    while (*prefix != '\0') {
        if (lower(*prefix) != lower(*s)) {
            return false;
        }
        prefix++;
        s++;
    }
    return true;
}

static bool exp_match(const n2k_expected_t *e, const n2k_device_t *d)
{
    bool any = false;
    if (e->name != 0) {
        any = true;
        if (!d->has_name || d->name != e->name) {
            return false;
        }
    }
    if (e->mfr_code != 0) {
        any = true;
        if (!d->has_name || d->name_info.manufacturer_code != e->mfr_code) {
            return false;
        }
    }
    if (e->model_prefix[0] != '\0') {
        any = true;
        if (!d->has_product || !prefix_match(e->model_prefix, d->product.model_id)) {
            return false;
        }
    }
    return any;
}

void n2k_reg_set_expected(n2k_registry_t *r, const n2k_expected_t *list, int n,
                          n2k_expected_fn cb, void *ctx, nd_time_ms_t now)
{
    if (n < 0) {
        n = 0;
    }
    if (n > N2K_EXPECTED_MAX) {
        n = N2K_EXPECTED_MAX;
    }
    for (int i = 0; i < n; i++) {
        r->expected[i] = list[i];
        r->expected[i].label[sizeof r->expected[i].label - 1] = '\0';
        r->expected[i].model_prefix[sizeof r->expected[i].model_prefix - 1] = '\0';
    }
    memset(r->exp_missing, 0, sizeof r->exp_missing);
    r->n_expected = (uint8_t)n;
    r->exp_cb     = cb;
    r->exp_ctx    = ctx;
    r->exp_start  = now;
}

static void assign_expected(n2k_registry_t *r)
{
    for (int i = 0; i < N2K_REG_MAX; i++) {
        r->dev[i].expected = -1;
    }
    for (int e = 0; e < r->n_expected; e++) {
        for (int i = 0; i < N2K_REG_MAX; i++) {
            n2k_device_t *d = &r->dev[i];
            if (d->used && !d->is_self && d->expected < 0 && exp_match(&r->expected[e], d)) {
                d->expected = (int8_t)e;
            }
        }
    }
}

static void check_expected(n2k_registry_t *r, nd_time_ms_t now)
{
    for (int e = 0; e < r->n_expected; e++) {
        int best = -1;
        for (int i = 0; i < N2K_REG_MAX; i++) {
            const n2k_device_t *d = &r->dev[i];
            if (d->used && d->expected == e && (best < 0 || d->last_heard > r->dev[best].last_heard)) {
                best = i;
            }
        }
        bool missing = best >= 0 ? r->dev[best].state == N2K_DEV_GONE
                                 : (now >= r->exp_start && now - r->exp_start >= N2K_EXPECTED_GRACE_MS);
        if (missing != r->exp_missing[e]) {
            r->exp_missing[e] = missing;
            if (r->exp_cb != NULL) {
                r->exp_cb(e, &r->expected[e], missing, best, now, r->exp_ctx);
            }
        }
    }
}

/* ---- tick / state ------------------------------------------------------------------ */

n2k_dev_state_t n2k_reg_state_at(const n2k_device_t *d, nd_time_ms_t now)
{
    if (d->is_self || now <= d->last_heard) {
        return N2K_DEV_ONLINE;
    }
    nd_time_ms_t age = now - d->last_heard;
    if (age > N2K_GONE_MS) {
        return N2K_DEV_GONE;
    }
    if (age > N2K_SILENT_MS) {
        return N2K_DEV_SILENT;
    }
    return N2K_DEV_ONLINE;
}

void n2k_reg_tick(n2k_registry_t *r, nd_time_ms_t now)
{
    assign_expected(r);
    for (int i = 0; i < N2K_REG_MAX; i++) {
        n2k_device_t *d = &r->dev[i];
        if (!d->used) {
            continue;
        }
        if (d->is_self) {
            d->last_heard = now;
        }
        n2k_dev_state_t s = n2k_reg_state_at(d, now);
        if (s == N2K_DEV_GONE && d->state != N2K_DEV_GONE) {
            emit(r, ND_EV_N2K_DEVICE_GONE, now, i, d->expected,
                 (d->expected >= 0 && r->expected[d->expected].critical) ? 1 : 0);
        }
        d->state = s;
        rate_update(&d->win_count, &d->win_start, &d->msg_rate_hz, now, false);
        for (int k = 0; k < d->n_pgns; k++) {
            rate_update(&d->pgn[k].win_count, &d->pgn[k].win_start, &d->pgn[k].rate_hz, now, false);
        }
    }
    check_expected(r, now);
    r->last_tick = now;
}

/* ---- guess text (F-N2K-3) ------------------------------------------------------------ */

static bool has_pgn(const n2k_device_t *d, uint32_t pgn)
{
    for (int i = 0; i < d->n_pgns; i++) {
        if (d->pgn[i].pgn == pgn) {
            return true;
        }
    }
    return false;
}

const char *n2k_reg_guess_type(const n2k_device_t *d)
{
    bool pos  = has_pgn(d, 129025) || has_pgn(d, 129029) || has_pgn(d, 129026);
    bool head = has_pgn(d, 127250) || has_pgn(d, 127257) || has_pgn(d, 127251);
    bool ais  = has_pgn(d, 129038) || has_pgn(d, 129039) || has_pgn(d, 129040) || has_pgn(d, 129041) ||
                has_pgn(d, 129793) || has_pgn(d, 129794) || has_pgn(d, 129809) || has_pgn(d, 129810);

    if (pos && head) {
        return "Orca Core 2?";
    }
    if (pos || has_pgn(d, 129539) || has_pgn(d, 129540)) {
        return "GNSS receiver?";
    }
    if (ais) {
        return "AIS receiver (AIS 350?)";
    }
    if (has_pgn(d, 128259) && has_pgn(d, 128267)) {
        return "speed/depth sensor?";
    }
    if (has_pgn(d, 128259)) {
        return "speed sensor (GST 43?)";
    }
    if (has_pgn(d, 128267)) {
        return "depth sensor (GDT 43?)";
    }
    if (has_pgn(d, 130306)) {
        return "wind sensor (GND 10?)";
    }
    if (head) {
        return "compass?";
    }
    if (has_pgn(d, 130312) || has_pgn(d, 130316) || has_pgn(d, 130311)) {
        return "temperature sensor?";
    }
    return NULL;
}

size_t n2k_reg_guess_text(const n2k_device_t *d, char *buf, size_t n)
{
    if (buf == NULL || n == 0) {
        return 0;
    }
    char tmp[160];
    int  len;

    if (d->address < N2K_ADDR_NULL) {
        len = snprintf(tmp, sizeof tmp, "0x%02X \342\200\224", d->address);
    } else {
        len = snprintf(tmp, sizeof tmp, "no address \342\200\224");
    }
    if (d->n_pgns == 0) {
        len += snprintf(tmp + len, sizeof tmp - (size_t)len, " nothing heard yet");
    } else {
        len += snprintf(tmp + len, sizeof tmp - (size_t)len, " sends");
        int shown = d->n_pgns < 3 ? d->n_pgns : 3;
        for (int i = 0; i < shown; i++) {
            len += snprintf(tmp + len, sizeof tmp - (size_t)len, "%s %u", i == 0 ? "" : ",", (unsigned)d->pgn[i].pgn);
        }
        if (d->n_pgns > shown) {
            len += snprintf(tmp + len, sizeof tmp - (size_t)len, "\342\200\246");
        }
    }
    const char *t = n2k_reg_guess_type(d);
    if (t != NULL) {
        len += snprintf(tmp + len, sizeof tmp - (size_t)len, " (%s)", t);
    }
    (void)len;
    snprintf(buf, n, "%s", tmp);
    return strlen(buf);
}
