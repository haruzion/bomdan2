// bumper.c -- the 6F bomb-bumper (phase E P7 / E7).
//
// Mechanism (provisional numbers, flagged in MAIN_NOTES):
//   - one launcher + one bumper pad per 6F floor, placed by the
//     generator (gen_floor.c stage 5b, validated by V12) and read
//     here from field.c's instLayer. The module holds no floor
//     number: installations only exist where the generator put
//     them, which is exactly the CONVEYOR theme (6F).
//   - the launcher fires one neutral bomb at a time straight at
//     the pad (3 px/f, the sliding-bomb speed). The bomb flies
//     over entities but is stopped by solid cells and resting
//     bombs[] bombs, exactly like a kicked bomb; the pad cell
//     itself reverses it 180 degrees, once. After the bounce it
//     flies back over the launcher and settles against whatever
//     stops it.
//   - the fuse (240f from launch) keeps burning while it flies and
//     after it settles; at zero the bomb detonates at its centre
//     cell through requestBlast(..., BLAST_SOURCE_NEUTRAL): the
//     cross paints, hurts every side and breaks traps, via the
//     ordinary blastExecute path.
//   - cycle: first launch 150f after the floor starts, next launch
//     300f after each explosion.
//
// State is a handful of scalars (no new buffers): the P5 rule
// about large buffers living in EWRAM does not bite here.
// Deliberately NOT modelled (provisional, see MAIN_NOTES): the
// flying bomb is not in bombs[], so Karen's danger map does not
// flee its predicted cross; the fuse is long and the bomb visible.
#include "common.h"
#include "bumper.h"
#include "field.h"
#include "bomb.h"
#include "game.h"     // dbgLog (AUTOTEST observability)
#include "gd_audio.h"

#define BMP_SPEED 3       // px/f, the sliding-bomb speed
#define BMP_FUSE 240      // frames from launch to explosion
#define BMP_FIRST 150     // frames to the first launch
#define BMP_CYCLE 300     // frames from an explosion to the next launch

int bumperEnabled = 1;

static int installed;                 // this floor has a pair
static int lx, ly, bx, by, fdir;      // launcher / pad cells, direction
static int waitTimer;                 // frames until the next launch
static int bActive, bPx, bPy;         // the flying / resting bomb
static int bDir, bBounced, bSettled, bFuse;

static const int BDX[4] = { 1, -1, 0, 0 };   // same convention as
static const int BDY[4] = { 0, 0, 1, -1 };   // the sliding bombs

void bumperSetEnabled(int on) { bumperEnabled = on ? 1 : 0; }

void bumperFloorStart(int idx) {
  (void)idx;
  installed = 0; bActive = 0; waitTimer = BMP_FIRST;
  int haveL = 0, haveB = 0;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      if (instLayer[y][x] == 1) { lx = x; ly = y; haveL = 1; }
      else if (instLayer[y][x] == 2) { bx = x; by = y; haveB = 1; }
    }
  if (!haveL || !haveB) return;
  installed = 1;
  fdir = (bx > lx) ? 0 : (bx < lx) ? 1 : (by > ly) ? 2 : 3;
  dbgLog(147, lx, ly);   // observability: installation adopted
}

static void launch(void) {
  bActive = 1; bSettled = 0; bBounced = 0;
  bPx = lx * TILE; bPy = ly * TILE;
  bDir = fdir; bFuse = BMP_FUSE;
  gd_sfx_sweep(180, 700, 12, 11);   // a small launch whoosh; the
                                    // explosion sound is blastExecute's
  dbgLog(148, bDir, 0);
}

void bumperTestLaunchNow(void) {
  if (!bumperEnabled || !installed || bActive) return;
  launch();
}

void updateBumper(void) {
  if (!bumperEnabled || !installed) return;
  if (!bActive) {
    if (waitTimer > 0) waitTimer--;
    if (waitTimer == 0) launch();
    return;
  }
  if (!bSettled) {
    int d = bDir;
    int nx = bPx + BDX[d] * BMP_SPEED;
    int ny = bPy + BDY[d] * BMP_SPEED;
    int leadx = (nx + 8) / TILE, leady = (ny + 8) / TILE;
    if (d == 0) leadx = (nx + 15) / TILE;
    else if (d == 1) leadx = nx / TILE;
    else if (d == 2) leady = (ny + 15) / TILE;
    else leady = ny / TILE;
    if (cellSolid(leadx, leady) || bombAt(leadx, leady)) {
      // settle in the current centre cell (the kicked-bomb rule)
      bPx = ((bPx + 8) / TILE) * TILE;
      bPy = ((bPy + 8) / TILE) * TILE;
      bSettled = 1;
    } else {
      bPx = nx; bPy = ny;
      int cx = (bPx + 8) / TILE, cy = (bPy + 8) / TILE;
      if (!bBounced && cx == bx && cy == by) {
        bDir = d ^ 1;   // pairs (0,1) and (2,3) are exact reverses
        bBounced = 1;
        gd_sfx_noise(10, 1, 0, 10);   // the pad's bounce clank
        dbgLog(149, cx, cy);
      }
    }
  }
  if (--bFuse <= 0) {
    int cx = (bPx + 8) / TILE, cy = (bPy + 8) / TILE;
    bActive = 0; waitTimer = BMP_CYCLE;
    dbgLog(150, cx, cy);
    requestBlast(cx, cy, blastRange(), BLAST_SOURCE_NEUTRAL);
  }
}

int bumperInstalled(void) { return installed; }
int bumperLauncherX(void) { return lx; }
int bumperLauncherY(void) { return ly; }
int bumperPadX(void) { return bx; }
int bumperPadY(void) { return by; }
int bumperDir(void) { return fdir; }
int bumperBounced(void) { return bBounced; }
int bumperBombActive(void) { return bActive; }
int bumperBombPx(void) { return bPx; }
int bumperBombPy(void) { return bPy; }
int bumperBombFuse(void) { return bFuse; }
