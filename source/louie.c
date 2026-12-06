// louie.c -- Louie the companion (phase E P5 / E2). See louie.h
// for the ruling trail and the DI seams. Everything Louie is --
// state, trail, actions, his private RNG -- lives in this file.
#include "louie.h"
#include "field.h"   // paintCell / queueCellDirty / cellKind / painted
#include "game.h"    // setDamageInterceptor / spawnSparkle / dbgLog
#include "louie_sprites.h"   // generated provisional art (tools/gen_louie_sprite.py)

#define TRAIL_N 128          // player-position ring (1 sample / frame)
#define TRAIL_DELAY 45       // he follows where the player was 45f ago
#define LOUIE_SPEED 3        // px/frame (player base is 2)
#define DASH_CELLS 10
#define DASH_SPEED 4
#define RAIN_FRAMES 300      // 5 s of rain
#define STAMP_FRAMES 24      // hop up + slam down
#define RETURN_PCT 30        // reappearance chance per floor (ruling)

static int lState = LOUIE_UNMET;
static int lColor = -1;
static Pos lP;                       // pixel centre, field coords
static int lRescueX = -1, lRescueY = -1;
static int lSpecialUsed = 0;         // per floor (rulings: 1/floor)
static int lSparkT = 0;              // rescue sparkle timer

// The trail ring lives in EWRAM (.sbss, like botDist): IWRAM is
// nearly full -- with these 512 bytes in .bss the stack headroom
// fell from ~1112 to ~480 bytes and the deep bot / loadFloor call
// chains began overwriting .data (nondeterministic invalid jumps,
// bot builds only; found in P5 verification). Keep it in EWRAM.
static s16 trailX[TRAIL_N] __attribute__((section(".sbss"), aligned(4)));
static s16 trailY[TRAIL_N] __attribute__((section(".sbss"), aligned(4)));
static int trailHead = 0, trailN = 0;
static int lastPlX = 0, lastPlY = 0;

static int actKind = 0;              // 0 none, 1 dash, 2 stamp
static int actT = 0;
static int dashDx = 0, dashDy = 0, dashLeft = 0, dashPainted = 0;
static int dashCellX = -1, dashCellY = -1;
static int rainT = 0, rainCX = 0, rainCY = 0, rainPainted = 0;

// Private RNG stream (same LCG family as itemRng): Louie's colour
// and return rolls must not shift the gameplay stream, or every
// pre-P5 bot sequence would diverge for reasons unrelated to play.
static u32 louieRng = 1;
static int louieRoll(int n) {
  louieRng = louieRng * 1103515245u + 12345u;
  return (int)((louieRng >> 16) % (u32)n);
}

// ---------------------------------------------------------------

static void trailReset(void) {
  trailHead = 0; trailN = 0;
  lastPlX = pl.p.x; lastPlY = pl.p.y;
}

static int louieIntercept(int fromX, int fromY);

// source: 0 = the 2F rescue, 1 = a 30% reappearance. On a rejoin
// the colour is drawn from the two he does NOT currently wear
// (ruling: rejoining means a different colour = a different
// special). On the rescue the colour was already fixed when he
// appeared on the floor (see louieFloorStart), so the player can
// see which special they are rescuing.
static void louieJoin(int source) {
  if (source == 1) {
    int r = louieRoll(2);
    lColor = (r >= lColor) ? r + 1 : r;   // one of the other two
    lP.x = pl.p.x; lP.y = pl.p.y;
  }
  lState = LOUIE_FOLLOW;
  actKind = 0; actT = 0; rainT = 0;
  trailReset();
  setDamageInterceptor(louieIntercept);
  spawnSparkle(fcellX(lP.x), fcellY(lP.y));
  gd_sfx_seq(SFX_OPEN, 3, 11);   // provisional join chime
  dbgLog(119, lColor, source);
}

// The shoulder-block (P1 DamageInterceptor). He absorbs a hit ONLY
// when it would actually damage the player: invulnerability frames
// are declined (nothing to shoulder). (Two older declines went
// away with their systems: the barrier shield item in the
// 2026-12-03 ruling and the B-hold guard in the 2026-12-04
// ruling -- invulnerability is the only decline left.)
// Absorbing means he flees immediately -- one block per joining.
static int louieIntercept(int fromX, int fromY) {
  (void)fromX; (void)fromY;
  if (lState != LOUIE_FOLLOW) return 0;
  if (pl.invuln > 0) return 0;
  dbgLog(120, pl.hp, lColor);          // hp logged UNCHANGED
  spawnSparkle(fcellX(lP.x), fcellY(lP.y));
  gd_sfx_sweep(880, 220, 12, 10);      // provisional "poof" cue
  lState = LOUIE_AWAY;
  actKind = 0; actT = 0; rainT = 0;
  setDamageInterceptor(0);
  dbgLog(121, 1, lColor);
  return 1;
}

void louieResetRun(void) {
  lState = LOUIE_UNMET;
  lColor = -1;
  lSpecialUsed = 0;
  actKind = 0; actT = 0; rainT = 0;
  lRescueX = -1; lRescueY = -1;
  louieRng = (runSeed ^ 0x4C4F5549u) | 1u;   // "LOUI"
  setDamageInterceptor(0);
}

void louieFloorStart(int idx) {
  lSpecialUsed = 0;              // the special is per-floor
  actKind = 0; actT = 0; rainT = 0;
  if (lState == LOUIE_FOLLOW) {
    lP.x = pl.p.x; lP.y = pl.p.y;
    trailReset();
    setDamageInterceptor(louieIntercept);
    return;
  }
  setDamageInterceptor(0);
  if (idx == 1 && lState == LOUIE_UNMET) {
    // 2F rescue (F9, reach-based): he waits on the passable cell
    // farthest from the spawn (Manhattan, row-major first wins) --
    // never on a trap / conveyor / stairs / enemy start cell.
    int best = -1, bx = -1, by = -1;
    for (int y = 0; y < ROWS; y++)
      for (int x = 0; x < COLS; x++) {
        if (cellKind[y][x] != 0) continue;
        if (trapLayer[y][x] || convDir[y][x] != 0xFF) continue;
        if ((x == spawnX && y == spawnY) ||
            (x == stairsX && y == stairsY)) continue;
        int onEnemy = 0;
        for (int i = 0; i < FLOORS[idx].enemyCount; i++)
          if (curEnemyStart[i][0] == x && curEnemyStart[i][1] == y)
            onEnemy = 1;
        if (onEnemy) continue;
        int d = x - spawnX; if (d < 0) d = -d;
        int e = y - spawnY; if (e < 0) e = -e;
        if (d + e > best) { best = d + e; bx = x; by = y; }
      }
    if (bx >= 0) {
      lRescueX = bx; lRescueY = by;
      lP.x = centerOf(bx); lP.y = centerOf(by);
      lColor = louieRoll(3);   // decided when he appears (ruling)
      lState = LOUIE_RESCUE;
      lSparkT = 0;
      dbgLog(118, bx, by);
    }
    return;
  }
  if (lState == LOUIE_RESCUE) {   // climbed past 2F without him:
    lState = LOUIE_UNMET;         // missed for this run (no way back)
    lRescueX = -1; lRescueY = -1;
    return;
  }
  if (lState == LOUIE_AWAY) {
    int ok = louieRoll(100) < RETURN_PCT;
    dbgLog(122, idx, ok);
    if (ok) louieJoin(1);
  }
}

// ---------------------------------------------------------------

static void trailTarget(int *tx, int *ty) {
  if (trailN == 0) { *tx = pl.p.x; *ty = pl.p.y; return; }
  int back = trailN - 1;
  if (back > TRAIL_DELAY) back = TRAIL_DELAY;
  int i = (trailHead - 1 - back) & (TRAIL_N - 1);
  *tx = trailX[i]; *ty = trailY[i];
}

// Axis-separated pixel movement with lane assist, mirroring
// main.c's moveEntity but clamped so he settles on the target
// instead of orbiting it.
static void louieMoveToward(int tx, int ty, int spd) {
  int dx = (tx > lP.x) ? 1 : (tx < lP.x) ? -1 : 0;
  int dy = (ty > lP.y) ? 1 : (ty < lP.y) ? -1 : 0;
  if (dx != 0) {   // lane assist toward the row centre
    int cy = centerOf(fcellY(lP.y));
    if (lP.y < cy && !boxCollides(lP.x, lP.y + 1)) lP.y++;
    else if (lP.y > cy && !boxCollides(lP.x, lP.y - 1)) lP.y--;
  }
  if (dy != 0) {
    int cx = centerOf(fcellX(lP.x));
    if (lP.x < cx && !boxCollides(lP.x + 1, lP.y)) lP.x++;
    else if (lP.x > cx && !boxCollides(lP.x - 1, lP.y)) lP.x--;
  }
  for (int s = 0; s < spd; s++) {
    if (lP.x < tx && !boxCollides(lP.x + 1, lP.y)) lP.x++;
    else if (lP.x > tx && !boxCollides(lP.x - 1, lP.y)) lP.x--;
    if (lP.y < ty && !boxCollides(lP.x, lP.y + 1)) lP.y++;
    else if (lP.y > ty && !boxCollides(lP.x, lP.y - 1)) lP.y--;
  }
}

// Painting rule shared by all three specials: exactly the cells a
// blast could paint (floor / stairs -- never a standing soft
// block, never water), through paintCell + a BG refresh, the same
// write path blastExecute uses.
static int louiePaintCell(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  if (cellKind[cy][cx] != 0 && cellKind[cy][cx] != 4) return 0;
  int fresh = !painted[cy][cx];
  if (fresh) paintCell(cx, cy);
  queueCellDirty(cx, cy);
  return fresh;
}

static void updateDash(void) {
  int steps = DASH_SPEED;
  while (steps-- > 0 && dashLeft > 0) {
    int nx = lP.x + dashDx, ny = lP.y + dashDy;
    if (boxCollides(nx, ny)) { dashLeft = 0; break; }
    lP.x = nx; lP.y = ny; dashLeft--;
    int cx = fcellX(lP.x), cy = fcellY(lP.y);
    if (cx != dashCellX || cy != dashCellY) {
      dashCellX = cx; dashCellY = cy;
      if (louiePaintCell(cx, cy)) dashPainted++;
    }
  }
  if (dashLeft <= 0) {
    actKind = 0;
    dbgLog(124, 0, dashPainted);
    trailReset();   // he walks back along the player's fresh trail
  }
}

static void updateStamp(void) {
  if (--actT > 0) return;
  actKind = 0;
  int cx0 = fcellX(lP.x), cy0 = fcellY(lP.y), n = 0;
  for (int y = cy0 - 1; y <= cy0 + 1; y++)
    for (int x = cx0 - 1; x <= cx0 + 1; x++)
      if (louiePaintCell(x, y)) { n++; spawnSparkle(x, y); }
  gd_sfx_sweep(160, 60, 10, 12);   // provisional slam cue
  dbgLog(124, 2, n);
}

static void updateRain(void) {
  rainT--;
  if ((rainT % 5) == 0) {
    for (int tries = 0; tries < 8; tries++) {
      int x = rainCX + louieRoll(5) - 2;
      int y = rainCY + louieRoll(5) - 2;
      if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
      if (painted[y][x]) continue;
      if (louiePaintCell(x, y)) {
        spawnSparkle(x, y);
        rainPainted++;
        break;
      }
    }
  }
  if (rainT <= 0) dbgLog(124, 1, rainPainted);
}

void louieTrySpecial(void) {
  if (lState != LOUIE_FOLLOW || lSpecialUsed || actKind != 0) return;
  lSpecialUsed = 1;
  dbgLog(123, lColor, 0);
  gd_sfx_seq(SFX_SHOT, 2, 10);   // provisional cast cue
  if (lColor == 0) {             // green: kakenuke dash
    static const int FDX[4] = { 0, 0, -1, 1 };
    static const int FDY[4] = { 1, -1, 0, 0 };
    dashDx = FDX[pl.face & 3]; dashDy = FDY[pl.face & 3];
    dashLeft = DASH_CELLS * TILE;
    dashPainted = 0;
    dashCellX = fcellX(lP.x); dashCellY = fcellY(lP.y);
    actKind = 1;
  } else if (lColor == 1) {      // blue: ironuri rain
    rainCX = fcellX(lP.x); rainCY = fcellY(lP.y);
    rainT = RAIN_FRAMES; rainPainted = 0;
  } else {                       // red: dosun stamp
    actKind = 2; actT = STAMP_FRAMES;
  }
}

void updateLouie(u16 pressed) {
  // 2026-12-03 ruling (design review point 3): L is Louie's
  // special trigger, and like every press in this game it must
  // never be met with silence. While Louie is not at the
  // player's side (unmet / being rescued) the special can never
  // fire, so answer with the shared deny blip here; the
  // at-his-side cases are handled at the trigger site below.
  if ((pressed & KEY_L) && lState != LOUIE_FOLLOW)
    gd_sfx_seq(SFX_DENY, 1, 9);
  if (lState == LOUIE_RESCUE) {
    if (curFloor != 1) { lState = LOUIE_UNMET; return; }
    if (++lSparkT >= 50) { lSparkT = 0; spawnSparkle(lRescueX, lRescueY); }
    if (fcellX(pl.p.x) == lRescueX && fcellY(pl.p.y) == lRescueY)
      louieJoin(0);
    return;
  }
  if (lState != LOUIE_FOLLOW) return;
  // a teleport (warp trap) invalidates the trail: restart it here
  {
    int jx = pl.p.x - lastPlX; if (jx < 0) jx = -jx;
    int jy = pl.p.y - lastPlY; if (jy < 0) jy = -jy;
    if (jx > 64 || jy > 64) trailReset();
  }
  trailX[trailHead] = (s16)pl.p.x; trailY[trailHead] = (s16)pl.p.y;
  trailHead = (trailHead + 1) & (TRAIL_N - 1);
  if (trailN < TRAIL_N) trailN++;
  lastPlX = pl.p.x; lastPlY = pl.p.y;
  if (rainT > 0) updateRain();
  // The trigger itself: fire under exactly louieTrySpecial()'s
  // own conditions; a press that cannot fire (special already
  // used this floor, or one is still running) gets the deny
  // blip instead of silence (2026-12-03 ruling).
  if (pressed & KEY_L) {
    if (actKind == 0 && !lSpecialUsed) louieTrySpecial();
    else gd_sfx_seq(SFX_DENY, 1, 9);
  }
  if (actKind == 1) { updateDash(); return; }
  if (actKind == 2) { updateStamp(); return; }
  // safety warp: never leave him stranded across the map (e.g. a
  // warp that landed inside the 64px trail-reset threshold)
  {
    int dx = pl.p.x - lP.x; if (dx < 0) dx = -dx;
    int dy = pl.p.y - lP.y; if (dy < 0) dy = -dy;
    if (dx > 14 * TILE || dy > 14 * TILE) {
      lP.x = pl.p.x; lP.y = pl.p.y;
      trailReset();
      return;
    }
  }
  int tx, ty;
  trailTarget(&tx, &ty);
  louieMoveToward(tx, ty, LOUIE_SPEED);
}

// ---------------------------------------------------------------

int louieState(void) { return lState; }
int louieColor(void) { return lColor; }
int louieVisible(void) {
  return lState == LOUIE_RESCUE || lState == LOUIE_FOLLOW;
}
int louieDrawX(void) { return lP.x; }
int louieDrawY(void) {
  int y = lP.y;
  if (actKind == 2) {   // stamp hop: up 12f, down 12f, paint on landing
    int e = STAMP_FRAMES - actT;
    y -= (e <= 12) ? e : STAMP_FRAMES - e;
  } else if ((frameCount >> 3) & 1) y -= 1;   // gentle 2-step bob
  return y;
}
int louieCellX(void) { return fcellX(lP.x); }
int louieCellY(void) { return fcellY(lP.y); }
int louieSpecialUsed(void) { return lSpecialUsed; }
int louieRainActive(void) { return rainT > 0; }
int louieRainCellX(void) { return rainCX; }
int louieRainCellY(void) { return rainCY; }

const u8 *louieSprData(int color) {
  if (color < 0) color = 0;
  if (color > 2) color = 2;
  return louieSprTiles4[color];
}
const u8 *louieCloudData(void) { return louieCloudTiles4; }

void louieTestSetColor(int color) {
  if (color < 0 || color > 2) return;
  lColor = color;
  lSpecialUsed = 0;
}
