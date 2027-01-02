// Setting temperature on the CAR thermostat with + and − button presses, closed-loop using what the thermostat reports on the link.
// No Arduino dependency; tested on PC against a thermostat model (tests/firmware/buttons.cpp).
//
// Computes the required presses, sends them in one batch, then verifies the result on the link. Corrects any remaining difference.
// Measured 2026-12-31: one press = 0.1 °C, link reports in 0.2 °C steps once per 6.3 s and reflected a press after 4.2 to 6.5 s.
// If the value does not move, moves the wrong way, or takes too long, stops with an error and presses no further.
#pragma once
#include <stdint.h>

class ButtonController {
 public:
  enum State : uint8_t { IDLE, RUNNING, DONE, ERROR };
  // Temperatures are in fifths of °C, same as on the link.
  static constexpr int TARGET_MIN = 12 * 5, TARGET_MAX = 23 * 5;  // house must neither freeze nor overheat
  static constexpr int BOOST_MAX = 25 * 5;      // higher only for a limited time, guarded by Hold
  static constexpr uint32_t PRESS_MS = 200;     // 100 and 150 ms were often missed by the thermostat
  static constexpr uint32_t GAP_MS = 500;       // measured: 50 of 50 presses; with 300 ms gap only 6 of 10. Capacitor mostly discharges in between.
  static constexpr uint32_t SETTLE_MS = 6500;   // an older reading from the link may not reflect the press yet
  static constexpr uint32_t LIMIT_MS = 600000;
  static constexpr int PRESSES_MAX = 150, BATCH_MAX = 10, STALLS_MAX = 3;  // if thermostat does not respond, at most 10 + 2 + 2 presses
  static constexpr float STEP = 0.5f;           // fifths of °C per press
  static constexpr int OVERSHOOT_MAX = 3;       // 0.6 °C; a single press will not change by more

  State state = IDLE;
  const char *reason = "";
  bool wrongWay = false;  // ended because the temperature moves the other way
  bool deaf = false;      // ended because the thermostat does not respond to presses
  int target = 0, presses = 0;

  bool start(int c, uint32_t now, int highest = TARGET_MAX) {
    if (c < TARGET_MIN || c > highest) return false;
    if (state == RUNNING && c == target) return true;  // repeated command must not restart, or it would never begin
    target = c;
    presses = batch_ = left_ = stalls_ = 0;
    step_ = STEP;
    dir_ = 0;
    holding_ = false;
    startedAt_ = now;
    // Start immediately, except after recent presses wait for a reading that already reflects them.
    since_ = pressed_ && now - lastPress_ < 30000 ? lastPress_ : now - 30000;
    mode_ = -1;
    reason = "";
    wrongWay = deaf = false;
    state = RUNNING;
    return true;
  }

  void stop(const char *why) {
    if (state == RUNNING) finish(ERROR, why);
  }

  // Call continuously. Returns which button should be held: 1 = plus, −1 = minus, 0 = none.
  int tick(uint32_t now, bool valid, int current, uint32_t readingTime, int mode) {
    if (state != RUNNING) return 0;
    if (now - startedAt_ > LIMIT_MS) return finish(ERROR, "taking too long");
    if (!valid) return finish(ERROR, "thermostat not reporting setpoint");
    if (mode_ < 0) mode_ = mode;
    else if (mode != mode_) return finish(ERROR, "thermostat changed mode meanwhile");
    if (holding_) {
      if (now - since_ < PRESS_MS) return dir_;
      holding_ = false;
      since_ = lastPress_ = now;
      if (!left_) reason = "verifying";  // all sent, waiting for link reading
      return 0;
    }
    if (left_) {
      if (now - since_ < GAP_MS) return 0;
      if (presses >= PRESSES_MAX) return finish(ERROR, "too many presses");
      left_--;
      presses++;
      holding_ = pressed_ = true;
      since_ = lastPress_ = now;
      return dir_;
    }
    if ((int32_t)(readingTime - since_) < (int32_t)SETTLE_MS) return 0;  // wait for fresh reading
    if (batch_) {
      int delta = (current - before_) * dir_;
      if (delta < 0) wrongWay = true;
      if (delta < 0) return finish(ERROR, "value moving wrong way, swapped buttons?");
      if (!delta) {
        deaf = ++stalls_ >= STALLS_MAX;
        if (deaf) return finish(ERROR, "thermostat not responding to presses");
      } else {
        stalls_ = 0;
        int over = (current - target) * dir_;
        // Larger step than expected: either visible despite link rounding, or presses overshot target.
        if (delta - 1 > batch_ * step_ || (over > 0 && delta > batch_ * step_)) step_ = (float)delta / batch_;
        if (over > OVERSHOOT_MAX && batch_ == 1) return finish(ERROR, "setpoint changed externally");
        if (over > 0 && batch_ == 1) return finish(DONE, "closest possible value");
      }
    }
    int diff = target - current;
    // A reading from before the command may not reflect a manual change. Therefore only report "done" with no press from a fresh reading.
    if (!diff && !presses && (int32_t)(readingTime - startedAt_) < (int32_t)SETTLE_MS) return 0;
    if (!diff) return finish(DONE, "");
    dir_ = diff > 0 ? 1 : -1;
    int count = (int)(diff * dir_ / step_);
    if (stalls_ && count > 2) count = 2;  // not responding, try carefully
    reason = "";
    batch_ = left_ = count < 1 ? 1 : count > BATCH_MAX ? BATCH_MAX : count;
    before_ = current;
    since_ = now - GAP_MS;
    return 0;
  }

 private:
  int dir_ = 0, batch_ = 0, left_ = 0, stalls_ = 0, before_ = 0, mode_ = -1;
  float step_ = 0;
  bool holding_ = false, pressed_ = false;
  uint32_t startedAt_ = 0, since_ = 0, lastPress_ = 0;
  int finish(State s, const char *why) {
    state = s;
    reason = why;
    holding_ = false;
    left_ = 0;
    return 0;
  }
};
