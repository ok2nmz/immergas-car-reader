// Model termostatu: kondenzátor u hradla pustí jen hranu, stisk mění nastavení, linka ho hlásí jednou za 6,3 s.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include "car_tlacitka.h"
struct Car { int desetiny, krok, vynech; bool prvniJenUkaze, prohozene, hluche; int posledni = 0, stisku = 0; bool svit = false;
  void pin(int p) { if (p && p != posledni) { stisku++; int s = prohozene ? -p : p;
      if (hluche || (vynech && rand() % 100 < vynech)) {} else if (prvniJenUkaze && !svit) svit = true; else desetiny += s * krok;
      if (desetiny < 50) desetiny = 50; if (desetiny > 300) desetiny = 300; } posledni = p; }
  int petiny() const { return desetiny / 2; } };
struct V { Nastavovac::Stav s; int t, stisku; const char *d; double sek; int max; };
struct Beh { int prepni = 0, umlkni = 0, zpozdeni = 0, faze = 0; std::function<void(uint32_t, Car &, Nastavovac &, uint32_t)> zasah; };
static V jed(Car c, int cil, uint32_t t0 = 1000, Beh b = {}) {
  Nastavovac n; uint32_t t = t0, u = t0 - b.faze, zmena = t0; int v = c.petiny(), stare = v, r = 1, max = c.desetiny; if (!n.spust(cil, t)) return {Nastavovac::KLID, c.desetiny, 0, "", 0, 0};
  int drzi = 0; while (n.stav == Nastavovac::BEZI) { t += 20; uint32_t e = t - t0; if (b.zasah) b.zasah(e, c, n, t);
    if (c.petiny() != stare && t - zmena >= (uint32_t)b.zpozdeni) stare = c.petiny();
    if ((e + b.faze) % 6260 < 20) { v = b.zpozdeni ? stare : c.petiny(); u = t; } if (b.prepni && e > (uint32_t)b.prepni) r = 2;
    int pred = c.stisku, p = n.tik(t, !b.umlkni || e < (uint32_t)b.umlkni, v, u, r); if (p) { if (++drzi > 12) { puts("CHYBA drzi moc dlouho"); exit(1); } } else drzi = 0;
    c.pin(p); if (c.stisku != pred) zmena = t; if (c.desetiny > max) max = c.desetiny; if (e > 700000) { puts("CHYBA neskoncilo"); exit(1); } }
  if (n.tik(t + 20, true, 0, t, 1)) { puts("CHYBA macka po konci"); exit(1); }
  return {n.stav, c.desetiny, c.stisku, n.duvod, (t - t0) / 1000.0, max}; }
int chyb = 0;
#define T(co) do { if (!(co)) { chyb++; printf("CHYBA %d: %s  [stav %d t %d stisku %d %s]\n", __LINE__, #co, v.s, v.t, v.stisku, v.d); } } while (0)
int main() { using N = Nastavovac; V v; double max = 0;
  for (int krok : {1, 2, 5}) for (int od : {150, 196, 200, 218}) for (int cil : {60, 75, 98, 100, 109, 115}) for (bool u : {false, true}) for (uint32_t t0 : {1000u, 4294960000u}) {
    v = jed({od, krok, 0, u, false, false}, cil, t0); bool dlouhe = abs(cil * 2 - od) / krok > N::STISKU_MAX - 4;
    if (!dlouhe) { T(v.s == N::HOTOVO); T(abs(v.t - cil * 2) <= krok); } else T(v.s == N::HOTOVO || v.s == N::CHYBA); if (v.s == N::HOTOVO && v.sek > max) max = v.sek; }
  int nedotazeno = 0; for (int i = 0; i < 300; i++) { srand(i); v = jed({200, 2, 20, bool(i & 1), false, false}, 98 + i % 14); if (v.s != N::HOTOVO) nedotazeno++; else T(abs(v.t - (98 + i % 14) * 2) <= 3); } T(nedotazeno <= 6); // každý pátý stisk se ztratí
  v = jed({200, 2, 0, false, false, false}, 100); T(v.s == N::HOTOVO && !v.stisku);
  v = jed({200, 2, 0, false, true, false}, 105); T(v.s == N::CHYBA && v.stisku == 10 && strstr(v.d, "opacne"));
  v = jed({200, 2, 0, false, false, true}, 105); T(v.s == N::CHYBA && v.stisku == 14 && strstr(v.d, "nereaguje"));
  v = jed({200, 2, 0, false, false, false}, 110, 1000, {9000}); T(v.s == N::CHYBA && strstr(v.d, "rezim"));
  v = jed({200, 2, 0, false, false, false}, 110, 1000, {0, 9000}); T(v.s == N::CHYBA && strstr(v.d, "nehlasi"));
  v = jed({200, 1, 0, false, false, false}, 100, 1000, {0, 0, 0, 100, [&](uint32_t e, Car &c, Nastavovac &, uint32_t) { if (e == 20) c.desetiny += 10; }}); T(v.s == N::HOTOVO && v.t / 2 == 100 && v.stisku); // ručně změněno těsně před příkazem
  for (int c : {0, 59, 116, 1000, -5}) { v = jed({200, 2, 0, false, false, false}, c); T(v.s == N::KLID && v.t == 200); }
  for (int f = 0; f < 6260; f += 100) { // opakovaný a změněný příkaz, zrušení a nový, ruční zásah, zpožděné hlášení
    for (int po : {2000, 3000, 9000, 14000}) {
      v = jed({224, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, Nastavovac &n, uint32_t t) { if (e == (uint32_t)po) n.spust(115, t); }}); T(v.s == N::HOTOVO && v.t == 230 && v.max <= 231);
      v = jed({200, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, Nastavovac &n, uint32_t t) { if (e == (uint32_t)po) n.spust(102, t); }}); T(v.s == N::HOTOVO && v.t / 2 == 102);
      v = jed({200, 1, 0, false, false, false}, 115, 1000, {0, 0, 0, f, [&](uint32_t e, Car &, Nastavovac &n, uint32_t t) { if (e == (uint32_t)po) { n.zastav("x"); n.spust(100, t); } }}); T(v.s == N::HOTOVO && v.t / 2 == 100); }
    v = jed({200, 1, 0, false, false, false}, 101, 1000, {0, 0, 0, f, [&](uint32_t e, Car &c, Nastavovac &, uint32_t) { if (e == 8000) c.desetiny += 30; }}); T(v.s == N::CHYBA || v.t / 2 == 101);
    for (int z : {1000, 3000, 5000, 8000}) { v = jed({200, 1, 0, false, false, false}, 115, 1000, {0, 0, z, f}); T(v.max <= 232); if (z <= 3000) T(v.s == N::HOTOVO && v.t == 230); }
    v = jed({200, 2, 0, false, false, false}, 115, 1000, {0, 15000, 0, f}); int s15 = v.stisku; T(v.s == N::CHYBA && s15 <= 20); }
  v = jed({200, 2, 0, false, false, false}, 110, 1000, {0, 0, 0, 0, [&](uint32_t e, Car &, Nastavovac &n, uint32_t t) { if (e % 5000 == 0) n.spust(110, t); }}); T(v.s == N::HOTOVO && v.t == 220 && v.sek < 120);
  v = jed({220, 5, 0, false, false, true}, 115); T(v.t == 220 && v.stisku == 14);
  for (int od = 150; od < 230; od++) for (int cil = 75; cil <= 115; cil++) { int d = abs(cil - od / 2); v = jed({od, 1, 0, false, false, false}, cil); // skutečný termostat: přesný počet v jednom kuse
    T(v.s == N::HOTOVO && v.t / 2 == cil && v.stisku == 2 * d); if (d && d <= 5) T(v.sek < 20); }
  printf("nejdelsi uspesne nastaveni %.0f s\n%s\n", max, chyb ? "CHYBA" : "ok"); return chyb > 0; }
