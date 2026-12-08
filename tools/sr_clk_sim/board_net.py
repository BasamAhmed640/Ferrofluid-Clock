"""Dump the SR_CLK net from a .kicad_pcb as a reduced topology for the SPICE runs (KiCad 10 python).

usage: "C:/Users/basam/AppData/Local/Programs/KiCad/10.0/bin/python.exe" board_net.py board.kicad_pcb out.json

Output: lines (node a, node b, length mm, layer), vias (node on F, node on B, distance to the nearest
+12V-GND capacitor), the source node (R70 pad 2) and the four 74HC595 SRCLK pins (pad 11).
Straight runs between branch points, vias and pads are merged into one line each.
"""
import sys, json, math, collections
import pcbnew
mm = pcbnew.ToMM
b = pcbnew.LoadBoard(sys.argv[1])
NET = 'SR_CLK'
F, B = pcbnew.F_Cu, pcbnew.B_Cu
LN = {F: 'F', B: 'B'}

segs, vias = [], []
for t in b.GetTracks():
    if t.GetNetname() != NET: continue
    if t.GetClass() == 'PCB_VIA':
        p = t.GetPosition(); vias.append((mm(p.x), mm(p.y)))
    elif t.GetClass() == 'PCB_TRACK':
        s, e = t.GetStart(), t.GetEnd()
        segs.append([LN[t.GetLayer()], (mm(s.x), mm(s.y)), (mm(e.x), mm(e.y)), mm(t.GetWidth())])
pads = {}
for f in b.GetFootprints():
    for p in f.Pads():
        if p.GetNetname() == NET:
            pads[f.GetReference() + '.' + p.GetNumber()] = p
src = [k for k in pads if k.startswith('R')]
loads = sorted(k for k in pads if k.startswith('U'))
assert len(src) == 1 and len(loads) == 4, (src, loads)

# split segments where another segment's end lands on them (T junctions / overlapping collinear pieces)
def proj(pt, a, c):
    dx, dy = c[0] - a[0], c[1] - a[1]; L = dx * dx + dy * dy
    u = ((pt[0] - a[0]) * dx + (pt[1] - a[1]) * dy) / L if L else 0
    q = (a[0] + u * dx, a[1] + u * dy)
    return u, math.hypot(q[0] - pt[0], q[1] - pt[1]), q
changed = True
while changed:
    changed = False
    pts = [(s[0], p) for s in segs for p in (s[1], s[2])] + [(l, v) for v in vias for l in 'FB']
    for i, s in enumerate(segs):
        for lay, p in pts:
            if lay != s[0]: continue
            u, d, q = proj(p, s[1], s[2])
            L = math.dist(s[1], s[2])
            if 1e-3 < u * L < L - 1e-3 and d < s[3] / 2:
                segs[i] = [s[0], s[1], q, s[3]]; segs.append([s[0], q, s[2], s[3]])
                changed = True; break
        if changed: break

# node merging (union-find on layer-tagged points)
parent = {}
def find(a):
    parent.setdefault(a, a)
    while parent[a] != a:
        parent[a] = parent[parent[a]]; a = parent[a]
    return a
def union(a, c): parent[find(a)] = find(c)
def tag(lay, p): return (lay, round(p[0], 3), round(p[1], 3))
allpts = [tag(s[0], p) for s in segs for p in (s[1], s[2])]
for a in allpts: find(a)
for i, a in enumerate(allpts):                     # endpoints inside each other's copper
    for c in allpts[i + 1:]:
        if a[0] == c[0] and math.hypot(a[1] - c[1], a[2] - c[2]) < 0.13:
            union(a, c)
viaF, viaB = {}, {}
for k, v in enumerate(vias):
    for lay, store in (('F', viaF), ('B', viaB)):
        hits = [a for a in allpts if a[0] == lay and math.hypot(a[1] - v[0], a[2] - v[1]) < 0.3]
        node = ('V' + lay, k)
        find(node)
        for a in hits: union(a, node)
        store[k] = node
padnode = {}
for name, p in pads.items():
    node = ('P', name); find(node)
    for a in allpts:
        if a[0] == 'F' and p.HitTest(pcbnew.VECTOR2I(pcbnew.FromMM(a[1]), pcbnew.FromMM(a[2]))):
            union(a, node)
    padnode[name] = node

# graph of segments between merged nodes, then collapse degree-2 plain nodes
edges = []
for s in segs:
    a, c = find(tag(s[0], s[1])), find(tag(s[0], s[2]))
    if a != c: edges.append([a, c, math.dist(s[1], s[2]), s[0]])
keep = {find(n) for n in list(viaF.values()) + list(viaB.values()) + list(padnode.values())}
adj = collections.defaultdict(list)
for i, e in enumerate(edges):
    adj[e[0]].append(i); adj[e[1]].append(i)
alive = set(range(len(edges)))
for n in list(adj):
    if n in keep or len(adj[n]) != 2: continue
    i, j = adj[n]
    if i not in alive or j not in alive or i == j: continue
    ei, ej = edges[i], edges[j]
    oi = ei[1] if ei[0] == n else ei[0]; oj = ej[1] if ej[0] == n else ej[0]
    edges.append([oi, oj, ei[2] + ej[2], ei[3] if ei[3] == ej[3] else ei[3] + ej[3]])
    k = len(edges) - 1; alive -= {i, j}; alive.add(k)
    for o, old in ((oi, i), (oj, j)):
        adj[o] = [k if x == old else x for x in adj[o]]
    adj[n] = []
name = {}
def nm(n):
    n = find(n)
    if n not in name:
        if n[0] == 'P': name[n] = n[1].replace('.', '_')
        elif n[0] in ('VF', 'VB'): name[n] = 'v%d%s' % (n[1], n[0][1].lower())
        else: name[n] = 'n%d' % len(name)
    return name[n]

# nearest +12V-GND capacitor for each via
caps = []
for f in b.GetFootprints():
    nets = {p.GetNetname() for p in f.Pads()}
    if f.GetReference().startswith('C') and nets == {'+12V', 'GND'}:
        q = f.GetPosition(); caps.append((f.GetReference(), f.GetValue(), mm(q.x), mm(q.y)))
out = {'board': sys.argv[1], 'source': nm(padnode[src[0]]),
       'loads': {k.split('.')[0]: nm(padnode[k]) for k in loads},
       'lines': [[nm(edges[i][0]), nm(edges[i][1]), round(edges[i][2], 3), edges[i][3]] for i in sorted(alive)],
       'vias': []}
for k, v in enumerate(vias):
    d, ref, val = min((math.hypot(c[2] - v[0], c[3] - v[1]), c[0], c[1]) for c in caps)
    out['vias'].append({'xy': [round(v[0], 3), round(v[1], 3)], 'f': nm(viaF[k]), 'b': nm(viaB[k]),
                        'cap': ref, 'cap_value': val, 'cap_mm': round(d, 2)})
tot = collections.Counter()
for l in out['lines']: tot[l[3]] += l[2]
out['length_mm'] = {k: round(v, 1) for k, v in tot.items()}
json.dump(out, open(sys.argv[2], 'w'), indent=1)
print('lines', len(out['lines']), 'vias', len(vias), 'length', out['length_mm'], 'loads', out['loads'])
for v in out['vias']: print('  via', v['xy'], '->', v['cap'], v['cap_value'], v['cap_mm'], 'mm')
