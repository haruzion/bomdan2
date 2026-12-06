// timer.c -- per-floor time limit (phase E P3 / E6).
#ifndef BOMDAN2_TIMER_H
#define BOMDAN2_TIMER_H
#include "common.h"

// Floor time limit (2026-11-30 ruling): every floor has its own
// limit; running out does NOT end the run -- the penalty is a burst
// of enemy reinforcements (spawnBurst in enemy.c), then the timer
// re-arms for another full period. The limit length itself is a
// balance value (F7): timer.c holds the table, so tuning it never
// touches the game flow.
//
// DI shape: main.c only calls timerResetFloor() (from loadFloor)
// and updateTimer() (from updatePlay), and reads
// timerHudSecondsLeft() for the HUD. Removing those three calls (and
// the HUD read) disables the feature completely -- nothing else in
// the game knows the timer exists. Floors whose table entry is 0
// (the boss floor: no generic respawn director to burst through)
// have no limit and no HUD readout.

// HUD staging (2026-12-03 ruling, design review point 5): the time
// limit readout is NOT part of the always-on HUD -- it appears only
// once the remaining time drops to the final TIMER_HUD_SHOW_SEC
// seconds, so the respawn countdown stays the one always-on clock.
// TIMER_HUD_ALWAYS 1 restores the P3 always-visible readout; this
// flag is the single switch point for the staging.
#define TIMER_HUD_ALWAYS 0
#define TIMER_HUD_SHOW_SEC 60

int floorTimeLimitF(int floor);   // frames; 0 = no limit on this floor
void timerResetFloor(int floor);  // arm the timer for a fresh floor
void updateTimer(void);           // one play-frame tick (expiry = burst)
int timerSecondsLeft(void);       // raw readout; -1 = no limit
int timerHudSecondsLeft(void);    // staged HUD readout; -1 = draw blank
int timerExpiredCount(void);      // expiries on this floor (tests)
void timerSetLeft(int frames);    // test support: stage the countdown

#endif  // BOMDAN2_TIMER_H
