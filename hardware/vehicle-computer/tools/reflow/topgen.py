"""topgen.py : 00_Top as interface harnesses (tq #571).

Inputs: plans/top_ifaces.json (topnets grouping: ifaces {TYPE: [net]}, singles, blocks {block: [TYPE | w:NET]}),
plans/top_layout.json ({"symbols": {block: {"file", "col": 0|1}}, "stubs": {block: [[x, top], ...]}}),
work/top/ports_<block>.json (obj_query of the block sheet's ports).
Writes work/top/blk_<block>.json (what changes on each block sheet: harnessed ports become a wire and a
label, harness connectors with every member of their type, harness ports) and work/top/top.json (the new 00_Top).
Every connector of a type carries the type's full member list; a block wires only the members it has.
"""
import json, os
HERE = os.path.dirname(os.path.abspath(__file__)); T = os.path.join(HERE, "work", "top")
I = json.load(open(os.path.join(HERE, "plans", "top_ifaces.json"))); LAY = json.load(open(os.path.join(HERE, "plans", "top_layout.json")))
ifaces, blocks = I["ifaces"], I["blocks"]
member = {n: t for t, L in ifaces.items() for n in L}

# block sheets
for b, types in blocks.items():
    if b in LAY.get("direct", []): continue
    ports = json.load(open(os.path.join(T, f"ports_{b}.json")))["objects"]
    have = {p["Name"]: p for p in ports}
    dele, W, L, C, H, HP = [], [], [], [], [], []
    for p in ports:
        if p["Name"] in member:
            x, y, wd = float(p["Location.X"]), float(p["Location.Y"]), float(p["Width"])
            dele.append({"object_type": "ePort", "filter": f"Name={p['Name']}|Location.X={p['Location.X']}|Location.Y={p['Location.Y']}"})
            W.append({"x1": x, "y1": y, "x2": x + wd, "y2": y}); L.append({"text": p["Name"], "x": x + 100, "y": y})
    cols = [c + [1400] if len(c) == 2 else c for c in LAY["stubs"][b]]; ci = 0; x0, top, fl = cols[0]
    for t in [t for t in types if not t.startswith("w:")]:
        m = ifaces[t]; h = (len(m) + 1) * 100
        while top - h < fl and ci + 1 < len(cols): ci += 1; x0, top, fl = cols[ci]
        if top - h < fl: print("WARN", b, t, "below the floor")
        cx, cw = x0 + 1300, 1100
        C.append({"x": cx, "y": top, "width": cw, "height": h, "harness_type": t, "entries": m, "entry_side": "left", "entry_pitch": 100})
        for i, e in enumerate(m):
            if e in have:  # this block's member: stub + label; others stay unwired
                y = top - 100 * (i + 1); W.append({"x1": x0 - 100, "y1": y, "x2": cx, "y2": y}); L.append({"text": e, "x": x0, "y": y})
        ty, tx = top - 100, cx + cw
        H.append({"vertices": [[tx, ty], [tx + 200, ty]]}); HP.append({"name": t, "x": tx + 200, "y": ty, "io_type": "bidirectional", "width": 1000, "style": "horizontal"})
        top -= h + 300
    miss = [n for t in types if not t.startswith("w:") for n in ifaces[t] if b in I["name2blocks"][n] and n not in have]
    if miss: print("WARN", b, "members on top but no port here:", miss)
    json.dump({"delete": dele, "wires": W, "labels": L, "conns": C, "harn": H, "ports": HP}, open(os.path.join(T, f"blk_{b}.json"), "w"))
    print(b, "ports out", len(dele), "harnesses", len(C), "stub bottom", top)

IOT = {"0": "unspecified", "1": "output", "2": "input", "3": "bidirectional"}
PIO = {(b, p["Name"]): IOT.get(str(p.get("IOType", "0")), "unspecified") for b in blocks
       for p in json.load(open(os.path.join(T, f"ports_{b}.json")))["objects"]}

# 00_Top: two columns of symbols facing a lane field; right column 50 mil off so stubs never share a y
X = {0: (1000, 3500), 1: (13000, 15500)}
ITEMS = {b: [t for t in blocks[b] if not t.startswith("w:")] + [t[2:] for t in blocks[b] if t.startswith("w:")] for b in LAY["symbols"]}

def layout():
    tops = {0: 10200, 1: 10150}; ends, sym, ent = {}, [], []
    for b, s in LAY["symbols"].items():
        c = s["col"]; x1, x2 = X[c]; side = "right" if c == 0 else "left"; ex = x2 if c == 0 else x1
        items = ITEMS[b]; hgt = (len(items) + 1) * 100 + 200; top = tops[c]
        sym.append({"x1": x1, "y1": top, "x2": x2, "y2": top - hgt, "sheet_file_name": s["file"], "sheet_name": b})
        for i, t in enumerate(items):
            d = 200 + 100 * i; y = top - d; hk = t in ifaces
            io = "bidirectional" if hk else PIO.get((b, t), "unspecified")
            ent.append({"sheet_name": b, "entry_name": t, "side": side, "distance_from_top": d, "io_type": io, "harness": hk})
            ends.setdefault(t, []).append((ex, y, b))
        tops[c] = top - hgt - 300
    return tops, ends, sym, ent

# entries in the order of their partners' heights (barycentre), so harnesses cross less
for _ in range(6):
    tops, ends, sym, ent = layout()
    for b in ITEMS:
        bary = lambda t: -sum(y for _, y, o in ends[t] if o != b) / max(1, sum(1 for e in ends[t] if e[2] != b))
        ITEMS[b] = sorted(ITEMS[b], key=bary)
tops, ends, sym, ent = layout()
print("columns end at", tops)
# lanes: nets with ends on one column only sit next to it, shortest nearest; the rest in the middle.
# A lane x is shared by nets whose vertical spans do not overlap.
span = {t: (min(y for _, y, _ in E), max(y for _, y, _ in E)) for t, E in ends.items()}
grp = {t: ({e[0] for e in E} == {X[0][1]} and 0) or ({e[0] for e in E} == {X[1][0]} and 2) or 1 for t, E in ends.items()}
lanes, x = {}, 3800
for g in (0, 1, 2):
    ts = sorted([t for t in ends if grp[t] == g], key=lambda t: span[t][1] - span[t][0], reverse=(g == 2))
    tracks = []
    for t in ts:
        lo, hi = span[t]
        for tr in tracks:
            if all(hi + 150 < l or lo - 150 > h for l, h in tr[1]): tr[1].append((lo, hi)); lanes[t] = tr[0]; break
        else:
            x += 230; tracks.append((x, [(lo, hi)])); lanes[t] = x
    x += 230
print("lanes", len(set(lanes.values())), "x", min(lanes.values()), max(lanes.values()))
if max(lanes.values()) > 12600: print("WARN lanes reach", max(lanes.values()))
ends = {t: [(e[0], e[1]) for e in E] for t, E in ends.items()}
wires, harn = [], []
for t, E in ends.items():
    ln = lanes[t]; E = sorted(E, key=lambda e: e[1]); paths = []
    if len(E) < 2: print("WARN", t, "has one end"); continue
    lo, hi = E[0], E[-1]
    paths.append([[hi[0], hi[1]], [ln, hi[1]], [ln, lo[1]], [lo[0], lo[1]]])
    paths += [[[e[0], e[1]], [ln, e[1]]] for e in E[1:-1]]
    for v in paths:
        if t in ifaces: harn.append({"vertices": v})
        else: wires += [{"x1": a[0], "y1": a[1], "x2": q[0], "y2": q[1]} for a, q in zip(v, v[1:])]
json.dump({"sym": sym, "ent": ent, "wires": wires, "harn": harn}, open(os.path.join(T, "top.json"), "w"))
print("top: symbols", len(sym), "entries", len(ent), "lanes", len(lanes), "x", min(lanes.values()), max(lanes.values()))
