"""Přehled hodnot ze záznamů: python car_prehled.py zaznam.csv [další.csv]"""
import sys; from car_cykly import *
for f in sys.argv[1:]:
    c,N=cycles(f); ok=[(t,b) for t,b in c if None not in b]
    print("\n==",f[-19:],len(c),"cyklů, celých",len(ok))
    V=[(t,(b[6]&3)<<8|b[5],b[6]>>2,b) for t,b in ok]
    d=[abs(y[1]-x[1]) for x,y in zip(V,V[1:]) if y[0]-x[0]<1.7]
    d2=[abs(y[3][5]-x[3][5]) for x,y in zip(V,V[1:]) if y[0]-x[0]<1.7]
    print("největší skok V",max(d),"| samotný b6",max(d2),"| bity b7:",sorted({x[2] for x in V}),"b5",{b[4] for t,b in ok})
    req=None;events=sorted([(t,"P",n) for t,n in N])
    last=-99;S=None
    for t,v,s,b in V:
        while events and events[0][0]<=t: print("   *** %.0f %s"%(events[0][0],events.pop(0)[2]))
        k=b[2]&3
        if k==1: req,sp=b[0],b[1]/5
        if s!=S or t-last>=15:
            print("%6.0f V=%4d stav=%s b4=%d T=%d pozad=%s"%(t,v,format(s,"06b"),b[3],b[2]>>4&1,req)); last=t;S=s
