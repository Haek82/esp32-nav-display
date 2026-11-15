#include "n2k_node.h"

#include <math.h>
#include <string.h>

#define PRIO_DEFAULT 6
#define PRIO_HEARTBEAT 7

/* PGNs this node transmits / receives (126464 lists). */
static const uint32_t k_tx_pgns[] = { 59392, 59904, 60928, 126464, 126993, 126996 };
static const uint32_t k_rx_pgns[] = {
    59904, 60928, 126992, 126993, 126996, 127250, 127251, 127257, 127258, 128259, 128267, 128275,
    129025, 129026, 129029, 129038, 129039, 129040, 129041, 129539, 129540, 129793, 129794, 129809,
    129810, 130306, 130310, 130311, 130312, 130314, 130316
};

void n2k_node_config_default(n2k_node_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->listen_only          = true;
    c->preferred_address    = 0x80;
    c->arbitrary_address    = true;
    c->unique_number        = 1;
    c->manufacturer_code    = 2047;
    c->device_class         = 120;
    c->device_function      = 130;
    c->request_all_on_claim = true;
    c->heartbeat_ms         = N2K_HEARTBEAT_MS;
    c->product.n2k_version  = 2.100;
    c->product.product_code_valid = true;
    c->product.product_code = 1;
    strcpy(c->product.model_id, "Nav Display");
    strcpy(c->product.software_version, "0.1");
    strcpy(c->product.model_version, "1");
    strcpy(c->product.serial, "00001");
    c->product.certification_level = 0;
    c->product.load_equivalency    = 2;
}

uint64_t n2k_node_name(const n2k_node_config_t *cfg)
{
    n2k_name_t nm;
    memset(&nm, 0, sizeof nm);
    nm.unique_number      = cfg->unique_number;
    nm.manufacturer_code  = cfg->manufacturer_code;
    nm.device_instance    = cfg->device_instance;
    nm.device_function    = cfg->device_function;
    nm.device_class       = cfg->device_class;
    nm.system_instance    = cfg->system_instance;
    nm.industry_group     = N2K_INDUSTRY_MARINE;
    nm.arbitrary_address  = cfg->arbitrary_address;
    return n2k_name_encode(&nm);
}

void n2k_node_init(n2k_node_t *n, const n2k_node_config_t *cfg, n2k_tx_fn tx, void *tx_ctx)
{
    memset(n, 0, sizeof *n);
    n->cfg    = *cfg;
    n->tx     = tx;
    n->tx_ctx = tx_ctx;
    n->name   = n2k_node_name(cfg);
    n->address = N2K_ADDR_NULL;
    n->state  = cfg->listen_only ? N2K_NODE_LISTEN_ONLY : N2K_NODE_OFF;
}

/* The only place that transmits. */
static bool node_send(n2k_node_t *n, const n2k_can_frame_t *f)
{
    if (n->cfg.listen_only || n->state == N2K_NODE_LISTEN_ONLY) {
        n->tx_blocked++;
        return false;
    }
    if (n->tx == NULL || !n->tx(f, n->tx_ctx)) {
        n->tx_failed++;
        return false;
    }
    n->tx_frames++;
    return true;
}

static bool send_single(n2k_node_t *n, uint8_t src, uint8_t prio, uint32_t pgn, uint8_t dest,
                        const uint8_t *d, uint8_t len)
{
    n2k_can_frame_t f = n2k_frame_make(prio, pgn, src, dest, d, len);
    return node_send(n, &f);
}

static void send_claim(n2k_node_t *n, uint8_t src)
{
    uint8_t d[8];
    n2k_enc_address_claim(d, n->name);
    send_single(n, src, PRIO_DEFAULT, N2K_PGN_ADDRESS_CLAIM, N2K_ADDR_GLOBAL, d, 8);
}

static void send_fast(n2k_node_t *n, uint32_t pgn, uint8_t dest, const uint8_t *p, size_t len)
{
    n2k_can_frame_t fr[32];
    size_t cnt = n2k_fp_encode(PRIO_DEFAULT, pgn, n->address, dest, n->fp_seq++, p, len, fr, 32);
    for (size_t i = 0; i < cnt; i++) {
        if (!node_send(n, &fr[i])) {
            return;
        }
    }
}

static void send_heartbeat(n2k_node_t *n)
{
    uint8_t d[8];
    n2k_enc_heartbeat(d, n->cfg.heartbeat_ms, n->hb_seq++, 0, 3, 0);
    send_single(n, n->address, PRIO_HEARTBEAT, N2K_PGN_HEARTBEAT, N2K_ADDR_GLOBAL, d, 8);
}

nd_err_t n2k_node_request(n2k_node_t *n, uint8_t dest, uint32_t pgn, nd_time_ms_t now)
{
    (void)now;
    if (n->cfg.listen_only || n->state != N2K_NODE_CLAIMED) {
        return ND_ERR_STATE;
    }
    uint8_t d[3];
    n2k_enc_iso_request(d, pgn);
    return send_single(n, n->address, PRIO_DEFAULT, N2K_PGN_ISO_REQUEST, dest, d, 3) ? ND_OK : ND_ERR_IO;
}

nd_err_t n2k_node_request_all(n2k_node_t *n, nd_time_ms_t now)
{
    nd_err_t a = n2k_node_request(n, N2K_ADDR_GLOBAL, N2K_PGN_ADDRESS_CLAIM, now);
    if (a != ND_OK) {
        return a;
    }
    return n2k_node_request(n, N2K_ADDR_GLOBAL, N2K_PGN_PRODUCT_INFO, now);
}

void n2k_node_set_listen_only(n2k_node_t *n, bool listen_only)
{
    n->cfg.listen_only = listen_only;
    n->state   = listen_only ? N2K_NODE_LISTEN_ONLY : N2K_NODE_OFF;
    n->address = N2K_ADDR_NULL;
}

nd_err_t n2k_node_start(n2k_node_t *n, nd_time_ms_t now)
{
    if (n->cfg.listen_only || n->state == N2K_NODE_LISTEN_ONLY) {
        return ND_ERR_STATE;
    }
    n->address  = n->cfg.preferred_address;
    n->state    = N2K_NODE_CLAIMING;
    n->claim_ms = now;
    send_claim(n, n->address);
    return ND_OK;
}

void n2k_node_tick(n2k_node_t *n, nd_time_ms_t now)
{
    if (n->cfg.listen_only) {
        return;
    }
    if (n->state == N2K_NODE_CLAIMING && now - n->claim_ms >= N2K_CLAIM_WAIT_MS) {
        n->state   = N2K_NODE_CLAIMED;
        n->hb_next = now;
        if (n->cfg.request_all_on_claim) {
            (void)n2k_node_request_all(n, now);
        }
    }
    if (n->state == N2K_NODE_CLAIMED && now >= n->hb_next) {
        send_heartbeat(n);
        n->hb_next += n->cfg.heartbeat_ms;
        if (n->hb_next <= now) {
            n->hb_next = now + n->cfg.heartbeat_ms;
        }
    }
}

static void lose_address(n2k_node_t *n, nd_time_ms_t now)
{
    n->conflicts++;
    if (n->cfg.arbitrary_address) {
        uint8_t base = (n->address >= 128 && n->address <= 247) ? n->address : 127;
        for (int i = 1; i <= 120; i++) {
            uint8_t a = (uint8_t)(128 + ((base - 128 + i) % 120));
            if (!(n->used[a >> 3] & (1u << (a & 7)))) {
                n->address = a;
                n->state   = N2K_NODE_CLAIMING;
                n->claim_ms = now;
                n->address_moves++;
                send_claim(n, a);
                return;
            }
        }
    }
    n->state   = N2K_NODE_CANNOT_CLAIM;
    n->address = N2K_ADDR_NULL;
    send_claim(n, N2K_ADDR_NULL);
}

void n2k_node_on_claim(n2k_node_t *n, uint8_t src, uint64_t name, nd_time_ms_t now)
{
    if (src < N2K_ADDR_NULL) {
        n->used[src >> 3] |= (uint8_t)(1u << (src & 7));
    }
    if (n->cfg.listen_only || (n->state != N2K_NODE_CLAIMING && n->state != N2K_NODE_CLAIMED)) {
        return;
    }
    if (src != n->address || name == n->name) {
        return;
    }
    if (name < n->name) {
        lose_address(n, now);          /* lower NAME has priority */
    } else {
        n->conflicts++;
        send_claim(n, n->address);     /* defend */
    }
}

void n2k_node_on_request(n2k_node_t *n, uint8_t src, uint8_t dest, uint32_t pgn, nd_time_ms_t now)
{
    (void)now;
    if (n->cfg.listen_only) {
        return;
    }
    if (n->state == N2K_NODE_CANNOT_CLAIM) {
        if (pgn == N2K_PGN_ADDRESS_CLAIM) {
            send_claim(n, N2K_ADDR_NULL);
        }
        return;
    }
    if (n->state != N2K_NODE_CLAIMED || (dest != n->address && dest != N2K_ADDR_GLOBAL) || src == n->address) {
        return;
    }
    bool global = dest == N2K_ADDR_GLOBAL;
    uint8_t reply_to = (global || src >= N2K_ADDR_NULL) ? N2K_ADDR_GLOBAL : src;

    switch (pgn) {
    case N2K_PGN_ADDRESS_CLAIM:
        send_claim(n, n->address);
        break;
    case N2K_PGN_PRODUCT_INFO: {
        uint8_t p[N2K_PRODUCT_INFO_LEN];
        n2k_enc_product_info(p, &n->cfg.product);
        send_fast(n, N2K_PGN_PRODUCT_INFO, N2K_ADDR_GLOBAL, p, sizeof p);
        break;
    }
    case N2K_PGN_PGN_LIST: {
        uint8_t p[N2K_MAX_PAYLOAD];
        size_t l = n2k_enc_pgn_list(p, 0, k_tx_pgns, sizeof k_tx_pgns / sizeof k_tx_pgns[0]);
        send_fast(n, N2K_PGN_PGN_LIST, reply_to, p, l);
        l = n2k_enc_pgn_list(p, 1, k_rx_pgns, sizeof k_rx_pgns / sizeof k_rx_pgns[0]);
        send_fast(n, N2K_PGN_PGN_LIST, reply_to, p, l);
        break;
    }
    case N2K_PGN_HEARTBEAT:
        send_heartbeat(n);
        break;
    default:
        if (!global) {      /* addressed request we cannot serve: NAK */
            uint8_t d[8];
            n2k_enc_iso_ack(d, 1, pgn);
            send_single(n, n->address, PRIO_DEFAULT, N2K_PGN_ISO_ACK, reply_to, d, 8);
        }
        break;
    }
}
