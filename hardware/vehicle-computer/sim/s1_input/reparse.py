import re, glob, json
num=r"(-?\d[\d.]*(?:e[+-]?\d+)?)"
def parse(log):
    raw=open(log,"rb").read()
    txt=raw.decode("utf-16",errors="ignore") if raw[:2]==bytes([255,254]) else raw.decode("latin-1")
    d={}
    for l in txt.splitlines():
        m=re.match(r"^(\w+):(.*)$",l)
        if not m: continue
        k,rest=m.group(1).lower(),m.group(2)
        if "failed" in rest: d[k]=None; continue
        mm=re.search(r" AT "+num,rest) or re.search(r"=\s*"+num,rest)
        if mm: d[k]=float(mm.group(1))
    return d
R={f[:-4]:parse(f) for f in glob.glob("r*.log")}
json.dump(R,open("results_all.json","w"),indent=1)
