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
