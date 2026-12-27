# cuts.py SHEET axis x1 y1 x2 y2 : clean cut lines through a box (no wire, part body or text crosses them)
import json,sys
s,axis=sys.argv[1],sys.argv[2]; B=list(map(float,sys.argv[3:7]))
o=json.load(open(f"objs_{s}.json"))["items"]
inb=lambda x,y:B[0]<=x<=B[2] and B[1]<=y<=B[3]
spans=[]  # (lo,hi) intervals along the cut axis that a cut may not pass strictly inside
k=1 if axis=="y" else 0
for w in o[1]["objects"]:
    pts=[tuple(map(float,v.split(","))) for v in w["Vertices"].split(";")]
    if all(inb(*p) for p in pts): spans.append((min(p[k] for p in pts),max(p[k] for p in pts)))
for r in [r for r in o[7]["objects"] if r["OwnerPartId"]!="-1"]:
    a=(float(r["Location.X"]),float(r["Location.Y"])); b=(float(r["Corner.X"]),float(r["Corner.Y"]))
    if inb(*a) and inb(*b): spans.append((min(a[k],b[k])-30,max(a[k],b[k])+30))
for i,t in ((0,"c"),(2,"l"),(3,"p"),(4,"w"),(5,"n"),(6,"t")):
    for p in o[i]["objects"]:
        x,y=float(p["Location.X"]),float(p["Location.Y"])
        if not inb(x,y): continue
        if axis=="y":
            m=60; spans.append((y-m,y+m))
        else:
            txt=p.get("Text") or p.get("Name") or ""; w=len(txt)*75 if t in "ltw" else 0
            if t=="p": w=float(p.get("Width",1000))
            spans.append((x-200,x+max(w,200)))
lo,hi=(B[1],B[3]) if axis=="y" else (B[0],B[2])
free=[v for v in range(int(lo)+100,int(hi),10) if not any(a<v<b for a,b in spans)]
# group into bands
bands=[];st=None;pv=None
for v in free:
    if st is None: st=v
    elif v!=pv+10: bands.append((st,pv)); st=v
    pv=v
if st is not None: bands.append((st,pv))
print([b for b in bands if b[1]-b[0]>=0])
