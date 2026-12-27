# Generates LTspice netlists for the S1 LV input front end and runs them.
import itertools, math, subprocess, sys, re, os, time
E96=[1.00,1.02,1.05,1.07,1.10,1.13,1.15,1.18,1.21,1.24,1.27,1.30,1.33,1.37,1.40,1.43,1.47,1.50,1.54,1.58,1.62,1.65,1.69,1.74,1.78,1.82,1.87,1.91,1.96,2.00,2.05,2.10,2.15,2.21,2.26,2.32,2.37,2.43,2.49,2.55,2.61,2.67,2.74,2.80,2.87,2.94,3.01,3.09,3.16,3.24,3.32,3.40,3.48,3.57,3.65,3.74,3.83,3.92,4.02,4.12,4.22,4.32,4.42,4.53,4.64,4.75,4.87,4.99,5.11,5.23,5.36,5.49,5.62,5.76,5.90,6.04,6.19,6.34,6.49,6.65,6.81,6.98,7.15,7.32,7.50,7.68,7.87,8.06,8.25,8.45,8.66,8.87,9.09,9.31,9.53,9.76]
def vals(lo,hi):
    return [round(m*10**d*1000)/1000 for d in range(0,8) for m in E96 if lo<=m*10**d<=hi]
def thr(Rt,Rm,Rb,vuv=0.5,vov=0.5,hy=0.025):
    tot=Rt+Rm+Rb
    return vuv*tot/(Rm+Rb), vov*tot/Rb, (vuv+hy)*tot/(Rm+Rb)
def pick():
    best=None
    for Rb in vals(15e3,40e3):
        for Rm in vals(30e3,150e3):
            for Rt in vals(800e3,1.9e6):
                uv,ov,_=thr(Rt,Rm,Rb)
                if not (1e6<=Rt+Rm+Rb<=2e6): continue
                e=abs(uv-8.0)/8.0+abs(ov-31.0)/31.0
                if best is None or e<best[0]: best=(e,Rt,Rm,Rb)
    return best[1:]
Rt,Rm,Rb=pick()
if __name__=="__main__" and len(sys.argv)>1 and sys.argv[1]=="thr":
    print(Rt,Rm,Rb,thr(Rt,Rm,Rb))
    for s in [(0.99,0.99,0.99),(1.01,1.01,1.01)]: pass
    # worst case: +-1% resistors and 492.5..507.5 mV
    res=[]
    for kt,km,kb in itertools.product([0.99,1.01],repeat=3):
        for v in (0.4925,0.5075):
            a=Rt*kt;b=Rm*km;c=Rb*kb
            tot=a+b+c
            res.append((v*tot/(b+c), v*tot/c, (v+0.025*0.97)*tot/(b+c), (v-0.025*1.0)*tot/c))
    print("UV fall min/max", min(r[0] for r in res), max(r[0] for r in res))
    print("OV rise min/max", min(r[1] for r in res), max(r[1] for r in res))
    print("UV rise (hyst 20-32mV) min/max approx", min((0.4925+0.020)*(Rt+Rm+Rb)/(Rm+Rb)*0.99 for _ in [0]), max((0.5075+0.032)*(Rt+Rm+Rb)/(Rm+Rb)*1.01 for _ in [0]))
    sys.exit()

LT=r"C:\Program Files\LTC\LTspiceXVII\XVIIx64.exe"
def fmt(x): return ("%g"%x)
def netlist(name, src, load, tstop, tmax, meas, extra="", sub="LTC4367", cg="10n", tvsbv=66.0, clbv=34.4, short=False, ri=0.001, cvin=None, riend='80.3m'):
    n=f"""* S1 LV input front end - {name}
{src}
Rri src0 src R=0.001+{ri}*(u(time-79.9m)-u(time-{riend}))
Rw src w1 20m
Lw w1 w2 300n
Rlw w1 w2 200
Rf w2 lvin 2m
D1a lvin tm1 TVS60
D1b 0 tm1 TVS60
Vsns lvin d1 0
M1 d1 g1 s BSC079N10NS
M2 vo g2 s BSC079N10NS
R5a g g1 10
R5b g g2 10
Rgate g cgn 5.1k
Cgate cgn 0 {cg}
XU1 0 ov uv vinp g vo flt shdn {sub}
R6 lvin vinp 1k
{('Cvin vinp 0 '+cvin) if cvin else ''}
D3a vinp tm3 TVS30
D3b 0 tm3 TVS30
R4 vinp shdn 510k
Rt lvin uv {fmt(Rt)}
Rm uv ov {fmt(Rm)}
Rb ov 0 {fmt(Rb)}
Rflt vo flt 100k
* breaker (behavioral): opens 1.5 ms after I>25.8 A, latched
Sbrk vo lvp clos 0 SWB
Bclos clos 0 V=1-V(lat)
Ct tm 0 1u
Rtm tm 0 1G
Bt 0 tm I=u(I(Vsns)-25.8)*0.6667m-(1-u(I(Vsns)-25.8))*0.6667m*u(V(tm))
Blat lat 0 V=max(u(V(tm)-1),u(V(lat)-0.5))
Cb1 lvp n1 4.7u
Rb1 n1 0 5m
Cb2 lvp n2 4.7u
Rb2 n2 0 5m
Cb3 lvp n3 4.7u
Rb3 n3 0 5m
Cbulk lvp n4 470u
Rbulk n4 0 20m
Rload lvp 0 {load}
{"Ssh lvp 0 shc 0 SWS" if short else ""}
{"Vshc shc 0 PWL(0 0 80m 0 80.001m 1)" if short else ""}
* probes
Bvds1 vds1 0 V=V(d1)-V(s)
Bvds2 vds2 0 V=V(vo)-V(s)
Bvgs1 vgs1 0 V=V(g1)-V(s)
Bvgs2 vgs2 0 V=V(g2)-V(s)
Bgv gv 0 V=V(g)-V(vo)
Bicap icap 0 V=I(Vsns)-I(Rload)
Bptvs ptvs 0 V=V(lvin)*I(D1a)
Bpr6 pr6 0 V=(V(lvin)-V(vinp))*I(R6)
Bpcl pcl 0 V=V(vinp)*I(D3a)
Bpfet pfet 0 V=(V(lvin)-V(vo))*I(Vsns)
Bpr6b pr6b 0 V=abs((V(lvin)-V(vinp))*I(R6))
.model TVS60 D(Bv={tvsbv} Ibv=1m Rs=2.4 Is=1n N=1)
.model TVS30 D(Bv={clbv} Ibv=1m Rs=0.9 Is=1n N=1)
.model SWB SW(Ron=1m Roff=1G Vt=0.5 Vh=-0.1)
.model SWS SW(Ron=10m Roff=1G Vt=0.5 Vh=-0.1)
.lib {sub}.sub
.lib standard.mos
.tran 0 {tstop} 0 {tmax}
.ic V(lat)=0 V(tm)=0
.options plotwinsize=0 numdgt=7 maxstep=0
{extra}
{meas}
.end
"""
    open(name+".net","w").write(n)

def run(name, timeout=60):
    log=name+".log"
    if os.path.exists(log): os.remove(log)
    p=subprocess.Popen([LT,"-Run","-b",os.path.abspath(name+".net")])
    t0=time.time()
    while p.poll() is None and time.time()-t0<timeout: time.sleep(0.5)
    if p.poll() is None: p.kill(); print(name,"TIMEOUT")
    return parse(log)
def parse(log):
    d={}
    try:
        raw=open(log,"rb").read()
        txt=raw.decode("utf-16",errors="ignore") if raw[:2] in (bytes([255,254]),bytes([254,255])) else raw.decode("latin-1")
    except: return d
    num=r"(-?[\d.]+(?:e[+-]?\d+)?)"
    for l in txt.splitlines():
        m=re.match(r"^(\w+):(.*)$",l)
        if not m: continue
        k,rest=m.group(1).lower(),m.group(2)
        if "failed" in rest: d[k]=None; continue
        mm=re.search(r"AT\s+"+num,rest,re.I) or re.search(r"=\s*"+num,rest)
        if mm: d[k]=float(mm.group(1))
    d["_err"]=[l for l in txt.splitlines() if re.search(r"error|singular|timestep too small",l,re.I)][:3]
    return d
