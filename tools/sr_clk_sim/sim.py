"""SR_CLK signal-integrity sim: real branch lengths from the Rev B board, ngspice via KiCad's DLL."""
import ctypes, os, sys, math
from ctypes import c_int, c_char_p, c_void_p, c_bool, c_short, c_double, POINTER, CFUNCTYPE, Structure

KICAD = r"C:\Users\basam\AppData\Local\Programs\KiCad\10.0\bin"
os.add_dll_directory(KICAD)
ng = ctypes.CDLL(os.path.join(KICAD, "ngspice.dll"))
out = []
SendChar = CFUNCTYPE(c_int, c_char_p, c_int, c_void_p)
SendStat = CFUNCTYPE(c_int, c_char_p, c_int, c_void_p)
CtrlExit = CFUNCTYPE(c_int, c_int, c_bool, c_bool, c_int, c_void_p)
sc = SendChar(lambda s, i, p: (out.append(s.decode(errors="replace")), 0)[1])
ss = SendStat(lambda s, i, p: 0)
ce = CtrlExit(lambda *a: 0)
ng.ngSpice_Init(sc, ss, ce, None, None, None, None)

class VecInfo(Structure):
    _fields_ = [("v_name", c_char_p), ("v_type", c_int), ("v_flags", c_short),
                ("v_realdata", POINTER(c_double)), ("v_compdata", c_void_p), ("v_length", c_int)]
ng.ngGet_Vec_Info.restype = POINTER(VecInfo)
ng.ngSpice_Circ.argtypes = [POINTER(c_char_p)]

PS_MM = 6.06      # ps/mm, 0.25 mm microstrip on 0.21 mm prepreg (er_eff ~3.3)
Z0 = 61.0
F = 12.8e6

def tl(name, a, b, mm, z=Z0, pspmm=PS_MM, nseg=None):
    """lossless line split into ~5 mm sections"""
    n = nseg or max(1, round(mm / 5))
    lines, prev = [], a
    for i in range(n):
        nxt = b if i == n - 1 else f"{name}_{i}"
        lines.append(f"T{name}{i} {prev} 0 {nxt} 0 Z0={z} TD={mm / n * pspmm:.2f}p")
        prev = nxt
    return lines

def via(node):
    return [f"Cv_{node} {node} 0 0.4p"]

def load(node, name):
    # SOIC-16 pad + lead + 74HC input (CIN 3 pF typ) + clamp diodes to 3.3 V
    return [f"Cp_{name} {node} 0 0.3p", f"Lp_{name} {node} {name} 2.5n", f"Ci_{name} {name} 0 3p",
            f"Dh_{name} {name} vdd dclamp", f"Dl_{name} 0 {name} dclamp"]

def circuit(rout, rser, tr=1.0e-9, f=F):
    per = 1 / f
    c = ["* SR_CLK tree", ".model dclamp D(IS=1e-14 N=1.05 RS=5)", "Vdd vdd 0 3.3",
         f"Vs drv 0 PULSE(0 3.3 2n {tr} {tr} {per / 2 - tr} {per})",
         f"Rout drv die {rout}"]
    # ESP32 module + DevKit trace + header pin/socket + 3.9 mm to R70
    c += tl("dk", "die", "hdr_in", 25, z=75, pspmm=6.5) + ["Lhdr hdr_in hdr 6n", "Chdr hdr 0 1p"]
    c += tl("mcu", "hdr", "r70a", 3.9)
    c += [f"Rser r70a src {rser}" if rser > 0 else "Rser r70a src 1m"]
    c += tl("a", "src", "u1", 35.3)                          # R70 -> U1 (F.Cu)
    c += tl("b", "src", "j1", 5.3)                           # trunk to first branch
    c += tl("c", "j1", "u2", 37.4)                           # J1 -> U2
    c += tl("d", "j1", "v1", 43.1) + via("v1") + tl("e", "v1", "j2", 1.5) + via("j2")   # J1 -> J2 (2 vias)
    c += tl("f", "j2", "u4", 13.7)                           # J2 -> U4
    c += tl("g", "j2", "v3", 2.2) + via("v3") + tl("h", "v3", "v4", 32.8) + via("v4") + tl("i", "v4", "v5", 7.3) + via("v5") + tl("k", "v5", "u3", 12.9)
    for u in ("u1", "u2", "u3", "u4"):
        c += load(u, "p" + u)
    c += [f".tran 5p {3 * per}", ".end"]
    return c

def run(lines):
    arr = (c_char_p * (len(lines) + 1))(*[l.encode() for l in lines], None)
    ng.ngSpice_Circ(arr)
    ng.ngSpice_Command(b"run")
    def vec(n):
        v = ng.ngGet_Vec_Info(n.encode()).contents
        return [v.v_realdata[i] for i in range(v.v_length)]
    t = vec("time")
    res = {"t": t}
    for u in ("pu1", "pu2", "pu3", "pu4", "die", "src"):
        res[u] = vec(u)
    ng.ngSpice_Command(b"destroy all")
    ng.ngSpice_Command(b"remcirc")
    return res

def metrics(t, v, per, vil=0.99, vih=2.31, vth=1.65):
    """rise time, overshoot, undershoot, threshold crossings per edge, non-monotonic dips in the switching band"""
    out = {}
    # second cycle rising edge window
    t0 = 2e-9 + per
    i0 = next(i for i, x in enumerate(t) if x >= t0 - 1e-9)
    i1 = next(i for i, x in enumerate(t) if x >= t0 + per / 2 - 1e-9)
    i2 = next(i for i, x in enumerate(t) if x >= t0 + per - 1e-9)
    seg = list(zip(t[i0:i1], v[i0:i1]))
    fall = list(zip(t[i1:i2], v[i1:i2]))
    def cross(sg, lvl):
        return next((a for a, b in sg if b >= lvl), None)
    t10, t90 = cross(seg, 0.33), cross(seg, 2.97)
    out["tr_ns"] = (t90 - t10) * 1e9 if t10 and t90 else float("nan")
    out["t50_ns"] = (cross(seg, 1.65) - t0) * 1e9
    out["over_v"] = max(b for a, b in seg) - 3.3
    out["under_v"] = -min(b for a, b in fall)
    # threshold crossings on each edge (1 = clean)
    def ncross(sg):
        n, above = 0, sg[0][1] > vth
        for a, b in sg:
            if (b > vth) != above:
                n += 1; above = not above
        return n
    out["x_rise"], out["x_fall"] = ncross(seg), ncross(fall)
    # largest reversal while inside the undefined band on the rising edge
    worst, peak = 0.0, -1
    for a, b in seg:
        if vil <= b <= vih or (peak >= vil and peak <= vih):
            peak = max(peak, b)
            worst = max(worst, peak - b)
        if b > vih: break
    out["dip_mv"] = worst * 1000
    return out

if __name__ == "__main__":
    import json
    cases = [
        ("Rev B as built: drive cap 1 + 33R", 60, 33),
        ("ESP32 default drive (cap 2) + 33R", 33, 33),
        ("Max drive (cap 3) + 33R", 17, 33),
        ("Max drive, no series resistor", 17, 0),
    ]
    freq = float(sys.argv[1]) if len(sys.argv) > 1 else F
    per = 1 / freq
    results = {}
    for name, ro, rs in cases:
        r = run(circuit(ro, rs, f=freq))
        m = {u: metrics(r["t"], r["p" + u], per) for u in ("u1", "u2", "u4", "u3")}
        results[name] = {"m": m, "wave": {k: v for k, v in r.items()}}
        print(f"\n{name}  (Rout {ro} ohm, series {rs} ohm, {freq/1e6:.1f} MHz)")
        print("  pin  rise10-90  t50   overshoot  undershoot  crossings(r/f)  dip-in-band")
        for u in ("u1", "u2", "u4", "u3"):
            x = m[u]
            print(f"  {u.upper()}   {x['tr_ns']:5.2f} ns  {x['t50_ns']:5.2f}  {x['over_v']:+6.2f} V   {x['under_v']:+6.2f} V      {x['x_rise']}/{x['x_fall']}          {x['dip_mv']:4.0f} mV")
    errs = [l for l in out if "rror" in l]
    if errs: print("ngspice:", errs[:5])
