"""sweep.py NET... : make power-carrying nets power ports everywhere (user rule, 2026-12-27).

Leaf pages (no sheet symbols): each sheet port of NET becomes a bar power port at the port's wired end,
pointing away from the wire. Block sheets and 00_Top: the port, the sheet entries of NET and every wire
(and net label) joined only to them are deleted. Stops before writing if a wire group touches another name.
"""
import json, sys, collections
import reflow as R

NETS = set(sys.argv[1:])
q = R.call("obj_query", {"items": [
    {"scope": "project", "object_type": "ePort", "properties": "Name,Location.X,Location.Y,Width,Alignment,Style"},
    {"scope": "project", "object_type": "eSheetEntry", "properties": "Name,Location.X,Location.Y"},
    {"scope": "project", "object_type": "eWire", "properties": "Vertices"},
    {"scope": "project", "object_type": "eNetLabel", "properties": "Text,Location.X,Location.Y"},
    {"scope": "project", "object_type": "eSheetSymbol", "properties": "SheetName"}]}, 1800)["items"]
ports, ents, wires, labels, syms = (i["objects"] for i in q)
block = {s["_doc"] for s in syms}
P = lambda o: (float(o["Location.X"]), float(o["Location.Y"]))
wseg = collections.defaultdict(list)  # doc -> [(vertices str, [pts])]
for w in wires:
    v = [tuple(map(float, p.split(","))) for p in w["Vertices"].split(";")]
    wseg[w["_doc"]].append((w["Vertices"], v))

def on(p, a, b):
    return (a[0] == b[0] == p[0] and min(a[1], b[1]) <= p[1] <= max(a[1], b[1])) or \
           (a[1] == b[1] == p[1] and min(a[0], b[0]) <= p[0] <= max(a[0], b[0]))

def group(doc, seeds):
    """Wires reachable from the seed points (vertex or T contact either way)."""
    pts, segs, got, grew = set(seeds), [], set(), True
    while grew:
        grew = False
        for i, (_, v) in enumerate(wseg[doc]):
            if i in got: continue
            mine = list(zip(v, v[1:]))
            # a known point on this wire, or this wire's end on a known wire (T)
            if any(on(p, a, b) for p in pts for a, b in mine) or any(on(e, a, b) for e in (v[0], v[-1]) for a, b in segs):
                got.add(i); pts |= set(v); segs += mine; grew = True
    return got, pts

ops = collections.defaultdict(lambda: {"del": [], "pp": [], "ent": []})
bad = []
for doc in sorted({o["_doc"] for o in ports + ents if (o.get("Name") in NETS)}):
    myp = [p for p in ports if p["_doc"] == doc and p["Name"] in NETS]
    mye = [e for e in ents if e["_doc"] == doc and e["Name"] in NETS]
    if doc in block:
        for n in NETS:
            pp = [p for p in myp if p["Name"] == n]; ee = [e for e in mye if e["Name"] == n]
            if not pp and not ee: continue
            seeds = [P(e) for e in ee] + [P(p) for p in pp] + [(P(p)[0] + float(p["Width"]), P(p)[1]) for p in pp]
            got, pts = group(doc, seeds)
            # anything else of another name on these wires?
            others = [o["Name"] for o in ports + ents if o["_doc"] == doc and o["Name"] != n and P(o) in pts] + \
                     [l["Text"] for l in labels if l["_doc"] == doc and l["Text"] != n and P(l) in pts]
            if others: bad.append((doc, n, others)); continue
            d = ops[doc]["del"]
            d += [{"object_type": "ePort", "filter": f"Name={n}|Location.X={p['Location.X']}|Location.Y={p['Location.Y']}"} for p in pp]
            if ee: ops[doc]["ent"].append(n)  # obj_delete cannot remove sheet entries: select + Sch:Clear
            d += [{"object_type": "eWire", "filter": f"Vertices={wseg[doc][i][0]}"} for i in got]
            d += [{"object_type": "eNetLabel", "filter": f"Text={n}|Location.X={l['Location.X']}|Location.Y={l['Location.Y']}"}
                  for l in labels if l["_doc"] == doc and l["Text"] == n and P(l) in pts]
    else:
        ends = {q_ for _, v in wseg[doc] for q_ in (v[0], v[-1])}
        verts = {q_: v for _, v in wseg[doc] for q_ in (v[0], v[-1])}
        for p in myp:
            x, y = P(p); w_ = float(p["Width"]); cand = [(x, y), (x + w_, y)]
            hit = [c for c in cand if c in ends]
            if len(hit) != 1: bad.append((doc, p["Name"], f"port ends wired: {hit}")); continue
            c = hit[0]; v = verts[c]; far = v[1] if v[0] == c else v[-2]
            orient = 2 if far[0] > c[0] else 0 if far[0] < c[0] else (3 if far[1] > c[1] else 1)
            ops[doc]["del"].append({"object_type": "ePort", "filter": f"Name={p['Name']}|Location.X={p['Location.X']}|Location.Y={p['Location.Y']}"})
            ops[doc]["pp"].append({"text": p["Name"], "x": c[0], "y": c[1], "style": "bar", "orientation": orient})

for b in bad: print("STOP", b)
if bad: sys.exit("nothing written")
for doc, o in ops.items():
    s = "doc:" + doc
    R.call("app_set_active_document", {"file_path": doc})
    for n in o["ent"]:
        R.call("obj_deselect_all", {})
        R.call("obj_select", {"object_type": "eSheetEntry", "filter": f"Name={n}"})
        R.call("obj_run_process", {"process_name": "Sch:Clear", "parameters": ""})
        left = R.call("obj_query", {"scope": s, "object_type": "eSheetEntry", "filter": f"Name={n}", "properties": "Name"}).get("objects", [])
        if left: sys.exit(f"entry {n} not removed on {doc}")
    print(doc.rsplit("\\", 1)[-1], "entries removed", o["ent"])
    if not o["del"]:
        print("  saved", R.call("app_save_document", {"file_path": doc}).get("saved")); continue
    r = R.call("obj_delete", {"items": [dict(x, scope=s) for x in o["del"]]}, 1200)
    res = r.get("results") or []
    miss = [x["filter"] for x, y in zip(o["del"], res) if not y.get("deleted")]
    print(doc.rsplit("\\", 1)[-1], "deleted", r.get("total_deleted"), "of", len(o["del"]), "missed", miss)
    if miss:  # a wire Altium re-split since the query: delete the current wire with the same end points
        cur = R.call("obj_query", {"scope": s, "object_type": "eWire", "properties": "Vertices"}).get("objects", [])
        for m in list(miss):
            if not m.startswith("Vertices="): continue
            v = m[9:].split(";"); a, b = v[0], v[-1]
            hit = [c["Vertices"] for c in cur if {a, b} <= set(c["Vertices"].split(";"))]
            for h in hit:
                if R.call("obj_delete", {"scope": s, "object_type": "eWire", "filter": "Vertices=" + h}).get("matched"): miss.remove(m); break
        print("  after re-match, missed", miss)
    if miss: sys.exit("delete missed: stop")
    if o["pp"]:
        R.call("app_set_active_document", {"file_path": doc})
        r = R.call("sch_place_power_port", {"items": o["pp"], "length_units": "mil"})
        print("  power ports", r.get("succeeded"), "of", len(o["pp"]))
    print("  saved", R.call("app_save_document", {"file_path": doc}).get("saved"))
json.dump({k: v for k, v in ops.items()}, open(R.w("sweep_ops.json"), "w"), indent=1)
