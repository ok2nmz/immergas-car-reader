// Dekodér cyklů CAR-BUS z hran v bodě 2 (výstup přijímače v CAR, klid = 1).
// Bez závislosti na Arduinu, zkouší se na PC umělou linkou (tests/wemos).
//
// Cyklus = 56 bitů (7 bajtů, nejvyšší bit první) a pak asi 200 ms klid.
// Bit má 4 prvky, jmenovitě 6,144 ms (naměřeno 6,12 až 6,14): 0011 = 0, 0101 = 1. Každý bit nese i svůj opak,
// takže se většina poškození pozná. Jiný kontrolní součet není.
#pragma once
#include <stdint.h>
#include <string.h>

struct Cyklus {
  uint8_t b[7];
  uint32_t t;                                               // čas poslední hrany v µs
  uint8_t druh() const { return b[2] & 3; }                 // co nesou bajty 1 a 2
  // Bajt 3 = 011Trrdd: T = chce topit, rr = režim termostatu, dd = druh.
  uint8_t rezim() const { return b[2] >> 2 & 3; }           // nejspíš 2 měsíček a 1 sluníčko, 0 a 3 jsme neviděli
  bool znamy() const { return (b[2] & 0xE0) == 0x60 && (rezim() == 1 || rezim() == 2); }
  bool topi() const { return b[2] & 0x10; }                 // CAR chce topit
  uint16_t voda() const { return (uint16_t)((b[6] & 3) << 8 | b[5]); }  // teplota topné vody v 0,1 °C + 50
  uint8_t stav() const { return b[6] >> 2; }                // 0 klid, 2 topení, 1 ohřev bojleru, jiné neznámé
};

class Dekoder {
 public:
  static constexpr uint32_t PRVEK_US = 6144, ZAKMIT_US = 1000, KLID_US = 100000;
  static constexpr int32_t ODCHYLKA_US = 2040;  // úsek dál od násobku prvku je poškozený
  uint32_t cyklu = 0, chyb = 0, zakmitu = 0;

  void zacni(uint32_t t, bool uroven) {
    surova_ = uroven_ = uroven;
    t_ = t;
    ceka_ = sync_ = false;
    n_ = 0;
  }

  // Hrana v čase t (µs, smí přetéct). Vrátí true, když je hotový cyklus v c.
  bool hrana(uint32_t t, bool uroven, Cyklus &c) {
    if (uroven == surova_) return false;
    surova_ = uroven;
    if (ceka_ && t - tCeka_ < ZAKMIT_US) {  // vrátilo se to hned zpět
      ceka_ = false;
      zakmitu++;
      return false;
    }
    bool hotovo = ceka_ && potvrd(c);
    ceka_ = true;
    tCeka_ = t;
    return hotovo;
  }

  // Volat pravidelně, uzavírá cyklus po klidu.
  bool cas(uint32_t t, Cyklus &c) {
    if (ceka_) {
      if (t - tCeka_ < ZAKMIT_US) return false;
      ceka_ = false;
      if (potvrd(c)) return true;
    }
    return uroven_ && t - t_ >= KLID_US && uzavri(c, t_);
  }

 private:
  bool surova_ = true, uroven_ = true, ceka_ = false, sync_ = false, pul_ = false;
  uint32_t t_ = 0, tCeka_ = 0;
  uint8_t n_ = 0, klidu_ = 0;
  uint8_t b_[7] = {};

  void chyba() { if (sync_) chyb++; sync_ = false; }

  void pridej(bool v) {
    if (n_ >= 56) return chyba();
    if (v) b_[n_ / 8] |= 0x80 >> (n_ % 8);
    n_++;
    pul_ = false;
    klidu_ = v ? 1 : 2;
  }

  bool uzavri(Cyklus &c, uint32_t t) {
    if (!sync_) return false;
    if (n_ != 56 || pul_) { chyba(); return false; }
    sync_ = false;
    memcpy(c.b, b_, 7);
    c.t = t;
    cyklu++;
    return true;
  }

  // Platná hrana v tCeka_: skončil úsek na úrovni uroven_.
  bool potvrd(Cyklus &c) {
    uint32_t d = tCeka_ - t_, prvku = (d + PRVEK_US / 2) / PRVEK_US, minula = t_;
    int32_t odchylka = (int32_t)(d - prvku * PRVEK_US);
    bool byla = uroven_, hotovo = false;
    uroven_ = !uroven_;
    t_ = tCeka_;
    if (byla) {
      if (d >= KLID_US) {
        hotovo = uzavri(c, minula);
        sync_ = true;
        n_ = 0;
        pul_ = false;
        memset(b_, 0, 7);
      } else if (sync_ && (prvku != klidu_ || odchylka > ODCHYLKA_US || odchylka < -ODCHYLKA_US)) chyba();
    } else if (sync_) {
      if (odchylka > ODCHYLKA_US || odchylka < -ODCHYLKA_US) { chyba(); return hotovo; }
      if (prvku == 2 && !pul_) pridej(0);
      else if (prvku == 1 && pul_) pridej(1);
      else if (prvku == 1) { pul_ = true; klidu_ = 1; }
      else chyba();
    }
    return hotovo;
  }
};
