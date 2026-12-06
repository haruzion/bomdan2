// karen.c -- Karen's AI (pathfinding, fleeing, following) and her
// homing light bullet.
#ifndef BOMDAN2_KAREN_H
#define BOMDAN2_KAREN_H
#include "common.h"

void hurtKaren(int fromX, int fromY);
// BFS over painted cells into bfsDist; ARM code in IWRAM (see the
// definition in karen.c), hence long_call. Also used by the AUTOTEST
// route bots in main.c.
void bfsPainted(int sx, int sy, int safeOnly) __attribute__((long_call));
// P0/O3 invariant: bfsVisitN always counts the cells visited by the
// MOST RECENT BFS over bfsDist/bfsQX/bfsQY (its queue record), because
// bfsPainted clears the previous field through it instead of a full
// memset. Any other BFS writing bfsDist directly (trapWarp in main.c)
// must likewise leave its visit count here.
extern int bfsVisitN;
void updateKaren(void);
void updateBullet(void);
int karenAtStairs(void);
int karenCanReachStairs(void);

// P1 / DI: WeaponOps -- Karen's weapon as a replaceable ops table.
// karen.c keeps target selection (nearest enemy in range, big-body
// telegraph priority); the installed weapon owns everything from
// the shot itself on: firing, projectile update and hit resolution.
// Swapping the table (Pico's gun, phase E) changes HOW Karen shoots
// without touching her AI; restoring the default table restores the
// light bullet exactly.
//   tryFire(target, bigT): called only when Karen stands on paint,
//     her cooldown has elapsed and busy() is 0. An implementation
//     that fires must set ka.cooldown itself (karenCdNow() for the
//     light bullet) and returns 1.
//   update(): advance the weapon's projectiles one frame.
//   busy(): 1 while a shot is in flight (the light bullet is
//     single-shot, so this gates her next shot).
typedef struct {
  int (*tryFire)(Enemy *target, int bigT);
  void (*update)(void);
  int (*busy)(void);
} WeaponOps;
extern const WeaponOps *karenWeapon;          // installed table
void setKarenWeapon(const WeaponOps *ops);    // NULL = default (light bullet)
// Autonomy switch (2026-12-03 ruling, DI): 1 = autonomous Karen --
// she picks her own targets, stops to shoot, and her light bullet
// paints the floor it lands on; 0 = the legacy follow-the-player
// behaviour, restored exactly. The flee logic, the revive shift
// and the EASY rendezvous are not behind this switch.
extern int karenAutonomy;
void karenSetAutonomy(int on);
// Shared hit resolution for installed weapons (P6): applies the
// light bullet's enemy hit (flash + flinch, never HP damage) so
// every weapon Karen carries obeys the same hit rules.
void karenWeaponHitEnemy(Enemy *e);

#endif  // BOMDAN2_KAREN_H
