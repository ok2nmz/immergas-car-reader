#include <cstdio>
#include "car_dekoder.h"
// cyklus 6F 64 78 F4 01 58 0A; do posledniho bitu (L 12288 us) vlozen jeden kladny puls w us doprostred
bool jeden(int w,int bit,Cyklus&c){uint8_t B[7]={0x6F,0x64,0x78,0xF4,1,0x58,0x0A};Dekoder d;d.zacni(0,1);uint32_t t=300000;bool u=true,h=false;
 auto e=[&](uint32_t t,bool l){ if(l!=u){u=l;h|=d.hrana(t,l,c);} };
 for(int i=0;i<56;i++){bool v=B[i/8]>>(7-i%8)&1;int p[4]={0,v,!v,1};if(i==bit&&!v){e(t,0);e(t+6144-w/2,1);e(t+6144+w/2,0);e(t+12288,1);}else for(int k=0;k<4;k++)e(t+k*6144,p[k]);t+=4*6144;}
 return h|d.cas(t+150000,c);}
int main(){Cyklus c;for(int w=500;w<=8000;w+=250){if(jeden(w,55,c)){printf("puls %d us:",w);for(auto x:c.b)printf(" %02X",x);printf(" voda=%u stav=%u\n",c.voda(),c.stav());}else printf("puls %d us: odmitnut\n",w);}
 int f=0;for(int b=0;b<55;b++)for(int w=1000;w<=9000;w+=100)if(jeden(w,b,c)&&!(c.b[0]==0x6F&&c.b[1]==0x64&&c.b[2]==0x78&&c.b[3]==0xF4&&c.b[4]==1&&c.b[5]==0x58&&c.b[6]==0x0A))f++;printf("ostatni bity falesne: %d\n",f);}
