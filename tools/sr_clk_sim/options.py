"""Compare SR_CLK fixes across the 36 tolerance corners of corners.py (12.8 MHz, drive 1).

usage: python options.py net.json
Each option is (R70 in ohm, capacitor after R70 to GND in pF; 0 = none). Results stream to
<net>_options.jsonl as they finish, so a stopped run keeps what it has; finished jobs are skipped on rerun.
"""
import sys, os, json, itertools, multiprocessing as mp
NET_PATH = sys.argv[1] if len(sys.argv) > 1 else 'net_rev_b.json'
OUT = NET_PATH.replace('.json', '_options.jsonl')
from corners import ROUT, Z0S, CINS, TRS
OPTIONS = [(33, 0), (22, 0), (47, 0), (68, 0), (100, 0), (33, 22), (33, 47), (47, 22), (47, 47)]
END_NS = 8 / 12.8e6 * 1e9

def key(o, c): return json.dumps([list(o), list(c)])

def work(args):
    (rser, csrc), (rout, z0, cin, tr) = args
    import board_sim as B, export, sim
    net = json.load(open(NET_PATH))
    err = None
    for attempt in range(2):
        try:
            export.NC = 8
            r = export.run(B.circuit(net, rout, rser, lambda v: 0, z0=z0, cin=cin, tr=tr, csrc=csrc))
            if r['t'][-1] < END_NS * 0.99:
                raise RuntimeError(f"ngspice stopped at {r['t'][-1]:.0f} ns")
            per = 1e9 / 12.8e6
            m = {u: export.pin_metrics(r["t"], r[u], per) for u in ("u1", "u2", "u4", "u3")}
            mp_ = min(m, key=lambda p: m[p]["worst"]["margin"])
            return dict(rser=rser, csrc=csrc, rout=rout, z0=z0, cin=cin, tr=tr,
                        cross=max(m[p]["worst"]["cross"] for p in m), margin=m[mp_]["worst"]["margin"], pin=mp_.upper(),
                        over=max(max(m[p]["worst"]["over"], m[p]["worst"]["under"]) for p in m),
                        t50=max(m[p]['rise']['t50'] for p in m))
        except Exception as e:
            err = repr(e)
            for c in (b"destroy all", b"remcirc", b"reset"):
                try: sim.ng.ngSpice_Command(c)
                except Exception: pass
    return dict(rser=rser, csrc=csrc, rout=rout, z0=z0, cin=cin, tr=tr, error=err)

if __name__ == '__main__':
    done = {}
    if os.path.exists(OUT):
        for line in open(OUT):
            r = json.loads(line); done[key((r['rser'], r['csrc']), (r['rout'], r['z0'], r['cin'], r['tr']))] = r
    jobs = [j for j in itertools.product(OPTIONS, itertools.product(ROUT, Z0S, CINS, TRS)) if key(*j) not in done]
    print(f"{len(done)} results on file, {len(jobs)} to run", flush=True)
    with mp.Pool(13) as pool, open(OUT, 'a') as f:
        for i, r in enumerate(pool.imap_unordered(work, jobs), 1):
            f.write(json.dumps(r) + '\n'); f.flush()
            done[key((r['rser'], r['csrc']), (r['rout'], r['z0'], r['cin'], r['tr']))] = r
            if i % 25 == 0: print(f"  {i}/{len(jobs)}", flush=True)
    res = list(done.values())
    print(f"{NET_PATH}: 36 corners each (drive-1 Rout 40/60/85, Z0 55/61/67, Cin 2/6 pF, edge 0.5/1 ns)")
    print(f"  {'R70':>5} {'C after R70':>11} | clean | worst margin (corner)                     | typical | overshoot | slowest 50% delay")
    for opt in OPTIONS:
        rr = [r for r in res if (r['rser'], r['csrc']) == opt]
        errs = [r for r in rr if 'error' in r]; ok = [r for r in rr if 'error' not in r]
        w = min(ok, key=lambda r: r['margin'])
        nom = [r for r in ok if (r['rout'], r['z0'], r['cin'], r['tr']) == (60, 61, 2.0, 1.0)]
        print(f"  {opt[0]:>4}Ω {(str(opt[1]) + ' pF') if opt[1] else 'none':>11} | {sum(r['cross'] == 1 for r in ok):>2}/36 | {w['margin']:+.2f} V at {w['pin']} "
              f"(Rout {w['rout']}, Z0 {w['z0']}, Cin {w['cin']:.0f}, {w['tr']} ns) | {nom[0]['margin'] if nom else float('nan'):+.2f} V | {max(r['over'] for r in ok):+.2f} V | {max(r['t50'] for r in ok):.1f} ns"
              + (f" | {len(errs)} sim errors: {errs[0]['error'][:80]}" if errs else ''))
