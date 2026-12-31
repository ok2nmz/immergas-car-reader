// Nastavení teploty na termostatu CAR stisky + a −, řízené tím, co termostat sám hlásí na lince.
// Bez závislosti na Arduinu, zkouší se na PC proti modelu termostatu (tests/wemos/tlacitka.cpp).
//
// Spočítá potřebné stisky, pošle je v kuse a pak na lince jednou ověří výsledek. Co nesedí, dorovná.
// Změřeno 31. 12. 2026: stisk = 0,1 °C, linka hlásí po 0,2 °C jednou za 6,3 s a o stisku věděla za 4,2 až 6,5 s.
// Když se hodnota nehýbe, jde opačně nebo to trvá moc dlouho, skončí chybou a nic dál nemačká.
#pragma once
#include <stdint.h>

class Nastavovac {
 public:
  enum Stav : uint8_t { KLID, BEZI, HOTOVO, CHYBA };
  // Teploty jsou v pětinách °C, stejně jako na lince.
  static constexpr int CIL_MIN = 12 * 5, CIL_MAX = 23 * 5;  // dům nesmí zamrznout ani se přetápět
  static constexpr uint32_t STISK_MS = 200;     // 100 a 150 ms termostat často přehlédl
  static constexpr uint32_t MEZERA_MS = 500;    // změřeno: 50 z 50 stisků, s mezerou 300 už jen 6 z 10. Kondenzátor se mezitím z větší části vybije.
  static constexpr uint32_t USTALENI_MS = 6500; // starší údaj z linky o stisku nemusí vědět
  static constexpr uint32_t LIMIT_MS = 600000;
  static constexpr int STISKU_MAX = 150, DAVKA_MAX = 10, MARNYCH_MAX = 3;  // když termostat nereaguje, nejvýš 10 + 2 + 2 stisky
  static constexpr float KROK = 0.5f;           // pětiny °C na stisk
  static constexpr int ODCHYLKA_MAX = 3;        // 0,6 °C, o víc jeden stisk nezmění

  Stav stav = KLID;
  const char *duvod = "";
  int cil = 0, stisku = 0;

  bool spust(int c, uint32_t ted) {
    if (c < CIL_MIN || c > CIL_MAX) return false;
    if (stav == BEZI && c == cil) return true;  // opakovaný příkaz nesmí začínat znovu, jinak by se nikdy nezačalo
    cil = c;
    stisku = davka_ = zbyva_ = marnych_ = 0;
    krok_ = KROK;
    smer_ = 0;
    drzi_ = false;
    zacatek_ = ted;
    // Začít hned, jen po nedávných stiscích počkat na údaj, který o nich už ví.
    kdy_ = mackal_ && ted - stisk_ < 30000 ? stisk_ : ted - 30000;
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
      kdy_ = stisk_ = ted;
      if (!zbyva_) duvod = "overuji";  // vše odesláno, čeká se na údaj z linky
      return 0;
    }
    if (zbyva_) {
      if (ted - kdy_ < MEZERA_MS) return 0;
      if (stisku >= STISKU_MAX) return konec(CHYBA, "moc stisku");
      zbyva_--;
      stisku++;
      drzi_ = mackal_ = true;
      kdy_ = stisk_ = ted;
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
        int pres = (nastaveno - cil) * smer_;
        // Větší krok, než čekáme: buď je to vidět i přes zaokrouhlení linky, nebo stisky přejely cíl.
        if (zmena - 1 > davka_ * krok_ || (pres > 0 && zmena > davka_ * krok_)) krok_ = (float)zmena / davka_;
        if (pres > ODCHYLKA_MAX && davka_ == 1) return konec(CHYBA, "nastaveni mezitim nekdo zmenil");
        if (pres > 0 && davka_ == 1) return konec(HOTOVO, "nejblizsi mozna hodnota");
      }
    }
    int rozdil = cil - nastaveno;
    // Údaj z doby před příkazem nemusí vědět o ruční změně. „Hotovo“ bez stisku proto až podle čerstvého.
    if (!rozdil && !stisku && (int32_t)(casUdaje - zacatek_) < (int32_t)USTALENI_MS) return 0;
    if (!rozdil) return konec(HOTOVO, "");
    smer_ = rozdil > 0 ? 1 : -1;
    int kolik = (int)(rozdil * smer_ / krok_);
    if (marnych_ && kolik > 2) kolik = 2;  // nereaguje, zkoušet už jen opatrně
    duvod = "";
    davka_ = zbyva_ = kolik < 1 ? 1 : kolik > DAVKA_MAX ? DAVKA_MAX : kolik;
    pred_ = nastaveno;
    kdy_ = ted - MEZERA_MS;
    return 0;
  }

 private:
  int smer_ = 0, davka_ = 0, zbyva_ = 0, marnych_ = 0, pred_ = 0, rezim_ = -1;
  float krok_ = 0;
  bool drzi_ = false, mackal_ = false;
  uint32_t zacatek_ = 0, kdy_ = 0, stisk_ = 0;
  int konec(Stav s, const char *proc) {
    stav = s;
    duvod = proc;
    drzi_ = false;
    zbyva_ = 0;
    return 0;
  }
};
