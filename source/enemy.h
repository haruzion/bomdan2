// enemy.c -- normal enemies and the respawn director.
#ifndef BOMDAN2_ENEMY_H
#define BOMDAN2_ENEMY_H
#include "common.h"

int enemyTypeForSlot(int floor, int slot);
int enemyTypeForRespawn(int floor);
// 2026-12-02 corridor ruling: 1 = normal enemies stay out of
// corridor cells (default); enemyRoomOnlySet(0) restores the
// pre-ruling roaming behaviour in one place.
extern int enemyRoomOnly;
void enemyRoomOnlySet(int on);
// Intro front-load (2026-12-03 ruling, design review point 1):
// the master switch for the whole feature -- prepareFloor reads
// it to suppress the genIntroLast handoff, and introAnchorArm()
// disarms with it, so setting it to 0 restores the pre-ruling
// behaviour in one place.
extern int introFrontEnabled;
void introFrontSet(int on);
// Arm the frontier anchor on an enemy (floor-1 enemy 0 only, from
// loadFloor): while armed, its direction choices keep it pacing
// the frontier band around the spawn until Karen's first bullet
// lands on it (see enemy.c).
void introAnchorArm(Enemy *e);
// 1 while the staged enemy is still being held: Karen's target
// scan (karen.c) skips a held enemy, so her first shot cannot be
// spent before the player's first blast grows the paint -- the
// designed sequence is paint first, THEN the shot stops it.
int introAnchorHolding(Enemy *e);
void hurtEnemy(Enemy *e, int dmg);
void enemyApplyDamage(Enemy *e, int dmg);   // damage + death funnel, no flinch
void updateEnemies(void);
int aliveEnemies(void);
void updateRespawn(void);
int spawnBurst(int n);   // phase E P3: instant reinforcements (timer.c)

#endif  // BOMDAN2_ENEMY_H
