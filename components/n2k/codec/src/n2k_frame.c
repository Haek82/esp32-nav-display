#include "n2k_frame.h"

bool n2k_pgn_is_pdu1(uint32_t pgn)
{
    return ((pgn >> 8) & 0xFFu) < 240u;
}

n2k_id_t n2k_id_decode(uint32_t can_id)
{
    n2k_id_t id;
    uint32_t dp = (can_id >> 24) & 0x01u;
    uint32_t pf = (can_id >> 16) & 0xFFu;
    uint32_t ps = (can_id >> 8) & 0xFFu;

    id.priority = (uint8_t)((can_id >> 26) & 0x07u);
    id.source   = (uint8_t)(can_id & 0xFFu);
    if (pf < 240u) {                       /* PDU1: PS is the destination */
        id.pgn  = (dp << 16) | (pf << 8);
        id.dest = (uint8_t)ps;
    } else {                               /* PDU2: PS is part of the PGN */
        id.pgn  = (dp << 16) | (pf << 8) | ps;
        id.dest = N2K_ADDR_GLOBAL;
    }
    return id;
}

uint32_t n2k_id_encode(const n2k_id_t *id)
{
    uint32_t pf  = (id->pgn >> 8) & 0xFFu;
    uint32_t dp  = (id->pgn >> 16) & 0x01u;
    uint32_t ps  = (pf < 240u) ? id->dest : (id->pgn & 0xFFu);

    return ((uint32_t)(id->priority & 0x07u) << 26) | (dp << 24) | (pf << 16) |
           (ps << 8) | id->source;
}
