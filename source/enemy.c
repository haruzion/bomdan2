// enemy.c -- normal enemies and the respawn director.
#include "common.h"
#include "enemy.h"
#include "field.h"
#include "bomb.h"
#include "game.h"
#include "karen.h"
#include "route.h"
#include "hitstop.h"   // 2026-12-03 ruling: kill freeze (hitstop.c)

Enemy en[MAX_ENEMIES];

int respawnTimer = RESPAWN_F;
int pendingSpawnX = -1, pendingSpawnY = -1;

// phase C1: enemy type by floor band (SPEC 5-2). Floors 1-2: basic
// only. Floors 3-5: flanker / paint-keeper join. Floors 6-7: kicker /
// no-skid join. Floor 8: boss summons are basic (see C5).
static int enemyTypeBase(int floor, int slot) {
  // ruling 43: types 5 (slime) / 6 (bat) / 7 (rock walker) join the
  // bands -- slime from 2F, bat from 4F, rock walker from 6F
  static const u8 patF2[4] = { 0, 5, 1, 0 };
  static const u8 patMid[4] = { 0, 1, 2, 5 };
  static const u8 patF4[4] = { 0, 1, 2, 6 };
  static const u8 patF5[4] = { 0, 3, 6, 2 };
  static const u8 patLate[5] = { 0, 3, 4, 7, 6 };
  if (floor <= 0) return 0;
  if (floor == 1) return patF2[(slot + floor) % 4];
  if (floor == 2) return patMid[(slot + floor) % 4];
  if (floor == 3) return patF4[(slot + floor) % 4];
  if (floor == 4) return patF5[(slot + floor) % 4];
  if (floor <= 6) return patLate[(slot + floor) % 5];
  return 0;

}
// P1 / DI (RouteMods): the public entry composes the floor-band base
// type with the route override (route.h). routeEnemyTier() returns
// -1 while no route modifies types, so this is exactly the base
// table; on the danger route (P4/P8) it will substitute the
// route-only species per slot.
int enemyTypeForSlot(int floor, int slot) {
  int ov = routeEnemyTier(floor, slot);
  return ov >= 0 ? ov : enemyTypeBase(floor, slot);
}
int enemyTypeForRespawn(int floor) {
  if (floor <= 0) return 0;
  if (floor == 1) { int r = gd_rnd() % 5; return r == 3 ? 5 : r == 4 ? 1 : 0; }
  if (floor == 2) { int r = gd_rnd() % 5; return r == 2 ? 1 : r == 3 ? 2 : r == 4 ? 5 : 0; }
  if (floor == 3) { int r = gd_rnd() % 5; return r == 2 ? 1 : r == 3 ? 2 : r == 4 ? 6 : 0; }
  if (floor == 4) { int r = gd_rnd() % 5; return r == 2 ? 3 : r == 3 ? 6 : r == 4 ? 2 : 0; }
  if (floor <= 6) { int r = gd_rnd() % 6; return r == 2 ? 3 : r == 3 ? 4 : r == 4 ? 7 : r == 5 ? 6 : 0; }
  return 0;
}

// Damage + death only, no flinch: the single funnel every enemy
// death passes through (hit flash, hit sfx, death sfx, kill
// hitstop). Callers layer their own flinch rules on top.
void enemyApplyDamage(Enemy *e, int dmg) {
  if (!e->alive) return;
  e->hp -= dmg; e->flash = 8;
  gd_sfx_seq(SFX_EHIT, 2, 6);   // phase D: N02 enemy hit SE
  if (e->hp <= 0) {
    e->alive = 0; gd_sfx_noise(12, 3, 0, 10);
    // 2026-12-03 ruling (design review point 3): a kill is the
    // moment the game stops for a breath. Every enemy death
    // funnels through here, so this one request covers blasts,
    // chains and neutral (bumper) explosions alike.
    // 2026-12-04: routed through the chain-aware entry point so
    // simultaneous kills freeze a breath longer (hitstop.h).
    hitstopRequestKill();
  }
}

void hurtEnemy(Enemy *e, int dmg) {
  if (!e->alive) return;
  enemyApplyDamage(e, dmg);
  if (e->alive && e->type != 7) e->stun = 45;   // rock walker never flinches
}

// 2026-12-02 (user ruling, DECISIONS.md "keep enemies out of the
// corridors"): normal enemies must not wander into corridor cells;
// they stay inside the rooms. The whole restriction sits behind
// this one switch (off = the pre-ruling behaviour, enemies roam
// every floor cell). Fixed / fallback floors have no room map, so
// cellIsCorridor() answers 0 everywhere there and the restriction
// is inactive by construction (boss / mid-boss / rival movement
// never comes through here in the first place).
int enemyRoomOnly = 1;
void enemyRoomOnlySet(int on) { enemyRoomOnly = on ? 1 : 0; }

// ---- intro front-load (2026-12-03 ruling, design review point 1)
// Floor 1's opening is staged in three parts. (1) Placement: the
// generator's V9 fix-up already puts enemy 0 on the ring 1..2
// cells outside the initial paint (gen_floor.c, untouched).
// (2) This anchor keeps it pacing the frontier band (Chebyshev
// 3..5 around the spawn -- the ring sits at 3..4) until Karen's
// first bullet lands on it: without it, the placement alone
// guarantees nothing, because the enemy random-walks away into
// its room and the designed sequence may never meet it.
// (3) The first-shot hold: the ring's inner cells sit INSIDE
// Karen's range from the spawn cell she starts on (cooldown 0),
// so unheld she would fire before the player's first bomb and
// the moment would be spent before it began. While the anchor
// is armed AND the painted count has not grown past the count
// captured at arm time, introAnchorHolding() makes her target
// scan skip this enemy; the player's first blast lifts the hold
// as it paints, so the sequence runs in the designed order --
// territory jumps first, then her first shot stops the enemy.
// The anchor releases on the first bullet hit (its purpose
// served), when the stairs open, or after a 60 s failsafe,
// whichever comes first; from then on the enemy is an ordinary
// type 0. The whole feature follows the one switch:
// introFrontSet(0) suppresses the arming handoff in
// prepareFloor, so nothing here ever engages.
int introFrontEnabled = 1;
void introFrontSet(int on) { introFrontEnabled = on ? 1 : 0; }

#define INTRO_SPEC_ANCHOR 1   // specMode value on a type-0 enemy:
                              // frontier anchor armed (the spec
                              // fields are unused for type 0)
#define INTRO_BAND_MIN 3
#define INTRO_BAND_MAX 5
#define INTRO_ANCHOR_MAX_F 3600

static int introHoldPaint = -1;   // paintedNow captured at arm
                                  // time; the hold lasts while
                                  // paintedNow <= this

void introAnchorArm(Enemy *e) {
  if (!introFrontEnabled) return;
  e->specMode = INTRO_SPEC_ANCHOR;
  e->specT = 0;
  introHoldPaint = paintedNow;
}

int introAnchorHolding(Enemy *e) {
  return e->type == 0 && e->specMode == INTRO_SPEC_ANCHOR &&
         introHoldPaint >= 0 && paintedNow <= introHoldPaint;
}

// Per-type direction choice over a candidate direction set.
// Basic / kicker / no-skid keep the legacy behaviour (random,
// keep-direction bias). Flanker heads for unpainted floor
// (weakened on EASY). Paint-keeper only enters painted floor when
// no unpainted exit exists in the set (surrounded fallback, so it
// can never be trapped forever).
static int pickFromSet(Enemy *e, const int *opts, int n, int cx, int cy) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  if (e->type == 11) {
    // phase E P8: the revealed prism mimic homes in on the player:
    // of the exits on offer, take the one whose landing cell is
    // closest (Manhattan) to the player's cell. Ties keep the
    // earliest candidate, like the other species' scans.
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    int bd = 1 << 29, pick = opts[0];
    for (int i = 0; i < n; i++) {
      int d = opts[i];
      int mx = cx + DX[d] - pcx; if (mx < 0) mx = -mx;
      int my = cy + DY[d] - pcy; if (my < 0) my = -my;
      if (mx + my < bd) { bd = mx + my; pick = d; }
    }
    return pick;
  }
  if (e->type == 1 || e->type == 2) {
    int unp[4], m = 0;
    for (int i = 0; i < n; i++) {
      int d = opts[i];
      if (!painted[cy + DY[d]][cx + DX[d]]) unp[m++] = d;
    }
    if (m) {
      if (e->type == 1 && difficulty == 0 && (gd_rnd() & 1))
        return opts[gd_rnd() % n];   // EASY flanker: half-hearted
      return unp[gd_rnd() % m];
    }
    return opts[gd_rnd() % n];       // surrounded: any exit
  }
  if (e->type == 6) return opts[gd_rnd() % n];   // bat: no straight bias
  int nd = opts[gd_rnd() % n];
  if (gd_rnd() & 1) {
    // keep-direction bias, restricted to the candidate set (in the
    // unfiltered set this is exactly the old !cellSolid test: every
    // non-solid direction is a member)
    for (int i = 0; i < n; i++)
      if (opts[i] == e->dir) { nd = e->dir; break; }
  }
  return nd;
}

// phase C1: direction choice per enemy type, with the corridor
// ruling applied as a destination filter: while any non-corridor
// exit exists, corridor cells are never chosen. When a room cell
// has ONLY corridor exits (a room pocket opening straight into a
// corridor), the full legacy set is used, so an enemy can never be
// trapped forever; an enemy that somehow finds itself inside a
// corridor likewise falls back (and the filter then prefers the
// room exits, so it walks back out). The destination filter alone
// is not sufficient: a decision taken from an off-centre position
// (the blocked branch in updateEnemies re-decides wherever the
// box stopped) leaves the enemy off the centre grid, the centre
// test then never fires again, and it would sail in a straight
// line through rooms and corridors alike. updateEnemies therefore
// also guards the boundary: a step that would carry the centre
// from a non-corridor cell into a corridor cell forces a fresh
// decision first (same pocket fallback). Species notes: the bat
// (type 6) has no wall-phasing in this build, so the ruling
// applies to it unchanged. Phase E P8 landed the wall-phasing
// lantern wisp (type 9) with its own reading: its whole movement
// is pixel drift through walls, so it never comes through this
// filter at all (see updateWisp); the gear roller's charge is
// stopped at the same room/corridor boundary as normal steps.
static int pickEnemyDir(Enemy *e, int cx, int cy) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  int opts[4], n = 0;
  for (int d = 0; d < 4; d++)
    if (!cellSolid(cx + DX[d], cy + DY[d])) opts[n++] = d;
  if (!n) return e->dir;
  const int *set = opts;
  int m = n;
  int filt[4];
  if (enemyRoomOnly) {
    int rm = 0;
    for (int i = 0; i < n; i++) {
      int d = opts[i];
      if (!cellIsCorridor(cx + DX[d], cy + DY[d])) filt[rm++] = d;
    }
    if (rm) { set = filt; m = rm; }
  }
  if (e->type == 0 && e->specMode == INTRO_SPEC_ANCHOR) {
    // frontier anchor (see the intro block at enemyRoomOnlySet):
    // keep only the exits whose landing cell stays inside the
    // band around the spawn. An empty band set falls back to the
    // set above, pocket-rule style, so the anchor can never trap
    // the enemy forever in a frontier pocket.
    int band[4], bm = 0;
    for (int i = 0; i < m; i++) {
      int d = set[i];
      int nx = cx + DX[d], ny = cy + DY[d];
      int adx = nx - spawnX; if (adx < 0) adx = -adx;
      int ady = ny - spawnY; if (ady < 0) ady = -ady;
      int dd = adx > ady ? adx : ady;
      if (dd >= INTRO_BAND_MIN && dd <= INTRO_BAND_MAX) band[bm++] = d;
    }
    if (bm) return pickFromSet(e, band, bm, cx, cy);
  }
  return pickFromSet(e, set, m, cx, cy);
}

// ---- phase E P8: lantern wisp (type 9) ----
// F4: a ghost that phases through walls and drifts toward the
// player, wavering as it comes. Its movement is pixel drift, NOT
// the cell-step machinery: it ignores cell solidity entirely.
// P8 readings (recorded in MAIN_NOTES): the corridor ruling and
// the terrain speed rule both govern how enemies WALK the floor;
// the wisp never touches the floor, so neither applies -- it
// drifts at one fixed pace. Blast / bullet / contact resolution
// stay the shared ones: a blast checks the enemy's centre cell,
// so while the wisp is inside a wall cell no blast can reach it;
// it always drifts toward the player, so that state is transient
// by construction.
static void updateWisp(Enemy *e) {
  if (e->specDir == 0) e->specDir = 1;
  if (++e->specT >= 96) { e->specT = 0; e->specDir = -e->specDir; }
  if (++e->moveTick < 2) return;   // one step every 2 frames
  e->moveTick = 0;
  int dx = pl.p.x - e->p.x, dy = pl.p.y - e->p.y;
  int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
  e->specMode++;
  if ((e->specMode % 3) == 2 && adx + ady > 24) {
    // every third step is a sway step, perpendicular to the approach
    if (adx >= ady) e->p.y += e->specDir;
    else e->p.x += e->specDir;
  } else if (adx >= ady) {
    if (dx) e->p.x += dx > 0 ? 1 : -1;
  } else {
    if (dy) e->p.y += dy > 0 ? 1 : -1;
  }
  // clamped to the field rectangle: it can leave the rooms, never
  // the world
  if (e->p.x < 8) e->p.x = 8;
  if (e->p.x > FIELD_W - 8) e->p.x = FIELD_W - 8;
  if (e->p.y < 8) e->p.y = 8;
  if (e->p.y > FIELD_H - 8) e->p.y = FIELD_H - 8;
}

// ---- phase E P8: gear roller (type 10) ----
// F4: roams like a normal enemy, then telegraphs and charges in a
// straight line at high speed until it hits a wall. State machine
// in specMode: 0 roam (normal movement below; specT counts down
// to the next charge) / 1 telegraph (frozen, marker drawn by
// renderPlay) / 2 charge (3 px/f, specT counts steps) / 3 recover
// (frozen). Returns 1 when the machine owns this frame's movement.
// P8 reading: the charge stops at the room/corridor boundary too,
// not just at solid cells -- the corridor ruling binds every
// enemy that moves on the floor.
#define ROLLER_TELEGRAPH_F 36
#define ROLLER_RECOVER_F 40
#define ROLLER_ROAM_F 150
static int rollerPickDir(Enemy *e, int cx, int cy) {
  int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
  int ax = pcx - cx; if (ax < 0) ax = -ax;
  int ay = pcy - cy; if (ay < 0) ay = -ay;
  if (ax <= 1 && pcy != cy) return pcy > cy ? 2 : 3;  // column (near-)aligned
  if (ay <= 1 && pcx != cx) return pcx > cx ? 0 : 1;  // row (near-)aligned
  return e->dir;
}
static void rollerStopCharge(Enemy *e) {
  dbgLog(175, e->specDir, fcellX(e->p.x));
  e->specMode = 3; e->specT = ROLLER_RECOVER_F;
}
static int updateRoller(Enemy *e, int cx, int cy) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  switch (e->specMode) {
    case 1:   // telegraph
      if (--e->specT <= 0) { e->specMode = 2; e->specT = 0; }
      return 1;
    case 2:   // charge
      for (int s = 0; s < 3; s++) {
        Pos np = e->p;
        np.x += DX[e->specDir]; np.y += DY[e->specDir];
        if (boxCollides(np.x, np.y)) { rollerStopCharge(e); return 1; }
        int ncx = fcellX(np.x), ncy = fcellY(np.y);
        int ccx = fcellX(e->p.x), ccy = fcellY(e->p.y);
        if (enemyRoomOnly && (ncx != ccx || ncy != ccy) &&
            !cellIsCorridor(ccx, ccy) && cellIsCorridor(ncx, ncy)) {
          rollerStopCharge(e); return 1;
        }
        e->p = np;
        if (++e->specT > 620) { rollerStopCharge(e); return 1; }  // failsafe
      }
      return 1;
    case 3:   // recover
      if (--e->specT <= 0) { e->specMode = 0; e->specT = ROLLER_ROAM_F; }
      return 1;
    default:  // roam: normal movement below; arm the next charge
      if (e->specT == 0) e->specT = ROLLER_ROAM_F;   // first arm (spawn)
      else if (--e->specT <= 0) {
        e->specDir = rollerPickDir(e, cx, cy);
        e->specMode = 1; e->specT = ROLLER_TELEGRAPH_F;
        dbgLog(174, e->specDir, cx);
      }
      return 0;
  }
}

void updateEnemies(void) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  for (int i = 0; i < MAX_ENEMIES; i++) {
    Enemy *e = &en[i];
    if (!e->alive) continue;
    if (e->flash > 0) e->flash--;
    if (e->bulletGuard > 0) e->bulletGuard--;
    // intro front-load: the frontier anchor releases the moment
    // its purpose is served (Karen's first bullet has landed --
    // the stun IS the delivered moment), when the stairs open,
    // or after the failsafe, so it can never leash a whole floor.
    // This sits before the stun early-out precisely so the
    // bullet-hit release is seen on the hit's own frame range.
    if (e->type == 0 && e->specMode == INTRO_SPEC_ANCHOR) {
      if (e->bulletHits > 0 || stairsOpen ||
          ++e->specT >= INTRO_ANCHOR_MAX_F) {
        e->specMode = 0; e->specT = 0;
        dbgLog(189, fcellX(e->p.x), fcellY(e->p.y));
      }
    }
    if (e->stun > 0) { e->stun--; continue; }
    // phase E P8: the lantern wisp moves by its own pixel drift
    // (updateWisp) and skips the whole cell-step machinery; every
    // other type uses the shared path in the else block. Both
    // paths rejoin at the contact-damage block below.
    if (e->type == 9) updateWisp(e);
    else {
    int cx = fcellX(e->p.x), cy = fcellY(e->p.y);
    int onPaint = painted[cy][cx];
    // behaviour difference: on painted floor the enemy is slower and,
    // when it wants to turn, it slides straight ahead first (skidding).
    // The no-skid type (shoes) ignores both -- except a slight slowdown
    // on EASY, where every type is a little more honest.
    int interval = onPaint ? 3 : 2;
    if (e->type == 4) interval = (difficulty == 0 && onPaint) ? 3 : 2;
    // ruling 43 types: the slime is slow off paint but surfs the
    // player's colour (interval 1 on paint), the bat is always
    // quick, the rock walker is slow and steady everywhere
    if (e->type == 5) interval = onPaint ? 1 : 4;
    else if (e->type == 6) interval = 1;
    else if (e->type == 7) interval = 3;
    if (e->decideCd > 0) e->decideCd--;
    // ---- kicker (type 3): wind up next to a bomb, then kick it ----
    int frozen = 0;
    if (e->type == 3) {
      if (e->kickCd > 0) e->kickCd--;
      if (e->kickTele > 0) {
        frozen = 1;
        if (--e->kickTele == 0) {
          Bomb *b = &bombs[e->kickIdx];
          if (b->active && b->sdir < 0) {
            int bcx = b->cx - cx, bcy = b->cy - cy;
            if (bcx < 0) bcx = -bcx;
            if (bcy < 0) bcy = -bcy;
            if (bcx + bcy <= 1) {   // still in kicking range
              kickBomb(b, e->kickDir);
              dbgLog(60, b->cx, b->cy);
            }
          }
          e->kickCd = kickCdNow();
        }
      } else if (e->kickCd == 0) {
        for (int j = 0; j < MAX_BOMBS && e->kickTele == 0; j++) {
          if (!bombs[j].active || bombs[j].sdir >= 0) continue;
          int bcx = bombs[j].cx - cx, bcy = bombs[j].cy - cy;
          int abx = bcx < 0 ? -bcx : bcx, aby = bcy < 0 ? -bcy : bcy;
          if (abx + aby > 1) continue;
          e->kickTele = 15; e->kickIdx = j;
          if (difficulty == 2) {   // HARD: aim at the player's cell
            int pdx = fcellX(pl.p.x) - bombs[j].cx;
            int pdy = fcellY(pl.p.y) - bombs[j].cy;
            int apx = pdx < 0 ? -pdx : pdx, apy = pdy < 0 ? -pdy : pdy;
            e->kickDir = (apx >= apy) ? (pdx >= 0 ? 0 : 1) : (pdy >= 0 ? 2 : 3);
            if (pdx == 0 && pdy == 0) e->kickDir = e->dir;
            // Gemini review 2 point 6: a kicker standing between the
            // bomb and the player would aim the bomb into its OWN
            // cell, where the slide's lead-cell check (the kicker
            // itself) stops it instantly -- a wasted kick that leaves
            // the kicker next to a live bomb. Flip to the opposite
            // direction instead: the kick still happens, just not
            // through the kicker's body.
            {
              static const int KDX[4] = { 1, -1, 0, 0 }, KDY[4] = { 0, 0, 1, -1 };
              if (bombs[j].cx + KDX[e->kickDir] == cx &&
                  bombs[j].cy + KDY[e->kickDir] == cy)
                e->kickDir ^= 1;
            }
          } else if (abx + aby == 0) e->kickDir = e->dir;
          else e->kickDir = (bcx == 1) ? 0 : (bcx == -1) ? 1 : (bcy == 1) ? 2 : 3;
        }
      }
    }
    // phase E P8: species that own this frame's movement outright:
    // the gear roller while it telegraphs / charges / recovers
    // (updateRoller returns 0 only in roam mode), and the prism
    // mimic while still disguised -- it stands perfectly still as
    // an "item" and only watches for a victim coming close. The
    // reveal radius (26 px, centre to centre) is wider than the
    // 10 px contact box, so it always shows itself before it can
    // bite -- the disguise is a lure, never an invisible hit.
    int moveFrozen = 0;
    if (e->type == 10) moveFrozen = updateRoller(e, cx, cy);
    if (e->type == 11 && e->specMode == 0) {
      moveFrozen = 1;
      int rdx = pl.p.x - e->p.x; if (rdx < 0) rdx = -rdx;
      int rdy = pl.p.y - e->p.y; if (rdy < 0) rdy = -rdy;
      if ((rdx > rdy ? rdx : rdy) <= 26) {
        e->specMode = 1;
        spawnSparkle(cx, cy);
        gd_sfx_sweep(160, 720, 16, 9);
        dbgLog(177, cx, cy);
      }
    }
    // at cell centre, maybe pick a new direction
    if (!moveFrozen && !frozen && e->p.x == centerOf(cx) && e->p.y == centerOf(cy) && e->decideCd == 0) {
      if (onPaint && e->type != 4 && e->slide == 0 && (gd_rnd() & 3) == 0) e->slide = 8; // skid
      if (e->slide == 0) {
        e->dir = pickEnemyDir(e, cx, cy);
        e->decideCd = e->type == 6 ? 6 : decideCdNow();   // bat: zigzag
      }
    }
    if (e->slide > 0) e->slide--;
    e->moveTick++;
    if (!moveFrozen && !frozen && e->moveTick >= interval) {
      e->moveTick = 0;
      Pos np = e->p;
      np.x += DX[e->dir]; np.y += DY[e->dir];
      if (!boxCollides(np.x, np.y)) {
        // corridor ruling, boundary guard: a decision made from an
        // off-centre position (the blocked branch above re-decides
        // wherever the box stopped) leaves the enemy off the centre
        // grid, after which the centre test below never fires again
        // and it would sail straight through rooms and corridors
        // alike. So the moment a step would carry the centre from a
        // non-corridor cell into a corridor cell, force a fresh
        // decision first; the decision itself keeps the pocket
        // fallback, so a room pocket with only corridor exits can
        // still be left.
        int ncx = fcellX(np.x), ncy = fcellY(np.y);
        if (enemyRoomOnly && (ncx != cx || ncy != cy) &&
            !cellIsCorridor(cx, cy) && cellIsCorridor(ncx, ncy)) {
          e->dir = pickEnemyDir(e, cx, cy);
          e->decideCd = e->type == 6 ? 6 : decideCdNow();
          np = e->p;
          np.x += DX[e->dir]; np.y += DY[e->dir];
          if (!boxCollides(np.x, np.y)) e->p = np;
        } else e->p = np;
      }
      else if (e->decideCd == 0) {
        e->dir = pickEnemyDir(e, cx, cy);
        e->decideCd = difficulty == 0 ? 20 :   // EASY widened
                      difficulty == 2 ? 10 : 15;   // 2026-12-04
      }
    }
    // ---- paint-keeper (type 2) reclaims paint, modestly (ruling 38):
    // standing on unpainted floor, every ~2.5 s it un-paints ONE
    // adjacent painted floor cell. Never below a 35% rate, never the
    // stairs cell, so the 50% opening pace cannot be locked out.
    if (e->type == 2) {
      if (!onPaint && ++e->stripT >= 150) {
        e->stripT = 0;
        if (ratePercent() > 35) {
          int cand[4], m = 0;
          for (int d = 0; d < 4; d++) {
            int ax = cx + DX[d], ay = cy + DY[d];
            if (ax >= 0 && ay >= 0 && ax < COLS && ay < ROWS &&
                cellKind[ay][ax] == 0 && painted[ay][ax]) cand[m++] = d;
          }
          if (m) {
            int d = cand[gd_rnd() % m];
            unpaintCell(cx + DX[d], cy + DY[d]);
            queueCellDirty(cx + DX[d], cy + DY[d]);
            spawnVortex(cx + DX[d], cy + DY[d]);   // ruling 43
            dbgLog(59, cx + DX[d], cy + DY[d]);
          }
        }
      } else if (onPaint) e->stripT = 0;
    }
    // phase E P8: the ink octopus (type 8) trails ink as it walks:
    // standing on painted floor, it un-paints its own cell about
    // every 45 frames (the paint-keeper's strip machinery, paced
    // like type 2). The ruling-38 rate guard applies to every
    // stripper alike: below 35% territory the peel stops, so the
    // stairs-opening pace can never be locked out.
    if (e->type == 8) {
      if (onPaint) {
        if (++e->stripT >= 45) {
          e->stripT = 0;
          if (ratePercent() > 35) {
            unpaintCell(cx, cy); queueCellDirty(cx, cy);
            spawnVortex(cx, cy);
            dbgLog(171, cx, cy);
          }
        }
      } else e->stripT = 0;
    }
    }   // end of the shared cell-step path (wisp handled above)
    // contact damage: player and Karen
    int ddx = pl.p.x - e->p.x; if (ddx < 0) ddx = -ddx;
    int ddy = pl.p.y - e->p.y; if (ddy < 0) ddy = -ddy;
    hurtCause = 3; lastContactType = e->type; lastContactBoss = 0; lastContactMid = 0;
    if (ddx < 10 && ddy < 10) hurtPlayer(e->p.x, e->p.y);
    if (ka.down == 0) {
      int kdx = ka.p.x - e->p.x; if (kdx < 0) kdx = -kdx;
      int kdy = ka.p.y - e->p.y; if (kdy < 0) kdy = -kdy;
      if (kdx < 10 && kdy < 10) hurtKaren(e->p.x, e->p.y);
    }
  }
}

// ------------------------------------------------------------- respawning
int aliveEnemies(void) {
  int n = 0;
  for (int i = 0; i < MAX_ENEMIES; i++) if (en[i].alive) n++;
  return n;
}

static void pickSpawn(void) {
  int px = fcellX(pl.p.x), py = fcellY(pl.p.y);
  pendingSpawnX = -1;
  // P-07: prefer spawn points on unpainted floor (SPEC 5-1); among the
  // preferred set pick the one farthest from the player. If every valid
  // point is already painted, fall back to the farthest point overall
  // (the pre-P-07 behaviour).
  for (int pass = 0; pass < 2 && pendingSpawnX < 0; pass++) {
    int bestScore = -1;
    for (int i = 0; i < 5; i++) {
      int sx = curSpawnPts[i][0], sy = curSpawnPts[i][1];
      if (cellKind[sy][sx] != 0 || bombAt(sx, sy)) continue;
      if (pass == 0 && painted[sy][sx]) continue;   // unpainted floor first
      int d = sx - px; if (d < 0) d = -d;
      int e = sy - py; if (e < 0) e = -e;
      int score = d + e;
      int occupied = 0;
      for (int j = 0; j < MAX_ENEMIES; j++)
        if (en[j].alive && fcellX(en[j].p.x) == sx && fcellY(en[j].p.y) == sy) occupied = 1;
      if (occupied) continue;
      if (score > bestScore) { bestScore = score; pendingSpawnX = sx; pendingSpawnY = sy; }
    }
  }
}

// Spawn one enemy at the pending cell (chosen by pickSpawn).
// Shared by the respawn director and spawnBurst; returns 1 when an
// enemy actually appeared (pending cell set + a free slot exists).
static int spawnAtPending(void) {
  if (pendingSpawnX < 0 || aliveEnemies() >= MAX_ENEMIES) return 0;
  for (int i = 0; i < MAX_ENEMIES; i++)
    if (!en[i].alive) {
      en[i].p.x = centerOf(pendingSpawnX); en[i].p.y = centerOf(pendingSpawnY);
      en[i].hp = ENEMY_HP; en[i].alive = 1; en[i].dir = i % 4; en[i].stun = 0;
      en[i].stunChain = 0; en[i].bulletGuard = 0; en[i].bulletHits = 0;
      en[i].type = enemyTypeForRespawn(curFloor);
      en[i].kickCd = 0; en[i].kickTele = 0; en[i].kickIdx = -1; en[i].kickDir = 0;
      en[i].stripT = 0;
      en[i].specMode = 0; en[i].specT = 0; en[i].specDir = 0;
      en[i].moveTick = 0; en[i].slide = 0; en[i].flash = 0; en[i].decideCd = i * 4;  // C0: stagger decisions across frames
      dbgLog(16, pendingSpawnX, pendingSpawnY);
      return 1;
    }
  return 0;
}

// Phase E P3 (SpawnDirector extension for the floor time limit):
// spawn up to n reinforcements at once, through the same spawn
// points / type roll / init as the periodic director. Spawn-point
// selection is pickSpawn(), so burst enemies land on unpainted
// floor far from the player, never on top of each other. A spawn
// already telegraphed by the director is honoured first (its cell
// does not move). The burst is suppressed exactly where periodic
// reinforcements are: boss floors (respawnFor <= 0) and after the
// stairs open. Returns how many enemies actually appeared (capped
// by MAX_ENEMIES alive).
int spawnBurst(int n) {
  int spawned = 0;
  if (respawnFor(curFloor) <= 0 || stairsOpen || mbSealed) return 0;
  // (mbSealed: 2026-12-04 -- no timer bursts join a sealed
  // mid-boss fight either; see updateRespawn)
  for (int k = 0; k < n; k++) {
    if (pendingSpawnX < 0) pickSpawn();
    if (!spawnAtPending()) { pendingSpawnX = -1; break; }
    pendingSpawnX = -1;
    spawned++;
  }
  return spawned;
}

void updateRespawn(void) {
  if (respawnFor(curFloor) <= 0) { pendingSpawnX = -1; return; }  // boss floor
  if (stairsOpen || mbSealed) { pendingSpawnX = -1; return; }
  // reinforcements stop at the open stairs -- and while the
  // mid-boss arena is sealed (2026-12-04: the sealed room is the
  // whole fight; nothing joins from outside)
  if (respawnTimer > 0) respawnTimer--;
  if (respawnTimer == TELEGRAPH_F && pendingSpawnX < 0) {
    pickSpawn();
    // phase D: N14 respawn-telegraph SE (only when a spawn was
    // actually reserved: pickSpawn may find nowhere to appear)
    if (pendingSpawnX >= 0) gd_sfx_seq(SFX_TELE, 3, 7);
  }
  if (respawnTimer == 0) {
    spawnAtPending();
    pendingSpawnX = -1;
    respawnTimer = respawnFor(curFloor);
  }
}
