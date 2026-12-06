// weapon_gun.c -- Pico's gun for Karen (phase E P6 / E3).
// See weapon_gun.h for the ruling trail and the DI seams.
// Everything the gun is -- Pico's event state, the choice, the
// bullets -- lives in this file; karen.c only ever sees the
// WeaponOps table installed through setKarenWeapon().
#include "weapon_gun.h"
#include "karen.h"   // setKarenWeapon / karenWeaponHitEnemy
#include "field.h"   // cellKind / cellSolid / trapLayer / convDir
#include "boss.h"    // bossBulletHit / mbBulletHit / rvBulletHit
#include "game.h"    // dbgLog / spawnSparkle

// Provisional ballistics (balance pass pending, like the P3 timer
// and the P5 specials): the light bullet HOMES at 3 px/f, so the
// gun trades homing for a faster straight shot (4 px/f per axis).
#define GUN_SPEED 4        // px/frame along each axis (sign vector)
#define GUN_STEPS 26       // max flight frames (~104 px, ~6.5 cells)
#define GUN_SLOTS 4        // bullet pool (pierce uses 1, rapid 3)
#define PIERCE_MAX 1       // shots in flight, piercing mode
#define RAPID_MAX 3        // shots in flight, rapid mode

typedef struct {
  int active; int x, y;    // pixel centre, field coords
  int vx, vy;              // per-axis velocity (sign * GUN_SPEED)
  int steps;               // frames flown
  u8 hitMask;              // pierce: enemies already hit by THIS shot
  int bigT;                // target class at fire time (0 enemy,
                           // 1 boss, 2 mid-boss, 3 rival)
} GBullet;

// EWRAM per the standing rule (P5): no new IWRAM pressure.
static GBullet gB[GUN_SLOTS] __attribute__((section(".sbss"), aligned(4)));

static int pState = 0;     // 0 = not placed, 1 = waiting on 4F,
                           // 2 = acquired
static int pMode = PICO_MODE_NONE;
static int pCellX = -1, pCellY = -1;
static int pPending = 0;   // player reached Pico: open the choice
static int pSparkT = 0;
int picoCursor = 0;

// ---------------------------------------------------------------

static void gunClearBullets(void) {
  for (int i = 0; i < GUN_SLOTS; i++) gB[i].active = 0;
}

void picoResetRun(void) {
  pState = 0; pMode = PICO_MODE_NONE;
  pCellX = -1; pCellY = -1;
  pPending = 0; pSparkT = 0; picoCursor = 0;
  gunClearBullets();
  setKarenWeapon(0);       // back to the light bullet
}

void picoFloorStart(int idx) {
  gunClearBullets();       // no shot crosses a floor boundary
  pPending = 0;
  if (pState == 2) return;             // acquired: gun stays installed
  pState = 0; pCellX = -1; pCellY = -1;
  if (idx != 3) return;                // Pico waits on 4F only
  // Reach-based placement (F9), mirroring Louie's rescue scan: the
  // passable cell farthest from the spawn (Manhattan, row-major
  // first wins) -- never on a trap / conveyor / stairs / enemy
  // start cell. Deterministic scan, no RNG stream is touched, so
  // pre-P6 event sequences stay untouched until the player
  // actually steps onto the cell.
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
    pCellX = bx; pCellY = by;
    pState = 1; pSparkT = 0;
    dbgLog(128, bx, by);
  }
}

void updatePico(void) {
  if (pState != 1) return;
  if (++pSparkT >= 45) {   // recurring sparkle marks the spot
    pSparkT = 0;
    spawnSparkle(pCellX, pCellY);
  }
  if (fcellX(pl.p.x) == pCellX && fcellY(pl.p.y) == pCellY)
    pPending = 1;
}

int picoChoicePending(void) { return pPending; }

void picoBeginChoice(void) { picoCursor = 0; }

static int gunPierceTryFire(Enemy *target, int bigT);
static int gunRapidTryFire(Enemy *target, int bigT);
static void gunUpdate(void);
static int pierceBusy(void);
static int rapidBusy(void);
static const WeaponOps pierceOps = {
  gunPierceTryFire, gunUpdate, pierceBusy
};
static const WeaponOps rapidOps = {
  gunRapidTryFire, gunUpdate, rapidBusy
};

void picoApplyChoice(void) {
  pMode = picoCursor + 1;              // 0 pierce / 1 rapid
  pState = 2;
  pPending = 0;
  bullet.active = 0;   // a light bullet in flight is discarded
  gunClearBullets();
  setKarenWeapon(pMode == PICO_MODE_PIERCE ? &pierceOps : &rapidOps);
  spawnSparkle(fcellX(ka.p.x), fcellY(ka.p.y));
  dbgLog(129, pMode, 0);
}

int picoMode(void) { return pMode; }
int picoWaiting(void) { return pState == 1; }
int picoCellX(void) { return pCellX; }
int picoCellY(void) { return pCellY; }

int gunBulletAt(int i, int *x, int *y) {
  if (i < 0 || i >= GUN_SLOTS || !gB[i].active) return 0;
  *x = gB[i].x; *y = gB[i].y;
  return 1;
}

void picoTestSetMode(int mode) {
  gunClearBullets();
  bullet.active = 0;
  pMode = mode;
  if (mode == PICO_MODE_PIERCE) setKarenWeapon(&pierceOps);
  else if (mode == PICO_MODE_RAPID) setKarenWeapon(&rapidOps);
  else { pMode = PICO_MODE_NONE; setKarenWeapon(0); }
}

// ---------------------------------------------------------------

static int gunActiveCount(void) {
  int n = 0;
  for (int i = 0; i < GUN_SLOTS; i++) if (gB[i].active) n++;
  return n;
}
static int pierceBusy(void) { return gunActiveCount() >= PIERCE_MAX; }
static int rapidBusy(void) { return gunActiveCount() >= RAPID_MAX; }

// One firing routine for both modes; they differ only in the
// cooldown Karen takes (rapid = a third of the gun's base
// cooldown gunCdNow(), floored) and in how update() treats a hit.
// The gun's cooldown basis is its own (P6 spec): the light
// bullet's 2026-12-02 retune does not apply here.
static int gunTryFire(Enemy *target, int bigT, int rapid) {
  int tx, ty;
  if (target) { tx = target->p.x; ty = target->p.y; }
  else if (bigT == 1) { tx = bossP.x; ty = bossP.y - 8; }
  else if (bigT == 2) { tx = mbP.x; ty = mbP.y - 8; }
  else if (bigT == 3) { tx = rvP.x; ty = rvP.y - 8; }
  else return 0;
  int slot = -1;
  for (int i = 0; i < GUN_SLOTS; i++)
    if (!gB[i].active) { slot = i; break; }
  if (slot < 0) return 0;
  GBullet *b = &gB[slot];
  b->active = 1;
  b->x = ka.p.x; b->y = ka.p.y - 4;   // same muzzle as the light bullet
  // The direction is computed centre-to-centre, NOT from the
  // muzzle: the muzzle sits 4 px above her centre, and a straight
  // (non-homing) shot aimed from there drifts a full cell off the
  // target's row within a few frames and passes underneath it.
  int dx = tx - ka.p.x, dy = ty - ka.p.y;
  b->vx = (dx > 0 ? GUN_SPEED : dx < 0 ? -GUN_SPEED : 0);
  b->vy = (dy > 0 ? GUN_SPEED : dy < 0 ? -GUN_SPEED : 0);
  if (b->vx == 0 && b->vy == 0) {     // target on the muzzle: use her facing
    static const int FDX[4] = { 0, 0, -1, 1 };
    static const int FDY[4] = { 1, -1, 0, 0 };
    b->vx = FDX[ka.face & 3] * GUN_SPEED;
    b->vy = FDY[ka.face & 3] * GUN_SPEED;
  }
  b->steps = 0; b->hitMask = 0; b->bigT = bigT;
  dbgLog(135, rapid ? PICO_MODE_RAPID : PICO_MODE_PIERCE, bigT);
  int cd = gunCdNow();
  if (rapid) { cd /= 3; if (cd < 8) cd = 8; }
  ka.cooldown = cd;
  gd_sfx_seq(SFX_SHOT, 2, 12);        // provisional: a sharper report
  return 1;
}
static int gunPierceTryFire(Enemy *target, int bigT) {
  return gunTryFire(target, bigT, 0);
}
static int gunRapidTryFire(Enemy *target, int bigT) {
  return gunTryFire(target, bigT, 1);
}

// Hit resolution is EXACTLY the light bullet's (see weapon_gun.h):
// normal enemies flash + flinch (never HP damage), big bodies take
// their crush-gauge hit. A piercing shot logs each enemy once and
// flies on; a rapid shot dies on its first hit of anything. Big
// bodies stop either kind of shot.
static void gunUpdate(void) {
  for (int s = 0; s < GUN_SLOTS; s++) {
    GBullet *b = &gB[s];
    if (!b->active) continue;
    b->x += b->vx; b->y += b->vy; b->steps++;
    int cx = fcellX(b->x), cy = fcellY(b->y);
    if (cellSolid(cx, cy)) { b->active = 0; continue; }   // wall / block / water
    int pierce = (pMode == PICO_MODE_PIERCE);
    int dead = 0;
    for (int i = 0; i < MAX_ENEMIES && !dead; i++) {
      if (!en[i].alive) continue;
      if (pierce && (b->hitMask & (1 << i))) continue;
      int dx = en[i].p.x - b->x; if (dx < 0) dx = -dx;
      int dy = en[i].p.y - b->y; if (dy < 0) dy = -dy;
      if (dx <= 6 && dy <= 6) {
        karenWeaponHitEnemy(&en[i]);
        dbgLog(131, i, pMode);
        if (pierce) b->hitMask |= (u8)(1 << i);
        else dead = 1;
      }
    }
    if (!dead && b->bigT == 1 && bossActive && !bossDefeated) {
      int dx = bossP.x - b->x; if (dx < 0) dx = -dx;
      int dy = (bossP.y - 8) - b->y; if (dy < 0) dy = -dy;
      if (dx <= 8 && dy <= 8) { bossBulletHit(); dbgLog(131, 11, pMode); dead = 1; }
    } else if (!dead && b->bigT == 2 && mbActive) {
      int dx = mbP.x - b->x; if (dx < 0) dx = -dx;
      int dy = (mbP.y - 8) - b->y; if (dy < 0) dy = -dy;
      if (dx <= 8 && dy <= 8) { mbBulletHit(); dbgLog(131, 12, pMode); dead = 1; }
    } else if (!dead && b->bigT == 3 && rvActive) {
      int dx = rvP.x - b->x; if (dx < 0) dx = -dx;
      int dy = (rvP.y - 8) - b->y; if (dy < 0) dy = -dy;
      if (dx <= 7 && dy <= 7) { rvBulletHit(); dbgLog(131, 13, pMode); dead = 1; }
    }
    if (dead || b->steps >= GUN_STEPS) b->active = 0;
  }
}
