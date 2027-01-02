// Gas estimate: properties that must always hold, and replay of a recording (time water room state on stdin -> total per hour).
#include <cmath>
#include <cstdio>
#include <initializer_list>
// Made-up coefficients, not from a real house.
#define GAS_PER_DEGREE 0.02f
#define GAS_PER_WARMING 0.015f
#define GAS_TANK 2.0f
#define GAS_MAX 3.0f
#include "car_gas.h"
int fails = 0;
#define T(cond) do { if (!(cond)) { fails++; printf("FAIL %d: %s\n", __LINE__, #cond); } } while (0)
static bool near(double a, double b, double o) { return fabs(a - b) <= o; }
int main(int n, char **) {
  if (n > 1) { Gas p; double t, t0 = -1; float v, m; int s; long h = -1; float since = 0;
    while (scanf("%lf %f %f %d", &t, &v, &m, &s) == 4) { if (t0 < 0) t0 = t; long k = (long)(t / 3600); if (k != h) { if (h >= 0) printf("%ld %.3f\n", h, p.today.m3 - since); h = k; since = p.today.m3; }
      p.message((uint32_t)(uint64_t)((t - t0) * 1000 + 1000), v, m, s, 0, 0); }
    printf("%ld %.3f\n", h, p.today.m3 - since); return 0; }
  const uint32_t D1 = 1000000, D2 = D1 + 86400;
  for (uint32_t start : {1000u, 4294000000u}) { // across millis() wrap too
    Gas p; uint32_t t = start; for (int i = 0; i < 2297; i++, t += 1567) p.message(t, 52.4f, 21, 2, D1, D1 + 1000);
    T(near(p.m3h, 0.628, 0.005)); T(near(p.today.m3, 0.628, 0.01)); T(p.today.day == D1 && p.today.since == D1 + 1000);
    float m = p.today.m3; p.message(t += 1567, 52.4f, 21, 0, D1, 2000); T(p.m3h == 0 && p.today.m3 == m); // idle
    p.message(t += 1567, 90, 21, 1, D1, 2000); T(near(p.m3h, 2.0, 0.001)); // tank heating does not depend on water
    m = p.today.m3; p.message(t += 40000, 52, 21, 2, D1, 2000); T(p.today.m3 == m); // nothing is added for a link outage
    p.message(t += 1567, 52, 21, 2, D2, 5000); T(p.today.m3 < 0.001 && p.today.since == 5000 && p.today.day == D2); } // midnight
  { Gas p; uint32_t t = 5; for (int i = 0; i < 400; i++, t += 1567) p.message(t, 30 + i * 0.05f, 21, 2, 0, 0); T(p.m3h > 1.5 && p.m3h <= Gas::MAX); // water warming fast: burner at full power
    float m = p.today.m3; T(m > 0 && !p.today.day); p.message(t += 1567, 50, 21, 2, D1, D1 + 7000); T(p.today.m3 >= m && p.today.day == D1 && p.today.since == D1 + 7000 - 401 * 1567 / 1000); // time became known only later
    for (int i = 0; i < 400; i++, t += 1567) p.message(t, 50 - i * 0.05f, 21, 2, D1, 800); T(p.m3h == 0); } // water cooling: burner off
  { Gas p; uint32_t t = 5; for (int i = 0; i < 400; i++, t += 1567) p.message(t, 60, 21, 2, 0, 0); p.clock(t, D1, D1 + 60); T(p.today.m3 == 0 && p.today.since == D1 + 60); // counting had started yesterday already
    for (int i = 0; i < 400; i++, t += 1567) p.message(t, 60, 21, 2, D1, D1 + 100); T(p.today.m3 > 0.1); p.clock(t + 9000000, D1, D1 + 9100); T(p.today.m3 > 0.1); p.clock(t + 90000000, D2, D2 + 5); T(p.today.m3 == 0 && p.today.day == D2); // link down, midnight passed
    Gas q; Gas::Day z = p.today; q.restore(z); q.clock(5, D2 + 86400, D2 + 86400 + 5); T(q.today.m3 == 0 && q.today.day == D2 + 86400); } // restart on a later day
  { Gas p; p.message(1000, 20, 25, 2, D1, 1); T(p.m3h == 0); p.message(2567, 500, 21, 2, D1, 1); T(p.m3h <= Gas::MAX); }
  { Gas a, b, c, d; uint32_t t = 1000; for (int i = 0; i < 1000; i++, t += 1567) a.message(t, 60, 21, 2, D1, 9); Gas::Day z = a.today; b.restore(z); T(b.today.m3 == a.today.m3 && b.today.since == 9);
    b.message(500, 60, 21, 2, D1, 99); T(b.today.m3 == a.today.m3 && b.today.since == 9); // restart during the day continues
    b.message(2067, 60, 21, 2, D2, 99); T(b.today.m3 < 0.002 && b.today.since == 99); z.m3 += 1; c.restore(z); T(c.today.m3 == 0 && !c.today.day); // damaged record
    Gas::Day random = {0xDEADBEEF, 1, 2, 3, 4}; d.restore(random); T(d.today.m3 == 0); Gas::Day empty = {}; d.restore(empty); T(d.today.m3 == 0); }
  puts(fails ? "FAIL" : "ok"); return fails > 0; }
