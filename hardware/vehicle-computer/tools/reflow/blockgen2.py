# blockgen2.py SHEET : block sheet layout for the power sheets -> blk_SHEET.json
import json,sys
s=sys.argv[1]
io={"0":"unspecified","1":"output","2":"input","3":"bidirectional"}
src="01_Power_Input" if s=="01" else "02_Rails"
pio={p["Name"]:io[p["IOType"]] for p in json.load(open(f"objs_{src}.json"))["items"][3]["objects"]}
pio["LV_IN"]=pio.get("LV_IN","input")
if s=="01":
    S=[("01_1_Power_LV_Input.SchDoc","LV input and controller",["LV_FAULT","LV_SENSE","LV_IN"]),
       ("01_3_Power_Feeds.SchDoc","Internal feeds",["LV_IN","ACT_IN"]),
       ("01_2_Power_Offboard.SchDoc","Off-board supplies",["EN_FRONT","PG_FRONT","FRONT_PWR","EN_VN","VN_PWR"])]
else:
    S=[("02_1_Rails_MCU.SchDoc","MCU domain rails",["HOLDUP_EN"]),
       ("02_2_Rails_Sensor_Net.SchDoc","Sensor supplies and network rail",["ADC_SENS_A","ADC_SENS_B","EN_NET","PG_NET"]),
       ("02_3_Rails_CM5.SchDoc","5V_CM5 buck",["EN_CM5","PG_CM5"])]
X1,X2=5500,8500; top=10000; sym=[];ent=[];ports=[];wires=[];seen={}
for f,name,L in S:
    h=(len(L)+1)*100+300; sym.append({"x1":X1,"y1":top,"x2":X2,"y2":top-h,"sheet_file_name":f,"sheet_name":name})
    for i,p in enumerate(L):
        d=200+100*i; y=top-d
        ent.append({"sheet_name":name,"entry_name":p,"side":"left","distance_from_top":d,"io_type":pio[p]})
        if p in seen:
            wires+=[{"x1":X1,"y1":y,"x2":5300,"y2":y},{"x1":5300,"y1":y,"x2":5300,"y2":seen[p]}]
        else:
            seen[p]=y; ports.append({"name":p,"x":3300,"y":y,"io_type":pio[p],"width":1800,"style":"horizontal"}); wires.append({"x1":5100,"y1":y,"x2":X1,"y2":y})
    top-=h+500
json.dump({"sym":sym,"ent":ent,"ports":ports,"wires":wires},open(f"blk_{s}.json","w")); print(s,len(ent),len(ports))
