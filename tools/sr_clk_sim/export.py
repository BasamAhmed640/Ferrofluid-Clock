"""Runs the SR_CLK ngspice cases and writes presentation/sim/data.js for the waveform viewer.

    python tools/sr_clk_sim/export.py [net.json]

The net comes from the board (board_net.py -> net_rev_b.json): every trace segment, both layers, the
5 vias with their barrel L/C and the estimated return-path jump to the nearest +12V-GND capacitor.
"""
import os, sys, json, time
import numpy as np
if len(sys.argv) > 1:
    _NET_ARG = sys.argv[1]
sys.argv = [sys.argv[0]]
import sim

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "presentation", "sim", "data.js")
NET_PATH = os.path.join(HERE, "net_rev_b.json")
VDD, VIL, VIH, VTH = 3.3, 0.99, 2.31, 1.65
PINS = ["pu1", "pu2", "pu4", "pu3"]
TRACES = PINS + ["src"]

CASES = [
    ("built", "As built", "Drive 1 + 33 Ω", 60, 33),
    ("cap2", "ESP32 default drive", "Drive 2 + 33 Ω", 33, 33),
    ("cap3", "Maximum drive", "Drive 3 + 33 Ω", 17, 33),
    ("nores", "Maximum drive, no resistor", "Drive 3 + 0 Ω", 17, 0),
    ("r100", "Bigger resistor", "Drive 1 + 100 Ω", 60, 100),
    ("cap0", "Weakest drive", "Drive 0 + 33 Ω", 120, 33),
    ("rc47", "Proposed: 47 pF before R70", "Drive 1 + 47 pF + 33 Ω", 60, 33, 47),
]
FREQS = [12.8e6]
NC = 10          # clock cycles simulated; metrics use cycles 1..9, plots use settled cycles 6..9

def run(lines):
    arr = (sim.c_char_p * (len(lines) + 1))(*[l.encode() for l in lines], None)
    sim.ng.ngSpice_Circ(arr)
    sim.ng.ngSpice_Command(b"run")
    def vec(n):
        v = sim.ng.ngGet_Vec_Info(n.encode()).contents
        return np.ctypeslib.as_array(v.v_realdata, shape=(v.v_length,)).copy()
    res = {"t": vec("time") * 1e9}                       # ns
    for k in TRACES:
        res[k.lstrip("p")] = vec(k)
    sim.ng.ngSpice_Command(b"destroy all")
    sim.ng.ngSpice_Command(b"remcirc")
    return res

def pack(v):
    mv = np.rint(v * 1000).astype(int)
    return [int(mv[0])] + np.diff(mv).tolist()            # delta-encoded millivolts

def grid(r, a, b, dt):
    tt = np.arange(a, b + dt / 2, dt)
    return {"t0": round(a, 4), "dt": dt, "n": len(tt),
            **{k.lstrip("p"): pack(np.interp(tt, r["t"], r[k.lstrip("p")])) for k in TRACES}}

def edge_metrics(t, v, t0, half, rising):
    m = (t >= t0 - 1) & (t < t0 + half - 1)
    tt, vv = t[m], v[m]
    lo, hi = 0.1 * VDD, 0.9 * VDD
    if rising:
        a = tt[np.argmax(vv >= lo)]; b = tt[np.argmax(vv >= hi)]; mid = tt[np.argmax(vv >= VTH)]
    else:
        a = tt[np.argmax(vv <= hi)]; b = tt[np.argmax(vv <= lo)]; mid = tt[np.argmax(vv <= VTH)]
    s = vv > VTH
    cross = int(np.count_nonzero(s[1:] != s[:-1]))
    # margin: after the pin first crosses 1.65 V, the deepest bounce back toward it (reversals of 5 mV or more)
    c = int(np.argmax(s)) if rising else int(np.argmax(~s))
    after = vv[c:] if rising else -vv[c:]
    back = np.maximum.accumulate(after) - after
    bounce = after[back >= 0.005]
    if len(bounce):
        margin = round(float(bounce.min() - (VTH if rising else -VTH)), 3)
    else:                                            # monotonic after the crossing: it never comes back toward 1.65 V
        margin = round(float((vv[-1] - VTH) if rising else (VTH - vv[-1])), 3)
    if rising:
        run_ = np.maximum.accumulate(vv)
        ok = (run_ >= VIL) & (vv <= VIH)
        d = np.where(ok, run_ - vv, 0)
    else:
        run_ = np.minimum.accumulate(vv)
        ok = (run_ <= VIH) & (vv >= VIL)
        d = np.where(ok, vv - run_, 0)
    j = int(np.argmax(d))
    dip = {"mv": round(float(d[j]) * 1000), "from": round(float(run_[j]), 3), "to": round(float(vv[j]), 3),
           "at": round(float(tt[j] - t0), 3)}
    ext = float(vv.max() - VDD) if rising else float(-vv.min())
    return {"edge": round(float(b - a), 2), "t50": round(float(mid - t0), 2), "ext": round(ext, 3),
            "cross": cross, "margin": margin, "dip": dip}

def pin_metrics(t, v, per):
    """representative edges from settled cycle 8, worst case over cycles 1..9"""
    rep = {e: edge_metrics(t, v, 2 + (NC - 2) * per + (0 if e == "rise" else per / 2), per / 2, e == "rise") for e in ("rise", "fall")}
    allm = [edge_metrics(t, v, 2 + k * per + (0 if e == "rise" else per / 2), per / 2, e == "rise")
            for k in range(1, NC) for e in ("rise", "fall")]
    rep["worst"] = {"cross": max(m["cross"] for m in allm),
                    "margin": min(m["margin"] for m in allm if m["margin"] is not None),
                    "over": max(m["ext"] for m in allm[0::2]), "under": max(m["ext"] for m in allm[1::2]),
                    "edges": len(allm)}
    return rep

def main():
    global NET
    import board_sim
    globals()['board_sim'] = board_sim
    NET = json.load(open(NET_PATH))
    data = {"generated": time.strftime("%Y-%m-%d %H:%M"), "vdd": VDD, "vil": VIL, "vih": VIH, "vth": VTH,
            "cases": [{"id": c[0], "name": c[1], "sub": c[2], "rout": c[3], "rser": c[4], "cmcu": (c[5] if len(c) > 5 else 0)} for c in CASES],
            "freqs": [f / 1e6 for f in FREQS], "runs": {}}
    for f in FREQS:
        per = 1e9 / f
        for case in CASES:
            cid, name, sub, ro, rs = case[:5]
            cm = case[5] if len(case) > 5 else 0
            lines = board_sim.circuit(NET, ro, rs, lambda v: board_sim.ret_nh(v['cap_mm']), f=f, cycles=NC, cmcu=cm)
            r = board_sim.run_robust(lines, NC * per)
            ts = 2 + 6 * per                                     # start of settled cycle 6 (ns)
            tr, tf = 2 + 8 * per, 2 + 8 * per + per / 2           # cycle-8 driver edges (ns)
            m = {p[1:]: pin_metrics(r["t"], r[p[1:]], per) for p in PINS}
            key = f"{f / 1e6:g}|{cid}"
            data["runs"][key] = {
                "per": round(per, 4), "rise_at": round(tr, 4), "fall_at": round(tf, 4),
                "full": grid({**r, "t": r["t"] - ts}, -2.0, 3 * per - 2.0, 0.1),
                "rise": grid({**r, "t": r["t"] - tr}, -2.0, 20.0, 0.02),
                "fall": grid({**r, "t": r["t"] - tf}, -2.0, 20.0, 0.02),
                "m": m}
            print(f"{key:12s} pts {len(r['t']):7d}  " + "  ".join(
                f"{p}: x{m[p]['worst']['cross']} margin {m[p]['worst']['margin']:.2f} V" for p in m))
    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write("// Generated by tools/sr_clk_sim/export.py - ngspice runs of the Rev B SR_CLK net.\n")
        fh.write("window.SIM = " + json.dumps(data, separators=(",", ":"), ensure_ascii=False) + ";\n")
    print("wrote", os.path.normpath(OUT), os.path.getsize(OUT) // 1024, "KB")

if __name__ == "__main__":
    if '_NET_ARG' in globals():
        NET_PATH = _NET_ARG
    main()
