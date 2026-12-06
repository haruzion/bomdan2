// louie.c -- Louie the companion (phase E P5 / E2).
//
// Rulings: 31 (Louie adopted as the companion), 39 + 2026-11-30
// follow-ups (his specials PAINT instead of destroying; the three
// specials are split by his colour; colour is decided when he is
// met and changes on every rejoin; one special per floor; his
// everyday job is to shoulder ONE hit for the player and then flee;
// after fleeing he reappears on a later floor at 30% per floor),
// F1 (the special fires on a button press, at a moment of the
// player's choosing), F9 (the 2F rescue is reach-based).
#ifndef BOMDAN2_LOUIE_H
#define BOMDAN2_LOUIE_H
#include "common.h"

// DI shape: the module touches the rest of the game through exactly
// three seams, all owned by main.c -- louieResetRun() (from
// resetGame), louieFloorStart() (from loadFloor) and
// updateLouie() (from updatePlay) -- plus the P1 DamageInterceptor
// it registers while accompanying. Painting goes through
// paintCell() only; his rolls use a private RNG stream seeded from
// the run seed, so the gameplay stream (and every pre-P5 event
// sequence) is untouched. Removing the three calls and the
// renderPlay hook leaves no trace of the feature: on floors where
// he is absent every entry point below is a no-op.

// state values (louieState())
enum {
  LOUIE_UNMET = 0,    // not rescued yet on this run
  LOUIE_RESCUE = 1,   // waiting at the 2F rescue cell
  LOUIE_FOLLOW = 2,   // accompanying the player
  LOUIE_AWAY = 3      // fled after a shoulder-block; 30%/floor return
};
// colour values (louieColor()); the colour IS the special:
//   0 green = dash (paints the line he charges along)
//   1 blue  = rain (a cloud keeps painting its 5x5 area)
//   2 red   = stamp (paints the 3x3 he lands on)
// (Splatoon-special homage in mechanics only; names are original:
//  "kakenuke dash" / "ironuri rain" / "dosun stamp".)

void louieResetRun(void);          // run start: forget everything
void louieFloorStart(int idx);     // floor load: placement / return roll
void updateLouie(u16 pressed);     // one play-frame tick (L = special)
void louieTrySpecial(void);        // the L-button entry point

int louieState(void);
int louieColor(void);              // -1 while unmet
int louieVisible(void);            // rescue or following: draw him
int louieDrawX(void);              // pixel centre (field coords)
int louieDrawY(void);              // + stamp hop / idle bob applied
int louieCellX(void);              // cell under his centre
int louieCellY(void);
int louieSpecialUsed(void);        // this floor's special is spent
int louieRainActive(void);         // rain cloud is up
int louieRainCellX(void);
int louieRainCellY(void);

// sprite data (4bpp, palette bank 1) for genSprites in main.c
const u8 *louieSprData(int color);   // 128 bytes: one 16x16 frame
const u8 *louieCloudData(void);      // 128 bytes: the rain cloud

void louieTestSetColor(int color);   // test support (AUTOTEST staging):
                                     // recolour + re-arm the special

#endif  // BOMDAN2_LOUIE_H
