// Replays CSV edges ("t_us level" on stdin) through the firmware decoder and prints cycles. argv[1] = time offset (wrap test).
#include <cstdio>
#include <cstdlib>
#include "../../firmware/car_reader/car_decoder.h"
int main(int argc, char **argv) {
  uint32_t offset = argc > 1 ? strtoul(argv[1], 0, 10) : 0;
  Decoder d; Cycle c; unsigned long long t, now = 0; int l; bool first = true;
  auto print = [&] { for (int i = 0; i < 7; i++) printf("%02X%c", c.b[i], i < 6 ? ' ' : '\n'); };
  while (scanf("%llu %d", &t, &l) == 2) {
    if (first) { d.begin((uint32_t)t + offset, l); first = false; now = t; continue; }
    for (; now + 1300 < t; now += 1300) if (d.tick((uint32_t)now + offset, c)) print();
    if (d.edge((uint32_t)t + offset, l, c)) print();
    now = t;
  }
  for (int i = 0; i < 300; i++, now += 1300) if (d.tick((uint32_t)now + offset, c)) print();
  fprintf(stderr, "%u %u %u\n", d.cycles, d.errors, d.glitches);
}
