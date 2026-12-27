import struct, sys
def read(path, names, tmin=None, tmax=None, stride=1):
    raw=open(path,"rb").read()
    k=raw.find("Binary:\n".encode("utf-16-le"))
    if k>=0:
        hdr=raw[:k].decode("utf-16-le"); data=raw[k+len("Binary:\n")*2:]
    else:
        k=raw.find(b"Binary:\n"); hdr=raw[:k].decode("latin-1"); data=raw[k+8:]
    hdr=hdr.replace("\r","")
    nv=int(hdr.split("No. Variables:")[1].split("\n")[0])
    vl=hdr.split("Variables:\n")[1].split("Binary")[0].strip().split("\n")
    nm=[l.split()[1] for l in vl]
    flags=hdr.split("Flags:")[1].split("\n")[0]
    # LTspice: time double, others float32 unless 'double'
    dbl="double" in flags
    rec=8*nv if dbl else 8+4*(nv-1)
    n=len(data)//rec
    idx=[nm.index(x) for x in names]
    out=[]
    for i in range(0,n,stride):
        b=data[i*rec:(i+1)*rec]
        if dbl: v=struct.unpack("<%dd"%nv,b)
        else: v=(struct.unpack("<d",b[:8])[0],)+struct.unpack("<%df"%(nv-1),b[8:])
        t=abs(v[0])
        if tmin is not None and t<tmin: continue
        if tmax is not None and t>tmax: break
        out.append([t]+[v[j] for j in idx])
    return out
