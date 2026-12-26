// Přehraje hrany CSV ("t_us uroven" na stdin) dekodérem jako ve firmwaru a vypíše cykly. argv[1] = posun času (zkouška přetečení).
#include <cstdio>
#include <cstdlib>
#include "../../firmware/car_wemos/car_dekoder.h"
int main(int argc, char **argv) {
  uint32_t posun = argc > 1 ? strtoul(argv[1], 0, 10) : 0;
  Dekoder d; Cyklus c; unsigned long long t, ted = 0; int l; bool prvni = true;
  auto vypis = [&] { for (int i = 0; i < 7; i++) printf("%02X%c", c.b[i], i < 6 ? ' ' : '\n'); };
  while (scanf("%llu %d", &t, &l) == 2) {
    if (prvni) { d.zacni((uint32_t)t + posun, l); prvni = false; ted = t; continue; }
    for (; ted + 1300 < t; ted += 1300) if (d.cas((uint32_t)ted + posun, c)) vypis();
    if (d.hrana((uint32_t)t + posun, l, c)) vypis();
    ted = t;
  }
  for (int i = 0; i < 300; i++, ted += 1300) if (d.cas((uint32_t)ted + posun, c)) vypis();
  fprintf(stderr, "%u %u %u\n", d.cyklu, d.chyb, d.zakmitu);
}
