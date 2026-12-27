# usage: place.py DOC TOOL ITEMS.json [key=val extra json]  -> places items in batches, refocusing DOC before each batch, retrying failures
import json,subprocess,sys
import os; E=os.environ.get("E","eda.sh")
doc,tool,items=sys.argv[1],sys.argv[2],json.load(open(sys.argv[3]))
extra=json.loads(sys.argv[4]) if len(sys.argv)>4 else {}
def call(t,a):
    r=subprocess.run([E,t,json.dumps(a)],capture_output=True,text=True,timeout=900).stdout
    try: return json.loads(r)
    except Exception: return {"raw":r[:300]}
todo=list(items); tries=0
while todo and tries<8:
    tries+=1; nxt=[]
    for i in range(0,len(todo),8):
        b=todo[i:i+8]
        call("app_set_active_document",{"file_path":doc})
        if tool=="sch_place_wires": r=call(tool,dict(extra,wires=b)); ok=[r.get("failed",1)==0 and r.get("placed")==len(b)]*len(b)
        else:
            r=call(tool,dict(extra,items=b)); res=r.get("items",[])
            ok=[(x.get("success") or x.get("placed")) is True for x in res] if len(res)==len(b) else [False]*len(b)
        nxt+=[x for x,k in zip(b,ok) if not k]
    todo=nxt
print(json.dumps({"tool":tool,"left":len(todo),"tries":tries}))
