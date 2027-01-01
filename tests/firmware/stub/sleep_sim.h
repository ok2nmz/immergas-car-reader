// ESP32-C3 light sleep on PC: interrupts do not run, level or timer wakes, wake-up takes a moment.
#pragma once
extern uint32_t SLEEPS, WAKE_US;
static inline bool canSleep() { return true; }
void sleepUntilEdge(uint32_t us, bool level);
static const bool HAS_BUTTONS = true;
void initButtons();
void setButton(int dir);
void setRadioPower(bool full);
bool waitingForIp();
