"""run_block.py NN SHEET : the whole re-flow of one block from plans/pages_NN.json, block_NN.json, titles_NN.json
(after pack.py and block.py have written work/NN/). Stops if the netlist differs or ERC has errors."""
import json, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); nn, sheet = sys.argv[1], sys.argv[2]
env = dict(os.environ, WORK=os.path.join(HERE, "work", nn), PYTHONUNBUFFERED="1")
R = lambda *a: subprocess.run([sys.executable, os.path.join(HERE, "reflow.py"), *a], env=env, check=True)
pages = json.load(open(os.path.join(HERE, "plans", f"pages_{nn}.json")))["pages"]
for k, p in pages.items():
    if "page" not in sys.argv[3:4] or True:
        R("page", k, p["name"], sheet); R("links", k, p["name"])
R("blk", sheet, os.path.join(env["WORK"], "blk.json"))
r = subprocess.run([sys.executable, os.path.join(HERE, "reflow.py"), "nl", "r" + nn], env=env)
if r.returncode: sys.exit("NETLIST DIFFERS: stop")
r = subprocess.run([sys.executable, os.path.join(HERE, "reflow.py"), "erc"], env=env)
if r.returncode: sys.exit("ERC ERRORS: stop")
R("titles", os.path.join(HERE, "plans", f"titles_{nn}.json")); R("number")
R("png", *json.load(open(os.path.join(HERE, "plans", f"titles_{nn}.json"))).keys())
print("BLOCK DONE", nn)
