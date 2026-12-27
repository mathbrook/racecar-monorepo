"""topapply.py : apply topgen's output. Each block sheet: harnessed ports out, stub labels + harness connectors
+ harness ports in. Then 00_Top rebuilt from work/top/top.json with reflow.blk. Run nl/erc after."""
import json, os, sys, reflow as R
HERE = os.path.dirname(os.path.abspath(__file__)); T = os.path.join(HERE, "work", "top")
LAY = json.load(open(os.path.join(HERE, "plans", "top_layout.json")))
X = {"length_units": "mil"}
only = sys.argv[1:]
for b, s in LAY["symbols"].items():
    if only and b not in only: continue
    dp = R.doc(s["file"][:-7]); sc = "doc:" + dp; x = json.load(open(os.path.join(T, f"blk_{b}.json")))
    R.call("app_set_active_document", {"file_path": dp})
    for i in range(0, len(x["delete"]), 50):
        r = R.call("obj_delete", {"items": [dict(d, scope=sc) for d in x["delete"][i:i + 50]]}, 1200)
        miss = [d["filter"] for d, y in zip(x["delete"][i:i + 50], r.get("results") or []) if not y.get("deleted")]
        if miss or not r.get("results"): sys.exit(f"{b}: port delete missed {miss or r}")
    for k, tool in (("conns", "sch_place_harness_connector"), ("wires", "sch_place_wires"), ("labels", "sch_place_net_label"),
                    ("harn", "sch_place_signal_harness"), ("ports", "sch_place_port")):
        if x.get(k) and R.place(dp, tool, x[k], X): sys.exit(f"{b}: {tool} left items")
    print(R.call("app_save_document", {"file_path": dp}).get("saved"), "top links", b)
if not only or "TOP" in only:
    R.objs("00_Top")
    R.blk("00_Top", os.path.join(T, "top.json"))
