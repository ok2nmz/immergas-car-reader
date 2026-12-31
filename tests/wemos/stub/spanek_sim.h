// Lehký spánek ESP32-C3 na PC: přerušení neběží, budí úroveň nebo čas, probuzení chvíli trvá.
#pragma once
extern uint32_t SPANKU, PROBUZENI;
static inline bool umiSpat() { return true; }
void spiDoHrany(uint32_t us, bool uroven);
static const bool MA_TLACITKA = true;
void pripravTlacitka();
void tlacitko(int smer);
void vykonRadia(bool plny);
bool cekaNaAdresu();
