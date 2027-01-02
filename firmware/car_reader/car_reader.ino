// Passive CAR link reader (Immergas). Read-only, transmits nothing onto the link. Same firmware for two boards:
//   WeMos D1 (ESP8266): input GPIO12, ESP32-C3 SuperMini: input GPIO3. Board differences live only in board.h.
//
// Wiring (points see docs/board-points.svg): point 1 (CAR board GND) -> GND. Point 2 (receiver output in CAR, idle 5 V)
// -> 10k -> input, from input 470k -> GND (tested; 220k would be gentler, calculated only so far, see README).
// Neither chip tolerates 5 V directly. No other point is connected.
// The input pin stays an input at all times.
//
// First boot: connect with a phone to Wi-Fi "CAR-setup" (password carbus25) and open http://192.168.4.1
// If it cannot connect for 5 minutes (e.g. typo in password), CAR-setup turns on again.
// Afterwards open http://car-reader.local or the address printed on serial (115200 baud). Command "clear" forgets Wi-Fi.
#include <EEPROM.h>
#include <time.h>
#include <math.h>
#include "board.h"
#include "car_decoder.h"
#include "car_buttons.h"

static const uint32_t VALID_MS = 20000;    // older values are reported as null

struct Value {
  int v = 0;
  uint32_t t = 0;
  bool present = false;
  void set(int x, uint32_t when) { v = x; t = when; present = true; }
  void expire() { if (!valid()) present = false; }  // call regularly, otherwise millis() wrap would revive an old value
  bool valid() const { return present && millis() - t < VALID_MS; }
};

static const uint16_t HISTORY_SIZE = 1200; // about 31 minutes

struct Settings { uint32_t magic; char ssid[33], password[65], key[33]; uint32_t checksum; };
static const uint32_t MAGIC = 0x43415232;
static Settings cfg;

// ---- edges from interrupt ----
static volatile uint32_t edgeT[EDGE_QUEUE];
static volatile uint8_t edgeL[EDGE_QUEUE];
static volatile uint16_t head = 0;
static volatile bool overflowed = false, lastEdgeLevel = true;  // lastEdgeLevel = last recorded level
static uint16_t tail = 0;

static void IRAM_ATTR onEdge() {
  uint16_t next = (head + 1) % EDGE_QUEUE;
  if (next == tail) { overflowed = true; return; }
  edgeT[head] = micros();
  edgeL[head] = lastEdgeLevel = readInput();
  head = next;
}

// ---- state ----
static Decoder dec;
static Value setpoint, room, heatReq, mode, water, state, request, dhw, b4, b5, b7;
static struct { uint32_t t; uint8_t b[7]; } hist[HISTORY_SIZE];
static uint16_t histCount = 0, histPos = 0;
static uint32_t lastCycleMs = 0, drops = 0, idleSince = 0;  // timestamps in millis()
static bool alive = false, hadCycle = false, isIdle = false;
static WebServerType web(80);
static UpdateServerType updater;
static bool setupMode = false, apFallback = false;
static uint32_t restartAt = 0;

static ButtonController control;  // presses + and −, ESP32-C3 only
static Hold hold;                 // keeps the temperature across program switches

// ---- turning radio off ----
// The radio is the main heat source and a reader near the thermostat warms its sensor. Requesting /api/state?sleep=55 allows
// turning the radio off for 55 s after replying. Link reading continues. Without sleep, nothing turns off, so the reader stays reachable if polling stops.
static const uint32_t AWAKE_MS = 120000;  // ms after boot and after opening the page so new firmware can be uploaded
static bool radioAsleep = false, warmedUp = false, hadNoSleep = false, hadWeb = false;
static uint32_t sleepDuration = 0, sleepQueuedAt = 0, sleptAt = 0, noSleepAt = 0, webAt = 0;  // sleepDuration = how long, 0 = none pending
static bool wifiConnected = false;
static uint32_t disconnectedAt = 0, wifiLogAt = 0;
static bool fullPower = false;  // radio transmits at full power only when lower power fails
static bool offNow = false;     // test trigger from /api/crash
static uint32_t powerAt = 0;
static uint32_t wifiDrops = 0, wifiLongest = 0;  // diagnostics: unplanned disconnects, longest reconnect in ms
static uint64_t sleptUs = 0;    // µs of light sleep during last radio off period
static uint32_t sleptPct = 0;   // same as a percentage of that period

static void keepAwake() { hadWeb = true; webAt = millis(); }

static uint32_t allowedSleep(long s) {
  if (s <= 0 || radioAsleep || setupMode || apFallback || restartAt || !warmedUp || control.state == ButtonController::RUNNING) return 0;
  if (hadWeb && millis() - webAt < AWAKE_MS) return 0;
  if (hadNoSleep && millis() - noSleepAt < 10000) return 0;  // someone who does not use sleep is also polling
  return s < 10 ? 10 : s > 120 ? 120 : s;
}
static volatile int disconnectReason = 0;  // last disconnect reason from SDK

static bool linkOk() { return alive && millis() - lastCycleMs < 5000; }
static char homePassword[33] = "";  // username home, may only use /api/setpoint

// ---- gas estimate ----
static Gas gas;
static float gasPrice = GAS_PRICE;  // per m3, 0 = no cost shown; can be changed on the page
static uint32_t midnight(time_t now) {  // 0 = no internet time yet
  if (now < 1700000000) return 0;
  struct tm d = *localtime(&now);
  d.tm_hour = d.tm_min = d.tm_sec = 0;
  d.tm_isdst = -1;
  return mktime(&d);
}
static void gasMessage(uint32_t when, float heatingWater, int st) {
  if (!Gas::ENABLED) return;
  time_t now = time(nullptr);
  gas.message(when, heatingWater, room.valid() ? room.v / 5.0f : 21, st, midnight(now), now);
#ifdef GAS_BACKUP
  GAS_BACKUP = gas.today;
#endif
}

static void acceptCycle(const Cycle &c) {
  // Age is measured from the last edge on the wire, not from processing: the queue may have waited.
  uint32_t when = millis() - (micros() - c.t) / 1000;
  lastCycleMs = when;
  hadCycle = true;
  alive = millis() - when < 5000;
  hist[histPos].t = lastCycleMs;
  memcpy(hist[histPos].b, c.b, 7);
  histPos = (histPos + 1) % HISTORY_SIZE;
  if (histCount < HISTORY_SIZE) histCount++;
  mode.set(c.mode(), when);
  if (c.known()) {
    heatReq.set(c.heatRequest(), when);
    // Byte 1 alternates between hot water setting (87 and up) and heating water request (at most 54). Which kind carries which
    // can change when CAR powers up, so tell them apart by magnitude.
    (c.b[0] >= 75 ? dhw : request).set(c.b[0], when);
    if (c.kind() == 0) room.set(c.b[1], when);
    if (c.kind() == 1) setpoint.set(c.b[1], when);
  } else {
    for (Value *h : {&heatReq, &setpoint, &room, &request, &dhw}) h->present = false;
  }
  b4.set(c.b[3], when);
  b5.set(c.b[4], when);
  b7.set(c.b[6], when);
  water.set(c.water(), when);
  gasMessage(when, (c.water() - 50) / 10.0f, c.state());
  state.set(c.state(), when);
  if (c.state() != 0) isIdle = false;
  else if (!isIdle) { isIdle = true; idleSince = when; }
  Serial.printf("%u  %02X %02X %02X  %02X %02X %02X %02X  water=%u state=%u\n", (unsigned)(lastCycleMs / 1000),
                c.b[0], c.b[1], c.b[2], c.b[3], c.b[4], c.b[5], c.b[6], c.water(), c.state());
}

static void readLink() {
  Cycle c;
  if (overflowed) {
    noInterrupts();
    tail = head;
    overflowed = false;
    interrupts();
    drops++;
    dec.begin(micros(), readInput());
  }
  while (tail != head) {
    if (dec.edge(edgeT[tail], edgeL[tail], c)) acceptCycle(c);
    tail = (tail + 1) % EDGE_QUEUE;
  }
  // Read time only after draining the queue; an edge arriving in between will be handled next time.
  uint32_t t = micros();
  if (tail == head && dec.tick(t, c)) acceptCycle(c);
}

// Values that expire stay invalid even after millis() wraps around after 49 days.
static void expireValues() {
  for (Value *h : {&setpoint, &room, &heatReq, &mode, &water, &state, &request, &dhw, &b4, &b5, &b7}) h->expire();
  if (!linkOk()) alive = isIdle = false;
  if (millis() - lastCycleMs > 86400000UL) hadCycle = false;
}

// ---- web ----
static char json[1400];
static size_t jsonLen = 0;
static void emit(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void emit(const char *f, ...) {
  va_list a;
  va_start(a, f);
  int n = vsnprintf(json + jsonLen, sizeof json - jsonLen, f, a);
  va_end(a);
  if (n > 0) jsonLen += n;  // overflow is detected by jsonLen >= sizeof json
  if (jsonLen > sizeof json) jsonLen = sizeof json;
}
static void number(const char *name, const Value &h) { h.valid() ? emit(",\"%s\":%d", name, h.v) : emit(",\"%s\":null", name); }
static void tenths(const char *name, bool ok, int d) {
  ok ? emit(",\"%s\":%s%d.%d", name, d < 0 ? "-" : "", abs(d) / 10, abs(d) % 10) : emit(",\"%s\":null", name);
}
static void fifths(const char *name, const Value &h) { h.valid() ? emit(",\"%s\":%d.%d", name, h.v / 5, h.v % 5 * 2) : emit(",\"%s\":null", name); }

static String formatTime(uint32_t ms) {  // millis -> local time, empty without NTP
  time_t now = time(nullptr);
  if (now < 1700000000) return "";
  now -= (millis() - ms) / 1000;
  char s[24];
  strftime(s, sizeof s, "%Y-%m-%d %H:%M:%S", localtime(&now));
  return s;
}

static void sendJson(int code) {
  if (jsonLen >= sizeof json) { web.send(500, "text/plain", "json"); return; }
  web.sendHeader("Cache-Control", "no-store");
  web.send(code, "application/json", json);
}

static void emitControl() {
  static const char *const NAMES[] = {"idle", "running", "done", "error"};
  if (!HAS_BUTTONS || !cfg.key[0]) { emit("\"control\":null"); return; }
  emit("\"control\":\"%s\",\"control_reason\":\"%s\",\"presses\":%d", NAMES[control.state], control.reason, control.presses);
  control.state == ButtonController::IDLE ? emit(",\"target_c\":null") : emit(",\"target_c\":%.1f", control.target / 5.0);
  static const char *const WHO[] = {"", "home", "manual", "page"};
  emit(",\"hold\":%s", hold.active() ? "true" : "false");
  hold.active() ? emit(",\"hold_c\":%.1f,\"hold_by\":\"%s\"", hold.target / 5.0, WHO[hold.by]) : emit(",\"hold_c\":null,\"hold_by\":null");
  uint32_t s = hold.left(millis());
  hold.active() && s != Hold::FOREVER ? emit(",\"hold_s\":%u", (unsigned)(s / 1000)) : emit(",\"hold_s\":null");
  int prg = hold.active() ? hold.program : hold.state == Hold::RETURNING ? hold.target : setpoint.valid() ? setpoint.v : -1;
  prg >= 0 ? emit(",\"program_c\":%d.%d", prg / 5, prg % 5 * 2) : emit(",\"program_c\":null");
  hold.end[0] ? emit(",\"hold_end\":\"%s\"", hold.end) : emit(",\"hold_end\":null");
}

// Stores the hold permanently, only when its target or program changes, and the rest in memory that survives a restart.
static void manageHold() {
  hold.tick(control, millis(), linkOk() && setpoint.valid() && mode.valid(), setpoint.v, setpoint.t, mode.v);
#ifdef HOLD_BACKUP
  HOLD_BACKUP = hold.record(millis());
#endif
  Hold::Record z;
  Hold::Memory p = hold.memory(millis(), z);
  if (p != Hold::KEEP) saveHold(p == Hold::STORE ? &z : nullptr);
}

// Target temperature from the address in fifths of °C, 0 = nonsense.
static int parseFifths(const String &c) {
  char *end = nullptr;
  double x = strtod(c.c_str(), &end);
  return !c.length() || *end || !(x >= 1 && x <= 50) ? 0 : (int)lround(x * 5);
}

// POST /api/setpoint?c=20.4 once, &hold=360 also holds it for at most that many minutes, &hold=forever without a limit (car only),
// ?hold=360 without c only extends, ?hold=0 returns the thermostat program, only-if=19 acts only while 19 is being held, ?stop=1 stops pressing and holding.
// Username car and upload password or username home and the home automation password, header X-CAR: 1 (a foreign page cannot send it).
static void webSetpoint() {
  if (!HAS_BUTTONS) { web.send(501, "text/plain", "ESP32-C3 with buttons only"); return; }
  if (!cfg.key[0]) { web.send(403, "text/plain", "set upload password first"); return; }
  bool car = web.authenticate("car", cfg.key);
  if (!car && !(homePassword[0] && web.authenticate("home", homePassword))) { web.requestAuthentication(); return; }
  if (!(web.header("X-CAR") == "1")) { web.send(403, "text/plain", "missing X-CAR: 1 header"); return; }
  const uint32_t now = millis();
  const Hold::Who by = car ? Hold::PAGE : Hold::HOME;
  const bool valid = linkOk() && setpoint.valid() && mode.valid();
  const char *error = nullptr;
  int code = 400;
  int c = parseFifths(web.arg("c"));
  uint32_t duration = 0;
  if (web.hasArg("hold")) {
    String d = web.arg("hold");
    if (d == "forever") duration = Hold::FOREVER;
    else {
      char *end = nullptr;
      long m = strtol(d.c_str(), &end, 10);
      if (!d.length() || *end || m < 0 || m > 1440) error = "Expected hold = 0 to 1440 minutes";
      else duration = m * 60000u;
    }
    if (duration == Hold::FOREVER && !car) error = "hold=forever only for user car";
  }
  if (error) {}
  else if (web.hasArg("only-if") && (!hold.active() || hold.target != parseFifths(web.arg("only-if")))) {
    error = "something else is being held";
    code = 409;
  } else if (web.hasArg("stop")) {
    control.stop("cancelled");
    hold.drop("cancelled", now);  // after a boost the temperature is returned, otherwise nothing more is pressed
  } else if (web.hasArg("hold") && !duration) {
    if (web.hasArg("c")) error = "hold=0 goes without c";
    else hold.release("command", now);
  } else if (web.hasArg("hold") && !web.hasArg("c")) {
    if (!hold.extend(duration, now)) {
      error = hold.active() ? hold.denied(hold.target, duration, now) : "nothing is being held";
      code = 409;
    }
  } else if (web.hasArg("hold") || hold.active()) {
    if (!web.hasArg("hold")) duration = hold.left(now);
    if (!car && duration > 1440 * 60000u) duration = 1440 * 60000u;  // home automation must not hold without a limit, not even after the page did
    error = hold.denied(c, duration, now);
    if (error && c >= ButtonController::TARGET_MIN && c <= ButtonController::BOOST_MAX) code = 409;
    if (!error) hold.begin(control, c, duration, by, now, valid, setpoint.v);
  } else {
    error = hold.once(control, c, now);
    if (error && c >= ButtonController::TARGET_MIN && c <= ButtonController::TARGET_MAX) code = 409;
  }
  if (error) {
    web.send(code, "text/plain; charset=utf-8", error);
    return;
  }
  jsonLen = 0;
  emit("{");
  emitControl();
  emit("}");
  sendJson(202);
}

// GET /api/crash: why the board last crashed, with upload password. ?sleep=1 enables whole-chip sleep for testing.
static void webCrash() {
  if (!cfg.key[0]) { web.send(403, "text/plain", "set upload password first"); return; }
  if (!web.authenticate("car", cfg.key)) { web.requestAuthentication(); return; }
  if (web.hasArg("sleep") && web.header("X-CAR") == "1") chipSleepEnabled = web.arg("sleep") == "1";
  // Test a single Wi-Fi off cycle regardless of who is currently polling.
  if (web.hasArg("off") && web.header("X-CAR") == "1" && !radioAsleep && control.state != ButtonController::RUNNING) {
    long s = web.arg("off").toInt();
    sleepDuration = (s < 5 ? 5 : s > 60 ? 60 : s) * 1000;
    sleepQueuedAt = millis();
    offNow = true;
  }
  web.send(200, "text/plain; charset=utf-8", String(chipSleepEnabled ? "chip sleep enabled\n" : "chip sleep disabled\n") + crashReport());
}

// Who may change board settings: only the upload password, and not a foreign page.
static bool mayChange() {
  if (!cfg.key[0]) { web.send(403, "text/plain", "set upload password first"); return false; }
  if (!web.authenticate("car", cfg.key)) { web.requestAuthentication(); return false; }
  if (!(web.header("X-CAR") == "1")) { web.send(403, "text/plain", "missing X-CAR: 1 header"); return false; }
  if (!canStore()) { web.send(501, "text/plain", "ESP32-C3 only"); return false; }
  return true;
}
// POST /api/price?m3=1.50, 0 = show no cost
static void webPrice() {
  if (!mayChange()) return;
  char *end = nullptr;
  String c = web.arg("m3");
  double x = strtod(c.c_str(), &end);
  if (!c.length() || *end || !(x >= 0 && x <= 1000)) { web.send(400, "text/plain; charset=utf-8", "Expected price per m³ from 0 to 1000, e.g. 1.50"); return; }
  if (!savePrice(x)) { web.send(500, "text/plain; charset=utf-8", "Save failed."); return; }
  gasPrice = x;
  web.send(200, "text/plain; charset=utf-8", "Saved.");
}
// POST /api/home-password, body new=…: password for home automation (username home). An empty one removes it.
static void webHomePassword() {
  if (!mayChange()) return;
  String h = web.arg("new");
  if (!web.hasArg("new") || h.length() > 32 || (h.length() && h.length() < 8)) { web.send(400, "text/plain; charset=utf-8", "Password must be 8 to 32 characters."); return; }
  if (h == cfg.key) { web.send(400, "text/plain; charset=utf-8", "Must differ from the upload password."); return; }
  if (!saveHomePassword(h.c_str())) { web.send(500, "text/plain; charset=utf-8", "Save failed."); return; }
  strcpy(homePassword, h.c_str());
  web.send(200, "text/plain; charset=utf-8", h.length() ? "Saved." : "Password removed.");
}

static void emitGas() {
  if (!Gas::ENABLED) {
    emit("\"gas_m3h\":null,\"gas_cost_h\":null,\"gas_today_m3\":null,\"gas_today_cost\":null,\"gas_today_since\":null,\"gas_price\":null,\"gas_currency\":null,");
    return;
  }
  const bool cost = gasPrice > 0;
  linkOk() ? emit("\"gas_m3h\":%.2f,", gas.m3h) : emit("\"gas_m3h\":null,");
  linkOk() && cost ? emit("\"gas_cost_h\":%.2f,", gas.m3h * gasPrice) : emit("\"gas_cost_h\":null,");
  time_t now = time(nullptr);
  gas.clock(millis(), midnight(now), now);
  char since[6] = "";
  if (gas.today.day) { time_t t = gas.today.since; strftime(since, sizeof since, "%H:%M", localtime(&t)); }
  emit("\"gas_today_m3\":%.2f,\"gas_today_since\":\"%s\",", gas.today.m3, since);
  cost ? emit("\"gas_today_cost\":%.2f,\"gas_price\":%.2f,\"gas_currency\":\"" GAS_CURRENCY "\",", gas.today.m3 * gasPrice, gasPrice)
       : emit("\"gas_today_cost\":null,\"gas_price\":null,\"gas_currency\":null,");
}

static void webState() {
  jsonLen = 0;
  uint32_t sleepS = 0;
  if (web.hasArg("sleep")) sleepS = allowedSleep(web.arg("sleep").toInt());
  else { hadNoSleep = true; noSleepAt = millis(); }
  web.client().setNoDelay(true);  // full response must leave before the radio turns off
  emit("{\"time\":\"%s\",\"uptime_s\":%u,\"link_ok\":%s", formatTime(millis()).c_str(), (unsigned)(time64() / 1000000),
       linkOk() ? "true" : "false");
  if (hadCycle) {
    const uint8_t *msg = hist[(histPos + HISTORY_SIZE - 1) % HISTORY_SIZE].b;
    emit(",\"age_ms\":%u", (unsigned)(millis() - lastCycleMs));
    if (state.valid()) emit(",\"message\":\"%02X %02X %02X %02X %02X %02X %02X\"", msg[0], msg[1], msg[2], msg[3], msg[4], msg[5], msg[6]);
    else emit(",\"message\":null");
  } else emit(",\"age_ms\":null,\"message\":null");
  if (!state.valid()) emit(",\"boiler_state\":null");
  else emit(",\"boiler_state\":\"%s\"", state.v == 0 ? "idle" : state.v == 1 ? "likely tank" : state.v == 2 ? "heating" : "unknown");
  // How long the boiler has been continuously idle while the link is live.
  linkOk() && isIdle ? emit(",\"idle_s\":%u", (unsigned)((millis() - idleSince) / 1000)) : emit(",\"idle_s\":null");
  heatReq.valid() ? emit(",\"car_heat_request\":%s", heatReq.v ? "true" : "false") : emit(",\"car_heat_request\":null");
  if (mode.valid() && (mode.v == 1 || mode.v == 2)) emit(",\"mode\":\"%s\"", mode.v == 1 ? "sun" : "moon");
  else emit(",\"mode\":null");
  number("mode_raw", mode);
  fifths("setpoint_c", setpoint);
  fifths("room_c", room);
  number("heating_water_raw", water);
  // Conversions verified against one CAR display to 0.1 °C: water about 26 to 47 °C, outdoor two adjacent values. Extrapolated elsewhere.
  tenths("heating_water_c", water.valid(), water.v - 50);
  // Upper bits of b5 have only ever been seen as zero. If they mean something else, better not guess the temperature.
  tenths("outdoor_c", b4.valid() && b5.valid() && b5.v <= 3 && b5.v * 256 + b4.v <= 1000 && b5.v * 256 + b4.v > 0, b5.v * 256 + b4.v - 400);
  water.valid() ? emit(",\"heating_water_est_c\":%.0f", (water.v - 50) / 10.0) : emit(",\"heating_water_est_c\":null");  // legacy name, rounded
  number("request_raw", request);
  number("dhw_raw", dhw);
  // Line fit from five knob positions (35, 45, 50, 55, 60 °C on the CAR display), error within 1 °C.
  dhw.valid() && dhw.v >= 84 && dhw.v <= 130 ? emit(",\"dhw_setpoint_c\":%.0f", dhw.v * 0.63 - 20.1) : emit(",\"dhw_setpoint_c\":null");
  number("state_raw", state);
  number("b4", b4);
  number("b5", b5);
  number("b7", b7);
  emit(",\"cycles\":%u,\"errors\":%u,\"glitches\":%u,\"drops\":%u,\"level\":%u,\"rssi\":%d,\"memory\":%u,\"sleep_s\":%u,\"sleep_pct\":%u,\"full_power\":%s,",
       (unsigned)dec.cycles, (unsigned)dec.errors, (unsigned)dec.glitches, (unsigned)drops, (unsigned)(readInput()),
       (int)WiFi.RSSI(), (unsigned)ESP.getFreeHeap(), (unsigned)sleepS, (unsigned)sleptPct, fullPower ? "true" : "false");
  emit("\"wifi_drops\":%u,\"wifi_longest_s\":%u,\"wifi_reason\":%d,\"start\":%d,", (unsigned)wifiDrops, (unsigned)(wifiLongest / 1000), disconnectReason, resetReason());
  emitGas();
  emitControl();
  emit("}");
  sendJson(200);
  if (!radioAsleep && !offNow) {
    sleepDuration = sleepS * 1000;
    sleepQueuedAt = millis();
  }
}

static void webHistory() {
  web.client().setTimeout(1500);  // a slow client must not stall link reading
  uint16_t n = histCount, from = (histPos + HISTORY_SIZE - histCount) % HISTORY_SIZE;
  // ?since=<uptime_s>: newer rows only, so waking the radio does not re-download a full half hour
  double sinceMs = web.hasArg("since") ? atof(web.arg("since").c_str()) * 1000 + 50 : -1;
  web.setContentLength(CONTENT_LENGTH_UNKNOWN);
  web.send(200, "text/csv", "time,uptime_s,b1,b2,b3,b4,b5,b6,b7,water_raw,state\n");
  String s;
  for (uint16_t i = 0; i < n; i++) {
    const auto &h = hist[(from + i) % HISTORY_SIZE];
    uint64_t up = time64() / 1000 - (uint32_t)(millis() - h.t);
    if (up <= sinceMs) continue;
    Cycle c;
    memcpy(c.b, h.b, 7);
    char r[96];
    snprintf(r, sizeof r, "%s,%.1f,%02X,%02X,%02X,%02X,%02X,%02X,%02X,%u,%u\n", formatTime(h.t).c_str(), up / 1000.0,
             c.b[0], c.b[1], c.b[2], c.b[3], c.b[4], c.b[5], c.b[6], c.water(), c.state());
    s += r;
    if (s.length() > 1000) {
      uint32_t started = millis();
      web.sendContent(s);
      s = "";
      if (!web.client().connected() || millis() - started > 1500) { web.client().stop(); return; }
      readLink();
      expireValues();
    }
  }
  if (s.length()) web.sendContent(s);
  web.sendContent("");
  sleepQueuedAt = millis();  // any pending radio turn-off waits for this response to finish too
}

static const char PAGE[] PROGMEM = R"html(<!DOCTYPE html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>CAR reader</title><link rel="alternate" type="application/json" href="/api/state">
<style>body{font:17px/1.4 system-ui;margin:20px auto;max-width:34rem;padding:0 16px;background:#111;color:#eee}
h1{margin:0 0 4px}h2{margin:32px 0 6px;font-size:1.25rem}p{margin:6px 0}a{color:#7cf}
#w{font-size:2.6rem;font-weight:700;line-height:1.1}table{width:100%;border-collapse:collapse}td,th{padding:7px 0;border-top:1px solid #444;text-align:left;font-weight:400}
#t td+td,#m td:nth-child(3){text-align:right}#st{color:#7d9}#st.x{color:#fb7}.s{color:#aaa;font-size:.9rem}
.c,dt{font-family:ui-monospace,monospace}dt{color:#fb7;margin-top:10px}dd{margin:0}svg{width:100%;height:110px;display:block;background:#1a1a1a}
.b{white-space:nowrap;padding-left:14px}.b i{display:inline-block;width:17px;margin-right:2px;text-align:center;font-style:normal;font-family:ui-monospace,monospace;background:#2a2a2a;color:#888}
.b i.o{background:#2b6b80;color:#fff}.b i.n{outline:2px solid #fb7}.b i:nth-child(4){margin-right:9px}
#ctl button{font:inherit;font-size:1.6rem;width:64px;height:56px;border:0;border-radius:10px;background:#2b6b80;color:#fff}#ctl button:disabled{opacity:.35}
#gv{font-size:1.6rem;font-weight:700}details{margin:12px 0}input{font:inherit;padding:8px;width:11rem}form button{font:inherit;padding:8px 14px}#ch{width:22px;height:22px;vertical-align:middle}#ctl #cx{font-size:1rem;width:auto;height:auto;padding:8px 14px}#ct{display:inline-block;min-width:8.5rem;text-align:center;font-size:2rem}
@media(max-width:430px){.b i{width:13px;font-size:.85rem}}</style>
<h1>CAR reader</h1><p id="st">Loading…</p>
<div id="ctl" hidden><p class="s">Room temperature setpoint</p><button id="cm" aria-label="Decrease">−</button><b id="ct">–</b><button id="cp" aria-label="Increase">+</button>
<p id="cs" class="s"></p><button id="cx" hidden>Cancel</button>
<p><label><input type="checkbox" id="ch"> Hold my temperature even when the thermostat switches between moon and sun</label></p></div>
<div id="gs" hidden><p class="s">Gas, estimate</p><div id="gv">–</div><p class="s" id="gd"></p></div>
<p class="s">Heating water</p><div id="w">–</div><svg id="g1"></svg><p class="s">Bottom bar: orange = heating, blue = hot water heating</p>
<table id="t"></table>
<h2>Room temperature</h2><svg id="g2"></svg><p class="s">Green = room, yellow = setpoint</p>
<h2>Outdoor</h2><svg id="g3"></svg>
<h2>Last message</h2><p class="c" id="h">–</p><table id="m"></table>
<p class="s">Bytes 1 to 3 are sent by the thermostat, 4 to 7 by the boiler. Outlined bits changed compared to the previous message of the same kind; the outline stays for 15 s.</p>
<h2>For integration</h2>
<details id="se" hidden><summary>Gas price and home automation password</summary>
<form id="fp"><p>Gas price per m³, 0 shows no cost <input name="m3" inputmode="decimal" required> <button>Save</button></p></form>
<form id="fh"><p>Home automation password (username home), may only set the temperature. An empty one removes it.<br><input name="new" type="password" maxlength="32" autocomplete="new-password"> <button>Save</button></p></form>
<p id="sr" class="s"></p></details>
<p>Do not parse HTML, the same data is available as JSON: <a href="/api/state">/api/state</a> (GET, no password, polling every 2 to 10 s is enough).
The last half hour message by message as CSV: <a href="/api/history">/api/history</a>.</p>
<p>The device only listens to the link between the CAR thermostat and the Immergas boiler; it transmits nothing onto it. The ESP32-C3 version can also press + and − on the thermostat.</p>
<dl><dt>link_ok</dt><dd>true = a valid message arrived within the last 5 s. When false, do not trust the other values.</dd>
<dt>null</dt><dd>Value is unknown or older than 20 s. It is not zero.</dd>
<dt>age_ms, message</dt><dd>Time since the end of the last valid message and its bytes in hexadecimal. A message arrives every 1567 ms.</dd>
<dt>boiler_state</dt><dd>idle, heating, likely tank (hot water heating, verified), unknown. The link does not report the burner flame.</dd>
<dt>idle_s</dt><dd>How many seconds the boiler has been continuously idle, otherwise null.</dd>
<dt>car_heat_request</dt><dd>Thermostat request. The boiler state changes about 2 s later.</dd>
<dt>mode, mode_raw</dt><dd>Thermostat mode: moon (2) or sun (1). Both are likely, not verified on the display. Another number = unknown mode, in which case thermostat values are also null.</dd>
<dt>setpoint_c, room_c</dt><dd>Set and measured room temperature in °C.</dd>
<dt>heating_water_c, outdoor_c</dt><dd>Heating water and boiler outdoor sensor, 0.1 °C step. Verified against the thermostat display for water around 26 to 47 °C and two adjacent outdoor values; extrapolated elsewhere. heating_water_raw is the same as the raw bus number, heating_water_est_c is a rounded legacy name.</dd>
<dt>dhw_setpoint_c</dt><dd>Hot water setting on the thermostat, 1 °C accuracy, null outside 33 to 62 °C. This is not the tank temperature; the link does not report that.</dd>
<dt>request_raw, dhw_raw</dt><dd>Raw numbers from the thermostat, not °C.</dd>
<dt>sleep_s</dt><dd>/api/state?sleep=55 allows the reader to turn Wi-Fi off for 55 s after replying (10 to 120 s) so it does not warm the thermostat. Shows how long it will actually turn it off. 0 = will not turn off, e.g. for 2 minutes after opening this page.</dd>
<dt>gas_m3h, gas_cost_h, gas_today_m3, gas_today_cost, gas_today_since, gas_price, gas_currency</dt><dd>Estimate of the boiler's gas consumption from the heating water temperature, m³ per hour and today's total. All null until the coefficients from your own gas meter are in the firmware. Single hours can be well off. Today's total counts from gas_today_since and starts over after a power loss. Cost is null without a price.</dd>
<dt>control, target_c, presses</dt><dd>Remote temperature control via + and − buttons (ESP32-C3 only): idle, running, done or error; reason is in control_reason (while running: verifying = presses sent, waiting for confirmation). POST /api/setpoint?c=20.4 (12 to 23 °C), cancel with ?stop=1. With &hold=360 the temperature is held for at most that many minutes, across program switches too; ?hold=360 without c only extends, ?hold=0 returns the thermostat program, only-if=19 acts only while 19 is being held. Above 23 up to 25 °C only with hold, at most 4 hours and then a 2 hour pause. Sign in with username car, upload password and header X-CAR: 1. Without a hold the thermostat keeps the value until the next schedule change.</dd>
<dt>hold, hold_c, hold_by, hold_s, hold_end, program_c</dt><dd>Holding a temperature: whether it is held, at what value, who set it (home, manual, page), seconds left (null = no limit), why the last hold ended and what the thermostat program would want. Manual + and − on the thermostat change the held temperature; only during clicking are they overwritten.</dd>
<dt>full_power</dt><dd>true = Wi-Fi transmits at full power because lower power failed to connect (ESP32-C3 only).</dd>
<dt>wifi_drops, wifi_longest_s, wifi_reason, start</dt><dd>Since boot: how many times Wi-Fi dropped on its own, longest reconnect time, last disconnect reason code, and chip reset reason (ESP32: 1 = power-on, 3 = software, 9 = brownout).</dd>
<dt>sleep_pct</dt><dd>Percentage of the last Wi-Fi off period that the whole chip spent asleep. ESP32-C3 only, otherwise 0. Chip sleep is currently disabled because it restarted the board, hence 0.</dd>
<dt>/api/history?since=…</dt><dd>Only rows with uptime_s greater than the given number. After a reader restart, uptime_s starts from zero.</dd>
<dt>b4, b5, b7, state_raw</dt><dd>Boiler bytes. Upper bits of b5 and b7 and the fault code are not known yet.</dd></dl>
<script>
const $=i=>document.getElementById(i),P=[['Outdoor','outdoor_c',' °C'],['Boiler','boiler_state',''],['Idle for','idle_s',' s'],
['Thermostat requests heat','car_heat_request',''],['Thermostat mode','mode',''],['Setpoint','setpoint_c',' °C'],['Room','room_c',' °C'],['Water request, raw','request_raw',''],
['Hot water, setpoint','dhw_setpoint_c',' °C'],['Time','time',''],['Messages / errors / drops','c','']],
N=['hot water / request','room / setpoint','kind, mode and heat','outdoor, low','outdoor, high','heating water, low','state and water high'];
let tgt=null,timer=0,notice='',noticeAt=0,T0=0,D=null,cyc=-1,prev={},changed={},W=[],R=[],S=[],O=[];
function bytes(z){const b=z.split(' ').map(x=>parseInt(x,16)),d=b[2]&3,o=prev[d],now=Date.now();prev[d]=b;$('h').textContent=z;
const t=$('m');t.textContent='';b.forEach((x,i)=>{const r=t.insertRow();r.insertCell().textContent=(i+1)+'  '+N[i];const h=r.insertCell();h.className='c';h.textContent=z.split(' ')[i];
r.insertCell().textContent=x;const c=r.insertCell();c.className='b';for(let k=7;k>=0;k--){const e=document.createElement('i'),v=x>>k&1,q=(i<2?d:'')+'_'+i+'_'+k;
if(o&&(o[i]>>k&1)!=v)changed[q]=now;e.textContent=v;e.className=(v?'o':'')+(now-(changed[q]||0)<15000?' n':'');c.append(e)}});return b}
function add(t,b){if(W.length&&t<W[W.length-1][0]-5)W=[],R=[],S=[],O=[];W.push([t,((b[6]&3)*256+b[5]-50)/10,b[6]>>2]);if(b[4]<4&&b[4]+b[3])O.push([t,(b[4]*256+b[3]-400)/10]);
if([100,104].includes(b[2]&236)){if((b[2]&3)==0)R.push([t,b[1]/5]);if((b[2]&3)==1)S.push([t,b[1]/5])}
for(const a of[W,R,S,O])while(a.length&&a[0][0]<t-1860)a.shift()}
function chart(id,series,pad,bar){const g=$(id),w=g.clientWidth||300,h=110,a=series.flatMap(r=>r[0]);g.textContent='';if(a.length<2)return;
const e=(n,o,x)=>{const y=document.createElementNS('http://www.w3.org/2000/svg',n);for(const k in o)y.setAttribute(k,o[k]);if(x!=null)y.textContent=x;g.append(y)};
let lo=Math.min(...a.map(p=>p[1])),hi=Math.max(...a.map(p=>p[1]));const mid=(lo+hi)/2,r=Math.max(hi-lo,pad)/2;lo=mid-r;hi=mid+r;
const t1=Math.max(D?D.uptime_s:0,...a.map(p=>p[0])),t0=Math.min(...a.map(p=>p[0]),t1-60),X=t=>(t-t0)/(t1-t0)*(w-50),Y=v=>8+(hi-v)/(hi-lo)*(h-(bar?28:20));
if(bar)series[0][0].forEach((p,i,q)=>{if(p[2]&&q[i+1]&&q[i+1][0]-p[0]<30)e('rect',{x:X(p[0]),y:h-6,width:Math.max(1,X(q[i+1][0])-X(p[0])+.5),height:6,fill:p[2]==2?'#f93':p[2]==1?'#39f':'#f5f'})});
for(const[p,b]of series){let c='',u=null;for(const q of p){c+=(u==null||q[0]-u>30?'M':'L')+X(q[0]).toFixed(1)+' '+Y(q[1]).toFixed(1);u=q[0]}e('path',{d:c,fill:'none',stroke:b,'stroke-width':2})}
const f=v=>v.toFixed(1);e('text',{x:w-46,y:14,fill:'#aaa','font-size':12},f(hi));e('text',{x:w-46,y:h-14,fill:'#aaa','font-size':12},f(lo));
e('text',{x:4,y:h-(bar?10:4),fill:'#aaa','font-size':12},Math.round((t1-t0)/60)+' min ago')}
function draw(){chart('g1',[[W,'#7cf']],2,1);chart('g3',[[O,'#c9f']],1,0);chart('g2',[[S,'#ec5'],[R,'#7d9']],1,0)}
function age(){const z=$('st');if(!D)return;const m=D.age_ms==null?null:Math.round(D.age_ms+performance.now()-T0);z.className=D.link_ok&&m<5000?'':'x';
z.textContent=(D.link_ok&&m<5000?'Link OK. ':'No valid data from link. Input level: '+D.level+'. ')+(m==null?'':'Last message '+(m<10000?m+' ms':Math.round(m/1000)+' s')+' ago.')}
// Setpoint: clicking only changes target tgt, sent after a brief pause. The browser prompts for username and password itself.
const say=x=>{notice=x;noticeAt=Date.now()},fmt=x=>x==null?'–':x.toFixed(1)+' °C';
function controls(){if(Date.now()-noticeAt>8000)notice='';const d=D,z=!d||!d.link_ok||d.setpoint_c==null;if(d)$('ctl').hidden=d.control==null;
const b=d&&d.control=='running';$('cm').disabled=$('cp').disabled=z;$('cx').hidden=!b;$('ct').textContent=d?fmt(tgt!=null?tgt:b?d.target_c:d.setpoint_c):'–';
$('cs').textContent=!d?'':notice||(z?'Cannot set without valid link data.':tgt!=null?'Sending shortly…':b?(d.control_reason=='verifying'?'Sent, waiting for thermostat confirmation…':'Setting, thermostat currently at '+fmt(d.setpoint_c)+'…'):
d.control_reason=='cancelled'?'Cancelled.':d.control=='error'?'Failed to set '+fmt(d.target_c)+': '+d.control_reason:d.control=='done'&&d.control_reason?'Done, '+d.control_reason+'.':d.hold?'Holding '+fmt(d.hold_c)+({home:', set by home automation',manual:', set by hand on the thermostat'}[d.hold_by]||'')+(d.hold_s!=null?', '+Math.floor(d.hold_s/3600)+' h '+Math.floor(d.hold_s%3600/60)+' min left':'')+(d.program_c!=null?'. Thermostat would want '+fmt(d.program_c):'')+'.':'Stays until the next schedule change on the thermostat.'+(END[d.hold_end]||''));
$('ch').disabled=z;if(d&&!holdBusy)$('ch').checked=!!d.hold}
const END={expired:' The hold ended, time ran out.',restart:' The hold ended because the reader lost power.','cannot set':' The hold ended, the temperature could not be set.','manual out of range':' The hold ended by a manual change on the thermostat.','no program':' The hold ended, the original temperature is unknown.'};let holdBusy=false;
function step(s){if(!D||D.setpoint_c==null)return;let n=Math.round(((tgt!=null?tgt:D.control=='running'?D.target_c:D.setpoint_c)+s*.2)*5)/5;if(s<0&&n>23)n=23;
if(n<12||n>23)say('Remote setpoint is limited to 12 to 23 °C.');else{notice='';tgt=n;clearTimeout(timer);const at=Date.now();
// Sleeping phone or outage: a stale click is not sent.
timer=setTimeout(()=>{if(D&&D.link_ok&&D.setpoint_c!=null&&performance.now()-T0<6000&&Date.now()-at<5000)return send('c='+n.toFixed(1));tgt=null;say('Not sent, please try again.');controls()},1500)}controls()}
async function send(q){const c=tgt;try{const r=await fetch('/api/setpoint?'+q,{method:'POST',headers:{'X-CAR':'1'},signal:AbortSignal.timeout(60000)});
if(r.status==202){notice='';if(D)Object.assign(D,await r.json())}else say(r.status==401?'Cannot set without the right password. Username is car, password is the upload password.':await r.text())}
catch(e){say('Reader did not respond, please try again.')}if(tgt==c)tgt=null;controls()}
$('ch').onchange=async()=>{const z=$('ch').checked,c=tgt!=null?tgt:D&&(D.control=='running'?D.target_c:D.setpoint_c);clearTimeout(timer);
if(z&&!(c>=12&&c<=23)){say('Only 12 to 23 °C can be held.');return controls()}
holdBusy=true;await send(z?'c='+c.toFixed(1)+'&hold=forever':'hold=0');holdBusy=false;tgt=null;controls()};
$('cm').onclick=()=>step(-1);$('cp').onclick=()=>step(1);$('cx').onclick=()=>{clearTimeout(timer);tgt=null;send('stop=1')};
async function f(){try{const d=await(await fetch('/api/state',{signal:AbortSignal.timeout(4000)})).json();D=d;T0=performance.now();
d.c=[d.cycles,d.errors,d.drops].join(' / ');$('w').textContent=d.heating_water_c==null?'–':d.heating_water_c.toFixed(1)+' °C';
const t=$('t');t.textContent='';for(const[n,k,u]of P){const r=t.insertRow();r.insertCell().textContent=n;
let v=d[k];if(v=='likely tank')v='hot water heating';if(v===true)v='yes';if(v===false)v='no';r.insertCell().textContent=v==null||v===''?'–':v+u}
if(d.link_ok&&d.message&&d.cycles!=cyc){cyc=d.cycles;add(d.uptime_s-d.age_ms/1000,bytes(d.message))}draw();
if(!d.link_ok){$('h').textContent='–';$('m').textContent=''}age();controls();gasShow(d)}
catch(e){D=null;$('st').className='x';$('st').textContent='Reader not responding';$('w').textContent='–';$('t').textContent='';$('h').textContent='–';$('m').textContent='';controls();gasShow(null)}setTimeout(f,1000)}
function gasShow(d){const m=x=>x.toFixed(2)+(d.gas_currency?' '+d.gas_currency:'');if(d)$('gs').hidden=d.gas_today_m3==null;$('gv').textContent=d&&d.gas_m3h!=null?d.gas_m3h.toFixed(2)+' m³/h'+(d.gas_cost_h!=null?', '+m(d.gas_cost_h)+'/h':''):'–';
$('gd').textContent=d&&d.gas_today_m3!=null?'Today '+d.gas_today_m3.toFixed(2)+' m³'+(d.gas_today_cost!=null?', '+m(d.gas_today_cost):'')+(d.gas_today_since?' since '+d.gas_today_since:'')+(d.gas_price!=null?' (price '+m(d.gas_price)+'/m³)':''):'';if(d){$('se').hidden=d.control==null;$('fp').hidden=d.gas_today_m3==null}}
for(const[f,u]of[['fp','/api/price'],['fh','/api/home-password']])$(f).onsubmit=async e=>{e.preventDefault();const b=new URLSearchParams(new FormData(e.target));if(b.has('m3'))b.set('m3',b.get('m3').replace(',','.'));
try{const r=await fetch(u,{method:'POST',headers:{'X-CAR':'1'},body:b,signal:AbortSignal.timeout(60000)});$('sr').textContent=r.status==401?'Not possible without the upload password.':await r.text();if(r.ok)e.target.reset()}catch(x){$('sr').textContent='Reader did not respond, please try again.'}};
setInterval(age,100);
fetch('/api/history').then(r=>r.text()).then(x=>{const l=x.trim().split('\n').slice(1).map(r=>r.split(','));const n=[W,R,S];W=[];R=[];S=[];O=[];
for(const r of l)if(r.length==11)add(+r[1],r.slice(2,9).map(y=>parseInt(y,16)));draw()}).catch(()=>{}).finally(f)</script></html>)html";

static const char SETUP_FORM[] PROGMEM = R"html(<!DOCTYPE html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Setup</title>
<style>body{font:18px/1.4 system-ui;margin:20px;max-width:26rem}input,button{font:inherit;width:100%;padding:10px;margin:4px 0 16px;box-sizing:border-box}</style>
<h1>Wi-Fi Setup</h1><form method="post" action="/setup"><label>Network name (2.4 GHz)<input name="ssid" maxlength="32" required></label>
<label>Network password<input name="password" type="password" maxlength="63"></label>
<label>Password for uploading new firmware over Wi-Fi (optional, at least 8 characters)<input name="key" type="password" maxlength="32"></label>
<button>Save</button></form></html>)html";

static uint32_t computeChecksum() {  // FNV-1a over everything except checksum
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < offsetof(Settings, checksum); i++) h = (h ^ ((const uint8_t *)&cfg)[i]) * 16777619u;
  return h;
}

static bool saveSettings() {
  cfg.checksum = computeChecksum();
  EEPROM.put(0, cfg);
  return EEPROM.commit();
}

// Settings can only be changed over the reader's own AP, not from the network it is connected to.
static bool viaAp() { return (setupMode || apFallback) && web.client().localIP() == WiFi.softAPIP(); }

static void webRoot() { keepAwake(); web.send_P(200, "text/html", viaAp() ? SETUP_FORM : PAGE); }

static void webSetup() {
  if (!viaAp()) { web.send(403, "text/plain", "only via CAR-setup"); return; }
  // The fallback AP password is public, so an already-configured reader requires its own password. A forgotten one can only be cleared over USB (clear).
  if (apFallback && cfg.key[0] && !web.authenticate("car", cfg.key)) { web.requestAuthentication(); return; }
  String s = web.arg("ssid"), p = web.arg("password"), k = web.arg("key");
  if (!s.length() || s.length() > 32 || p.length() > 63 || k.length() > 32 || (k.length() && k.length() < 8)) {
    web.send(400, "text/plain; charset=utf-8", "Invalid input. Upload password must be at least 8 characters, or left empty.");
    return;
  }
  if (k.length() && k == homePassword) {
    web.send(400, "text/plain; charset=utf-8", "Upload password must differ from the home automation password.");
    return;
  }
  memset(&cfg, 0, sizeof cfg);
  cfg.magic = MAGIC;
  strcpy(cfg.ssid, s.c_str());
  strcpy(cfg.password, p.c_str());
  strcpy(cfg.key, k.c_str());
  if (!saveSettings()) { web.send(500, "text/plain; charset=utf-8", "Save failed, please try again."); return; }
  web.send(200, "text/plain; charset=utf-8", "Saved. The reader will restart and connect. Then open http://car-reader.local");
  restartAt = millis() + 1500;
}

static void console() {
  static String line;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch != '\n' && ch != '\r') { if (line.length() < 20) line += ch; continue; }
    if (line == "clear") {
      memset(&cfg, 0, sizeof cfg);
      saveSettings();
      saveHomePassword("");
      Serial.println("Wi-Fi forgotten, restarting.");
      restartAt = millis() + 200;
    }
    line = "";
  }
}

void setup() {
  traceInit();
  pinMode(INPUT_PIN, INPUT);  // never OUTPUT, never INPUT_PULLUP
  initButtons();
  savePower();
  initSerial();
  Serial.println("\nCAR reader, " BOARD ", receive only");
  lastEdgeLevel = readInput();
  dec.begin(micros(), lastEdgeLevel);
  attachInterrupt(digitalPinToInterrupt(INPUT_PIN), onEdge, CHANGE);

  EEPROM.begin(sizeof cfg);
  EEPROM.get(0, cfg);
  WiFi.persistent(false);
  gasPrice = loadPrice(gasPrice);
  loadHomePassword(homePassword, sizeof homePassword);
#ifdef GAS_BACKUP
  gas.restore(GAS_BACKUP);
#endif
#ifdef HOLD_BACKUP
  Hold::Record z;
  if (!hold.restore(HOLD_BACKUP, millis()) && loadHold(z)) hold.afterPowerLoss(z, millis());
#endif
  setupMode = cfg.magic != MAGIC || cfg.checksum != computeChecksum() || !cfg.ssid[0];
  if (setupMode) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("CAR-setup", "carbus25");
    setRadioPower(false);
    Serial.println("Setup: Wi-Fi CAR-setup, password carbus25, http://192.168.4.1");
  } else {
    setHostname("car-reader");
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    enableModemSleep();
    scanAllChannels(true);
    onDisconnect([](int d) { disconnectReason = d; });
    WiFi.begin(cfg.ssid, cfg.password);
    setRadioPower(false);
    syncTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org");
    if (cfg.key[0]) updater.setup(&web, "/update", "car", cfg.key);
    onUpdate(web, keepAwake);
  }
  web.on("/", HTTP_GET, webRoot);
  web.on("/setup", HTTP_POST, webSetup);
  web.on("/api/state", HTTP_GET, webState);
  web.on("/api/history", HTTP_GET, webHistory);
  web.on("/api/setpoint", HTTP_POST, webSetpoint);
  web.on("/api/crash", HTTP_GET, webCrash);
  web.on("/api/price", HTTP_POST, webPrice);
  web.on("/api/home-password", HTTP_POST, webHomePassword);
  wantHeaders(web);
  web.begin();
}

// ---- Wi-Fi diagnostics on serial; the password is never printed ----

static const char *reasonText(int d) {
  switch (d) {
    case 0: return "none yet, trying to connect";
    case 2: case 202: return "authentication rejected, probably wrong password or security";
    case 15: case 204: return "handshake timed out, probably wrong password";
    case 200: return "signal lost";
    case 201: return "network with this name not found";
  }
  return "other reason, code per chip SDK";
}

static void logWifi() {
  Serial.printf("Wi-Fi: network \"%s\" (%u chars), password %s, status %d, reason %d: %s\n", cfg.ssid, (unsigned)strlen(cfg.ssid),
                cfg.password[0] ? "set" : "EMPTY", (int)WiFi.status(), (int)disconnectReason, reasonText(disconnectReason));
}

// Once after boot when connecting fails: is the network even in range, or is there a letter-case mismatch?
static void logNetworks(int n) {
  bool exact = false;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.equalsIgnoreCase(cfg.ssid)) continue;
    bool same = s == cfg.ssid;
    exact = exact || same;
    Serial.printf("  in range \"%s\", channel %d, signal %d dBm, security %d%s\n", s.c_str(), (int)WiFi.channel(i),
                  (int)WiFi.RSSI(i), (int)WiFi.encryptionType(i), same ? "" : "  <- CASE MISMATCH");
  }
  Serial.printf("  networks found %d, exact name %s\n", n, exact ? "YES" : "NO");
  WiFi.scanDelete();
}

// Connecting to saved Wi-Fi. After 5 minutes without a connection, also enables CAR-setup and keeps retrying every minute.
static void manageWifi() {
  static bool trying = true, mdns = false;
  static uint32_t attempt = 0;
  static uint8_t scanState = 0;  // 0 not yet, 1 running, 2 done
  bool now = WiFi.status() == WL_CONNECTED;
  if (!now && millis() - wifiLogAt > 10000) {
    wifiLogAt = millis();
    logWifi();
  }
  if (!now && scanState == 0 && millis() > 20000) {
    WiFi.scanNetworks(true);
    scanState = 1;
  } else if (scanState == 1) {
    int n = WiFi.scanComplete();
    if (n != WIFI_SCAN_RUNNING) {
      logNetworks(n);
      scanState = 2;
      if (!now && !waitingForIp()) WiFi.begin(cfg.ssid, cfg.password);
    }
  }
  if (now && !wifiConnected) {
    if (millis() - disconnectedAt > wifiLongest) wifiLongest = millis() - disconnectedAt;
    if (!scanState) scanState = 2;  // scanning is only for trouble on initial connect
    Serial.println("Wi-Fi: http://" + WiFi.localIP().toString());
    if (!mdns) {  // recovers automatically on subsequent connects
      MDNS.begin("car-reader");
      MDNS.addService("http", "tcp", 80);
      mdns = true;
    }
    WiFi.setAutoReconnect(true);
  }
  if (!now && wifiConnected) {
    wifiDrops++;
    disconnectedAt = powerAt = millis();
    // Fast reconnect after sleep pins the reader to one AP. After a drop, let it pick any AP with the same SSID.
    scanAllChannels(true);
    if (!apFallback) WiFi.begin(cfg.ssid, cfg.password);
  }
  wifiConnected = now;
  // Power levels alternate because some boards fail to connect at full power. A board only waiting for DHCP gets more time.
  if (!now && millis() - powerAt > (waitingForIp() ? 40000 : 15000)) {
    powerAt = millis();
    fullPower = !fullPower;
    setRadioPower(fullPower);
    // After some disconnect reasons (e.g. 34, unacknowledged packets) the library will not retry on its own and would hang.
    if (!apFallback && scanState != 1) {
      WiFi.disconnect();
      scanAllChannels(true);
      WiFi.begin(cfg.ssid, cfg.password);
    }
  }
  if (now) {
    if (apFallback && WiFi.softAPgetStationNum() == 0) {
      WiFi.softAPdisconnect(true);
      apFallback = false;
    }
    updateMdns();
    enableModemSleep();  // /update upload disables sleep and does not restore it on error
    return;
  }
  if (millis() - disconnectedAt > 1800000 && WiFi.softAPgetStationNum() == 0) { trace(101, disconnectedAt); ESP.restart(); }  // an embedded reader cannot easily be power-cycled
  if (!apFallback) {
    if (millis() - disconnectedAt < 300000) return;
    WiFi.setAutoReconnect(false);
    WiFi.disconnect();
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP("CAR-setup", "carbus25");
    Serial.println("Wi-Fi connection failed, enabling CAR-setup, http://192.168.4.1");
    apFallback = true;
    trying = false;
    attempt = millis();
  } else if (trying && millis() - attempt > 20000) {
    WiFi.disconnect();  // scanning would disrupt a phone connected to CAR-setup
    trying = false;
  } else if (!trying && millis() - attempt > 60000 && WiFi.softAPgetStationNum() == 0) {
    WiFi.begin(cfg.ssid, cfg.password);
    trying = true;
    attempt = millis();
  }
}

// Turning radio off and on as agreed in the response. Fast reconnect on the last channel, falling back to full scan after 8 s (different AP).
static void manageRadio() {
  static int channel = 0;
  static uint8_t bssid[6];
  static bool fast = false;
  static uint8_t wakeCount = 0;
  if (millis() > AWAKE_MS) warmedUp = true;
  if (!radioAsleep && sleepDuration && millis() - sleepQueuedAt >= 1000) {  // response still going out
    const uint8_t *ap = WiFi.BSSID();
    if (WiFi.status() == WL_CONNECTED && ap && (offNow || allowedSleep(1))) {
      offNow = false;
      // On weak signal and every 20th sleep, scan again for a possibly better AP.
      fast = WiFi.RSSI() > -75 && ++wakeCount % 20;
      channel = WiFi.channel();
      memcpy(bssid, ap, 6);
      sleptAt = millis();
      sleptUs = 0;
      radioAsleep = true;
      trace(1);
      radioOff();
      trace(2);
    } else { sleepDuration = 0; offNow = false; }
  }
  if (radioAsleep) {
    if (millis() - sleptAt < sleepDuration) return;
    sleptPct = sleptUs / 10 / (millis() - sleptAt);
    sleepDuration = 0;
    radioAsleep = wifiConnected = false;
    disconnectedAt = powerAt = wifiLogAt = sleptAt = millis();
    trace(5);
    radioOn();
    trace(6);
    scanAllChannels(!fast);
    if (fast) WiFi.begin(cfg.ssid, cfg.password, channel, bssid);
    else WiFi.begin(cfg.ssid, cfg.password);
    setRadioPower(fullPower);
  } else if (fast) {
    if (WiFi.status() == WL_CONNECTED) fast = false;
    else if (millis() - sleptAt > 8000 && !waitingForIp()) { fast = false; scanAllChannels(true); WiFi.begin(cfg.ssid, cfg.password); }
  }
}

// With radio off, ESP32-C3 can sleep the whole chip and wake on every link transition. An element lasts 6 ms, wake takes a fraction of a ms.
static void idleWait() {
  if (!radioAsleep || !canSleep()) { delay(LOOP_DELAY_MS); return; }
  noInterrupts();
  bool level = lastEdgeLevel, changed = readInput() != level;
  if (changed) onEdge();
  interrupts();
  if (changed || tail != head) return;  // process first
  uint64_t fromUs = time64();
  sleepUntilEdge(50000, level);  // sleeping longer would delay closing a message after idle
  sleptUs += time64() - fromUs;
  noInterrupts();
  if (readInput() != lastEdgeLevel) onEdge();
  interrupts();
}

void loop() {
  static uint32_t logAt = 0;
  readLink();
  expireValues();
  if (!radioAsleep) web.handleClient();  // nobody can connect without radio, and web handling would only delay sleep
  console();
  if (!setupMode) {
    manageRadio();
    if (!radioAsleep) manageWifi();
  }
  if (!alive && millis() - logAt > 10000) {
    logAt = millis();
    Serial.printf("no valid data, input level %u, errors %u, glitches %u\n", (unsigned)(readInput()),
                  (unsigned)dec.errors, (unsigned)dec.glitches);
  }
  manageHold();
  setButton(control.tick(millis(), linkOk() && setpoint.valid() && mode.valid(), setpoint.v, setpoint.t, mode.v));
  if (restartAt && (int32_t)(millis() - restartAt) >= 0) { trace(102, restartAt); ESP.restart(); }
  // Longer delay = less CPU work and more chances to sleep the radio, so the reader runs cooler.
  // Does not delay link reading: edges are captured in the ISR and EDGE_QUEUE holds seconds of traffic.
  idleWait();
}
