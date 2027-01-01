// CAR-BUS cycle decoder from edges at point 2 (receiver output in CAR, idle = 1).
// No Arduino dependency; tested on PC against a synthetic link (tests/firmware).
//
// Cycle = 56 bits (7 bytes, most significant bit first) followed by about 200 ms of idle.
// A bit has 4 elements, nominally 6.144 ms (measured 6.12 to 6.14): 0011 = 0, 0101 = 1. Each bit also carries its
// complement, so most corruption is detected. There is no other checksum.
#pragma once
#include <stdint.h>
#include <string.h>

struct Cycle {
  uint8_t b[7];
  uint32_t t;                                               // timestamp of last edge in µs
  uint8_t kind() const { return b[2] & 3; }                 // what bytes 1 and 2 carry
  // Byte 3 = 011Trrdd: T = heat request, rr = thermostat mode, dd = kind.
  uint8_t mode() const { return b[2] >> 2 & 3; }            // likely 2 = moon and 1 = sun; 0 and 3 were not seen
  bool known() const { return (b[2] & 0xE0) == 0x60 && (mode() == 1 || mode() == 2); }
  bool heatRequest() const { return b[2] & 0x10; }          // CAR requests heat
  uint16_t water() const { return (uint16_t)((b[6] & 3) << 8 | b[5]); }  // heating water temperature in 0.1 °C + 50
  uint8_t state() const { return b[6] >> 2; }               // 0 idle, 2 heating, 1 hot water tank, other unknown
};

class Decoder {
 public:
  static constexpr uint32_t ELEMENT_US = 6144, GLITCH_US = 1000, IDLE_US = 100000;
  static constexpr int32_t TOLERANCE_US = 2040;  // interval further from an element multiple is corrupted
  uint32_t cycles = 0, errors = 0, glitches = 0;

  void begin(uint32_t t, bool level) {
    raw_ = level_ = level;
    t_ = t;
    pending_ = sync_ = false;
    n_ = 0;
  }

  // Edge at time t (µs, wrap-safe). Returns true when a complete cycle is ready in c.
  bool edge(uint32_t t, bool level, Cycle &c) {
    if (level == raw_) return false;
    raw_ = level;
    if (pending_ && t - tPending_ < GLITCH_US) {  // bounced right back
      pending_ = false;
      glitches++;
      return false;
    }
    bool done = pending_ && commit(c);
    pending_ = true;
    tPending_ = t;
    return done;
  }

  // Call regularly; closes a cycle after idle.
  bool tick(uint32_t t, Cycle &c) {
    if (pending_) {
      if (t - tPending_ < GLITCH_US) return false;
      pending_ = false;
      if (commit(c)) return true;
    }
    return level_ && t - t_ >= IDLE_US && finish(c, t_);
  }

 private:
  bool raw_ = true, level_ = true, pending_ = false, sync_ = false, half_ = false;
  uint32_t t_ = 0, tPending_ = 0;
  uint8_t n_ = 0, idleCount_ = 0;
  uint8_t b_[7] = {};

  void error() { if (sync_) errors++; sync_ = false; }

  void pushBit(bool v) {
    if (n_ >= 56) return error();
    if (v) b_[n_ / 8] |= 0x80 >> (n_ % 8);
    n_++;
    half_ = false;
    idleCount_ = v ? 1 : 2;
  }

  bool finish(Cycle &c, uint32_t t) {
    if (!sync_) return false;
    if (n_ != 56 || half_) { error(); return false; }
    sync_ = false;
    memcpy(c.b, b_, 7);
    c.t = t;
    cycles++;
    return true;
  }

  // Valid edge at tPending_: interval at level_ has ended.
  bool commit(Cycle &c) {
    uint32_t d = tPending_ - t_, elements = (d + ELEMENT_US / 2) / ELEMENT_US, prevT = t_;
    int32_t deviation = (int32_t)(d - elements * ELEMENT_US);
    bool wasHigh = level_, done = false;
    level_ = !level_;
    t_ = tPending_;
    if (wasHigh) {
      if (d >= IDLE_US) {
        done = finish(c, prevT);
        sync_ = true;
        n_ = 0;
        half_ = false;
        memset(b_, 0, 7);
      } else if (sync_ && (elements != idleCount_ || deviation > TOLERANCE_US || deviation < -TOLERANCE_US)) error();
    } else if (sync_) {
      if (deviation > TOLERANCE_US || deviation < -TOLERANCE_US) { error(); return done; }
      if (elements == 2 && !half_) pushBit(0);
      else if (elements == 1 && half_) pushBit(1);
      else if (elements == 1) { half_ = true; idleCount_ = 1; }
      else error();
    }
    return done;
  }
};
