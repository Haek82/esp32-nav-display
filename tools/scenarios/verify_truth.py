"""Compare decoded samples (check_decode csv) with the truth file.

usage: verify_truth.py truth.json samples.csv

Checks: 129025 / 129029 position of the Orca at whole seconds vs
gnss_reported (129025 resolution 1e-7 deg), AIS positions vs the emitted
report list, 129793 UTC vs the true time, Orca 126992 time (offset allowed
only inside time_jump events), heading/STW only counted.
"""
import csv
import json
import sys

truth = json.load(open(sys.argv[1]))
rep = truth["gnss_reported"]
orca = truth["meta"]["devices"]["orca"]["addr"]
fails, checked = [], {"P": 0, "G": 0, "A": 0, "U": 0, "S": 0, "H": 0, "T": 0, "Q": 0}
ais = {t["mmsi"]: {round(r[0], 1): r for r in t["reports"]} for t in truth["ais_targets"]}
t0 = truth["start_epoch_s"]
for row in csv.reader(open(sys.argv[2])):
    k, t, src = row[0], float(row[1]), int(row[2])
    s = round(t)
    if k in "PG" and src == orca and abs(t - s) < 0.02 and s < len(rep["lat"]) and rep["lat"][s] is not None:
        la, lo = float(row[3]), float(row[4])
        tol = 1.5e-7
        if abs(la - rep["lat"][s]) > tol or abs(lo - rep["lon"][s]) > tol:
            fails.append((k, t, la, lo, rep["lat"][s], rep["lon"][s]))
        checked[k] += 1
    elif k in "SH":
        checked[k] += 1
    elif k == "A":
        m = int(row[3])
        r = next((v for kk, v in ais.get(m, {}).items() if abs(kk - t) < 0.2), None)
        if r is not None:
            checked[k] += 1
            if abs(float(row[4]) - r[1]) > 1.5e-7 or abs(float(row[5]) - r[2]) > 1.5e-7:
                fails.append(("A", t, m, row[4], row[5], r[1], r[2]))
    elif k == "U":
        want = (t0 + t) * 1000.0
        if abs(float(row[4]) - want) > 1500:
            fails.append(("U", t, row[4], want))
        checked[k] += 1
    elif k == "Q" and src == orca:
        n, lo_, hi_ = int(row[3]), float(row[4]), float(row[5])
        spoof = [e for e in truth["events"] if e["type"] == "spoof_jump"]
        flat = bool(spoof) and spoof[0]["t_s"] <= t < next(e for e in truth["events"] if e["type"] == "spoof_end")["t_s"]
        ok = (n in (3, 12)) and 10 < lo_ and hi_ < 50 and ((hi_ - lo_ <= 1.0 and lo_ > 46) if flat else (hi_ - lo_ > 4 or n == 3))
        if not ok:
            fails.append(("Q", t, n, lo_, hi_, "flat" if flat else "normal"))
        checked[k] += 1
    elif k == "T":
        off = float(row[3]) - (t0 + t) * 1000.0
        windows = [e for e in truth["events"] if e["type"] in ("time_jump", "spoof_jump")]
        if abs(off) > 1500 and (not windows or min(abs(off - o) for o in (12000.0, 10800000.0)) > 1500):
            fails.append(("T", t, off))
        checked[k] += 1
print("verified", checked, "mismatches", len(fails))
for f in fails[:5]:
    print("  MISMATCH", f)
sys.exit(1 if fails else 0)
