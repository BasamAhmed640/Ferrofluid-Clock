"""Tolerance corners for SR_CLK at 12.8 MHz on the board-extracted net (drive 1 + 33 ohm unless given).

usage: python corners.py net.json [rser]
Corners: ESP32 drive-1 output resistance 40/60/85 ohm, trace impedance 55/61/67 ohm (+-10 %),
74HC595 input capacitance 2/6 pF, driver edge 0.5/1 ns. Each run is 8 clock cycles; the metrics take
the worst of 14 edges on all four chips.
"""
import sys, json, itertools, multiprocessing as mp
NET_PATH = sys.argv[1] if len(sys.argv) > 1 else 'net_rev_b.json'
RSER = float(sys.argv[2]) if len(sys.argv) > 2 else 33.0
ROUT, Z0S, CINS, TRS = (40, 60, 85), (55, 61, 67), (2.0, 6.0), (0.5, 1.0)

def work(args):
    rout, z0, cin, tr = args
    import board_sim as B
    net = json.load(open(NET_PATH))
    cross, margin, pin, ov, m = B.measure(net, rout, RSER, lambda v: B.ret_nh(v['cap_mm']), z0=z0, cin=cin, tr=tr)
    return dict(rout=rout, z0=z0, cin=cin, tr=tr, cross=cross, margin=margin, pin=pin, over=ov,
                rise=max(m[p]['rise']['t50'] for p in m))

if __name__ == '__main__':
    combos = list(itertools.product(ROUT, Z0S, CINS, TRS))
    with mp.Pool(8) as pool:
        res = pool.map(work, combos)
    res.sort(key=lambda r: r['margin'])
    bad = [r for r in res if r['cross'] != 1]
    print(f"{NET_PATH}, Rser {RSER:g} ohm, {len(res)} corners: {len(res) - len(bad)} clean, {len(bad)} with extra switching")
    print("  worst 6 corners (by closest bounce to 1.65 V):")
    for r in res[:6]:
        print(f"    Rout {r['rout']:>2} ohm  Z0 {r['z0']}  Cin {r['cin']:.0f} pF  edge {r['tr']} ns -> switches {r['cross']}  margin {r['margin']:+.2f} V at {r['pin']}  overshoot {r['over']:+.2f} V")
    print(f"  best margin {res[-1]['margin']:+.2f} V; max overshoot {max(r['over'] for r in res):+.2f} V")
    json.dump(res, open(NET_PATH.replace('.json', f'_corners_r{RSER:g}.json'), 'w'), indent=0)
