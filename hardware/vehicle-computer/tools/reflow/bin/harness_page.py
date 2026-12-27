# harness_page.py CFG.json -> for each page: connectors.json, stubs wires, labels, ports, harness lines (files in cwd)
# CFG: {"pages":{key:{"doc":path,"conns":[{"type":T,"entries":[...],"x":X,"top":Y,"w":W,"label_x":LX}]}}}
import json,sys
cfg=json.load(open(sys.argv[1]))
for k,p in cfg["pages"].items():
    C=[];W=[];L=[];P=[];H=[]
    for c in p["conns"]:
        n=len(c["entries"]); C.append({"x":c["x"],"y":c["top"],"width":c["w"],"height":(n+1)*100,"harness_type":c["type"],"entries":c["entries"],"entry_side":"left","entry_pitch":100})
        for i,e in enumerate(c["entries"]):
            y=c["top"]-100*(i+1); W.append({"x1":c["label_x"]-100,"y1":y,"x2":c["x"],"y2":y}); L.append({"text":e,"x":c["label_x"],"y":y})
        ty=c["top"]-100; tx=c["x"]+c["w"]
        P.append({"name":c["type"],"x":tx+200,"y":ty,"io_type":"bidirectional","width":900}); H.append({"vertices":[[tx,ty],[tx+200,ty]]})
    for nm,v in (("conn",C),("wires",W),("labels",L),("ports",P),("harn",H)): json.dump(v,open(f"{k}_{nm}.json","w"))
    print(k,len(C),len(W))
