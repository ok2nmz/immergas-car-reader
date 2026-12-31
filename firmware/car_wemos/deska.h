// Rozdíly mezi deskami. Zbytek programu je společný, aby se obě chovaly stejně.
#pragma once
#include <Arduino.h>

#if defined(ESP8266)
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#define DESKA "WeMos D1 (ESP8266)"
static const uint16_t HRAN = 512;  // fronta hran, asi 3,5 s provozu
static const uint8_t VSTUP = 12;  // D12/MISO/D6. Umí přerušení a neovlivňuje start desky.
static const uint8_t ODPOCINEK = 20;  // ms na konci smyčky
typedef ESP8266WebServer WebovyServer;
typedef ESP8266HTTPUpdateServer Aktualizace;

static inline bool IRAM_ATTR urovenVstupu() { return (GPI >> VSTUP) & 1; }
static inline void setriEnergii() {}
static bool spatCely = false;
static inline String zaznamPadu() { return "jen ESP32"; }
static inline void stopaZacni() {}
static inline void stopa(uint32_t, uint32_t = 0) {}
static inline void hledejVsude(bool) {}
static inline int duvodStartu() { return ESP.getResetInfoPtr()->reason; }
static inline void chciHlavicku(WebovyServer &) {}
#ifdef SIM_SPANEK
#include "spanek_sim.h"  // jen zkoušky na PC
#else
static inline bool umiSpat() { return false; }  // ESP8266 v lehkém spánku přijde o hrany
static inline void spiDoHrany(uint32_t, bool) {}
static inline void vykonRadia(bool) {}
static inline bool cekaNaAdresu() { return false; }
static const bool MA_TLACITKA = false;
static inline void pripravTlacitka() {}
static inline void tlacitko(int) {}
#endif
static inline uint64_t cas64() { return micros64(); }
static inline void zacniSerial() { Serial.begin(115200); }
// Formulář /update obsluhuje knihovna, tohle se o jeho otevření dozví taky.
static inline void priUpdate(WebovyServer &w, void (*f)()) {
  w.addHook([f](const String &, const String &url, WiFiClient *, WebovyServer::ContentTypeFunction) {
    if (url.startsWith("/update")) f();
    return WebovyServer::CLIENT_REQUEST_CAN_CONTINUE;
  });
}
static inline void radioVyp() { WiFi.forceSleepBegin(); }  // procesor běží dál, přerušení a čas taky
static inline void radioZap() { WiFi.mode(WIFI_STA); }     // vypnutí samo zruší
static inline void jmenoVSiti(const char *j) { WiFi.hostname(j); }
static inline void casZInternetu(const char *tz, const char *server) { configTime(tz, server); }
static inline void obnovMdns() { MDNS.update(); }
// Spojení s Wi-Fi trvá, rádio se jen vypíná mezi majáky. Hlubší spánek by přišel o hrany na lince.
static inline void uspavejRadio() { if (WiFi.getSleepMode() != WIFI_MODEM_SLEEP) WiFi.setSleepMode(WIFI_MODEM_SLEEP); }
static inline void hlasOdpojeni(void (*f)(int)) {
  static WiFiEventHandler drzak;
  drzak = WiFi.onStationModeDisconnected([f](const WiFiEventStationModeDisconnected &e) { f(e.reason); });
}

#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include <ESPmDNS.h>
#include <HTTPUpdateServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <esp_core_dump.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <soc/gpio_reg.h>
#define DESKA "ESP32-C3"
static const uint16_t HRAN = 2048;  // zápis pomalému klientovi tu může zdržet až 10 s
static const uint8_t VSTUP = 3;  // GPIO2, 8 a 9 rozhodují o startu, 18 a 19 jsou USB, 20 a 21 sériová linka
static const uint8_t ODPOCINEK = 20;  // ms na konci smyčky
typedef WebServer WebovyServer;
typedef HTTPUpdateServer Aktualizace;

static inline bool IRAM_ATTR urovenVstupu() { return (REG_READ(GPIO_IN_REG) >> VSTUP) & 1; }
static inline uint64_t cas64() { return esp_timer_get_time(); }  // běží správně i přes lehký spánek
static inline void chciHlavicku(WebovyServer &w) {
  // Seznam nahrazuje ten z knihovny pro /update. Bez Origin a Host by každé nahrání přes Wi-Fi odmítla.
  static const char *h[] = {"X-CAR", "Origin", "Host"};
  w.collectHeaders(h, 3);
}
static inline int duvodStartu() { return esp_reset_reason(); }
// Výchozí je první nalezený vysílač. V domě se třemi pak signál po každém startu skákal od −65 do −86 dBm.
static inline void hledejVsude(bool vse) {
  WiFi.setScanMethod(vse ? WIFI_ALL_CHANNEL_SCAN : WIFI_FAST_SCAN);  // rychle jen k vysílači, který už známe
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
}
static inline bool cekaNaAdresu() { return WiFi.STA.connected() && WiFi.status() != WL_CONNECTED; }
static inline void setriEnergii() { setCpuFrequencyMhz(80); }  // nejméně, s čím jde Wi-Fi
// Menší výkon stačí, míň hřeje a některé desky SuperMini se na plný ani nepřipojí. Volat po každém zapnutí rádia.
static inline void vykonRadia(bool plny) { WiFi.setTxPower(plny ? WIFI_POWER_19_5dBm : WIFI_POWER_8_5dBm); }
// 31. 12. 2026: s uspaným celým čipem se deska na zdi po pár sekundách restartovala. Dokud neznáme příčinu,
// vypíná se jen Wi-Fi. Zapnout jde jen na zkoušku přes /api/pad?spat=1, po restartu je to zase vypnuté.
static bool spatCely = false;
#if ARDUINO_USB_CDC_ON_BOOT
static inline bool umiSpat() { return spatCely && !HWCDC::isPlugged(); }  // spánek by odpojil USB
#else
static inline bool umiSpat() { return spatCely; }
#endif
// Kde program naposledy byl. Přežije restart, po výpadku napájení neplatí.
RTC_NOINIT_ATTR static uint32_t stopaTed[4];  // značka, krok, čas v ms, údaj
static uint32_t stopaMinula[4];
static inline void stopaZacni() {
  memcpy(stopaMinula, stopaTed, sizeof stopaMinula);
  stopaTed[0] = 0x57A9A001;
  stopaTed[1] = stopaTed[2] = stopaTed[3] = 0;
}
static inline void stopa(uint32_t krok, uint32_t udaj = 0) {
  stopaTed[1] = krok;
  stopaTed[2] = millis();
  stopaTed[3] = udaj;
}
// Záznam posledního pádu, který si čip sám ukládá do flash. Jen adresy v programu, ne obsah paměti.
static inline String zaznamPadu() {
  esp_core_dump_summary_t *s = (esp_core_dump_summary_t *)malloc(sizeof(esp_core_dump_summary_t));
  if (!s) return "malo pameti";
  esp_err_t e = esp_core_dump_get_summary(s);
  char q[90];
  if (stopaMinula[0] == 0x57A9A001) snprintf(q, sizeof q, "minule krok %u v %u ms, udaj %u\n", (unsigned)stopaMinula[1], (unsigned)stopaMinula[2], (unsigned)stopaMinula[3]);
  else strcpy(q, "stopa neni\n");
  if (e != ESP_OK) { free(s); return String(q) + "zaznam padu neni: " + esp_err_to_name(e); }
  char r[260], duvod[200] = "";
  esp_core_dump_get_panic_reason(duvod, sizeof duvod);
  snprintf(r, sizeof r, "%s\nukol %.15s pc %08x ra %08x mcause %u mtval %08x\nprogram ", duvod, s->exc_task, (unsigned)s->exc_pc,
           (unsigned)s->ex_info.ra, (unsigned)s->ex_info.mcause, (unsigned)s->ex_info.mtval);
  String v = String(q) + r;
  for (int i = 0; i < 9; i++) v += (char)s->app_elf_sha256[i];
  v += "\nzasobnik";
  const uint32_t *z = (const uint32_t *)s->exc_bt_info.stackdump;
  for (uint32_t i = 0; i < s->exc_bt_info.dump_size / 4 && i < sizeof s->exc_bt_info.stackdump / 4; i++)
    if ((z[i] >= 0x42000000 && z[i] < 0x42800000) || (z[i] >= 0x40370000 && z[i] < 0x403E0000)) {
      snprintf(r, sizeof r, " %08x", (unsigned)z[i]);
      v += r;
    }
  free(s);
  return v + "\n";
}
// Tranzistory paralelně k tlačítkům + a − na desce termostatu. S linkou ke kotli spojené nejsou.
// Každé hradlo budí kondenzátor, takže i zaseknutý výstup udělá jen jeden krátký stisk.
static const bool MA_TLACITKA = true;
// Piny, které jsou po zapnutí a resetu úplně v klidu (datasheet ESP32-C3, tab. 2-1 a 2-2), na stejné straně jako 5V, G a 3.
// Ne GPIO6 (pull-up by při každém zapnutí sám stiskl tlačítko) ani GPIO2 (rozhoduje o startu čipu).
static const uint8_t TLAC_PLUS = 0, TLAC_MINUS = 1;
static inline void pripravTlacitka() {
  for (uint8_t p : {TLAC_PLUS, TLAC_MINUS}) {
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
  }
}
static inline void tlacitko(int smer) {
  static int ted = 0;
  if (smer == ted) return;
  ted = smer;
  digitalWrite(TLAC_PLUS, smer > 0 ? HIGH : LOW);
  digitalWrite(TLAC_MINUS, smer < 0 ? HIGH : LOW);
}
// Celý čip spí, dokud se vstup nezmění z dané úrovně, nejdéle us. Jen s vypnutým rádiem.
static inline void spiDoHrany(uint32_t us, bool uroven) {
  const gpio_num_t p = (gpio_num_t)VSTUP;
  gpio_intr_disable(p);
  gpio_wakeup_enable(p, uroven ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup(us);
  static uint32_t kolikrat = 0;
  stopa(3, ++kolikrat);
  esp_err_t e = esp_light_sleep_start();
  stopa(4, e == ESP_OK ? esp_sleep_get_wakeup_cause() : 1000 + e);
  gpio_wakeup_disable(p);
  gpio_set_intr_type(p, GPIO_INTR_ANYEDGE);
  gpio_intr_enable(p);
}
static inline void zacniSerial() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // bez připojeného počítače nesmí výpis zdržovat čtení linky
#endif
}
// Formulář /update obsluhuje knihovna, tohle se o jeho otevření dozví taky.
static inline void priUpdate(WebovyServer &w, void (*f)()) {
  w.addMiddleware([f](WebServer &s, Middleware::Callback dalsi) {
    if (s.uri().startsWith("/update")) f();
    return dalsi();
  });
}
static inline void radioVyp() { WiFi.mode(WIFI_OFF); }
static inline void radioZap() { WiFi.mode(WIFI_STA); }
static inline void jmenoVSiti(const char *j) { WiFi.setHostname(j); }
static inline void casZInternetu(const char *tz, const char *server) { configTzTime(tz, server); }
static inline void obnovMdns() {}
static inline void uspavejRadio() { if (WiFi.getSleep() != WIFI_PS_MIN_MODEM) WiFi.setSleep(WIFI_PS_MIN_MODEM); }
static inline void hlasOdpojeni(void (*f)(int)) {
  static void (*cil)(int);
  cil = f;
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) { cil(i.wifi_sta_disconnected.reason); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

#else
#error "Podporované desky: WeMos D1 (ESP8266) a ESP32-C3"
#endif
