"""Scenario generator (T28): candump logs + truth JSON.

Usage:  python gen_scenarios.py [--out DIR] [--only NAME[,NAME]] [--normal-duration S]
Output: DIR/<name>.candump and DIR/<name>.truth.json (default DIR = ./out).
Standard library only.  See README.md.
"""
import argparse
import calendar
import json
import math
import os
import random

import n2kgen as N
import boatsim as bs
from boatsim import KN, NM, offset, delta, vec, wrap_2pi, wrap_pi

START_EPOCH = calendar.timegm((2026, 7, 18, 10, 0, 0))   # sail start, UTC
D2R = math.pi / 180.0


def iso(t):
    return __import__("time").strftime("%Y-%m-%dT%H:%M:%SZ", __import__("time").gmtime(START_EPOCH + t))


# ---------------------------------------------------------------------------
# GNSS source with fault segments
# ---------------------------------------------------------------------------

class Gnss:
    """What the Orca Core 2 reports at time t (10 Hz grid)."""

    def __init__(self, sim, segs):
        self.sim, self.segs, self._frozen, self._jump = sim, segs, {}, {}

    def base(self, t):
        s, i = self.sim, self.sim.idx(t)
        lat, lon = offset(s.lat[i], s.lon[i], s.ge[i], s.gn[i])
        return dict(mode="ok", lat=lat, lon=lon, alt=2.4 + 0.3 * math.sin(t / 40.0),
                    sog=s.sog[i], cog=s.cog[i], toff=0.0, snr="normal", hdop=0.9 + 0.1 * math.sin(t / 97.0))

    def state(self, t):
        st = self.base(t)
        for k, g in enumerate(self.segs):
            if not (g["t0"] <= t < g["t1"]):
                continue
            kind = g["kind"]
            if kind in ("silent", "nofix"):
                st["mode"] = kind
            elif kind == "jump":
                if k not in self._jump:
                    b0 = self.base(g["t0"])
                    d = g["dist_nm"] * NM
                    self._jump[k] = vec(d, g["brg_deg"] * D2R)
                e, n = self._jump[k]
                st["lat"], st["lon"] = offset(st["lat"], st["lon"], e, n)
                st.update(alt=g["alt"] + 3 * math.sin(t), toff=st["toff"] + g["time_off"], snr="flat", hdop=0.6)
            elif kind == "drag":
                b0 = self.base(g["t0"])
                brg = b0["cog"] + math.pi / 2
                ve, vn = vec(g["rate_kn"] * KN, brg)
                st["lat"], st["lon"] = offset(st["lat"], st["lon"], ve * (t - g["t0"]), vn * (t - g["t0"]))
                gv = (st["sog"] * math.sin(st["cog"]) + ve, st["sog"] * math.cos(st["cog"]) + vn)
                st["sog"], st["cog"] = math.hypot(*gv), wrap_2pi(math.atan2(*gv))
                st["snr"] = "flat" if g.get("flat_snr") else st["snr"]
            elif kind == "freeze":
                if k not in self._frozen:
                    self._frozen[k] = self.base(g["t0"])
                f = self._frozen[k]
                st.update(lat=f["lat"], lon=f["lon"], sog=f["sog"], cog=f["cog"])
            elif kind == "timejump":
                st["toff"] += g["offset_s"]
        return st


SAT_BASE = [(5, 0, 0.9, 0.5), (12, 0, 0.6, 1.4), (13, 0, 0.35, 2.6), (15, 0, 0.2, 3.4),
            (20, 0, 1.1, 4.5), (24, 0, 0.5, 5.4), (29, 0, 0.15, 0.1), (3, 2, 0.8, 1.9),
            (8, 2, 0.45, 3.0), (11, 2, 1.3, 2.2), (19, 2, 0.3, 4.0), (24, 2, 0.12, 5.9)]


def sat_list(t, mode, rng):
    out = []
    if mode == "jam":
        for prn, sysc, el, az in SAT_BASE[:3]:
            out.append(dict(prn=prn, elev=el, azim=az + t * 7e-5, snr=22 + rng.gauss(0, 2), status=1, system=sysc))
        return out
    for prn, sysc, el, az in SAT_BASE:
        elev = max(0.05, el - t * 2e-5)
        if mode == "flat":
            snr, status = 47.0 + rng.uniform(-0.4, 0.4), 2
        else:
            snr = min(49.0, max(25.0, 28 + 16 * math.sin(elev) + rng.gauss(0, 1.5)))
            status = 2 if elev > 0.17 else 1
        out.append(dict(prn=prn, elev=elev, azim=az + t * 7e-5, snr=snr, status=status, system=sysc))
    return out


# ---------------------------------------------------------------------------
# AIS targets
# ---------------------------------------------------------------------------

LOST_S = {"A": 180.0, "B": 360.0, "SART": 180.0}   # F-AIS-2 class lost times


def rot90(e, n):
    return -n, e


class Target:
    def __init__(self, mmsi, cls, name, lat0, lon0, v, heading, nav_status, ship_type,
                 length, beam, call="OHXX", t_on=0.0, t_off=1e9, segs=None, seed=0):
        self.mmsi, self.cls, self.name = mmsi, cls, name
        self.lat0, self.lon0, self.v, self.heading = lat0, lon0, v, heading
        self.nav_status, self.ship_type, self.length, self.beam = nav_status, ship_type, length, beam
        self.call, self.t_on, self.t_off, self.segs = call, t_on, t_off, segs or []
        self.rng = random.Random(seed or mmsi)
        self.sog = math.hypot(*v)
        self.cog = wrap_2pi(math.atan2(*v)) if self.sog > 0.01 else 0.0
        self.reports = []       # (t, lat, lon_reported..., sog, cog) as emitted

    def true_pos(self, t):
        return offset(self.lat0, self.lon0, self.v[0] * t, self.v[1] * t)

    def reported(self, t, k):
        lat, lon = self.true_pos(t)
        for g in self.segs:
            if g["t0"] <= t < g["t1"] and (g["kind"] == "offset" or (g["kind"] == "flip" and k % 2 == 1)):
                lat, lon = offset(lat, lon, g["e"], g["n"])
        return lat, lon

    def interval(self):
        if self.cls == "SART":
            return 7.5
        if self.cls == "A":
            if self.sog < 0.5 * KN or self.nav_status in (1, 5):
                return 180.0
            return 10.0 if self.sog < 14 * KN else 6.0
        return 30.0 if self.sog >= 2 * KN else 180.0


def place_target(sim, tc, vt, cpa_m, side):
    """Start position of a target with relative-motion CPA = cpa_m at time tc."""
    i0, i1 = sim.idx(max(0, tc - 30)), sim.idx(min(sim.n * sim.dt - 1, tc + 30))
    vo = (sum(sim.ve[i0:i1 + 1]) / (i1 - i0 + 1), sum(sim.vn[i0:i1 + 1]) / (i1 - i0 + 1))
    rel = (vt[0] - vo[0], vt[1] - vo[1])
    m = math.hypot(*rel)
    u = (rel[0] / m, rel[1] / m)
    r = rot90(*u)
    r = (r[0] * cpa_m * side, r[1] * cpa_m * side)
    plat, plon = sim.pos(tc)
    tlat, tlon = offset(plat, plon, r[0], r[1])
    return offset(tlat, tlon, -vt[0] * tc, -vt[1] * tc)


BASE_STATIONS = [(2300102, 59.7790, 21.3700), (2300109, 59.8167, 22.3333)]


def own_cog_mean(sim, tc):
    i0, i1 = sim.idx(max(0, tc - 30)), sim.idx(tc + 30)
    e = sum(sim.ve[i0:i1 + 1]); n = sum(sim.vn[i0:i1 + 1])
    return wrap_2pi(math.atan2(e, n))


def light_traffic(sim):
    c = own_cog_mean(sim, 900)
    out = []
    la, lo = place_target(sim, 1500, vec(11 * KN, c + math.pi + 0.3), 2.2 * NM, 1)
    out.append(Target(230123450, "A", "NORDIC TERN", la, lo, vec(11 * KN, c + math.pi + 0.3), c + math.pi + 0.3, 0, 70, 112, 18))
    la, lo = place_target(sim, 2400, vec(14 * KN, c - 1.2), 1.6 * NM, -1)
    out.append(Target(230987650, "A", "ARCHIPELAGO EXPRESS", la, lo, vec(14 * KN, c - 1.2), c - 1.2, 0, 60, 135, 24))
    la, lo = place_target(sim, 1800, vec(5.5 * KN, c + 0.6), 2.0 * NM, 1)
    out.append(Target(230555010, "B", "KAJSA", la, lo, vec(5.5 * KN, c + 0.6), c + 0.6, None, 37, 10.5, 3.4, "OF5521"))
    return out


# ---------------------------------------------------------------------------
# Scenario builder
# ---------------------------------------------------------------------------

class Scenario:
    def __init__(self, name, duration, desc, gnss=None, orca=None, paddle=None, gnss2=None,
                 targets=None, events=None, expect=None, route=None, start_gnss2=300.0, seed=28, extra=None, cfg=None, optional=False):
        self.name, self.duration, self.desc = name, duration, desc
        self.gseg, self.oseg, self.pseg = gnss or [], orca or [], paddle or []
        self.g2 = gnss2
        self.targets_fn = targets
        self.events, self.expect = events or [], expect or []
        self.route, self.seed, self.extra = route, seed, extra or {}
        self.start_gnss2 = start_gnss2
        self.cfg = cfg or {}           # extra boatsim.SimConfig fields (wind, depth, ...)
        self.optional = optional       # only generated when named with --only


def active(segs, t, kind=None):
    for g in segs:
        if g["t0"] <= t < g["t1"] and (kind is None or g["kind"] == kind):
            return g
    return None


def build(sc, outdir):
    cfg = bs.SimConfig(seed=sc.seed, **sc.cfg)
    if sc.route:
        cfg.route = sc.route
    sim = bs.Sim(sc.duration, cfg)
    rng = random.Random(sc.seed + 1)
    gn = Gnss(sim, sc.gseg)
    bus = N.Bus()
    D = N.DEVICES
    T = sc.duration
    utc = lambda t: START_EPOCH + t
    sat_rng = random.Random(sc.seed + 2)

    keys = ["orca", "gst", "gdt", "gnd", "ais"]
    N.announce_devices(bus, 0.0, keys)
    if sc.g2:
        N.announce_devices(bus, sc.start_gnss2, ["gnss2"])

    def stream(period, phase, fn, jit=0.0005):
        k = 0
        while True:
            t = phase + k * period
            if t > T + 1e-9:
                break
            fn(round(t, 3), k, t + jit)
            k += 1

    orca = D["orca"].addr
    sid = lambda t: int(t) % 250

    def ok_pos(t):
        return gn.state(t)

    def gnss_alive(t):
        return active(sc.gseg, t, "silent") is None

    def f_pos(t, k, tx):
        st = ok_pos(t)
        if st["mode"] == "silent":
            return
        if st["mode"] == "nofix":
            bus.send(tx, orca, 129025, N.enc_pos_rapid(None, None))
        else:
            bus.send(tx, orca, 129025, N.enc_pos_rapid(st["lat"], st["lon"]))
    stream(0.1, 0.0, f_pos, 0.0008)

    def f_cs(t, k, tx):
        st = ok_pos(t)
        if st["mode"] == "silent":
            return
        if st["mode"] == "nofix":
            bus.send(tx, orca, 129026, N.enc_cog_sog(sid(t), None, None))
        else:
            sog = max(0.0, st["sog"] + random.Random(k).gauss(0, 0.03))
            bus.send(tx, orca, 129026, N.enc_cog_sog(sid(t), st["cog"] + random.Random(k + 7).gauss(0, 0.004), sog))
    stream(0.1, 0.0, f_cs, 0.0016)

    def f_gnss(t, k, tx):
        st = ok_pos(t)
        if st["mode"] == "silent":
            return
        u = utc(t) + st["toff"]
        if st["mode"] == "nofix":
            bus.send(tx, orca, 129029, N.enc_gnss_pos(sid(t), None, None, None, None, 2, 0, 0, 0, None, None, None))
            return
        used = sum(1 for s in sat_list(t, st["snr"], random.Random(k)) if s["status"] == 2)
        bus.send(tx, orca, 129029, N.enc_gnss_pos(sid(t), u, st["lat"], st["lon"], st["alt"], 2, 1, 0, used,
                                                  st["hdop"], 1.6, 21.0))
    stream(1.0, 0.0, f_gnss, 0.002)

    def f_dop(t, k, tx):
        st = ok_pos(t)
        if st["mode"] == "nofix":
            bus.send(tx, orca, 129539, N.enc_gnss_dops(sid(t), 3, 0, None, None, None))
        else:
            bus.send(tx, orca, 129539, N.enc_gnss_dops(sid(t), 3, 2, st["hdop"], 1.1, 0.7))
    stream(1.0, 0.3, f_dop, 0.0)

    def f_sats(t, k, tx):
        st = ok_pos(t)
        mode = "jam" if st["mode"] in ("silent", "nofix") else st["snr"]
        bus.send(tx, orca, 129540, N.enc_gnss_sats(sid(t), sat_list(t, mode, sat_rng)))
    stream(1.0, 0.5, f_sats, 0.0)

    def f_time(t, k, tx):
        st = ok_pos(t)
        if st["mode"] in ("silent", "nofix"):
            return
        bus.send(tx, orca, 126992, N.enc_system_time(sid(t), 0, utc(t) + st["toff"]))
    stream(1.0, 0.7, f_time, 0.0)

    def head_alive(t):
        return active(sc.oseg, t, "heading_silent") is None
    noise = random.Random(sc.seed + 3)

    def f_head(t, k, tx):
        if not head_alive(t):
            return
        i = sim.idx(t)
        mag = sim.hdg[i] - bs.variation_rad(sim.lat[i], sim.lon[i]) + cfg.compass_dev_deg * D2R + noise.gauss(0, 0.0025)
        bus.send(tx, orca, 127250, N.enc_heading(sid(t), mag, None, None, 1))
    stream(0.1, 0.0, f_head, 0.0024)

    def f_rot(t, k, tx):
        if not head_alive(t):
            return
        i = sim.idx(t)
        bus.send(tx, orca, 127251, N.enc_rot(sid(t), sim.rot[i] + noise.gauss(0, 0.0006)))
    stream(0.2, 0.1, f_rot, 0.0032)

    def f_att(t, k, tx):
        if not head_alive(t):
            return
        i = sim.idx(t)
        roll = sim.roll[i] + 0.035 * math.sin(2 * math.pi * t / 6.5) + noise.gauss(0, 0.002)
        pitch = sim.pitch[i] + 0.017 * math.sin(2 * math.pi * t / 5.1 + 1) + noise.gauss(0, 0.001)
        bus.send(tx, orca, 127257, N.enc_attitude(sid(t), None, pitch, roll))
    stream(0.2, 0.0, f_att, 0.004)

    def f_var(t, k, tx):
        if not head_alive(t):
            return
        i = sim.idx(t)
        bus.send(tx, orca, 127258, N.enc_variation(sid(t), 9, START_EPOCH // 86400, bs.variation_rad(sim.lat[i], sim.lon[i])))
    stream(1.0, 0.4, f_var, 0.0045)

    def f_twind(t, k, tx):
        if not head_alive(t):
            return
        i = sim.idx(t)
        bus.send(tx, orca, 130306, N.enc_wind(sid(t), sim.tws[i], sim.twa[i], 4))
    stream(0.5, 0.2, f_twind, 0.005)

    gnd = D["gnd"].addr

    def f_awind(t, k, tx):
        i = sim.idx(t)
        bus.send(tx, gnd, 130306, N.enc_wind(sid(t), max(0, sim.aws[i] + noise.gauss(0, 0.15)),
                                               sim.awa[i] + noise.gauss(0, 0.01), 2))
    stream(0.1, 0.0, f_awind, 0.003)

    gst, gdt = D["gst"].addr, D["gdt"].addr
    log = {"total": 1234567.0, "trip": 0.0, "last": 0.0}

    def f_stw(t, k, tx):
        i = sim.idx(t)
        stw = sim.stw[i] * cfg.log_factor + noise.gauss(0, 0.02)
        g = active(sc.pseg, t, "fouled")
        if g:
            stw = g["stw_kn"] * KN + abs(noise.gauss(0, 0.02))
        stw = max(0.0, stw)
        log["total"] += stw * (t - log["last"]); log["trip"] += stw * (t - log["last"]); log["last"] = t
        bus.send(tx, gst, 128259, N.enc_speed(sid(t), stw, None, 0))
    stream(1.0, 0.1, f_stw, 0.0)
    stream(5.0, 2.0, lambda t, k, tx: bus.send(tx, gst, 128275, N.enc_dist_log(utc(t), log["total"], log["trip"])))
    stream(2.0, 1.0, lambda t, k, tx: bus.send(tx, gst, 130312, N.enc_temperature(sid(t), 0, 0, 290.35 + 0.02 * math.sin(t / 300))))
    stream(1.0, 0.6, lambda t, k, tx: bus.send(tx, gdt, 128267, N.enc_depth(sid(t), sim.at("depth", t) + noise.gauss(0, 0.05), 0.4, 100)))
    stream(2.0, 1.5, lambda t, k, tx: bus.send(tx, gdt, 130312, N.enc_temperature(sid(t), 1, 0, 290.30)))

    # --- second GNSS source -------------------------------------------------
    g2 = D["gnss2"].addr
    g2rng = random.Random(sc.seed + 4)
    if sc.g2:
        def g2_state(t):
            i = sim.idx(t)
            lat, lon = offset(sim.lat[i], sim.lon[i], g2rng.gauss(0, 2.0), g2rng.gauss(0, 2.0))
            for g in sc.g2["segs"]:
                if g["t0"] <= t < g["t1"]:
                    lat, lon = offset(lat, lon, g["e"], g["n"])
            return lat, lon, i

        def f_g2(t, k, tx):
            if t < sc.start_gnss2 + 1:
                return
            lat, lon, i = g2_state(t)
            bus.send(tx, g2, 129025, N.enc_pos_rapid(lat, lon))
            bus.send(tx + 0.003, g2, 129026, N.enc_cog_sog(sid(t), sim.cog[i], sim.sog[i]))
            bus.send(tx + 0.006, g2, 129029, N.enc_gnss_pos(sid(t), utc(t), lat, lon, 2.0, 0, 1, 0, 9, 1.0, 1.7, 21.0))
        stream(1.0, 0.0, f_g2, 0.0011)

    # --- AIS -------------------------------------------------------------------
    ais = D["ais"].addr
    targets = sc.targets_fn(sim) if sc.targets_fn else light_traffic(sim)
    aseq = {}
    for tg in targets:
        ph = tg.rng.uniform(0, 5)
        k, t = 0, max(tg.t_on, 0.0) + ph
        stat_next = tg.t_on + tg.rng.uniform(1, 8)
        while t < min(T, tg.t_off):
            if t >= stat_next and tg.cls != "SART":
                if tg.cls == "A":
                    bus.send(t + 0.01, ais, 129794, N.enc_ais_class_a_static(
                        tg.mmsi, 9000000 + tg.mmsi % 1000000, tg.call, tg.name, tg.ship_type, tg.length, tg.beam,
                        tg.beam / 2, tg.length * 0.8, START_EPOCH + 86400 * 2, 4.5, "TURKU"))
                else:
                    bus.send(t + 0.01, ais, 129809, N.enc_ais_b_static_a(tg.mmsi, tg.name))
                    bus.send(t + 0.05, ais, 129810, N.enc_ais_b_static_b(tg.mmsi, tg.ship_type, "SRT", tg.call, tg.length,
                                                                         tg.beam, tg.beam / 2, tg.length * 0.7))
                stat_next += 360.0
            lat, lon = tg.reported(t, k)
            ts = int(utc(t)) % 60
            if tg.cls == "A" or tg.cls == "SART":
                ns = 14 if tg.cls == "SART" else tg.nav_status
                hd = None if tg.cls == "SART" else tg.heading
                bus.send(t + 0.02, ais, 129038, N.enc_ais_class_a(1, tg.mmsi, lat, lon, 1, ts, tg.cog, tg.sog, hd, 0.0, ns))
            else:
                bus.send(t + 0.02, ais, 129039, N.enc_ais_class_b(tg.mmsi, lat, lon, 1, ts, tg.cog, tg.sog, tg.heading))
            tg.reports.append((round(t, 3), lat, lon, tg.sog / KN, math.degrees(tg.cog)))
            t += tg.interval()
            k += 1
    for bi, (mmsi, blat, blon) in enumerate(BASE_STATIONS):
        t = 3.0 + 4.0 * bi
        while t < T:
            bus.send(t, ais, 129793, N.enc_ais_utc(mmsi, blat, blon, utc(t)))
            t += 10.0

    # --- write -------------------------------------------------------------------
    os.makedirs(outdir, exist_ok=True)
    frames = bus.sorted_frames()
    cd = os.path.join(outdir, sc.name + ".candump")
    N.write_candump(cd, frames, START_EPOCH)
    truth = make_truth(sc, sim, gn, targets, cfg, len(frames), keys)
    with open(os.path.join(outdir, sc.name + ".truth.json"), "w") as f:
        json.dump(truth, f, separators=(",", ":"))
    print("%-28s %7d frames %6.1f MB" % (sc.name, len(frames), os.path.getsize(cd) / 1e6))


# ---------------------------------------------------------------------------
# Truth
# ---------------------------------------------------------------------------

def r7(x):
    return None if x is None else round(x, 7)


def own_v_trail(sim, t, w=10):
    i0, i1 = sim.idx(max(0, t - w)), sim.idx(t)
    c = i1 - i0 + 1
    return sum(sim.ve[i0:i1 + 1]) / c, sum(sim.vn[i0:i1 + 1]) / c


def own_v_smooth(sim, t, w=30):
    i0, i1 = sim.idx(max(0, t - w)), sim.idx(min(sim.n * sim.dt - 0.1, t + w))
    c = i1 - i0 + 1
    return sum(sim.ve[i0:i1 + 1]) / c, sum(sim.vn[i0:i1 + 1]) / c


def ais_truth(sim, tg, T):
    """CPA/TCPA and expected alarm level timeline (SPEC 7, F-AIS-7/8, 6.8)."""
    # position-suspect flag from the report sequence
    flags = []          # (t, flagged)
    prev, good = None, 3
    for (t, lat, lon, sog, cog) in tg.reports:
        if prev is not None:
            d = bs.dist_m(prev[1], prev[2], lat, lon)
            v = d / max(t - prev[0], 1e-3)
            if v > 50 * KN or d > 1 * NM:
                good = 0
            else:
                good = min(good + 1, 99)
        flags.append((t, good < 3))      # jump report does not count; cleared by the 3rd consistent report after it
        prev = (t, lat, lon)
    level_tl, last = [], None
    rep = tg.reports
    j = 0
    cpa_min = (1e18, None)
    RANK = {"none": 0, "warning": 1, "proximity": 2, "danger": 3}
    applied, window = "none", []        # applied level, raw levels of the last 15 s
    series = []
    for ti in range(0, int(T)):
        t = float(ti)
        while j + 1 < len(rep) and rep[j + 1][0] <= t:
            j += 1
        if not rep or rep[0][0] > t or t > rep[-1][0] + LOST_S[tg.cls] * (2 if tg.cls == "SART" else 1):
            lvl = "none"
            applied, window = "none", []
        else:
            kk = j
            tl, tla, tlo = rep[kk][0], rep[kk][1], rep[kk][2]
            plat, plon = offset(tla, tlo, tg.v[0] * (t - tl), tg.v[1] * (t - tl))
            olat, olon = sim.pos(t)
            e, n = delta(olat, olon, plat, plon)
            vo = own_v_trail(sim, t)            # EMA tau 10 s ~ trailing 10 s mean
            rv = (tg.v[0] - vo[0], tg.v[1] - vo[1])
            rr = math.hypot(e, n)
            v2 = rv[0] ** 2 + rv[1] ** 2
            tcpa = -(e * rv[0] + n * rv[1]) / v2 if v2 > 1e-9 else -1.0
            cpa = math.hypot(e + rv[0] * tcpa, n + rv[1] * tcpa) if tcpa > 0 else None
            if ti % 30 == 0:
                series.append([ti, round(rr, 1), None if cpa is None else round(cpa, 1), round(tcpa, 1)])
            if tg.mmsi // 1000000 in (970, 972, 974):
                applied, window, lvl = "sart", [], "sart"
            elif flags[kk][1]:
                applied, window, lvl = "none", [], "none"          # muted: immediate
            else:
                at_rest = tg.sog < 0.5 * KN and sim.sog[sim.idx(t)] < 0.5 * KN
                held = applied
                raw = "none"
                if cpa is not None and not at_rest:
                    if cpa < 0.5 * NM and tcpa < 720 or (held == "danger" and cpa < 0.5 * NM * 1.15 and tcpa < 720 + 120):
                        raw = "danger"
                    elif cpa < 1.0 * NM and tcpa < 1200 or (held == "warning" and cpa < 1.0 * NM * 1.15 and tcpa < 1200 + 120):
                        raw = "warning"
                exempt = tg.sog < 0.5 * KN and tg.nav_status in (1, 5)
                if not exempt and (rr < 0.25 * NM or (held == "proximity" and rr < 0.25 * NM * 1.15)) and RANK[raw] < RANK["proximity"]:
                    raw = "proximity"
                window = [(tt, r) for tt, r in window if t - tt < 15] + [(t, raw)]
                if RANK[raw] >= RANK[applied]:
                    applied = raw                                   # raise immediately
                else:
                    top = max((r for _, r in window), key=lambda r: RANK[r])
                    if RANK[top] < RANK[applied] and t - window[0][0] >= 14:
                        applied = top                               # lower after 15 s dwell
                lvl = applied
            ttlat, ttlon = tg.true_pos(t)
            dd = bs.dist_m(olat, olon, ttlat, ttlon)
            if dd < cpa_min[0]:
                cpa_min = (dd, t)
        if lvl != last:
            level_tl.append({"t_s": t, "level": lvl})
            last = lvl
    return {
        "mmsi": tg.mmsi, "class": tg.cls, "name": tg.name, "nav_status": 14 if tg.cls == "SART" else tg.nav_status,
        "sog_kn": round(tg.sog / KN, 3), "cog_deg": round(math.degrees(tg.cog), 2),
        "true_closest_approach_m": round(cpa_min[0], 1) if cpa_min[1] is not None else None,
        "true_closest_approach_t_s": cpa_min[1],
        "expected_alarm_timeline": level_tl,
        "cpa_tcpa_series": {"cols": ["t_s", "range_m", "cpa_m", "tcpa_s"], "rows": series, "note": "own velocity = trailing 10 s mean, target constant velocity"},
        "pos_suspect_expected": _flag_windows(flags),
        "reports": [[r[0], r7(r[1]), r7(r[2]), round(r[3], 3), round(r[4], 2)] for r in tg.reports],
    }


def _flag_windows(flags):
    out, start = [], None
    for t, f in flags:
        if f and start is None:
            start = t
        if not f and start is not None:
            out.append({"from_s": start, "cleared_by_s": t})
            start = None
    if start is not None:
        out.append({"from_s": start, "cleared_by_s": None})
    return out


def make_truth(sc, sim, gn, targets, cfg, nframes, keys):
    T = int(sc.duration)
    ts = list(range(T + 1))
    ix = [sim.idx(t) for t in ts]
    rep_lat, rep_lon = [], []
    for t in ts:
        st = gn.state(float(t))
        if st["mode"] in ("silent", "nofix"):
            rep_lat.append(None); rep_lon.append(None)
        else:
            rep_lat.append(r7(st["lat"])); rep_lon.append(r7(st["lon"]))
    return {
        "format": 1,
        "scenario": sc.name, "description": sc.desc,
        "start_utc": iso(0), "start_epoch_s": START_EPOCH, "duration_s": T,
        "frames": nframes,
        "meta": {
            "start_pos": list(cfg.route[0]),
            "current": {"set_deg_towards": cfg.current_set_deg, "drift_kn": cfg.current_kn},
            "leeway_k": cfg.leeway_k,
            "hidden_compass_error_deg": cfg.compass_dev_deg,
            "hidden_log_factor": cfg.log_factor,
            "variation_note": "sent heading is magnetic = true - variation + compass_error; 127258 variation is the sim model (about +9 deg), not WMM",
            "wind": {"twd_deg": cfg.twd0_deg, "tws_kn": cfg.tws0_kn},
            "devices": {k: {"addr": N.DEVICES[k].addr, "name64": "0x%016X" % N.DEVICES[k].name, "model": N.DEVICES[k].model} for k in keys + (["gnss2"] if sc.g2 else [])},
            "base_stations": [{"mmsi": m, "lat": a, "lon": b} for m, a, b in BASE_STATIONS],
            "roll_sign": "starboard-down positive (wind from starboard gives negative roll)",
            "gnss_second_source_appears_s": sc.start_gnss2 if sc.g2 else None,
        },
        "startup": {"note": "display never starts TRUSTED (SPEC 6.8); expect TRUSTED by trusted_by_s", "trusted_by_s": 75},
        "track": {"t_s": ts,
                  "lat": [r7(sim.lat[i]) for i in ix], "lon": [r7(sim.lon[i]) for i in ix],
                  "hdg_true_deg": [round(math.degrees(sim.hdg[i]), 2) for i in ix],
                  "ctw_deg": [round(math.degrees(sim.ctw[i]), 2) for i in ix],
                  "stw_kn": [round(sim.stw[i] / KN, 3) for i in ix],
                  "sog_kn": [round(sim.sog[i] / KN, 3) for i in ix],
                  "cog_deg": [round(math.degrees(sim.cog[i]), 2) for i in ix],
                  "tws_kn": [round(sim.tws[i] / KN, 2) for i in ix],
                  "twd_deg": [round(math.degrees(sim.twd[i]), 1) for i in ix],
                  "heel_deg": [round(math.degrees(sim.roll[i]), 2) for i in ix]},
        "gnss_reported": {"lat": rep_lat, "lon": rep_lon,
                          "note": "primary GNSS (Orca) position at each whole second as encoded in 129025/129029; null = not sent or no fix"},
        "events": sc.events, "expect": sc.expect,
        "ais_targets": [ais_truth(sim, tg, T) for tg in targets],
        "extra": sc.extra,
    }


# ---------------------------------------------------------------------------
# Scenario definitions
# ---------------------------------------------------------------------------

def ev(i, t, kind, desc):
    return {"id": i, "t_s": t, "type": kind, "desc": desc}


def ex(event, state_in, reached_by, hold_through, **kw):
    d = {"event": event, "state_in": state_in, "reached_by_s": reached_by, "hold_through_s": hold_through}
    d.update(kw)
    return d


EP = ["REJECTED", "LOST"]



# EP uncertainty model of navcore (SPEC 6.5, components/navcore/README.md):
# r = r_fix + a * distance_run + b * t, grown incrementally; x3 on the last heading,
# (speed + b) per second without heading.
EP_A, EP_B, EP_RFIX = 0.04, 0.25 * KN, 10.0
EP_MODEL = {"a": EP_A, "b_kn": 0.25, "r_fix_m": EP_RFIX, "hdg_lost_k": 3, "hdg_hold_s": 120, "hdg_stale_s": 5}


def drag_deadlines(rate_kn=2.0, s_lo=2.5, s_hi=3.7):
    """Offset after d seconds is v*d.  G3 (anchored comparison, SPEC 6.4 + navcore README)
    suspects at max(50 m, 3 r), r = r_fix + (a*s + b)*age of the anchor.  Anchors are
    30 s apart, so the best anchor is 0..30 s older than the drag start."""
    v = rate_kn * KN

    def cross(age, s):
        for d in range(1, 3000):
            if v * d > max(50.0, 3 * (EP_RFIX + (EP_A * s + EP_B) * (d + age))):
                return d
        return 3000
    lo = cross(0, s_lo)
    hi = max(cross(30, s_hi), 30 + cross(0, s_hi))
    return lo, hi


def r_reaches(limit_m, t_gnss_lost, t_hdg_lost, s=3.1):
    """Time at which r(t) exceeds limit_m (heading lost while in EP mode)."""
    r, t = EP_RFIX, float(t_gnss_lost)
    t_k3 = t_hdg_lost + EP_MODEL["hdg_stale_s"]
    t_inv = t_k3 + EP_MODEL["hdg_hold_s"]
    while r < limit_m and t < t_gnss_lost + 20000:
        if t < t_k3:
            r += (EP_A * s + EP_B)
        elif t < t_inv:
            r += 3 * (EP_A * s + EP_B)
        else:
            r += s + EP_B
        t += 1
    return t


def scenarios(normal_dur, with_helsinki=False):
    DRAG_LO, DRAG_HI = drag_deadlines()
    R_AIS = r_reaches(0.5 * NM, 600, 720)
    S = []
    S.append(Scenario("normal_sail", normal_dur, "Normal sail, good GNSS throughout, light AIS traffic.",
                      expect=[ex(None, ["TRUSTED"], 75, normal_dur, note="no alarms expected")]))

    S.append(Scenario("gnss_dropout_30min", 3600, "(a) GNSS position PGNs silent for 30 min (G1 -> LOST), then GNSS returns.",
                      gnss=[dict(kind="silent", t0=900, t1=2700)],
                      events=[ev("E1", 900, "gnss_silent_start", "129025/6/29 and 126992 stop; 129540 shows 3 weak sats"),
                              ev("E2", 2700, "gnss_return", "positions resume, inside EP uncertainty")],
                      expect=[ex("E1", EP, 912, 2700, alarm="gnss_lost", ep_error_within_r_t=True),
                              ex("E2", ["TRUSTED"], 2775, 3600, note="auto-recover after 60 s consistent")]))

    S.append(Scenario("gnss_dropout_nofix", 2400, "(a2) Receiver stays on the bus but has no fix for 10 min (method 0, NA position, 0-3 weak sats).",
                      gnss=[dict(kind="nofix", t0=900, t1=1500)],
                      events=[ev("E1", 900, "gnss_nofix_start", "129029 method=0, positions NA"),
                              ev("E2", 1500, "gnss_fix_back", "fix returns")],
                      expect=[ex("E1", EP, 906, 1500, note="G2 reject (no fix); position messages still arrive but are NA"),
                              ex("E2", ["TRUSTED"], 1575, 2400)]))

    S.append(Scenario("gnss_jump_20nm", 2400, "(b) Position jumps 20 NM (bearing 010, inland) at 600 s, altitude 650 m, GNSS time +12 s, flat SNR pattern; ends at 1500 s.",
                      gnss=[dict(kind="jump", t0=600, t1=1500, dist_nm=20.0, brg_deg=10.0, alt=650.0, time_off=12.0)],
                      events=[ev("E1", 600, "spoof_jump", "reported position +20 NM, alt 650 m, time +12 s, all SNR 47 dB"),
                              ev("E2", 1500, "spoof_end", "true position returns")],
                      expect=[ex("E1", EP, 603, 1500, checks=["G3", "G4", "G7", "G8", "G10"], alarm="gnss_rejected", never_auto_accept_while_spoofed=True),
                              ex("E2", ["TRUSTED"], 1575, 2400)]))

    S.append(Scenario("gnss_drag_2kn", 2400, "(c) Reported position dragged away at 2 kn perpendicular (starboard of COG) from 600 s to the end.",
                      gnss=[dict(kind="drag", t0=600, t1=1e9, rate_kn=2.0)],
                      events=[ev("E1", 600, "drag_start", "offset grows 1.03 m/s at COG+90")],
                      expect=[ex("E1", ["SUSPECT", "REJECTED"], 600 + DRAG_HI + 5, 600 + DRAG_HI + 25,
                                 suspect_not_before_s=600 + DRAG_LO - 5,
                                 note="G3: innovation > max(50 m, 3 r(t)), r = r_fix + (a*STW + b)*t from the anchor; see README"),
                              ex("E1", EP, 600 + DRAG_HI + 25, 2400, alarm="gnss_rejected", note="suspect for 15 s -> reject (+5 s margin)")],
                      extra={"ep_model": EP_MODEL, "drag_suspect_window_s": [600 + DRAG_LO, 600 + DRAG_HI]}))

    S.append(Scenario("gnss_frozen", 2400, "(d) Position and COG/SOG frozen 600-1200 s while the boat keeps sailing; time keeps running.",
                      gnss=[dict(kind="freeze", t0=600, t1=1200)],
                      events=[ev("E1", 600, "freeze_start", "lat/lon/COG/SOG constant"),
                              ev("E2", 1200, "freeze_end", "live positions resume (about 1 NM from the frozen point)")],
                      expect=[ex("E1", ["SUSPECT", "REJECTED"], 645, 665, checks=["G3", "G11"]),
                              ex("E1", EP, 670, 1200, checks=["G11"]),
                              ex("E2", ["TRUSTED"], 1275, 2400, note="true position is inside r(t) of EP")]))

    S.append(Scenario("gnss_time_jump_3h", 2400, "(e) GNSS time (126992 and 129029) jumps +3 h at 600 s until 1200 s; positions stay correct; AIS base-station UTC stays correct.",
                      gnss=[dict(kind="timejump", t0=600, t1=1200, offset_s=10800.0)],
                      events=[ev("E1", 600, "time_jump", "GNSS UTC +10800 s"),
                              ev("E2", 1200, "time_back", "GNSS UTC correct again")],
                      expect=[ex("E1", EP, 603, 1200, checks=["G7"], clock_must_stay_within_s=2,
                                 note="clock must follow AIS base-station UTC (129793), not GNSS"),
                              ex("E2", ["TRUSTED"], 1275, 2400)]))

    segs2 = [dict(t0=600, t1=900, e=150.0, n=0.0), dict(t0=1200, t1=1500, e=0.0, n=-926.0)]
    S.append(Scenario("gnss_second_source", 2400, "(f) A second GNSS (Garmin, addr 24) appears at 300 s; it disagrees by 150 m (600-900 s) and 0.5 NM (1200-1500 s). The Orca stays correct.",
                      gnss2=dict(segs=segs2),
                      events=[ev("E0", 300, "second_gnss_appears", "G9 becomes active; both sources agree"),
                              ev("E1", 600, "gnss2_offset_150m", ">100 m disagreement"),
                              ev("E2", 900, "gnss2_agrees", "offset removed"),
                              ev("E3", 1200, "gnss2_offset_0p5nm", ">0.3 NM disagreement"),
                              ev("E4", 1500, "gnss2_agrees", "offset removed")],
                      expect=[ex("E0", ["TRUSTED"], 305, 600, g9_active=True),
                              ex("E1", ["SUSPECT"], 603, 900, checks=["G9"]),
                              ex("E2", ["TRUSTED"], 915, 1200),
                              ex("E3", ["SUSPECT"], 1203, 1500, checks=["G9"], note="Orca is consistent with EP and wins; gnss2 is the outlier"),
                              ex("E4", ["TRUSTED"], 1515, 2400)]))

    S.append(Scenario("orca_heading_loss_ep", 3000, "Sec 6.9: GNSS silent 600-1800 s; Orca heading/ROT/attitude/true wind silent 720-1500 s while in EP mode.",
                      gnss=[dict(kind="silent", t0=600, t1=1800)],
                      orca=[dict(kind="heading_silent", t0=720, t1=1500)],
                      events=[ev("E1", 600, "gnss_silent_start", "EP mode starts"),
                              ev("E2", 720, "heading_lost", "127250/127251/127257 stop"),
                              ev("E3", 1500, "heading_back", "heading resumes"),
                              ev("E4", 1800, "gnss_return", "positions resume")],
                      expect=[ex("E1", ["LOST", "REJECTED"], 612, 845),
                              ex("E2", ["LOST", "REJECTED"], 726, 845, alarm="heading_lost", alarm_by_s=730,
                                 ep_valid=True, note="EP continues on the last heading for 120 s (r grows x3)"),
                              ex("E2", ["EP_INVALID"], 855, 1500, alarm="dr_not_possible_no_heading",
                                 ep_valid=True, ep_fields_valid=False,
                                 note="EP_INVALID until the heading returns; nc ep_valid stays true (EP greyed), EP_LAT/LON/RADIUS invalid"),
                              ex("E3", ["LOST", "REJECTED"], 1506, 1800, note="heading back, GNSS still silent: LOST (G1)"),
                              ex("E4", ["TRUSTED"], 1885, 3000, note="auto-recovery allowed: GNSS inside r(t) for 60 s"),
                              {"event": "E2", "kind": "alarm_window", "alarm": "ais_unreliable",
                               "from_s": min(R_AIS, 846 + 5), "from_tolerance_s": 30, "until_s": 1885,
                               "note": "SPEC F-AIS-11: raised while EP uncertainty > 0.5 NM OR while no position exists "
                                       "(EP_INVALID, entered at 846 s = heading loss + 120 s hold; + 5 s debounce), whichever first"}],
                      extra={"ep_model": EP_MODEL, "r_exceeds_0p5nm_at_s": R_AIS}))

    S.append(Scenario("paddlewheel_fouled", 3000, "Paddlewheel fouled: STW 0.2 kn from 600 s while SOG about 6 kn; GNSS dropout 1500-2100 s afterwards.",
                      paddle=[dict(kind="fouled", t0=600, t1=1e9, stw_kn=0.2)],
                      gnss=[dict(kind="silent", t0=1500, t1=2100)],
                      events=[ev("E1", 600, "log_fouled", "128259 STW 0.2 kn"),
                              ev("E2", 1500, "gnss_silent_start", "EP must use the SOG/COG-derived water speed model"),
                              ev("E3", 2100, "gnss_return", "")],
                      expect=[ex("E1", ["TRUSTED"], 600, 1500, alarm="log_failed", alarm_by_s=670,
                                 note="STW<0.3 kn while SOG>2 kn for >60 s; current estimate must not learn from the fouled log"),
                              ex("E2", EP, 1512, 2100, ep_error_within_r_t=True, ep_uses="sog_derived_stw"),
                              ex("E3", ["TRUSTED"], 2175, 3000)]))

    S.append(Scenario("ais_geometries", 2400, "AIS geometries on a steady course: head-on, crossing, overtaking, diverging, SART, anchored, spoofed-position target.",
                      route=[(60.07, 22.20), (59.50, 21.00)], targets=ais_targets,
                      events=[ev("A1", 1200, "cpa_head_on", "head-on CPA about 0.10 NM"),
                              ev("A2", 1500, "cpa_crossing", "crossing and overtaking CPA times"),
                              ev("A3", 900, "sart_on", "AIS-SART 970123456 starts"),
                              ev("A4", 600, "ais_spoof_jump", "target 230777001 reports jump 3 NM"),
                              ev("A5", 1500, "ais_spoof_flipflop", "target alternates true/false positions")],
                      expect=[], extra={"alarm_rules": "per target expected_alarm_timeline (SPEC 7 F-AIS-7/8, 6.8); tolerance +-30 s"}))
    if with_helsinki:
        S.append(helsinki_scenario())
    return S


# ---------------------------------------------------------------------------
# helsinki_sail: live desk simulation (tools/serial_replay/run_helsinki.ps1)
# ---------------------------------------------------------------------------
# Closed loop of about 23 NM in the open Gulf of Finland south of Helsinki (lat 59.94-60.01 N, lon 24.84-25.04 E:
# at least 5 NM from Harmaja (60.105 N 24.975 E) and Suomenlinna (60.145 N 24.988 E), the Porkkala coast is
# west of 24.45 E).  SW wind: the boat reaches east, runs north, tacks (277/177 deg, 50 deg to the wind)
# back west and bears away onto the first leg.  The route starts in the middle of the first leg and the
# run ends where it started, with the same heading, so the file can be streamed in a loop without a visible seam.
HEL_START = (59.965, 24.85)
HEL_TWD = 227.0


def helsinki_route():
    def d(h):
        h = math.radians(h)
        return math.sin(h), math.cos(h)
    p = HEL_START
    pts = [p]
    for hdg, nm in [(105, 6.0), (355, 4.0), (277, 2.5), (177, 1.4), (277, 2.5), (177, 1.4)]:
        p = offset(p[0], p[1], *vec(nm * NM, math.radians(hdg)))
        pts.append(p)
    # last tack leg (277) and the run back onto the first leg (105) close the loop exactly
    e, n = delta(p[0], p[1], *HEL_START)
    e, n = e / NM, n / NM
    u, v = d(277), d(105)
    det = u[0] * v[1] - u[1] * v[0]
    a3 = (e * v[1] - n * v[0]) / det
    pts.append(offset(p[0], p[1], *vec(a3 * NM, math.radians(277))))
    s0 = ((pts[0][0] + pts[1][0]) / 2, (pts[0][1] + pts[1][1]) / 2)      # start in the middle of leg 1
    return [s0] + pts[1:] + [pts[0], s0]


def helsinki_cfg():
    return dict(twd0_deg=HEL_TWD, tws0_kn=12.0, current_kn=0.3, current_set_deg=250.0,
                depth_mean=38.0, depth_a1=12.0, depth_a2=5.0)


def helsinki_duration():
    """Time (s) when the boat is closest to the start point again after the last waypoint."""
    route = helsinki_route()
    cfg = bs.SimConfig(seed=28, route=route, **helsinki_cfg())
    sim = bs.Sim(6 * 3600.0, cfg)
    i0 = next(i for i in range(int(1800 / sim.dt), sim.n) if bs.dist_m(sim.lat[i], sim.lon[i], *route[0]) < 0.12 * NM)
    i1 = i0 + int(120 / sim.dt)
    # arrival at the last waypoint: take the closest point within the next 2 minutes
    t_best = min(range(i0, i1), key=lambda i: bs.dist_m(sim.lat[i], sim.lon[i], *route[0])) * sim.dt
    return round(t_best, 1)


def cpa_nm(sim, tg, t0, t1):
    best = 1e18
    t = t0
    while t < t1:
        la, lo = tg.true_pos(t)
        pl, po = sim.pos(t)
        best = min(best, bs.dist_m(la, lo, pl, po))
        t += 10.0
    return best / NM


def helsinki_targets(sim):
    """Helsinki-Tallinn ferries (about 22 kn, 170/350 deg, crossing 60.00 N near 24.96 E), a westbound cargo ship
    far to the south and a sailing yacht.  Every ferry crossing is placed so that the closest approach to the own
    boat stays at least 1.1 NM (the nominal crossing longitude is shifted when needed)."""
    T = (sim.n - 1) * sim.dt
    out = []
    ferries = [("GULF EXPRESS", 230991010, 170), ("NORDIC SHUTTLE", 230991020, 350), ("BALTIC LINK", 276001030, 170),
               ("STAR OF HELSINKI", 230991040, 350)]
    k = 0
    tc = 900.0
    while tc < T + 1500:
        name, mmsi, hdg = ferries[k % len(ferries)]
        v = vec(22.0 * KN, math.radians(hdg))
        pick = None
        for dl in [0.0, 0.01, -0.01, 0.02, -0.02, 0.03, -0.03, 0.04, -0.04, 0.05, 0.06, 0.07]:
            lat0, lon0 = offset(60.0, 24.96 + dl, -v[0] * tc, -v[1] * tc)
            tg = Target(mmsi + 1000000 * 0 + 100 * (k // len(ferries)), "A", name, lat0, lon0, v, math.radians(hdg), 0, 60, 212, 31,
                        call="OHF%03d" % (k + 1), t_on=max(0.0, tc - 2400.0), t_off=tc + 2400.0)
            if cpa_nm(sim, tg, max(0.0, tc - 2400.0), min(T, tc + 2400.0)) >= 1.1:
                pick = tg
                break
        if pick is None:
            raise RuntimeError("no ferry crossing found for tc=%d" % tc)
        out.append(pick)
        k += 1
        tc += 1800.0 * 1.0 + (900.0 if k % 2 == 0 else 0.0)
    # cargo ship westbound at 12 kn along 59.86 N (outside the loop), present all the time
    v = vec(12.0 * KN, math.radians(262))
    lat0, lon0 = offset(59.88, 25.35, 0.0, 0.0)
    out.append(Target(230612340, "A", "NORDIC CARGO", lat0, lon0, v, math.radians(262), 0, 70, 148, 22, call="OJCG"))
    # sailing yacht (class B) on the same side of the loop, about 1.5 NM clear at the closest point
    c = own_cog_mean(sim, 7000)
    vt = vec(5.2 * KN, c + 0.6)
    la, lo = place_target(sim, 7000, vt, 1.5 * NM, 1)
    out.append(Target(230555777, "B", "KAJSA", la, lo, vt, c + 0.6, None, 37, 10.5, 3.4, "OF5521"))
    return out


def helsinki_scenario():
    dur = helsinki_duration()
    return Scenario("helsinki_sail", dur,
                    "Live desk simulation: closed 23 NM sail south of Helsinki, SW wind 12 kn, GNSS trusted, Helsinki-Tallinn ferries.",
                    route=helsinki_route(), cfg=helsinki_cfg(), targets=helsinki_targets, optional=True,
                    expect=[ex(None, ["TRUSTED"], 75, dur, note="no alarms expected")])


def ais_targets(sim):
    c = own_cog_mean(sim, 1200)
    out = []

    def mk(mmsi, cls, name, vt, tc, cpa, side, hd, ns, st, ln, bm, **kw):
        la, lo = place_target(sim, tc, vt, cpa, side)
        out.append(Target(mmsi, cls, name, la, lo, vt, hd, ns, st, ln, bm, **kw))

    v = vec(12 * KN, c + math.pi)
    mk(230100001, "A", "NORDIC TERN", v, 1200, 0.10 * NM, 1, c + math.pi, 0, 70, 112, 18)
    v = vec(15 * KN, c - math.pi / 2)
    mk(230100002, "A", "ARCHIPELAGO EXPRESS", v, 1500, 0.10 * NM, 1, c - math.pi / 2, 0, 60, 135, 24)
    v = vec(11 * KN, c + 0.05)
    mk(230100003, "B", "SEA BREEZE", v, 1500, 0.10 * NM, -1, c + 0.05, None, 36, 12.0, 3.8, call="OH3456")
    v = vec(10 * KN, c + 150 * D2R)
    mk(276100004, "A", "BALTIC DIVER", v, -300, 0.80 * NM, 1, c + 150 * D2R, 0, 80, 180, 30)
    # SART: drifting 0.8 kn east, 1.8 NM off the bow quarter at 900 s
    plat, plon = sim.pos(900)
    sla, slo = offset(plat, plon, *vec(1.8 * NM, c + 0.7))
    v = vec(0.8 * KN, math.pi / 2)
    out.append(Target(970123456, "SART", "AIS-SART", *offset(sla, slo, -v[0] * 900, -v[1] * 900), v, 0.0, 14, 0, 0, 0,
                      t_on=900, t_off=1500))
    mk(230100005, "A", "MV LUNA", (0.0, 0.0), 1800, 0.12 * NM, 1, 250 * D2R, 1, 70, 90, 15)
    # spoofed-position target: true CPA 2 NM, fake track would have CPA 0.1 NM
    v = vec(8 * KN, c + 70 * D2R)
    tla, tlo = place_target(sim, 1500, v, 2.0 * NM, 1)
    fla, flo = place_target(sim, 1500, v, 0.10 * NM, 1)
    fe, fn = delta(tla, tlo, fla, flo)
    out.append(Target(230777001, "A", "SPOOF TEST", tla, tlo, v, c + 70 * D2R, 0, 70, 100, 16,
                      segs=[dict(kind="offset", t0=600, t1=1200, e=fe, n=fn),
                            dict(kind="flip", t0=1500, t1=1580, e=fe, n=fn)]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "out"))
    ap.add_argument("--only", default="")
    ap.add_argument("--normal-duration", type=float, default=3600.0,
                    help="seconds for normal_sail (7200 gives about 35 MB)")
    a = ap.parse_args()
    only = set(x for x in a.only.split(",") if x)
    for sc in scenarios(a.normal_duration, with_helsinki="helsinki_sail" in only):
        if sc.name in only or (not only and not sc.optional):
            build(sc, a.out)


if __name__ == "__main__":
    main()
