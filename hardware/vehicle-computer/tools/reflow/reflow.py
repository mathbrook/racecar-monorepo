"""reflow.py: the B-page re-flow steps in one Python file (Windows or Linux, no jq/nix/WSL).

Talks to the eda-agent HTTP server (EDA_URL, token from EDA_TOKEN_FILE or ~/.claude.json).
Work files go to WORK (default tools/reflow/work, git-ignored).

  reflow.py call TOOL '{json}'            one tool call, prints the reply
  reflow.py objs SHEET                    sheet objects -> work/objs_SHEET.json (split.py order)
  reflow.py page KEY NEWNAME SRC          copy SRC sheet to NEWNAME, B template, keep+move KEY's objects (work/ops.json)
  reflow.py place DOC TOOL ITEMS.json [EXTRA]   batched placement with retries
  reflow.py blk SHEET BLK.json            clear the old sheet, B template, place the block layout (needs work/objs_SHEET.json)
  reflow.py number                        SheetNumber/SheetTotal on every sheet, hierarchy order
  reflow.py nl NAME                       recompile, export netlist, compare with plans/baseline_netlist.csv
  reflow.py png SHEET...                  save + export PNG to work/pngs/SHEET.png
"""
import json, os, re, shutil, sys, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.environ.get("WORK", os.path.join(HERE, "work"))
D = os.environ.get("ALTIUM_DIR", r"C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer")
P = D + r"\Vehicle Computer.PrjPcb"
DOCS = os.environ.get("DOCS_DIR", r"C:\Users\Mathewos\Documents")
URL = os.environ.get("EDA_URL", "http://100.98.180.64:8767/mcp")
TOKEN_FILE = os.environ.get("EDA_TOKEN_FILE", os.path.expanduser(r"~/EDA Agent/workspace/http-token"))
TYPES = ["eSchComponent", "eWire", "eNetLabel", "ePort", "ePowerObject", "eNoERC", "eLabel", "eRectangle", "eJunction", "eTextFrame"]
PROPS = {
    "eSchComponent": "Designator.Text,Location.X,Location.Y",
    "eWire": "Vertices",
    "eNetLabel": "Text,Location.X,Location.Y,Orientation",
    "ePort": "Name,Location.X,Location.Y,IOType,Width,Style",
    "ePowerObject": "Text,Location.X,Location.Y,Style,Orientation",
    "eNoERC": "Location.X,Location.Y",
    "eLabel": "Text,Location.X,Location.Y,OwnerPartId,FontId",
    "eRectangle": "Location.X,Location.Y,Corner.X,Corner.Y,OwnerPartId",
    "eJunction": "Location.X,Location.Y",
    "eTextFrame": "Location.X,Location.Y,Corner.X,Corner.Y,Text",
}

_sess = None


def _token():
    if os.path.exists(TOKEN_FILE):
        return "Bearer " + open(TOKEN_FILE).read().strip()
    return json.load(open(os.path.expanduser("~/.claude.json")))["mcpServers"]["eda-agent"]["headers"]["Authorization"]


def _post(body, timeout=300):
    h = {"Authorization": _token(), "Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    if _sess:
        h["mcp-session-id"] = _sess
    req = urllib.request.Request(URL, json.dumps(body).encode(), h, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.headers.get("mcp-session-id"), r.read().decode("utf-8", "replace")


def call(tool, args=None, timeout=900):
    """One tool call; closes Altium's notification popups (they block the bridge) and retries once."""
    r = _call(tool, args, timeout)
    raw = str(r.get("raw", "")) if isinstance(r, dict) else ""
    if "DIALOG IS ON SCREEN" in raw and close_popups():
        r = _call(tool, args, timeout)
    elif "polling loop is probably not running" in raw or "not responding" in raw:
        print("Altium loop stalled: restarting it"); _call("app_recover_script", {"force": True}, 600)
        r = _call(tool, args, timeout)
    return r


def close_popups():
    """Close TThemedNotificationPopup windows (licence and update toasts); never other dialogs."""
    import ctypes
    u = ctypes.windll.user32; n = 0
    for d in _call("app_list_open_dialogs", {}).get("dialogs", []):
        h = d.get("hwnd"); buf = ctypes.create_unicode_buffer(256)
        if h and u.GetClassNameW(h, buf, 256) and buf.value == "TThemedNotificationPopup":
            u.PostMessageW(h, 0x0010, 0, 0); n += 1; print("closed Altium popup:", " ".join(d.get("ocr_text", []))[:80])
    if n: time.sleep(2)
    return n


def _call(tool, args=None, timeout=900):
    """One tool call; returns the parsed reply (dict) or {'raw': text}."""
    global _sess
    if _sess is None:
        s, _ = _post({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "reflow.py", "version": "0"}}}, 30)
        _sess = s
        _post({"jsonrpc": "2.0", "method": "notifications/initialized"}, 30)
    _, txt = _post({"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": tool, "arguments": args or {}}}, timeout)
    for line in txt.splitlines():
        if line.startswith("data: "):
            m = json.loads(line[6:])
            if "error" in m:
                return {"error": m["error"]}
            parts = [c.get("text", "") for c in m.get("result", {}).get("content", [])]
            t = "".join(parts)
            try:
                return json.loads(t)
            except Exception:
                pass
            try:  # several JSON objects back to back (list replies)
                out, i, dec = [], 0, json.JSONDecoder()
                while i < len(t):
                    o, i = dec.raw_decode(t, i)
                    out.append(o)
                    while i < len(t) and t[i].isspace(): i += 1
                return out
            except Exception:
                return {"raw": t[:2000]}
    try:
        return json.loads(txt)
    except Exception:
        return {"raw": txt[:2000]}


def doc(name):
    return name if ":" in name else D + "\\" + name + ("" if name.endswith(".SchDoc") else ".SchDoc")


def w(name):
    os.makedirs(WORK, exist_ok=True)
    return os.path.join(WORK, name)


def objs(sheet):
    r = call("obj_query", {"items": [{"scope": "doc:" + doc(sheet), "object_type": t, "properties": PROPS[t]} for t in TYPES]})
    json.dump(r, open(w(f"objs_{sheet}.json"), "w"))
    print(sheet, {t: len(i.get("objects", [])) for t, i in zip(TYPES, r.get("items", []))})


def place(docpath, tool, items, extra=None):
    extra = extra or {}
    todo, tries = list(items), 0
    while todo and tries < 8:
        tries += 1
        nxt = []
        for i in range(0, len(todo), 8):
            b = todo[i:i + 8]
            call("app_set_active_document", {"file_path": docpath})
            if tool == "sch_place_wires":
                r = call(tool, dict(extra, wires=b))
                ok = [r.get("failed", 1) == 0 and r.get("placed") == len(b)] * len(b)
            else:
                r = call(tool, dict(extra, items=b))
                res = r.get("items", [])
                ok = [(x.get("success") or x.get("placed")) is True for x in res] if len(res) == len(b) else [False] * len(b)
            nxt += [x for x, k in zip(b, ok) if not k]
        todo = nxt
    print(json.dumps({"tool": tool, "n": len(items), "left": len(todo), "tries": tries}))
    return todo


def page(key, new, src):
    ops = json.load(open(w("ops.json")))[key]
    nd = doc(new)
    if os.path.exists(nd):  # a half-made page from an earlier run: Altium would keep the open copy
        try: call("app_close_document", {"file_path": nd, "discard_changes": True})
        except Exception as e: print("close", e)
        call("proj_remove_document", {"document_path": nd})
        os.remove(nd); print("removed old", new)
    print(call("sch_save_copy_as", {"source_path": doc(src), "target_path": nd, "add_to_project": P}).get("written"))
    call("obj_run_process", {"process_name": "WorkspaceManager:OpenObject", "parameters": "ObjectKind=Document|FileName=" + nd})
    print(call("sch_sheet_template", {"action": "set", "file_path": nd, "template_file": D + r"\KSU_Sheet_B.SchDot"}).get("applied"))
    s = "doc:" + nd
    call("obj_delete", {"scope": s, "object_type": "eWire", "filter": "", "confirm_delete_all": True})
    fix = lambda it: dict(it, scope=s)
    dl = [fix(x) for x in ops["delete"] if x["object_type"] != "eWire"]
    mv = [fix(x) for x in ops["move"] if x["object_type"] != "eWire"]
    def batch(tool, items, key):
        # Retry a batch Altium did not answer; stop if any item matched nothing. A retry after a
        # partial apply would see already-done items as unmatched, so retries go item by item.
        for i in range(0, len(items), 50):
            b = items[i:i + 50]
            for t in range(3):
                r = call(tool, {"items": b}, 1200)
                if r and r.get("operations_processed") is not None:
                    break
                print(tool, "no reply, retry", t + 1)
            else:
                sys.exit(f"{tool}: no reply for batch {i}")
            res = r.get("results") or r.get("items") or []
            miss = [x for x, y in zip(b, res) if not (y.get(key) or y.get("matched") or y.get("deleted"))]
            # a part's body graphics go with the part earlier in the same delete batch
            gone = [x for x in miss if x["object_type"] == "eRectangle"]
            if gone: print(tool, len(gone), "rectangles already gone or moved with their parts")
            miss = [x for x in miss if x not in gone]
            print(tool, r.get("operations_processed"), r.get(key), "unmatched", len(miss))
            if miss:
                json.dump(miss, open(w(f"unmatched_{key}.json"), "w"), indent=1)
                sys.exit(f"{tool}: {len(miss)} items matched nothing (work/unmatched_{key}.json)")
    batch("obj_delete", dl, "total_deleted")
    batch("obj_modify", mv, "total_matched")
    segs = []
    for x in ops["move"]:
        if x["object_type"] == "eWire":
            v = [list(map(float, p.split(","))) for p in x["set"].replace("Vertices=", "").split(";")]
            segs += [{"x1": v[i][0], "y1": v[i][1], "x2": v[i + 1][0], "y2": v[i + 1][1]} for i in range(len(v) - 1)]
    place(nd, "sch_place_wires", segs, {"length_units": "mil"})
    fr = json.load(open(w("frames.json"))).get(key, []) if os.path.exists(w("frames.json")) else []
    for f in fr:
        call("app_set_active_document", {"file_path": nd})
        r = call("sch_place_group_box", dict(f, document_path=nd, match_sheet=True, length_units="mil"))
        print("frame", r.get("success"), f.get("title"))
    print(call("app_save_document", {"file_path": nd}).get("saved"), "DONE", key)


def blk(sheet, blkfile):
    dp = doc(sheet)
    s = "doc:" + dp
    b = json.load(open(blkfile))
    call("app_set_active_document", {"file_path": dp})
    print(call("sch_sheet_template", {"action": "set", "file_path": dp, "template_file": D + r"\KSU_Sheet_B.SchDot"}).get("applied"))
    for t in ["eSheetSymbol", "eWire", "ePort", "eNetLabel", "ePowerObject", "eNoERC", "eJunction", "eSchComponent", "eTextFrame", "eHarnessConnector", "eSignalHarness"]:
        r = call("obj_delete", {"scope": s, "object_type": t, "filter": "", "confirm_delete_all": True})
        print(t, r.get("matched"))
    call("obj_delete", {"scope": s, "object_type": "eRectangle", "filter": "OwnerPartId=-1", "confirm_delete_all": True})
    o = json.load(open(w(f"objs_{sheet}.json")))["items"][6]["objects"]
    # the old group headings: free labels outside the old D title block (x > 27000, y < 1300)
    heads = [{"scope": s, "object_type": "eLabel", "filter": f"Text={x['Text']}|Location.X={x['Location.X']}|Location.Y={x['Location.Y']}"}
             for x in o if x.get("OwnerPartId") == "-1" and not (float(x["Location.X"]) > 27000 and float(x["Location.Y"]) < 1300)]
    if heads:
        print("headings", call("obj_delete", {"items": heads}).get("total_deleted"))
    X = {"length_units": "mil"}
    hent = [e for e in b.get("ent", []) if e.get("harness")]
    b["ent"] = [{k: v for k, v in e.items() if k != "harness"} for e in b.get("ent", [])]
    for k, tool in (("sym", "sch_place_sheet_symbol"), ("ent", "sch_place_sheet_entry"), ("ports", "sch_place_port"), ("wires", "sch_place_wires"), ("harn", "sch_place_signal_harness")):
        if b.get(k):
            place(dp, tool, b[k], X)
    if hent:
        r = call("obj_modify", {"items": [{"scope": s, "object_type": "eSheetEntry", "filter": f"Name={e['entry_name']}|OwnerSheetSymbol={e['sheet_name']}", "set": f"HarnessType={e['entry_name']}"} for e in hent]})
        print("harness entries", r.get("total_matched"), "of", len(hent))
    print(call("app_save_document", {"file_path": dp}).get("saved"), "block", sheet)


def links(key, new):
    """place work/x_KEY.json (harness connectors, stubs, labels, ports, harness lines) on page NEW"""
    dp = doc(new); x = json.load(open(w(f"x_{key}.json"))); X = {"length_units": "mil"}
    for k, tool in (("conns", "sch_place_harness_connector"), ("wires", "sch_place_wires"), ("labels", "sch_place_net_label"), ("ports", "sch_place_port"), ("harn", "sch_place_signal_harness"), ("pp", "sch_place_power_port")):
        if x.get(k):
            place(dp, tool, x[k], X)
    print(call("app_save_document", {"file_path": dp}).get("saved"), "links", key)


def hier_order(names):
    def key(n):
        m = re.match(r"(\d+)_(\d+)_", n)
        return (int(n[:2]), int(m.group(2)) if m else 0)
    return sorted(names, key=key)


def number():
    r = call("proj_list_documents", {"project_path": P})
    lst = r if isinstance(r, list) else r.get("documents", r.get("items", []))
    names = hier_order([x["file_name"] for x in lst if x.get("document_kind") == "SCH"])
    it = []
    for i, n in enumerate(names, 1):
        f = D + "\\" + n
        it += [{"file_path": f, "name": "SheetNumber", "value": str(i)}, {"file_path": f, "name": "SheetTotal", "value": str(len(names))}]
    r = call("proj_set_document_parameter", {"items": it})
    print(len(names), {k: r.get(k) for k in ("count", "succeeded", "failed")})


def compare(a, b):
    def load(f):
        m = {}
        for i, line in enumerate(open(f, encoding="utf-8-sig")):
            line = line.rstrip("\r\n")
            if i == 0 or not line:
                continue
            c = line.split(",")
            m[c[0] + "." + c[1]] = c[-1]
        return m
    def parts(m):
        by = {}
        for k, n in m.items():
            by.setdefault(n, []).append(k)
        return {" ".join(sorted(v)): n for n, v in by.items()}
    A, B = parts(load(a)), parts(load(b))
    oa = [A[s] for s in A if s not in B]
    ob = [B[s] for s in B if s not in A]
    rn = [(A[s], B[s]) for s in A if s in B and A[s] != B[s]]
    for x in oa[:5]: print("only before:", x)
    for x in ob[:5]: print("only after:", x)
    for x in rn[:5]: print("renamed:", *x)
    print("partition diffs:", len(oa), len(ob), "renamed:", len(rn))
    return len(oa) + len(ob) + len(rn)


def nl(name):
    call("proj_force_recompile", {"project_path": P}, 900)
    out = DOCS + rf"\eda571_{name}.csv"
    r = call("proj_export_netlist", {"project_path": P, "net_format": "tabular", "output_path": out}, 900)
    print({k: r.get(k) for k in ("success", "net_count", "node_count")})
    shutil.copy(out, w(f"{name}.csv"))
    return compare(os.path.join(HERE, "plans", "baseline_netlist.csv"), w(f"{name}.csv"))


def png(sheet):
    dp = doc(sheet)
    call("app_save_document", {"file_path": dp})
    out = DOCS + rf"\eda571_{sheet}.png"
    r = call("proj_export_image", {"document_path": dp, "output_path": out, "format": "png", "dpi": 150, "project_path": P}, 900)
    os.makedirs(w("pngs"), exist_ok=True)
    if r.get("success"):
        shutil.copy(out, w(f"pngs/{sheet}.png"))
    print(sheet, r.get("success"), r.get("width_px"), r.get("error", ""))


if __name__ == "__main__":
    a = sys.argv[1:]
    c = a.pop(0)
    if c == "call": print(json.dumps(call(a[0], json.loads(a[1]) if len(a) > 1 else {}), indent=1)[:20000])
    elif c == "objs": [objs(s) for s in a]
    elif c == "page": page(*a)
    elif c == "place": place(doc(a[0]), a[1], json.load(open(a[2])), json.loads(a[3]) if len(a) > 3 else {"length_units": "mil"})
    elif c == "blk": blk(*a)
    elif c == "links": links(*a)
    elif c == "number": number()
    elif c == "nl": sys.exit(1 if nl(a[0]) else 0)
    elif c == "png": [png(s) for s in a]
    elif c == "cmp": compare(*a)
    elif c in ("erc", "sync", "titles", "restore"): pass
    else: print(__doc__)


def erc():
    r = call("proj_run_erc", {"limit": 0}, 900); v = r.get("violations", [])
    json.dump(r, open(w("erc.json"), "w"))
    err = [x["detail"] for x in v if x.get("level") == "error"]; dup = [x["detail"] for x in v if "uplicate net" in x["description"]]
    print("ERC", r.get("violation_count"), "errors", len(err), err[:10], "duplicate nets", dup[:10])
    return len(err) + len(dup)


def sync(prefixes):
    """copy the named sheets (by prefix) and their .Harness files, plus the project file, into the repo's altium/"""
    dst = os.path.normpath(os.path.join(HERE, "..", "..", "altium")); n = 0
    for f in os.listdir(D):
        if f.endswith((".SchDoc", ".Harness")) and any(f.startswith(p) for p in prefixes) or f == "Vehicle Computer.PrjPcb":
            shutil.copy2(os.path.join(D, f), os.path.join(dst, f)); n += 1
    print("synced", n)


if __name__ == "__main__" and sys.argv[1] in ("erc", "sync"):
    sys.exit(erc()) if sys.argv[1] == "erc" else sync(sys.argv[2:])


def titles(path):
    T = json.load(open(path))
    r = call("proj_set_document_parameter", {"items": [{"file_path": doc(k), "name": "Title", "value": v} for k, v in T.items()]})
    print("titles", r.get("succeeded") if isinstance(r, dict) else r)


if __name__ == "__main__" and sys.argv[1] == "titles":
    titles(sys.argv[2])


def restore(prefix):
    """Undo a failed block run: drop its pages from the project and put the block sheet back from the repo."""
    import glob
    pages = sorted({os.path.basename(f)[:-7] for f in glob.glob(D + "\\" + prefix + "_[0-9]_*.SchDoc")})
    for n in pages:
        try: call("app_close_document", {"file_path": doc(n), "discard_changes": True})
        except Exception: pass
    if pages: print("removed", call("proj_remove_document", {"items": [{"document_path": doc(n)} for n in pages]}).get("succeeded"), pages)
    for f in glob.glob(D + "\\" + prefix + "_[0-9]_*"): os.remove(f)
    blk_ = [f for f in glob.glob(os.path.join(HERE, "..", "..", "altium", prefix + "_*.SchDoc")) if not os.path.basename(f)[len(prefix) + 1].isdigit()][0]
    b = doc(os.path.basename(blk_)[:-7])
    call("app_close_document", {"file_path": b, "discard_changes": True})
    shutil.copy(blk_, b)
    call("obj_run_process", {"process_name": "WorkspaceManager:OpenObject", "parameters": "ObjectKind=Document|FileName=" + b})
    print("restored", b, len(call("obj_query", {"scope": "doc:" + b, "object_type": "eSchComponent", "properties": "Designator"}).get("objects", [])), "parts")


if __name__ == "__main__" and len(sys.argv) > 2 and sys.argv[1] == "restore":
    restore(sys.argv[2])
