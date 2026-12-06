// boss.c -- the F8 boss, the two mid-bosses and the F7 rival.
#include "common.h"
#include "boss.h"
#include "field.h"
#include "bomb.h"
#include "game.h"
#include "karen.h"
#include "enemy.h"

// boss state (phase C5; logic lives with updateBoss below)
int bossActive = 0, bossDefeated = 0;
Pos bossP;
int bossHp = 0, bossMaxHp = 0, bossRage = 1;
int bossDir = 0, bossMoveTick = 0, bossDecideCd = 0;
int bossFlash = 0, bossStun = 0;
int bossState = 0;   // 0 chase, 1 big-move telegraph, 3 summon telegraph
int bossStateT = 0;
int bossAtkCd = 0, bossCrush = 0;
int bossTx0 = 0, bossTy0 = 0, bossTx1 = 0, bossTy1 = 0;
int bossBigAlt = 1, bossSummonAlt = 1, bossHitByBlast = 0;
int bossSumX = -1, bossSumY = -1;
int bossCutinShown = 0;   // P10: intro cut-in fired this floor

// ---- mid-bosses (M1-follow step 4): 3F paint-eater / 5F stripper.
// DRAFT_PENDING sec. 1: the eater previews paint-stripping at the
// smallest unit (it eats the painted cells it walks onto); the
// stripper previews the F8 boss's area strip, telegraph and light-
// bullet crush included. Defeating one fires its event medal
// (medalEvent 1 / 2). Sprites are the adopted Gemini art (rulings
// 41-42): sprMid[kind][0 normal, 1 action, 2 flash]; the eater shows
// its eat pose for mbEatT frames after swallowing a cell, the
// stripper shows its charge pose while telegraphing (mbState == 1).

int mbActive = 0, mbKind = 0;   // 1 eater, 2 stripper
Pos mbP;
int mbHp = 0, mbMaxHp = 0, mbFlash = 0, mbStun = 0;
int mbDir = 0, mbMoveTick = 0, mbDecideCd = 0;
int mbCellX = -1, mbCellY = -1;   // eater: last cell entered
int mbState = 0, mbStateT = 0, mbAtkCd = 0, mbCrush = 0;
int mbEatT = 0;   // eater: frames left to show the eat pose
int mbTx = -1, mbTy = -1;         // stripper: strip centre cell
int mbHitByBlast = 0;

// ---- boss-fight package (2026-12-04 ruling: "the mid-bosses
// feel like ordinary floor dressing, not a boss fight"): on 3F/5F
// the mid-boss's room is a generated arena (GenParams.arena), the
// room seals once the player and the boss are both inside and the
// doorways are clear, and the stairs open on the boss's defeat
// instead of the 50% territory rule (painting still feeds the run
// rank). mbGate is set by loadFloor; mbDefeated by mbBlastHit.
int mbDefeated = 0, mbGate = 0;
int mbSealed = 0, mbArenaRoom = -1, mbDoorN = 0;
int mbCutinShown = 0;   // P10: intro cut-in fired for this boss
int mbDoors[16][2];   // arena door cells (inside edge of the room)

void mbSpawn(int kind, int cx, int cy) {
  mbActive = 1; mbKind = kind;
  mbP.x = centerOf(cx); mbP.y = centerOf(cy);
  // 2026-12-04 strengthening: 3 / 5 / 6 blast hits (was 2 / 3 / 4)
  mbMaxHp = difficulty == 0 ? 12 : difficulty == 2 ? 24 : 20;
  mbHp = mbMaxHp;
  mbDefeated = 0;
  mbFlash = 0; mbStun = 0; mbDir = 0; mbMoveTick = 0; mbDecideCd = 0;
  mbCellX = cx; mbCellY = cy;
  mbState = 0; mbStateT = 0; mbAtkCd = 300; mbCrush = 0;
  mbTx = -1; mbTy = -1; mbHitByBlast = 0; mbEatT = 0;
  mbCutinShown = 0;
}


// ---- mid-boss arena lock-in (2026-12-04). The door cells are
// the arena room's floor cells that touch a passable cell outside
// the room (corridor mouths, relay cells, a neighbouring room).
// Sealing turns them into hard blocks (kind 2) -- every movement,
// BFS and blast rule in the game reads cellKind, so the seal holds
// for the player, Karen, enemies and the boss alike, and no trap
// can be inside the arena (the generator keeps the room trap-free,
// and warp targets can only be reached by stepping on a trap).
// The seal waits until the player and the boss are both inside
// and every door cell is free of entity centres, so nobody is
// ever sealed inside a wall cell.
void mbArenaSetup(int cx, int cy) {
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  mbSealed = 0; mbArenaRoom = -1; mbDoorN = 0;
  if (!areaValid) return;   // fixed / fallback floor: no arena
  int room = areaLayer[cy][cx];
  if (room == 0xFF) return;
  int cells = 0;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      if (areaLayer[y][x] != (u8)room || cellKind[y][x] != 0) continue;
      cells++;
      for (int d = 0; d < 4; d++) {
        int nx = x + DX[d], ny = y + DY[d];
        if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
        if (areaLayer[ny][nx] != (u8)room &&
            (cellKind[ny][nx] == 0 || cellKind[ny][nx] == 4)) {
          if (mbDoorN < 16) {
            mbDoors[mbDoorN][0] = x; mbDoors[mbDoorN][1] = y;
            mbDoorN++;
          }
          break;
        }
      }
    }
  // a real fight room and at least one sealable door are required;
  // otherwise this floor simply has no lock-in (the defeat gate
  // still applies -- mbGate is independent of the arena)
  if (cells < 20 || mbDoorN == 0) { mbArenaRoom = -1; mbDoorN = 0; return; }
  mbArenaRoom = room;
  dbgLog(170, mbDoorN, cells);
}

static int mbCellOccupied(int x, int y) {
  if (fcellX(pl.p.x) == x && fcellY(pl.p.y) == y) return 1;
  if (ka.down == 0 && fcellX(ka.p.x) == x && fcellY(ka.p.y) == y)
    return 1;
  if (mbActive && fcellX(mbP.x) == x && fcellY(mbP.y) == y) return 1;
  for (int j = 0; j < MAX_ENEMIES; j++)
    if (en[j].alive && fcellX(en[j].p.x) == x &&
        fcellY(en[j].p.y) == y) return 1;
  for (int j = 0; j < MAX_BOMBS; j++)
    if (bombs[j].active && bombs[j].cx == x && bombs[j].cy == y)
      return 1;
  return 0;
}

void mbArenaUpdate(void) {
  if (!mbActive || mbSealed || mbArenaRoom < 0) return;
  if (areaLayer[fcellY(pl.p.y)][fcellX(pl.p.x)] != (u8)mbArenaRoom)
    return;   // the player has not entered yet
  if (areaLayer[fcellY(mbP.y)][fcellX(mbP.x)] != (u8)mbArenaRoom)
    return;   // the boss is still outside: never seal it out
  for (int i = 0; i < mbDoorN; i++)
    if (mbCellOccupied(mbDoors[i][0], mbDoors[i][1]))
      return;   // wait for a clear doorway
  for (int i = 0; i < mbDoorN; i++) {
    cellKind[mbDoors[i][1]][mbDoors[i][0]] = 2;
    queueCellDirty(mbDoors[i][0], mbDoors[i][1]);
  }
  mbSealed = 1;
  msgKind = 16; msgTimer = 150;   // mid-boss name banner
  gd_sfx_noise(14, 2, 0, 14);
  musOnMidBossSealed();   // phase D: J5 fanfare -> boss track
  // P10 (2026-12-04 ruling): the boss-intro cut-in opens on the
  // seal frame, over the J5 fanfare. The name banner follows it:
  // msgTimer only ticks inside updatePlay, so the banner set here
  // still shows its full 150 f once play resumes after the cut-in.
  // mbCutinShown keeps the seal and the no-arena fallback (main.c)
  // from both introducing the same boss.
  if (!mbCutinShown) {
    mbCutinShown = 1;
    cutinRequest(mbKind == 1 ? 0 : 1);
  }
  dbgLog(171, mbDoorN, mbKind);
}

void mbArenaUnseal(void) {
  if (!mbSealed) return;
  for (int i = 0; i < mbDoorN; i++) {
    cellKind[mbDoors[i][1]][mbDoors[i][0]] = 0;
    queueCellDirty(mbDoors[i][0], mbDoors[i][1]);
  }
  mbSealed = 0;
  dbgLog(172, mbDoorN, 0);
}

// ---- rival (M1-follow step 5): 7F, ruling 3 -- he never paints;
// he interferes: telegraphed bomb kicks and body shoves. Light
// bullets only stun him; blasts drive him off (3 hits) and fire
// medalEvent 3. Defeating him is NOT required to clear the floor.
// Sprite is the adopted Gemini art (rulings 41-42), 16x32 like the
// hero / Karen frames (left = H-flip of the side frame).

int rvActive = 0;
Pos rvP;
int rvHp = 0, rvFlash = 0, rvStun = 0, rvFace = 0;
int rvDir = 0, rvMoveTick = 0, rvDecideCd = 0;
int rvKickCd = 0, rvKickTele = 0, rvKickIdx = -1, rvKickDir = 0;
int rvShoveCd = 0, rvHitByBlast = 0;

void rvSpawn(int cx, int cy) {
  rvActive = 1;
  rvP.x = centerOf(cx); rvP.y = centerOf(cy);
  rvHp = 12;   // three blast hits (BOMB_ENEMY_DMG each)
  rvFlash = 0; rvStun = 0; rvFace = 0;
  rvDir = 0; rvMoveTick = 0; rvDecideCd = 0;
  rvKickCd = 0; rvKickTele = 0; rvKickIdx = -1; rvKickDir = 0;
  rvShoveCd = 0; rvHitByBlast = 0;
}

// ------------------------------------------------------------- boss (C5)
// F8 boss (ruling 2): a paint-stripping duel. The boss chases the
// player and periodically strips 3x3 of paint around itself; from
// rage stage 2 it telegraphs a big strip (150 f, EASY 180 f) that
// Karen's light bullet can crush -- 2 hits cancel it into a 120 f
// stun, 1 hit shrinks the area and delays it by 60 f. From stage 3
// it also summons minions (normal-enemy slots, telegraphed). Rage is
// new BEHAVIOUR at HP 2/3 and 1/3, never bigger numbers. Bombs are
// the only HP damage (one blast instance = one hit, P-05 rule);
// light bullets deal no HP damage -- crush / delay only (phase-C
// design note recommendation, measured in the boss audit).

static void bossStripRect(int x0, int y0, int x1, int y1) {
  spawnVortex((x0 + x1) / 2, (y0 + y1) / 2);   // ruling 43: strip vortex
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++)
      if (x >= 0 && y >= 0 && x < COLS && y < ROWS &&
          cellKind[y][x] == 0 && painted[y][x]) {
        unpaintCell(x, y);
        queueCellDirty(x, y);
      }
}

void bossBulletHit(void) {
  if (!bossActive || bossDefeated) return;
  runStunCount++;   // disruption counts toward the stun medal (C4)
  if (bossState == 1) {          // telegraph: the crush gauge (ruling 2)
    bossCrush++;
    dbgLog(67, bossCrush, bossStateT & 0xFF);
    if (bossCrush >= 2) {        // cancelled: big move fizzles + stun
      bossState = 0; bossStun = 120; bossAtkCd = 600;
      gd_sfx_sweep(800, 100, 24, 11);
    } else {                     // weakened: smaller area, +60 f delay
      if (bossTx1 - bossTx0 > 2) { bossTx0++; bossTx1--; }
      if (bossTy1 - bossTy0 > 2) { bossTy0++; bossTy1--; }
      bossStateT += 60;
      gd_sfx_seq(SFX_BOSSHIT, 2, 8);
    }
  } else {                       // otherwise: the next attack slips 45 f
    bossAtkCd += 45;
    dbgLog(67, 0, bossAtkCd & 0xFF);
  }
}

void bossBlastHit(void) {
  if (!bossActive || bossDefeated || bossHitByBlast) return;
  bossHitByBlast = 1;            // one hit per blast instance (P-05)
  bossHp--; bossFlash = 8;
  gd_sfx_seq(SFX_BOSSHIT, 2, 8);   // phase D: N03 boss hit SE
  dbgLog(68, bossHp, 0);
  if (bossHp <= 0) {
    bossDefeated = 1; bossActive = 0;
    medalBossDown();
    gd_sfx_seq(SFX_BDEATH, 4, 8);   // phase D: N04 boss defeat SE
    gd_sfx_noise(20, 3, 0, 16);
    gd_sfx_sweep(80, 1200, 36, 12);
  } else if (bossState != 1 && bossStun < 20) {
    bossStun = 20;               // brief flinch (telegraph is bullet's job)
  }
}

void updateBoss(void) {
  if (!bossActive || bossDefeated) return;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  if (bossFlash > 0) bossFlash--;
  int bcx = fcellX(bossP.x), bcy = fcellY(bossP.y);
  // P10 boss-intro cut-in (2026-12-04 ruling): the first time the
  // player closes to confrontation range (Chebyshev <= 7 cells,
  // roughly on-screen on the 15x10-cell camera), the cut-in
  // interrupts play once per floor.
  if (!bossCutinShown) {
    int dx = fcellX(pl.p.x) - bcx; if (dx < 0) dx = -dx;
    int dy = fcellY(pl.p.y) - bcy; if (dy < 0) dy = -dy;
    if ((dx > dy ? dx : dy) <= 7) {
      bossCutinShown = 1;
      cutinRequest(3);
    }
  }
  // rage: new behaviour unlocks at 2/3 and 1/3 HP (ruling 2)
  int stage = bossHp > bossMaxHp * 2 / 3 ? 1 : bossHp > bossMaxHp / 3 ? 2 : 3;
  if (stage > bossRage) {
    bossRage = stage;
    msgKind = 12; msgTimer = 150;
    gd_sfx_sweep(100, 900, 30, 12);
    if (stage >= 3) musOnBossRage3();   // phase D: B2 rage cut
    dbgLog(66, stage, bossHp);
  }
  // contact damage (even while stunned / telegraphing: it is a body)
  {
    // Gemini review 2 point 7 (anchor alignment): the 32x32 sprite is
    // drawn by oamPushBarrier with its bottom edge at bossP.y + 8, so
    // the visible body centre is (bossP.x, bossP.y - 8), not bossP
    // itself. Contact is measured against the visible centre.
    int ddx = pl.p.x - bossP.x; if (ddx < 0) ddx = -ddx;
    int ddy = pl.p.y - (bossP.y - 8); if (ddy < 0) ddy = -ddy;
    hurtCause = 3; lastContactType = -1; lastContactBoss = 1; lastContactMid = 0;
    if (ddx < 14 && ddy < 14) hurtPlayer(bossP.x, bossP.y);
    if (ka.down == 0) {
      int kdx = ka.p.x - bossP.x; if (kdx < 0) kdx = -kdx;
      int kdy = ka.p.y - (bossP.y - 8); if (kdy < 0) kdy = -kdy;
      if (kdx < 14 && kdy < 14) hurtKaren(bossP.x, bossP.y);
    }
  }
  if (bossStun > 0) { bossStun--; return; }
  if (bossState == 1) {          // big-move telegraph
    if (--bossStateT <= 0) {
      bossStripRect(bossTx0, bossTy0, bossTx1, bossTy1);
      gd_sfx_noise(16, 2, 0, 16);
      bossState = 0;
      int iv = bossRage >= 3 ? 840 : 1200;         // ~14 s / ~20 s
      bossAtkCd = difficulty == 0 ? iv + iv / 4 : iv;
    }
    return;
  }
  if (bossState == 3) {          // summon telegraph
    if (--bossStateT <= 0) {
      for (int i = 0; i < MAX_ENEMIES; i++)
        if (!en[i].alive) {
          en[i].p.x = centerOf(bossSumX); en[i].p.y = centerOf(bossSumY);
          en[i].hp = ENEMY_HP; en[i].alive = 1; en[i].type = 0;
          en[i].stunChain = 0; en[i].bulletGuard = 0; en[i].bulletHits = 0;
          en[i].dir = i % 4; en[i].stun = 0; en[i].moveTick = 0;
          en[i].slide = 0; en[i].flash = 0; en[i].decideCd = i * 4;
          en[i].kickCd = 0; en[i].kickTele = 0; en[i].kickIdx = -1;
          en[i].kickDir = 0; en[i].stripT = 0;
          dbgLog(69, bossSumX, bossSumY);
          break;
        }
      bossState = 0; bossAtkCd = 480;
    }
    return;
  }
  // chase: greedy direction toward the player at cell centres
  if (bossDecideCd > 0) bossDecideCd--;
  if (bossP.x == centerOf(bcx) && bossP.y == centerOf(bcy) && bossDecideCd == 0) {
    int px = fcellX(pl.p.x), py = fcellY(pl.p.y);
    int curD = bcx - px; if (curD < 0) curD = -curD;
    int tmp = bcy - py; if (tmp < 0) tmp = -tmp;
    curD += tmp;
    int bestDir = -1, bestD = curD;
    for (int d = 0; d < 4; d++) {
      int nx = bcx + DX[d], ny = bcy + DY[d];
      if (cellSolid(nx, ny) || bombAt(nx, ny)) continue;
      int dd = nx - px; if (dd < 0) dd = -dd;
      int ee = ny - py; if (ee < 0) ee = -ee;
      if (dd + ee < bestD) { bestD = dd + ee; bestDir = d; }
    }
    if (bestDir < 0) {   // no improvement: take any open direction
      for (int d = 0; d < 4; d++)
        if (!cellSolid(bcx + DX[d], bcy + DY[d]) && !bombAt(bcx + DX[d], bcy + DY[d])) {
          bestDir = d; break;
        }
    }
    if (bestDir >= 0) bossDir = bestDir;
    bossDecideCd = 20;
  }
  bossMoveTick++;
  if (bossMoveTick >= 2) {
    bossMoveTick = 0;
    Pos np = bossP;
    np.x += DX[bossDir]; np.y += DY[bossDir];
    if (!boxCollides(np.x, np.y)) bossP = np;
    else bossDecideCd = 0;
  }
  // attack decision
  if (bossAtkCd > 0) bossAtkCd--;
  if (bossAtkCd <= 0) {
    if (bossRage >= 3 && bossSummonAlt && aliveEnemies() < 2) {
      // summon: an open cell next to the boss, telegraphed 120 f
      int done = 0;
      for (int d = 0; d < 4 && !done; d++) {
        int nx = bcx + DX[d], ny = bcy + DY[d];
        // Gemini review 2 point 9c: bounds-check before indexing
        if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
        if (cellKind[ny][nx] == 0 && !bombAt(nx, ny)) {
          bossSumX = nx; bossSumY = ny; done = 1;
        }
      }
      if (done) {
        bossState = 3; bossStateT = 120; bossSummonAlt = 0;
        return;
      }
    }
    if (bossRage >= 2 && bossBigAlt) {
      int half = bossRage >= 3 ? 3 : 2;   // 7x7 / 5x5 around the boss
      bossTx0 = bcx - half; bossTx1 = bcx + half;
      bossTy0 = bcy - half; bossTy1 = bcy + half;
      bossState = 1;
      bossStateT = difficulty == 0 ? 180 : 150;
      bossCrush = 0; bossBigAlt = 0;
      gd_sfx_sweep(60, 300, 30, 12);
      return;
    }
    // normal attack: strip the 3x3 around the boss (~every 6 s)
    bossStripRect(bcx - 1, bcy - 1, bcx + 1, bcy + 1);
    bossFlash = 6;
    gd_sfx_noise(10, 2, 0, 10);
    bossAtkCd = 360; bossBigAlt = 1;
    if (bossRage >= 3) bossSummonAlt = 1;
  }
}

// ------------------------------------------------------- mid-bosses (step 4)
void mbBulletHit(void) {
  if (!mbActive) return;
  runStunCount++;   // disruption counts toward the stun medal (C4)
  if (mbState == 1) {   // either kind's telegraph: crush it
    // (2026-12-04: the eater's vacuum telegraph joined the
    // stripper's strip telegraph under the F8 crush rule)
    mbCrush++;
    dbgLog(72, mbCrush, mbKind);
    if (mbCrush >= 2) {        // cancelled + stun (the F8 rule, early)
      mbState = 0; mbStun = 120; mbAtkCd = 600;
      gd_sfx_sweep(800, 100, 24, 11);
    } else {                   // delayed
      mbStateT += 60;
      gd_sfx_seq(SFX_BOSSHIT, 2, 8);
    }
  } else {                     // otherwise the next attack slips 45 f
    mbAtkCd += 45;
    gd_sfx_seq(SFX_BOSSHIT, 2, 8);
  }
}

void mbBlastHit(void) {
  if (!mbActive || mbHitByBlast) return;
  mbHitByBlast = 1;            // one hit per blast instance (P-05)
  mbHp -= BOMB_ENEMY_DMG; mbFlash = 8;
  gd_sfx_seq(SFX_BOSSHIT, 2, 8);   // phase D: N03 boss hit SE
  dbgLog(73, mbKind, mbHp);
  if (mbHp <= 0) {
    mbActive = 0;
    mbDefeated = 1;   // 2026-12-04: opens this floor's stairs
    if (mbSealed) mbArenaUnseal();   // the arena opens with it
    medalEvent(mbKind == 1 ? 1 : 2);   // EVENT_MIDBOSS1 / 2
    gd_sfx_seq(SFX_BDEATH, 4, 8);   // phase D: N04 boss defeat SE
    gd_sfx_noise(20, 3, 0, 16);
    gd_sfx_sweep(80, 1200, 36, 12);
    musOnBossDown();   // phase D: back to the floor track
  } else if (mbState != 1 && mbStun < 20) {
    mbStun = 20;               // brief flinch (telegraph is bullet's job)
  }
}

void updateMidBoss(void) {
  if (!mbActive) return;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  if (mbFlash > 0) mbFlash--;
  if (mbEatT > 0) mbEatT--;
  int bcx = fcellX(mbP.x), bcy = fcellY(mbP.y);
  // contact damage, measured against the visible centre (the same
  // anchor rule as the boss, Gemini point 7)
  {
    int ddx = pl.p.x - mbP.x; if (ddx < 0) ddx = -ddx;
    int ddy = pl.p.y - (mbP.y - 8); if (ddy < 0) ddy = -ddy;
    hurtCause = 3; lastContactType = -1; lastContactBoss = 0; lastContactMid = 1;
    if (ddx < 14 && ddy < 14) hurtPlayer(mbP.x, mbP.y);
    if (ka.down == 0) {
      int kdx = ka.p.x - mbP.x; if (kdx < 0) kdx = -kdx;
      int kdy = ka.p.y - (mbP.y - 8); if (kdy < 0) kdy = -kdy;
      if (kdx < 14 && kdy < 14) hurtKaren(mbP.x, mbP.y);
    }
  }
  if (mbStun > 0) { mbStun--; return; }
  // eater: swallow the painted cell it steps onto (never the stairs)
  if (mbKind == 1 && (bcx != mbCellX || bcy != mbCellY)) {
    mbCellX = bcx; mbCellY = bcy;
    if (cellKind[bcy][bcx] == 0 && painted[bcy][bcx] &&
        !(bcx == stairsX && bcy == stairsY)) {
      unpaintCell(bcx, bcy);
      queueCellDirty(bcx, bcy);
      spawnVortex(bcx, bcy);   // ruling 43: strip vortex
      gd_sfx_seq(SFX_EAT, 3, 8);   // phase D: N15 paint-eat SE
      mbEatT = 30;   // show the eat pose for half a second
    }
  }
  // eater: telegraphed vacuum gulp (2026-12-04 strengthening --
  // the eater had no attack of its own, only contact and the
  // cells it stepped on). After a 45 f telegraph it swallows the
  // painted cells in the 3x3 around itself; Karen's bullets (and
  // the hero gun) crush the telegraph under the shared mb rule.
  if (mbKind == 1) {
    if (mbState == 1) {
      if (--mbStateT <= 0) {
        for (int y = bcy - 1; y <= bcy + 1; y++)
          for (int x = bcx - 1; x <= bcx + 1; x++) {
            if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
            if (cellKind[y][x] == 0 && painted[y][x] &&
                !(x == stairsX && y == stairsY)) {
              unpaintCell(x, y);
              queueCellDirty(x, y);
            }
          }
        spawnVortex(bcx, bcy);
        mbEatT = 30;
        gd_sfx_seq(SFX_EAT, 3, 8);   // phase D: N15 (vacuum gulp)
        gd_sfx_noise(16, 2, 0, 16);
        mbState = 0; mbAtkCd = 360;
      }
      return;   // rooted while telegraphing
    }
    if (mbAtkCd > 0) mbAtkCd--;
    if (mbAtkCd <= 0) {
      mbState = 1; mbStateT = difficulty == 0 ? 75 : 45;   // EASY:
      mbCrush = 0;                       // longer telegraph (2026-12-04)
      gd_sfx_sweep(60, 300, 30, 12);
      return;
    }
  }
  // stripper: telegraphed strip aimed at the player's cell
  // (2026-12-04: 3x3, widening to 5x5 at half HP; cycle 420->330 f)
  if (mbKind == 2) {
    if (mbState == 1) {
      if (--mbStateT <= 0) {
        int half = mbHp <= mbMaxHp / 2 ? 2 : 1;
        bossStripRect(mbTx - half, mbTy - half, mbTx + half, mbTy + half);
        gd_sfx_noise(16, 2, 0, 16);
        mbState = 0; mbAtkCd = 330;
      }
      return;   // rooted while telegraphing
    }
    if (mbAtkCd > 0) mbAtkCd--;
    if (mbAtkCd <= 0) {
      mbTx = fcellX(pl.p.x); mbTy = fcellY(pl.p.y);
      mbState = 1; mbStateT = difficulty == 0 ? 90 : 60;   // EASY:
      mbCrush = 0;                       // longer telegraph (2026-12-04)
      gd_sfx_sweep(60, 300, 30, 12);
      return;
    }
  }
  // chase: greedy direction toward the player at cell centres
  // (boss pattern, slower: eater 1 px / 3 f, stripper 1 px / 2 f)
  if (mbDecideCd > 0) mbDecideCd--;
  if (mbP.x == centerOf(bcx) && mbP.y == centerOf(bcy) && mbDecideCd == 0) {
    int px = fcellX(pl.p.x), py = fcellY(pl.p.y);
    int curD = bcx - px; if (curD < 0) curD = -curD;
    int tmp = bcy - py; if (tmp < 0) tmp = -tmp;
    curD += tmp;
    int bestDir = -1, bestD = curD;
    for (int d = 0; d < 4; d++) {
      int nx = bcx + DX[d], ny = bcy + DY[d];
      if (cellSolid(nx, ny) || bombAt(nx, ny)) continue;
      int dd = nx - px; if (dd < 0) dd = -dd;
      int ee = ny - py; if (ee < 0) ee = -ee;
      if (dd + ee < bestD) { bestD = dd + ee; bestDir = d; }
    }
    if (bestDir < 0) {
      for (int d = 0; d < 4; d++)
        if (!cellSolid(bcx + DX[d], bcy + DY[d]) && !bombAt(bcx + DX[d], bcy + DY[d])) {
          bestDir = d; break;
        }
    }
    if (bestDir >= 0) mbDir = bestDir;
    mbDecideCd = 20;
  }
  mbMoveTick++;
  if (mbMoveTick >= 2) {   // 2026-12-04: the eater sped up from
    mbMoveTick = 0;        // 1 px / 3 f to the stripper's 1 px / 2 f
    Pos np = mbP;
    np.x += DX[mbDir]; np.y += DY[mbDir];
    if (!boxCollides(np.x, np.y)) mbP = np;
    else mbDecideCd = 0;
  }
}

// ---------------------------------------------------------- rival (step 5)
void rvBulletHit(void) {
  if (!rvActive) return;
  runStunCount++;
  if (rvStun < 45) rvStun = 45;   // bullets stun him; they never wound
  gd_sfx_seq(SFX_BOSSHIT, 2, 8);
}

void rvBlastHit(void) {
  if (!rvActive || rvHitByBlast) return;
  rvHitByBlast = 1;            // one hit per blast instance (P-05)
  rvHp -= BOMB_ENEMY_DMG; rvFlash = 8;
  gd_sfx_seq(SFX_BOSSHIT, 2, 8);
  dbgLog(75, rvHp, 0);
  if (rvHp <= 0) {
    rvActive = 0;
    medalEvent(3);             // EVENT_RIVAL
    gd_sfx_seq(SFX_BDEATH, 4, 8);   // phase D: N04 boss defeat SE
    gd_sfx_noise(20, 3, 0, 16);
    gd_sfx_sweep(80, 1200, 36, 12);
    musOnBossDown();   // phase D: rival gone -> floor track
  } else if (rvStun < 20) rvStun = 20;
}

// shove an entity's pixel position away from (fx, fy), no damage
static void shoveFrom(int *px, int *py, int fx, int fy) {
  int dx = *px - fx, dy = *py - fy;
  for (int i = 0; i < 6; i++) {
    if (dx > 0 && !boxCollides(*px + 1, *py)) (*px)++;
    else if (dx < 0 && !boxCollides(*px - 1, *py)) (*px)--;
    if (dy > 0 && !boxCollides(*px, *py + 1)) (*py)++;
    else if (dy < 0 && !boxCollides(*px, *py - 1)) (*py)--;
  }
}

void updateRival(void) {
  if (!rvActive) return;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  if (rvFlash > 0) rvFlash--;
  if (rvShoveCd > 0) rvShoveCd--;
  int rcx = fcellX(rvP.x), rcy = fcellY(rvP.y);
  // body shove on contact (no damage -- interference, ruling 3)
  if (rvShoveCd == 0) {
    int ddx = pl.p.x - rvP.x; if (ddx < 0) ddx = -ddx;
    int ddy = pl.p.y - (rvP.y - 8); if (ddy < 0) ddy = -ddy;
    if (ddx < 12 && ddy < 12) {
      shoveFrom(&pl.p.x, &pl.p.y, rvP.x, rvP.y - 8);
      rvShoveCd = 60;
      gd_sfx_seq(SFX_HIT, 1, 8);
      musOnRivalEngage();   // phase D: first interference -> B3
    } else if (ka.down == 0) {
      int kdx = ka.p.x - rvP.x; if (kdx < 0) kdx = -kdx;
      int kdy = ka.p.y - (rvP.y - 8); if (kdy < 0) kdy = -kdy;
      if (kdx < 12 && kdy < 12) {
        shoveFrom(&ka.p.x, &ka.p.y, rvP.x, rvP.y - 8);
        rvShoveCd = 60;
        gd_sfx_seq(SFX_HIT, 1, 8);
        musOnRivalEngage();   // phase D: first interference -> B3
      }
    }
  }
  if (rvStun > 0) { rvStun--; return; }
  // bomb kicks: the same telegraphed form as a kicker enemy's
  if (rvKickCd > 0) rvKickCd--;
  if (rvKickTele > 0) {
    if (--rvKickTele == 0) {
      Bomb *b = &bombs[rvKickIdx];
      if (b->active && b->sdir < 0) {
        int ddx = b->cx - rcx, ddy = b->cy - rcy;
        if ((ddx < 0 ? -ddx : ddx) + (ddy < 0 ? -ddy : ddy) <= 1) {
          kickBomb(b, rvKickDir);
          dbgLog(74, b->cx, b->cy);
        }
      }
      rvKickCd = 150;
    }
    return;   // frozen during the wind-up
  }
  if (rvKickCd == 0) {
    for (int j = 0; j < MAX_BOMBS; j++) {
      if (!bombs[j].active || bombs[j].sdir >= 0) continue;
      int ddx = bombs[j].cx - rcx, ddy = bombs[j].cy - rcy;
      int adx = ddx < 0 ? -ddx : ddx, ady = ddy < 0 ? -ddy : ddy;
      if (adx + ady > 1) continue;
      rvKickTele = 15; rvKickIdx = j;
      musOnRivalEngage();   // phase D: kick telegraph = engagement
      rvKickDir = (adx + ady == 0) ? rvDir :
                  (ddx == 1) ? 0 : (ddx == -1) ? 1 : (ddy == 1) ? 2 : 3;
      break;
    }
    if (rvKickTele > 0) return;
  }
  // movement: hunt the nearest resting bomb (to kick it); with no
  // bomb live, shadow the player -- he is here to get in the way
  if (rvDecideCd > 0) rvDecideCd--;
  if (rvP.x == centerOf(rcx) && rvP.y == centerOf(rcy) && rvDecideCd == 0) {
    int tx = fcellX(pl.p.x), ty = fcellY(pl.p.y), bestBombD = 1 << 30;
    for (int j = 0; j < MAX_BOMBS; j++) {
      if (!bombs[j].active || bombs[j].sdir >= 0) continue;
      int dd = bombs[j].cx - rcx; if (dd < 0) dd = -dd;
      int ee = bombs[j].cy - rcy; if (ee < 0) ee = -ee;
      if (dd + ee < bestBombD) { bestBombD = dd + ee; tx = bombs[j].cx; ty = bombs[j].cy; }
    }
    int curD = rcx - tx; if (curD < 0) curD = -curD;
    int tmp = rcy - ty; if (tmp < 0) tmp = -tmp;
    curD += tmp;
    int bestDir = -1, bestD = curD;
    for (int d = 0; d < 4; d++) {
      int nx = rcx + DX[d], ny = rcy + DY[d];
      if (cellSolid(nx, ny) || bombAt(nx, ny)) continue;
      int dd = nx - tx; if (dd < 0) dd = -dd;
      int ee = ny - ty; if (ee < 0) ee = -ee;
      if (dd + ee < bestD) { bestD = dd + ee; bestDir = d; }
    }
    if (bestDir < 0) {
      for (int d = 0; d < 4; d++)
        if (!cellSolid(rcx + DX[d], rcy + DY[d]) && !bombAt(rcx + DX[d], rcy + DY[d])) {
          bestDir = d; break;
        }
    }
    if (bestDir >= 0) {
      rvDir = bestDir;
      rvFace = rvDir == 0 ? 3 : rvDir == 1 ? 2 : rvDir == 2 ? 0 : 1;
    }
    rvDecideCd = 16;
  }
  rvMoveTick++;
  if (rvMoveTick >= 2) {
    rvMoveTick = 0;
    Pos np = rvP;
    np.x += DX[rvDir]; np.y += DY[rvDir];
    if (!boxCollides(np.x, np.y)) rvP = np;
    else rvDecideCd = 0;
  }
}
