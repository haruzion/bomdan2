// bomb.c -- bombs, blasts and the blast danger prediction map.
#ifndef BOMDAN2_BOMB_H
#define BOMDAN2_BOMB_H
#include "common.h"

int bombAt(int cx, int cy);
int placeBomb(void);
void kickBomb(Bomb *b, int dir);
void detonate(Bomb *b);
// P1 / DI: BlastRequest -- the blast execution (cross expansion,
// painting, hit resolution) as a standalone request, cut out of the
// Bomb struct. detonate() is now a thin wrapper over it. A NEUTRAL
// blast (the 6F bumper's bounced bombs, phase E) calls requestBlast()
// directly, so it never consumes a bombs[] slot or counts against
// the player's simultaneous-bomb limit. `range` is the cross length
// in cells (detonate passes blastRange()); `source` is one of the
// BLAST_SOURCE_* tags below (attribution for future callers -- the
// blast mechanics themselves are source-agnostic).
#define BLAST_SOURCE_BOMB 0      // a bomb out of bombs[] (detonate)
#define BLAST_SOURCE_NEUTRAL 1   // neutral bomb (bumper, phase E)
void requestBlast(int cx, int cy, int range, int source);
void updateBombs(void);
void updateDanger(void);

#endif  // BOMDAN2_BOMB_H
