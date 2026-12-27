import sys, json, glob, os, time
sys.path.insert(0,'.')
import runs
from gen import run
runs.build()
skip=set(sys.argv[1:])
res={}
if os.path.exists("results_all.json"): res=json.load(open("results_all.json"))
for f in sorted(glob.glob("r*.net")):
    n=f[:-4]
    if n in skip or n in res and res[n].get("vo_max") is not None: continue
    t=time.time(); r=run(n,150); r["_sec"]=round(time.time()-t); res[n]=r
    print(n,r["_sec"],"s",len(r),flush=True)
    for x in glob.glob(n+"*.raw"):
        try: os.remove(x)
        except: pass
    json.dump(res,open("results_all.json","w"),indent=1)
print("ALLDONE",flush=True)
