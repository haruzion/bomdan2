// route.c -- route (branch) state and its modifier accessors.
// P1 (phase E DI base) created the accessors wired into the
// effective-parameter compositions (respawnFor / the item drop roll
// / enemyTypeForSlot) returning unmodified values. P4 adds the
// branch state itself: the choice after 3F / 5F (rulings 35, F2,
// F3). See route.h for the contract.
#include "common.h"
#include "route.h"
#include "game.h"   // dbgLog

// Danger tuning (PROVISIONAL balance values, F7 class -- tune after
// playtesting; the structure is the decided part):
#define ROUTE_RESPAWN_MOD  (-180)  // -3 s: reinforcements come faster
#define ROUTE_DROP_PCT     40      // item drop 25% -> 40%

// The floor index the danger effect is armed for (-1 = none). Set
// to the floor right after a branch floor when danger is chosen;
// accessors compare against curFloor, so the effect switches itself
// off the moment that floor is left (F3: next floor only).
static int dangerFloor = -1;
// Set when danger is chosen; consumed by the blessing draw that
// immediately follows the choice (F2: that one draw is strong-only).
static int blessStrongPending = 0;

int routeCursor = 0;   // 0 = safe, 1 = danger

int routeIsBranchFloor(int floorIdx) {
  return floorIdx == 2 || floorIdx == 4;   // after 3F / after 5F
}

void routeBeginChoice(void) { routeCursor = 0; }

void routeApplyChoice(void) {
  if (routeCursor == 1) {
    dangerFloor = curFloor + 1;
    blessStrongPending = 1;
  } else {
    dangerFloor = -1;
  }
  dbgLog(110, routeCursor, dangerFloor + 1);
}

void routeResetRun(void) {
  dangerFloor = -1;
  blessStrongPending = 0;
  routeCursor = 0;
}

int routeDangerActive(void) {
  return dangerFloor >= 0 && curFloor == dangerFloor;
}

int routeBlessStrongOnly(void) { return blessStrongPending; }
void routeConsumeBlessStrong(void) { blessStrongPending = 0; }

// Respawn interval modifier (frames). 0 = unmodified.
int routeRespawnMod(void) {
  return routeDangerActive() ? ROUTE_RESPAWN_MOD : 0;
}

// Effective item drop percent. Unmodified = ITEM_DROP_PCT.
int routeItemDropPct(void) {
  return routeDangerActive() ? ROUTE_DROP_PCT : ITEM_DROP_PCT;
}

// Enemy type override for an initial-spawn slot. -1 = keep the
// floor-band base type. Danger route: every other initial slot is
// upgraded. P4 first put the band's heavy type there (bat on 4F,
// rock walker on 6F); P8 fields the route-only SET 11 species on
// the same slots instead (the decided "danger route only" species,
// DECISIONS 2026-11-30 + F4 behaviours), in floor pairs matching
// the retake art's floor affinities:
//   4F (water):  slot 0/4 = ink octopus (8),  slot 2 = lantern wisp (9)
//   6F (machine): slot 0/4 = gear roller (10), slot 2 = prism mimic (11)
// Respawn draws are not overridden (the P1 wiring covers initial
// slots only), so the species never trickle in on other floors or
// on the safe route.
int routeEnemyTier(int floor, int slot) {
  if (floor != dangerFloor) return -1;
  if (slot & 1) return -1;
  if (floor <= 3) return (slot % 4 == 0) ? 8 : 9;
  return (slot % 4 == 0) ? 10 : 11;
}
