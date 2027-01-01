"""Decoder for recordings from car_monitor.py. Reads channel CH2 = CAR receiver output (point 2), bytes per PROTOCOL.md."""
import sys
def load(p):
    H=[[],[]];N=[];end=0
    for l in open(p,encoding="utf-8-sig"):
        x=l.rstrip("\n").split(",",3 if l[0]=="H" else 2)
        if x[0]=="H": H[int(x[2])].append((int(x[1]),int(x[3])))
        elif x[0]=="P": N.append((int(x[1])/1e6,x[2]))
    return H,N
def cycles(p,EL=6144.0):
    """CH2: idle 1, active element = 0. Cycle starts after >=100 ms idle. Bit: start(0) + 0011 -> 0, 0101 -> 1"""
    H,N=load(p); h=H[1]; out=[]; i=0
    st=[k for k in range(1,len(h)) if h[k][1]==0 and h[k][0]-h[k-1][0]>100000]
    for a,b in zip(st,st[1:]+[len(h)]):
        t0=h[a][0]; s=""
        for k in range(a,b):
            e=h[k+1][0] if k+1<b else t0+224*EL
            n=max(1,round((e-h[k][0])/EL)); s+=str(h[k][1])*n
        s=(s+"1"*4)[:224]
        bits=[{"0011":0,"0101":1}.get(s[j:j+4]) for j in range(0,224,4)]
        by=[None if None in bits[j:j+8] or len(bits[j:j+8])<8 else int("".join(map(str,bits[j:j+8])),2) for j in range(0,56,8)]
        out.append((t0/1e6,by))
    return out,N
