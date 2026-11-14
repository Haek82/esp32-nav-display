#include "bd.h"
#include "nd_port.h"
#include <math.h>
#include <string.h>

static nd_mutex_t *s_mx;
static nd_value_t  s_val[ND_F_COUNT];
static nd_src_t    s_pref[ND_F_COUNT];

static bool valid_field(nd_field_t f)
{
    return (int)f >= 0 && (int)f < (int)ND_F_COUNT;
}

static bool is_stale(const nd_value_t *v, nd_field_t f, nd_time_ms_t now)
{
    if (v->t == ND_TIME_NEVER) {
        return true;
    }
    if (now <= v->t) {
        return false;
    }
    return (now - v->t) > (nd_time_ms_t)nd_field_info(f)->stale_ms;
}

void bd_init(void)
{
    if (!s_mx) {
        s_mx = nd_mutex_create();
    }
    nd_mutex_lock(s_mx);
    memset(s_val, 0, sizeof s_val);
    memset(s_pref, 0, sizeof s_pref);
    nd_mutex_unlock(s_mx);
}

static bool accepts(nd_field_t f, nd_src_t src, nd_time_ms_t now)
{
    const nd_value_t *cur = &s_val[f];
    nd_src_t pref = s_pref[f];

    if (cur->t == ND_TIME_NEVER) {
        return true;
    }
    if (pref != ND_SRC_NONE) {
        if (src == pref) {
            return true;
        }
        if (cur->src == pref) {
            return is_stale(cur, f, now);   /* preferred holds it until stale */
        }
        /* preferred is silent: automatic rule among the others */
    }
    return src == cur->src || is_stale(cur, f, now);
}

void bd_set(nd_field_t f, double v, nd_src_t src, nd_time_ms_t now)
{
    if (!valid_field(f)) {
        return;
    }
    nd_mutex_lock(s_mx);
    if (accepts(f, src, now)) {
        s_val[f].v   = v;
        s_val[f].t   = now ? now : 1;       /* 0 is reserved for "never set" */
        s_val[f].src = src;
    }
    nd_mutex_unlock(s_mx);
}

bool bd_get(nd_field_t f, nd_value_t *out)
{
    bool ok = false;
    if (!valid_field(f)) {
        return false;
    }
    nd_mutex_lock(s_mx);
    if (s_val[f].t != ND_TIME_NEVER) {
        if (out) {
            *out = s_val[f];
        }
        ok = true;
    }
    nd_mutex_unlock(s_mx);
    return ok;
}

void bd_snapshot(bd_snapshot_t *out)
{
    if (!out) {
        return;
    }
    nd_mutex_lock(s_mx);
    memcpy(out->f, s_val, sizeof out->f);
    out->taken = nd_now_ms();
    nd_mutex_unlock(s_mx);
}

bool bd_is_fresh(const nd_value_t *v, nd_field_t f, nd_time_ms_t now)
{
    if (!v || !valid_field(f)) {
        return false;
    }
    return !is_stale(v, f, now);
}

void bd_set_preferred_source(nd_field_t f, nd_src_t src)
{
    if (!valid_field(f)) {
        return;
    }
    nd_mutex_lock(s_mx);
    s_pref[f] = src;
    nd_mutex_unlock(s_mx);
}

void bd_invalidate(nd_field_t f)
{
    if (!valid_field(f)) {
        return;
    }
    nd_mutex_lock(s_mx);
    memset(&s_val[f], 0, sizeof s_val[f]);
    s_val[f].v = NAN;
    nd_mutex_unlock(s_mx);
}
