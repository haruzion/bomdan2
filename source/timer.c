// timer.c -- per-floor time limit (phase E P3 / E6). See timer.h.
#include "common.h"
#include "timer.h"
#include "enemy.h"
#include "game.h"   // dbgLog

// PROVISIONAL values (F7: the limit length is decided by balance
// tuning / real play, not here). 240 s per floor sits inside the
// target pace (a run is 25-35 min over 8 floors, ~3-4.5 min per
// floor), so a slow floor feels pressure while a normal clear does
// not. The boss floor is 0 = no limit: it has no generic respawn
// director (respawnFor() == 0), so there is no burst channel for
// the penalty -- the boss itself is the pressure there.
static const int FLOOR_LIMIT_F[NUM_FLOORS] = {
  240 * 60, 240 * 60, 240 * 60, 240 * 60,
  240 * 60, 240 * 60, 240 * 60, 0,
};

// Reinforcements per expiry ("a burst", ruling 2026-11-30).
// spawnBurst() itself caps at MAX_ENEMIES alive.
#define TIMER_BURST_N 3

static int limitF = 0;    // this floor's limit (0 = feature off)
static int leftF = 0;     // frames remaining in the current period
static int expiredN = 0;  // expiries since the floor was loaded

int floorTimeLimitF(int floor) {
  if (floor < 0 || floor >= NUM_FLOORS) return 0;
  return FLOOR_LIMIT_F[floor];
}

void timerResetFloor(int floor) {
  limitF = floorTimeLimitF(floor);
  leftF = limitF;
  expiredN = 0;
}

int timerSecondsLeft(void) {
  return limitF > 0 ? (leftF + 59) / 60 : -1;
}

// Staged HUD readout (2026-12-03 ruling): -1 (draw blank) while the
// remaining time is still above the final stretch, so the limit only
// joins the HUD for its last TIMER_HUD_SHOW_SEC seconds. Note the
// boundary: timerSecondsLeft() is a ceiling, so the readout appears
// showing 060 as the remaining time enters (59, 60] seconds.
int timerHudSecondsLeft(void) {
  int s = timerSecondsLeft();
  if (s < 0) return -1;
#if !TIMER_HUD_ALWAYS
  if (s > TIMER_HUD_SHOW_SEC) return -1;
#endif
  return s;
}

int timerExpiredCount(void) { return expiredN; }

void timerSetLeft(int frames) {
  if (limitF > 0) leftF = frames;
}

void updateTimer(void) {
  if (limitF <= 0) return;
  if (leftF > 0) leftF--;
  if (leftF == 0) {
    expiredN++;
    // EASY widening (2026-12-04): a gentler burst of 2, not 3
    int spawned = spawnBurst(difficulty == 0 ? 2 : TIMER_BURST_N);
    dbgLog(106, spawned, aliveEnemies());
    leftF = limitF;   // re-arm: stalling keeps drawing pressure
  }
}
