"""All 36 tolerance corners for SR_CLK fixes that put a capacitor on the ESP32 side of R70 (12.8 MHz, drive 1).

usage: python final_sweep.py net.json
Option = (R70 ohm, capacitor from the ESP32 side of R70 to GND in pF). Results stream to <net>_final.jsonl.
"""
import sys, os, json, itertools, multiprocessing as mp
NET_PATH = sys.argv[1] if len(sys.argv) > 1 else 'net_rev_b.json'
OUT = NET_PATH.replace('.json', '_final.jsonl')
from corners import ROUT, Z0S, CINS, TRS
OPTIONS = [(33, 0), (33, 22), (33, 47), (47, 47), (68, 47)]

def work(args):
    (rser, cmcu), (rout, z0, cin, tr) = args
    import board_sim as B
    net = json.load(open(NET_PATH))
    base = dict(rser=rser, cmcu=cmcu, rout=rout, z0=z0, cin=cin, tr=tr)
    try:
        cross, margin, pin, ov, m = B.measure(net, rout, rser, lambda v: 0, z0=z0, cin=cin, tr=tr, cmcu=cmcu)
    except Exception as e:
        return dict(base, error=repr(e))
    return dict(base, cross=cross, margin=margin, pin=pin, over=ov,
                t50=max(m[p]['rise']['t50'] for p in m), t50min=min(m[p]['rise']['t50'] for p in m),
                rise=max(max(m[p]['rise']['edge'], m[p]['fall']['edge']) for p in m))

if __name__ == '__main__':
    done = {}
    if os.path.exists(OUT):
        for line in open(OUT):
            r = json.loads(line); done[(r['rser'], r['cmcu'], r['rout'], r['z0'], r['cin'], r['tr'])] = r
    jobs = [j for j in itertools.product(OPTIONS, itertools.product(ROUT, Z0S, CINS, TRS)) if (*j[0], *j[1]) not in done]
    print(f"{len(done)} on file, {len(jobs)} to run", flush=True)
    with mp.Pool(14) as pool, open(OUT, 'a') as f:
        for i, r in enumerate(pool.imap_unordered(work, jobs), 1):
            f.write(json.dumps(r) + '\n'); f.flush()
            done[(r['rser'], r['cmcu'], r['rout'], r['z0'], r['cin'], r['tr'])] = r
            if i % 30 == 0: print(f"  {i}/{len(jobs)}", flush=True)
    res = list(done.values())
    print("R70 ohm | C before R70 | clean | worst margin (corner)                  | overshoot | delay to 50% | slowest edge 10-90")
    for opt in OPTIONS:
        rr = [r for r in res if (r['rser'], r['cmcu']) == opt and 'error' not in r]
        errs = [r for r in res if (r['rser'], r['cmcu']) == opt and 'error' in r]
        w = min(rr, key=lambda r: r['margin'])
        print(f"{opt[0]:>7} | {(str(opt[1]) + ' pF') if opt[1] else 'none':>12} | {sum(r['cross'] == 1 for r in rr):>2}/{len(rr)} | {w['margin']:+.2f} V at {w['pin']} (Rout {w['rout']}, Z0 {w['z0']}, Cin {w['cin']:.0f} pF, {w['tr']} ns) "
              f"| {max(r['over'] for r in rr):+.2f} V | {min(r['t50min'] for r in rr):.1f}-{max(r['t50'] for r in rr):.1f} ns | {max(r['rise'] for r in rr):.1f} ns"
              + (f" | {len(errs)} errors: {errs[0]['error'][:70]}" if errs else ''))
