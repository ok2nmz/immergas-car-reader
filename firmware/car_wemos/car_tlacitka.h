// Nastavení teploty na termostatu CAR stisky + a −, řízené tím, co termostat sám hlásí na lince.
// Bez závislosti na Arduinu, zkouší se na PC proti modelu termostatu (tests/wemos/tlacitka.cpp).
//
// Stiskne, počká na čerstvé nastavení z linky a podle něj pokračuje. Vynechaný stisk se tak sám opraví.
// Když se hodnota nehýbe, jde opačně nebo to trvá moc dlouho, skončí chybou a nic dál nemačká.
#pragma once
#include <stdint.h>

class Nastavovac {
 public:
  enum Stav : uint8_t { KLID, BEZI, HOTOVO, CHYBA };
  // Teploty jsou v pětinách °C, stejně jako na lince.
  static constexpr int CIL_MIN = 12 * 5, CIL_MAX = 23 * 5;  // dům nesmí zamrznout ani se přetápět
  static constexpr uint32_t STISK_MS = 200;     // ukončí ho program; kondenzátor u tranzistoru je pojistka pro zaseknutý výstup
  static constexpr uint32_t MEZERA_MS = 1600;   // než se kondenzátor vybije
  static constexpr uint32_t USTALENI_MS = 9000; // starší údaj z linky o stisku nemusí vědět; opatrně, dokud to nezměříme
  static constexpr uint32_t LIMIT_MS = 600000;
  static constexpr int STISKU_MAX = 80, DAVKA_MAX = 6, MARNYCH_MAX = 3;  // naslepo nejvýš 1 + 2 + 3 stisky
  static constexpr int ODCHYLKA_MAX = 3;        // 0,6 °C, o víc jeden stisk nezmění

  Stav stav = KLID;
  const char *duvod = "";
  int cil = 0, stisku = 0;

  bool spust(int c, uint32_t ted) {
    if (c < CIL_MIN || c > CIL_MAX) return false;
    if (stav == BEZI && c == cil) return true;  // opakovaný příkaz nesmí začínat znovu, jinak by se nikdy nezačalo
    cil = c;
    stisku = davka_ = zbyva_ = marnych_ = 0;
    krok_ = 0;
    smer_ = 0;
    drzi_ = false;
    zacatek_ = ted;
    kdy_ = ted;  // rozhodovat až podle údaje, který už ví o předchozích stiscích
    rezim_ = -1;
    duvod = "";
    stav = BEZI;
    return true;
  }

  void zastav(const char *proc) {
    if (stav == BEZI) konec(CHYBA, proc);
  }

  // Volat pořád. Vrací, které tlačítko má být stisknuté: 1 = plus, −1 = minus, 0 = žádné.
  int tik(uint32_t ted, bool plati, int nastaveno, uint32_t casUdaje, int rezim) {
    if (stav != BEZI) return 0;
    if (ted - zacatek_ > LIMIT_MS) return konec(CHYBA, "trva to moc dlouho");
    if (!plati) return konec(CHYBA, "termostat nehlasi nastaveni");
    if (rezim_ < 0) rezim_ = rezim;
    else if (rezim != rezim_) return konec(CHYBA, "termostat mezitim prepnul rezim");
    if (drzi_) {
      if (ted - kdy_ < STISK_MS) return smer_;
      drzi_ = false;
      kdy_ = ted;
      return 0;
    }
    if (zbyva_) {
      if (ted - kdy_ < MEZERA_MS) return 0;
      if (stisku >= STISKU_MAX) return konec(CHYBA, "moc stisku");
      zbyva_--;
      stisku++;
      drzi_ = true;
      kdy_ = ted;
      return smer_;
    }
    if ((int32_t)(casUdaje - kdy_) < (int32_t)USTALENI_MS) return 0;  // čekat na čerstvý údaj
    if (davka_) {
      int zmena = (nastaveno - pred_) * smer_;
      if (zmena < 0) return konec(CHYBA, "hodnota jde opacne, prohozena tlacitka?");
      if (!zmena) {
        if (++marnych_ >= MARNYCH_MAX) return konec(CHYBA, "termostat na stisky nereaguje");
      } else {
        marnych_ = 0;
        float k = (float)zmena / davka_;
        if (k > krok_) krok_ = k;  // vynechané stisky krok jen zmenšují, proto platí největší
        int pres = (nastaveno - cil) * smer_;
        if (pres > ODCHYLKA_MAX && davka_ == 1) return konec(CHYBA, "nastaveni mezitim nekdo zmenil");
        if (pres > 0 && davka_ == 1) return konec(HOTOVO, "nejblizsi mozna hodnota");
      }
    }
    int rozdil = cil - nastaveno;
    if (!rozdil) return konec(HOTOVO, "");
    smer_ = rozdil > 0 ? 1 : -1;
    int kolik = krok_ > 0 ? (int)(rozdil * smer_ / krok_) : 1;
    kolik += marnych_;  // jeden stisk může být menší, než linka rozliší (0,2 °C), nebo se ztratil
    davka_ = zbyva_ = kolik < 1 ? 1 : kolik > DAVKA_MAX ? DAVKA_MAX : kolik;
    pred_ = nastaveno;
    kdy_ = ted - MEZERA_MS;
    return 0;
  }

 private:
  int smer_ = 0, davka_ = 0, zbyva_ = 0, marnych_ = 0, pred_ = 0, rezim_ = -1;
  float krok_ = 0;
  bool drzi_ = false;
  uint32_t zacatek_ = 0, kdy_ = 0;
  int konec(Stav s, const char *proc) {
    stav = s;
    duvod = proc;
    drzi_ = false;
    zbyva_ = 0;
    return 0;
  }
};
