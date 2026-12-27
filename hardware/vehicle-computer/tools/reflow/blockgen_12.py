# blockgen.py: 12_Connectors block sheet -> blk.json
import json
io={"0":"unspecified","1":"output","2":"input","3":"bidirectional"}
pio={p["Name"]:io[p["IOType"]] for p in json.load(open("objs.json"))["items"][3]["objects"]}
pp=json.load(open("ports_by_page.json"))
def order(lst,last=(),first=()):
    m=[x for x in lst if x not in last and x not in first]; return list(first)+m+list(last)
cols=[[("12_2_Conn_Front_Rear.SchDoc","Front and rear harness",order(pp["harn"],last=["BSPD_SENS_5V"]),[]),
       ("12_1_Conn_Power_ACC.SchDoc","Power, SDC, ACT, ACC",order(pp["pwr"]+["BSPD_SENS_5V"],first=["BSPD_SENS_5V"]),[])],
      [("12_4_Conn_Ethernet_Camera.SchDoc","Ethernet and camera",pp["net"],[]),
       ("12_3_Conn_Sensors_Cockpit.SchDoc","Sensors and cockpit",order(pp["sens"],last=["USB_TELEMETRY_P","USB_TELEMETRY_N"]),["USB_TELEMETRY_VBUS","LIDAR_SYNC_OS1"]),
       ("12_5_Conn_USB_Debug.SchDoc","USB and debug",order(pp["usb"],first=["USB_TELEMETRY_N","USB_TELEMETRY_P"]),["LIDAR_SYNC_OS1","USB_TELEMETRY_VBUS"])]]
sym=[];ent=[];ports=[];wires=[];seen={};right={}
for ci,col in enumerate(cols):
    PX=600+5600*ci; X1=PX+2300; X2=X1+2500; lane=PX+2050; top=10300
    for f,name,L,R in col:
        n=max(len(L),len(R)); h=(n+1)*100+200
        sym.append({"x1":X1,"y1":top,"x2":X2,"y2":top-h,"sheet_file_name":f,"sheet_name":name})
        for i,p in enumerate(L):
            d=200+100*i; y=top-d; ent.append({"sheet_name":name,"entry_name":p,"side":"left","distance_from_top":d,"io_type":pio.get(p,"bidirectional")})
            if p in seen:
                ln=PX+(1950 if p=="USB_TELEMETRY_P" else 2150); wires+=[{"x1":X1,"y1":y,"x2":ln,"y2":y},{"x1":ln,"y1":y,"x2":ln,"y2":seen[p]}]
            else:
                seen[p]=y; ports.append({"name":p,"x":PX,"y":y,"io_type":pio.get(p,"bidirectional"),"width":1800,"style":"horizontal"}); wires.append({"x1":PX+1800,"y1":y,"x2":X1,"y2":y})
        for i,p in enumerate(R):
            d=200+100*i; y=top-d; ent.append({"sheet_name":name,"entry_name":p,"side":"right","distance_from_top":d,"io_type":("unspecified" if p=="USB_TELEMETRY_VBUS" else "bidirectional")})
            right.setdefault(p,[]).append(y)
        top-=h+400
    for k,(p,ys) in enumerate(right.items()):
        lx=X2+(300 if p=="LIDAR_SYNC_OS1" else 500)
        wires+=[{"x1":X2,"y1":ys[0],"x2":lx,"y2":ys[0]},{"x1":lx,"y1":ys[0],"x2":lx,"y2":ys[1]},{"x1":lx,"y1":ys[1],"x2":X2,"y2":ys[1]}]
    right={}
    print("col",ci,"bottom",top+400)
json.dump({"sym":sym,"ent":ent,"ports":ports,"wires":wires},open("blk.json","w")); print(len(ent),len(ports))
