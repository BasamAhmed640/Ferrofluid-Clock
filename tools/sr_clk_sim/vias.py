"""Via sensitivity for SR_CLK at 12.8 MHz.

All 5 clock vias are F.Cu <-> B.Cu (0.6 mm pad, 0.3 mm drill, 1.59 mm board, 0.25 mm plane clearance).
On F.Cu the return current is on In1 (GND); on B.Cu it is on In2 (+12V), so every via also moves the
return current between planes. The nearest +12V-GND capacitor is C18, 46 mm from the three vias at the
second branch and 9-14 mm from the two on the U3 branch.

Via barrel (Johnson & Graham): C = 1.41*er*T*D1/(D2-D1) pF, L = 5.08*h*(ln(4h/d)+1) nH (inches).
Return-path jump: modelled as extra series inductance at each via, swept 0-10 nH.

    python tools/sr_clk_sim/vias.py
"""
import sys, math
sys.argv = [sys.argv[0]]
import sim, export

IN = 25.4
T, PAD, DRILL, ANTI = 1.586, 0.6, 0.3, 0.6 + 2 * 0.25
C_VIA = 1.41 * 4.5 * (T / IN) * (PAD / IN) / ((ANTI - PAD) / IN) * 1e-12
L_VIA = 5.08 * (T / IN) * (math.log(4 * T / DRILL) + 1) * 1e-9
Z_VIA = math.sqrt(L_VIA / C_VIA)
TD_VIA = math.sqrt(L_VIA * C_VIA)

def via(name, a, b, c, l):
    if l <= 0:
        return [f"Rv{name} {a} {b} 1m", f"Cv{name} {b} 0 {c}"]
    return [f"Lv{name}a {a} {name}_m {l / 2}", f"Cv{name} {name}_m 0 {c}", f"Lv{name}b {name}_m {b} {l / 2}"]

def circuit(rout, rser, c_via, l_via, f=12.8e6, cycles=8):
    per = 1 / f
    tl = sim.tl
    c = ["* SR_CLK with via models", ".model dclamp D(IS=1e-14 N=1.05 RS=5)", "Vdd vdd 0 3.3",
         f"Vs drv 0 PULSE(0 3.3 2n 1n 1n {per / 2 - 1e-9} {per})", f"Rout drv die {rout}"]
    c += tl("dk", "die", "hdr_in", 25, z=75, pspmm=6.5) + ["Lhdr hdr_in hdr 6n", "Chdr hdr 0 1p"]
    c += tl("mcu", "hdr", "r70a", 3.9) + [f"Rser r70a src {rser}"]
    c += tl("a", "src", "u1", 35.3) + tl("b", "src", "j1", 5.3) + tl("c", "j1", "u2", 37.4)
    c += tl("d", "j1", "v1a", 43.1) + via("V1", "v1a", "v1b", c_via, l_via)          # F -> B
    c += tl("e", "v1b", "j2b", 1.5)                                                    # B.Cu
    c += via("J2", "j2b", "j2f", c_via, l_via) + tl("f", "j2f", "u4", 13.7)            # B -> F, to U4
    c += tl("g", "j2b", "v3a", 1.3) + via("V3", "v3a", "v3b", c_via, l_via)           # B.Cu, B -> F
    c += tl("h", "v3b", "v4a", 33.7) + via("V4", "v4a", "v4b", c_via, l_via)          # F, F -> B
    c += tl("i", "v4b", "v5a", 7.3) + via("V5", "v5a", "v5b", c_via, l_via)           # B.Cu, B -> F
    c += tl("k", "v5b", "u3", 12.9)
    for u in ("u1", "u2", "u3", "u4"):
        c += sim.load(u, "p" + u)
    c += [f".tran 5p {cycles * per}", ".end"]
    return c

if __name__ == "__main__":
    export.NC = 8
    print(f"via barrel: {C_VIA * 1e12:.2f} pF, {L_VIA * 1e9:.2f} nH -> {Z_VIA:.0f} ohm, {TD_VIA * 1e12:.0f} ps long")
    cases = [("old model: 0.4 pF only", 0.4e-12, 0), ("via barrel", C_VIA, L_VIA)]
    cases += [(f"barrel + {lr:g} nH return jump", C_VIA, L_VIA + lr * 1e-9) for lr in (2, 5, 10)]
    per = 1e9 / 12.8e6
    for drive, rout in (("drive 1 (as built)", 60), ("drive 2", 33)):
        print(f"\n{drive} + 33 ohm, 12.8 MHz, worst of {2 * (export.NC - 1)} edges")
        print("  via model                       switches  closest to 1.65 V        overshoot  U3 delay")
        for name, cv, lv in cases:
            r = export.run(circuit(rout, 33, cv, lv))
            m = {p: export.pin_metrics(r["t"], r[p], per) for p in ("u1", "u2", "u4", "u3")}
            cross = max(m[p]["worst"]["cross"] for p in m)
            mp = min(m, key=lambda p: m[p]["worst"]["margin"])
            ov = max(max(m[p]["worst"]["over"], m[p]["worst"]["under"]) for p in m)
            print(f"  {name:31s} {cross}         {m[mp]['worst']['margin']:.2f} V at {mp.upper()}        +{ov:.2f} V    {m['u3']['rise']['t50']:.2f} ns")
