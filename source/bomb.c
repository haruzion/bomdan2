// bomb.c -- bombs, blasts and the blast danger prediction map.
#include "common.h"
#include "bomb.h"
#include "field.h"
#include "game.h"
#include "karen.h"
#include "enemy.h"
#include "boss.h"
#include "route.h"
#include "hitstop.h"   // 2026-12-03 ruling: block-break freeze

Bomb bombs[MAX_BOMBS];
Blast blast __attribute__((section(".sbss"), aligned(4)));   // EWRAM (blast.cells is 1KB at 32x32)

// M1-follow step 1 (cost headroom): the current blast's cell list
// (centre + arm cells; at most 1 + 4 * max blast range = 13). detonate()
// records it so the dirty-marking / trap-hint / danger / render passes
// iterate the list instead of scanning all 1024 cells three times.
u8 blastList[48][2];   // worst cross: range 11 -> 45 cells
int blastListN = 0;
// ruling 43: per-cell blast direction for the stream art (parallel to
// blastList): 0 = centre, else DX/DY index + 1
u8 blastDirList[48];


int bombAt(int cx, int cy) {
  for (int i = 0; i < MAX_BOMBS; i++)
    if (bombs[i].active && bombs[i].cx == cx && bombs[i].cy == cy) return 1;
  return 0;
}


// ---------------------------------------------------------------- bombs
// Returns 1 when a bomb was actually placed, 0 when placement is
// currently impossible (a bomb already sits on the player's cell, or
// the simultaneous limit is reached). Callers use the result for the
// press buffer / deny feedback in updatePlayer.
int placeBomb(void) {
  int cx = fcellX(pl.p.x), cy = fcellY(pl.p.y);
  int active = 0;
  for (int i = 0; i < MAX_BOMBS; i++) {
    if (bombs[i].active && bombs[i].cx == cx && bombs[i].cy == cy) return 0;
    if (bombs[i].active) active++;
  }
  if (active >= maxBombsNow()) return 0;   // simultaneous limit (blessing-aware)
  for (int i = 0; i < MAX_BOMBS; i++)
    if (!bombs[i].active) {
      bombs[i].active = 1; bombs[i].cx = cx; bombs[i].cy = cy;
      bombs[i].fuse = bombFuseNow(); bombs[i].passThru = 1;
      bombs[i].sdir = -1; bombs[i].sx = cx * TILE; bombs[i].sy = cy * TILE;
      firstBombDone = 1;
      gd_sfx_seq(SFX_PLACE, 1, 10);
      return 1;
    }
  return 0;
}

// phase C1: a kicker enemy sets a resting bomb sliding (pixel motion,
// fuse keeps burning; the bomb stays solid and its centre cell is what
// blast / danger prediction see).
void kickBomb(Bomb *b, int dir) {
  b->sdir = dir; b->sx = b->cx * TILE; b->sy = b->cy * TILE;
  b->passThru = 0;
  gd_sfx_seq(SFX_KICK, 2, 6);   // phase D: N10 kick SE
}

// P2 history: ruling 29 + the 2026-11-30 follow-up made a
// PLAYER-kicked bomb paint-bound (it stopped at the edge of the
// player's painted territory, via a kickBombBounded() wrapper and
// a paintBound flag). The 2026-12-04 ruling removed the bound --
// the owner found the in-territory-only stop unnatural on real
// hardware -- so player kicks now use the plain kickBomb() above,
// exactly like enemy and rival kicks: a slide runs until the
// first obstacle (solid cell, another bomb, an entity, the map
// edge). The cells a slide passes over are still NOT painted;
// only the eventual blast paints, as always.

// Gemini review 2 point 7 (anchor alignment): does the current blast
// touch the boss's VISIBLE body? The 32x32 sprite spans
// x [bossP.x-16, bossP.x+15], y [bossP.y-24, bossP.y+7]; the old test
// only looked at the single cell under bossP, so a blast clipping the
// sprite's head or side did not count. Shared by the F8 boss and the
// mid-bosses (step 4), whose sprites use the same anchor.
static int bigBodyBlastHit(int bx, int by) {
  int x0 = (bx - 16) / TILE, x1 = (bx + 15) / TILE;
  int y0 = (by - 24) / TILE, y1 = (by + 7) / TILE;
  if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
  if (x1 >= COLS) x1 = COLS - 1; if (y1 >= ROWS) y1 = ROWS - 1;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++)
      if (blast.cells[y][x]) return 1;
  return 0;
}

// Same question for a 16x32 character body (the rival, step 5):
// sprite spans x [bx-8, bx+7], y [by-24, by+7] (oamPushBig anchor).
static int charBodyBlastHit(int bx, int by) {
  int x0 = (bx - 8) / TILE, x1 = (bx + 7) / TILE;
  int y0 = (by - 24) / TILE, y1 = (by + 7) / TILE;
  if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
  if (x1 >= COLS) x1 = COLS - 1; if (y1 >= ROWS) y1 = ROWS - 1;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++)
      if (blast.cells[y][x]) return 1;
  return 0;
}

// P1 / DI: the blast execution itself (the pre-P1 detonate() body),
// parameterised on the centre cell and the cross range so it no
// longer needs a Bomb -- see requestBlast() in bomb.h. srcBomb is
// the bomb that caused this blast (NULL for a neutral request): it
// alone is exempt from the chain reaction it starts. Cell order,
// painting, item rolls, damage checks and logging are unchanged.
static void blastExecute(int cx0, int cy0, int range, int source, Bomb *srcBomb) {
  (void)source;   // attribution tag for future callers; the blast
                  // mechanics are source-agnostic for now
  memset(blast.cells, 0, sizeof(blast.cells));
  blast.active = 1; blast.timer = BLAST_TIME;
  blast.cx = cx0; blast.cy = cy0;
  blast.hitMask = 0;   // new explosion: nobody has been hit by it yet
  bossHitByBlast = 0;  // (same per-instance rule for the boss, C5)
  mbHitByBlast = 0;    // (and for the mid-boss / rival, steps 4/5)
  rvHitByBlast = 0;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  blastListN = 0;
  blast.cells[cy0][cx0] = 1;
  blastList[blastListN][0] = (u8)cx0; blastList[blastListN][1] = (u8)cy0;
  blastDirList[blastListN] = 0; blastListN++;
  paintCell(cx0, cy0);
  spawnSparkle(cx0, cy0);
  for (int d = 0; d < 4; d++)
    for (int s = 1; s <= range; s++) {
      int cx = cx0 + DX[d] * s, cy = cy0 + DY[d] * s;
      if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) break;
      u8 k = cellKind[cy][cx];
      if (k == 1 || k == 2) break;              // wall/hard stop, not included
      blast.cells[cy][cx] = 1;
      blastList[blastListN][0] = (u8)cx; blastList[blastListN][1] = (u8)cy;
      blastDirList[blastListN] = (u8)(d + 1); blastListN++;
      if (k == 3) {
        cellKind[cy][cx] = 0; paintCell(cx, cy); spawnSparkle(cx, cy);
        // 2026-12-03 ruling (design review point 3): a broken
        // soft block earns a shorter stop than a kill. Requests
        // never accumulate, so a cross that breaks 4 blocks and
        // kills nothing still freezes only HITSTOP_BLOCK_F.
        hitstopRequest(HITSTOP_BLOCK_F);
        // ruling 30 (early, ruling 43): modest item drop roll on the
        // dedicated item stream (25%, at most 3 per floor, uniform kind)
        if (floorItemDrops < ITEM_FLOOR_CAP && itemRoll() < routeItemDropPct()) {
          // 2026-12-03 ruling: the barrier shield (kind 5) left
          // the pool -- 7 live kinds, still uniform: roll over 7
          // and skip the retired id.
          int kind = itemRoll() % (ITEM_KINDS - 1);
          if (kind >= 5) kind++;
          for (int i2 = 0; i2 < MAX_ITEMS; i2++)
            if (!fieldItems[i2].active) {
              fieldItems[i2].active = 1; fieldItems[i2].kind = (u8)kind;
              fieldItems[i2].cx = (u8)cx; fieldItems[i2].cy = (u8)cy;
              gd_sfx_seq(SFX_APPEAR, 4, 7);   // phase D: N12 appear SE
              break;
            }
          floorItemDrops++;
          dbgLog(94, kind, (cy << 4) | cx);
        }
        break;
      }
      // water (kind 5) lets the blast pass but is never painted
      if (k != 5) { paintCell(cx, cy); spawnSparkle(cx, cy); }
    }
  // painting / destroyed blocks change the static field: mark the
  // blast cells dirty. (The pre-M1 code also refreshed the 4
  // neighbours of every blast cell "for the wall autotile"; Gemini
  // review 2 point 3 verified that a cell's tile depends only on its
  // own kind / paint and on the WALL-NESS of its neighbours, which a
  // blast never changes, so the neighbour pass -- and the two other
  // full-map scans that used to live here -- are gone. Step 1.)
  for (int i = 0; i < blastListN; i++)
    queueCellDirty(blastList[i][0], blastList[i][1]);
  // phase C2: a trap revealed by this blast teaches the rule once
  if (!trapHintShown) {
    for (int i = 0; i < blastListN && !trapHintShown; i++)
      if (trapLayer[blastList[i][1]][blastList[i][0]]) {
        trapHintShown = 1; msgKind = 10; msgTimer = 200;
        gd_sfx_seq(SFX_REVEAL, 2, 9);   // phase D: N17 reveal SE
      }
  }
  // 2026-12-02 (user ruling): the blast DESTROYS every trap it
  // covers -- the trap never fires, and the cell has already been
  // painted as usual above. Runs after the hint pass so a first
  // blast contact with a trap still teaches the trap rule once.
  for (int i = 0; i < blastListN; i++)
    trapBreakAt(blastList[i][0], blastList[i][1]);
  // P-03: chain reaction -- any other bomb caught in the blast detonates
  // almost immediately (SPEC section 6: the place->flee->chain basic form).
  {
    int chained = 0;
    for (int i = 0; i < MAX_BOMBS; i++)
      if (bombs[i].active && &bombs[i] != srcBomb &&
          blast.cells[bombs[i].cy][bombs[i].cx] && bombs[i].fuse > 3) {
        bombs[i].fuse = 3;
        chained = 1;
      }
    // phase D: N01 chain-explosion SE (a lower, longer noise
    // layered on this blast when it catches another bomb).
    if (chained) gd_sfx_noise(13, 3, 0, 26);
  }
  rateCache = -1;
  gd_sfx_noise(15, 2, 0, 20);
  gd_sfx_sweep(320, 40, 22, 11);
  dbgLog(5, cx0, cy0);
  // immediate damage check
  hurtCause = 1;
  if (blast.cells[fcellY(pl.p.y)][fcellX(pl.p.x)])
    hurtPlayer(centerOf(cx0), centerOf(cy0));
  if (blast.cells[fcellY(ka.p.y)][fcellX(ka.p.x)])
    hurtKaren(centerOf(cx0), centerOf(cy0));
  for (int i = 0; i < MAX_ENEMIES; i++)
    if (en[i].alive && !(blast.hitMask & (1 << i)) &&
        blast.cells[fcellY(en[i].p.y)][fcellX(en[i].p.x)]) {
      blast.hitMask |= (1 << i);
      hurtEnemy(&en[i], BOMB_ENEMY_DMG);
    }
  if (bossActive && bigBodyBlastHit(bossP.x, bossP.y))
    bossBlastHit();
  if (mbActive && bigBodyBlastHit(mbP.x, mbP.y))
    mbBlastHit();
  if (rvActive && charBodyBlastHit(rvP.x, rvP.y))
    rvBlastHit();
}

// P1 / DI: a blast requested without a Bomb (see bomb.h). A neutral
// request chains EVERY bomb it touches (srcBomb = NULL).
void requestBlast(int cx, int cy, int range, int source) {
  blastExecute(cx, cy, range, source, 0);
}

void detonate(Bomb *b) {
  blastExecute(b->cx, b->cy, blastRange(), BLAST_SOURCE_BOMB, b);
  b->active = 0;
}

void updateBombs(void) {
  static const int SDX[4] = { 1, -1, 0, 0 }, SDY[4] = { 0, 0, 1, -1 };
  for (int i = 0; i < MAX_BOMBS; i++) {
    if (!bombs[i].active) continue;
    // kicked bomb: slide 2 px/frame until the lead cell is blocked by
    // a solid cell, another bomb, or an entity standing in it
    if (bombs[i].sdir >= 0) {
      Bomb *b = &bombs[i];
      int d = b->sdir;
      int nx = b->sx + SDX[d] * 2, ny = b->sy + SDY[d] * 2;
      int ccx = (nx + 8) / TILE, ccy = (ny + 8) / TILE;
      int lx = ccx, ly = ccy;
      if (d == 0) lx = (nx + 15) / TILE; else if (d == 1) lx = nx / TILE;
      else if (d == 2) ly = (ny + 15) / TILE; else ly = ny / TILE;
      int blocked = cellSolid(lx, ly);
      // 2026-12-04: no paint bound here anymore (see kickBomb):
      // unpainted cells do not block a slide.
      for (int j = 0; j < MAX_BOMBS && !blocked; j++)
        if (j != i && bombs[j].active && bombs[j].cx == lx && bombs[j].cy == ly) blocked = 1;
      if (!blocked && fcellX(pl.p.x) == lx && fcellY(pl.p.y) == ly) blocked = 1;
      if (!blocked && fcellX(ka.p.x) == lx && fcellY(ka.p.y) == ly) blocked = 1;
      for (int j = 0; j < MAX_ENEMIES && !blocked; j++)
        if (en[j].alive && fcellX(en[j].p.x) == lx && fcellY(en[j].p.y) == ly) blocked = 1;
      if (blocked) {
        b->sx = b->cx * TILE; b->sy = b->cy * TILE; b->sdir = -1;
        // Gemini review 2 point 5: an entity that stepped into the
        // bomb's cell mid-slide would otherwise end up sharing the
        // cell with a now-solid bomb and be stuck inside its
        // collision box until the fuse ran out. Make the bomb
        // pass-through until every entity has left the cell (the
        // passThru clear below watches all entities, not just the
        // player, for exactly this case).
        if ((fcellX(pl.p.x) == b->cx && fcellY(pl.p.y) == b->cy) ||
            (fcellX(ka.p.x) == b->cx && fcellY(ka.p.y) == b->cy))
          b->passThru = 1;
        for (int j = 0; j < MAX_ENEMIES; j++)
          if (en[j].alive && fcellX(en[j].p.x) == b->cx &&
              fcellY(en[j].p.y) == b->cy)
            b->passThru = 1;
      }
      else {
        b->sx = nx; b->sy = ny; b->cx = ccx; b->cy = ccy;
        // phase D: N11 slide SE -- the engine has no looping SE,
        // so a sliding bomb ticks a short noise every 8 frames.
        if ((frameCount & 7) == 0) gd_sfx_noise(8, 1, 0, 5);
      }
      // 2026-12-02 (user ruling): a sliding bomb destroys any trap
      // on the cell its centre occupies -- the start cell included
      // (the bomb passes over it as it leaves). Whosever kick set
      // it sliding makes no difference.
      trapBreakAt(b->cx, b->cy);
    }
    // Pass-through ends only when the player's box has FULLY left the
    // bomb cell (proto1 bug fix, kept) -- and, for the kicked-bomb
    // overlap above, only once no entity centre remains in the cell.
    if (bombs[i].passThru) {
      int bx0 = bombs[i].cx * TILE, bx1 = bx0 + TILE - 1;
      int by0 = bombs[i].cy * TILE, by1 = by0 + TILE - 1;
      if (pl.p.x + 5 < bx0 || pl.p.x - 5 > bx1 ||
          pl.p.y + 5 < by0 || pl.p.y - 5 > by1) {
        int occupied = (fcellX(ka.p.x) == bombs[i].cx &&
                        fcellY(ka.p.y) == bombs[i].cy);
        for (int j = 0; j < MAX_ENEMIES && !occupied; j++)
          if (en[j].alive && fcellX(en[j].p.x) == bombs[i].cx &&
              fcellY(en[j].p.y) == bombs[i].cy)
            occupied = 1;
        if (!occupied) bombs[i].passThru = 0;
      }
    }
    if (--bombs[i].fuse <= 0) detonate(&bombs[i]);
  }
  if (blast.active && --blast.timer <= 0) blast.active = 0;
  // standing in lingering blast hurts
  if (blast.active && blast.timer < BLAST_TIME - 2) {
    hurtCause = 2;
    if (blast.cells[fcellY(pl.p.y)][fcellX(pl.p.x)])
      hurtPlayer(centerOf(blast.cx), centerOf(blast.cy));
    if (blast.cells[fcellY(ka.p.y)][fcellX(ka.p.x)])
      hurtKaren(centerOf(blast.cx), centerOf(blast.cy));
    // P-05 (ruling 15): the lingering blast may still catch an enemy that
    // walks in late, but never hits the same enemy twice per explosion
    // (the old flash==0 gate let the flash expire mid-blast -> 2 hits).
    for (int i = 0; i < MAX_ENEMIES; i++)
      if (en[i].alive && !(blast.hitMask & (1 << i)) &&
          blast.cells[fcellY(en[i].p.y)][fcellX(en[i].p.x)]) {
        blast.hitMask |= (1 << i);
        hurtEnemy(&en[i], BOMB_ENEMY_DMG);
      }
    if (bossActive && bigBodyBlastHit(bossP.x, bossP.y))
      bossBlastHit();
    if (mbActive && bigBodyBlastHit(mbP.x, mbP.y))
      mbBlastHit();
    if (rvActive && charBodyBlastHit(rvP.x, rvP.y))
      rvBlastHit();
  }
}

// ------------------------------------------------- blast danger prediction
// Union of every placed bomb's predicted blast cross (walls / hard blocks
// stop an arm without being included, soft blocks are included then stop
// the arm -- the same rules detonate() uses), expanded through chained
// bombs, plus the currently lingering blast. Recomputed only when the
// bomb/blast set changes (signature check), so the per-frame cost is nil.
u8 dangerMap[ROWS][COLS] IWRAM_DATA;
int dangerSig = -1;
int anyDanger = 0;
// M1-follow step 1: cells currently set in dangerMap, recorded as they
// are set, so computeDanger() clears / rebuilds only those (<= 3 bomb
// crosses of <= 13 cells + the lingering blast) instead of scanning
// and clearing all 1024 cells on every signature change.
static u8 dangerList[192][2];
static int dangerListN = 0;
static void dangerSet(int x, int y) {
  if (dangerMap[y][x]) return;
  dangerMap[y][x] = 1;
  if (dangerListN < 192) {
    dangerList[dangerListN][0] = (u8)x; dangerList[dangerListN][1] = (u8)y;
    dangerListN++;
  }
}

static int bombSignature(void) {
  int s = 0;
  for (int i = 0; i < MAX_BOMBS; i++)
    if (bombs[i].active) s += (bombs[i].cy * COLS + bombs[i].cx + 1) << (i * 10);
  if (blast.active) s += 1 << 30;   // clear of the bomb bits (i*10, i < 3)
  return s;
}

static void markBlastCross(int bx, int by) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  dangerSet(bx, by);
  for (int d = 0; d < 4; d++)
    for (int s = 1; s <= blastRange(); s++) {
      int cx = bx + DX[d] * s, cy = by + DY[d] * s;
      if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) break;
      u8 k = cellKind[cy][cx];
      if (k == 1 || k == 2) break;          // wall/hard stop, not included
      dangerSet(cx, cy);
      if (k == 3) break;                    // soft block included, then stop
    }
}

static void computeDanger(void) {
  for (int i = 0; i < dangerListN; i++)
    dangerMap[dangerList[i][1]][dangerList[i][0]] = 0;
  dangerListN = 0;
  anyDanger = 0;
  if (blast.active) {
    anyDanger = 1;
    for (int i = 0; i < blastListN; i++)
      dangerSet(blastList[i][0], blastList[i][1]);
  }
  int todo[MAX_BOMBS], done[MAX_BOMBS], nt = 0;
  for (int i = 0; i < MAX_BOMBS; i++) {
    done[i] = 0;
    if (bombs[i].active) { todo[nt++] = i; anyDanger = 1; }
  }
  while (nt > 0) {
    int bi = todo[--nt];
    if (done[bi]) continue;
    done[bi] = 1;
    markBlastCross(bombs[bi].cx, bombs[bi].cy);
    // chain: a bomb caught in this cross will itself detonate (P-03),
    // so its own cross is dangerous too
    for (int j = 0; j < MAX_BOMBS; j++)
      if (bombs[j].active && !done[j] && dangerMap[bombs[j].cy][bombs[j].cx])
        todo[nt++] = j;
  }
}

void updateDanger(void) {
  int s = bombSignature();
  if (s != dangerSig) { dangerSig = s; computeDanger(); }
}

