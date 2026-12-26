// Firmware na PC s náhradami Arduina (stub/) a virtuálním časem.
// Data jsou vymyšlená: zprávy skládá linka(), nejde o záznam z domu.
#include "Arduino.h"
#include "vse.h"
#include <cmath>
uint64_t VT=0; int LV=1; void(*ISR)()=0; bool IE=true,PEND=false; Ser Serial; Es ESP; EEP EEPROM; uint8_t EE[4096]; Wi WiFi; MD MDNS; std::function<void()> KLIENT;
bool Kl::KLIENT_ZIJE=true,Kl::Z_AP=false; static uint64_t ZDRZENI=2000;
#include "../../firmware/car_wemos/car_wemos.ino"
void ESP8266WebServer::sendContent(const String&s){out+=s.s; posun(ZDRZENI);}
struct H{uint64_t t;int l;}; std::vector<H> R; size_t ri=0;
void posun(uint64_t us){uint64_t k=VT+us;while(ri<R.size()&&R[ri].t<=k){VT=R[ri].t;LV=R[ri].l;ri++;if(ISR){if(IE)ISR();else PEND=true;}}VT=k;}
static void smycka(uint64_t us){uint64_t k=VT+us;while(VT<k)loop();}
static void linka(uint64_t od,int cyklu,std::vector<uint8_t> z={0,0,0,0xF4,1,0x58,0x0A},uint8_t zmenaB3=0){
  static const uint8_t Z[4][3]={{0x6F,0x64,0x78},{0x28,0x6E,0x79},{0x6F,1,0x7B},{0x28,0,0x7A}}; int u=1;
  auto e=[&](uint64_t t,int l){if(l!=u){u=l;R.push_back({t,l});}};
  for(int c=0;c<cyklu;c++){uint64_t t=od+c*1567000ull; memcpy(z.data(),Z[c%4],3); z[2]^=zmenaB3;
    for(int i=0;i<56;i++){int v=z[i/8]>>(7-i%8)&1,p[4]={0,v,!v,1};for(int k=0;k<4;k++)e(t+(i*4+k)*6144ull,p[k]);}}}
static int chyb=0; static std::string stavJ(){return web.get("/api/state");}
static bool ma(const std::string&s,const char*x){return s.find(x)!=std::string::npos;}
#define TVRDIM(co) do{if(!(co)){chyb++;printf("CHYBA radek %d: %s\n   %s\n",__LINE__,#co,stavJ().c_str());}}while(0)
int main(int,char**v){ std::string m=v[1];
  Nastaveni n{}; n.znacka=ZNACKA; strcpy(n.ssid,"x"); nast=n; n.soucet=soucet(); if(m=="poskozene")n.heslo[3]^=1; memcpy(EE,&n,sizeof n);
  if(m=="bezna"){linka(1000000,20);setup();TVRDIM(ma(stavJ(),"\"linka_ok\":false,\"stari_ms\":null,\"zprava\":null,\"stav_kotle\":null"));smycka(31000000);auto j=stavJ();
    for(auto x:{"\"linka_ok\":true","\"stav_kotle\":\"topeni\"","\"setpoint_c\":22.0","\"mistnost_c\":20.0","\"topna_voda_raw\":600","\"car_zada_topeni\":true","\"klid_s\":null","\"pozadavek_raw\":40","\"tuv_raw\":111","\"tuv_nastaveno_c\":50","\"zprava\":\"6F 01 7B F4 01 58 0A\""})TVRDIM(ma(j,x)); puts(j.c_str());
    smycka(30000000);j=stavJ();TVRDIM(ma(j,"\"linka_ok\":false"));TVRDIM(ma(j,"\"stav_kotle\":null"));TVRDIM(ma(j,"\"topna_voda_raw\":null"));TVRDIM(ma(j,"\"setpoint_c\":null"));TVRDIM(ma(j,"\"zprava\":null"));TVRDIM(!ma(j,"\"stari_ms\":null"));}
  if(m=="preteceni"){linka(1000000,20);setup();smycka(90000000);uint64_t t0=(uint64_t)posledni*1000;
    for(double s:{0.5,4.0,15.0}){VT=t0+(1ull<<32)*1000+(uint64_t)(s*1e6);auto j=stavJ();TVRDIM(ma(j,"\"linka_ok\":false"));TVRDIM(ma(j,"\"stav_kotle\":null"));TVRDIM(ma(j,"\"klid_s\":null"));}}
  if(m=="zdrzeni"){linka(1000000,20);setup();smycka(30000000);uint64_t k=R.back().t;posun(k+13000000-VT);loop();TVRDIM(ma(stavJ(),"\"linka_ok\":false"));TVRDIM(millis()-posledni>=13000);}
  if(m=="klid"){linka(1000000,60,{0,0,0,0xF4,1,0x90,0x01});setup();smycka(80000000);TVRDIM(ma(stavJ(),"\"stav_kotle\":\"klid\""));TVRDIM(ma(stavJ(),"\"klid_s\":7"));smycka(30000000);TVRDIM(ma(stavJ(),"\"klid_s\":null"));}
  if(m=="historie"){linka(1000000,1300);setup();smycka(2040000000ull);auto h=web.get("/api/historie");TVRDIM(std::count(h.begin(),h.end(),'\n')==1201);
    ZDRZENI=5000000;uint64_t z=VT;web.get("/api/historie");TVRDIM(VT-z<=5100000);TVRDIM(!Kl::KLIENT_ZIJE);}
  if(m=="wifi"){WiFi.spojen=false;setup();smycka(290000000);TVRDIM(!WiFi.apsta);smycka(20000000);TVRDIM(WiFi.apsta);int b=WiFi.beginu;smycka(70000000);TVRDIM(WiFi.beginu==b+1);
    WiFi.stanic=1;b=WiFi.beginu;smycka(200000000);TVRDIM(WiFi.beginu==b);Kl::Z_AP=true;TVRDIM(ma(web.get("/"),"/nastav"));Kl::Z_AP=false;TVRDIM(!ma(web.get("/"),"/nastav"));web.get("/nastav");TVRDIM(web.kod==403);
    WiFi.stanic=0;WiFi.spojen=true;smycka(1000000);TVRDIM(!WiFi.apsta);Kl::Z_AP=true;web.get("/nastav");TVRDIM(web.kod==403);}
  if(m=="rezim"){ // druhý režim: bajt 3 je 0x74 místo 0x78, zbytek zprávy stejný
    linka(1000000,20,{0,0,0,0xF4,1,0x58,0x0A},0x0C);setup();smycka(31000000);auto j=stavJ();
    for(auto x:{"\"setpoint_c\":22.0","\"mistnost_c\":20.0","\"car_zada_topeni\":true","\"pozadavek_raw\":40","\"tuv_raw\":111","\"rezim\":\"slunicko\"","\"rezim_raw\":1"})TVRDIM(ma(j,x));
    R.clear();ri=0;linka(VT+1000000,20);smycka(31000000);TVRDIM(ma(stavJ(),"\"rezim\":\"mesicek\",\"rezim_raw\":2"));}
  if(m=="neznamy_rezim"){ // 0x7C: oba bity, takovou zprávu jsme neviděli, význam bajtů 1 a 2 nehádat
    linka(1000000,20,{0,0,0,0xF4,1,0x58,0x0A},0x04);setup();smycka(31000000);auto j=stavJ();
    for(auto x:{"\"setpoint_c\":null","\"car_zada_topeni\":null","\"rezim\":null","\"rezim_raw\":3","\"stav_kotle\":\"topeni\"","\"topna_voda_raw\":600"})TVRDIM(ma(j,x));}
  if(m=="tepla_voda"){ // kalibrační body z PROTOCOL.md: číslo na lince, °C na displeji CAR
    static const int K[][2]={{87,35},{104,45},{105,45},{111,50},{119,55},{127,60}}; setup(); smycka(1000000);
    for(auto&k:K){tuv.set(k[0],millis());auto j=stavJ();auto i=j.find("\"tuv_nastaveno_c\":");TVRDIM(i!=std::string::npos&&abs(atoi(j.c_str()+i+18)-k[1])<=1);}
    for(int k:{0,60,140,255}){tuv.set(k,millis());TVRDIM(ma(stavJ(),"\"tuv_nastaveno_c\":null"));}
    tuv.je=false;TVRDIM(ma(stavJ(),"\"tuv_nastaveno_c\":null"));}
  if(m=="historie_49dni"){ // čas v CSV musí sedět s uptime_s i po přetečení millis()
    VT=((1ull<<32)-20000)*1000;linka(VT+1000000,30);setup();smycka(48000000);auto h=web.get("/api/historie");auto i=h.rfind("\n",h.size()-2);
    double t=atof(h.c_str()+h.find(",",i)+1);TVRDIM(fabs(t-VT/1e6)<5);}
  if(m=="prechod_rezimu"){ // po přepnutí do neznámého režimu nesmí zůstat hodnoty ze starého
    linka(1000000,10);setup();smycka(17500000);TVRDIM(ma(stavJ(),"\"setpoint_c\":22.0"));linka(VT+300000,3,{0,0,0,0xF4,1,0x58,0x0A},0x04);smycka(5500000);
    TVRDIM(ma(stavJ(),"\"rezim_raw\":3"));TVRDIM(ma(stavJ(),"\"setpoint_c\":null"));TVRDIM(ma(stavJ(),"\"tuv_raw\":null"));}
  if(m=="teploty"){ // umělé body podle převodů v PROTOCOL.md: číslo na lince, desetiny °C
    static const int W[][2]={{250,200},{300,250},{400,350},{500,450},{501,451},{600,550},{700,650},{789,739},{50,0},{30,-20}}; char t[60]; setup(); smycka(1000000);
    auto c=[&](const char*jm,int d){snprintf(t,60,"\"%s\":%s%d.%d,",jm,d<0?"-":"",abs(d)/10,abs(d)%10);return ma(stavJ(),t);};
    for(auto&k:W){voda.set(k[0],millis());TVRDIM(c("topna_voda_c",k[1]));}
    static const int O[][3]={{1,244,100},{1,245,101},{1,144,0},{1,143,-1},{0,200,-200}};
    for(auto&k:O){b5.set(k[0],millis());b4.set(k[1],millis());TVRDIM(c("venku_c",k[2]));}
    for(int k:{4,255,3}){b5.set(k,millis());b4.set(255,millis());TVRDIM(ma(stavJ(),"\"venku_c\":null"));}
    b5.set(1,millis());b4.je=false;TVRDIM(ma(stavJ(),"\"venku_c\":null"));voda.je=false;TVRDIM(ma(stavJ(),"\"topna_voda_c\":null"));}
  if(m=="poskozene"){setup();TVRDIM(WiFi.ap);TVRDIM(nastavovani);}
  printf("%s: %s\n",m.c_str(),chyb?"CHYBA":"ok");return chyb;}
