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
typedef ESP8266WebServer WebovyServer;
typedef ESP8266HTTPUpdateServer Aktualizace;

static inline bool IRAM_ATTR urovenVstupu() { return (GPI >> VSTUP) & 1; }
static inline uint64_t cas64() { return micros64(); }
static inline void zacniSerial() { Serial.begin(115200); }
static inline void jmenoVSiti(const char *j) { WiFi.hostname(j); }
static inline void casZInternetu(const char *tz, const char *server) { configTime(tz, server); }
static inline void obnovMdns() { MDNS.update(); }
static inline void hlasOdpojeni(void (*f)(int)) {
  static WiFiEventHandler drzak;
  drzak = WiFi.onStationModeDisconnected([f](const WiFiEventStationModeDisconnected &e) { f(e.reason); });
}

#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include <ESPmDNS.h>
#include <HTTPUpdateServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_timer.h>
#include <soc/gpio_reg.h>
#define DESKA "ESP32-C3"
static const uint16_t HRAN = 2048;  // zápis pomalému klientovi tu může zdržet až 10 s
static const uint8_t VSTUP = 3;  // GPIO2, 8 a 9 rozhodují o startu, 18 a 19 jsou USB, 20 a 21 sériová linka
typedef WebServer WebovyServer;
typedef HTTPUpdateServer Aktualizace;

static inline bool IRAM_ATTR urovenVstupu() { return (REG_READ(GPIO_IN_REG) >> VSTUP) & 1; }
static inline uint64_t cas64() { return esp_timer_get_time(); }
static inline void zacniSerial() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // bez připojeného počítače nesmí výpis zdržovat čtení linky
#endif
}
static inline void jmenoVSiti(const char *j) { WiFi.setHostname(j); }
static inline void casZInternetu(const char *tz, const char *server) { configTzTime(tz, server); }
static inline void obnovMdns() {}
static inline void hlasOdpojeni(void (*f)(int)) {
  static void (*cil)(int);
  cil = f;
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) { cil(i.wifi_sta_disconnected.reason); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

#else
#error "Podporované desky: WeMos D1 (ESP8266) a ESP32-C3"
#endif
