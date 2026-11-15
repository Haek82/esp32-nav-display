#!/usr/bin/env python3
"""T42a: compare a replay timeline (replay.exe output) with a scenario truth file.

usage: verify.py <truth.json> <timeline.json> [--quiet]
Prints PASS/FAIL/ADVISORY per check, then a RESULT line. Exit code 1 on any FAIL.
Checks that the truth file marks "advisory" are reported but never counted as FAIL.
"""
import json
import sys

STATE_NAMES = ["UNKNOWN", "TRUSTED", "SUSPECT", "REJECTED", "LOST", "EP_INVALID"]
AIS_TOL_S = 30          # truth README: allow about +-30 s on the AIS alarm timeline
POS_SUSPECT_FLAG_TOL_S = 5.0
EP_MODE = ("REJECTED", "LOST", "EP_INVALID")

# truth "alarm" token -> (timeline alarm id, or timeline event type)
ALARM_MAP = {
    "gnss_rejected": ("alarm", "gnss_rejected"),
    "gnss_lost": ("alarm", "gnss_lost"),
    "heading_lost": ("alarm", "heading_lost"),
    "dr_not_possible_no_heading": ("alarm", "dr_not_possible"),
    "log_failed": ("event", "log_failed"),
}


class Result:
    def __init__(self):
        self.rows = []

    def add(self, status, name, detail=""):
        self.rows.append((status, name, detail))

    def counts(self):
        c = {"PASS": 0, "FAIL": 0, "ADVISORY": 0}
        for s, _, _ in self.rows:
            c[s] += 1
        return c


def state_at(states, t):
    i = int(t)
    if i < 0 or i >= len(states):
        return None
    return STATE_NAMES[int(states[i])] if states[i].isdigit() else None


def runs(pred_list):
    """Collapse a list of (t, bool) into [(t0, t1)] runs where bool is True."""
    out, start, last = [], None, None
    for t, ok in pred_list:
        if ok and start is None:
            start = t
        if not ok and start is not None:
            out.append((start, last))
            start = None
        last = t
    if start is not None:
        out.append((start, last))
    return out


def check_expect(res, truth, tl, ev_t, states, bits, samples, ex, idx):
    ev_id = ex.get("event")
    t0 = ev_t.get(ev_id, 0)
    dur = truth["duration_s"]
    t_by = ex["reached_by_s"]
    t_hold = min(ex["hold_through_s"], len(states) - 1, dur)
    advisory = bool(ex.get("advisory"))
    tag = "%s#%d" % (ev_id, idx)

    def add(ok, name, detail):
        if advisory:
            res.add("ADVISORY", "[advisory] " + name, ("(would %s) " % ("pass" if ok else "fail")) + detail)
        else:
            res.add("PASS" if ok else "FAIL", name, detail)

    # state window
    allowed = ex["state_in"]
    bad = [t for t in range(int(t_by), int(t_hold) + 1) if state_at(states, t) not in allowed]
    seen = sorted({state_at(states, t) for t in range(int(t_by), int(t_hold) + 1)})
    if bad:
        runs_bad = runs([(t, t in set(bad)) for t in range(int(t_by), int(t_hold) + 1)])
        first = bad[0]
        detail = "state must be in %s during %d..%d s; violated %d s (first at %d s: %s; runs %s)" % (
            allowed, t_by, t_hold, len(bad), first, state_at(states, first),
            ", ".join("%d-%d" % r for r in runs_bad[:4]))
        add(False, "%s state %s" % (tag, "/".join(allowed)), detail)
    else:
        add(True, "%s state %s" % (tag, "/".join(allowed)),
            "%d..%d s all in set (seen %s)" % (t_by, t_hold, seen))

    # integrity checks that should be the cause
    for chk in ex.get("checks", []):
        n = int(chk[1:])
        mask = (1 << (n - 1)) | (1 << (16 + n - 1))
        hit = [t for t in range(int(t0), int(t_hold) + 1) if t < len(bits) and bits[t] & mask]
        if hit:
            rej = [t for t in hit if bits[t] & (1 << (16 + n - 1))]
            add(True, "%s check %s active" % (tag, chk),
                "first %d s (%+d s after event), %d s active, reject bit %s" % (
                    hit[0], hit[0] - t0, len(hit), ("from %d s" % rej[0]) if rej else "never"))
        else:
            add(False, "%s check %s active" % (tag, chk),
                "bit never set %d..%d s" % (t0, t_hold))

    # alarm raised in time
    if "alarm" in ex:
        kind, name = ALARM_MAP.get(ex["alarm"], ("alarm", ex["alarm"]))
        bound = ex.get("alarm_by_s", t_by)
        hits = [e for e in tl["events"]
                if (e["type"] == "alarm" and e["action"] == "raise" and e["id"] == name and kind == "alarm"
                    or e["type"] == name and kind == "event") and e["t"] >= t0 - 1]
        if hits and hits[0]["t"] <= bound:
            add(True, "%s alarm %s" % (tag, ex["alarm"]), "raised at %.0f s (deadline %d s)" % (hits[0]["t"], bound))
        elif hits:
            add(False, "%s alarm %s" % (tag, ex["alarm"]), "raised late at %.0f s, deadline %d s" % (hits[0]["t"], bound))
        else:
            others = sorted({e["id"] for e in tl["events"] if e["type"] == "alarm" and e["action"] == "raise" and e["t"] >= t0})
            add(False, "%s alarm %s" % (tag, ex["alarm"]),
                "never raised (alarms raised after event: %s)" % (others or "none"))

    win = [s for s in samples if t_by <= s["t"] <= t_hold]
    if ex.get("ep_error_within_r_t"):
        pts = [s for s in samples if t0 <= s["t"] <= t_hold and s["ep_valid"] and s["ep_err_m"] is not None
               and s["r_m"] is not None and s["state"] in EP_MODE]
        if not pts:
            add(False, "%s EP error within r(t)" % tag, "no EP samples in window")
        else:
            worst = max(pts, key=lambda s: s["ep_err_m"] / max(s["r_m"], 1e-9))
            viol = [s for s in pts if s["ep_err_m"] > s["r_m"]]
            d = "%d samples, worst err %.0f m vs r %.0f m at %d s (ratio %.2f)" % (
                len(pts), worst["ep_err_m"], worst["r_m"], worst["t"], worst["ep_err_m"] / worst["r_m"])
            if viol:
                d += "; %d violations, first at %d s (%.0f m > %.0f m)" % (
                    len(viol), viol[0]["t"], viol[0]["ep_err_m"], viol[0]["r_m"])
            add(not viol, "%s EP error <= r(t)" % tag, d)
    if "ep_valid" in ex:
        pts = [s for s in win]
        wrong = [s for s in pts if s["ep_valid"] != ex["ep_valid"]]
        add(not wrong, "%s ep_valid == %s" % (tag, ex["ep_valid"]),
            "%d samples, %d wrong%s" % (len(pts), len(wrong), (" (first at %d s)" % wrong[0]["t"]) if wrong else ""))
    if "ep_uses" in ex:
        # sog_derived_stw: navcore flags NC_FL_LOG_FAILED (bit0) / NC_FL_SPEED_EST (bit1)
        pts = [s for s in samples if t0 + 20 <= s["t"] <= t_hold]
        wrong = [s for s in pts if not (s["flags"] & 3)]
        add(bool(pts) and not wrong, "%s EP uses %s" % (tag, ex["ep_uses"]),
            "%d samples, %d without LOG_FAILED/SPEED_EST flag" % (len(pts), len(wrong)))
    if "clock_must_stay_within_s" in ex:
        lim = ex["clock_must_stay_within_s"]
        pts = [s for s in samples if t0 <= s["t"] <= t_hold]
        miss = [s for s in pts if s["utc_err_s"] is None]
        off = [s for s in pts if s["utc_err_s"] is not None and abs(s["utc_err_s"]) > lim]
        worst = max((abs(s["utc_err_s"]) for s in pts if s["utc_err_s"] is not None), default=None)
        add(not off and not miss, "%s clock within %s s" % (tag, lim),
            "%d samples, worst |err| %s s, %d out of range, %d without clock%s" % (
                len(pts), "n/a" if worst is None else "%.1f" % worst, len(off), len(miss),
                (" (first out at %d s: %.0f s)" % (off[0]["t"], off[0]["utc_err_s"])) if off else ""))
    if "g9_active" in ex:
        active = tl.get("g9", 0) == 1
        add(active, "%s G9 second-GNSS check active" % tag,
            "replay with target configuration: has_second_gnss=%s, nc_second_gnss never called" % bool(tl.get("g9")))


def level_at(events, mmsi, t):
    lvl = "none"
    for e in events:
        if e["t"] > t:
            break
        lvl = e["to"]
    return lvl


def check_ais(res, truth, tl):
    ev_by = {}
    for e in tl["events"]:
        if e["type"] == "ais_risk":
            ev_by.setdefault(e["mmsi"], []).append(e)
    sus_by = {}
    for e in tl["events"]:
        if e["type"] == "ais_pos_suspect":
            sus_by.setdefault(e["mmsi"], []).append(e)
    n = len(tl["states"])
    for tg in truth["ais_targets"]:
        mmsi = tg["mmsi"]
        tline = tg["expected_alarm_timeline"]
        evs = ev_by.get(mmsi, [])

        def exp_at(t):
            lvl = "none"
            for x in tline:
                if x["t_s"] <= t:
                    lvl = x["level"]
            return lvl

        # seconds (from 90 s: first targets and own-ship state need a warm-up) where no expected level
        # within +-30 s matches the actual level
        bad = []
        for t in range(0, n):
            act = level_at(evs, mmsi, t + 0.5)
            ok = any(exp_at(tt) == act for tt in range(max(0, t - AIS_TOL_S), t + AIS_TOL_S + 1))
            if not ok:
                bad.append(t)
        label = "AIS %d (%s) risk timeline +-%d s" % (mmsi, tg.get("name") or tg["class"], AIS_TOL_S)
        got = [(round(e["t"]), e["to"]) for e in evs]
        if len(got) > 12:
            got_s = "%s ... (%d changes)" % (got[:8], len(got))
        else:
            got_s = str(got)
        exp_s = [(round(x["t_s"]), x["level"]) for x in tline]
        if bad:
            rr = runs([(t, t in set(bad)) for t in range(0, n)])
            res.add("FAIL", label, "%d s outside tolerance, runs %s; expected %s; actual %s" % (
                len(bad), ", ".join("%d-%d" % r for r in rr[:5]), exp_s, got_s))
        else:
            res.add("PASS", label, "expected %s; actual %s" % (exp_s, got_s))
        # position suspect
        for ps in tg.get("pos_suspect_expected", []):
            f, c = ps["from_s"], ps["cleared_by_s"]
            sev = sus_by.get(mmsi, [])
            on = [e["t"] for e in sev if e["suspect"] and f - 1 <= e["t"] <= f + POS_SUSPECT_FLAG_TOL_S + 1]
            off = [e["t"] for e in sev if not e["suspect"] and e["t"] >= f]
            lab = "AIS %d pos? flagged %.0f s, cleared by %.0f s" % (mmsi, f, c)
            if not on:
                res.add("FAIL", lab, "not flagged within %.0f..%.0f s; events %s" % (
                    f, f + POS_SUSPECT_FLAG_TOL_S, [(round(e["t"], 1), e["suspect"]) for e in sev][:8]))
            elif not off or off[0] > c + 1:
                res.add("FAIL", lab, "flagged at %.0f s, cleared at %s (deadline %.0f s)" % (
                    on[0], ("%.0f s" % off[0]) if off else "never", c))
            else:
                res.add("PASS", lab, "flagged %.0f s, cleared %.0f s" % (on[0], off[0]))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    quiet = "--quiet" in sys.argv
    truth = json.load(open(sys.argv[1]))
    tl = json.load(open(sys.argv[2]))
    states, bits, samples = tl["states"], tl["bits"], tl["samples"]
    name = truth["scenario"]
    res = Result()

    n_steps = tl["steps"]
    need = truth["duration_s"] - 5
    res.add("PASS" if n_steps >= need else "FAIL", "replay covers scenario",
            "%d steps for %d s, %d frames, %d decode errors" % (n_steps, truth["duration_s"], tl["frames"],
                                                                tl.get("decode_errors", 0)))

    # start-up (SPEC 6.8)
    trusted_by = truth["startup"]["trusted_by_s"]
    early = [t for t in range(0, 60) if state_at(states, t) == "TRUSTED"]
    res.add("PASS" if not early else "FAIL", "start-up: not TRUSTED in first 60 s",
            "first TRUSTED at %s s" % next((t for t in range(len(states)) if state_at(states, t) == "TRUSTED"), "never"))
    first_t = next((t for t in range(len(states)) if state_at(states, t) == "TRUSTED"), None)
    res.add("PASS" if first_t is not None and first_t <= trusted_by else "FAIL",
            "start-up: TRUSTED by %d s" % trusted_by, "first TRUSTED at %s s" % first_t)

    ev_t = {e["id"]: e["t_s"] for e in truth["events"]}
    for i, ex in enumerate(truth["expect"]):
        check_expect(res, truth, tl, ev_t, states, bits, samples, ex, i + 1)

    if name == "normal_sail":
        # no GNSS/EP alarms and no state change after TRUSTED
        non_ais = [e for e in tl["events"] if e["type"] == "alarm" and e["action"] == "raise"
                   and not e["id"].startswith("ais_")]
        res.add("PASS" if not non_ais else "FAIL", "no non-AIS alarms",
                "raised: %s" % ([(round(e["t"]), e["id"], e["key"]) for e in non_ais] or "none"))
        changes = [e for e in tl["events"] if e["type"] == "integrity"]
        res.add("PASS" if len(changes) == 1 else "FAIL", "single integrity change (UNKNOWN -> TRUSTED)",
                "%d changes: %s" % (len(changes), [(round(e["t"]), e["to"]) for e in changes]))

    check_ais(res, truth, tl)

    # information: EP/best error summary (never fails)
    ep = [s["ep_err_m"] for s in samples if s["ep_valid"] and s["ep_err_m"] is not None]
    be = [s["best_err_m"] for s in samples if s["best_err_m"] is not None]
    info = "EP err max %.0f m (%d samples), BEST err max %.0f m" % (max(ep, default=0), len(ep), max(be, default=0))

    # AIS chatter: risk level reversing within 10 s of the previous change (no hysteresis / smoothing)
    chat, last = 0, {}
    for e in tl["events"]:
        if e["type"] == "ais_risk":
            p = last.get(e["mmsi"])
            if p is not None and e["t"] - p["t"] <= 10 and e["to"] == p["from"]:
                chat += 1
            last[e["mmsi"]] = e
    info += "; AIS risk reversals within 10 s: %d" % chat

    c = res.counts()
    if not quiet:
        print("=== %s: %s" % (name, truth["description"]))
        for status, nm, detail in res.rows:
            print("  %-8s %s%s" % (status, nm, (" -- " + detail) if detail else ""))
        print("  INFO     " + info)
    print("RESULT %s %s pass=%d fail=%d advisory=%d" % (name, "FAIL" if c["FAIL"] else "PASS", c["PASS"], c["FAIL"], c["ADVISORY"]))
    return 1 if c["FAIL"] else 0


if __name__ == "__main__":
    sys.exit(main())
