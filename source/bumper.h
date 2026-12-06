// bumper.c -- the 6F bomb-bumper (phase E P7 / E7).
//
// Rulings: 32 follow-ups (2026-11-30): on 6F a launcher installation
// fires a bomb toward a bumper pad; the pad bounces the bomb back;
// the bounced bomb is NEUTRAL -- it can hurt anyone (player, Karen,
// enemies, bosses) and its explosion paints the floor, so it is
// both a hazard and a painting tool. F5 (2026-12-02): the launcher
// placement is rolled by the floor generator (random every floor);
// the firing interval is a provisional value, tuned on real play.
#ifndef BOMDAN2_BUMPER_H
#define BOMDAN2_BUMPER_H
#include "common.h"

// DI shape: the module's seams with the rest of the game are
// bumperFloorStart() (from loadFloor), updateBumper() (from
// updatePlay) and the draw accessors below (from renderPlay).
// Placement arrives as data through field.c's instLayer (generator
// output); the module never writes the field. Explosions go
// through bomb.c's requestBlast(BLAST_SOURCE_NEUTRAL), so the
// flying bomb never consumes a bombs[] slot or the player's
// simultaneous-bomb limit. The single disable point is
// bumperEnabled / bumperSetEnabled(): off = the installations are
// decoration and nothing is ever launched (pre-P7 behaviour).

extern int bumperEnabled;
void bumperSetEnabled(int on);

void bumperFloorStart(int idx);   // adopt this floor's instLayer
void updateBumper(void);          // one play-frame tick

int bumperInstalled(void);        // this floor has a launcher+pad
int bumperLauncherX(void);        // launcher cell
int bumperLauncherY(void);
int bumperPadX(void);             // bumper pad cell
int bumperPadY(void);
int bumperDir(void);              // firing direction 0..3 (+x/-x/+y/-y)
int bumperBounced(void);          // the flying bomb has bounced
int bumperBombActive(void);       // a neutral bomb is in flight / resting
int bumperBombPx(void);           // pixel top-left (field coords)
int bumperBombPy(void);
int bumperBombFuse(void);         // frames until it goes off

void bumperTestLaunchNow(void);   // AUTOTEST staging: launch at once
                                  // (respects bumperEnabled)

#endif  // BOMDAN2_BUMPER_H
