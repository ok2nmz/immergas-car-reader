// Firmware running on PC with Arduino stubs (stub/) and virtual time.
// Data is synthetic: messages are built by bus(), not a recording from a house.
#include "Arduino.h"
#include "all.h"
#include <cmath>
uint64_t VT=0; int LV=1; void(*ISR)()=0; bool IE=true,PEND=false; Ser Serial; Es ESP; EEP EEPROM; uint8_t EE[4096]; Wi WiFi; MD MDNS; std::function<void()> CLIENT_CB;
bool Client::CLIENT_ALIVE=true,Client::FROM_AP=false; static uint64_t SEND_DELAY=2000;
#include "../../firmware/car_reader/car_reader.ino"
void ESP8266WebServer::sendContent(const String&s){out+=s.s; advance(SEND_DELAY);}
struct Edge{uint64_t t;int l;}; std::vector<Edge> R; size_t ri=0;
void advance(uint64_t us){uint64_t k=VT+us;while(ri<R.size()&&R[ri].t<=k){VT=R[ri].t;LV=R[ri].l;ri++;if(ISR){if(IE)ISR();else PEND=true;}}VT=k;}
static void runLoop(uint64_t us){uint64_t k=VT+us;while(VT<k)loop();}
#ifdef SIM_SLEEP
uint32_t SLEEPS=0,WAKE_US=600;int BTN_DIR=0,BTN_PRESSES=0,TX_POWER=-1;bool BTN_INIT=false,WAIT_IP=false;bool waitingForIp(){return WAIT_IP;}void initButtons(){BTN_INIT=true;}void setRadioPower(bool p){TX_POWER=p;}void setButton(int s){if(s&&s!=BTN_DIR)BTN_PRESSES+=s>0?1:100;BTN_DIR=s;}
void sleepUntilEdge(uint32_t us,bool level){SLEEPS++;if(!WiFi.off||WAKE_US>5000)abort();auto s=ISR;ISR=nullptr;uint64_t k=VT+us;if(LV!=(int)level)k=VT;else for(size_t i=ri;i<R.size()&&R[i].t<=k;i++)if(R[i].l!=(int)level){k=R[i].t;break;}
  advance(k-VT+WAKE_US/2+rand()%(WAKE_US/2+1));ISR=s;PEND=false;}
#endif
static void bus(uint64_t start,int cycles,std::vector<uint8_t> z={0,0,0,0xF4,1,0x58,0x0A},uint8_t xorB3=0){
  static const uint8_t Z[4][3]={{0x6F,0x64,0x78},{0x28,0x6E,0x79},{0x6F,1,0x7B},{0x28,0,0x7A}}; int u=1;
  auto e=[&](uint64_t t,int l){if(l!=u){u=l;R.push_back({t,l});}};
  for(int c=0;c<cycles;c++){uint64_t t=start+c*1567000ull; memcpy(z.data(),Z[c%4],3); z[2]^=xorB3;
    for(int i=0;i<56;i++){int v=z[i/8]>>(7-i%8)&1,p[4]={0,v,!v,1};for(int k=0;k<4;k++)e(t+(i*4+k)*6144ull,p[k]);}}}
static int fails=0; static std::string stateJ(){return web.get("/api/state");}
static bool has(const std::string&s,const char*x){return s.find(x)!=std::string::npos;}
#define CHECK(cond) do{if(!(cond)){fails++;printf("FAIL line %d: %s\n   %s\n",__LINE__,#cond,stateJ().c_str());}}while(0)
int main(int,char**v){ std::string m=v[1];
  Settings n{}; n.magic=MAGIC; strcpy(n.ssid,"x"); cfg=n; n.checksum=computeChecksum(); if(m=="corrupt")n.password[3]^=1; memcpy(EE,&n,sizeof n);
  if(m=="normal"){bus(1000000,20);setup();CHECK(WiFi.sleepMode==WIFI_MODEM_SLEEP&&LOOP_DELAY_MS>=10);  // otherwise radio does not sleep and reader runs hot
    WiFi.sleepMode=0;loop();CHECK(WiFi.sleepMode==WIFI_MODEM_SLEEP);  // after a failed /update
    CHECK(has(stateJ(),"\"link_ok\":false,\"age_ms\":null,\"message\":null,\"boiler_state\":null"));runLoop(31000000);auto j=stateJ();
    for(auto x:{"\"link_ok\":true","\"boiler_state\":\"heating\"","\"setpoint_c\":22.0","\"room_c\":20.0","\"heating_water_raw\":600","\"car_heat_request\":true","\"idle_s\":null","\"request_raw\":40","\"dhw_raw\":111","\"dhw_setpoint_c\":50","\"message\":\"6F 01 7B F4 01 58 0A\""})CHECK(has(j,x)); puts(j.c_str());
    runLoop(30000000);j=stateJ();CHECK(has(j,"\"link_ok\":false"));CHECK(has(j,"\"boiler_state\":null"));CHECK(has(j,"\"heating_water_raw\":null"));CHECK(has(j,"\"setpoint_c\":null"));CHECK(has(j,"\"message\":null"));CHECK(!has(j,"\"age_ms\":null"));}
  if(m=="overflow"){bus(1000000,20);setup();runLoop(90000000);uint64_t t0=(uint64_t)lastCycleMs*1000;
    for(double s:{0.5,4.0,15.0}){VT=t0+(1ull<<32)*1000+(uint64_t)(s*1e6);auto j=stateJ();CHECK(has(j,"\"link_ok\":false"));CHECK(has(j,"\"boiler_state\":null"));CHECK(has(j,"\"idle_s\":null"));}}
  if(m=="delay"){bus(1000000,20);setup();runLoop(30000000);uint64_t k=R.back().t;advance(k+13000000-VT);loop();CHECK(has(stateJ(),"\"link_ok\":false"));CHECK(millis()-lastCycleMs>=13000);}
  if(m=="idle"){bus(1000000,60,{0,0,0,0xF4,1,0x90,0x01});setup();runLoop(80000000);CHECK(has(stateJ(),"\"boiler_state\":\"idle\""));CHECK(has(stateJ(),"\"idle_s\":7"));runLoop(30000000);CHECK(has(stateJ(),"\"idle_s\":null"));}
  if(m=="history"){bus(1000000,1300);setup();runLoop(2040000000ull);auto h=web.get("/api/history");CHECK(std::count(h.begin(),h.end(),'\n')==1201);
    SEND_DELAY=5000000;uint64_t z=VT;web.get("/api/history");CHECK(VT-z<=5100000);CHECK(!Client::CLIENT_ALIVE);}
  if(m=="wifi"){WiFi.connected=false;setup();runLoop(290000000);CHECK(!WiFi.apsta);runLoop(20000000);CHECK(WiFi.apsta);int b=WiFi.begins;runLoop(70000000);CHECK(WiFi.begins==b+1);
    WiFi.stations=1;b=WiFi.begins;runLoop(200000000);CHECK(WiFi.begins==b);Client::FROM_AP=true;CHECK(has(web.get("/"),"/setup"));Client::FROM_AP=false;CHECK(!has(web.get("/"),"/setup"));web.get("/setup");CHECK(web.code==403);
    strcpy(cfg.key,"pass12345");Client::FROM_AP=true;web.code=0;web.get("/setup");CHECK(web.code==401);web.authed=true;web.get("/setup");CHECK(web.code==400);Client::FROM_AP=false; // fallback AP has a public password
    WiFi.stations=0;WiFi.connected=true;runLoop(1000000);CHECK(!WiFi.apsta);Client::FROM_AP=true;web.get("/setup");CHECK(web.code==403);}
  if(m=="mode"){ // second mode: byte 3 is 0x74 instead of 0x78, rest of message identical
    bus(1000000,20,{0,0,0,0xF4,1,0x58,0x0A},0x0C);setup();runLoop(31000000);auto j=stateJ();
    for(auto x:{"\"setpoint_c\":22.0","\"room_c\":20.0","\"car_heat_request\":true","\"request_raw\":40","\"dhw_raw\":111","\"mode\":\"sun\"","\"mode_raw\":1"})CHECK(has(j,x));
    R.clear();ri=0;bus(VT+1000000,20);runLoop(31000000);CHECK(has(stateJ(),"\"mode\":\"moon\",\"mode_raw\":2"));}
  if(m=="unknown_mode"){ // 0x7C: both bits set, never seen such a message, do not guess bytes 1 and 2
    bus(1000000,20,{0,0,0,0xF4,1,0x58,0x0A},0x04);setup();runLoop(31000000);auto j=stateJ();
    for(auto x:{"\"setpoint_c\":null","\"car_heat_request\":null","\"mode\":null","\"mode_raw\":3","\"boiler_state\":\"heating\"","\"heating_water_raw\":600"})CHECK(has(j,x));}
  if(m=="hot_water"){ // calibration points from PROTOCOL.md: raw bus value, °C on CAR display
    static const int K[][2]={{87,35},{104,45},{105,45},{111,50},{119,55},{127,60}}; setup(); runLoop(1000000);
    for(auto&k:K){dhw.set(k[0],millis());auto j=stateJ();auto i=j.find("\"dhw_setpoint_c\":");CHECK(i!=std::string::npos&&abs(atoi(j.c_str()+i+17)-k[1])<=1);}
    for(int k:{0,60,140,255}){dhw.set(k,millis());CHECK(has(stateJ(),"\"dhw_setpoint_c\":null"));}
    dhw.present=false;CHECK(has(stateJ(),"\"dhw_setpoint_c\":null"));}
  if(m=="history_49days"){ // CSV timestamp must match uptime_s even after millis() wraps
    VT=((1ull<<32)-20000)*1000;bus(VT+1000000,30);setup();runLoop(48000000);auto h=web.get("/api/history");auto i=h.rfind("\n",h.size()-2);
    double t=atof(h.c_str()+h.find(",",i)+1);CHECK(fabs(t-VT/1e6)<5);}
  if(m=="mode_switch"){ // switching to unknown mode must clear values from the previous mode
    bus(1000000,10);setup();runLoop(17500000);CHECK(has(stateJ(),"\"setpoint_c\":22.0"));bus(VT+300000,3,{0,0,0,0xF4,1,0x58,0x0A},0x04);runLoop(5500000);
    CHECK(has(stateJ(),"\"mode_raw\":3"));CHECK(has(stateJ(),"\"setpoint_c\":null"));CHECK(has(stateJ(),"\"dhw_raw\":null"));}
  if(m=="temperatures"){ // synthetic points per PROTOCOL.md conversions: raw bus value, tenths of °C
    static const int W[][2]={{250,200},{300,250},{400,350},{500,450},{501,451},{600,550},{700,650},{789,739},{50,0},{30,-20}}; char t[60]; setup(); runLoop(1000000);
    auto c=[&](const char*k,int d){snprintf(t,60,"\"%s\":%s%d.%d,",k,d<0?"-":"",abs(d)/10,abs(d)%10);return has(stateJ(),t);};
    for(auto&k:W){water.set(k[0],millis());CHECK(c("heating_water_c",k[1]));}
    static const int O[][3]={{1,244,100},{1,245,101},{1,144,0},{1,143,-1},{0,200,-200}};
    for(auto&k:O){b5.set(k[0],millis());b4.set(k[1],millis());CHECK(c("outdoor_c",k[2]));}
    for(int k:{4,255,3}){b5.set(k,millis());b4.set(255,millis());CHECK(has(stateJ(),"\"outdoor_c\":null"));}
    b5.set(1,millis());b4.present=false;CHECK(has(stateJ(),"\"outdoor_c\":null"));water.present=false;CHECK(has(stateJ(),"\"heating_water_c\":null"));}
  if(m=="radio"){ // radio only turns off on request, link reading continues, and sleep does not extend itself
    WiFi.LIVE=true;bus(1000000,900);setup();runLoop(60000000);auto sleepReq=[&](const char*s){web.a["sleep"]=s;auto j=stateJ();web.a.clear();return j;};
    CHECK(has(sleepReq("55"),"\"sleep_s\":0"));runLoop(5000000);CHECK(!WiFi.offs); // stays reachable for the first 2 minutes
    runLoop(60000000);stateJ();CHECK(has(sleepReq("55"),"\"sleep_s\":0"));runLoop(11000000); // someone without sleep is polling too
    for(auto x:{"0","-5","abc",""})CHECK(has(sleepReq(x),"\"sleep_s\":0"));
    CHECK(has(sleepReq("3"),"\"sleep_s\":10")&&has(sleepReq("999"),"\"sleep_s\":120"));
    CHECK(has(sleepReq("55"),"\"sleep_s\":55"));uint32_t n=dec.cycles,e=dec.errors;int b=WiFi.begins;runLoop(800000);CHECK(!WiFi.off); // response still leaving
    runLoop(700000);CHECK(WiFi.off&&WiFi.offs==1);runLoop(50000000);CHECK(WiFi.off&&WiFi.begins==b);
    CHECK(dec.cycles-n>=31&&dec.errors==e&&drops==0);WiFi.LIVE=false;runLoop(6000000);CHECK(!WiFi.off&&WiFi.fast&&WiFi.begins==b+1);
    runLoop(9000000);CHECK(!WiFi.fast&&WiFi.begins==b+2);WiFi.LIVE=true;WiFi.begin("","");runLoop(200000000);CHECK(!WiFi.off&&WiFi.offs==1&&!WiFi.apsta);
    CHECK(has(sleepReq("20"),"\"sleep_s\":20"));web.get("/");runLoop(3000000);CHECK(!WiFi.off&&WiFi.offs==1); // opening the page cancels sleep
    CHECK(has(sleepReq("20"),"\"sleep_s\":0"));runLoop(125000000);CHECK(has(sleepReq("20"),"\"sleep_s\":20"));runLoop(1500000);CHECK(WiFi.off);
    WiFi.LIVE=false;runLoop(290000000);CHECK(!WiFi.apsta);runLoop(40000000);CHECK(WiFi.apsta);CHECK(has(sleepReq("20"),"\"sleep_s\":0"));}
#ifdef SIM_SLEEP
  if(m=="power"){ // short outage does not raise power; longer outage alternates every 15 s
    WiFi.LIVE=true;bus(1000000,300);setup();CHECK(TX_POWER==0);runLoop(100000000);CHECK(TX_POWER==0&&!fullPower);WiFi.LIVE=false;WiFi.connected=false;runLoop(14000000);CHECK(TX_POWER==0);WiFi.connected=true;runLoop(60000000);CHECK(TX_POWER==0);
    WiFi.connected=false;runLoop(16000000);CHECK(TX_POWER==1);runLoop(15100000);CHECK(TX_POWER==0);runLoop(15100000);CHECK(TX_POWER==1);WiFi.connected=true;runLoop(60000000);CHECK(TX_POWER==1&&has(stateJ(),"\"full_power\":true"));}
  if(m=="weak"){ // Dec 31: reason 34 and the library did not retry. Weak signal alone does not raise power: on the wall the board vanished with it
    WiFi.LIVE=true;WiFi.rssi=-80;bus(1000000,300);setup();runLoop(70000000);CHECK(TX_POWER==0);
    WiFi.LIVE=false;WiFi.connected=false;int b=WiFi.begins;runLoop(1000000);CHECK(WiFi.begins==b+1);runLoop(46000000);CHECK(WiFi.begins==b+4&&TX_POWER==1); // new attempt with toggled power every 15 s
    WiFi.connected=true;runLoop(60000000);CHECK(TX_POWER==1);CHECK(has(stateJ(),"\"wifi_drops\":1,\"wifi_longest_s\":47,")&&has(stateJ(),"\"start\":0"));}
  if(m=="dhcp"){ // associated board waits 17 s for IP: attempt must not be cut off after 15 s
    WiFi.LIVE=true;bus(1000000,100);setup();runLoop(1000000);WiFi.LIVE=false;WiFi.connected=false;WAIT_IP=true;int o=WiFi.disconnects;runLoop(39000000);CHECK(WiFi.disconnects==o);runLoop(2000000);CHECK(WiFi.disconnects==o+1);}
  if(m=="setpoint"){ // thermostat stays at 22.0; closed-loop tests against its model are in buttons.cpp
    WiFi.LIVE=true;strcpy(cfg.key,"pass12345");cfg.checksum=computeChecksum();memcpy(EE,&cfg,sizeof cfg);bus(1000000,900);setup();CHECK(BTN_INIT);runLoop(130000000);
    auto post=[&](const char*k,const char*v){web.a[k]=v;web.get("/api/setpoint");web.a.clear();return web.code;};
    CHECK(has(stateJ(),"\"control\":\"idle\""));CHECK(post("c","20")==401);web.authed=true;CHECK(post("c","20")==403);web.xcar="1";
    for(auto x:{"","abc","20x","11.8","23.2","-20","nan","inf","1e9","20,4"})CHECK(post("c",x)==400);runLoop(20000000);CHECK(!BTN_PRESSES&&control.state==ButtonController::IDLE);
    CHECK(post("c","22")==202);runLoop(17000000);CHECK(has(stateJ(),"\"control\":\"done\"")&&!BTN_PRESSES);
    CHECK(post("c","20.4")==202);web.a["sleep"]="55";CHECK(has(stateJ(),"\"sleep_s\":0"));web.a.clear();for(int i=0;i<180&&!BTN_DIR;i++)runLoop(100000);CHECK(BTN_DIR==-1&&BTN_PRESSES==100);runLoop(300000);CHECK(!BTN_DIR); // minus pressed and released right away
    runLoop(120000000);auto j=stateJ();CHECK(has(j,"\"control\":\"error\"")&&has(j,"not responding")&&has(j,"\"target_c\":20.4"));CHECK(BTN_PRESSES==1400&&!BTN_DIR);
    int t=BTN_PRESSES;CHECK(post("c","22.8")==202);for(int i=0;i<180&&!BTN_DIR;i++)runLoop(100000);CHECK(BTN_DIR==1);CHECK(post("stop","1")==202);runLoop(100000);CHECK(!BTN_DIR&&has(stateJ(),"cancelled"));runLoop(30000000);CHECK(BTN_PRESSES==t+1);
    web.user="home";CHECK(post("c","22")==401);strcpy(homePassword,"home12345");web.pass="wrong1234";CHECK(post("c","22")==401);web.pass="home12345";CHECK(post("c","22")==202); // home account: needs its own password, may only set the temperature
    web.a["new"]="other1234";web.get("/api/home-password");CHECK(web.code==401);web.a.clear();web.a["m3"]="2";web.get("/api/price");CHECK(web.code==401);web.a.clear();web.get("/api/crash");CHECK(web.code==401);web.user="car";web.pass="";runLoop(20000000);
    memset(cfg.key,0,33);CHECK(post("c","20")==403&&has(stateJ(),"\"control\":null"));R.resize(ri);strcpy(cfg.key,"pass12345");runLoop(30000000);CHECK(post("c","20")==202);runLoop(1000000);CHECK(has(stateJ(),"not reporting")&&BTN_PRESSES==t+1);
    CHECK(dec.errors<=1&&jsonLen<sizeof json);} // link cut mid-message = one error
  if(m=="hold"){ // logic against a thermostat model is in hold.cpp, here the address and the output
    WiFi.LIVE=true;strcpy(cfg.key,"pass12345");cfg.checksum=computeChecksum();memcpy(EE,&cfg,sizeof cfg);bus(1000000,2500);setup();web.authed=true;web.xcar="1";runLoop(130000000);
    auto post=[&](std::map<std::string,std::string> q){for(auto&k:q)web.a[k.first]=k.second.c_str();web.get("/api/setpoint");web.a.clear();return web.code;};
    CHECK(has(stateJ(),"\"hold\":false,\"hold_c\":null,\"hold_by\":null,\"hold_s\":null,\"program_c\":22.0,\"hold_end\":null"));
    CHECK(post({{"hold","0"}})==202&&post({{"hold","60"}})==409&&!BTN_PRESSES);for(auto x:{"abc","-1","1441","","1h"})CHECK(post({{"c","20"},{"hold",x}})==400);CHECK(post({{"c","25.2"},{"hold","60"}})==400&&post({{"c","11"},{"hold","60"}})==400&&post({{"c","20"},{"hold","0"}})==400);
    CHECK(post({{"c","24"}})==400&&post({{"c","24"},{"hold","241"}})==409&&post({{"c","24"},{"hold","forever"}})==409&&post({{"c","20"},{"hold","60"},{"only-if","19"}})==409&&!hold.active()&&control.state==ButtonController::IDLE);
    CHECK(post({{"c","20.4"},{"hold","60"}})==202);auto j=stateJ();CHECK(has(j,"\"control\":\"running\"")&&has(j,"\"target_c\":20.4,\"hold\":true,\"hold_c\":20.4,\"hold_by\":\"page\",\"hold_s\":3600,\"program_c\":22.0,"));
    CHECK(post({{"c","20"},{"hold","60"},{"only-if","19"}})==409&&hold.target==102);CHECK(post({{"c","20"},{"hold","90"},{"only-if","20.4"}})==202&&hold.target==100);CHECK(post({{"hold","120"}})==202&&has(stateJ(),"\"hold_s\":7200"));
    CHECK(post({{"c","22"}})==202&&hold.target==110&&has(stateJ(),"\"hold_s\":7"));runLoop(30000000);int t=BTN_PRESSES;runLoop(100000000);CHECK(BTN_PRESSES==t&&hold.target==110);
    CHECK(post({{"hold","0"}})==202);runLoop(20000000);j=stateJ();CHECK(has(j,"\"hold\":false")&&has(j,"\"hold_end\":\"command\"")&&BTN_PRESSES==t);CHECK(post({{"c","20"},{"hold","forever"}})==202&&has(stateJ(),"\"hold_s\":null"));
    web.user="home";strcpy(homePassword,"home12345");web.pass="home12345";CHECK(post({{"c","20"},{"hold","forever"}})==400);CHECK(post({{"c","20"}})==202&&has(stateJ(),"\"hold_by\":\"home\",\"hold_s\":86400")); // home automation cannot hold without a limit
    CHECK(post({{"stop","1"}})==202&&!hold.active()&&has(stateJ(),"\"hold_end\":\"cancelled\""));t=BTN_PRESSES;runLoop(60000000);CHECK(BTN_PRESSES==t);printf("json %u\n",(unsigned)jsonLen);CHECK(jsonLen<1200);}
  if(m=="sleep"){ // ESP32-C3: with radio off the whole chip sleeps and must not miss a single message
    WiFi.LIVE=true;bus(1000000,4000);setup();runLoop(125000000);auto sleepReq=[&](const char*s){web.a["sleep"]=s;auto j=stateJ();web.a.clear();return j;};CHECK(!SLEEPS);
    for(uint32_t p:{200,600,1500}){WAKE_US=p;uint32_t n=dec.cycles,e=dec.errors;uint64_t t=VT;int v=WiFi.offs;for(int i=0;i<10;i++){sleepReq("55");runLoop(60000000);}
      CHECK(WiFi.offs==v+10&&dec.errors==e&&drops==0&&dec.glitches==0);CHECK(fabs((dec.cycles-n)-(VT-t)/1567000.0)<=2);CHECK(sleptPct>=(p<1000?85:70)&&sleptPct<=100);}
    sleepReq("55");runLoop(3000000);auto h=web.get("/api/history");CHECK(std::count(h.begin(),h.end(),'\n')==1201);CHECK(has(h,",6F,64,78,F4,01,58,0A,"));
    R.resize(ri);SLEEPS=0;runLoop(20000000);CHECK(SLEEPS>300&&SLEEPS<450);CHECK(WiFi.off);runLoop(60000000);CHECK(!WiFi.off);} // dead link: timer wakes
#endif
  if(m=="radio2"){ // edge cases
    WiFi.LIVE=true;bus(1000000,3000);setup();runLoop(125000000);auto sleepReq=[&](const char*s){web.a["sleep"]=s;auto j=stateJ();web.a.clear();return j;};
    sleepReq("10");runLoop(2000000);CHECK(WiFi.off);CHECK(has(sleepReq("120"),"\"sleep_s\":0"));runLoop(10000000);CHECK(!WiFi.off&&WiFi.fast); // queued request does not extend sleep
    int b=WiFi.begins;WiFi.connected=false;runLoop(100000);CHECK(WiFi.begins==b+1&&!WiFi.fast); // AP disappeared: scan any AP right away
    web.get("/update");CHECK(has(sleepReq("20"),"\"sleep_s\":0"));runLoop(125000000); // opening /update directly also keeps reader awake
    sleepReq("20");web.get("/update");runLoop(3000000);CHECK(!WiFi.off);runLoop(125000000);
    sleepReq("20");runLoop(700000);web.get("/api/history");runLoop(700000);CHECK(!WiFi.off);runLoop(700000);CHECK(WiFi.off);runLoop(25000000);
    int slow=0,v=WiFi.offs;for(int i=0;i<40;i++){sleepReq("10");runLoop(13000000);if(!WiFi.fast)slow++;}CHECK(WiFi.offs==v+40&&slow==2); // occasionally scan for a better AP
    CHECK(!ESP.restarts&&drops==0&&dec.errors==0);WiFi.LIVE=false;WiFi.connected=false;runLoop(1790000000);CHECK(!ESP.restarts);WiFi.stations=1;runLoop(60000000);CHECK(!ESP.restarts);WiFi.stations=0;runLoop(1000000);CHECK(ESP.restarts);}
  if(m=="phase"){ // after CAR power-up, hot water setting can arrive with kinds 1 and 2
    static const uint8_t Z[4][3]={{0x28,0x64,0x78},{0x6F,0x6E,0x79},{0x28,1,0x7B},{0x6F,0,0x7A}};setup();
    for(auto&z:Z){Cycle c;uint8_t b[7]={z[0],z[1],z[2],0,0,0x33,0x01};memcpy(c.b,b,7);c.t=micros();acceptCycle(c);auto j=stateJ();CHECK(!has(j,"\"request_raw\":111")&&!has(j,"\"dhw_raw\":40"));}
    auto j=stateJ();for(auto x:{"\"request_raw\":40","\"dhw_raw\":111","\"dhw_setpoint_c\":50","\"room_c\":20.0","\"setpoint_c\":22.0","\"outdoor_c\":null"})CHECK(has(j,x));}
  if(m=="history_since"){bus(1000000,30);setup();runLoop(48000000);auto h=web.get("/api/history");CHECK(std::count(h.begin(),h.end(),'\n')==31);
    auto line=[&](int k){size_t i=0;while(k--)i=h.find('\n',i)+1;return h.substr(i,h.find('\n',i)-i);};auto r=line(20);auto q=r.substr(r.find(',')+1);web.a["since"]=q.substr(0,q.find(','));
    auto g=web.get("/api/history");CHECK(std::count(g.begin(),g.end(),'\n')==11);CHECK(!has(g,r.c_str())&&has(g,line(21).c_str()));web.a["since"]="99999";g=web.get("/api/history");CHECK(std::count(g.begin(),g.end(),'\n')==1);}
  if(m=="gas"){bus(1000000,2300);setup();gasPrice=10;runLoop(500000);CHECK(has(stateJ(),"\"gas_m3h\":null"));runLoop(3500000000ull);auto j=stateJ(); // water 55.0, room 20.0, made-up coefficient 0.02: 0.70 m3/h
    CHECK(has(j,"\"gas_m3h\":0.70,\"gas_cost_h\":7.00,"));CHECK(has(j,"\"gas_today_m3\":0.68,")&&has(j,"\"gas_today_cost\":6.80,\"gas_price\":10.00,\"gas_currency\":\"EUR\","));
    gasPrice=0;j=stateJ();CHECK(has(j,"\"gas_m3h\":0.70,\"gas_cost_h\":null,")&&has(j,"\"gas_today_cost\":null,\"gas_price\":null,\"gas_currency\":null,"));gasPrice=10;runLoop(300000000);CHECK(has(stateJ(),"\"gas_m3h\":null,\"gas_cost_h\":null,\"gas_today_m3\":0.70,"));
    web.authed=false;strcpy(cfg.key,"pass12345");web.a["m3"]="20";web.get("/api/price");CHECK(web.code==401);web.authed=true;web.get("/api/price");CHECK(web.code==403);web.xcar="1";web.get("/api/price");CHECK(web.code==501&&gasPrice==10);web.get("/api/home-password");CHECK(web.code==501);}
  if(m=="gas_off"){bus(1000000,60);setup();gasPrice=10;runLoop(90000000);auto j=stateJ(); // as shipped, without coefficients
    CHECK(!Gas::ENABLED&&has(j,"\"gas_m3h\":null,\"gas_cost_h\":null,\"gas_today_m3\":null,\"gas_today_cost\":null,\"gas_today_since\":null,\"gas_price\":null,\"gas_currency\":null,")&&gas.today.m3==0);}
  if(m=="corrupt"){setup();CHECK(WiFi.ap);CHECK(setupMode);}
  printf("%s: %s\n",m.c_str(),fails?"FAIL":"ok");return fails;}
