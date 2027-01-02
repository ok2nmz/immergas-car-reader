// Gas consumption estimate from the heating water temperature. No Arduino dependency; tested on PC (tests/firmware/gas.cpp).
//
// The link shows neither the flame, the flow nor the return temperature. The coefficients live in gas_config.h and must be fitted to
// your own gas meter (see README). Without them the estimate is off.
#pragma once
#include <stdint.h>
#include <string.h>
#include "gas_config.h"

class Gas {
 public:
  static constexpr float PER_DEGREE = GAS_PER_DEGREE, PER_WARMING = GAS_PER_WARMING, TANK = GAS_TANK, MAX = GAS_MAX;
  static constexpr bool ENABLED = PER_DEGREE > 0;
  static_assert(!ENABLED || MAX > 0, "gas_config.h: set GAS_MAX too");
  struct Day { uint32_t magic, day, since; float m3; uint32_t checksum; };  // day = today's midnight, since = when counting started (both Unix time)

  float m3h = 0;
  Day today = {};

  // After a restart continues today's total if the record is intact.
  void restore(const Day &d) { if (d.magic == MAGIC && d.checksum == sum(d) && d.m3 >= 0 && d.m3 < 100) today = d; }

  // A new day clears the total even while the link is down. midnight and now are 0 until internet time is available.
  void clock(uint32_t ms, uint32_t midnight, uint32_t now) {
    if (!midnight || today.day == midnight) return;
    // If the time has only just become known, counting started earlier. What falls into the previous day does not belong to today.
    uint32_t since = !today.day && seen_ ? now - (ms - first_) / 1000 : now;
    if (today.day || since < midnight) {
      today.m3 = 0;
      since = now;
    }
    today.day = midnight;
    today.since = since;
    today.magic = MAGIC;
    today.checksum = sum(today);
  }

  // After every valid message. ms = millis(), state 2 = heating, 1 = tank.
  void message(uint32_t ms, float water, float room, int state, uint32_t midnight, uint32_t now) {
    clock(ms, midnight, now);
    if (!seen_) first_ = ms;
    uint32_t dt = ms - last_;
    if (!n_ || dt > 60000) n_ = 0;  // after a link outage the temperature slope starts over
    if (!n_ || ms - t_[(pos_ + SAMPLES - 1) % SAMPLES] >= 60000) {
      t_[pos_] = ms;
      v_[pos_] = water;
      pos_ = (pos_ + 1) % SAMPLES;
      if (n_ < SAMPLES) n_++;
    }
    uint32_t age = ms - t_[(pos_ + SAMPLES - n_) % SAMPLES];
    float slope = age >= 120000 ? (water - v_[(pos_ + SAMPLES - n_) % SAMPLES]) * 3600000.0f / age : 0;
    float x = state == 2 ? PER_DEGREE * (water > room ? water - room : 0) + PER_WARMING * slope : state == 1 ? TANK : 0;
    m3h = x < 0 ? 0 : x > MAX ? MAX : x;
    if (seen_ && dt < 10000) today.m3 += m3h * dt / 3600000.0f;
    seen_ = true;
    last_ = ms;
    today.magic = MAGIC;
    today.checksum = sum(today);
  }

 private:
  static constexpr uint32_t MAGIC = 0x914E0001;
  static constexpr int SAMPLES = 11;  // one-minute samples
  uint32_t t_[SAMPLES] = {}, last_ = 0, first_ = 0;
  float v_[SAMPLES] = {};
  int pos_ = 0, n_ = 0;
  bool seen_ = false;
  static uint32_t sum(const Day &d) {
    uint32_t x;
    memcpy(&x, &d.m3, 4);
    return (d.magic * 31 + d.day) * 31 + d.since * 7 + x + 0x5A5A;
  }
};
