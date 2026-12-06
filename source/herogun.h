// herogun -- the hero's standard-issue gun (2026-12-04 ruling).
//
// A second weapon next to the bomb, carried from floor 1 (not an
// item): hold B to fire paint shots straight ahead. A shot paints
// the plain-floor cells it crosses (the hero's own action, so no
// frontier restriction), flies up to HG_RANGE_CELLS cells, and
// stops at walls / hard / soft blocks and at the first enemy it
// touches. Damage is HG_DMG on the x4 scale -- two shots kill a
// normal enemy, clearly weaker than a blast (4). No stun: this is
// a damage + painting tool, kept simple on purpose. Boss-class
// bodies take the shot as a bullet hit (crush / delay / stun
// rules), never as HP damage -- the established boss grammar.
//
// The module is self-contained: heroGunEnabled is the single
// off switch (DI), and the only call sites are updatePlayer
// (input), updatePlay (projectile), loadFloor (reset) and
// renderPlay (the shot sprite, drawn by main.c from hgX / hgY).
#ifndef BOMDAN2_HEROGUN_H
#define BOMDAN2_HEROGUN_H
#include "common.h"

extern int heroGunEnabled;         // DI master switch (1 = on)
extern int hgActive, hgX, hgY;     // live shot state (renderer)
void heroGunSetEnabled(int on);
void heroGunFloorReset(void);
void heroGunInput(u16 held);       // B held -> fire on the CD cadence
void heroGunUpdate(void);          // advance the shot one frame

#endif  // BOMDAN2_HEROGUN_H
