import sys
from gen import *
# common meas
def common(t0=0, t1=None, vfin=None):
    return f"""
.meas tran vlvin_max MAX V(lvin)
.meas tran vlvin_min MIN V(lvin)
.meas tran vo_max MAX V(vo)
.meas tran vo_min MIN V(vo)
.meas tran lvp_max MAX V(lvp)
.meas tran lvp_min MIN V(lvp)
.meas tran vinp_max MAX V(vinp)
.meas tran vinp_min MIN V(vinp)
.meas tran g_max MAX V(g)
.meas tran g_min MIN V(g)
.meas tran gv_max MAX V(gv)
.meas tran vds1_max MAX V(vds1)
.meas tran vds1_min MIN V(vds1)
.meas tran vds2_max MAX V(vds2)
.meas tran vds2_min MIN V(vds2)
.meas tran vgs1_max MAX V(vgs1)
.meas tran vgs1_min MIN V(vgs1)
.meas tran vgs2_max MAX V(vgs2)
.meas tran vgs2_min MIN V(vgs2)
.meas tran isns_max MAX I(Vsns)
.meas tran isns_min MIN I(Vsns)
.meas tran icap_max MAX V(icap)
.meas tran pr6_max MAX V(pr6)
.meas tran pcl_max MAX V(pcl)
.meas tran ptvs_max MAX V(ptvs)
.meas tran itvs_max MAX I(D1a)
.meas tran itvs_min MIN I(D1a)
.meas tran pfet_max MAX V(pfet)
.meas tran efet INTEG V(pfet)
.meas tran etvs INTEG V(ptvs)
.meas tran uvnode_max MAX V(uv)
.meas tran uvnode_min MIN V(uv)
.meas tran ovnode_max MAX V(ov)
.meas tran ovnode_min MIN V(ov)
.meas tran lat_max MAX V(lat)
"""
def hot(v, load, name, sub="LTC4367"):
    src=f"Vs src0 0 PWL(0 0 1u {v})"
    m=common()+f"""
.meas tran t10 WHEN V(lvp)={0.1*v} RISE=1
.meas tran t90 WHEN V(lvp)={0.9*v} RISE=1
.meas tran t_ov10 WHEN V(vo)={0.1*v} RISE=1
.meas tran vfinal FIND V(lvp) AT=0.059
.meas tran icap_pk MAX V(icap) FROM 0.03 TO 0.06
"""
    netlist(name,src,load,"60m","20u",m,sub=sub)

def pwl(name,pts,load,tstop,tmax,meas,**kw):
    src="Vs src0 0 PWL("+" ".join(pts)+")"
    netlist(name,src,load,tstop,tmax,common()+meas,**kw)
def bsrc(name,expr,load,tstop,tmax,meas,**kw):
    src=f"Bs src0 0 V={expr}"
    netlist(name,src,load,tstop,tmax,common()+meas,**kw)
def build():
    hot(12,2.4,"r1a_12V"); hot(24,4.8,"r1b_24V"); hot(9,9/17.6,"r1c_9V_17A6")
    m2="""
.meas tran vo_max_step MAX V(vo) FROM 0.0999 TO 0.2
.meas tran lvp_max_step MAX V(lvp) FROM 0.0999 TO 0.2
.meas tran vds1_max_step MAX V(vds1) FROM 0.0999 TO 0.2
.meas tran vds2_min_step MIN V(vds2) FROM 0.0999 TO 0.2
.meas tran vinp_ss AVG V(vinp) FROM 0.15 TO 0.2
.meas tran pr6_ss AVG V(pr6) FROM 0.15 TO 0.2
.meas tran pcl_ss AVG V(pcl) FROM 0.15 TO 0.2
.meas tran i6_ss AVG I(R6) FROM 0.15 TO 0.2
.meas tran vo_ss AVG V(vo) FROM 0.15 TO 0.2
.meas tran t_off WHEN V(gv)=1 FALL=1
.meas tran t_off2 WHEN V(lvp)=20 FALL=1
.meas tran t_rec WHEN V(lvp)=20 RISE=2
.meas tran vlvp_final FIND V(lvp) AT=0.299
"""
    def pw(e): return ["0 0","1u 24","100m 24","%s 60"%e,"200m 60","200.01m 24"]
    pwl("r2a_step_10us",pw("100.01m"),4.8,"300m","20u",m2)
    pwl("r2a_step_100us",pw("100.1m"),4.8,"300m","20u",m2)
    pwl("r2a_step_1ms",pw("101m"),4.8,"300m","20u",m2)
    pwl("r2a_step_1ms_v1",pw("101m"),4.8,"300m","20u",m2,sub="LTC4367-1")
    pwl("r2a_step_1ms_vbrmin",pw("101m"),4.8,"300m","20u",m2,clbv=32.75)
    m2b="""
.meas tran t_ovtrip WHEN V(gv)=1 FALL=1
.meas tran vlvin_at_trip FIND V(lvin) WHEN V(gv)=1 FALL=1
.meas tran vo_at_trip FIND V(vo) WHEN V(gv)=1 FALL=1
.meas tran vlvp_after FIND V(lvp) AT=1.19
.meas tran vds1_max_ramp MAX V(vds1)
"""
    pwl("r2b_ramp0to60",["0 0","1 60","1.2 60"],4.8,"1.2","100u",m2b)
    for e,en in (("1u","1us"),("100u","100us"),("1m","1ms")):
        pwl("r3a_rev60_"+en,["0 0",e+" -60"],4.8,"60m","20u","")
        pwl("r3b_rev24_"+en,["0 0",e+" -24"],4.8,"60m","20u","")
    pwl("r3b_rev24_1us_cvin100n",["0 0","1u -24"],4.8,"60m","20u","",cvin="100n")
    pwl("r3a_rev60_1us_cvin100n",["0 0","1u -60"],4.8,"60m","20u","",cvin="100n")
    m4="""
.meas tran ptvs_pk MAX V(ptvs) FROM 0.0799 TO 0.0815
.meas tran etvs_pulse INTEG V(ptvs) FROM 0.0799 TO 0.0815
.meas tran itvs_pk MAX I(D1a) FROM 0.0799 TO 0.0815
.meas tran itvs_neg MIN I(D1a) FROM 0.0799 TO 0.0815
.meas tran vlvin_pk MAX V(lvin) FROM 0.0799 TO 0.0815
.meas tran vlvin_neg MIN V(lvin) FROM 0.0799 TO 0.0815
.meas tran vlvp_pre FIND V(lvp) AT=0.0799
.meas tran vlvp_min_dist MIN V(lvp) FROM 0.0799 TO 0.14
.meas tran t_rec WHEN V(lvp)=20 RISE=2
.meas tran vinp_pk MAX V(vinp) FROM 0.0799 TO 0.0815
.meas tran vinp_neg MIN V(vinp) FROM 0.0799 TO 0.0815
.meas tran pr6_pulse MAX V(pr6) FROM 0.0799 TO 0.0815
.meas tran pcl_pulse MAX V(pcl) FROM 0.0799 TO 0.0815
"""
    e2a="24+u(time-80m)*50*exp(-(time-80m)/21.7u)*min((time-80m)/1u,1)"
    bsrc("r4a_iso2a",f"min(time/1u,1)*{e2a}",4.8,"200m","1u",m4,ri=2)
    bsrc("r4a_iso2a_v1",f"min(time/1u,1)*{e2a}",4.8,"200m","1u",m4,ri=2,sub="LTC4367-1")
    e1="24-u(time-80m)*150*exp(-(time-80m)/0.8686m)*min((time-80m)/1u,1)"
    m4b=m4.replace("0.0815","0.0875").replace("TO 0.14","TO 0.2")
    bsrc("r4b_iso1",f"min(time/1u,1)*{e1}",4.8,"250m","5u",m4b,ri=10,riend="90m")
    bsrc("r4b_iso1_v1",f"min(time/1u,1)*{e1}",4.8,"250m","5u",m4b,ri=10,riend="90m",sub="LTC4367-1")
    m5="""
.meas tran isns_pk MAX I(Vsns) FROM 0.0799 TO 0.095
.meas tran t_ipk WHEN I(Vsns)=25.8 RISE=1
.meas tran t_open WHEN V(lat)=0.5 RISE=1
.meas tran i_at_open FIND I(Vsns) WHEN V(lat)=0.5 RISE=1
.meas tran e_fet5 INTEG V(pfet) FROM 0.0799 TO 0.095
.meas tran i2t INTEG I(Vsns)*I(Vsns) FROM 0.0799 TO 0.095
.meas tran vds_pk MAX V(vds1) FROM 0.0799 TO 0.095
.meas tran vlvin_min5 MIN V(lvin) FROM 0.0799 TO 0.095
.meas tran vo_min5 MIN V(vo) FROM 0.0799 TO 0.095
.meas tran vo_max5 MAX V(vo) FROM 0.0799 TO 0.095
.meas tran pfet_pk MAX V(pfet) FROM 0.0799 TO 0.095
"""
    pwl("r5_short24",["0 0","1u 24"],4.8,"95m","2u",m5,short=True)
    m6="""
.meas tran t_cut WHEN V(gv)=1 FALL=1
.meas tran vo_min6 MIN V(vo) FROM 0.1 TO 0.25
.meas tran t_rec WHEN V(lvp)=20 RISE=2
"""
    pw6=["0 0","1u 24","100m 24","101m 7","150m 7","151m 24"]
    pwl("r6_brownout",pw6,4.8,"260m","20u",m6)
    pwl("r6_brownout_v1",pw6,4.8,"260m","20u",m6,sub="LTC4367-1")
if __name__=="__main__":
    build()
    import glob
    sel=sys.argv[1:]
    import json
    res={}
    for f in sorted(glob.glob("r*.net")):
        n=f[:-4]
        if sel and not any(n.startswith(x) for x in sel): continue
        t=time.time(); r=run(n); r["_sec"]=round(time.time()-t)
        res[n]=r; print(n,r["_sec"],"s",r["_err"],flush=True)
    json.dump(res,open("results_%s.json"%("_".join(sel) or "all"),"w"),indent=1)
