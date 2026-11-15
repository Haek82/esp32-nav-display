#include "n2k_core.h"

#include <string.h>

#define SLOW_TICK_MS 500u

void n2k_core_config_default(n2k_core_config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    n2k_node_config_default(&cfg->node);
    cfg->bitrate = 250000;
}

/* Wraps the platform transmit so that sent frames count in the statistics. */
static bool core_tx(const n2k_can_frame_t *f, void *ctx)
{
    n2k_core_t *c = ctx;
    if (c->user_tx == NULL || !c->user_tx(f, c->user_tx_ctx)) {
        return false;
    }
    n2k_stats_on_tx(&c->stats, f->len, c->now);
    return true;
}

static void sync_self(n2k_core_t *c, nd_time_ms_t now)
{
    n2k_node_t *n = &c->node;
    if (n->state == N2K_NODE_CLAIMING || n->state == N2K_NODE_CLAIMED) {
        if (c->self_idx < 0 || c->self_addr != n->address || c->self_state == N2K_NODE_OFF) {
            int i = n2k_reg_set_self(&c->reg, n->name, n->address, now);
            if (i >= 0) {
                c->self_idx = i;
                n2k_reg_set_self_product(&c->reg, i, &n->cfg.product);
            }
        }
        c->self_addr = n->address;
    }
    c->self_state = n->state;
}

void n2k_core_init(n2k_core_t *c, const n2k_core_config_t *cfg)
{
    memset(c, 0, sizeof *c);
    n2k_fp_init(&c->fp);
    n2k_reg_init(&c->reg, cfg->sink, cfg->sink_ctx);
    n2k_stats_init(&c->stats, cfg->bitrate);
    n2k_mon_init(&c->mon);
    n2k_mapper_init(&c->map, cfg->ais_fn, cfg->ais_ctx);
    c->user_tx     = cfg->tx;
    c->user_tx_ctx = cfg->tx_ctx;
    c->self_idx    = -1;
    c->self_state  = N2K_NODE_OFF;
    n2k_node_init(&c->node, &cfg->node, core_tx, c);
}

nd_err_t n2k_core_start(n2k_core_t *c, nd_time_ms_t now)
{
    c->last_slow = now;
    c->now = now;
    nd_err_t e = n2k_node_start(&c->node, now);
    if (e == ND_OK) {
        sync_self(c, now);
    }
    return e;
}

void n2k_core_set_listen_only(n2k_core_t *c, bool listen_only)
{
    n2k_node_set_listen_only(&c->node, listen_only);
    c->self_state = N2K_NODE_OFF;
}

static void on_message(n2k_core_t *c, const n2k_msg_t *msg, nd_time_ms_t now)
{
    uint32_t pgn = msg->id.pgn;
    uint8_t  src = msg->id.source;
    n2k_decoded_t d;
    nd_err_t st = n2k_decode(msg, &d);
    bool ok = (st == ND_OK);
    int idx = -1;

    if (st != ND_OK && st != ND_ERR_NOT_FOUND && st != ND_ERR_RANGE) {
        c->decode_errors++;
    }
    if (src == N2K_ADDR_GLOBAL) {
        return;
    }
    if (pgn == N2K_PGN_ADDRESS_CLAIM && ok) {
        idx = n2k_reg_on_claim(&c->reg, src, d.u.address_claim.name.raw, now);
        n2k_node_on_claim(&c->node, src, d.u.address_claim.name.raw, now);
        sync_self(c, now);
    } else if (src < N2K_ADDR_NULL) {
        if (pgn == N2K_PGN_PRODUCT_INFO && ok) {
            idx = n2k_reg_on_product_info(&c->reg, src, &d.u.product_info, now);
        } else {
            idx = n2k_reg_on_message(&c->reg, src, pgn, now);
        }
    }
    if (src < N2K_ADDR_NULL) {
        n2k_mon_update(&c->mon, msg, now);
    }
    if (pgn == N2K_PGN_ISO_REQUEST && ok) {
        n2k_node_on_request(&c->node, src, msg->id.dest, d.u.iso_request.requested_pgn, now);
        sync_self(c, now);
    }
    if (idx >= 0 && (ok || (st == ND_ERR_RANGE))) {
        if (ok) {
            n2k_mapper_apply(&c->map, &d, ND_SRC_N2K(idx), now);
        }
    }
}

void n2k_core_on_frame(n2k_core_t *c, uint32_t can_id, const uint8_t *data, uint8_t dlc, nd_time_ms_t now)
{
    n2k_msg_t msg;
    uint8_t buf[8];

    if (dlc > 8) {
        dlc = 8;
    }
    memset(buf, 0xFF, sizeof buf);
    if (data != NULL) {
        memcpy(buf, data, dlc);
    }
    c->now = now;
    n2k_stats_on_rx(&c->stats, dlc, now);
    n2k_id_t id = n2k_id_decode(can_id);
    if (n2k_fp_add(&c->fp, &id, buf, dlc, now, &msg) == ND_OK) {
        on_message(c, &msg, now);
    }
}

void n2k_core_tick(n2k_core_t *c, nd_time_ms_t now)
{
    c->now = now;
    n2k_node_tick(&c->node, now);
    sync_self(c, now);
    if (now >= c->last_slow && now - c->last_slow >= SLOW_TICK_MS) {
        c->last_slow = now;
        n2k_stats_tick(&c->stats, now);
        n2k_reg_tick(&c->reg, now);
        n2k_mon_tick(&c->mon, now);
    }
}

nd_err_t n2k_core_request_device_info(n2k_core_t *c, nd_time_ms_t now)
{
    c->now = now;
    return n2k_node_request_all(&c->node, now);
}
