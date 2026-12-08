"""SPICE runs of the SR_CLK net exactly as extracted from the board (see board_net.py).

usage: python board_sim.py net.json [net2.json ...]
Each via: barrel 0.48 pF / 1.29 nH (0.6 mm pad, 0.3 mm drill, 1.59 mm board) plus the return-path jump
between In1 (GND) and In2 (+12V), estimated as 0.213 nH * ln(d / 0.15 mm) (spreading in the 1.065 mm
In1-In2 cavity to the nearest +12V-GND capacitor d mm away) + 1.2 nH (that capacitor and its vias).
Cases: that estimate, 3x the estimate, and a flat 10 nH on every via.
"""
import sys, json, math
sys.argv, ARGS = sys.argv[:1], sys.argv[1:]
import sim, export, vias as V

def ret_nh(d_mm):
    return 0.213 * math.log(max(d_mm, 0.5) / 0.15) + 1.2

def circuit(net, rout, rser, lret, f=12.8e6, cycles=8, z0=sim.Z0, cin=3.0, tr=1.0, csrc=0.0, cmcu=0.0):
    """z0: trace impedance (ohm), cin: 74HC595 input capacitance (pF), tr: driver edge at the die (ns),
    csrc: optional capacitor (pF) from the bus side of R70 to GND (shorts the source at high frequency: worse),
    cmcu: optional capacitor (pF) from the ESP32 side of R70 to GND: an RC with the pin resistance that slows the edge
    before R70, which still matches the line"""
    per = 1 / f
    S = net['source']
    n = lambda x: 'src' if x == S else x          # R70 pad 2 is the node export.run reads as "src"
    c = ["* SR_CLK from board", ".model dclamp D(IS=1e-14 N=1.05 RS=5)", "Vdd vdd 0 3.3",
         f"Vs drv 0 PULSE(0 3.3 2n {tr}n {tr}n {per / 2 - tr * 1e-9} {per})", f"Rout drv die {rout}"]
    c += sim.tl("dk", "die", "hdr_in", 25, z=75, pspmm=6.5) + ["Lhdr hdr_in hdr 6n", "Chdr hdr 0 1p"]
    c += sim.tl("mcu", "hdr", "r70a", 3.9, z=z0) + [f"Rser r70a src {rser}"]
    if csrc: c += [f"Lcs src cs 1n", f"Csrc cs 0 {csrc}p"]          # 0805 cap + its GND via
    if cmcu: c += [f"Lcm r70a cm 1n", f"Cmcu cm 0 {cmcu}p"]
    for i, (a, b, L, lay) in enumerate(net['lines']):
        c += sim.tl(f"L{i}_", n(a), n(b), L, z=z0)
    for i, v in enumerate(net['vias']):
        c += V.via(f"V{i}", n(v['f']), n(v['b']), V.C_VIA, V.L_VIA + lret(v) * 1e-9)
    for u, node in net['loads'].items():
        c += [l.replace(" 3p", f" {cin}p") for l in sim.load(n(node), "p" + u.lower())]
    c += [".save v(src) v(pu1) v(pu2) v(pu3) v(pu4)", f".tran 5p {cycles * per}", ".end"]          # keep only what is measured: ~5x less memory
    return c

def run_robust(lines, t_end_ns):
    """ngspice with the default (trapezoidal) solver; if it stalls on a clamp diode ("timestep too small"),
    run the same circuit again with the Gear solver"""
    r = export.run(lines)
    if r["t"][-1] < 0.99 * t_end_ns:
        r = export.run(lines[:-2] + [".options method=gear"] + lines[-2:])
        r["gear"] = True
    if r["t"][-1] < 0.99 * t_end_ns:
        raise RuntimeError(f"ngspice stopped at {r['t'][-1]:.0f} ns")
    return r

def measure(net, rout, rser, lret, **kw):
    export.NC = 8
    per = 1e9 / 12.8e6
    r = run_robust(circuit(net, rout, rser, lret, **kw), 8 * per)
    m = {u: export.pin_metrics(r["t"], r[u], per) for u in ("u1", "u2", "u4", "u3")}
    cross = max(m[p]["worst"]["cross"] for p in m)
    mp = min(m, key=lambda p: m[p]["worst"]["margin"])
    ov = max(max(m[p]["worst"]["over"], m[p]["worst"]["under"]) for p in m)
    return cross, m[mp]["worst"]["margin"], mp.upper(), ov, m

CASES = [("estimate", lambda v: ret_nh(v['cap_mm'])), ("3x estimate", lambda v: 3 * ret_nh(v['cap_mm'])), ("flat 10 nH", lambda v: 10.0)]
if __name__ == "__main__":
    for path in ARGS:
        net = json.load(open(path))
        print(f"\n{path}: {sum(net['length_mm'].values()):.1f} mm ({net['length_mm']}), {len(net['vias'])} vias")
        print("   return-jump per via (estimate):", ", ".join(f"{v['cap_mm']:.0f} mm to {v['cap']} -> {ret_nh(v['cap_mm']):.2f} nH" for v in net['vias']))
        for drive, rout in (("drive 1 + 33 ohm (as built)", 60),):
            print(f"   {drive}, 12.8 MHz, 14 edges")
            for name, fn in CASES:
                cross, margin, pin, ov, m = measure(net, rout, 33, fn)
                print(f"     {name:12s} switches/edge {cross}   closest to 1.65 V {margin:.2f} V at {pin}   overshoot {ov:+.2f} V")
