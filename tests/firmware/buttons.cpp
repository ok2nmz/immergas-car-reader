// Thermostat model: capacitor at the gate only passes an edge, a press changes the setpoint, and the link reports it once per 6.3 s.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include "car_buttons.h"
struct Car { int tenths, step, dropPct; bool firstOnlyWakes, swapped, deaf; int last = 0, presses = 0; bool lit = false;
  void pin(int p) { if (p && p != last) { presses++; int s = swapped ? -p : p;
      if (deaf || (dropPct && rand() % 100 < dropPct)) {} else if (firstOnlyWakes && !lit) lit = true; else tenths += s * step;
      if (tenths < 50) tenths = 50; if (tenths > 300) tenths = 300; } last = p; }
  int fifths() const { return tenths / 2; } };
struct Res { ButtonController::State s; int t, presses; const char *d; double sec; int max; };
struct Run { int switchAt = 0, muteAt = 0, delay = 0, phase = 0; std::function<void(uint32_t, Car &, ButtonController &, uint32_t)> hook; };
static Res run(Car c, int target, uint32_t t0 = 1000, Run b = {}) {
  ButtonController n; uint32_t t = t0, u = t0 - b.phase, changed = t0; int v = c.fifths(), old = v, r = 1, max = c.tenths; if (!n.start(target, t)) return {ButtonController::IDLE, c.tenths, 0, "", 0, 0};
  int held = 0; while (n.state == ButtonController::RUNNING) { t += 20; uint32_t e = t - t0; if (b.hook) b.hook(e, c, n, t);
    if (c.fifths() != old && t - changed >= (uint32_t)b.delay) old = c.fifths();
    if ((e + b.phase) % 6260 < 20) { v = b.delay ? old : c.fifths(); u = t; } if (b.switchAt && e > (uint32_t)b.switchAt) r = 2;
    int prev = c.presses, p = n.tick(t, !b.muteAt || e < (uint32_t)b.muteAt, v, u, r); if (p) { if (++held > 12) { puts("FAIL held too long"); exit(1); } } else held = 0;
    c.pin(p); if (c.presses != prev) changed = t; if (c.tenths > max) max = c.tenths; if (e > 700000) { puts("FAIL did not finish"); exit(1); } }
  if (n.tick(t + 20, true, 0, t, 1)) { puts("FAIL pressing after end"); exit(1); }
  return {n.state, c.tenths, c.presses, n.reason, (t - t0) / 1000.0, max}; }
int fails = 0;
#define T(cond) do { if (!(cond)) { fails++; printf("FAIL %d: %s  [state %d t %d presses %d %s]\n", __LINE__, #cond, v.s, v.t, v.presses, v.d); } } while (0)
int main() { using N = ButtonController; Res v; double max = 0;
  for (int step : {1, 2, 5}) for (int from : {150, 196, 200, 218}) for (int target : {60, 75, 98, 100, 109, 115}) for (bool u : {false, true}) for (uint32_t t0 : {1000u, 4294960000u}) {
    v = run({from, step, 0, u, false, false}, target, t0); bool longRun = abs(target * 2 - from) / step > N::PRESSES_MAX - 4;
    if (!longRun) { T(v.s == N::DONE); T(abs(v.t - target * 2) <= step); } else T(v.s == N::DONE || v.s == N::ERROR); if (v.s == N::DONE && v.sec > max) max = v.sec; }
  int unfinished = 0; for (int i = 0; i < 300; i++) { srand(i); v = run({200, 2, 20, bool(i & 1), false, false}, 98 + i % 14); if (v.s != N::DONE) unfinished++; else T(abs(v.t - (98 + i % 14) * 2) <= 3); } T(unfinished <= 6); // every fifth press dropped
  v = run({200, 2, 0, false, false, false}, 100); T(v.s == N::DONE && !v.presses);
  v = run({200, 2, 0, false, true, false}, 105); T(v.s == N::ERROR && v.presses == 10 && strstr(v.d, "wrong way"));
  v = run({200, 2, 0, false, false, true}, 105); T(v.s == N::ERROR && v.presses == 14 && strstr(v.d, "not responding"));
  v = run({200, 2, 0, false, false, false}, 110, 1000, {9000}); T(v.s == N::ERROR && strstr(v.d, "mode"));
  v = run({200, 2, 0, false, false, false}, 110, 1000, {0, 9000}); T(v.s == N::ERROR && strstr(v.d, "not reporting"));
  v = run({200, 1, 0, false, false, false}, 100, 1000, {0, 0, 0, 100, [&](uint32_t e, Car &c, ButtonController &, uint32_t) { if (e == 20) c.tenths += 10; }}); T(v.s == N::DONE && v.t / 2 == 100 && v.presses); // changed manually right before command
  for (int c : {0, 59, 116, 1000, -5}) { v = run({200, 2, 0, false, false, false}, c); T(v.s == N::IDLE && v.t == 200); }
  for (int f = 0; f < 6260; f += 100) { // repeated and changed command, cancel and new, manual intervention, delayed report
    for (int after : {2000, 3000, 9000, 14000}) {
      v = run({224, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, ButtonController &n, uint32_t t) { if (e == (uint32_t)after) n.start(115, t); }}); T(v.s == N::DONE && v.t == 230 && v.max <= 231);
      v = run({200, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, ButtonController &n, uint32_t t) { if (e == (uint32_t)after) n.start(102, t); }}); T(v.s == N::DONE && v.t / 2 == 102);
      v = run({200, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, ButtonController &n, uint32_t t) { if (e == (uint32_t)after) { n.stop("x"); n.start(100, t); } }}); T(v.s == N::DONE && v.t / 2 == 100); }
    v = run({200, 1, 0, false, false, false}, 101, 1000, {0, 0, 0, f, [&](uint32_t e, Car &c, ButtonController &, uint32_t) { if (e == 8000) c.tenths += 30; }}); T(v.s == N::ERROR || v.t / 2 == 101);
    for (int z : {1000, 3000, 5000, 8000}) { v = run({200, 1, 0, false, false, false}, 115, 1000, {0, 0, z, f}); T(v.max <= 232); if (z <= 3000) T(v.s == N::DONE && v.t == 230); }
    v = run({200, 2, 0, false, false, false}, 115, 1000, {0, 15000, 0, f}); int s15 = v.presses; T(v.s == N::ERROR && s15 <= 20); }
  v = run({200, 2, 0, false, false, false}, 110, 1000, {0, 0, 0, 0, [&](uint32_t e, Car &, ButtonController &n, uint32_t t) { if (e % 5000 == 0) n.start(110, t); }}); T(v.s == N::DONE && v.t == 220 && v.sec < 120);
  v = run({220, 5, 0, false, false, true}, 115); T(v.t == 220 && v.presses == 14);
  for (int from = 150; from < 230; from++) for (int target = 75; target <= 115; target++) { int d = abs(target - from / 2); v = run({from, 1, 0, false, false, false}, target); // real thermostat: exact count in one batch
    T(v.s == N::DONE && v.t / 2 == target && v.presses == 2 * d); if (d && d <= 5) T(v.sec < 20); }
  printf("longest successful setting %.0f s\n%s\n", max, fails ? "FAIL" : "ok"); return fails > 0; }
