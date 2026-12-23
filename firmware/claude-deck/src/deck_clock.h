// The time the UI, pet, game and session timers see. Normally millis(); for
// screen captures the clock can be frozen and stepped frame by frame
// (debug "clock freeze" / "clock +33" / "clock off"), so animations can be
// recorded at a smooth frame rate over the slow screenshot link.
#pragma once

#include <Arduino.h>

extern bool deckClockFrozen;
extern uint32_t deckClockNow;

inline uint32_t deckMillis() { return deckClockFrozen ? deckClockNow : millis(); }

// Wall-clock time for the clock screen; captures can pin it ("clock at 0941")
extern time_t deckWallBase;       // 0 = real time
extern uint32_t deckWallBaseAt;   // deckMillis() when deckWallBase was set
inline time_t deckTime() {
  return deckWallBase ? deckWallBase + (time_t)((deckMillis() - deckWallBaseAt) / 1000) : time(nullptr);
}
