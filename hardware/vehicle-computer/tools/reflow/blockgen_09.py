# blockgen.py: 09_Orin block sheet layout -> blk.json
import json
o=json.load(open("objs.json"))["items"][3]["objects"]
io={"0":"unspecified","1":"output","2":"input","3":"bidirectional"}
pio={p["Name"]:io[p["IOType"]] for p in o}
pp=json.load(open("ports_by_page.json"))
# stack order top to bottom; right-side links: (name, kind, distance)
S=[("bb","09_1_Orin_BuckBoost.SchDoc","Orin buck-boost",[("ORIN_BB","h")]),
   ("mod","09_2_Orin_Module.SchDoc","Orin module power and control",[("ORIN_BB","h"),("ORIN_SYS_RST_N","w"),("ORIN_HB","w")]),
   ("pcie","09_4_Orin_PCIe_NVMe.SchDoc","Orin PCIe, Ethernet, NVMe",[("ORIN_HB","w")]),
   ("rails","09_3_Orin_Rails_CAN.SchDoc","Orin rails and CAN",[("ORIN_SYS_RST_N","w"),("ORIN_CAN_IO","h")]),
   ("io","09_5_Orin_IO_Cameras.SchDoc","Orin GPIO, UART, cameras",[("ORIN_CAN_IO","h")])]
lane={"ORIN_BB":8400,"ORIN_HB":8600,"ORIN_CAN_IO":8400,"ORIN_SYS_RST_N":9000}
X1,X2=5500,8000; top=10200
sym=[];ent=[];ports=[];wires=[];harn=[];ends={}
for k,f,name,links in S:
    L=sorted(pp.get(k,[])); n=max(len(L),len(links)+1)
    h=(n+1)*100+200; y1=top; y2=top-h
    sym.append({"x1":X1,"y1":y1,"x2":X2,"y2":y2,"sheet_file_name":f,"sheet_name":name})
    for i,p in enumerate(L):
        d=200+100*i; y=y1-d
        ent.append({"sheet_name":name,"entry_name":p,"side":"left","distance_from_top":d,"io_type":pio[p]})
        ports.append({"name":p,"x":3300,"y":y,"io_type":pio[p],"width":1800,"style":"horizontal"}); wires.append({"x1":5100,"y1":y,"x2":X1,"y2":y})
    for i,(nm,kind) in enumerate(links):
        d=200+100*i; y=y1-d
        ent.append({"sheet_name":name,"entry_name":nm,"side":"right","distance_from_top":d,"io_type":"bidirectional","harness":kind=="h"})
        ends.setdefault(nm,[]).append((y,kind))
    top=y2-400
for nm,((ya,kind),(yb,_)) in ends.items():
    v=[[X2,ya],[lane[nm],ya],[lane[nm],yb],[X2,yb]]
    if kind=="h": harn.append({"vertices":v})
    else:
        for a,b in zip(v,v[1:]): wires.append({"x1":a[0],"y1":a[1],"x2":b[0],"y2":b[1]})
print("bottom",top+400, len(ent),len(ports))
json.dump({"sym":sym,"ent":ent,"ports":ports,"wires":wires,"harn":harn},open("blk.json","w"))
