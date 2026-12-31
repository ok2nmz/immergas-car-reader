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
#if ARDUINO_USB_CDC_ON_BOOT
static inline bool umiSpat() { return !HWCDC::isPlugged(); }  // spánek by odpojil USB
#else
static inline bool umiSpat() { return true; }
#endif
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
  esp_light_sleep_start();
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
