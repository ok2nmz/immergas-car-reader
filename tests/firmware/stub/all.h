#pragma once
#include "Arduino.h"
extern uint8_t EE[4096];
struct EEP{void begin(int){} template<class T>void get(int a,T&t){memcpy(&t,EE+a,sizeof t);} template<class T>void put(int a,const T&t){memcpy(EE+a,&t,sizeof t);} bool commit(){return true;}}; extern EEP EEPROM;
enum{WIFI_AP,WIFI_STA,WIFI_AP_STA,WL_CONNECTED,HTTP_GET,HTTP_POST}; 
#define CONTENT_LENGTH_UNKNOWN 0
struct IP{int a=1;String toString(){return "1.2.3.4";}bool operator==(const IP&o)const{return a==o.a;}};
struct WiFiEventStationModeDisconnected{int reason;}; typedef int WiFiEventHandler;
typedef struct Client WiFiClient; struct Client{void setNoDelay(bool){} void setTimeout(int){} bool connected(){return CLIENT_ALIVE;} void stop(){CLIENT_ALIVE=false;} IP localIP(){return IP{FROM_AP?4:1};} static bool CLIENT_ALIVE,FROM_AP;};
enum{WIFI_MODEM_SLEEP=2};
struct Wi{bool ap=false,apsta=false,connected=true;int sleepMode=0;void setSleepMode(int m){sleepMode=m;}int getSleepMode(){return sleepMode;}int begins=0,stations=0; IP softAPIP(){return IP{4};} int softAPgetStationNum(){return stations;} void softAPdisconnect(bool){apsta=false;} int disconnects=0;void disconnect(){disconnects++;} int onStationModeDisconnected(std::function<void(const WiFiEventStationModeDisconnected&)>){return 1;} void scanNetworks(bool){} int scanComplete(){return 1;} void scanDelete(){} String SSID(int){return "X";} int channel(int){return 1;} int RSSI(int){return -50;} int encryptionType(int){return 4;} void persistent(bool){} void mode(int m){off=false;ap=m==WIFI_AP;apsta=m==WIFI_AP_STA;} void softAP(const char*,const char*){} void hostname(const char*){} void setAutoReconnect(bool){} void begin(const char*,const char*,int k=0,const uint8_t*b=nullptr){begins++;fast=b;if(LIVE)connected=true;} bool off=false,fast=false,LIVE=false;int offs=0;void forceSleepBegin(){off=true;connected=false;offs++;advance(100000);} int channel(){return 6;} uint8_t*BSSID(){static uint8_t x[6]={1,2,3,4,5,6};return x;} int status(){return connected?WL_CONNECTED:-1;} IP localIP(){return {};} int rssi=-60;int RSSI(){return rssi;}}; extern Wi WiFi;
struct MD{void begin(const char*){} void addService(const char*,const char*,int){} void update(){}}; extern MD MDNS;
extern std::function<void()> CLIENT_CB;
#define WIFI_SCAN_RUNNING -1
struct ESP8266WebServer{ std::map<std::string,std::function<void()>> h; std::string out; int code=0; Client client(){return {};} ESP8266WebServer(int){} 
 void on(const char*p,int,std::function<void()>f){h[p]=f;} void begin(){} void handleClient(){ if(CLIENT_CB){auto k=CLIENT_CB;CLIENT_CB=nullptr;k();} }
 std::map<std::string,std::string> a;bool hasArg(const char*x){return a.count(x);}String arg(const char*x){return a.count(x)?a[x].c_str():"";} bool authed=false; std::string xcar,user="car",pass; bool authenticate(const char*u,const char*p){return authed&&user==u&&(pass.empty()||pass==p);} void requestAuthentication(){code=401;} String header(const char*){return xcar.c_str();} void collectHeaders(const char**,int){} void send(int k,const char*,const String&b){code=k;out=b.s;} void send_P(int,const char*,const char*b){out=b;} void sendHeader(const char*,const char*){} void setContentLength(int){} void sendContent(const String&s); 
 typedef int ContentTypeFunction; enum{CLIENT_REQUEST_CAN_CONTINUE}; std::function<int(const String&,const String&,Client*,int)> hook; void addHook(std::function<int(const String&,const String&,Client*,int)>f){hook=f;}
 std::string get(const char*p){out="";if(hook){Client k;hook("GET",p,&k,0);}if(h.count(p))h[p]();return out;} };
struct ESP8266HTTPUpdateServer{void setup(ESP8266WebServer*,const char*,const char*,const char*){}};
inline void configTime(const char*,const char*){ setenv("TZ","CET-1CEST,M3.5.0,M10.5.0/3",1); tzset(); }
