// route.c -- route (branch) state and its modifier accessors: the
// DI composition point for the safe / danger route choice (phase E).
#ifndef BOMDAN2_ROUTE_H
#define BOMDAN2_ROUTE_H
#include "common.h"

// RouteMods accessors (P1 / DI). Other modules never read route
// state directly; they compose these values into their effective
// parameters, exactly like the blessing modifiers (BlessMods in
// item.c) are composed by the accessors in common.h:
//
//   routeRespawnMod()  -- frames added to a floor's respawn interval
//                         (composed in respawnFor(), common.h).
//                         Danger route: negative (reinforcements
//                         arrive faster = "more enemies" within the
//                         fixed MAX_ENEMIES cap).
//   routeItemDropPct() -- the effective item drop percent (used by
//                         the soft-block drop roll in bomb.c).
//                         Danger route raises it.
//   routeEnemyTier()   -- enemy type override for one initial-spawn
//                         slot (composed in enemyTypeForSlot(),
//                         enemy.c): a type id >= 0 replaces the
//                         floor-band base type, -1 keeps it. Danger
//                         route upgrades every other slot; since P8
//                         those slots carry the route-only species
//                         (types 8-11, see route.c).
int routeRespawnMod(void);
int routeItemDropPct(void);
int routeEnemyTier(int floor, int slot);

// Branch state (P4). The choice is offered after clearing floor
// idx 2 (3F) and idx 4 (5F) -- rulings 35 + F2: BOTH the branch and
// the blessing are shown on those floors, branch first, and picking
// danger makes the blessing offered right after it strong-only.
// F3: the danger effect applies to the immediately following floor
// ONLY (the 3F choice affects 4F, the 5F choice affects 6F).
//
// Disabling the feature = never entering the choice state (main.c
// gates on routeIsBranchFloor) plus routeResetRun() at run start:
// every accessor then returns its unmodified value and the game is
// exactly the pre-P4 one.
extern int routeCursor;   // 0 = safe, 1 = danger (choice screen)
int  routeIsBranchFloor(int floorIdx);
void routeBeginChoice(void);    // reset the cursor to safe
void routeApplyChoice(void);    // commit routeCursor for the next floor
void routeResetRun(void);       // clear all route state (run start)
int  routeDangerActive(void);   // danger effect live on curFloor
// The blessing drawn right after a danger choice is strong-only
// (F2). blessBegin() reads this and consumes it, so exactly one
// blessing draw is affected.
int  routeBlessStrongOnly(void);
void routeConsumeBlessStrong(void);

#endif  // BOMDAN2_ROUTE_H
