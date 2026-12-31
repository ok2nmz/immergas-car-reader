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
#ifdef SIM_SPANEK
uint32_t SPANKU=0,PROBUZENI=600;int TLAC=0,TLACU=0,VYKON=-1;bool TLAC_OK=false,ADRESA=false;bool cekaNaAdresu(){return ADRESA;}void pripravTlacitka(){TLAC_OK=true;}void vykonRadia(bool p){VYKON=p;}void tlacitko(int s){if(s&&s!=TLAC)TLACU+=s>0?1:100;TLAC=s;}
void spiDoHrany(uint32_t us,bool uroven){SPANKU++;if(!WiFi.vyple||PROBUZENI>5000)abort();auto s=ISR;ISR=nullptr;uint64_t k=VT+us;if(LV!=(int)uroven)k=VT;else for(size_t i=ri;i<R.size()&&R[i].t<=k;i++)if(R[i].l!=(int)uroven){k=R[i].t;break;}
  posun(k-VT+PROBUZENI/2+rand()%(PROBUZENI/2+1));ISR=s;PEND=false;}
#endif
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
  if(m=="bezna"){linka(1000000,20);setup();TVRDIM(WiFi.spanek==WIFI_MODEM_SLEEP&&ODPOCINEK>=10);  // jinak rádio nespí a čtečka hřeje
    WiFi.spanek=0;loop();TVRDIM(WiFi.spanek==WIFI_MODEM_SLEEP);  // po nepovedeném /update
    TVRDIM(ma(stavJ(),"\"linka_ok\":false,\"stari_ms\":null,\"zprava\":null,\"stav_kotle\":null"));smycka(31000000);auto j=stavJ();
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
    strcpy(nast.klic,"heslo1234");Kl::Z_AP=true;web.kod=0;web.get("/nastav");TVRDIM(web.kod==401);web.smi=true;web.get("/nastav");TVRDIM(web.kod==400);Kl::Z_AP=false; // nouzová síť má veřejné heslo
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
  if(m=="radio"){ // rádio se vypne jen na žádost, linka se čte dál a spánek se sám neprodlouží
    WiFi.ZIVA=true;linka(1000000,900);setup();smycka(60000000);auto usni=[&](const char*s){web.a["usni"]=s;auto j=stavJ();web.a.clear();return j;};
    TVRDIM(ma(usni("55"),"\"usni_s\":0"));smycka(5000000);TVRDIM(!WiFi.vypnuti); // první 2 minuty zůstane dostupná
    smycka(60000000);stavJ();TVRDIM(ma(usni("55"),"\"usni_s\":0"));smycka(11000000); // čte i někdo bez usni
    for(auto x:{"0","-5","abc",""})TVRDIM(ma(usni(x),"\"usni_s\":0"));
    TVRDIM(ma(usni("3"),"\"usni_s\":10")&&ma(usni("999"),"\"usni_s\":120"));
    TVRDIM(ma(usni("55"),"\"usni_s\":55"));uint32_t n=dek.cyklu,e=dek.chyb;int b=WiFi.beginu;smycka(800000);TVRDIM(!WiFi.vyple); // odpověď ještě odchází
    smycka(700000);TVRDIM(WiFi.vyple&&WiFi.vypnuti==1);smycka(50000000);TVRDIM(WiFi.vyple&&WiFi.beginu==b);
    TVRDIM(dek.cyklu-n>=31&&dek.chyb==e&&ztrat==0);WiFi.ZIVA=false;smycka(6000000);TVRDIM(!WiFi.vyple&&WiFi.rychle&&WiFi.beginu==b+1);
    smycka(9000000);TVRDIM(!WiFi.rychle&&WiFi.beginu==b+2);WiFi.ZIVA=true;WiFi.begin("","");smycka(200000000);TVRDIM(!WiFi.vyple&&WiFi.vypnuti==1&&!WiFi.apsta);
    TVRDIM(ma(usni("20"),"\"usni_s\":20"));web.get("/");smycka(3000000);TVRDIM(!WiFi.vyple&&WiFi.vypnuti==1); // otevřená stránka spánek zruší
    TVRDIM(ma(usni("20"),"\"usni_s\":0"));smycka(125000000);TVRDIM(ma(usni("20"),"\"usni_s\":20"));smycka(1500000);TVRDIM(WiFi.vyple);
    WiFi.ZIVA=false;smycka(290000000);TVRDIM(!WiFi.apsta);smycka(40000000);TVRDIM(WiFi.apsta);TVRDIM(ma(usni("20"),"\"usni_s\":0"));}
#ifdef SIM_SPANEK
  if(m=="vykon"){ // krátký výpadek výkon nezvedne, delší ho po 15 s střídá
    WiFi.ZIVA=true;linka(1000000,300);setup();TVRDIM(VYKON==0);smycka(100000000);TVRDIM(VYKON==0&&!plnyVykon);WiFi.ZIVA=false;WiFi.spojen=false;smycka(14000000);TVRDIM(VYKON==0);WiFi.spojen=true;smycka(60000000);TVRDIM(VYKON==0);
    WiFi.spojen=false;smycka(16000000);TVRDIM(VYKON==1);smycka(15100000);TVRDIM(VYKON==0);smycka(15100000);TVRDIM(VYKON==1);WiFi.spojen=true;smycka(60000000);TVRDIM(VYKON==1&&ma(stavJ(),"\"plny_vykon\":true"));}
  if(m=="slabe"){ // 31. 12.: důvod 34 a knihovna to znovu nezkusila. Slabý signál sám výkon nezvedá: na zdi se s ním deska ztratila
    WiFi.ZIVA=true;WiFi.sila=-80;linka(1000000,300);setup();smycka(70000000);TVRDIM(VYKON==0);
    WiFi.ZIVA=false;WiFi.spojen=false;int b=WiFi.beginu;smycka(1000000);TVRDIM(WiFi.beginu==b+1);smycka(46000000);TVRDIM(WiFi.beginu==b+4&&VYKON==1); // každých 15 s nový pokus jiným výkonem
    WiFi.spojen=true;smycka(60000000);TVRDIM(VYKON==1);TVRDIM(ma(stavJ(),"\"wifi_vypadku\":1,\"wifi_nejdele_s\":47,")&&ma(stavJ(),"\"start\":0"));}
  if(m=="dhcp"){ // přidružená deska čeká na adresu 17 s: pokus se nesmí po 15 s utnout
    WiFi.ZIVA=true;linka(1000000,100);setup();smycka(1000000);WiFi.ZIVA=false;WiFi.spojen=false;ADRESA=true;int o=WiFi.odp;smycka(39000000);TVRDIM(WiFi.odp==o);smycka(2000000);TVRDIM(WiFi.odp==o+1);}
  if(m=="setpoint"){ // termostat drží 22,0; zpětná vazba proti jeho modelu je v tlacitka.cpp
    WiFi.ZIVA=true;strcpy(nast.klic,"heslo1234");nast.soucet=soucet();memcpy(EE,&nast,sizeof nast);linka(1000000,900);setup();TVRDIM(TLAC_OK);smycka(130000000);
    auto post=[&](const char*k,const char*v){web.a[k]=v;web.get("/api/setpoint");web.a.clear();return web.kod;};
    TVRDIM(ma(stavJ(),"\"rizeni\":\"klid\""));TVRDIM(post("c","20")==401);web.smi=true;TVRDIM(post("c","20")==403);web.xcar="1";
    for(auto x:{"","abc","20x","11.8","23.2","-20","nan","inf","1e9","20,4"})TVRDIM(post("c",x)==400);smycka(20000000);TVRDIM(!TLACU&&rizeni.stav==Nastavovac::KLID);
    TVRDIM(post("c","22")==202);smycka(17000000);TVRDIM(ma(stavJ(),"\"rizeni\":\"hotovo\"")&&!TLACU);
    TVRDIM(post("c","20.4")==202);web.a["usni"]="55";TVRDIM(ma(stavJ(),"\"usni_s\":0"));web.a.clear();for(int i=0;i<180&&!TLAC;i++)smycka(100000);TVRDIM(TLAC==-1&&TLACU==100);smycka(300000);TVRDIM(!TLAC); // stisk mínus a hned puštěný
    smycka(120000000);auto j=stavJ();TVRDIM(ma(j,"\"rizeni\":\"chyba\"")&&ma(j,"nereaguje")&&ma(j,"\"cil_c\":20.4"));TVRDIM(TLACU==1400&&!TLAC);
    int t=TLACU;TVRDIM(post("c","22.8")==202);for(int i=0;i<180&&!TLAC;i++)smycka(100000);TVRDIM(TLAC==1);TVRDIM(post("stop","1")==202);smycka(100000);TVRDIM(!TLAC&&ma(stavJ(),"zruseno"));smycka(30000000);TVRDIM(TLACU==t+1);
    memset(nast.klic,0,33);TVRDIM(post("c","20")==403&&ma(stavJ(),"\"rizeni\":null"));R.resize(ri);strcpy(nast.klic,"heslo1234");smycka(30000000);TVRDIM(post("c","20")==202);smycka(1000000);TVRDIM(ma(stavJ(),"nehlasi")&&TLACU==t+1);
    TVRDIM(dek.chyb<=1&&jsonN<sizeof json);} // linka uříznutá uprostřed zprávy = jedna chyba
  if(m=="spanek"){ // ESP32-C3: s vypnutým rádiem spí celý čip a nesmí přijít o jedinou zprávu
    WiFi.ZIVA=true;linka(1000000,4000);setup();smycka(125000000);auto usni=[&](const char*s){web.a["usni"]=s;auto j=stavJ();web.a.clear();return j;};TVRDIM(!SPANKU);
    for(uint32_t p:{200,600,1500}){PROBUZENI=p;uint32_t n=dek.cyklu,e=dek.chyb;uint64_t t=VT;int v=WiFi.vypnuti;for(int i=0;i<10;i++){usni("55");smycka(60000000);}
      TVRDIM(WiFi.vypnuti==v+10&&dek.chyb==e&&ztrat==0&&dek.zakmitu==0);TVRDIM(fabs((dek.cyklu-n)-(VT-t)/1567000.0)<=2);TVRDIM(spalo100>=(p<1000?85:70)&&spalo100<=100);}
    usni("55");smycka(3000000);auto h=web.get("/api/historie");TVRDIM(std::count(h.begin(),h.end(),'\n')==1201);TVRDIM(ma(h,",6F,64,78,F4,01,58,0A,"));
    R.resize(ri);SPANKU=0;smycka(20000000);TVRDIM(SPANKU>300&&SPANKU<450);TVRDIM(WiFi.vyple);smycka(60000000);TVRDIM(!WiFi.vyple);} // mrtvá linka: budí čas
#endif
  if(m=="radio2"){ // okrajové průběhy
    WiFi.ZIVA=true;linka(1000000,3000);setup();smycka(125000000);auto usni=[&](const char*s){web.a["usni"]=s;auto j=stavJ();web.a.clear();return j;};
    usni("10");smycka(2000000);TVRDIM(WiFi.vyple);TVRDIM(ma(usni("120"),"\"usni_s\":0"));smycka(10000000);TVRDIM(!WiFi.vyple&&WiFi.rychle); // dotaz z fronty spánek neprodlouží
    int b=WiFi.beginu;WiFi.spojen=false;smycka(100000);TVRDIM(WiFi.beginu==b+1&&!WiFi.rychle); // vysílač zmizel: hned hledat jakýkoli
    web.get("/update");TVRDIM(ma(usni("20"),"\"usni_s\":0"));smycka(125000000); // i přímo otevřené /update drží čtečku vzhůru
    usni("20");web.get("/update");smycka(3000000);TVRDIM(!WiFi.vyple);smycka(125000000);
    usni("20");smycka(700000);web.get("/api/historie");smycka(700000);TVRDIM(!WiFi.vyple);smycka(700000);TVRDIM(WiFi.vyple);smycka(25000000);
    int pomalu=0,v=WiFi.vypnuti;for(int i=0;i<40;i++){usni("10");smycka(13000000);if(!WiFi.rychle)pomalu++;}TVRDIM(WiFi.vypnuti==v+40&&pomalu==2); // občas hledat lepší vysílač
    TVRDIM(!ESP.restartu&&ztrat==0&&dek.chyb==0);WiFi.ZIVA=false;WiFi.spojen=false;smycka(1790000000);TVRDIM(!ESP.restartu);WiFi.stanic=1;smycka(60000000);TVRDIM(!ESP.restartu);WiFi.stanic=0;smycka(1000000);TVRDIM(ESP.restartu);}
  if(m=="faze"){ // po zapnutí CAR může jít teplá voda s druhy 1 a 2
    static const uint8_t Z[4][3]={{0x28,0x64,0x78},{0x6F,0x6E,0x79},{0x28,1,0x7B},{0x6F,0,0x7A}};setup();
    for(auto&z:Z){Cyklus c;uint8_t b[7]={z[0],z[1],z[2],0,0,0x33,0x01};memcpy(c.b,b,7);c.t=micros();prijmi(c);auto j=stavJ();TVRDIM(!ma(j,"\"pozadavek_raw\":111")&&!ma(j,"\"tuv_raw\":40"));}
    auto j=stavJ();for(auto x:{"\"pozadavek_raw\":40","\"tuv_raw\":111","\"tuv_nastaveno_c\":50","\"mistnost_c\":20.0","\"setpoint_c\":22.0","\"venku_c\":null"})TVRDIM(ma(j,x));}
  if(m=="historie_od"){linka(1000000,30);setup();smycka(48000000);auto h=web.get("/api/historie");TVRDIM(std::count(h.begin(),h.end(),'\n')==31);
    auto radek=[&](int k){size_t i=0;while(k--)i=h.find('\n',i)+1;return h.substr(i,h.find('\n',i)-i);};auto r=radek(20);auto q=r.substr(r.find(',')+1);web.a["od"]=q.substr(0,q.find(','));
    auto g=web.get("/api/historie");TVRDIM(std::count(g.begin(),g.end(),'\n')==11);TVRDIM(!ma(g,r.c_str())&&ma(g,radek(21).c_str()));web.a["od"]="99999";g=web.get("/api/historie");TVRDIM(std::count(g.begin(),g.end(),'\n')==1);}
  if(m=="poskozene"){setup();TVRDIM(WiFi.ap);TVRDIM(nastavovani);}
  printf("%s: %s\n",m.c_str(),chyb?"CHYBA":"ok");return chyb;}
