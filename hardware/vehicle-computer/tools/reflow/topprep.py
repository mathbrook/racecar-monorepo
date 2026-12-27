"""topprep.py : per block sheet, save its ports (work/top/ports_<block>.json) and choose harness stub columns
to the right of what is drawn (top_layout["stubs"]). Column width 3800 (label, connector, harness port)."""
import json, os, reflow as R
HERE = os.path.dirname(os.path.abspath(__file__)); T = os.path.join(HERE, "work", "top")
LAY = json.load(open(os.path.join(HERE, "plans", "top_layout.json"))); I = json.load(open(os.path.join(HERE, "plans", "top_ifaces.json")))
SHEET_W, TOP, FLOOR, COLW = 16700, 10300, 1400, 3800
for b, s in LAY["symbols"].items():
    d = "doc:" + R.doc(s["file"][:-7])
    q = R.call("obj_query", {"items": [
        {"scope": d, "object_type": "ePort", "properties": "Name,Location.X,Location.Y,Width,IOType"},
        {"scope": d, "object_type": "eWire", "properties": "Vertices"},
        {"scope": d, "object_type": "eSheetSymbol", "properties": "Location.X,Location.Y,XSize,YSize"},
        {"scope": d, "object_type": "eSignalHarness", "properties": "Vertices"}]}, 600)["items"]
    ports, wires, syms, harn = (i["objects"] for i in q)
    json.dump({"objects": ports}, open(os.path.join(T, f"ports_{b}.json"), "w"))
    xs = [float(p["Location.X"]) + float(p["Width"]) for p in ports]
    xs += [float(v.split(",")[0]) for w in wires + harn for v in w["Vertices"].split(";")]
    xs += [float(o["Location.X"]) + float(o["XSize"]) for o in syms]
    x0 = (int(max(xs)) // 100 + 6) * 100 + 100  # label start, 600 clear of the drawing
    need = sum((len(I["ifaces"][t]) + 1) * 100 + 300 for t in I["blocks"][b] if not t.startswith("w:"))
    cols, x = [], x0
    while x + COLW <= SHEET_W and len(cols) * (TOP - FLOOR) < need: cols.append([x, TOP]); x += COLW
    ok = len(cols) * (TOP - FLOOR) >= need
    LAY["stubs"][b] = cols
    print(b, "drawn to", int(max(xs)), "columns", cols, "need", need, "OK" if ok else "NO ROOM")
json.dump(LAY, open(os.path.join(HERE, "plans", "top_layout.json"), "w"), indent=1)
