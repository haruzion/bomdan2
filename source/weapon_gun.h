// weapon_gun.c -- Pico's gun for Karen (phase E P6 / E3).
//
// Rulings: 31 (Pico is NOT a companion; instead she changes Karen's
// weapon), 2026-11-30 follow-ups (the light bullet becomes a GUN;
// the bullet power-up is a two-way choice -- PIERCING or RAPID --
// picked at acquisition time and fixed for the rest of the run),
// F9 (the 4F acquisition event is reach-based: walk onto Pico's
// cell on the water floor and the choice screen opens).
#ifndef BOMDAN2_WEAPON_GUN_H
#define BOMDAN2_WEAPON_GUN_H
#include "common.h"

// DI shape (same seams as Louie): main.c calls picoResetRun() from
// resetGame, picoFloorStart() from loadFloor and updatePico() from
// updatePlay, plus one renderPlay hook for the gun bullets. The gun
// itself is installed through the P1 WeaponOps table
// (setKarenWeapon), so karen.c never learns it exists; restoring
// the default table (or never reaching Pico) restores the light
// bullet exactly. Hit resolution is shared with the light bullet
// (karenWeaponHitEnemy / boss.c's *BulletHit), so a gun hit is a
// light-bullet hit in every rule that matters (1 damage per hit
// since the 2026-12-03 ruling, the shrinking stun chain, the
// crush gauge).

// gun modes (picoMode())
enum {
  PICO_MODE_NONE = 0,    // not acquired (light bullet)
  PICO_MODE_PIERCE = 1,  // straight shot that pierces enemies
  PICO_MODE_RAPID = 2    // short cooldown, up to 3 shots in flight
};

extern int picoCursor;   // 0 = pierce, 1 = rapid (choice screen)

void picoResetRun(void);          // run start: gun forgotten
void picoFloorStart(int idx);     // floor load: place Pico on 4F
void updatePico(void);            // play tick: sparkle + reach check
int picoChoicePending(void);      // player reached Pico: open state 8
void picoBeginChoice(void);       // reset the cursor to pierce
void picoApplyChoice(void);       // commit picoCursor, install the gun

int picoMode(void);
int picoWaiting(void);            // Pico is placed and not yet met
int picoCellX(void);
int picoCellY(void);

// gun-bullet draw accessors for renderPlay (sprBullet tile, 8x8)
int gunBulletAt(int i, int *x, int *y);   // i in 0..3; 1 = active

void picoTestSetMode(int mode);   // test support (AUTOTEST staging):
                                  // install a mode directly (0 = off)

#endif  // BOMDAN2_WEAPON_GUN_H
