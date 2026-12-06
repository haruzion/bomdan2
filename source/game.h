// game.c (main.c) -- game flow: floor loading, medals, the debug
// log, player damage and the main loop. Functions other modules call.
#ifndef BOMDAN2_GAME_H
#define BOMDAN2_GAME_H
#include "common.h"

// Stills display base (P10, Mode 4): installs a still palette,
// scaled by fade16 (0 = black .. 16 = full). Defined in main.c;
// the cut-in / ED handlers and scene_op.c share it.
void loadStillPaletteFade(const u16 *pal, int fade16);
// Centred text image with a 1 px dark shadow (P10: text over the
// still art). Defined in main.c.
void drawTextImgCS(int idx, int y, u8 col);
void dbgLog(int cause, int a, int b);
void genRecordReset(u32 seed);
void genRecordFloor(int idx, int tries, int fallback, u32 floorSeed, u32 mapHash);
void loadFloor(int idx, int keepHp);
void resetGame(void);
void medalEvent(int eventId);
void medalBossDown(void);
void hurtPlayer(int fromX, int fromY);
// P1 / DI: DamageInterceptor -- an optional hook consulted FIRST in
// hurtPlayer(), before invulnerability runs.
// Returning nonzero means "the hit was absorbed" and
// hurtPlayer() then does nothing at all. The default is NULL (no
// interceptor installed), which leaves hurtPlayer() behaving exactly
// as before. Louie's shoulder-block (phase E, louie.c) registers
// here at floor start and unregisters when it leaves: swapping the
// registration changes WHO takes the hit, never the damage rules.
typedef int (*DamageInterceptor)(int fromX, int fromY);
void setDamageInterceptor(DamageInterceptor fn);
int boxCollides(int x, int y);
void spawnSparkle(int cx, int cy);
void spawnVortex(int cx, int cy);
int decideCdNow(void);
int kickCdNow(void);

#endif  // BOMDAN2_GAME_H
