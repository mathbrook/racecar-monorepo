import json,sys
objs=json.load(open(sys.argv[1])); plan=json.load(open(sys.argv[2])); scope_by_page=json.load(open(sys.argv[3]))
types=["eSchComponent","eWire","eNetLabel","ePort","ePowerObject","eNoERC","eLabel","eRectangle","eJunction","eTextFrame"]
def inbox(x,y,b): return b[0]<=x<=b[2] and b[1]<=y<=b[3]
def boxof(pts):
    for i,b in enumerate(plan["boxes"]):
        if all(inbox(x,y,b["r"]) for x,y in pts): return i
    return None
out={p:{"delete":[],"move":[]} for p in scope_by_page}
unplaced=[]; names={}
for t,item in zip(types,objs["items"]):
    for o in item["objects"]:
        f=lambda k:float(o[k])
        if t=="eWire":
            pts=[tuple(map(float,v.split(","))) for v in o["Vertices"].split(";")]
            filt="Vertices="+o["Vertices"]
        elif t in("eRectangle","eTextFrame"):
            pts=[(f("Location.X"),f("Location.Y")),(f("Corner.X"),f("Corner.Y"))]
            filt="Location.X=%s|Location.Y=%s|Corner.X=%s|Corner.Y=%s"%(o["Location.X"],o["Location.Y"],o["Corner.X"],o["Corner.Y"])+("|OwnerPartId=-1" if t=="eRectangle" else "")
        else:
            pts=[(f("Location.X"),f("Location.Y"))]
            filt="Location.X=%s|Location.Y=%s"%(o["Location.X"],o["Location.Y"])
            if t=="eSchComponent": filt="Designator.Text=%s|"%o["Designator.Text"]+filt
            if t in("eNetLabel","eLabel","ePowerObject"): filt="Text=%s|"%o["Text"]+filt
            if t=="ePort": filt="Name=%s|"%o["Name"]+filt
            if t=="eLabel": filt+="|OwnerPartId=-1"
        bi=boxof(pts)
        if bi is None:
            unplaced.append((t,o.get("Text",o.get("Name",o.get("Designator.Text",""))),pts[0])); continue
        b=plan["boxes"][bi]; dx,dy=b["d"]; page=b["page"]
        if t in("eNetLabel","ePort"): names.setdefault(o.get("Text",o.get("Name")),set()).add((page,t))
        for p in scope_by_page:
            sc=scope_by_page[p]
            if p!=page: out[p]["delete"].append({"scope":sc,"object_type":t,"filter":filt})
            else:
                if t=="eWire": s="Vertices="+";".join("%d,%d"%(x+dx,y+dy) for x,y in pts)
                elif t in("eRectangle","eTextFrame"): s="Location.X=%d|Location.Y=%d|Corner.X=%d|Corner.Y=%d"%(pts[0][0]+dx,pts[0][1]+dy,pts[1][0]+dx,pts[1][1]+dy)
                else: s="Location.X=%d|Location.Y=%d"%(pts[0][0]+dx,pts[0][1]+dy)
                out[p]["move"].append({"scope":sc,"object_type":t,"filter":filt,"set":s})
json.dump(out,open(sys.argv[4],"w")); print("UNPLACED",len(unplaced)); [print(" ",u) for u in unplaced]; json.dump({k:sorted(v) for k,v in names.items()},open(sys.argv[4]+".names.json","w"),default=list)
print("unplaced",len(unplaced)); [print(" ",u) for u in unplaced if u[0]!="eLabel"]
cross={n:sorted({p for p,_ in v}) for n,v in names.items() if len({p for p,_ in v})>1}
print("cross-page names",cross)
ports={}
for n,v in names.items():
    for p,t in v:
        if t=="ePort": ports.setdefault(p,[]).append(n)
print({p:len(v) for p,v in ports.items()}); json.dump({"ports":ports,"cross":cross},open(sys.argv[4]+".nets.json","w"))
for p in out: print(p,len(out[p]["delete"]),len(out[p]["move"]))
