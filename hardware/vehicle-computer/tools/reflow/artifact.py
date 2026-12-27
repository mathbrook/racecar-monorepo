"""artifact.py SPEC.json : add a block's pages to the pages artifact's index.html (work/artifact/), copy their PNGs.
SPEC: {"group": "BSPD (new)", "before": "MCU block", "sha": "abc1234", "tag": "BSPD",
       "pages": [[sheet, nav description, [note, ...]], ...]}
Then publish work/artifact/index.html and the listed PNGs (publish_files, patch mode)."""
import json, os, shutil, sys
HERE = os.path.dirname(os.path.abspath(__file__)); A = os.path.join(HERE, "work", "artifact")
sp = json.load(open(sys.argv[1])); f = os.path.join(A, "index.html"); s = open(f, encoding="utf-8").read()
btn = "".join(f'      <button data-k="{k}"><span class="f">{k}</span><span class="d">{d}</span></button>\n' for k, d, _ in sp["pages"])
grp = f'    <div class="group">\n      <h2>{sp["group"]}</h2>\n{btn}    </div>\n'
anchor = f'    <div class="group">\n      <h2>{sp["before"]}</h2>'
assert anchor in s and f'data-k="{sp["pages"][0][0]}"' not in s
s = s.replace(anchor, grp + anchor, 1)
notes = "".join(f'  {json.dumps(k)}: {json.dumps(n)},\n' for k, _, n in sp["pages"])
s = s.replace("const PAGES = {\n", "const PAGES = {\n" + notes, 1)
s = s.replace(" · branch autonomy", f' · {sp["sha"]} ({sp["tag"]}) · branch autonomy', 1)
open(f, "w", encoding="utf-8", newline="").write(s)
for k, _, _ in sp["pages"]: shutil.copy(os.path.join(HERE, "work", "pngs", k + ".png"), A)
print(json.dumps([{"as": "index.html", "path": f}] + [{"as": k + ".png", "path": os.path.join(A, k + ".png")} for k, _, _ in sp["pages"]]))
