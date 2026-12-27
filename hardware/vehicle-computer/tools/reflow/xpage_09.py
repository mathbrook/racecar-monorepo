# xpage.py: harness connectors and single ports for the Orin pages' page-crossing nets -> x_<page>.json
import json
C={ "09_1_Orin_BuckBoost":{"h":[("ORIN_BB",["ORIN_BB_EN","ORIN_PG"],11200,6000)],"s":[]},
    "09_2_Orin_Module":{"h":[("ORIN_BB",["ORIN_BB_EN","ORIN_PG"],8100,5000)],"s":[("ORIN_SYS_RST_N",8100,3900),("ORIN_HB",8100,3600)]},
    "09_3_Orin_Rails_CAN":{"h":[("ORIN_CAN_IO",["ORIN_CAN_TXD","ORIN_CAN_RXD"],1200,5000)],"s":[("ORIN_SYS_RST_N",1200,3900)]},
    "09_4_Orin_PCIe_NVMe":{"h":[],"s":[("ORIN_HB",1200,4000)]},
    "09_5_Orin_IO_Cameras":{"h":[("ORIN_CAN_IO",["ORIN_CAN_TXD","ORIN_CAN_RXD"],1200,5200)],"s":[]}}
for pg,c in C.items():
    conns=[];wires=[];labels=[];ports=[];harn=[]
    for t,m,x0,top in c["h"]:
        cx=x0+1300; conns.append({"x":cx,"y":top,"width":1300,"height":(len(m)+1)*100,"harness_type":t,"entries":m,"entry_side":"left","entry_pitch":100})
        for i,e in enumerate(m):
            y=top-100*(i+1); wires.append({"x1":x0,"y1":y,"x2":cx,"y2":y}); labels.append({"text":e,"x":x0+100,"y":y})
        tx,ty=cx+1300,top-100; harn.append({"vertices":[[tx,ty],[tx+200,ty]]}); ports.append({"name":t,"x":tx+200,"y":ty,"io_type":"bidirectional","width":1100,"style":"horizontal"})
    for n,x0,y in c["s"]:
        wires.append({"x1":x0,"y1":y,"x2":x0+1400,"y2":y}); labels.append({"text":n,"x":x0+100,"y":y})
        ports.append({"name":n,"x":x0+1400,"y":y,"io_type":"bidirectional","width":1500,"style":"horizontal"})
    json.dump({"conns":conns,"wires":wires,"labels":labels,"ports":ports,"harn":harn},open(f"x_{pg}.json","w"))
