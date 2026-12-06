// karen.c -- Karen's AI and her homing light bullet.
#include "common.h"
#include "karen.h"
#include "gfx.h"
#include "field.h"
#include "bomb.h"
#include "boss.h"
#include "enemy.h"   // introAnchorHolding (intro front-load)
#include "game.h"

Karen ka;

Bullet bullet;

// ------------------------------------------------------------------
// P1 / DI: Karen's weapon (WeaponOps, see karen.h). The light bullet
// implemented further down is the default; Pico's gun (phase E) will
// be a second implementation installed via setKarenWeapon(). The
// default table's tryFire/update are the pre-P1 inline firing code
// and updateBullet() body, moved behind the table unchanged.
static int lightBulletTryFire(Enemy *target, int bigT);
static void lightBulletUpdate(void);
static int lightBulletBusy(void);
static const WeaponOps lightBulletOps = {
  lightBulletTryFire, lightBulletUpdate, lightBulletBusy
};
const WeaponOps *karenWeapon = &lightBulletOps;
void setKarenWeapon(const WeaponOps *ops) {
  karenWeapon = ops ? ops : &lightBulletOps;
}

// ------------------------------------------------------- autonomy (2026-12-03)
// DI switch for the 2026-12-03 ruling (Karen autonomous + paint
// help; design: sprint/karen/DESIGN.md): 1 = she picks her own
// targets (karenSelfRepath), stops to shoot, and her light bullet
// paints the floor it lands on; 0 = the legacy follow-the-player
// behaviour, restored exactly. The flee logic, the revive shift
// and the EASY rendezvous are NOT behind this switch (they predate
// it and stay always on).
int karenAutonomy = 1;
void karenSetAutonomy(int on) { karenAutonomy = on ? 1 : 0; }

void hurtKaren(int fromX, int fromY) {
  (void)fromX; (void)fromY;
  if (ka.down > 0 || ka.invuln > 0) return;
  ka.hp--; ka.invuln = 60;
  gd_sfx_seq(SFX_KHIT, 2, 7);   // phase D: N05 Karen damage SE
  dbgLog(17, ka.hp, (fcellY(ka.p.y) << 4) | fcellX(ka.p.x));
  if (ka.hp <= 0) {
    ka.down = karenDownNow();
    karenDownThisFloor = 1; karenDownThisRun = 1;
    msgKind = 5; msgTimer = 150;
    gd_sfx_sweep(300, 50, 30, 11);
    musOnKarenDown();   // phase D: J4a down jingle
    dbgLog(18, 0, 0);
  }
}

// ------------------------------------------------------- Karen pathfinding
// BFS over painted cells only. Karen may never step on unpainted floor.
s16 bfsDist[ROWS][COLS] IWRAM_DATA;
u8 bfsQX[COLS * ROWS] IWRAM_DATA, bfsQY[COLS * ROWS] IWRAM_DATA;
int bfsVisitN = 0;   // P0/O3: cells the latest BFS over bfsDist
                     // visited, in bfsQX/bfsQY[0..bfsVisitN) (BFS
                     // order) -- the exact set the next bfsPainted
                     // must re-clear. Written by bfsPainted and by
                     // trapWarp (main.c), the only direct BFS writer
                     // (see karen.h for the invariant).
static int bfsDistReady = 0;   // distance field seeded once (O3)
static u8 kPathX[COLS * ROWS] IWRAM_DATA, kPathY[COLS * ROWS] IWRAM_DATA;
int kPathLen = 0, kPathIdx = 0;
int kTargetX = -1, kTargetY = -1;
int kRepathCd = 0;
// karenfix (2026-12-03, 4F stall): 1 while Karen's current
// self-chosen objective is the stairs rendezvous (karenSelfRepath
// priority 1). The stop-and-shoot hold in updateKaren is the
// emergent behaviour of the priority-3 firing-position choice
// (DESIGN.md 1-2); applied unconditionally it also vetoed the
// walk to the rendezvous whenever an enemy lingered within range
// of her route, inverting the design's priority order and
// stranding her mid-route forever (she holds a live path, an
// enemy stays within Chebyshev 2, and the floor can never clear
// because clearing requires her at the stairs). While the flag
// is set she keeps walking -- she still fires on the move; the
// firing block never depended on the hold.
static int kRendezObjective = 0;
// karen2 tuning: the objective kind of Karen's current self-chosen
// path (set by karenSelfRepath / karenRepath): 0 none, 1 stairs
// rendezvous, 2 firing position, 3 frontier, 4 expansion post,
// 5 follow anchor. Read by the approach-speed rule in updateKaren.
static int kObjective = 0;
int kFleeing = 0, kFleeX = -1, kFleeY = -1, kFleeSig = -1;
int kReturnBoost = 0;   // karenfix: hurry back to the player right
                               // after a flee ends (same speed as fleeing)
                               // until she reaches her follow target

static int karenWalkable(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  if (!painted[cy][cx]) return 0;
  if (bombAt(cx, cy)) return 0;
  return 1;
}

// BFS from (sx,sy) over painted cells; fills bfsDist (-1 = unreachable).
// Karen's own cell always counts as reachable ground.
// Linear-index implementation: the naive 2D-index version recomputed
// (y*COLS+x) addressing per neighbor and cost ~95 lines (timer-measured);
// this version keeps a running linear index and costs a few lines.
static int bfsAnyGround = 0;   // ruling 26: EASY autonomous rendezvous
                               // may cross unpainted floor (set only
                               // around karenAutoRepath's BFS call)
static inline int __attribute__((always_inline)) bfsWalkable(const u8 *kind, const u8 *pnt,
                       const int *bombIdx, int nb, int ni, const u8 *dng, int safeOnly) {
  u8 k = kind[ni];
  if (k == 1 || k == 2 || k == 3 || k == 5) return 0;   // water too (step 3)
  if (!bfsAnyGround && !pnt[ni]) return 0;
  if (safeOnly && dng[ni]) return 0;
  for (int i = 0; i < nb; i++) if (bombIdx[i] == ni) return 0;
  return 1;
}
// safeOnly != 0: only cells outside the predicted blast (dangerMap) count
// as walkable (the start cell itself is always allowed).
void __attribute__((section(".iwram_code"), long_call)) bfsPainted(int sx, int sy, int safeOnly) {
  s16 *dist = &bfsDist[0][0];
  const u8 *kind = &cellKind[0][0];
  const u8 *pnt = &painted[0][0];
  const u8 *dng = &dangerMap[0][0];
  // O3 (epoch-style clear): dist is written only in this function and
  // always together with an enqueue, so the cells with dist != -1 are
  // exactly the previous run's queue record. Clear just those (the
  // first call seeds the whole field once); the field contents after
  // every call are identical to the old full 1024-cell clear.
  if (!bfsDistReady) {
    for (int i = 0; i < COLS * ROWS; i++) dist[i] = -1;
    bfsDistReady = 1;
  } else {
    for (int i = 0; i < bfsVisitN; i++)
      dist[bfsQY[i] * COLS + bfsQX[i]] = -1;
  }
  int bombIdx[MAX_BOMBS], nb = 0;
  for (int i = 0; i < MAX_BOMBS; i++)
    if (bombs[i].active) bombIdx[nb++] = bombs[i].cy * COLS + bombs[i].cx;
  int head = 0, tail = 0;
  int start = sy * COLS + sx;
  dist[start] = 0;
  bfsQX[tail] = (u8)sx; bfsQY[tail] = (u8)sy; tail++;
  while (head < tail) {
    int cx = bfsQX[head], cy = bfsQY[head]; head++;
    int cur = cy * COLS + cx;
    int dcur = dist[cur] + 1;
    if (cx > 0) {
      int ni = cur - 1;
      if (dist[ni] < 0 && bfsWalkable(kind, pnt, bombIdx, nb, ni, dng, safeOnly)) {
        dist[ni] = (s16)dcur; bfsQX[tail] = (u8)(cx - 1); bfsQY[tail] = (u8)cy; tail++;
      }
    }
    if (cx < COLS - 1) {
      int ni = cur + 1;
      if (dist[ni] < 0 && bfsWalkable(kind, pnt, bombIdx, nb, ni, dng, safeOnly)) {
        dist[ni] = (s16)dcur; bfsQX[tail] = (u8)(cx + 1); bfsQY[tail] = (u8)cy; tail++;
      }
    }
    if (cy > 0) {
      int ni = cur - COLS;
      if (dist[ni] < 0 && bfsWalkable(kind, pnt, bombIdx, nb, ni, dng, safeOnly)) {
        dist[ni] = (s16)dcur; bfsQX[tail] = (u8)cx; bfsQY[tail] = (u8)(cy - 1); tail++;
      }
    }
    if (cy < ROWS - 1) {
      int ni = cur + COLS;
      if (dist[ni] < 0 && bfsWalkable(kind, pnt, bombIdx, nb, ni, dng, safeOnly)) {
        dist[ni] = (s16)dcur; bfsQX[tail] = (u8)cx; bfsQY[tail] = (u8)(cy + 1); tail++;
      }
    }
  }
  bfsVisitN = tail;
}

// Build kPath from the current bfsDist field: descend from (tx,ty) back
// to Karen's cell (kx,ky), then reverse. Works for both the plain and the
// safe-only BFS (both are unit-step distance fields).
static void buildPathFromDist(int tx, int ty, int kx, int ky) {
  int n = 0;
  int cx = tx, cy = ty;
  static u8 revX[COLS * ROWS], revY[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
  while (!(cx == kx && cy == ky)) {
    if (bfsDist[cy][cx] <= 0) { n = 0; break; }   // no route; stay put
    revX[n] = (u8)cx; revY[n] = (u8)cy; n++;
    int dcur = bfsDist[cy][cx];
    int moved = 0;
    static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (bfsDist[ny][nx] == dcur - 1) { cx = nx; cy = ny; moved = 1; break; }
    }
    if (!moved) { n = 0; break; }   // should not happen; stay put
  }
  kPathLen = n; kPathIdx = 0;
  for (int i = 0; i < n; i++) {
    kPathX[i] = revX[n - 1 - i];
    kPathY[i] = revY[n - 1 - i];
  }
}

static int minEnemyDist(int x, int y) {
  int best = 99;
  for (int i = 0; i < MAX_ENEMIES; i++) {
    if (!en[i].alive) continue;
    int d = fcellX(en[i].p.x) - x; if (d < 0) d = -d;
    int e = fcellY(en[i].p.y) - y; if (e < 0) e = -e;
    if (d + e < best) best = d + e;
  }
  return best;
}
static int minBombDist(int x, int y) {
  int best = 99;
  for (int i = 0; i < MAX_BOMBS; i++) {
    if (!bombs[i].active) continue;
    int d = bombs[i].cx - x; if (d < 0) d = -d;
    int e = bombs[i].cy - y; if (e < 0) e = -e;
    if (d + e < best) best = d + e;
  }
  return best;
}

// P-02 (SPEC 4-4 / rule K10): pick Karen's flee target and build her path.
// First choice: the NEAREST reachable painted cell outside every predicted
// blast, measured on the plain painted-ground BFS. The escape route may
// cross the edge of the predicted cross -- she has the whole fuse to walk
// out; what matters is the cell she ends up on. (The previous safe-only
// BFS dead-ended whenever all four neighbours were inside the cross --
// the common spawn case -- and the fallback then sent her to the painted
// cell FARTHEST from every bomb, which read as her fleeing dramatically
// across the floor; karenfix.) Ties go to the cell farthest from any
// enemy. Fallback ("best effort", only when every reachable painted cell
// is inside a predicted blast): the reachable painted cell farthest from
// every bomb, via the same distance field. She never leaves painted
// ground either way. Always succeeds (her own cell is reachable by
// definition), so the return value is always 1.
static int karenSelectFlee(int kx, int ky) {
  bfsPainted(kx, ky, 0);   // plain distance field over painted ground
  // P0/O1: the target scans in this file iterate the painted-cell
  // list (field.h) instead of all 1024 cells. The candidate set is
  // the same (reachable painted cells, plus Karen's own cell via the
  // li == -1 slot when it is not painted -- her BFS start cell is
  // reachable by definition either way), and every comparison gains
  // the cell index as its final tie-break, so the winner is exactly
  // the old row-major first-wins cell. minEnemyDist / minBombDist are
  // pure, so their call counts changing is unobservable.
  int bestD = 1 << 29, bestE = -1, bestIdx = 1 << 29, tx = -1, ty = -1;
  for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
    int idx = li < 0 ? ky * COLS + kx : paintList[li];
    int x = idx % COLS, y = idx / COLS;
    if (bfsDist[y][x] < 0 || dangerMap[y][x]) continue;
    int d = bfsDist[y][x];
    if (d < bestD) { bestD = d; bestE = minEnemyDist(x, y); bestIdx = idx; tx = x; ty = y; }
    else if (d == bestD) {
      int e = minEnemyDist(x, y);
      if (e > bestE || (e == bestE && idx < bestIdx)) { bestE = e; bestIdx = idx; tx = x; ty = y; }
    }
  }
  if (tx >= 0) {
    buildPathFromDist(tx, ty, kx, ky);
    kFleeX = tx; kFleeY = ty; kFleeSig = dangerSig;
    dbgLog(34, tx, ty);
    return 1;
  }
  // no danger-free cell reachable: best effort, farthest from bombs
  int bestB = -1;
  bestD = 1 << 29; bestIdx = 1 << 29; tx = kx; ty = ky;
  for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
    int idx = li < 0 ? ky * COLS + kx : paintList[li];
    int x = idx % COLS, y = idx / COLS;
    if (bfsDist[y][x] < 0) continue;
    int b = minBombDist(x, y);
    int d = bfsDist[y][x];
    if (b > bestB || (b == bestB && (d < bestD || (d == bestD && idx < bestIdx)))) {
      bestB = b; bestD = d; bestIdx = idx; tx = x; ty = y;
    }
  }
  buildPathFromDist(tx, ty, kx, ky);
  kFleeX = tx; kFleeY = ty; kFleeSig = dangerSig;
  dbgLog(34, tx, ty);
  return 1;
}

// Choose Karen's target cell and build the path (descending bfsDist).
static void karenRepath(void) {
  kRendezObjective = 0;   // karenfix: the legacy follow has no rendezvous objective
  kObjective = 5;
  int c0 = costNow();
  int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
  int px = fcellX(pl.p.x), py = fcellY(pl.p.y);
  u32 tBfs0 = timerNow();
  bfsPainted(kx, ky, 0);
  u32 tBfs = timerNow() - tBfs0;   // in 256-cycle units; 1 line = 4.8125 units
  int cBfs = costNow() - c0; if (cBfs < 0) cBfs += 228;
  if (tBfs > 100) dbgLog(29, (int)(tBfs & 0xFF), (int)((tBfs >> 8) & 0xFF));
  bfsRuns++;
  int tx, ty;
  if (px >= 0 && py >= 0 && px < COLS && py < ROWS && bfsDist[py][px] >= 0) {  // (flat view below)
    tx = px; ty = py;                       // player stands on painted ground
  } else {
    // nearest reachable painted cell to the player (Manhattan)
    // P0/O1: painted-list iteration (see karenSelectFlee); the index
    // tie-break keeps the old row-major winner.
    int best = 1 << 29, bestIdx = 1 << 29; tx = kx; ty = ky;
    for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
      int idx = li < 0 ? ky * COLS + kx : paintList[li];
      int x = idx % COLS, y = idx / COLS;
      if (bfsDist[y][x] < 0) continue;
      int d = x - px; if (d < 0) d = -d;
      int e = y - py; if (e < 0) e = -e;
      if (d + e < best || (d + e == best && idx < bestIdx)) {
        best = d + e; bestIdx = idx; tx = x; ty = y;
      }
    }
  }
  int cSearch = costNow() - c0; if (cSearch < 0) cSearch += 228;
  kTargetX = tx; kTargetY = ty;
  buildPathFromDist(tx, ty, kx, ky);
  int c = costNow() - c0; if (c < 0) c += 228;
  if (c > maxBfsCost) maxBfsCost = c;
  if (c > 40) {
    dbgLog(27, cBfs, cSearch - cBfs);
    dbgLog(28, c - cSearch, kPathLen);
  }
}

// Would a bullet hit landing on cell (x, y) paint it? Exactly
// the condition karenPaintBulletCell applies to the enemy's
// cell: plain floor, unpainted, and touching painted ground, so
// her paint always grows connected from the edge.
static int karenCellPaintable(int x, int y) {
  if (cellKind[y][x] != 0 || painted[y][x]) return 0;
  return (x > 0 && painted[y][x - 1]) ||
         (x < COLS - 1 && painted[y][x + 1]) ||
         (y > 0 && painted[y - 1][x]) ||
         (y < ROWS - 1 && painted[y + 1][x]);
}

// ------------------------------------------------- autonomy target choice
// karenSelfRepath: the autonomous target choice of the 2026-12-03
// ruling (design: sprint/karen/DESIGN.md), extended by the
// 2026-12-04 ruling (owner's hands-on feedback: Karen should
// paint aggressively on her own, and act independently while the
// stairs are closed). Priority:
//   1. stairs rendezvous over paint (non-EASY; EASY has ruling 26)
//   2. firing positions for an engaged enemy -- her own cell
//      qualifies, which is what makes her stop and shoot. Since
//      2026-12-04, positions whose nearest engaged enemy stands
//      on a PAINTABLE cell outrank all others: those are the
//      shots that push the territory edge outward (the hit
//      paints the enemy's cell), so expansion comes before
//      merely nearest.
//   3. the frontier cell closest to an engaged enemy (a painted
//      cell touching unpainted plain floor)
//   4. the expansion post (2026-12-04): with nothing above
//      available -- in particular with no engaged enemy at all --
//      the reachable frontier cell nearest to Karen. She holds
//      the edge on her own instead of shadowing the player.
//   5. the legacy follow anchor (the target choice of karenRepath,
//        mirrored below on the field computed here); now reached
//        only when no frontier is reachable at all.
// Engaged enemies: live normal enemies within KAREN_ENGAGE_RADIUS
// (Chebyshev) of the PLAYER -- her theatre stays around the player,
// so she never wanders off alone or steals the player's painting.
#define KAREN_ENGAGE_RADIUS 8
static int karenEngagedCell(int i, int px, int py, int *ex, int *ey) {
  if (!en[i].alive) return 0;
  if (en[i].type == 11 && en[i].specMode == 0) return 0;   // disguised mimic
  int x = fcellX(en[i].p.x), y = fcellY(en[i].p.y);
  int dx = x - px; if (dx < 0) dx = -dx;
  int dy = y - py; if (dy < 0) dy = -dy;
  if ((dx > dy ? dx : dy) > KAREN_ENGAGE_RADIUS) {
    // karen2 tuning: an enemy close to Karen herself is her
    // business too, even when the player is far away -- she
    // defends her own patch instead of waiting for the fight
    // to come within the player's radius.
    int kx2 = fcellX(ka.p.x), ky2 = fcellY(ka.p.y);
    int ddx = x - kx2; if (ddx < 0) ddx = -ddx;
    int ddy = y - ky2; if (ddy < 0) ddy = -ddy;
    if ((ddx > ddy ? ddx : ddy) > 4) return 0;
  }
  *ex = x; *ey = y;
  return 1;
}

static void karenSelfRepath(int kx, int ky) {
  int c0 = costNow();
  int px = fcellX(pl.p.x), py = fcellY(pl.p.y);
  kRendezObjective = 0;   // karenfix: only priority 1 below sets it
  bfsPainted(kx, ky, 0);
  bfsRuns++;
  if (stairsOpen && stairsX >= 0) {
    // 1. stairs open (non-EASY reaches here): rendezvous over paint
    int r = rendezRadius();
    int bestD = 1 << 29, bestIdx = 1 << 29, bx = -1, by = -1;
    for (int y = stairsY - r; y <= stairsY + r; y++)
      for (int x = stairsX - r; x <= stairsX + r; x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        int d = bfsDist[y][x];
        if (d < 0) continue;
        int idx = y * COLS + x;
        if (d < bestD || (d == bestD && idx < bestIdx)) {
          bestD = d; bestIdx = idx; bx = x; by = y;
        }
      }
    if (bx >= 0) {
      kTargetX = bx; kTargetY = by;
      kRendezObjective = 1;   // karenfix: combat must not veto this walk
      kObjective = 1;
      buildPathFromDist(bx, by, kx, ky);
      int c = costNow() - c0; if (c < 0) c += 228;
      if (c > maxBfsCost) maxBfsCost = c;
      return;
    }
    // no painted route to the stairs: fall through to the anchor
  } else {
    int ex[MAX_ENEMIES], ey[MAX_ENEMIES], ne = 0;
    for (int i = 0; i < MAX_ENEMIES; i++)
      if (karenEngagedCell(i, px, py, &ex[ne], &ey[ne])) ne++;
    if (ne == 0) {
      // karen2 tuning (2026-12-04 measurement): in the mid game
      // the engaged set (player radius) is empty or unreachable
      // for long stretches while the nearest enemy sits 7-10
      // cells away -- she parked at a frontier and fired zero
      // shots in the measured mid phases. With nothing engaged,
      // the nearest live enemy within her wider theatre (12
      // cells) becomes the objective for the same two passes:
      // she takes a firing position within range of it (or the
      // frontier facing it) and holds it as an ambush instead
      // of waiting for the fight to come to her.
      int bd = 99, bx2 = 0, by2 = 0;
      for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!en[i].alive) continue;
        if (en[i].type == 11 && en[i].specMode == 0) continue;
        int x = fcellX(en[i].p.x), y = fcellY(en[i].p.y);
        int dx = x - kx; if (dx < 0) dx = -dx;
        int dy = y - ky; if (dy < 0) dy = -dy;
        int d = dx > dy ? dx : dy;
        if (d < bd) { bd = d; bx2 = x; by2 = y; }
      }
      if (bd <= 12) { ex[0] = bx2; ey[0] = by2; ne = 1; }
    }
    if (ne > 0) {
      int range = karenRangeNow();
      // pass 0: firing positions -- key (paintable, BFS dist,
      //         enemy dist, idx); the paintable key is the
      //         2026-12-04 expansion-first rule (see the header)
      // pass 1: frontier cells   -- key (enemy dist, BFS dist, idx)
      // P0/O1 discipline: painted-list iteration, cell index as the
      // final tie-break (row-major first-wins), as in karenRepath.
      for (int pass = 0; pass < 2; pass++) {
        int bestK0 = 1 << 29, bestK1 = 1 << 29, bestK2 = 1 << 29, bestIdx = 1 << 29, bx = -1, by = -1;
        for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
          int idx = li < 0 ? ky * COLS + kx : paintList[li];
          int x = idx % COLS, y = idx / COLS;
          int d = bfsDist[y][x];
          if (d < 0) continue;
          int ed = 99;   // Chebyshev distance to the nearest engaged enemy
          for (int j = 0; j < ne; j++) {
            int dx = ex[j] - x; if (dx < 0) dx = -dx;
            int dy = ey[j] - y; if (dy < 0) dy = -dy;
            int cc = dx > dy ? dx : dy;
            if (cc < ed) ed = cc;
          }
          int k0 = 0, k1, k2;
          if (pass == 0) {
            if (ed > range) continue;
            k0 = 1;   // 1 = a plain firing position; 0 = the shot
                      // from here can paint (expansion shot)
            for (int j = 0; j < ne; j++) {
              int dx = ex[j] - x; if (dx < 0) dx = -dx;
              int dy = ey[j] - y; if (dy < 0) dy = -dy;
              if ((dx > dy ? dx : dy) == ed &&
                  karenCellPaintable(ex[j], ey[j])) { k0 = 0; break; }
            }
            k1 = d; k2 = ed;
          } else {
            int frontier = 0;
            if (x > 0        && cellKind[y][x - 1] == 0 && !painted[y][x - 1]) frontier = 1;
            if (x < COLS - 1 && cellKind[y][x + 1] == 0 && !painted[y][x + 1]) frontier = 1;
            if (y > 0        && cellKind[y - 1][x] == 0 && !painted[y - 1][x]) frontier = 1;
            if (y < ROWS - 1 && cellKind[y + 1][x] == 0 && !painted[y + 1][x]) frontier = 1;
            if (!frontier) continue;
            k1 = ed; k2 = d;
          }
          if (k0 < bestK0 || (k0 == bestK0 && (k1 < bestK1 || (k1 == bestK1 && (k2 < bestK2 || (k2 == bestK2 && idx < bestIdx)))))) {
            bestK0 = k0; bestK1 = k1; bestK2 = k2; bestIdx = idx; bx = x; by = y;
          }
        }
        if (bx >= 0) {
          kTargetX = bx; kTargetY = by;
          kObjective = pass == 0 ? 2 : 3;
          buildPathFromDist(bx, by, kx, ky);
          int c = costNow() - c0; if (c < 0) c += 228;
          if (c > maxBfsCost) maxBfsCost = c;
          return;
        }
      }
    }
    // 4. expansion post (2026-12-04 ruling): nothing above is
    // available -- with engaged enemies, pass 1 already covered
    // every reachable frontier cell, so this fires in practice
    // when there is no engaged enemy at all. Take the reachable
    // frontier cell nearest to Karen and hold the edge there,
    // instead of falling back to shadowing the player.
    {
      int bestD = 1 << 29, bestIdx = 1 << 29, bx = -1, by = -1;
      int bestE = 1 << 29;
      for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
        int idx = li < 0 ? ky * COLS + kx : paintList[li];
        int x = idx % COLS, y = idx / COLS;
        int d = bfsDist[y][x];
        if (d < 0) continue;
        int frontier = 0;
        if (x > 0        && cellKind[y][x - 1] == 0 && !painted[y][x - 1]) frontier = 1;
        if (x < COLS - 1 && cellKind[y][x + 1] == 0 && !painted[y][x + 1]) frontier = 1;
        if (y > 0        && cellKind[y - 1][x] == 0 && !painted[y - 1][x]) frontier = 1;
        if (y < ROWS - 1 && cellKind[y + 1][x] == 0 && !painted[y + 1][x]) frontier = 1;
        if (!frontier) continue;
        // karen2 tuning: hold the edge that faces the nearest
        // enemy, not the edge nearest to herself -- the post is
        // where wandering enemies meet her range.
        {
          int ed = 99;
          for (int i = 0; i < MAX_ENEMIES; i++) {
            if (!en[i].alive) continue;
            if (en[i].type == 11 && en[i].specMode == 0) continue;
            int edx = fcellX(en[i].p.x) - x; if (edx < 0) edx = -edx;
            int edy = fcellY(en[i].p.y) - y; if (edy < 0) edy = -edy;
            int ecc = edx > edy ? edx : edy;
            if (ecc < ed) ed = ecc;
          }
          if (ed < bestE || (ed == bestE && (d < bestD ||
              (d == bestD && idx < bestIdx)))) {
            bestE = ed; bestD = d; bestIdx = idx; bx = x; by = y;
          }
        }
      }
      if (bx >= 0) {
        kTargetX = bx; kTargetY = by;
        kObjective = 4;
        buildPathFromDist(bx, by, kx, ky);
        int c = costNow() - c0; if (c < 0) c += 228;
        if (c > maxBfsCost) maxBfsCost = c;
        return;
      }
    }
  }
  // 5. anchor: the legacy follow target -- the target choice of
  // karenRepath, mirrored on the distance field computed above.
  kObjective = 5;
  {
    int tx, ty;
    if (px >= 0 && py >= 0 && px < COLS && py < ROWS && bfsDist[py][px] >= 0) {
      tx = px; ty = py;                       // player stands on painted ground
    } else {
      int best = 1 << 29, bestIdx = 1 << 29; tx = kx; ty = ky;
      for (int li = painted[ky][kx] ? 0 : -1; li < paintListN; li++) {
        int idx = li < 0 ? ky * COLS + kx : paintList[li];
        int x = idx % COLS, y = idx / COLS;
        if (bfsDist[y][x] < 0) continue;
        int d = x - px; if (d < 0) d = -d;
        int e = y - py; if (e < 0) e = -e;
        if (d + e < best || (d + e == best && idx < bestIdx)) {
          best = d + e; bestIdx = idx; tx = x; ty = y;
        }
      }
    }
    kTargetX = tx; kTargetY = ty;
    buildPathFromDist(tx, ty, kx, ky);
  }
  int c = costNow() - c0; if (c < 0) c += 228;
  if (c > maxBfsCost) maxBfsCost = c;
}

int karenAtStairs(void);   // fwd (defined with the respawn code)

// ruling 26 (EASY only, after the stairs open): Karen paths to the
// stairs over ANY passable ground -- she paints the floor she walks
// on (see updateKaren), so a painted island can no longer strand her.
// Target: the nearest reachable cell inside the rendezvous radius;
// fallback: the reachable cell closest to the stairs.
static void karenAutoRepath(int kx, int ky) {
  bfsAnyGround = 1;
  bfsPainted(kx, ky, 1);
  bfsAnyGround = 0;
  int r = rendezRadius();
  int bestD = 1 << 29, bx = -1, by = -1;
  // P0/O1: only cells inside the rendezvous square can win this scan,
  // so iterate just that square (still row-major, same comparisons)
  // instead of all 1024 cells.
  for (int y = stairsY - r; y <= stairsY + r; y++)
    for (int x = stairsX - r; x <= stairsX + r; x++) {
      if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
      int d = bfsDist[y][x];
      if (d < 0 || d >= bestD) continue;
      bestD = d; bx = x; by = y;
    }
  if (bx < 0) {   // stairs area sealed off: get as close as possible
    int bestC = 1 << 29;
    bestD = 1 << 29;
    int bestIdx = 1 << 29;
    // P0/O1: iterate the BFS visit record (exactly the dist >= 0
    // cells) with the index as final tie-break -- same winner as the
    // old row-major scan.
    for (int i = 0; i < bfsVisitN; i++) {
      int x = bfsQX[i], y = bfsQY[i];
      int d = bfsDist[y][x];
      int dx = x - stairsX; if (dx < 0) dx = -dx;
      int dy = y - stairsY; if (dy < 0) dy = -dy;
      int c = dx > dy ? dx : dy;
      int idx = y * COLS + x;
      if (c < bestC || (c == bestC && (d < bestD || (d == bestD && idx < bestIdx)))) {
        bestC = c; bestD = d; bestIdx = idx; bx = x; by = y;
      }
    }
  }
  if (bx >= 0) {
    kTargetX = bx; kTargetY = by;
    buildPathFromDist(bx, by, kx, ky);
  } else { kPathLen = 0; kTargetX = kx; kTargetY = ky; }
}

// Default weapon (light bullet): fire one homing shot. This is the
// pre-P1 firing block from updateKaren(), unchanged -- same spawn
// position, same cooldown source, same SFX.
static int lightBulletTryFire(Enemy *target, int bigT) {
  bullet.active = 1; bullet.x = ka.p.x; bullet.y = ka.p.y - 4;
  bullet.target = target; bullet.bigT = bigT; bullet.step = 0;
  ka.cooldown = karenCdNow();
  gd_sfx_seq(SFX_SHOT, 2, 9);
  return 1;
}
static int lightBulletBusy(void) { return bullet.active; }

void updateKaren(void) {
  if (ka.invuln > 0) ka.invuln--;
  if (karenIdeaT > 0) karenIdeaT--;
  if (ka.down > 0) {
    kReturnBoost = 0;   // karenfix: no stale hurry-back after a down
    ka.down--;
    if (ka.down == 0) {
      ka.hp = KAREN_REVIVE_HP;
      // ruling 28: revive safety -- 60 f of invulnerability, and if
      // her cell is dangerous (predicted blast / live blast / an enemy
      // within 1 cell) she revives on the nearest safe painted cell
      // instead (best effort: no safe cell -> she stays).
      if (ka.invuln < 60) ka.invuln = 60;
      updateDanger();
      int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
      int danger = dangerMap[ky][kx] || (blast.active && blast.cells[ky][kx]);
      for (int i = 0; i < MAX_ENEMIES && !danger; i++)
        if (en[i].alive) {
          int dx = fcellX(en[i].p.x) - kx; if (dx < 0) dx = -dx;
          int dy = fcellY(en[i].p.y) - ky; if (dy < 0) dy = -dy;
          if (dx <= 1 && dy <= 1) danger = 1;
        }
      if (danger) {
        bfsPainted(kx, ky, 1);
        int bestD = 1 << 29, bestIdx = 1 << 29, bx = -1, by = -1;
        // P0/O1: painted-list iteration (see karenSelectFlee). The
        // start cell needs no extra slot here: its dist is 0 and this
        // scan only accepts dist > 0. The (dist, index) tie-break
        // keeps the old row-major winner among qualifying cells.
        for (int li = 0; li < paintListN; li++) {
          int idx = paintList[li];
          int x = idx % COLS, y = idx / COLS;
          int d = bfsDist[y][x];
          if (d <= 0 || d > bestD) continue;
          if (d == bestD && idx >= bestIdx) continue;
          if (dangerMap[y][x]) continue;
          int ok = 1;
          for (int i = 0; i < MAX_ENEMIES && ok; i++)
            if (en[i].alive) {
              int dx = fcellX(en[i].p.x) - x; if (dx < 0) dx = -dx;
              int dy = fcellY(en[i].p.y) - y; if (dy < 0) dy = -dy;
              if (dx <= 1 && dy <= 1) ok = 0;
            }
          if (ok) { bestD = d; bestIdx = idx; bx = x; by = y; }
        }
        if (bx >= 0) {
          ka.p.x = centerOf(bx); ka.p.y = centerOf(by);
          kPathLen = 0; kRepathCd = 0;
          dbgLog(55, bx, by);
        }
      }
      dbgLog(19, ka.hp, 0);
      msgKind = 14; msgTimer = 200;   // step 6: revive banner (SPEC 7-2)
      gd_sfx_seq(SFX_KREV, 4, 8);   // phase D: N06 revive SE
      musOnKarenRevive();           // phase D: J4b revive jingle
      karenIdeaT = 90;   // ruling 43: "idea" emote after a revive
    }
    return;   // no movement / no shooting while down
  }
  if (ka.cooldown > 0) ka.cooldown--;
  if (ka.bubble > 0) ka.bubble--;
  if (kRepathCd > 0) kRepathCd--;

  int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);

  // ---- P-02: bomb avoidance (SPEC 4-4). While any bomb is ticking (or a
  // blast is lingering) Karen either flees to her locked safe cell at
  // higher speed, or -- if she is already safe -- holds her ground instead
  // of following into the predicted blast. The flee target is locked per
  // danger signature, so she never oscillates between flee and follow.
  updateDanger();
  int moveSpd = 2, holdPos = 0;
  if (kFleeing) {
    moveSpd = 3;
    if (!anyDanger) { kFleeing = 0; kRepathCd = 0; kReturnBoost = 1; }  // blast over: resume at once (karenfix: and hurry back)
    else if (dangerSig != kFleeSig) karenSelectFlee(kx, ky); // bomb set changed
    else if (kx == kFleeX && ky == kFleeY) holdPos = 1;      // arrived: stay
    else if (kPathIdx >= kPathLen) holdPos = 1;              // route blocked: stay
  }
  if (!kFleeing) {
    if (anyDanger) {
      if (dangerMap[ky][kx]) {
        karenSelectFlee(kx, ky);
        kFleeing = 1; moveSpd = 3;
        if (kPathLen == 0) holdPos = 1;   // best effort is her own cell
      } else {
        // karen2 tuning (2026-12-04 measurement): "safe where she
        // stands" froze her for every ticking bomb on the floor --
        // 41% of all frames in the baseline measurement. She now
        // keeps to her path while her next step stays out of the
        // predicted blast, and still never enters a blast cell;
        // the branch above still sends her fleeing the moment
        // her own cell is in one.
        if (kPathIdx < kPathLen &&
            dangerMap[kPathY[kPathIdx]][kPathX[kPathIdx]])
          holdPos = 1;
      }
    } else if (difficulty == 0 && stairsOpen && stairsX >= 0) {
      // ruling 26: autonomous rendezvous (EASY, after the stairs open)
      kReturnBoost = 0;   // karenfix: rendezvous keeps its own pace
      if (karenAtStairs()) {
        holdPos = 1;   // arrived: wait at the stairs for the player
      } else {
        int needPath = 0;
        if (kRepathCd == 0) needPath = 1;
        if (kPathIdx < kPathLen && bombAt(kPathX[kPathIdx], kPathY[kPathIdx])) needPath = 1;
        if (kPathIdx >= kPathLen && !(kx == kTargetX && ky == kTargetY)) needPath = 1;
        if (needPath) { karenAutoRepath(kx, ky); kRepathCd = 12; }
      }
    } else {
      // repath when: cooldown elapsed, path exhausted but target not
      // reached, or the next path cell got blocked by a bomb
      int needPath = 0;
      if (kRepathCd == 0) needPath = 1;
      if (kPathIdx < kPathLen && bombAt(kPathX[kPathIdx], kPathY[kPathIdx])) needPath = 1;
      if (kPathIdx >= kPathLen && !(kx == kTargetX && ky == kTargetY)) needPath = 1;
      if (needPath) {
        if (karenAutonomy) karenSelfRepath(kx, ky); else karenRepath();
        kRepathCd = 12;
      }
      // karenfix: the hurry-back ends once she is back on her follow target
      if (kReturnBoost && kPathIdx >= kPathLen && kx == kTargetX && ky == kTargetY)
        kReturnBoost = 0;
    }
  }

  // Shooting target selection. This scan used to run after the
  // movement block; its inputs (Karen's cell, the enemies, the big
  // bodies) do not change across the movement, so the result is the
  // same -- it runs here because the autonomy hold below needs it
  // before she moves. The firing itself still happens after the
  // movement, exactly as before.
  // shooting: only while standing on painted floor
  int onPaint = (kx >= 0 && ky >= 0 && kx < COLS && ky < ROWS) ? painted[ky][kx] : 0;
  Enemy *best = 0; int bestD = 99;
  for (int i = 0; i < MAX_ENEMIES; i++) {
    if (!en[i].alive) continue;
    // phase E P8: a disguised prism mimic reads as an item, not an
    // enemy -- Karen (and the Pico gun, which shares this scan)
    // never wastes a shot on the lure.
    if (en[i].type == 11 && en[i].specMode == 0) continue;
    // intro front-load (2026-12-03 ruling): the staged frontier
    // enemy is held until the player's first blast grows the
    // paint (enemy.c), so her first shot lands in the designed
    // order -- after the territory starts jumping, never before
    // the first bomb. The hold names this one enemy only; every
    // other target is scanned exactly as before.
    if (introAnchorHolding(&en[i])) continue;
    int ex = fcellX(en[i].p.x), ey = fcellY(en[i].p.y);
    int ddx = ex - kx; if (ddx < 0) ddx = -ddx;
    int ddy = ey - ky; if (ddy < 0) ddy = -ddy;
    int d = ddx > ddy ? ddx : ddy;
    if (d <= karenRangeNow() && d < bestD) { bestD = d; best = &en[i]; }
  }
  // phase C5: the boss is a bullet target too -- during its big-move
  // telegraph it takes priority (the crush is the whole point).
  // Steps 4/5: the mid-boss (same telegraph priority) and the rival
  // (lowest priority: only when nothing else is in range).
  int toBig = 0;
  if (bossActive && !bossDefeated) {
    int bx = fcellX(bossP.x), by = fcellY(bossP.y);
    int ddx = bx - kx; if (ddx < 0) ddx = -ddx;
    int ddy = by - ky; if (ddy < 0) ddy = -ddy;
    int d = ddx > ddy ? ddx : ddy;
    if (d <= karenRangeNow() && (bossState == 1 || !best)) toBig = 1;
  }
  if (!toBig && mbActive) {
    int bx = fcellX(mbP.x), by = fcellY(mbP.y);
    int ddx = bx - kx; if (ddx < 0) ddx = -ddx;
    int ddy = by - ky; if (ddy < 0) ddy = -ddy;
    int d = ddx > ddy ? ddx : ddy;
    if (d <= karenRangeNow() && (mbState == 1 || !best)) toBig = 2;
  }
  if (!toBig && !best && rvActive) {
    int bx = fcellX(rvP.x), by = fcellY(rvP.y);
    int ddx = bx - kx; if (ddx < 0) ddx = -ddx;
    int ddy = by - ky; if (ddy < 0) ddy = -ddy;
    int d = ddx > ddy ? ddx : ddy;
    if (d <= karenRangeNow()) toBig = 3;
  }
  // autonomy (2026-12-03 ruling): with a target in range from the
  // cell she stands on, Karen stops and shoots instead of walking
  // past it -- she holds the firing position she chose. Fleeing and
  // the EASY rendezvous keep their own movement rules.
  if (karenAutonomy && !kFleeing && !(difficulty == 0 && stairsOpen) &&
      !kRendezObjective && onPaint && (best || toBig))
    holdPos = 1;

  // karenfix: right after a flee, she returns at flee speed until she
  // reaches the player instead of ambling back at follow speed
  if (kReturnBoost && !kFleeing && !holdPos) moveSpd = 3;
  // karen2 tuning: long approaches at the same hurry pace -- a
  // firing / frontier objective at least 5 path cells out, or an
  // anchor chase while the player is at least 7 cells away (the
  // baseline measurement had her arrive after the target enemy
  // had already died to the player's bombs). Short hops keep
  // the calm pace, and the rendezvous keeps its own rule.
  if (!kFleeing && !holdPos && kPathIdx < kPathLen) {
    if ((kObjective == 2 || kObjective == 3) && kPathLen - kPathIdx >= 5)
      moveSpd = 3;
    else if (kObjective == 5) {
      int pdx = fcellX(pl.p.x) - kx; if (pdx < 0) pdx = -pdx;
      int pdy = fcellY(pl.p.y) - ky; if (pdy < 0) pdy = -pdy;
      if ((pdx > pdy ? pdx : pdy) >= 7) moveSpd = 3;
    }
  }

  // follow the path, cell centre to cell centre (2 px/frame, 3 when fleeing)
  if (!holdPos && kPathIdx < kPathLen) {
    int tx = centerOf(kPathX[kPathIdx]), ty = centerOf(kPathY[kPathIdx]);
    int dx = tx - ka.p.x, dy = ty - ka.p.y;
    if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) {
      ka.p.x = tx; ka.p.y = ty; kPathIdx++;
    } else {
      if (dx > 0) { ka.p.x += moveSpd; ka.face = 3; }
      else if (dx < 0) { ka.p.x -= moveSpd; ka.face = 2; }
      if (dy > 0) { ka.p.y += moveSpd; ka.face = 0; }
      else if (dy < 0) { ka.p.y -= moveSpd; ka.face = 1; }
      // overshoot guard for the step
      if ((dx > 0 && ka.p.x > tx) || (dx < 0 && ka.p.x < tx)) ka.p.x = tx;
      if ((dy > 0 && ka.p.y > ty) || (dy < 0 && ka.p.y < ty)) ka.p.y = ty;
    }
  } else {
    // at target: face the player
    if (pl.p.x > ka.p.x + 2) ka.face = 3;
    else if (pl.p.x < ka.p.x - 2) ka.face = 2;
    else if (pl.p.y > ka.p.y + 2) ka.face = 0;
    else if (pl.p.y < ka.p.y - 2) ka.face = 1;
  }

  // ruling 26: in EASY after the stairs open, Karen paints the floor
  // cell she stands on (her own colour spreads as she walks)
  if (difficulty == 0 && stairsOpen) {
    int pcx = fcellX(ka.p.x), pcy = fcellY(ka.p.y);
    if (pcx >= 0 && pcy >= 0 && pcx < COLS && pcy < ROWS &&
        cellKind[pcy][pcx] == 0 && !painted[pcy][pcx]) {
      paintCell(pcx, pcy); queueCellDirty(pcx, pcy);
    }
  }

  // firing (the target selection scan ran before the movement --
  // see above; with the default weapon this fires the light bullet)
  if (best || toBig) {
    if (onPaint) {
      // P1 / DI: firing is delegated to the installed weapon
      // (WeaponOps); target selection above stays Karen's own.
      if (ka.cooldown == 0 && !karenWeapon->busy())
        karenWeapon->tryFire(best, toBig);
    } else {
      ka.bubble = 25;   // "..." -- she cannot shoot from unpainted floor
      if (!hintShown) { hintShown = 1; msgKind = 2; msgTimer = 200; }
    }
  }
}

// home the bullet toward (tx, ty); returns 1 on arrival (hit)
static int homeBullet(int tx, int ty, int rad) {
  int dx = tx - bullet.x, dy = ty - bullet.y;
  int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
  if (adx <= rad && ady <= rad) return 1;
  if (dx > 0) bullet.x += 3; else if (dx < 0) bullet.x -= 3;
  if (dy > 0) bullet.y += 3; else if (dy < 0) bullet.y -= 3;
  if (++bullet.step > 40) bullet.active = 0;
  return 0;
}

// Karen's light bullet vs a normal enemy (2026-12-03 ruling:
// revert to ruling 37, superseding the 2026-12-01 no-damage
// ruling): a hit deals 1 damage on the x4 internal scale (normal
// enemy HP 4, a blast is 4 = one-shot), so four bullet hits kill.
// The damage goes through enemyApplyDamage -- the same death
// funnel as a blast kill -- and lands even inside the stun guard
// below: only the STUN is guarded, never the damage, so a fight
// always ends within four hits. The stun itself is unchanged: it
// shrinks on consecutive hits against the same enemy
// (90 -> 45 -> 22 f; 2026-12-02 retune, was 45 -> 22 -> 11) and
// the 3rd hit arms a 180 f guard. The rock walker (type 7) never
// flinches but still takes the damage. runStunCount (the
// stun medal) counts only stuns actually applied; a killing hit
// applies no stun and is not counted.
static void bulletHitEnemy(Enemy *e) {
  static const int DUR[3] = { 90, 45, 22 };
  e->bulletHits++;
  enemyApplyDamage(e, 1);
  if (!e->alive) return;               // killed by this hit
  if (e->type == 7) return;            // rock walker never flinches
  if (e->bulletGuard > 0) return;      // guard window: no re-stun
  if (e->stun < DUR[e->stunChain]) e->stun = DUR[e->stunChain];
  runStunCount++;
  if (++e->stunChain >= 3) { e->stunChain = 0; e->bulletGuard = 180; }
}

// P6 / DI: the shared hit resolution for any weapon Karen carries.
// Pico's gun (weapon_gun.c) calls this so a gun hit is a light-
// bullet hit in every rule (1 damage per hit since the 2026-12-03
// ruling, shrinking stun chain, stun-medal counting); only the
// projectile differs.
void karenWeaponHitEnemy(Enemy *e) { bulletHitEnemy(e); }

// Autonomy (2026-12-03 ruling): a light-bullet hit also paints the
// floor cell the shot landed on -- the enemy's current cell -- but
// only when that cell is plain floor touching Karen's territory, so
// her paint always grows connected from the edge and never starts
// an island. Light bullet only: Pico's gun resolves its hits
// through karenWeaponHitEnemy() and never comes through here, so
// the gun's spec is unchanged. Big bodies are not painted either
// (fixed arenas; DESIGN.md section 5). The natural cap is the
// weapon's own: one shot per cooldown, at most one cell per hit.
static void karenPaintBulletCell(Enemy *e) {
  int cx = fcellX(e->p.x), cy = fcellY(e->p.y);
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return;
  if (!karenCellPaintable(cx, cy)) return;   // shared condition
                                             // (see karenSelfRepath)
  paintCell(cx, cy);
  queueCellDirty(cx, cy);
}

// Default weapon (light bullet): projectile update -- the pre-P1
// updateBullet() body, unchanged.
static void lightBulletUpdate(void) {
  if (!bullet.active) return;
  if (bullet.bigT) {   // big bodies: home to the visible centre
                       // (anchor alignment, Gemini point 7)
    if (bullet.bigT == 1) {
      if (!bossActive) { bullet.active = 0; return; }
      if (homeBullet(bossP.x, bossP.y - 8, 6)) { bossBulletHit(); bullet.active = 0; }
    } else if (bullet.bigT == 2) {
      if (!mbActive) { bullet.active = 0; return; }
      if (homeBullet(mbP.x, mbP.y - 8, 6)) { mbBulletHit(); bullet.active = 0; }
    } else {
      if (!rvActive) { bullet.active = 0; return; }
      if (homeBullet(rvP.x, rvP.y - 8, 5)) { rvBulletHit(); bullet.active = 0; }
    }
    return;
  }
  Enemy *e = bullet.target;
  if (!e->alive) { bullet.active = 0; return; }
  int dx = e->p.x - bullet.x, dy = e->p.y - bullet.y;
  int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
  if (adx <= 4 && ady <= 4) {
    bulletHitEnemy(e);
    if (karenAutonomy) karenPaintBulletCell(e);
    bullet.active = 0; return;
  }
  if (dx > 0) bullet.x += 3; else if (dx < 0) bullet.x -= 3;
  if (dy > 0) bullet.y += 3; else if (dy < 0) bullet.y -= 3;
  if (++bullet.step > 40) bullet.active = 0;
}

// Public entry (called by the main loop): dispatch through the
// installed weapon. With the default table this runs exactly the
// pre-P1 updateBullet() body (lightBulletUpdate above).
void updateBullet(void) { karenWeapon->update(); }

// Karen close enough to the stairs to climb together? The rendezvous
// radius is 1 (adjacent, SPEC 4-5) or 2 with the "kizuna" blessing.
int karenAtStairs(void) {
  if (ka.down > 0 || stairsX < 0) return 0;
  int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
  int dx = kx - stairsX; if (dx < 0) dx = -dx;
  int dy = ky - stairsY; if (dy < 0) dy = -dy;
  int r = rendezRadius();
  return dx <= r && dy <= r;
}

// Can Karen reach a stairs-adjacent cell over painted ground at all?
// (Distinguishes "she is on her way" from "no painted path connects her".)
int karenCanReachStairs(void) {
  if (ka.down > 0) return 1;   // she will revive; treat as "on her way"
  if (difficulty == 0 && stairsOpen) return 1;   // ruling 26: she comes
  if (stairsX < 0) return 0;
  int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
  bfsPainted(kx, ky, 0);
  int r = rendezRadius();
  for (int y = stairsY - r; y <= stairsY + r; y++)
    for (int x = stairsX - r; x <= stairsX + r; x++)
      if (x >= 0 && y >= 0 && x < COLS && y < ROWS && bfsDist[y][x] >= 0) return 1;
  return 0;
}
