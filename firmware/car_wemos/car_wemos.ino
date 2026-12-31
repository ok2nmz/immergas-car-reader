// Pasivní čtení linky CAR (Immergas). Jen čte, na linku nic neposílá. Stejný program pro dvě desky:
//   WeMos D1 (ESP8266): vstup GPIO12, ESP32-C3 SuperMini: vstup GPIO3. Rozdíly desek jsou jen v deska.h.
//
// Zapojení (body viz docs/board-points.svg): bod 1 (GND desky CAR) -> GND. Bod 2 (výstup přijímače v CAR, v klidu 5 V)
// -> 10k -> vstup, ze vstupu 470k -> GND (vyzkoušeno; 220k by byl šetrnější, zatím jen spočítaný, viz README).
// Ani jeden čip nesnese 5 V přímo. Jiný bod se nepřipojuje.
// Vstup je po celou dobu jen vstup.
//
// První spuštění: připojit se telefonem k Wi-Fi "CAR-nastaveni" (heslo carbus25) a otevřít http://192.168.4.1
// Když se 5 minut nepřipojí (třeba překlep v hesle), síť CAR-nastaveni se zapne znovu.
// Potom http://car-cteni.local nebo adresa vypsaná na sériové lince (115200 Bd). Příkaz "smaz" zapomene Wi-Fi.
#include <EEPROM.h>
#include <time.h>
#include <math.h>
#include "deska.h"
#include "car_dekoder.h"
#include "car_tlacitka.h"

static const uint32_t PLATI_MS = 20000;    // starší hodnota se hlásí jako null

struct Hodnota {
  int v = 0;
  uint32_t t = 0;
  bool je = false;
  void set(int x, uint32_t kdy) { v = x; t = kdy; je = true; }
  void vycisti() { if (!plati()) je = false; }  // volat průběžně, jinak by hodnotu oživilo přetečení millis()
  bool plati() const { return je && millis() - t < PLATI_MS; }
};

static const uint16_t HISTORIE = 1200;     // asi 31 minut

struct Nastaveni { uint32_t znacka; char ssid[33], heslo[65], klic[33]; uint32_t soucet; };
static const uint32_t ZNACKA = 0x43415232;
static Nastaveni nast;

// ---- hrany z přerušení ----
static volatile uint32_t hranaT[HRAN];
static volatile uint8_t hranaL[HRAN];
static volatile uint16_t hlava = 0;
static volatile bool ztrata = false, hranaPosledni = true;  // hranaPosledni = naposledy zapsaná úroveň
static uint16_t pata = 0;

static void IRAM_ATTR naHranu() {
  uint16_t dalsi = (hlava + 1) % HRAN;
  if (dalsi == pata) { ztrata = true; return; }
  hranaT[hlava] = micros();
  hranaL[hlava] = hranaPosledni = urovenVstupu();
  hlava = dalsi;
}

// ---- stav ----
static Dekoder dek;
static Hodnota setpoint, mistnost, zada, rezim, voda, stav, pozadavek, tuv, b4, b5, b7;
static struct { uint32_t t; uint8_t b[7]; } hist[HISTORIE];
static uint16_t histN = 0, histKam = 0;
static uint32_t posledni = 0, ztrat = 0, klidOd = 0;  // časy v millis()
static bool zije = false, bylCyklus = false, jeKlid = false;
static WebovyServer web(80);
static Aktualizace aktualizace;
static bool nastavovani = false, apNouze = false;
static uint32_t restartV = 0;

static Nastavovac rizeni;  // mačká + a −, jen ESP32-C3

// ---- vypínání rádia ----
// Rádio je hlavní zdroj tepla a čtečka u termostatu ohřívá jeho čidlo. Kdo čte /api/state?usni=55, dovolí tím rádio
// po odpovědi na 55 s vypnout. Linka se čte dál. Bez usni se nevypíná nic, takže čtečka zůstane dostupná, i když se ptát přestane.
static const uint32_t DOSTUPNA = 120000;  // ms po startu a po otevření stránky, aby šla nahrát nová verze
static bool radioSpi = false, zahrato = false, bylBez = false, byloWeb = false;
static uint32_t spat = 0, spatOd = 0, usnulo = 0, bezUsni = 0, webOd = 0;  // spat = jak dlouho, 0 = nic nečeká
static bool wifiSpojeno = false;
static uint32_t odpojenoOd = 0, wifiVypis = 0;
static bool plnyVykon = false;  // rádio vysílá naplno, až když to slaběji nejde
static bool vypniHned = false;  // zkouška z /api/pad
static uint32_t vykonOd = 0;
static uint32_t wifiVypadku = 0, wifiNejdele = 0;  // pro hledání příčin: neplánovaná odpojení, nejdelší připojování v ms
static uint64_t spalo = 0;      // µs lehkého spánku při posledním vypnutí rádia
static uint32_t spalo100 = 0;   // totéž v procentech té doby

static void drzVzhuru() { byloWeb = true; webOd = millis(); }

static uint32_t smiSpat(long s) {
  if (s <= 0 || radioSpi || nastavovani || apNouze || restartV || !zahrato || rizeni.stav == Nastavovac::BEZI) return 0;
  if (byloWeb && millis() - webOd < DOSTUPNA) return 0;
  if (bylBez && millis() - bezUsni < 10000) return 0;  // čte i někdo, kdo o vypínání neví
  return s < 10 ? 10 : s > 120 ? 120 : s;
}
static volatile int duvod = 0;  // poslední důvod odpojení ze SDK

static bool linkaOk() { return zije && millis() - posledni < 5000; }

static void prijmi(const Cyklus &c) {
  // Stáří se počítá od poslední hrany na drátu, ne od zpracování: fronta mohla čekat.
  uint32_t kdy = millis() - (micros() - c.t) / 1000;
  posledni = kdy;
  bylCyklus = true;
  zije = millis() - kdy < 5000;
  hist[histKam].t = posledni;
  memcpy(hist[histKam].b, c.b, 7);
  histKam = (histKam + 1) % HISTORIE;
  if (histN < HISTORIE) histN++;
  rezim.set(c.rezim(), kdy);
  if (c.znamy()) {
    zada.set(c.topi(), kdy);
    // Bajt 1 střídá nastavení teplé vody (87 a víc) a požadavek na topnou vodu (nejvýš 54). Se kterým druhem jde které,
    // se mění se zapnutím CAR, proto se rozlišují velikostí.
    (c.b[0] >= 75 ? tuv : pozadavek).set(c.b[0], kdy);
    if (c.druh() == 0) mistnost.set(c.b[1], kdy);
    if (c.druh() == 1) setpoint.set(c.b[1], kdy);
  } else {
    for (Hodnota *h : {&zada, &setpoint, &mistnost, &pozadavek, &tuv}) h->je = false;
  }
  b4.set(c.b[3], kdy);
  b5.set(c.b[4], kdy);
  b7.set(c.b[6], kdy);
  voda.set(c.voda(), kdy);
  stav.set(c.stav(), kdy);
  if (c.stav() != 0) jeKlid = false;
  else if (!jeKlid) { jeKlid = true; klidOd = kdy; }
  Serial.printf("%u  %02X %02X %02X  %02X %02X %02X %02X  voda=%u stav=%u\n", (unsigned)(posledni / 1000),
                c.b[0], c.b[1], c.b[2], c.b[3], c.b[4], c.b[5], c.b[6], c.voda(), c.stav());
}

static void ctiLinku() {
  Cyklus c;
  if (ztrata) {
    noInterrupts();
    pata = hlava;
    ztrata = false;
    interrupts();
    ztrat++;
    dek.zacni(micros(), urovenVstupu());
  }
  while (pata != hlava) {
    if (dek.hrana(hranaT[pata], hranaL[pata], c)) prijmi(c);
    pata = (pata + 1) % HRAN;
  }
  // Čas se bere až po vyprázdnění fronty; hrana, která přišla mezitím, se zpracuje příště.
  uint32_t t = micros();
  if (pata == hlava && dek.cas(t, c)) prijmi(c);
}

// Co přestalo platit, zůstane neplatné, i když millis() po 49 dnech přeteče.
static void hlidejStari() {
  for (Hodnota *h : {&setpoint, &mistnost, &zada, &rezim, &voda, &stav, &pozadavek, &tuv, &b4, &b5, &b7}) h->vycisti();
  if (!linkaOk()) zije = jeKlid = false;
  if (millis() - posledni > 86400000UL) bylCyklus = false;
}

// ---- web ----
static char json[1200];
static size_t jsonN = 0;
static void pis(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void pis(const char *f, ...) {
  va_list a;
  va_start(a, f);
  int n = vsnprintf(json + jsonN, sizeof json - jsonN, f, a);
  va_end(a);
  if (n > 0) jsonN += n;  // přetečení se pozná podle jsonN >= sizeof json
  if (jsonN > sizeof json) jsonN = sizeof json;
}
static void cislo(const char *jm, const Hodnota &h) { h.plati() ? pis(",\"%s\":%d", jm, h.v) : pis(",\"%s\":null", jm); }
static void desetiny(const char *jm, bool plati, int d) {
  plati ? pis(",\"%s\":%s%d.%d", jm, d < 0 ? "-" : "", abs(d) / 10, abs(d) % 10) : pis(",\"%s\":null", jm);
}
static void petiny(const char *jm, const Hodnota &h) { h.plati() ? pis(",\"%s\":%d.%d", jm, h.v / 5, h.v % 5 * 2) : pis(",\"%s\":null", jm); }

static String cas(uint32_t ms) {  // millis -> místní čas, prázdné bez NTP
  time_t ted = time(nullptr);
  if (ted < 1700000000) return "";
  ted -= (millis() - ms) / 1000;
  char s[24];
  strftime(s, sizeof s, "%Y-%m-%d %H:%M:%S", localtime(&ted));
  return s;
}

static void poslijJson(int kod) {
  if (jsonN >= sizeof json) { web.send(500, "text/plain", "json"); return; }
  web.sendHeader("Cache-Control", "no-store");
  web.send(kod, "application/json", json);
}

static void pisRizeni() {
  static const char *const JAK[] = {"klid", "bezi", "hotovo", "chyba"};
  if (!MA_TLACITKA || !nast.klic[0]) { pis("\"rizeni\":null"); return; }
  pis("\"rizeni\":\"%s\",\"rizeni_duvod\":\"%s\",\"stisku\":%d", JAK[rizeni.stav], rizeni.duvod, rizeni.stisku);
  rizeni.stav == Nastavovac::KLID ? pis(",\"cil_c\":null") : pis(",\"cil_c\":%.1f", rizeni.cil / 5.0);
}

// POST /api/setpoint?c=20.4 nebo ?stop=1, jméno car a heslo pro nahrávání, hlavička X-CAR: 1 (cizí stránka ji poslat neumí).
static void webSetpoint() {
  if (!MA_TLACITKA) { web.send(501, "text/plain", "jen ESP32-C3 s tlacitky"); return; }
  if (!nast.klic[0]) { web.send(403, "text/plain", "nejdriv nastav heslo pro nahravani"); return; }
  if (!web.authenticate("car", nast.klic)) { web.requestAuthentication(); return; }
  if (!(web.header("X-CAR") == "1")) { web.send(403, "text/plain", "chybi hlavicka X-CAR: 1"); return; }
  if (web.hasArg("stop")) rizeni.zastav("zruseno");
  else {
    String c = web.arg("c");
    char *konec = nullptr;
    double x = strtod(c.c_str(), &konec);
    if (!c.length() || *konec || !(x >= 0 && x <= 50) || !rizeni.spust((int)lround(x * 5), millis())) {
      web.send(400, "text/plain; charset=utf-8", "Čekám c = 12 až 23 °C, třeba c=20.4");
      return;
    }
  }
  jsonN = 0;
  pis("{");
  pisRizeni();
  pis("}");
  poslijJson(202);
}

// GET /api/pad: proč se deska naposledy zhroutila, s heslem pro nahrávání. ?spat=1 zkušebně zapne spánek celého čipu.
static void webPad() {
  if (!nast.klic[0]) { web.send(403, "text/plain", "nejdriv nastav heslo pro nahravani"); return; }
  if (!web.authenticate("car", nast.klic)) { web.requestAuthentication(); return; }
  if (web.hasArg("spat") && web.header("X-CAR") == "1") spatCely = web.arg("spat") == "1";
  // Zkouška jednoho vypnutí Wi-Fi bez ohledu na to, kdo zrovna čte.
  if (web.hasArg("vypni") && web.header("X-CAR") == "1" && !radioSpi && rizeni.stav != Nastavovac::BEZI) {
    long s = web.arg("vypni").toInt();
    spat = (s < 5 ? 5 : s > 60 ? 60 : s) * 1000;
    spatOd = millis();
    vypniHned = true;
  }
  web.send(200, "text/plain; charset=utf-8", String(spatCely ? "spanek cipu zapnuty\n" : "spanek cipu vypnuty\n") + zaznamPadu());
}

static void webStav() {
  jsonN = 0;
  uint32_t usni = 0;
  if (web.hasArg("usni")) usni = smiSpat(web.arg("usni").toInt());
  else { bylBez = true; bezUsni = millis(); }
  web.client().setNoDelay(true);  // celá odpověď musí odejít dřív, než se rádio vypne
  pis("{\"cas\":\"%s\",\"uptime_s\":%u,\"linka_ok\":%s", cas(millis()).c_str(), (unsigned)(cas64() / 1000000),
      linkaOk() ? "true" : "false");
  if (bylCyklus) {
    const uint8_t *z = hist[(histKam + HISTORIE - 1) % HISTORIE].b;
    pis(",\"stari_ms\":%u", (unsigned)(millis() - posledni));
    if (stav.plati()) pis(",\"zprava\":\"%02X %02X %02X %02X %02X %02X %02X\"", z[0], z[1], z[2], z[3], z[4], z[5], z[6]);
    else pis(",\"zprava\":null");
  } else pis(",\"stari_ms\":null,\"zprava\":null");
  if (!stav.plati()) pis(",\"stav_kotle\":null");
  else pis(",\"stav_kotle\":\"%s\"", stav.v == 0 ? "klid" : stav.v == 1 ? "asi bojler" : stav.v == 2 ? "topeni" : "neznamy");
  // Jak dlouho bez přerušení trvá klid při živé lince.
  linkaOk() && jeKlid ? pis(",\"klid_s\":%u", (unsigned)((millis() - klidOd) / 1000)) : pis(",\"klid_s\":null");
  zada.plati() ? pis(",\"car_zada_topeni\":%s", zada.v ? "true" : "false") : pis(",\"car_zada_topeni\":null");
  if (rezim.plati() && (rezim.v == 1 || rezim.v == 2)) pis(",\"rezim\":\"%s\"", rezim.v == 1 ? "slunicko" : "mesicek");
  else pis(",\"rezim\":null");
  cislo("rezim_raw", rezim);
  petiny("setpoint_c", setpoint);
  petiny("mistnost_c", mistnost);
  cislo("topna_voda_raw", voda);
  // Převody ověřené na displeji jednoho CAR na 0,1 °C: voda asi 26 až 47 °C, venku dvě sousední hodnoty. Jinde dopočteno.
  desetiny("topna_voda_c", voda.plati(), voda.v - 50);
  // Horní bity b5 jsme neviděli jinak než nulové. Kdyby něco znamenaly, teplotu radši nehádat.
  desetiny("venku_c", b4.plati() && b5.plati() && b5.v <= 3 && b5.v * 256 + b4.v <= 1000 && b5.v * 256 + b4.v > 0, b5.v * 256 + b4.v - 400);
  voda.plati() ? pis(",\"topna_voda_odhad_c\":%.0f", (voda.v - 50) / 10.0) : pis(",\"topna_voda_odhad_c\":null");  // starší název, zaokrouhleno
  cislo("pozadavek_raw", pozadavek);
  cislo("tuv_raw", tuv);
  // Přímka z pěti poloh kolečka (35, 45, 50, 55, 60 °C na displeji CAR), chyba do 1 °C.
  tuv.plati() && tuv.v >= 84 && tuv.v <= 130 ? pis(",\"tuv_nastaveno_c\":%.0f", tuv.v * 0.63 - 20.1) : pis(",\"tuv_nastaveno_c\":null");
  cislo("stav_raw", stav);
  cislo("b4", b4);
  cislo("b5", b5);
  cislo("b7", b7);
  pis(",\"cyklu\":%u,\"chyb\":%u,\"zakmitu\":%u,\"ztrat\":%u,\"uroven\":%u,\"rssi\":%d,\"pamet\":%u,\"usni_s\":%u,\"spanek_pct\":%u,\"plny_vykon\":%s,",
      (unsigned)dek.cyklu, (unsigned)dek.chyb, (unsigned)dek.zakmitu, (unsigned)ztrat, (unsigned)(urovenVstupu()),
      (int)WiFi.RSSI(), (unsigned)ESP.getFreeHeap(), (unsigned)usni, (unsigned)spalo100, plnyVykon ? "true" : "false");
  pis("\"wifi_vypadku\":%u,\"wifi_nejdele_s\":%u,\"wifi_duvod\":%d,\"start\":%d,", (unsigned)wifiVypadku, (unsigned)(wifiNejdele / 1000), duvod, duvodStartu());
  pisRizeni();
  pis("}");
  poslijJson(200);
  if (!radioSpi && !vypniHned) {
    spat = usni * 1000;
    spatOd = millis();
  }
}

static void webHistorie() {
  web.client().setTimeout(1500);  // pomalý klient nesmí zdržet čtení linky
  uint16_t n = histN, od = (histKam + HISTORIE - histN) % HISTORIE;
  // ?od=<uptime_s>: jen novější řádky, ať se po probuzení rádia nestahuje celá půlhodina
  double odCasu = web.hasArg("od") ? atof(web.arg("od").c_str()) * 1000 + 50 : -1;
  web.setContentLength(CONTENT_LENGTH_UNKNOWN);
  web.send(200, "text/csv", "cas,uptime_s,b1,b2,b3,b4,b5,b6,b7,voda_raw,stav\n");
  String s;
  for (uint16_t i = 0; i < n; i++) {
    const auto &h = hist[(od + i) % HISTORIE];
    uint64_t up = cas64() / 1000 - (uint32_t)(millis() - h.t);
    if (up <= odCasu) continue;
    Cyklus c;
    memcpy(c.b, h.b, 7);
    char r[96];
    snprintf(r, sizeof r, "%s,%.1f,%02X,%02X,%02X,%02X,%02X,%02X,%02X,%u,%u\n", cas(h.t).c_str(), up / 1000.0,
             c.b[0], c.b[1], c.b[2], c.b[3], c.b[4], c.b[5], c.b[6], c.voda(), c.stav());
    s += r;
    if (s.length() > 1000) {
      uint32_t zac = millis();
      web.sendContent(s);
      s = "";
      if (!web.client().connected() || millis() - zac > 1500) { web.client().stop(); return; }
      ctiLinku();
      hlidejStari();
    }
  }
  if (s.length()) web.sendContent(s);
  web.sendContent("");
  spatOd = millis();  // případné vypnutí rádia počká i na konec téhle odpovědi
}

static const char STRANKA[] PROGMEM = R"html(<!DOCTYPE html><html lang="cs"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>CAR čtení</title><link rel="alternate" type="application/json" href="/api/state">
<style>body{font:17px/1.4 system-ui;margin:20px auto;max-width:34rem;padding:0 16px;background:#111;color:#eee}
h1{margin:0 0 4px}h2{margin:32px 0 6px;font-size:1.25rem}p{margin:6px 0}a{color:#7cf}
#v{font-size:2.6rem;font-weight:700;line-height:1.1}table{width:100%;border-collapse:collapse}td,th{padding:7px 0;border-top:1px solid #444;text-align:left;font-weight:400}
#t td+td,#m td:nth-child(3){text-align:right}#z{color:#7d9}#z.x{color:#fb7}.s{color:#aaa;font-size:.9rem}
.k,dt{font-family:ui-monospace,monospace}dt{color:#fb7;margin-top:10px}dd{margin:0}svg{width:100%;height:110px;display:block;background:#1a1a1a}
.b{white-space:nowrap;padding-left:14px}.b i{display:inline-block;width:17px;margin-right:2px;text-align:center;font-style:normal;font-family:ui-monospace,monospace;background:#2a2a2a;color:#888}
.b i.j{background:#2b6b80;color:#fff}.b i.n{outline:2px solid #fb7}.b i:nth-child(4){margin-right:9px}
#o button{font:inherit;font-size:1.6rem;width:64px;height:56px;border:0;border-radius:10px;background:#2b6b80;color:#fff}#o button:disabled{opacity:.35}
#o #ox{font-size:1rem;width:auto;height:auto;padding:8px 14px}#oc{display:inline-block;min-width:8.5rem;text-align:center;font-size:2rem}
@media(max-width:430px){.b i{width:13px;font-size:.85rem}}</style>
<h1>CAR čtení</h1><p id="z">Načítám…</p>
<div id="o" hidden><p class="s">Nastavená teplota v místnosti</p><button id="om" aria-label="Ubrat">−</button><b id="oc">–</b><button id="op" aria-label="Přidat">+</button>
<p id="os" class="s"></p><button id="ox" hidden>Zrušit</button></div>
<p class="s">Topná voda</p><div id="v">–</div><svg id="g1"></svg><p class="s">Pruh dole: oranžová = topení, modrá = ohřev bojleru</p>
<table id="t"></table>
<h2>Teplota v místnosti</h2><svg id="g2"></svg><p class="s">Zelená = v místnosti, žlutá = nastaveno</p>
<h2>Venku</h2><svg id="g3"></svg>
<h2>Poslední zpráva</h2><p class="k" id="h">–</p><table id="m"></table>
<p class="s">Bajty 1 až 3 vysílá termostat, 4 až 7 kotel. Orámované bity se změnily proti minulé zprávě stejného druhu, rámeček drží 15 s.</p>
<h2>Pro integraci</h2>
<p>HTML neparsuj, stejná data jsou jako JSON: <a href="/api/state">/api/state</a> (GET, bez hesla, stačí číst jednou za 2 až 10 s).
Poslední půlhodina po zprávách jako CSV: <a href="/api/historie">/api/historie</a>.</p>
<p>Zařízení linku mezi termostatem CAR a kotlem Immergas jen poslouchá, nic na ni nevysílá. Verze s ESP32-C3 umí navíc mačkat na termostatu + a −.</p>
<dl><dt>linka_ok</dt><dd>true = platná zpráva přišla v posledních 5 s. Při false ostatním hodnotám nevěř.</dd>
<dt>null</dt><dd>Hodnota není známá nebo je starší než 20 s. Není to nula.</dd>
<dt>stari_ms, zprava</dt><dd>Jak dlouho je to od konce poslední platné zprávy a její bajty hexadecimálně. Zpráva chodí každých 1567 ms.</dd>
<dt>stav_kotle</dt><dd>klid, topeni, asi bojler (ohřev bojleru, ověřeno), neznamy. Plamen hořáku linka neukazuje.</dd>
<dt>klid_s</dt><dd>Kolik sekund je kotel bez přerušení v klidu, jinak null.</dd>
<dt>car_zada_topeni</dt><dd>Požadavek termostatu. Stav kotle se mění asi o 2 s později.</dd>
<dt>rezim, rezim_raw</dt><dd>Režim termostatu: mesicek (2) nebo slunicko (1). Obojí je pravděpodobné, na displeji neověřené. Jiné číslo = neznámý režim, pak jsou null i hodnoty z termostatu.</dd>
<dt>setpoint_c, mistnost_c</dt><dd>Nastavená a změřená teplota v místnosti ve °C.</dd>
<dt>topna_voda_c, venku_c</dt><dd>Topná voda a venkovní čidlo kotle, krok 0,1 °C. S displejem termostatu ověřeno pro vodu asi 26 až 47 °C a dvě sousední venkovní hodnoty, jinde dopočteno. topna_voda_raw je totéž jako číslo z linky, topna_voda_odhad_c zaokrouhlený starší název.</dd>
<dt>tuv_nastaveno_c</dt><dd>Teplá voda nastavená na termostatu, přesnost 1 °C, mimo 33 až 62 °C null. Teplota v bojleru to není, tu linka neukazuje.</dd>
<dt>pozadavek_raw, tuv_raw</dt><dd>Surová čísla z termostatu, nejsou to °C.</dd>
<dt>usni_s</dt><dd>/api/state?usni=55 dovolí čtečce po odpovědi vypnout na 55 s Wi-Fi (10 až 120 s), aby nehřála termostat. Tady je, na jak dlouho ji opravdu vypne. 0 = nevypne, třeba 2 minuty po otevření téhle stránky.</dd>
<dt>rizeni, cil_c, stisku</dt><dd>Dálkové nastavení teploty tlačítky + a − (jen ESP32-C3): klid, bezi, hotovo nebo chyba, důvod je v rizeni_duvod (při bezi: overuji = stisky odeslané, čeká se na potvrzení). POST /api/setpoint?c=20.4 (12 až 23 °C), zrušení ?stop=1, jméno car, heslo pro nahrávání a hlavička X-CAR: 1. Termostat drží hodnotu do dalšího přepnutí programu.</dd>
<dt>plny_vykon</dt><dd>true = Wi-Fi vysílá naplno, protože se slaběji nepřipojila (jen ESP32-C3).</dd>
<dt>wifi_vypadku, wifi_nejdele_s, wifi_duvod, start</dt><dd>Od startu: kolikrát Wi-Fi sama spadla, nejdelší připojování, číslo posledního důvodu odpojení a důvod startu podle čipu (ESP32: 1 = zapnutí, 3 = program, 9 = pokles napětí).</dd>
<dt>spanek_pct</dt><dd>Kolik procent z posledního vypnutí Wi-Fi spal celý čip. Umí to jen ESP32-C3, jinak 0. Teď je spánek čipu vypnutý, protože desku restartoval, proto 0.</dd>
<dt>/api/historie?od=…</dt><dd>Jen řádky s uptime_s větším než zadané číslo. Po restartu čtečky začíná uptime_s od nuly.</dd>
<dt>b4, b5, b7, stav_raw</dt><dd>Bajty kotle. Horní bity b5 a b7 a kód poruchy zatím neznáme.</dd></dl>
<script>
const $=i=>document.getElementById(i),P=[['Venku','venku_c',' °C'],['Kotel','stav_kotle',''],['Klid trvá','klid_s',' s'],
['Termostat chce topit','car_zada_topeni',''],['Režim termostatu','rezim',''],['Nastaveno','setpoint_c',' °C'],['V místnosti','mistnost_c',' °C'],['Požadavek na vodu, surově','pozadavek_raw',''],
['Teplá voda, nastaveno','tuv_nastaveno_c',' °C'],['Čas','cas',''],['Zpráv / chyb / ztrát','c','']],
N=['teplá voda / požadavek','místnost / setpoint','druh, režim a topení','venku, spodek','venku, vršek','topná voda, spodek','stav a vršek vody'];
let C=null,cekani=0,hlaska='',hlasOd=0,T0=0,D=null,cyk=-1,min={},kdy={},V=[],M=[],S=[],O=[];
function bajty(z){const b=z.split(' ').map(x=>parseInt(x,16)),d=b[2]&3,o=min[d],ted=Date.now();min[d]=b;$('h').textContent=z;
const t=$('m');t.textContent='';b.forEach((x,i)=>{const r=t.insertRow();r.insertCell().textContent=(i+1)+'  '+N[i];const h=r.insertCell();h.className='k';h.textContent=z.split(' ')[i];
r.insertCell().textContent=x;const c=r.insertCell();c.className='b';for(let k=7;k>=0;k--){const e=document.createElement('i'),v=x>>k&1,q=(i<2?d:'')+'_'+i+'_'+k;
if(o&&(o[i]>>k&1)!=v)kdy[q]=ted;e.textContent=v;e.className=(v?'j':'')+(ted-(kdy[q]||0)<15000?' n':'');c.append(e)}});return b}
function pridej(t,b){if(V.length&&t<V[V.length-1][0]-5)V=[],M=[],S=[],O=[];V.push([t,((b[6]&3)*256+b[5]-50)/10,b[6]>>2]);if(b[4]<4&&b[4]+b[3])O.push([t,(b[4]*256+b[3]-400)/10]);
if([100,104].includes(b[2]&236)){if((b[2]&3)==0)M.push([t,b[1]/5]);if((b[2]&3)==1)S.push([t,b[1]/5])}
for(const a of[V,M,S,O])while(a.length&&a[0][0]<t-1860)a.shift()}
function graf(id,rady,okraj,pruh){const g=$(id),w=g.clientWidth||300,h=110,a=rady.flatMap(r=>r[0]);g.textContent='';if(a.length<2)return;
const e=(n,o,x)=>{const y=document.createElementNS('http://www.w3.org/2000/svg',n);for(const k in o)y.setAttribute(k,o[k]);if(x!=null)y.textContent=x;g.append(y)};
let lo=Math.min(...a.map(p=>p[1])),hi=Math.max(...a.map(p=>p[1]));const st=(lo+hi)/2,r=Math.max(hi-lo,okraj)/2;lo=st-r;hi=st+r;
const t1=Math.max(D?D.uptime_s:0,...a.map(p=>p[0])),t0=Math.min(...a.map(p=>p[0]),t1-60),X=t=>(t-t0)/(t1-t0)*(w-50),Y=v=>8+(hi-v)/(hi-lo)*(h-(pruh?28:20));
if(pruh)rady[0][0].forEach((p,i,q)=>{if(p[2]&&q[i+1]&&q[i+1][0]-p[0]<30)e('rect',{x:X(p[0]),y:h-6,width:Math.max(1,X(q[i+1][0])-X(p[0])+.5),height:6,fill:p[2]==2?'#f93':p[2]==1?'#39f':'#f5f'})});
for(const[p,b]of rady){let c='',u=null;for(const q of p){c+=(u==null||q[0]-u>30?'M':'L')+X(q[0]).toFixed(1)+' '+Y(q[1]).toFixed(1);u=q[0]}e('path',{d:c,fill:'none',stroke:b,'stroke-width':2})}
const f=v=>v.toFixed(1);e('text',{x:w-46,y:14,fill:'#aaa','font-size':12},f(hi));e('text',{x:w-46,y:h-14,fill:'#aaa','font-size':12},f(lo));
e('text',{x:4,y:h-(pruh?10:4),fill:'#aaa','font-size':12},'před '+Math.round((t1-t0)/60)+' min')}
function kresli(){graf('g1',[[V,'#7cf']],2,1);graf('g3',[[O,'#c9f']],1,0);graf('g2',[[S,'#ec5'],[M,'#7d9']],1,0)}
function stari(){const z=$('z');if(!D)return;const m=D.stari_ms==null?null:Math.round(D.stari_ms+performance.now()-T0);z.className=D.linka_ok&&m<5000?'':'x';
z.textContent=(D.linka_ok&&m<5000?'Linka v pořádku. ':'Žádná platná data z linky. Úroveň na vstupu: '+D.uroven+'. ')+(m==null?'':'Poslední zpráva před '+(m<10000?m+' ms':Math.round(m/1000)+' s')+'.')}
// Nastavená teplota: kliknutí jen mění cíl C, pošle se až po chvilce klidu. Na jméno a heslo se zeptá sám prohlížeč.
const rekni=x=>{hlaska=x;hlasOd=Date.now()},st=x=>x==null?'–':x.toFixed(1).replace('.',',')+' °C';
function ovladani(){if(Date.now()-hlasOd>8000)hlaska='';const d=D,z=!d||!d.linka_ok||d.setpoint_c==null;if(d)$('o').hidden=d.rizeni==null;
const b=d&&d.rizeni=='bezi';$('om').disabled=$('op').disabled=z;$('ox').hidden=!b;$('oc').textContent=d?st(C!=null?C:b?d.cil_c:d.setpoint_c):'–';
$('os').textContent=!d?'':hlaska||(z?'Bez platných dat z linky nejde nastavovat.':C!=null?'Za chvilku pošlu…':b?(d.rizeni_duvod=='overuji'?'Odesláno, čekám na potvrzení z termostatu…':'Nastavuji, na termostatu je teď '+st(d.setpoint_c)+'…'):
d.rizeni_duvod=='zruseno'?'Zrušeno.':d.rizeni=='chyba'?'Nepovedlo se nastavit '+st(d.cil_c)+': '+d.rizeni_duvod:d.rizeni=='hotovo'&&d.rizeni_duvod?'Hotovo, '+d.rizeni_duvod+'.':'Platí do dalšího přepnutí programu na termostatu.')}
function zmen(s){if(!D||D.setpoint_c==null)return;const n=Math.round(((C!=null?C:D.rizeni=='bezi'?D.cil_c:D.setpoint_c)+s*.2)*5)/5;
if(n<12||n>23)rekni('Na dálku jde nastavit jen 12 až 23 °C.');else{hlaska='';C=n;clearTimeout(cekani);const od=Date.now();
// Uspaný telefon nebo výpadek: starý klik se už neposílá.
cekani=setTimeout(()=>{if(D&&D.linka_ok&&D.setpoint_c!=null&&performance.now()-T0<6000&&Date.now()-od<5000)return posli('c='+n.toFixed(1));C=null;rekni('Neodesláno, zkus to znovu.');ovladani()},1500)}ovladani()}
async function posli(q){const c=C;try{const r=await fetch('/api/setpoint?'+q,{method:'POST',headers:{'X-CAR':'1'},signal:AbortSignal.timeout(60000)});
if(r.status==202){hlaska='';if(D)Object.assign(D,await r.json())}else rekni(r.status==401?'Bez správného hesla nejde nastavovat. Jméno je car, heslo to pro nahrávání.':await r.text())}
catch(e){rekni('Čtečka neodpověděla, zkus to znovu.')}if(C==c)C=null;ovladani()}
$('om').onclick=()=>zmen(-1);$('op').onclick=()=>zmen(1);$('ox').onclick=()=>{clearTimeout(cekani);C=null;posli('stop=1')};
async function f(){try{const d=await(await fetch('/api/state',{signal:AbortSignal.timeout(4000)})).json();D=d;T0=performance.now();
d.c=[d.cyklu,d.chyb,d.ztrat].join(' / ');$('v').textContent=d.topna_voda_c==null?'–':d.topna_voda_c.toFixed(1)+' °C';
const t=$('t');t.textContent='';for(const[n,k,u]of P){const r=t.insertRow();r.insertCell().textContent=n;
let v=d[k];if(v=='asi bojler')v='ohřev bojleru';if(v===true)v='ano';if(v===false)v='ne';r.insertCell().textContent=v==null||v===''?'–':v+u}
if(d.linka_ok&&d.zprava&&d.cyklu!=cyk){cyk=d.cyklu;pridej(d.uptime_s-d.stari_ms/1000,bajty(d.zprava))}kresli();
if(!d.linka_ok){$('h').textContent='–';$('m').textContent=''}stari();ovladani()}
catch(e){D=null;$('z').className='x';$('z').textContent='Čtečka neodpovídá';$('v').textContent='–';$('t').textContent='';$('h').textContent='–';$('m').textContent='';ovladani()}setTimeout(f,1000)}
setInterval(stari,100);
fetch('/api/historie').then(r=>r.text()).then(x=>{const l=x.trim().split('\n').slice(1).map(r=>r.split(','));const n=[V,M,S];V=[];M=[];S=[];O=[];
for(const r of l)if(r.length==11)pridej(+r[1],r.slice(2,9).map(y=>parseInt(y,16)));kresli()}).catch(()=>{}).finally(f)</script></html>)html";

static const char FORMULAR[] PROGMEM = R"html(<!DOCTYPE html><html lang="cs"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Nastavení</title>
<style>body{font:18px/1.4 system-ui;margin:20px;max-width:26rem}input,button{font:inherit;width:100%;padding:10px;margin:4px 0 16px;box-sizing:border-box}</style>
<h1>Nastavení Wi-Fi</h1><form method="post" action="/nastav"><label>Název sítě (2,4 GHz)<input name="ssid" maxlength="32" required></label>
<label>Heslo sítě<input name="heslo" type="password" maxlength="63"></label>
<label>Heslo pro nahrání nového programu přes Wi-Fi (nepovinné, aspoň 8 znaků)<input name="klic" type="password" maxlength="32"></label>
<button>Uložit</button></form></html>)html";

static uint32_t soucet() {  // FNV-1a přes vše kromě součtu
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < offsetof(Nastaveni, soucet); i++) h = (h ^ ((const uint8_t *)&nast)[i]) * 16777619u;
  return h;
}

static bool uloz() {
  nast.soucet = soucet();
  EEPROM.put(0, nast);
  return EEPROM.commit();
}

// Nastavení jde měnit jen přes vlastní síť čtečky, ne ze sítě, ke které je připojená.
static bool pres_ap() { return (nastavovani || apNouze) && web.client().localIP() == WiFi.softAPIP(); }

static void webHlavni() { drzVzhuru(); web.send_P(200, "text/html", pres_ap() ? FORMULAR : STRANKA); }

static void webNastav() {
  if (!pres_ap()) { web.send(403, "text/plain", "jen pres CAR-nastaveni"); return; }
  // Heslo nouzové sítě je veřejné, proto se už nastavená čtečka brání vlastním heslem. Zapomenuté smaže jen USB (smaz).
  if (apNouze && nast.klic[0] && !web.authenticate("car", nast.klic)) { web.requestAuthentication(); return; }
  String s = web.arg("ssid"), h = web.arg("heslo"), k = web.arg("klic");
  if (!s.length() || s.length() > 32 || h.length() > 63 || k.length() > 32 || (k.length() && k.length() < 8)) {
    web.send(400, "text/plain; charset=utf-8", "Neplatné údaje. Heslo pro nahrávání musí mít aspoň 8 znaků, nebo zůstat prázdné.");
    return;
  }
  memset(&nast, 0, sizeof nast);
  nast.znacka = ZNACKA;
  strcpy(nast.ssid, s.c_str());
  strcpy(nast.heslo, h.c_str());
  strcpy(nast.klic, k.c_str());
  if (!uloz()) { web.send(500, "text/plain; charset=utf-8", "Uložení se nepovedlo, zkus to znovu."); return; }
  web.send(200, "text/plain; charset=utf-8", "Uloženo. Čtečka se restartuje a připojí. Potom otevři http://car-cteni.local");
  restartV = millis() + 1500;
}

static void konzole() {
  static String r;
  while (Serial.available()) {
    char z = Serial.read();
    if (z != '\n' && z != '\r') { if (r.length() < 20) r += z; continue; }
    if (r == "smaz") {
      memset(&nast, 0, sizeof nast);
      uloz();
      Serial.println("Wi-Fi zapomenuta, restartuji.");
      restartV = millis() + 200;
    }
    r = "";
  }
}

void setup() {
  stopaZacni();
  pinMode(VSTUP, INPUT);  // nikdy OUTPUT, nikdy INPUT_PULLUP
  pripravTlacitka();
  setriEnergii();
  zacniSerial();
  Serial.println("\nCAR cteni, " DESKA ", jen prijem");
  hranaPosledni = urovenVstupu();
  dek.zacni(micros(), hranaPosledni);
  attachInterrupt(digitalPinToInterrupt(VSTUP), naHranu, CHANGE);

  EEPROM.begin(sizeof nast);
  EEPROM.get(0, nast);
  WiFi.persistent(false);
  nastavovani = nast.znacka != ZNACKA || nast.soucet != soucet() || !nast.ssid[0];
  if (nastavovani) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("CAR-nastaveni", "carbus25");
    vykonRadia(false);
    Serial.println("Nastaveni: Wi-Fi CAR-nastaveni, heslo carbus25, http://192.168.4.1");
  } else {
    jmenoVSiti("car-cteni");
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    uspavejRadio();
    hledejVsude(true);
    hlasOdpojeni([](int d) { duvod = d; });
    WiFi.begin(nast.ssid, nast.heslo);
    vykonRadia(false);
    casZInternetu("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org");
    if (nast.klic[0]) aktualizace.setup(&web, "/update", "car", nast.klic);
    priUpdate(web, drzVzhuru);
  }
  web.on("/", HTTP_GET, webHlavni);
  web.on("/nastav", HTTP_POST, webNastav);
  web.on("/api/state", HTTP_GET, webStav);
  web.on("/api/historie", HTTP_GET, webHistorie);
  web.on("/api/setpoint", HTTP_POST, webSetpoint);
  web.on("/api/pad", HTTP_GET, webPad);
  chciHlavicku(web);
  web.begin();
}

// ---- diagnostika Wi-Fi na sériové lince, heslo se nikdy nevypisuje ----

static const char *duvodText(int d) {
  switch (d) {
    case 0: return "zatim nic, zkousi se pripojit";
    case 2: case 202: return "prihlaseni odmitnuto, nejspis spatne heslo nebo zabezpeceni";
    case 15: case 204: return "nedokonceno overeni hesla, nejspis spatne heslo";
    case 200: return "ztracen signal";
    case 201: return "sit s timhle nazvem nenalezena";
  }
  return "jiny duvod, cislo podle SDK cipu";
}

static void vypisWifi() {
  Serial.printf("Wi-Fi: sit \"%s\" (%u znaku), heslo %s, stav %d, duvod %d: %s\n", nast.ssid, (unsigned)strlen(nast.ssid),
                nast.heslo[0] ? "zadano" : "PRAZDNE", (int)WiFi.status(), (int)duvod, duvodText(duvod));
}

// Jednou po startu, když se nedaří: je síť vůbec v dosahu a nejsou jen zaměněná velká a malá písmena?
static void vypisSite(int n) {
  bool presne = false;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.equalsIgnoreCase(nast.ssid)) continue;
    bool stejna = s == nast.ssid;
    presne = presne || stejna;
    Serial.printf("  v dosahu \"%s\", kanal %d, signal %d dBm, zabezpeceni %d%s\n", s.c_str(), (int)WiFi.channel(i),
                  (int)WiFi.RSSI(i), (int)WiFi.encryptionType(i), stejna ? "" : "  <- LISI SE VELIKOST PISMEN");
  }
  Serial.printf("  nalezeno siti %d, presny nazev %s\n", n, presne ? "ANO" : "NE");
  WiFi.scanDelete();
}

// Připojení k uložené Wi-Fi. Po 5 minutách bez spojení zapne i CAR-nastaveni a dál to po minutě zkouší.
static void hlidejWifi() {
  static bool zkousi = true, mdns = false;
  static uint32_t pokus = 0;
  static uint8_t hledani = 0;  // 0 ještě ne, 1 běží, 2 hotovo
  bool ted = WiFi.status() == WL_CONNECTED;
  if (!ted && millis() - wifiVypis > 10000) {
    wifiVypis = millis();
    vypisWifi();
  }
  if (!ted && hledani == 0 && millis() > 20000) {
    WiFi.scanNetworks(true);
    hledani = 1;
  } else if (hledani == 1) {
    int n = WiFi.scanComplete();
    if (n != WIFI_SCAN_RUNNING) {
      vypisSite(n);
      hledani = 2;
      if (!ted && !cekaNaAdresu()) WiFi.begin(nast.ssid, nast.heslo);
    }
  }
  if (ted && !wifiSpojeno) {
    if (millis() - odpojenoOd > wifiNejdele) wifiNejdele = millis() - odpojenoOd;
    if (!hledani) hledani = 2;  // hledání sítí je jen pro potíže při prvním připojení
    Serial.println("Wi-Fi: http://" + WiFi.localIP().toString());
    if (!mdns) {  // po dalším připojení se obnoví samo
      MDNS.begin("car-cteni");
      MDNS.addService("http", "tcp", 80);
      mdns = true;
    }
    WiFi.setAutoReconnect(true);
  }
  if (!ted && wifiSpojeno) {
    wifiVypadku++;
    odpojenoOd = vykonOd = millis();
    // Rychlé připojení po spánku drží čtečku u jednoho vysílače. Po výpadku ať vezme kterýkoli se stejným názvem.
    hledejVsude(true);
    if (!apNouze) WiFi.begin(nast.ssid, nast.heslo);
  }
  wifiSpojeno = ted;
  // Výkony se střídají, některé desky se na plný nepřipojí. Kdo už čeká jen na adresu, dostane víc času.
  if (!ted && millis() - vykonOd > (cekaNaAdresu() ? 40000 : 15000)) {
    vykonOd = millis();
    plnyVykon = !plnyVykon;
    vykonRadia(plnyVykon);
    // Po některých důvodech odpojení (třeba 34, nepotvrzené pakety) to knihovna sama znovu nezkusí a zůstala by viset.
    if (!apNouze && hledani != 1) {
      WiFi.disconnect();
      hledejVsude(true);
      WiFi.begin(nast.ssid, nast.heslo);
    }
  }
  if (ted) {
    if (apNouze && WiFi.softAPgetStationNum() == 0) {
      WiFi.softAPdisconnect(true);
      apNouze = false;
    }
    obnovMdns();
    uspavejRadio();  // nahrávání přes /update spánek vypíná a po chybě ho nevrátí
    return;
  }
  if (millis() - odpojenoOd > 1800000 && WiFi.softAPgetStationNum() == 0) { stopa(101, odpojenoOd); ESP.restart(); }  // zabudovanou čtečku nejde snadno vypnout
  if (!apNouze) {
    if (millis() - odpojenoOd < 300000) return;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect();
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("CAR-nastaveni", "carbus25");
    Serial.println("Wi-Fi se nedari pripojit, zapinam CAR-nastaveni, http://192.168.4.1");
    apNouze = true;
    zkousi = false;
    pokus = millis();
  } else if (zkousi && millis() - pokus > 20000) {
    WiFi.disconnect();  // hledání sítě by rušilo telefon připojený k CAR-nastaveni
    zkousi = false;
  } else if (!zkousi && millis() - pokus > 60000 && WiFi.softAPgetStationNum() == 0) {
    WiFi.begin(nast.ssid, nast.heslo);
    zkousi = true;
    pokus = millis();
  }
}

// Vypnutí a zapnutí rádia podle domluvy v odpovědi. Rychlé připojení na poslední kanál, po 8 s obyčejné (jiný vysílač).
static void hlidejRadio() {
  static int kanal = 0;
  static uint8_t bssid[6];
  static bool rychle = false;
  static uint8_t probuzeni = 0;
  if (millis() > DOSTUPNA) zahrato = true;
  if (!radioSpi && spat && millis() - spatOd >= 1000) {  // odpověď ještě odchází
    const uint8_t *vysilac = WiFi.BSSID();
    if (WiFi.status() == WL_CONNECTED && vysilac && (vypniHned || smiSpat(1))) {
      vypniHned = false;
      // Při slabém signálu a po každém dvacátém spánku se vysílač hledá znovu, třeba je už lepší.
      rychle = WiFi.RSSI() > -75 && ++probuzeni % 20;
      kanal = WiFi.channel();
      memcpy(bssid, vysilac, 6);
      usnulo = millis();
      spalo = 0;
      radioSpi = true;
      stopa(1);
      radioVyp();
      stopa(2);
    } else { spat = 0; vypniHned = false; }
  }
  if (radioSpi) {
    if (millis() - usnulo < spat) return;
    spalo100 = spalo / 10 / (millis() - usnulo);
    spat = 0;
    radioSpi = wifiSpojeno = false;
    odpojenoOd = vykonOd = wifiVypis = usnulo = millis();
    stopa(5);
    radioZap();
    stopa(6);
    hledejVsude(!rychle);
    if (rychle) WiFi.begin(nast.ssid, nast.heslo, kanal, bssid);
    else WiFi.begin(nast.ssid, nast.heslo);
    vykonRadia(plnyVykon);
  } else if (rychle) {
    if (WiFi.status() == WL_CONNECTED) rychle = false;
    else if (millis() - usnulo > 8000 && !cekaNaAdresu()) { rychle = false; hledejVsude(true); WiFi.begin(nast.ssid, nast.heslo); }
  }
}

// S vypnutým rádiem umí ESP32-C3 spát celý a budí ho každá změna na lince. Prvek trvá 6 ms, probuzení zlomek ms.
static void odpocin() {
  if (!radioSpi || !umiSpat()) { delay(ODPOCINEK); return; }
  noInterrupts();
  bool uroven = hranaPosledni, zmena = urovenVstupu() != uroven;
  if (zmena) naHranu();
  interrupts();
  if (zmena || pata != hlava) return;  // nejdřív zpracovat
  uint64_t od = cas64();
  spiDoHrany(50000, uroven);  // delší spánek by zdržel konec zprávy po klidu
  spalo += cas64() - od;
  noInterrupts();
  if (urovenVstupu() != hranaPosledni) naHranu();
  interrupts();
}

void loop() {
  static uint32_t vypis = 0;
  ctiLinku();
  hlidejStari();
  if (!radioSpi) web.handleClient();  // bez rádia se nikdo neptá a obsluha webu by jen zdržovala spánek
  konzole();
  if (!nastavovani) {
    hlidejRadio();
    if (!radioSpi) hlidejWifi();
  }
  if (!zije && millis() - vypis > 10000) {
    vypis = millis();
    Serial.printf("zadna platna data, uroven na vstupu %u, chyb %u, zakmitu %u\n", (unsigned)(urovenVstupu()),
                  (unsigned)dek.chyb, (unsigned)dek.zakmitu);
  }
  tlacitko(rizeni.tik(millis(), linkaOk() && setpoint.plati() && rezim.plati(), setpoint.v, setpoint.t, rezim.v));
  if (restartV && (int32_t)(millis() - restartV) >= 0) { stopa(102, restartV); ESP.restart(); }
  // Delší čekání = méně práce procesoru a víc příležitostí uspat rádio, čtečka pak méně hřeje.
  // Čtení linky to nezdrží: hrany bere přerušení a fronta HRAN vydrží sekundy.
  odpocin();
}
