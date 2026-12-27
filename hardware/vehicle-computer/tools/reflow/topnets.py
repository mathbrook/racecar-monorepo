"""topnets.py : 00_Top connectivity from work/top.json -> work/topnets.json: [{"name", "ends": [[block, entry], ...]}]
Wires join at shared vertices and where a wire end lies on another wire (T); entries join the wire end at their point."""
import json, collections
it = json.load(open("work/top.json"))["items"]
syms = {s["SheetName"]: s["FileName"] for s in it[0]["objects"]}
ents = it[1]["objects"]; wires = it[2]["objects"]; labels = it[3]["objects"]
segs = []
for w in wires:
    v = [tuple(map(float, p.split(","))) for p in w["Vertices"].split(";")]
    segs += list(zip(v, v[1:]))
P = {}
def f(a):
    P.setdefault(a, a)
    while P[a] != a: P[a] = P[P[a]]; a = P[a]
    return a
def u(a, b): P[f(a)] = f(b)
def on(p, s):
    (x1, y1), (x2, y2) = s; x, y = p
    return (x1 == x2 == x and min(y1, y2) <= y <= max(y1, y2)) or (y1 == y2 == y and min(x1, x2) <= x <= max(x1, x2))
pts = set()
for a, b in segs: u(("s", a, b), ("s", a, b)); pts |= {a, b}
for s in segs: u(("p", s[0]), ("s",) + s); u(("p", s[1]), ("s",) + s)
for p in pts:
    for s in segs:
        if on(p, s): u(("p", p), ("s",) + s)
for e in ents:
    p = (float(e["Location.X"]), float(e["Location.Y"]))
    u(("e", e["OwnerSheetSymbol"], e["Name"]), ("p", p))
    for s in segs:
        if on(p, s): u(("p", p), ("s",) + s)
for l in labels:
    p = (float(l["Location.X"]), float(l["Location.Y"]))
    u(("l", l["Text"]), ("l", l["Text"]))
    for s in segs:
        if on(p, s): u(("l", l["Text"]), ("s",) + s)
g = collections.defaultdict(list)
for k in list(P):
    if k[0] == "e": g[f(k)].append([k[1], k[2]])
nets = [{"ends": sorted(v)} for v in g.values()]
alone = [n for n in nets if len(n["ends"]) < 2]
multi = [n for n in nets if len(n["ends"]) >= 2]
json.dump(multi, open("work/topnets.json", "w"), indent=0)
print("nets", len(multi), "unconnected entries", len(alone), [a["ends"] for a in alone][:10])
print("blocks per net", collections.Counter(len({b for b, _ in n["ends"]}) for n in multi))
print("named differently", [n["ends"] for n in multi if len({e for _, e in n["ends"]}) > 1][:15])
