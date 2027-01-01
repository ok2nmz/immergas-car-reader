#pragma once
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <vector>
#include <map>
#include <ctime>
#include <cstdarg>
#include <cstddef>
extern uint64_t VT; extern int LV; extern void advance(uint64_t us);
inline uint32_t micros(){return (uint32_t)VT;} inline uint64_t micros64(){return VT;} inline uint32_t millis(){return (uint32_t)(VT/1000);}
#define GPI ((uint32_t)LV<<12)
#define IRAM_ATTR
#define PROGMEM
#define INPUT 0
#define CHANGE 3
#define digitalPinToInterrupt(x) x
inline void pinMode(int p,int m){ if(m!=INPUT) abort(); }
extern void (*ISR)(); extern bool IE, PEND;
inline void attachInterrupt(int,void(*f)(),int){ISR=f;}
inline void noInterrupts(){IE=false;} inline void interrupts(){IE=true; if(PEND){PEND=false;ISR();}}
inline void delay(int ms){advance(ms*1000);}
struct String{ std::string s; String(){} String(const char*c):s(c?c:""){} String(const std::string&x):s(x){}
 explicit String(int v):s(std::to_string(v)){} explicit String(unsigned v):s(std::to_string(v)){} 
 explicit String(double v,int d){char b[64];snprintf(b,64,"%.*f",d,v);s=b;}
 size_t length()const{return s.size();} bool startsWith(const char*o)const{return !s.rfind(o,0);} long toInt()const{return atol(s.c_str());} const char*c_str()const{return s.c_str();}
 String&operator+=(const String&o){s+=o.s;return*this;} String&operator+=(const char*o){s+=o;return*this;} String&operator+=(char o){s+=o;return*this;}
 bool operator==(const char*o)const{return s==o;} bool equalsIgnoreCase(const char*o)const{return !strcasecmp(s.c_str(),o);} };
inline String operator+(String a,const String&b){a+=b;return a;} inline String operator+(String a,const char*b){a+=b;return a;}
inline String operator+(const char*a,const String&b){return String(a)+b;}
inline String operator+(String a,unsigned b){a+=String(b);return a;} inline String operator+(String a,int b){a+=String(b);return a;}
struct Ser{void begin(int){} void println(const char*){} void println(const String&){} template<class...A>int printf(const char*,A...){return 0;} int available(){return 0;} int read(){return -1;}}; extern Ser Serial;
struct Es{struct RI{int reason=0;}ri;RI*getResetInfoPtr(){return &ri;}unsigned getFreeHeap(){return 30000;} int restarts=0;void restart(){restarts++;}}; extern Es ESP;
