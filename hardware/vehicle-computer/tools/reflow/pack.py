"""pack.py SPEC.json SHEET -> work/plan.json, work/scopes.json, then runs bin/split.py into work/ops.json.

SPEC: {"pages": {KEY: {"name": NEWNAME, "top": 10500, "rows": [[[x1,y1,x2,y2], ...], ...]}}}
Each row's boxes are packed left to right from x 500 (300 gap); rows go down from `top`, 300 apart.
List smaller boxes first where old boxes overlap (split.py takes the first box that holds an object).
`"order"` (optional, list of [page,row,i]) sets the test order of boxes in plan.json.
"""
import json, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); WORK = os.environ.get("WORK", os.path.join(HERE, "work"))
spec = json.load(open(sys.argv[1])); sheet = sys.argv[2]
D = r"C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer"
boxes = []
for key, pg in spec["pages"].items():
    top = pg.get("top", 10500)
    for row in pg["rows"]:
        x = 500; low = top
        for r in row:
            x1, y1, x2, y2 = r
            dx, dy = x - x1, top - y2
            boxes.append({"r": r, "page": key, "d": [dx, dy], "at": [x, top - (y2 - y1), x + x2 - x1, top]})
            x += x2 - x1 + 300; low = min(low, top - (y2 - y1))
        top = low - 300
    for b in boxes:
        if b["page"] == key:
            a = b["at"]
            if a[0] < 300 or a[2] > 16700 or a[1] < 300 or (a[2] > 13000 and a[1] < 1300):
                print("WARN off page or on title block:", key, a)
# smaller boxes first so overlapping old boxes resolve to the inner one
boxes.sort(key=lambda b: (b["r"][2] - b["r"][0]) * (b["r"][3] - b["r"][1]))
json.dump({"boxes": boxes}, open(os.path.join(WORK, "plan.json"), "w"), indent=0)
json.dump({k: "doc:" + D + "\\" + v["name"] + ".SchDoc" for k, v in spec["pages"].items()}, open(os.path.join(WORK, "scopes.json"), "w"))
subprocess.run([sys.executable, "-I", os.path.join(HERE, "bin", "split.py"), os.path.join(WORK, f"objs_{sheet}.json"),
                os.path.join(WORK, "plan.json"), os.path.join(WORK, "scopes.json"), os.path.join(WORK, "ops.json")])

# cut groups: an old group box no plan box holds whole is deleted on every page, and each plan box cut from it
# gets a new frame (work/frames.json); a cut without the old heading gets "HEADING (continued)"
o = json.load(open(os.path.join(WORK, f"objs_{sheet}.json")))["items"]
F = lambda r: [float(r["Location.X"]), float(r["Location.Y"]), float(r["Corner.X"]), float(r["Corner.Y"])]
groups = [F(r) for r in o[7]["objects"] if r.get("OwnerPartId") == "-1"]
labels = [(l["Text"], float(l["Location.X"]), float(l["Location.Y"]), l) for l in o[6]["objects"]
          if l.get("OwnerPartId") == "-1" and not (float(l["Location.X"]) > 27000 and float(l["Location.Y"]) < 1300)]
ins = lambda x, y, r: r[0] <= x <= r[2] and r[1] <= y <= r[3]
ops = json.load(open(os.path.join(WORK, "ops.json"))); scopes = json.load(open(os.path.join(WORK, "scopes.json")))
frames = {k: [] for k in scopes}
for g in groups:
    if any(b["r"][0] <= g[0] and b["r"][1] <= g[1] and g[2] <= b["r"][2] and g[3] <= b["r"][3] for b in boxes):
        continue
    gr = g; filt = "Location.X=%g|Location.Y=%g|Corner.X=%g|Corner.Y=%g|OwnerPartId=-1" % tuple(g)
    for k in scopes: ops[k]["delete"].append({"scope": scopes[k], "object_type": "eRectangle", "filter": filt})
    head = [t for t, x, y, _ in labels if ins(x, y, g) and y > g[3] - 400]
    for b in boxes:
        r = b["r"]
        if ins((r[0] + r[2]) / 2, (r[1] + r[3]) / 2, g):
            has = any(ins(x, y, r) for t, x, y, _ in labels if t in head)
            a = b["at"]
            fr = {"x1": a[0], "y1": a[1] - 100, "x2": a[2], "y2": a[3] + 100, "title": "" if has or not head else head[0] + " (continued)"}
            hf = [l.get("FontId") for t, x, y, l in labels if t in head and l.get("FontId")]
            if hf: fr["title_font_id"] = int(hf[0])
            frames[b["page"]].append(fr)
            print("frame", b["page"], a, frames[b["page"]][-1]["title"])
# free labels no plan box holds (not the old title block) would stay at their old place on every page: delete them
for t, x, y, l in labels:
    if not any(ins(x, y, b["r"]) for b in boxes):
        print("WARN label outside every box, deleted:", t)
        for k in scopes: ops[k]["delete"].append({"scope": scopes[k], "object_type": "eLabel", "filter": f"Text={t}|Location.X={l['Location.X']}|Location.Y={l['Location.Y']}|OwnerPartId=-1"})
json.dump(ops, open(os.path.join(WORK, "ops.json"), "w")); json.dump(frames, open(os.path.join(WORK, "frames.json"), "w"))
