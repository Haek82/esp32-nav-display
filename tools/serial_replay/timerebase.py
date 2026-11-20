"""Rebase the absolute time fields of recorded N2K frames (stream.py --time-now).

The scenario generator writes times relative to a fixed start (START_EPOCH in tools/scenarios/gen_scenarios.py).
For a live desk simulation the board must see "now". Frames are plain CAN frames without a checksum, so the
time fields can be patched in place (fast-packet messages are assembled from their frames and split again with
the same frame structure).

Patched: system time 126992, GNSS position 129029, AIS base-station report 129793, log distance 128275,
magnetic variation date 127258 ("age of service", days since 1970) and the AIS "UTC second" field of 129038/129039.
Not patched: the ETA in AIS class A static data (129794), which is not shown.
"""

TIME_PGNS = {
    126992: dict(fast=False, date=16, time=32),
    129029: dict(fast=True, date=8, time=24),
    128275: dict(fast=True, date=0, time=16),
    129793: dict(fast=True, date=168, time=112),
    127258: dict(fast=False, date=16, time=None),
    129038: dict(fast=True, sec6=106),
    129039: dict(fast=True, sec6=106),
}


def pgn_of(cid):
    pf = (cid >> 16) & 0xFF
    dp = (cid >> 24) & 1
    return (dp << 16) | (pf << 8) | (((cid >> 8) & 0xFF) if pf >= 240 else 0)


def _get(buf, off, w):
    return (int.from_bytes(buf, "little") >> off) & ((1 << w) - 1)


def _put(buf, off, w, v):
    n = int.from_bytes(buf, "little")
    m = ((1 << w) - 1) << off
    n = (n & ~m) | ((v << off) & m)
    buf[:] = n.to_bytes(len(buf), "little")


def find_time_messages(frames):
    """[(spec, [frame indices], payload length)] for every message that carries an absolute time.
    frames: list of (t_ms, can_id, data)."""
    out = []
    pend = {}
    for i, (_, cid, data) in enumerate(frames):
        spec = TIME_PGNS.get(pgn_of(cid))
        if spec is None:
            continue
        if not spec["fast"]:
            out.append((spec, [i], len(data)))
            continue
        if len(data) < 2:
            continue
        ctr = data[0] & 0x1F
        if ctr == 0:
            ln = data[1]
            pend[cid] = (spec, [i], ln, 1 + (max(0, ln - 6) + 6) // 7)
        elif cid in pend and ctr == len(pend[cid][1]):
            pend[cid][1].append(i)
        else:
            pend.pop(cid, None)
            continue
        sp, idx, ln, need = pend[cid]
        if len(idx) == need:
            out.append((sp, idx, ln))
            del pend[cid]
    return out


def _payload(frames, idx, ln, fast):
    if not fast:
        return bytearray(frames[idx[0]][2][:ln])
    p = bytearray(frames[idx[0]][2][2:8])
    for j in idx[1:]:
        p += frames[j][2][1:8]
    return p[:ln]


def _store(frames, out, idx, p, fast):
    if not fast:
        t, cid, d = frames[idx[0]]
        out[idx[0]] = (t, cid, bytes(p) + d[len(p):])
        return
    pos = 0
    for k, j in enumerate(idx):
        t, cid, d = frames[j]
        n, h = (6, 2) if k == 0 else (7, 1)
        chunk = bytes(p[pos:pos + n])
        out[j] = (t, cid, d[:h] + chunk + d[h + len(chunk):])
        pos += n


def rebase(frames, msgs, delta_s):
    """Copy of frames with every absolute time moved by delta_s seconds."""
    out = list(frames)
    dsec = int(round(delta_s))
    for spec, idx, ln in msgs:
        p = _payload(frames, idx, ln, spec["fast"])
        if "sec6" in spec:
            v = _get(p, spec["sec6"], 6)
            if v >= 60:                       # 60 = not available, 61..63 = special values
                continue
            _put(p, spec["sec6"], 6, (v + dsec) % 60)
        else:
            d = _get(p, spec["date"], 16)
            if d in (0, 0xFFFF):
                continue
            if spec["time"] is None:
                _put(p, spec["date"], 16, int((d * 86400 + delta_s) // 86400))
            else:
                t = _get(p, spec["time"], 32)
                if t == 0xFFFFFFFF:
                    continue
                a = d * 86400.0 + t / 1e4 + delta_s
                nd = int(a // 86400)
                nt = int(round((a - nd * 86400) * 1e4))
                if nt >= 864000000:
                    nd, nt = nd + 1, nt - 864000000
                _put(p, spec["date"], 16, nd)
                _put(p, spec["time"], 32, nt)
        _store(frames, out, idx, p, spec["fast"])
    return out
