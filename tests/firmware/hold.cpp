// Holding a temperature against a thermostat model: moon/sun program, press 0.1 °C, setpoint on the link once per 6.26 s in 0.2 °C steps.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "car_hold.h"
#ifndef FIRST_SEED
#define FIRST_SEED 0
#endif
int fails = 0;
struct World {
  ButtonController n; Hold d; uint32_t t; int tenths = 196, mode = 2, night = 196, day = 200, presses = 0, last = 0; bool link = true, deaf = false, swapped = false; int v = 98, r = 2; uint32_t u, clock = 0;
  World(uint32_t start0 = 5000) : t(start0), u(start0) {}
  void switchTo(int k) { mode = k; tenths = k == 1 ? day : night; }
  void run(double s) { uint32_t until = (uint32_t)(s * 1000); for (uint32_t i = 0; i < until; i += 20) { t += 20; clock += 20;
      if (link && clock % 1560 == 0) r = mode; if (link && clock % 6260 == 0) { v = tenths / 2; u = t; }
      bool p = link && t - u < 20000; d.tick(n, t, p, v, u, r); Hold::Record z; auto q = d.memory(t, z); if (q) writes++, inFlash = q == Hold::STORE, flash = z; int s1 = n.tick(t, p, v, u, r);
      if (s1 && s1 != last) { presses++; if (!deaf) tenths += swapped ? -s1 : s1; } last = s1; } }
  bool hold(int c, uint32_t duration = Hold::FOREVER) { return d.begin(n, c, duration, Hold::HOME, t, link && t - u < 20000, v); }
  Hold::Record flash = {}; bool inFlash = false; int writes = 0;
  void powerLoss() { d = Hold(); n = ButtonController(); if (inFlash) d.afterPowerLoss(flash, t); }
  void reboot() { Hold::Record z = d.record(t); d = Hold(); n = ButtonController(); d.restore(z, t); }
  int c() const { return tenths / 2; } };
#define T(cond) do { if (!(cond)) { fails++; printf("FAIL %d: %s  [c %d hold %d program %d mode %d presses %d %s/%s]\n", __LINE__, #cond, s.c(), s.d.target, s.d.program, s.mode, s.presses, s.n.reason, s.d.end); } } while (0)
int main() {
  for (int f = 0; f < 6300; f += 1260) for (uint32_t start0 : {5000u, 4294900000u}) {
    { World s(start0); s.run(20 + f / 1000.); s.switchTo(1); s.run(200); T(s.presses == 0 && s.c() == 100); // initial state: program is left alone
      T(s.hold(105)); s.run(60); T(s.c() == 105 && s.d.program == 100); int m = s.presses; s.run(3600); T(s.presses == m); // holds without further presses
      s.switchTo(2); s.run(60); T(s.c() == 105 && s.d.program == 98); s.switchTo(1); s.run(60); T(s.c() == 105 && s.d.program == 100);
      s.d.release("command", s.t); s.run(60); T(s.c() == 100 && !s.d.target); m = s.presses; s.switchTo(2); s.run(300); T(s.presses == m && s.c() == 98); } // program again after release
    { World s(start0); s.run(20 + f / 1000.); s.hold(95, 6 * 3600000u); s.run(6 * 3600 - 60); T(s.c() == 95 && s.d.target == 95); s.run(120); T(!s.d.target && s.c() == 98 && !strcmp(s.d.end, "expired")); } // home automation went silent
    { World s(start0); s.run(20 + f / 1000.); s.hold(95, 3600000); for (int i = 0; i < 10; i++) { s.run(3000); T(s.d.extend(3600000, s.t)); } T(s.c() == 95); s.d.release("command", s.t); T(!s.d.extend(3600000, s.t)); }
    { World s(start0); s.run(20 + f / 1000.); s.hold(105); s.run(60); s.tenths = 220; s.run(60); T(s.d.target == 110 && s.c() == 110); int m = s.presses; s.run(600); T(s.presses == m); // manually on the thermostat
      s.switchTo(1); s.run(60); T(s.c() == 110 && s.d.program == 100); s.tenths = 250; s.run(60); T(!s.d.target && s.c() == 125 && strstr(s.d.end, "out of range")); }
    { World s(start0); s.run(20 + f / 1000.); s.hold(115); s.run(3); s.switchTo(1); s.run(120); T(s.c() == 115 && s.d.target == 115); s.d.release("command", s.t); s.run(60); T(abs(s.c() - 100) <= 2); } // switch in the middle of pressing
    { World s(start0); s.run(20 + f / 1000.); s.hold(105); s.run(60); s.switchTo(1); s.run(1 + f / 1000.); s.d.release("command", s.t); s.run(120); T(abs(s.c() - 100) <= 1 && !s.d.target); } // release right after a switch
    { World s(start0); s.run(20 + f / 1000.); s.hold(105); s.run(60); s.link = false; s.run(300); s.switchTo(1); s.link = true; s.run(90); T(s.c() == 105); // link outage across a switch
      s.link = false; s.run(100); s.d.release("command", s.t); s.run(100); T(s.c() == 105); s.link = true; s.run(60); T(s.c() == 100); } // release without link waits
    { World s(start0); s.run(20 + f / 1000.); s.hold(105); s.run(60); s.mode = 0; s.tenths = 50; s.run(20); int m = s.presses; T(s.d.target == 105 && m == s.presses); s.switchTo(2); s.run(90); T(s.c() == 105 && s.d.program == 98); } // thermostat restarted
    { World s(start0); s.run(20 + f / 1000.); s.hold(105, 7200000); s.run(600); Hold::Record z = s.d.record(s.t); T(s.d.left(s.t) == 6600000); int m = s.presses; ButtonController n2; Hold d2; s.n = n2; s.d = d2; s.t = 100; s.u = 100; T(s.d.restore(z, s.t));
      s.run(120); T(s.c() == 105 && s.presses == m && s.d.program == 98); s.run(6600); T(!s.d.target && s.c() == 98); z.target++; Hold d3; T(!d3.restore(z, 1)); Hold::Record empty = {}; T(!d3.restore(empty, 1)); } // board restart
    { World s(start0); s.deaf = true; s.run(20 + f / 1000.); s.hold(105); s.run(3600); T(!s.d.active() && s.presses <= 42 && strstr(s.d.end, "cannot")); int m = s.presses; s.switchTo(1); s.run(3600); T(s.presses == m); }
    { World s(start0); s.swapped = true; s.run(20 + f / 1000.); s.hold(100); s.run(3600); T(!s.d.active() && s.presses <= 25); }
    { World s(start0); s.run(20 + f / 1000.); s.hold(105); s.run(60); s.hold(95); s.run(60); T(s.c() == 95 && s.d.program == 98); s.d.release("command", s.t); s.hold(100); s.run(60); T(s.c() == 100 && s.d.program == 98); s.d.release("command", s.t); s.run(60); T(s.c() == 98); } }
  { World s(4290000000u); s.run(20); T(!s.hold(125, 4 * 3600000 + 1) && !s.hold(125) && !s.d.target); T(s.hold(125, 2 * 3600000)); s.run(120); T(s.c() == 125 && s.d.program == 98); // boost: at most 4 h in total, extensions included
    s.run(3600); T(s.d.extend(2 * 3600000, s.t)); s.run(3600); T(!s.d.extend(3 * 3600000, s.t) && !s.hold(120, 3 * 3600000) && s.d.target == 125); T(s.hold(120, 3600000)); s.run(3600); T(!s.d.target || s.d.left(s.t) < 60000); s.run(120); T(!s.d.target && s.c() == 98);
    T(!s.hold(125, 600000)); s.run(6900); T(!s.hold(125, 600000)); s.run(400); T(s.hold(125, 600000)); s.run(60); s.switchTo(1); s.run(150); T(s.c() == 125 && s.d.program == 100); T(s.hold(95, 3600000)); s.run(150); T(s.c() == 95 && s.d.program == 100 && !s.hold(125, 600000)); }
  { World s; s.run(20); s.hold(125, 7200000); s.run(3600); Hold::Record z = s.d.record(s.t); Hold d2; ButtonController n2; s.d = d2; s.n = n2; T(s.d.restore(z, s.t)); T(!s.d.extend(3 * 3600000 + 60000, s.t)); s.run(3700); T(!s.d.active() && s.c() == 98); } // restart does not prolong a boost
  { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.link = false; s.run(7000); T(!s.d.active()); s.link = true; s.run(150); T(s.c() == 98); } // boost ended without link: return as soon as it is back
  { World s; s.run(20); s.hold(105); s.run(60); s.link = false; s.run(7200); s.mode = 0; s.tenths = 50; s.link = true; s.run(3); s.switchTo(2); s.run(90); T(s.c() == 105 && s.d.by == Hold::HOME); s.link = false; s.run(7200); s.tenths = 196; s.link = true; s.run(90); T(s.c() == 105 && s.d.by == Hold::HOME && s.d.program == 98); } // boiler without power for hours
  { World s; s.run(20); s.hold(105); s.run(60); s.tenths = 220; s.run(60); T(s.d.by == Hold::MANUAL); }
  { World s; s.link = false; s.run(20); s.hold(105); s.d.release("command", s.t); T(!strcmp(s.d.end, "no program") && !s.presses); }
  // Review findings: a raised temperature must not get stuck.
  for (int f = 0; f <= 100000; f += 2500) { World s; s.run(20); s.hold(125, 3600000); s.run(3600 + f / 1000.); s.link = false; s.run(6); s.link = true; s.run(600); T(s.c() == 98 && s.d.state == Hold::NONE); } // outage while returning
  { World s; s.run(20); s.hold(125, 3600000); s.run(3600); s.deaf = true; s.run(200); s.deaf = false; s.run(4000); T(s.c() == 98); } // returning is retried
  for (int f = 0; f <= 20000; f += 500) { // release while settling after an outage, restart and switch
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.link = false; s.run(120); s.link = true; s.run(f / 1000.); s.d.release("command", s.t); s.run(400); T(s.c() == 98); }
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.reboot(); s.run(f / 1000.); s.d.release("command", s.t); s.run(400); T(s.c() == 98); }
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.switchTo(1); s.run(f / 1000.); s.d.release("command", s.t); s.run(400); T(abs(s.c() - 100) <= 1); }
    { World s; s.run(20); s.hold(125, 7200000); s.run(f / 200.); s.reboot(); s.run(300); T(s.c() == 125 && s.d.program == 98); s.reboot(); s.run(7200); T(s.c() == 98); } // restart in the middle of pressing
    { World s; s.run(20); s.switchTo(1); s.run(f / 1000.); s.hold(105); s.run(120); T(s.c() == 105); s.d.release("command", s.t); s.run(120); T(s.c() == 100); } } // started right after a switch
  { World s; s.run(20); s.hold(125, 3600000); s.run(300); s.d.drop("cancelled", s.t); s.n.stop("cancelled"); s.run(300); T(s.c() == 98 && !strcmp(s.d.end, "cancelled")); } // stop during a boost returns
  { World s; s.run(20); s.hold(125, 3600000); s.run(600); s.link = false; s.run(3600); s.reboot(); s.link = true; s.run(400); T(s.c() == 98); } // expiry without link and a restart
  { World s; s.run(20); s.hold(110); s.run(120); s.link = false; s.run(120); s.hold(100); s.run(10); s.link = true; s.run(120); T(s.c() == 100 && s.d.program == 98); s.d.release("command", s.t); s.run(120); T(s.c() == 98); }
  { World s; s.run(20); s.hold(100); s.run(120); s.link = false; s.run(120); s.switchTo(1); s.link = true; s.run(120); s.d.release("command", s.t); s.run(120); T(s.c() == 100); }
  { World s; s.run(20); s.hold(125, 4 * 3600000); s.run(4 * 3600 + 300); s.reboot(); s.run(20); T(!s.hold(125, 600000)); s.run(7000); T(s.hold(125, 600000)); } // pause survives a restart
  { World s; s.deaf = true; s.run(20); for (int i = 0; i < 288; i++) { s.hold(105, 6 * 3600000); s.run(300); } T(s.presses < 2000); } // not responding and home automation keeps trying: at most 3 attempts per half hour
  { World s; s.run(20); s.hold(105, 3600000); s.run(60); int m = s.presses; for (int i = 0; i < 50; i++) { s.hold(105, 3600000); s.run(60); } T(s.presses == m); }
  { World s; s.run(20); s.hold(105); s.run(60); s.link = false; s.run(60); s.d.drop("cancelled", s.t); s.n.stop("z"); s.run(60); s.link = true; s.tenths = 196; s.run(3600); s.hold(115); s.run(200); T(s.d.program == 98); }
  { World s; s.run(20); s.hold(105); s.run(60); s.reboot(); s.d.release("command", s.t); s.run(120); int m = s.presses; s.tenths = 220; s.run(60); s.reboot(); s.run(600); T(s.presses == m && s.c() == 110); } // nothing held: hands off even after a restart
  // Second review round.
  for (int f = 0; f <= 12000; f += 1000) { // lowering from a boost during a short link outage, and double cancel
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.link = false; s.run(5 + f / 1000.); s.hold(100, 3600000); s.run(3); s.link = true; s.run(120); T(s.c() == 100 && s.d.program == 98 && s.d.by == Hold::HOME); }
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); for (int i = 0; i < 4; i++) { s.n.stop("cancelled"); s.d.drop("cancelled", s.t); s.run(1 + f / 1000.); } s.run(300); T(s.c() == 98); }
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.hold(100, 3600000); s.run(f / 1000.); s.n.stop("cancelled"); s.d.drop("cancelled", s.t); s.run(400); T(s.c() <= 115); } }
  { World s; s.link = false; s.run(20); s.hold(105); s.run(5); s.link = true; s.run(90); T(s.c() == 105 && s.d.by == Hold::HOME && s.d.program == 98); }
  { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.deaf = true; s.hold(100, 3600000); s.run(12 * 3600); T(s.presses < 300); s.deaf = false; s.run(3 * 3600); T(s.c() <= 115); } // long unresponsive: try rarely but do not give up
  for (int f = 0; f < 3; f++) { World s; s.day = s.night; s.run(20); s.hold(125, 7200000); s.run(600); if (f) { s.switchTo(1); s.run(120); } s.powerLoss(); if (f == 2) { s.run(30); s.powerLoss(); } s.run(300); T(s.c() == 98 && !s.d.active()); s.powerLoss(); int m = s.presses; s.tenths = 210; s.run(300); T(s.presses == m && s.c() == 105); }
  { World s; s.swapped = true; s.run(20); for (int i = 0; i < 288; i++) { s.hold(105, 6 * 3600000); s.run(290); if (i % 40 == 0) s.powerLoss(); s.run(10); } T(abs(s.tenths - 196) <= 45); } // swapped buttons: at most a few degrees a day
  { World s; s.run(20); s.hold(125, 4 * 3600000); s.run(4 * 3600 + 300); s.powerLoss(); s.run(30); T(!s.hold(125, 600000)); s.run(7300); T(s.hold(125, 600000)); }
  { World s; s.deaf = true; s.run(20); s.hold(105); for (int i = 0; i < 1440; i++) { s.link = i & 1; s.run(30); if (i % 60 == 0) s.reboot(); } T(s.presses < 600); }
  { World s; s.run(20); s.deaf = true; s.hold(105); s.run(60); s.deaf = false; s.tenths = 220; s.run(30); T(s.d.target == 110 && s.d.by == Hold::MANUAL); } // manual change while waiting for the next attempt
  { World s; s.night = 170; s.tenths = 170; s.run(20); s.hold(105); s.run(120); s.switchTo(1); s.run(5); s.reboot(); s.run(120); s.d.release("command", s.t); s.run(200); T(s.c() == 100); }
  { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.tenths = 262; s.run(300); T(s.c() == 98); s.tenths = 262; s.run(600); T(s.c() == 131); } // a boost cannot be raised above 25 by hand, without a hold it can
  { World s; s.run(20); s.hold(105, 6 * 3600000); int z0 = s.writes; for (int i = 0; i < 24; i++) { s.run(3600); s.d.extend(6 * 3600000, s.t); if (i % 8 == 0) s.switchTo(3 - s.mode); } T(s.writes - z0 <= 12); }
  // Third round.
  { World s; s.swapped = true; s.run(20); for (int i = 0; i < 288; i++) { s.d.once(s.n, 105, s.t); s.run(300); } T(s.presses <= 25); s.swapped = false; s.run(1200); T(!s.d.once(s.n, 100, s.t)); s.run(60); T(s.c() == 100); } // one-time setting and swapped buttons
  { World s; s.run(20); T(s.d.once(s.n, 124, s.t) && s.d.once(s.n, 59, s.t) && !s.presses); T(!s.d.once(s.n, 105, s.t)); s.run(60); T(s.c() == 105 && !s.d.active()); s.hold(125, 3600000); s.run(60); s.d.release("command", s.t); T(s.d.once(s.n, 105, s.t)); s.run(120); T(s.c() == 105); }
  { World s; s.deaf = true; s.run(20); int z0 = s.writes; for (int i = 0; i < 288; i++) { s.hold(105 + i % 2, 6 * 3600000); s.run(300); } T(s.presses < 2200 && s.writes - z0 < 300); }
  { World s; s.deaf = true; s.run(20); s.hold(105); for (int i = 0; i < 800; i++) { s.link = true; s.run(38); s.link = false; s.run(65); } T(s.presses < 400); }
  { World s; s.deaf = true; s.run(20); s.hold(105); for (int i = 0; i < 2000; i++) { s.run(18); s.reboot(); } T(s.presses < 200); }
  { World s; s.run(20); s.hold(105); for (int i = 0; i < 6; i++) { s.run(4); s.hold(100 + i); } s.run(120); T(s.c() == 105 && s.d.active()); } // a person changes their mind about the target several times
  for (int f = 0; f <= 20000; f += 1000) {
    { World s; s.run(20); s.hold(125, 7200000); s.run(600); s.switchTo(1); s.run(f / 1000.); s.powerLoss(); s.run(300); T(abs(s.c() - 100) <= 1); }
    { World s; s.night = s.tenths = 170; s.run(20); s.hold(105, 3600000); s.run(300); s.d.release("command", s.t); s.run(4); s.switchTo(1); s.run(f / 1000.); s.reboot(); s.run(300); T(abs(s.c() - 100) <= 1); }
    { World s; s.night = s.tenths = 170; s.run(20); s.hold(105, 3600000); s.run(300); s.d.release("command", s.t); s.run(4); s.switchTo(1); s.run(f / 1000.); s.hold(105, 3600000); s.run(200); s.d.release("command", s.t); s.run(200); T(abs(s.c() - 100) <= 1); } }
  // Fourth round.
  for (int phase = 0; phase < 1800; phase += 300) for (int deaf : {600, 1200, 5400}) { World s; s.run(20); s.hold(125, 7200000); s.run(7100); double up = phase; // without Wi-Fi the board restarts every 30 minutes: waiting for the next attempt must go on
    s.deaf = true; for (int i = 0; i < deaf + 4 * 3600; i += 10) { if (i >= deaf) s.deaf = false; s.run(10); if ((up += 10) >= 1800) up = 0, s.reboot(); } T(s.c() == 98 && !s.d.active()); }
  { World s; s.run(20); s.hold(125, 7200000); s.run(7100); s.deaf = true; for (int i = 0; i < 12 * 60; i++) { s.run(60); if (i % 7 == 0) s.reboot(); } T(s.presses < 300); } // and restarts must not add attempts
  { World s; s.run(20); s.tenths = 246; s.run(20); s.hold(100, 3600000); s.run(3720); T(s.c() == 115 && !s.d.active()); } // returning never goes above 23 °C
  { World s; s.run(20); s.tenths = 246; s.run(20); s.hold(100, 3600000); s.run(3590); s.deaf = true; s.run(5 * 86400); T(s.presses < 150); }
  { World s; s.run(20); s.hold(125, 600000); s.run(800); T(s.c() == 98 && !s.d.active() && s.d.state == Hold::NONE); s.swapped = true; for (int i = 0; i < 2; i++) { s.d.once(s.n, 105, s.t); s.run(120); } T(s.d.once(s.n, 105, s.t)); s.powerLoss(); s.run(60); T(s.d.once(s.n, 105, s.t)); } // the ban survives a power loss even during the pause
  for (int f = 0; f <= 12000; f += 500) { World s; s.run(20); s.hold(125, 7200000); s.run(1 + f / 1000.); int c0 = s.tenths; s.d.release("command", s.t); int top = c0; for (int i = 0; i < 1200; i++) { s.run(0.1); if (s.tenths > top) top = s.tenths; } T(top <= c0 + 1 && s.c() == 98 && !s.d.active()); } // release stops climbing at once
  { World s; s.deaf = true; s.run(20); for (int i = 0; i < 1440; i++) { s.d.once(s.n, 105, s.t); s.run(60); } T(s.presses < 2200); } // one-time setting and a thermostat that does not respond
  { World s; s.run(20); for (int i = 0; i < 5; i++) { s.d.once(s.n, 105, s.t); s.run(1); s.n.stop("cancelled"); s.run(20); } T(!s.d.once(s.n, 100, s.t)); s.run(60); T(s.c() == 100); } // cancelling is not a failure
  for (int q = FIRST_SEED; q < FIRST_SEED + 80; q++) { // random sequence of events: above 23 °C at most 4 h of live link plus a little for returning
    srand(q); World s; s.run(20); double above = 0, longest = 0; for (int i = 0; i < 400; i++) { int k = rand() % 17; uint32_t h = (rand() % 5) * 3600000u + 60000;
        if (k < 3) s.hold(116 + rand() % 10, h); else if (k == 3) s.hold(80 + rand() % 36, h); else if (k == 4) s.d.release("command", s.t); else if (k == 5) s.reboot(); else if (k == 6) s.link = !s.link; else if (k == 7) s.switchTo(3 - s.mode);
        else if (k == 8) s.deaf = rand() % 4 == 0; else if (k == 9) s.d.extend(h, s.t); else if (k == 10) { s.mode = 0; s.run(3); s.switchTo(1 + rand() % 2); } else if (k == 11) { s.d.drop("cancelled", s.t); s.n.stop("cancelled"); } else if (k == 14) s.powerLoss(); else if (k == 15) { s.link = false; s.run(rand() % 9); if (rand() % 2) s.hold(80 + rand() % 36, h); s.link = true; }
        for (int j = 0, d = 1 + rand() % 40; j < d; j++) { s.run(rand() % 30 + 1); if (s.tenths >= 232) { if (s.link && !s.deaf) above += 15.5; } else above = 0; if (above > longest) longest = above; } }
    T(longest < 4.6 * 3600); }
  { World s; for (int c : {0, 59, 126, -1}) T(!s.hold(c) && !s.d.target); }
  puts(fails ? "FAIL" : "ok"); return fails > 0; }
