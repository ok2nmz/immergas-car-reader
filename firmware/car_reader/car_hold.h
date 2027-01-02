// Holding a temperature: when the thermostat switches between moon and sun, the value wanted by a person or by home automation is clicked back.
// No Arduino dependency; tested on PC against a thermostat model (tests/firmware/hold.cpp).
//
// Three states: NONE (thermostat runs on its own), HOLDING and RETURNING (hold ended, the program temperature is being restored). Returning is
// also retried and survives a restart, otherwise a raised temperature would stay on the thermostat. It ends once done or when the thermostat switches program.
// Flag raised_ = the board raised the thermostat above 23 °C. Until the link confirms at most 23 °C or the thermostat switches program, every
// ending leads to RETURNING and keeps being retried, even after a restart and a power loss.
// Manual + or − on the thermostat wins: its value becomes the held one. But a change made right during clicking
// or during a link outage longer than a minute loses, it cannot be told apart from a thermostat restart.
// Boost (above 23 °C) is for times when air conditioning fools the room sensor and the boiler should run anyway. At most 4 hours, then
// a 2 hour pause, even if home automation asks for more.
#pragma once
#include <stdint.h>
#include <string.h>
#include "car_buttons.h"

class Hold {
 public:
  static constexpr uint32_t FOREVER = 0xFFFFFFFF;  // no time limit
  static constexpr uint32_t SETTLE_MS = 7500;  // after a program switch the link reports the new setpoint within 6.3 s
  static constexpr uint32_t MANUAL_MS = 15000;  // how long a different value must last to count as a manual change
  static constexpr uint32_t OUTAGE_MS = 60000;   // after a longer link outage nobody knows what happened to the thermostat
  static constexpr uint32_t BOOST_MS = 4 * 3600000u, PAUSE_MS = 2 * 3600000u;
  static constexpr uint32_t DEAF_MS = 1800000;  // after three failures ignore further commands for a while
  static constexpr uint32_t SWAPPED_MS = 24 * 3600000u;  // temperature went the wrong way twice in a row: no presses at all for a day
  enum State : uint8_t { NONE, HOLDING, RETURNING };
  enum Who : uint8_t { NOBODY, HOME, MANUAL, PAGE };
  struct Record { uint32_t magic; int32_t state, target, program, mode, by, raised, attempts, switched; uint32_t left, boost, pause, ban, wait, checksum; };

  State state = NONE;
  int target = 0;  // in fifths of °C; when RETURNING, where it returns to
  int program = -1;  // what the thermostat wanted, −1 = unknown
  Who by = NOBODY;  // who set the target last
  const char *end = "";  // why the hold ended

  bool active() const { return state == HOLDING; }

  // Why it is not possible now, nullptr = it is. For a boost, duration counts together with the time already running.
  const char *denied(int c, uint32_t duration, uint32_t now) const {
    if (c < ButtonController::TARGET_MIN || c > ButtonController::BOOST_MAX) return "Expected c = 12 to 25 °C, e.g. c=20.4";
    if (ban(now)) return "thermostat not responding to presses correctly, try again later";
    if (c <= ButtonController::TARGET_MAX) return nullptr;
    if (duration > BOOST_MS || (boost() && now - boostAt_ + duration > BOOST_MS)) return "above 23 °C at most 4 hours";
    if (!boost() && pause(now)) return "2 hour pause required after a boost";
    return nullptr;
  }
  // One-time setting without a hold. Call only when nothing is held. Returns why it is not possible.
  const char *once(ButtonController &r, int c, uint32_t now) {
    if (const char *why = denied(c, 0, now)) return why;
    if (c > ButtonController::TARGET_MAX) return "above 23 °C only with hold";
    if (state == RETURNING) raised_ ? (void)0 : clear();
    if (state == RETURNING) return "restoring temperature after a boost, try again shortly";
    r.start(c, now);
    once_ = true;
    return nullptr;
  }
  // Start of a hold, change of target and extension.
  bool begin(ButtonController &r, int c, uint32_t duration, Who k, uint32_t now, bool valid, int current) {
    if (denied(c, duration, now)) return false;
    bool same = state == HOLDING && target == c;
    if (state == NONE) program = settling_ || !valid || unsure_ ? -1 : r.state == ButtonController::RUNNING ? r.target : current;
    if (state == RETURNING) program = settling_ && switched_ ? -1 : target;
    if (c > ButtonController::TARGET_MAX && !boost()) boostAt_ = now;
    if (c <= ButtonController::TARGET_MAX) boostEnd(now);
    state = HOLDING;
    target = c;
    by = k;
    end = "";
    duration_ = duration;
    since_ = now;
    if (same) return true;  // a repeated command must not press again or clear the attempt count
    // A new target does not mean the thermostat started to listen: only success clears the attempt count, and a running delay stays in force.
    if (r.state == ButtonController::RUNNING && waiting_ && attempts_ && ++changes_ <= 10) attempts_--;
    if (postponed_) return true;
    if (valid && !settling_ && !unsure_) press(r, now);
    else {  // clicks once it is certain what the thermostat shows
      waiting_ = other_ = false;
      unsure_ = true;
    }
    return true;
  }
  bool extend(uint32_t duration, uint32_t now) {
    if (state != HOLDING || denied(target, duration, now)) return false;
    duration_ = duration;
    since_ = now;
    return true;
  }
  // End of a hold with return to the thermostat program.
  void release(const char *why, uint32_t now) {
    if (state != HOLDING) return;
    int to = program;
    end = why;
    if (to < 0 && !(settling_ && switched_)) {  // nothing known to return to
      end = "no program";
    }
    boostEnd(now);
    giveBack(to);
  }
  // End without further presses. A boost is always returned.
  void drop(const char *why, uint32_t now) {
    if (state == HOLDING && raised_) return release(why, now);
    if (state == HOLDING) end = why;
    if (raised_) {  // returning after a boost, cannot be cancelled
      waiting_ = false;
      return;
    }
    clear();
  }
  uint32_t duration() const { return state == HOLDING ? duration_ : 0; }
  uint32_t left(uint32_t now) const { return state != HOLDING ? 0 : duration_ == FOREVER ? FOREVER : now - since_ >= duration_ ? 0 : duration_ - (now - since_); }

  // Call continuously, even when nothing is held, before ButtonController::tick with the same readings.
  void tick(ButtonController &r, uint32_t now, bool valid, int current, uint32_t readingTime, int mode) {
    if (pausing_ && now - pauseAt_ >= pauseMs_) pausing_ = false;  // before millis() wraps
    if (banned_ && now - banAt_ >= banMs_) banned_ = false;
    if (state == HOLDING && !left(now)) release("expired", now);
    if (!valid || (mode != 1 && mode != 2)) {
      if (valid) unsure_ = true;  // thermostat is starting up
      if (!offline_) offlineAt_ = now;
      offline_ = true;
      if (now - offlineAt_ > OUTAGE_MS) unsure_ = true;
      return;
    }
    bool wasOffline = offline_;
    offline_ = false;
    if (mode != mode_ || unsure_) {
      switched_ = (settling_ && switched_) || (mode_ && mode != mode_);
      mode_ = mode;
      unsure_ = false;
      settling_ = true;
      changedAt_ = now;
      if (switched_) {  // the thermostat just set its own temperature, nobody wants the old one any more
        if (state == HOLDING) program = -1;
        attempts_ = 0;
        if (!boost()) raised_ = false;
      }
    }
    if (settling_) {
      if ((int32_t)(readingTime - changedAt_) < (int32_t)SETTLE_MS) return;
      settling_ = waiting_ = other_ = false;
      if (state == RETURNING && switched_) clear();
      if (state == HOLDING && program < 0 && !(raised_ && current > ButtonController::TARGET_MAX)) program = current;
      if (state == NONE) return;
      if (current == target) settled();
      else if (postponed_ && !switched_) {  // neither an outage nor a restart bypasses or prolongs the delay
        waiting_ = true;
        postponedC_ = current;
      } else if (attempts_ && !switched_) postpone(now, current);
      else press(r, now);
      return;
    }
    if (r.state == ButtonController::RUNNING) {
      if (state == RETURNING && r.target != target) {  // released while pressing: do not finish the old target first
        if (attempts_ && ++changes_ <= 10) attempts_--;
        press(r, now);
      }
      return;
    }
    if (once_ && state == NONE) {
      once_ = false;
      onceDeaf_ = r.deaf ? onceDeaf_ + 1 : r.state == ButtonController::DONE ? 0 : onceDeaf_;
      if (onceDeaf_ >= 3) {
        ban(now, DEAF_MS);
        onceDeaf_ = 0;
      }
      if (r.state == ButtonController::DONE) wrongWay_ = 0;
      else if (r.wrongWay && ++wrongWay_ >= 2) {
        ban(now, SWAPPED_MS);
        wrongWay_ = 0;
      }
    }
    if (state == NONE) return;
    if (state == RETURNING && raised_ && target == ButtonController::TARGET_MAX && current <= target) return clear();  // substitute target: only downwards
    if (waiting_ && !postponed_) {
      if (r.state == ButtonController::DONE || current == target) return settled();
      wrongWay_ = r.wrongWay ? wrongWay_ + 1 : 0;
      if (wrongWay_ >= 2) {
        ban(now, SWAPPED_MS);
        wrongWay_ = 0;
        if (state == HOLDING) release("cannot set", now);
        postpone(now, current);
        return;
      }
      if (wasOffline && ++offlineTries_ <= 3) {  // interrupted by a link outage, not the thermostat's fault
        if (attempts_) attempts_--;
        return press(r, now);
      }
      if (attempts_ >= 3 && state == HOLDING) {
        ban(now, DEAF_MS);
        drop("cannot set", now);
      } else if (attempts_ >= 6 && !raised_) clear();
      if (state != NONE) postpone(now, current);
      return;
    }
    if (current == target) return settled();
    if (postponed_) {
      if (!wait(now)) return press(r, now);
      if (current == postponedC_) {  // still what the last attempt left behind
        other_ = false;
        return;
      }
    } else if (state == RETURNING) return press(r, now);
    if (!other_ || current != otherC_) {
      other_ = true;
      otherC_ = current;
      otherAt_ = now;
    } else if ((int32_t)(readingTime - otherAt_) >= (int32_t)MANUAL_MS) {
      other_ = false;
      if (current <= ButtonController::TARGET_MAX) raised_ = false;
      if (state == RETURNING) {
        if (!raised_) clear();  // a person set their own value meanwhile
      } else if (current > (boost() ? ButtonController::BOOST_MAX : ButtonController::TARGET_MAX) && raised_) {
        release("manual out of range", now);  // the board raised it, so the board must return it
      } else if (current < ButtonController::TARGET_MIN || current > ButtonController::BOOST_MAX || (current > ButtonController::TARGET_MAX && !boost())) {
        end = "manual out of range";  // a person asked for something the board may not hold: leave it to them
        clear();
      } else {
        if (current <= ButtonController::TARGET_MAX) boostEnd(now);
        target = current;
        by = MANUAL;
        settled();
      }
    }
  }

  Record record(uint32_t now) const {
    Record z = {MAGIC, state, target, program, mode_, by, raised_, attempts_, settling_ && switched_, left(now), boost() ? now - boostAt_ : 0, pause(now), ban(now), wait(now), 0};
    z.checksum = sum(z);
    return z;
  }
  // After a restart. true = the record is intact, even if it says nothing is held.
  bool restore(const Record &z, uint32_t now) {
    if (z.magic != MAGIC || z.checksum != sum(z) || z.state < NONE || z.state > RETURNING) return false;
    if (z.state != NONE && (z.target < ButtonController::TARGET_MIN || z.target > ButtonController::BOOST_MAX)) return false;
    state = (State)z.state;
    target = z.target;
    program = z.program;
    by = (Who)z.by;
    mode_ = z.mode;
    duration_ = z.left;
    since_ = now;
    boostAt_ = now - z.boost;
    if (z.pause) {
      pausing_ = true;
      pauseAt_ = now;
      pauseMs_ = z.pause;
    }
    if (z.ban) ban(now, z.ban);
    if (z.wait && state != NONE) {  // waiting for the next attempt goes on, otherwise frequent restarts would put it off forever
      postponed_ = true;
      postponedAt_ = now;
      waitMs_ = z.wait;
    }
    raised_ = z.raised;
    attempts_ = z.attempts;
    settling_ = switched_ = z.switched;
    unsure_ = true;
    return true;
  }
  // After a power loss its length is unknown: a time-limited hold ends and returns the program.
  void afterPowerLoss(const Record &z, uint32_t now) {
    if (restore(z, now) && z.left != FOREVER) release("restart", now);
  }
  // What belongs in permanent storage. Call after every tick(); written only on change, so a few writes a day.
  enum Memory : uint8_t { KEEP, STORE, ERASE };
  Memory memory(uint32_t now, Record &z) {
    bool wanted = state != NONE || raised_ || pause(now) || ban(now);
    uint32_t cur[9] = {(uint32_t)wanted, wanted ? state : 0u, wanted ? (uint32_t)target : 0, wanted ? (uint32_t)program : 0, wanted ? (uint32_t)mode_ : 0, wanted ? (uint32_t)raised_ : 0, wanted ? duration() : 0, pause(now) > 0, ban(now) ? banMs_ : 0};
    if (known_ && !memcmp(cur, stored_, sizeof stored_)) return KEEP;
    known_ = true;
    memcpy(stored_, cur, sizeof stored_);
    z = record(now);
    return wanted ? STORE : ERASE;
  }

 private:
  static constexpr uint32_t MAGIC = 0xD2900006;
  static uint32_t sum(const Record &z) {
    uint32_t w[sizeof(Record) / 4], s = 0x1234;
    memcpy(w, &z, sizeof w);
    for (size_t i = 0; i + 1 < sizeof w / 4; i++) s = s * 31 + w[i];
    return s;
  }
  uint32_t wait(uint32_t now) const { return postponed_ && now - postponedAt_ < waitMs_ ? waitMs_ - (now - postponedAt_) : 0; }
  bool boost() const { return state == HOLDING && target > ButtonController::TARGET_MAX; }
  uint32_t pause(uint32_t now) const { return pausing_ && now - pauseAt_ < pauseMs_ ? pauseMs_ - (now - pauseAt_) : 0; }
  void boostEnd(uint32_t now) {
    if (!boost()) return;
    pausing_ = true;
    pauseAt_ = now;
    pauseMs_ = PAUSE_MS;
  }
  uint32_t ban(uint32_t now) const { return banned_ && now - banAt_ < banMs_ ? banMs_ - (now - banAt_) : 0; }
  void ban(uint32_t now, uint32_t ms) {
    if (ban(now) > ms) return;
    banned_ = true;
    banAt_ = now;
    banMs_ = ms;
  }
  void giveBack(int to) {
    if (to < 0 && raised_) to = ButtonController::TARGET_MAX;  // unknown where to, but 25 must not stay there
    by = NOBODY;
    program = -1;
    waiting_ = other_ = postponed_ = false;
    state = to < 0 ? NONE : RETURNING;
    target = to < 0 ? 0 : to < ButtonController::TARGET_MIN ? ButtonController::TARGET_MIN : to > ButtonController::TARGET_MAX ? ButtonController::TARGET_MAX : to;  // above 23 °C only as a boost
  }
  // The thermostat shows what it should.
  void settled() {
    waiting_ = other_ = postponed_ = false;
    attempts_ = offlineTries_ = wrongWay_ = changes_ = 0;
    if (target <= ButtonController::TARGET_MAX) raised_ = false;
    if (state == RETURNING) clear();
  }
  void postpone(uint32_t now, int current) {
    waiting_ = postponed_ = true;
    other_ = false;
    postponedAt_ = now;
    waitMs_ = attempts_ <= 1 ? 60000u : attempts_ == 2 ? 300000u : attempts_ < 6 ? 1800000u : 7200000u;
    postponedC_ = current;
  }
  void clear() {
    state = NONE;
    target = 0;
    by = NOBODY;
    program = -1;
    waiting_ = other_ = postponed_ = raised_ = false;
    attempts_ = offlineTries_ = 0;
  }
  void press(ButtonController &r, uint32_t now) {
    if (ban(now) > DEAF_MS) return postpone(now, -1);  // swapped buttons: nothing for a day, not even after a restart
    if (target > ButtonController::TARGET_MAX) raised_ = true;
    attempts_++;  // counted at the start already, so a restart cannot bypass the limit
    r.start(target, now, ButtonController::BOOST_MAX);
    waiting_ = true;
    other_ = postponed_ = false;
  }
  uint32_t stored_[9] = {};
  bool known_ = false;
  int mode_ = 0, attempts_ = 0, offlineTries_ = 0, wrongWay_ = 0, changes_ = 0, onceDeaf_ = 0, otherC_ = 0, postponedC_ = 0;
  uint32_t since_ = 0, duration_ = 0, changedAt_ = 0, postponedAt_ = 0, waitMs_ = 0, otherAt_ = 0, offlineAt_ = 0, boostAt_ = 0, pauseAt_ = 0, pauseMs_ = 0, banAt_ = 0, banMs_ = 0;
  bool unsure_ = false, settling_ = false, switched_ = false, waiting_ = false, postponed_ = false, other_ = false, offline_ = false, pausing_ = false, banned_ = false, raised_ = false, once_ = false;
};
