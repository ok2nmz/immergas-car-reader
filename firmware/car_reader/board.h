// Board-specific differences. The rest of the firmware is shared so both behave identically.
#pragma once
#include <Arduino.h>
#include "car_gas.h"
#include "car_hold.h"

#if defined(ESP8266)
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#define BOARD "WeMos D1 (ESP8266)"
static const uint16_t EDGE_QUEUE = 512;  // edge queue, about 3.5 s of traffic
static const uint8_t INPUT_PIN = 12;  // D12/MISO/D6. Supports interrupts and does not affect boot.
static const uint8_t LOOP_DELAY_MS = 20;  // ms at the end of loop()
typedef ESP8266WebServer WebServerType;
typedef ESP8266HTTPUpdateServer UpdateServerType;

static inline bool IRAM_ATTR readInput() { return (GPI >> INPUT_PIN) & 1; }
static inline void savePower() {}
static bool chipSleepEnabled = false;
static inline String crashReport() { return "ESP32 only"; }
static inline void traceInit() {}
// Only ESP32 can store things permanently outside the Wi-Fi settings.
static inline bool canStore() { return false; }
static inline float loadPrice(float fallback) { return fallback; }
static inline bool savePrice(float) { return false; }
static inline void loadHomePassword(char *to, size_t) { to[0] = 0; }
static inline bool saveHomePassword(const char *) { return false; }
static inline bool loadHold(Hold::Record &) { return false; }
static inline void saveHold(const Hold::Record *) {}
static inline void trace(uint32_t, uint32_t = 0) {}
static inline void scanAllChannels(bool) {}
static inline int resetReason() { return ESP.getResetInfoPtr()->reason; }
static inline void wantHeaders(WebServerType &) {}
#ifdef SIM_SLEEP
#include "sleep_sim.h"  // PC tests only
#else
static inline bool canSleep() { return false; }  // ESP8266 misses edges in light sleep
static inline void sleepUntilEdge(uint32_t, bool) {}
static inline void setRadioPower(bool) {}
static inline bool waitingForIp() { return false; }
static const bool HAS_BUTTONS = false;
static inline void initButtons() {}
static inline void setButton(int) {}
#endif
static inline uint64_t time64() { return micros64(); }
static inline void initSerial() { Serial.begin(115200); }
// The /update form is handled by the library; this also notices when it is opened.
static inline void onUpdate(WebServerType &w, void (*f)()) {
  w.addHook([f](const String &, const String &url, WiFiClient *, WebServerType::ContentTypeFunction) {
    if (url.startsWith("/update")) f();
    return WebServerType::CLIENT_REQUEST_CAN_CONTINUE;
  });
}
static inline void radioOff() { WiFi.forceSleepBegin(); }  // CPU, interrupts, and clock keep running
static inline void radioOn() { WiFi.mode(WIFI_STA); }      // cancels sleep automatically
static inline void setHostname(const char *name) { WiFi.hostname(name); }
static inline void syncTime(const char *tz, const char *server) { configTime(tz, server); }
static inline void updateMdns() { MDNS.update(); }
// Wi-Fi stays connected; radio only sleeps between beacons. Deeper sleep would miss link edges.
static inline void enableModemSleep() { if (WiFi.getSleepMode() != WIFI_MODEM_SLEEP) WiFi.setSleepMode(WIFI_MODEM_SLEEP); }
static inline void onDisconnect(void (*f)(int)) {
  static WiFiEventHandler handler;
  handler = WiFi.onStationModeDisconnected([f](const WiFiEventStationModeDisconnected &e) { f(e.reason); });
}

#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include <ESPmDNS.h>
#include <HTTPUpdateServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <driver/gpio.h>
#include <esp_core_dump.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <soc/gpio_reg.h>
#define BOARD "ESP32-C3"
static const uint16_t EDGE_QUEUE = 2048;  // writing to a slow client can stall for up to 10 s here
static const uint8_t INPUT_PIN = 3;  // GPIO2, 8 and 9 are strapping pins, 18 and 19 are USB, 20 and 21 are UART
static const uint8_t LOOP_DELAY_MS = 20;  // ms at the end of loop()
typedef WebServer WebServerType;
typedef HTTPUpdateServer UpdateServerType;

static inline bool IRAM_ATTR readInput() { return (REG_READ(GPIO_IN_REG) >> INPUT_PIN) & 1; }
static inline uint64_t time64() { return esp_timer_get_time(); }  // keeps running accurately across light sleep
static inline void wantHeaders(WebServerType &w) {
  // This list replaces the library's list for /update. Without Origin and Host, every Wi-Fi upload would be rejected.
  static const char *h[] = {"X-CAR", "Origin", "Host"};
  w.collectHeaders(h, 3);
}
static inline int resetReason() { return esp_reset_reason(); }
// Default picks the first AP found. In a house with three APs, signal jumped between −65 and −86 dBm on every boot.
static inline void scanAllChannels(bool all) {
  WiFi.setScanMethod(all ? WIFI_ALL_CHANNEL_SCAN : WIFI_FAST_SCAN);  // fast only to an already-known AP
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
}
static inline bool waitingForIp() { return WiFi.STA.connected() && WiFi.status() != WL_CONNECTED; }
static inline void savePower() { setCpuFrequencyMhz(80); }  // lowest frequency that supports Wi-Fi
// Lower power is enough, runs cooler, and some SuperMini boards fail to connect at full power. Call after every radio start.
static inline void setRadioPower(bool full) { WiFi.setTxPower(full ? WIFI_POWER_19_5dBm : WIFI_POWER_8_5dBm); }
// 2026-12-31: with full-chip sleep enabled, the wall-mounted board restarted after a few seconds. Until the cause is known,
// only Wi-Fi is turned off. Can be enabled for testing via /api/crash?sleep=1; resets to off on reboot.
static bool chipSleepEnabled = false;
#if ARDUINO_USB_CDC_ON_BOOT
static inline bool canSleep() { return chipSleepEnabled && !HWCDC::isPlugged(); }  // sleep would drop USB
#else
static inline bool canSleep() { return chipSleepEnabled; }
#endif
// Permanent storage separate from the Wi-Fi settings. The Settings struct must not change, a board inside the wall would lose its network.
static const char STORE_NAME[] = "car-reader";
static inline bool canStore() { return true; }
static inline float loadPrice(float fallback) {
  Preferences p;
  if (!p.begin(STORE_NAME, true)) return fallback;
  float x = p.getFloat("price", fallback);
  p.end();
  return x;
}
static inline bool savePrice(float x) {
  Preferences p;
  if (!p.begin(STORE_NAME, false)) return false;
  bool ok = p.putFloat("price", x) == sizeof x;
  p.end();
  return ok;
}
static inline void loadHomePassword(char *to, size_t n) {
  Preferences p;
  to[0] = 0;
  if (!p.begin(STORE_NAME, true)) return;
  if (p.isKey("home")) p.getString("home", to, n);
  p.end();
}
static inline bool saveHomePassword(const char *h) {
  Preferences p;
  if (!p.begin(STORE_NAME, false)) return false;
  bool ok = h[0] ? p.putString("home", h) == strlen(h) : !p.isKey("home") || p.remove("home");
  p.end();
  return ok;
}
// A hold survives a power loss too: otherwise a raised temperature would stay on the thermostat until its next program switch.
static inline bool loadHold(Hold::Record &z) {
  Preferences p;
  if (!p.begin(STORE_NAME, true)) return false;
  bool ok = p.isKey("hold") && p.getBytes("hold", &z, sizeof z) == sizeof z;
  p.end();
  return ok;
}
static inline void saveHold(const Hold::Record *z) {  // nullptr = nothing held
  Preferences p;
  if (!p.begin(STORE_NAME, false)) return;
  if (z) p.putBytes("hold", z, sizeof *z);
  else if (p.isKey("hold")) p.remove("hold");
  p.end();
}
RTC_NOINIT_ATTR static Hold::Record holdBackup;
#define HOLD_BACKUP holdBackup
// Today's gas survives a restart, not a power loss.
RTC_NOINIT_ATTR static Gas::Day gasBackup;
#define GAS_BACKUP gasBackup
// Where the firmware was last. Survives restart; invalid after power loss.
RTC_NOINIT_ATTR static uint32_t traceCurrent[4];  // magic, step, time in ms, data
static uint32_t tracePrev[4];
static inline void traceInit() {
  memcpy(tracePrev, traceCurrent, sizeof tracePrev);
  traceCurrent[0] = 0x57A9A001;
  traceCurrent[1] = traceCurrent[2] = traceCurrent[3] = 0;
}
static inline void trace(uint32_t step, uint32_t data = 0) {
  traceCurrent[1] = step;
  traceCurrent[2] = millis();
  traceCurrent[3] = data;
}
// Record of the last crash saved by the chip into flash. Code addresses only, not memory contents.
static inline String crashReport() {
  esp_core_dump_summary_t *s = (esp_core_dump_summary_t *)malloc(sizeof(esp_core_dump_summary_t));
  if (!s) return "out of memory";
  esp_err_t e = esp_core_dump_get_summary(s);
  char q[90];
  if (tracePrev[0] == 0x57A9A001) snprintf(q, sizeof q, "last step %u at %u ms, data %u\n", (unsigned)tracePrev[1], (unsigned)tracePrev[2], (unsigned)tracePrev[3]);
  else strcpy(q, "no trace\n");
  if (e != ESP_OK) { free(s); return String(q) + "no crash dump: " + esp_err_to_name(e); }
  char r[260], reason[200] = "";
  esp_core_dump_get_panic_reason(reason, sizeof reason);
  snprintf(r, sizeof r, "%s\ntask %.15s pc %08x ra %08x mcause %u mtval %08x\nprogram ", reason, s->exc_task, (unsigned)s->exc_pc,
           (unsigned)s->ex_info.ra, (unsigned)s->ex_info.mcause, (unsigned)s->ex_info.mtval);
  String v = String(q) + r;
  for (int i = 0; i < 9; i++) v += (char)s->app_elf_sha256[i];
  v += "\nstack";
  const uint32_t *z = (const uint32_t *)s->exc_bt_info.stackdump;
  for (uint32_t i = 0; i < s->exc_bt_info.dump_size / 4 && i < sizeof s->exc_bt_info.stackdump / 4; i++)
    if ((z[i] >= 0x42000000 && z[i] < 0x42800000) || (z[i] >= 0x40370000 && z[i] < 0x403E0000)) {
      snprintf(r, sizeof r, " %08x", (unsigned)z[i]);
      v += r;
    }
  free(s);
  return v + "\n";
}
// Transistors in parallel with the + and − buttons on the thermostat board. Not connected to the boiler link.
// Each gate is driven through a capacitor, so even a stuck output only makes one short press.
static const bool HAS_BUTTONS = true;
// Pins that stay completely quiet at power-on and reset (ESP32-C3 datasheet, tables 2-1 and 2-2), on the same side as 5V, G and 3.
// Not GPIO6 (pull-up would press a button on every power-on) and not GPIO2 (strapping pin).
static const uint8_t BTN_PLUS = 0, BTN_MINUS = 1;
static inline void initButtons() {
  for (uint8_t p : {BTN_PLUS, BTN_MINUS}) {
    pinMode(p, OUTPUT);
    digitalWrite(p, LOW);
  }
}
static inline void setButton(int dir) {
  static int cur = 0;
  if (dir == cur) return;
  cur = dir;
  digitalWrite(BTN_PLUS, dir > 0 ? HIGH : LOW);
  digitalWrite(BTN_MINUS, dir < 0 ? HIGH : LOW);
}
// Whole chip sleeps until input changes from the given level, for at most us. Only with radio off.
static inline void sleepUntilEdge(uint32_t us, bool level) {
  const gpio_num_t p = (gpio_num_t)INPUT_PIN;
  gpio_intr_disable(p);
  gpio_wakeup_enable(p, level ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_sleep_enable_timer_wakeup(us);
  static uint32_t count = 0;
  trace(3, ++count);
  esp_err_t e = esp_light_sleep_start();
  trace(4, e == ESP_OK ? esp_sleep_get_wakeup_cause() : 1000 + e);
  gpio_wakeup_disable(p);
  gpio_set_intr_type(p, GPIO_INTR_ANYEDGE);
  gpio_intr_enable(p);
}
static inline void initSerial() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);  // without a connected PC, printing must not stall link reading
#endif
}
// The /update form is handled by the library; this also notices when it is opened.
static inline void onUpdate(WebServerType &w, void (*f)()) {
  w.addMiddleware([f](WebServer &s, Middleware::Callback next) {
    if (s.uri().startsWith("/update")) f();
    return next();
  });
}
static inline void radioOff() { WiFi.mode(WIFI_OFF); }
static inline void radioOn() { WiFi.mode(WIFI_STA); }
static inline void setHostname(const char *name) { WiFi.setHostname(name); }
static inline void syncTime(const char *tz, const char *server) { configTzTime(tz, server); }
static inline void updateMdns() {}
static inline void enableModemSleep() { if (WiFi.getSleep() != WIFI_PS_MIN_MODEM) WiFi.setSleep(WIFI_PS_MIN_MODEM); }
static inline void onDisconnect(void (*f)(int)) {
  static void (*callback)(int);
  callback = f;
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) { callback(i.wifi_sta_disconnected.reason); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

#else
#error "Supported boards: WeMos D1 (ESP8266) and ESP32-C3"
#endif
