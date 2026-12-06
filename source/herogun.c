// herogun.c -- the hero's standard-issue gun. See herogun.h.
#include "common.h"
#include "herogun.h"
#include "field.h"
#include "enemy.h"
#include "boss.h"
#include "game.h"   // dbgLog

// Provisional values (2026-12-04): range 4 cells, cooldown 24 f
// (about 2.5 shots a second while B is held), damage 2 on the x4
// scale. The shot is fast (4 px/f) so its whole flight (16 f)
// always ends before the cooldown does -- one shot at a time.
#define HG_CD 24
#define HG_RANGE_CELLS 4
#define HG_DMG 2
#define HG_SPEED 4

int heroGunEnabled = 1;
int hgActive = 0, hgX = 0, hgY = 0;

static int hgCd = 0;
static int hgDir = 0;          // pl.face encoding: 0 dn, 1 up, 2 lt, 3 rt
static int hgLeft = 0;         // pixels of range left
static int hgCellX = -1, hgCellY = -1;

static const int HG_DX[4] = { 0, 0, -1, 1 };
static const int HG_DY[4] = { 1, -1, 0, 0 };

void heroGunSetEnabled(int on) { heroGunEnabled = on; }

void heroGunFloorReset(void) { hgCd = 0; hgActive = 0; }

void heroGunInput(u16 held) {
  if (hgCd > 0) hgCd--;
  if (!heroGunEnabled) return;
  if (!(held & KEY_B) || hgCd > 0 || hgActive) return;
  hgDir = pl.face;
  // 2026-12-04 gunfix: snap the shot onto the player's logical lane.
  // The old spawn (pl.p.x, pl.p.y - 4) sampled the bullet's row from
  // a pixel 4 above the player's centre, so whenever the player
  // stood in the top 4 px of a cell (y offset 0..3) a horizontal
  // shot flew along the row ABOVE the player -- dead on the first
  // lattice block, or painting the wrong row -- and a north shot
  // started inside the cell above, skipping the adjacent cell.
  // The cross-axis coordinate is now the lane centre of the
  // player's own cell, so the bullet always travels (and paints)
  // the row / column the player is actually in, and the visible
  // bullet flies exactly along the painted line.
  if (hgDir == 2 || hgDir == 3) {          // horizontal: row lane
    hgX = pl.p.x; hgY = centerOf(fcellY(pl.p.y));
  } else {                                 // vertical: column lane
    hgX = centerOf(fcellX(pl.p.x)); hgY = pl.p.y;
  }
  hgLeft = HG_RANGE_CELLS * TILE;
  hgCellX = fcellX(hgX); hgCellY = fcellY(hgY);
  hgActive = 1; hgCd = HG_CD;
  gd_sfx_seq(SFX_SHOT, 2, 9);
  dbgLog(190, hgDir, hgCellX);
}

// a boss-class body hit test, on the visible-centre anchor the
// contact-damage rule uses (boss.c)
static int hgBodyHit(int bx, int by) {
  int dx = hgX - bx; if (dx < 0) dx = -dx;
  int dy = hgY - (by - 8); if (dy < 0) dy = -dy;
  return dx < 12 && dy < 12;
}

void heroGunUpdate(void) {
  if (!hgActive) return;
  hgX += HG_DX[hgDir] * HG_SPEED;
  hgY += HG_DY[hgDir] * HG_SPEED;
  hgLeft -= HG_SPEED;
  int cx = fcellX(hgX), cy = fcellY(hgY);
  if (cx != hgCellX || cy != hgCellY) {
    hgCellX = cx; hgCellY = cy;
    // walls / hard / soft blocks stop the shot (nothing breaks).
    // Water does not: like a blast, the shot crosses it -- it
    // just cannot paint it (paintCell refuses kind 5 itself).
    if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS ||
        cellKind[cy][cx] == 1 || cellKind[cy][cx] == 2 ||
        cellKind[cy][cx] == 3) {
      hgActive = 0;
      dbgLog(191, cx, cy);
      return;
    }
    // plain floor only. The queueCellDirty is NOT optional: the
    // renderer only redraws queued cells, so painting without it
    // changed painted[][] (and the territory rate) but never the
    // tile on screen -- the 2026-12-04 play-test report "the gun
    // cannot paint the floor". Every other paint path pairs the
    // two calls (blast in bomb.c, Karen's bullet in karen.c).
    if (cellKind[cy][cx] == 0) { paintCell(cx, cy); queueCellDirty(cx, cy); }
  }
  // the first normal enemy whose centre cell the shot touches
  for (int i = 0; i < MAX_ENEMIES; i++) {
    Enemy *e = &en[i];
    if (e->alive && fcellX(e->p.x) == cx && fcellY(e->p.y) == cy) {
      enemyApplyDamage(e, HG_DMG);   // damage funnel, no flinch
      dbgLog(192, i, e->hp);
      hgActive = 0;
      return;
    }
  }
  // boss-class bodies: a bullet hit (crush / delay / stun), never
  // HP damage -- the same rule as Karen's light bullet
  if (mbActive && hgBodyHit(mbP.x, mbP.y)) { mbBulletHit(); hgActive = 0; return; }
  if (bossActive && !bossDefeated && hgBodyHit(bossP.x, bossP.y)) {
    bossBulletHit(); hgActive = 0; return;
  }
  if (rvActive && hgBodyHit(rvP.x, rvP.y)) { rvBulletHit(); hgActive = 0; return; }
  if (hgLeft <= 0) hgActive = 0;
}
