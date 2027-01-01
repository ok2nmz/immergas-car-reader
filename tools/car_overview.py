"""Overview of values from recordings: python car_overview.py recording.csv [more.csv]"""
import sys; from car_cycles import *
for f in sys.argv[1:]:
    c,N=cycles(f); ok=[(t,b) for t,b in c if None not in b]
    print("\n==",f[-19:],f"{len(c)} cycles, {len(ok)} complete")
    W=[(t,(b[6]&3)<<8|b[5],b[6]>>2,b) for t,b in ok]
    d=[abs(y[1]-x[1]) for x,y in zip(W,W[1:]) if y[0]-x[0]<1.7]
    d2=[abs(y[3][5]-x[3][5]) for x,y in zip(W,W[1:]) if y[0]-x[0]<1.7]
    print("max jump W",max(d),"| b6 alone",max(d2),"| b7 bits:",sorted({x[2] for x in W}),"b5",{b[4] for t,b in ok})
    req=None;events=sorted([(t,"P",n) for t,n in N])
    last=-99;S=None
    for t,w,s,b in W:
        while events and events[0][0]<=t: print("   *** %.0f %s"%(events[0][0],events.pop(0)[2]))
        k=b[2]&3
        if k==1: req,sp=b[0],b[1]/5
        if s!=S or t-last>=15:
            print("%6.0f W=%4d state=%s b4=%d T=%d req=%s"%(t,w,format(s,"06b"),b[3],b[2]>>4&1,req)); last=t;S=s
