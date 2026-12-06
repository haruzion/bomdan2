// field.c -- cells, paint, traps, conveyor, camera, floor setup.
#ifndef BOMDAN2_FIELD_H
#define BOMDAN2_FIELD_H
#include "common.h"

int floorIsGenerated(int idx);
void prepareFloor(int idx);
void queueCellDirty(int cx, int cy);

// ------------------------------------------------- corridor ruling
// 2026-12-02 (user ruling, DECISIONS.md "keep enemies out of the
// corridors"): on generated floors a plain floor cell with no room
// id is a corridor cell (corridor runs and relay points alike).
// Fixed / fallback floors have no room map (areaValid == 0): every
// cell answers 0 here, so the enemy movement restriction built on
// this (enemy.c) is simply inactive there -- the fixed arenas keep
// their hand-authored behaviour.
extern int areaValid;
static inline int cellIsCorridor(int cx, int cy) {
  if (!areaValid) return 0;
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  return cellKind[cy][cx] == 0 && areaLayer[cy][cx] == 0xFF;
}

// ------------------------------------------------------------ P0 lists
// O1: painted-cell list. paintList[0..paintListN) holds the linear
// indices (y*COLS+x) of every painted cell (unsorted; append on paint,
// swap-remove on unpaint via the paintSlot reverse index), so Karen's
// target scans iterate the painted cells (a few hundred) instead of
// all 1024 cells. Maintained on the paintCell/unpaintCell transitions
// below -- the only paint write path (the loadFloor seeding writes go
// through paintListReset). Scan winners are unchanged: the scans add
// the cell index as the final tie-break, which reproduces the old
// row-major first-wins order exactly (see karen.c).
extern u16 paintList[COLS * ROWS];
extern s16 paintSlot[COLS * ROWS];   // list position per cell, -1 = not listed
extern int paintListN;
void paintListReset(void);   // rebuild list+slots from painted[][] (floor load)

// O2: trap-cell list (linear indices, ascending = row-major order).
// Rebuilt at floor load, maintained on trap placement/consumption, so
// the faint-trap refresh iterates the traps (<= ~14) instead of all
// 1024 cells. Ascending order keeps the refresh's dirty-queue order
// identical to the old full scan.
#define TRAPLIST_MAX 32
extern u16 trapList[TRAPLIST_MAX];
extern int trapListN;
void trapListRebuild(void);   // rebuild from trapLayer[][] (floor load)
void trapListAdd(int cx, int cy);
void trapListRemove(int cx, int cy);

// 2026-12-02 (user ruling, DECISIONS.md "traps are destructible"):
// a trap can be DESTROYED without firing -- by a blast covering its
// cell, or by a kicked bomb sliding over it. The whole feature sits
// behind trapBreakEnabled so it can be switched off in one place
// (off = the pre-ruling behaviour: traps are indestructible and are
// only ever consumed by stepping on them).
extern int trapBreakEnabled;
void trapBreakSetEnabled(int on);
int trapBreakAt(int cx, int cy);   // destroy the trap here; 1 if one died

static inline void paintCell(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return;
  if (cellKind[cy][cx] == 5) return;   // water is never painted (step 3)
  if (!painted[cy][cx]) {
    painted[cy][cx] = 1; paintedNow++; runPaintCells++;
    int li = cy * COLS + cx;
    paintSlot[li] = (s16)paintListN; paintList[paintListN++] = (u16)li;
  }
}
static inline void unpaintCell(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return;
  if (painted[cy][cx]) {
    painted[cy][cx] = 0; paintedNow--;
    int li = cy * COLS + cx;
    int s = paintSlot[li];
    if (s >= 0) {   // (a state-poked cell may be painted but unlisted)
      int last = paintList[--paintListN];
      paintList[s] = (u16)last; paintSlot[last] = (s16)s; paintSlot[li] = -1;
    }
  }
}

// ------------------------------------------------------------ P7 (E7)
// Installation layer (bomb-bumper): genInst is prepareFloor's copy
// of the generator output, instLayer is the live floor's copy that
// loadFloor fills from it (the genConv -> convDir pattern). Values:
// 0 = none, 1 = launcher, 2 = bumper pad. Fixed / fallback floors
// have no installations (all zero). Installations sit on plain
// floor cells: they never change cellKind or connectivity.
extern u8 genInst[ROWS][COLS];
extern u8 instLayer[ROWS][COLS];
static inline int instAt(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  return instLayer[cy][cx];
}

static inline int cellSolid(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 1;
  // kind 5 = water (step 3): solid to everyone, like a wall for
  // movement -- but blasts pass over it (see detonate/markBlastCross)
  return cellKind[cy][cx] == 1 || cellKind[cy][cx] == 2 ||
         cellKind[cy][cx] == 3 || cellKind[cy][cx] == 5;
}

static inline int ratePercent(void) {
  return totalPaintable ? (paintedNow * 100) / totalPaintable : 0;
}
static inline int paintedCount(void) { return paintedNow; }

#endif  // BOMDAN2_FIELD_H
