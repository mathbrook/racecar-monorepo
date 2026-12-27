"""block.py CFG.json SHEET : page-crossing links and the block sheet for one re-flowed block.

CFG: {"pages": {KEY: {"file": "03_1_....SchDoc", "title": "Sensing and comparators",
                      "x": 12700, "top": 10300}},          # where the page's link stubs go (label x, top)
      "harness": {TYPE: [NET, ...]},                       # page-crossing nets bundled per interface
      "single": [NET, ...],                                # page-crossing nets kept as single ports
      "order": [KEY, ...]}                                 # sheet symbol order top to bottom
Reads work/ops.json.nets.json (from split.py: each page's block ports and the page-crossing names),
work/objs_SHEET.json (port IO types). Writes work/x_KEY.json per page and work/blk.json.
Every page-crossing name must be in exactly one harness or in single (checked).
"""
import json, os, sys
HERE = os.path.dirname(os.path.abspath(__file__)); WORK = os.environ.get("WORK", os.path.join(HERE, "work"))
cfg = json.load(open(sys.argv[1])); sheet = sys.argv[2]
nets = json.load(open(os.path.join(WORK, "ops.json.nets.json")))
io = {"0": "unspecified", "1": "output", "2": "input", "3": "bidirectional"}
pio = {p["Name"]: io[p["IOType"]] for p in json.load(open(os.path.join(WORK, f"objs_{sheet}.json")))["items"][3]["objects"]}
cross = nets["cross"]
member = {n: h for h, L in cfg.get("harness", {}).items() for n in L}
for n in cfg.get("single", []): member[n] = None
missing = [n for n in cross if n not in member]
extra = [n for n in member if n not in cross]
assert not missing, f"page-crossing names with no link: {missing}"
if extra: print("WARN not page-crossing (ignored):", extra)

links = {}  # page -> [(name, kind, members)]
for h, L in cfg.get("harness", {}).items():
    pages = sorted({p for n in L if n in cross for p in cross[n]})
    for p in pages:
        m = [n for n in L if n in cross and p in cross[n]]
        links.setdefault(p, []).append((h, "h", m))
for n in cfg.get("single", []):
    if n in cross:
        for p in cross[n]: links.setdefault(p, []).append((n, "w", [n]))

# page stubs; cfg "io": {NET: {KEY: "output"|"input"}} gives a single link's direction per page
dirs = cfg.get("io", {})
for k, pg in cfg["pages"].items():
    x0, top = pg["x"], pg["top"]; C = []; Wr = []; L = []; Pt = []; H = []
    for name, kind, m in links.get(k, []):
        if kind == "h":
            cx, cw = x0 + 1000, 1300
            C.append({"x": cx, "y": top, "width": cw, "height": (len(m) + 1) * 100, "harness_type": name, "entries": m, "entry_side": "left", "entry_pitch": 100})
            for i, e in enumerate(m):
                y = top - 100 * (i + 1); Wr.append({"x1": x0 - 100, "y1": y, "x2": cx, "y2": y}); L.append({"text": e, "x": x0, "y": y})
            ty = top - 100; tx = cx + cw
            H.append({"vertices": [[tx, ty], [tx + 200, ty]]}); Pt.append({"name": name, "x": tx + 200, "y": ty, "io_type": "bidirectional", "width": 1100, "style": "horizontal"})
            top -= (len(m) + 1) * 100 + 300
        else:
            y = top - 100; Wr.append({"x1": x0 - 100, "y1": y, "x2": x0 + 1300, "y2": y}); L.append({"text": name, "x": x0, "y": y})
            Pt.append({"name": name, "x": x0 + 1300, "y": y, "io_type": dirs.get(name, {}).get(k, "bidirectional"), "width": 1500, "style": "horizontal"})
            top -= 400
    if top < 1500: print("WARN page", k, "link stubs reach", top)
    json.dump({"conns": C, "wires": Wr, "labels": L, "ports": Pt, "harn": H}, open(os.path.join(WORK, f"x_{k}.json"), "w"))
    print(k, "links", [(n, kd) for n, kd, _ in links.get(k, [])])

# block sheet
X1, X2 = 5500, 8500; top = 10200
sym = []; ent = []; ports = []; wires = []; harn = []; ends = {}
for k in cfg["order"]:
    pg = cfg["pages"][k]; Lp = sorted(nets["ports"].get(k, [])); R = links.get(k, [])
    n = max(len(Lp), len(R), 1); h = (n + 1) * 100 + 200
    sym.append({"x1": X1, "y1": top, "x2": X2, "y2": top - h, "sheet_file_name": pg["file"], "sheet_name": pg["title"]})
    for i, p in enumerate(Lp):
        d = 200 + 100 * i; y = top - d
        ent.append({"sheet_name": pg["title"], "entry_name": p, "side": "left", "distance_from_top": d, "io_type": pio.get(p, "bidirectional")})
        ports.append({"name": p, "x": 3300, "y": y, "io_type": pio.get(p, "bidirectional"), "width": 1800, "style": "horizontal"})
        wires.append({"x1": 5100, "y1": y, "x2": X1, "y2": y})
    for i, (nm, kind, _) in enumerate(R):
        d = 200 + 100 * i; y = top - d
        ent.append({"sheet_name": pg["title"], "entry_name": nm, "side": "right", "distance_from_top": d, "io_type": dirs.get(nm, {}).get(k, "bidirectional"), "harness": kind == "h"})
        ends.setdefault(nm, []).append((y, kind))
    top -= h + 400
if top < 1300: print("WARN block sheet reaches", top)
# nest the lanes: the shortest span runs closest to the symbols, 300 mil apart
for li, (nm, E) in enumerate(sorted(ends.items(), key=lambda kv: max(y for y, _ in kv[1]) - min(y for y, _ in kv[1]))):
    lane = X2 + 400 + 300 * li; ys = sorted(y for y, _ in E); kind = E[0][1]
    paths = [[[X2, ys[-1]], [lane, ys[-1]], [lane, ys[0]], [X2, ys[0]]]] + [[[X2, y], [lane, y]] for y in ys[1:-1]]
    for v in paths:
        if kind == "h": harn.append({"vertices": v})
        else: wires += [{"x1": a[0], "y1": a[1], "x2": b[0], "y2": b[1]} for a, b in zip(v, v[1:])]
json.dump({"sym": sym, "ent": ent, "ports": ports, "wires": wires, "harn": harn}, open(os.path.join(WORK, "blk.json"), "w"))
print("block bottom", top + 400, "entries", len(ent), "ports", len(ports), "lanes", len(ends))
