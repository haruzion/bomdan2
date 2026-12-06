// Bomdan 2 -- main build, stage 1 ("nuri-kae" territory painting)
// Original code. Engine pieces reused from gba-dev-kit/lib:
// gd_input (key polling), gd_rng (deterministic RNG), gd_audio (PSG music/SFX).
// Play screen: Mode 0 hardware rendering (BG tilemap + sprites, camera
// scroll). Title / clear / game-over screens: Mode 4 software rendering.
// Japanese UI text is pre-rendered (tools/gen_text.py -> text_data.h).
//
// Based on proto3 (single-floor prototype with audit fixes P-01..P-09).
// Stage 1 goal: the multi-floor skeleton --
//   1. Floor data (layout / enemy count / respawn interval / initial
//      paint) separated into FLOORS[], 3 production-size floors
//   2. Floor transitions: climb the stairs with Karen -> next floor,
//      with every per-floor state fully re-initialised (no carry-over
//      of rate / respawn / Karen path state -- the proto2 retry bug)
//   3. Run flow: title -> F1 -> F2 -> F3 -> clear screen (reached floor
//      + total time) / game over -> title. Player HP carries over
//      between floors (no recovery; provisional, see MAIN_NOTES.md)
//   4. HUD shows the current floor number
#include <gba.h>
#include <gba_compression.h>   // LZ77UnCompWram (P10 stills)
#include <string.h>
#include "gd_input.h"
#include "gd_rng.h"
#include "gd_audio.h"
#include "gen_floor.h"   // phase C-A: stage auto-generation (AUTOGEN_DESIGN.md)
#include "text_data.h"
#include "char_sprites.h"   // hero/Karen 16x32 art (tools/gen_char_sprites.py)
#include "enemy_boss_sprites.h"   // enemy/mid-boss/rival/boss art (tools/gen_enemy_boss_sprites.py)
#include "hourly_sprites.h"   // ruling-43 Gemini hourly material, OBJ (tools/gen_hourly_sprites.py)
#include "punch_sprites.h"    // punch-glove item icon, 4bpp (tools/gen_punch_sprite.py)
#include "sprites_p8.h"       // phase E P8: 4bpp enemy/mid transcodes + route species (tools/gen_p8_sprites.py)
#include "hourly_bg.h"        // ruling-43 Gemini hourly material, BG + palettes
#include "op_stills.h"        // P10: OP/title Mode 4 stills (tools/gen_op_stills.py)
#include "scene_stills.h"     // P10: boss cut-in + ED stills (tools/gen_scene_stills.py)
#include "common.h"
#include "gfx.h"
#include "field.h"
#include "bomb.h"
#include "karen.h"
#include "enemy.h"
#include "route.h"   // phase E P4: branch choice state + accessors
#include "rank.h"    // phase E P4: run rank
#include "louie.h"   // phase E P5: the companion (louie.c)
#include "weapon_gun.h"   // phase E P6: Pico's gun (weapon_gun.c)
#include "bumper.h"       // phase E P7: the 6F bomb-bumper (bumper.c)
#include "hitstop.h"      // 2026-12-03 ruling: kill/block freeze (hitstop.c)
#include "herogun.h"      // 2026-12-04 ruling: the hero's gun (herogun.c)
#include "timer.h"
#include "boss.h"
#include "item.h"
#include "game.h"

static void drawTextImg(int idx, int x, int y, u8 col) {
  const TextImg *t = &TEXT_IMGS[idx];
  int stride = (t->w + 7) / 8;
  for (int r = 0; r < t->h; r++) {
    int py = y + r;
    if (py < 0 || py >= drawClipH) continue;
    const u8 *rowp = t->data + r * stride;
    for (int bx = 0; bx < stride; bx++) {
      u8 bits = rowp[bx];
      if (!bits) continue;   // empty byte: skip 8 pixels at once
      for (int bit = 0; bit < 8; bit++)
        if (bits & (0x80 >> bit)) {
          int px = x + bx * 8 + bit;
          if (px >= 0 && px < drawClipW)
            drawTarget[py * drawStride + px] = col;
        }
    }
  }
}
static void drawTextImgC(int idx, int y, u8 col) {  // centered (screen space only)
  drawTextImg(idx, (SCR_W - TEXT_IMGS[idx].w) / 2, y, col);
}
// centered with a 1 px dark shadow (P10: text over the still art)
static void drawTextImgCS(int idx, int y, u8 col) {
  int x = (SCR_W - TEXT_IMGS[idx].w) / 2;
  drawTextImg(idx, x + 1, y + 1, C_BLACK);
  drawTextImg(idx, x, y, col);
}

Player pl;

// ---- A-press buffer (the B-hold bomb guard that used to sit
// here was abolished as a system by the 2026-12-04 ruling; the
// B button now fires the hero gun, see herogun.c)

static int aBufT = 0;         // frames left in the buffered A press
static int punchCd = 0;       // punch glove: frames until the next punch


int frameCount = 0;
// ruling 43: short-lived paint/strip effect markers (frame-stamped,
// rendered while frameCount - born < ttl; no per-frame mutation)
static u8 sparkFx[8][2]; static int sparkBorn[8]; static int sparkIdx = 0;
static u8 vortFx[4][2]; static int vortBorn[4]; static int vortIdx = 0;
void spawnSparkle(int cx, int cy) {
  sparkFx[sparkIdx][0] = (u8)cx; sparkFx[sparkIdx][1] = (u8)cy;
  sparkBorn[sparkIdx] = frameCount; sparkIdx = (sparkIdx + 1) & 7;
}
void spawnVortex(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return;
  vortFx[vortIdx][0] = (u8)cx; vortFx[vortIdx][1] = (u8)cy;
  vortBorn[vortIdx] = frameCount; vortIdx = (vortIdx + 1) & 3;
}
int karenIdeaT = 0;   // ruling 43: "idea" emote timer after revive
int playFrames = 0;
int msgTimer = 0, msgKind = 0;   // 1 need %, 2 hint, 3 opened, 4 waiting Karen, 5 Karen down
int hintShown = 0;
int firstBombDone = 0;
int stairsOpen = 0, openJingleDone = 0;
int rendezReady = 0;   // stairs open + Karen adjacent: climb is possible

// frame-cost diagnostics (maxima, in VCOUNT lines; budget = 227)
int maxFrameCost = 0, maxUpdCost = 0, maxRenCost = 0, maxKarCost = 0, maxBfsCost = 0;
int bfsRuns = 0;

// box (half=5) vs solid cells: is the box at (x,y) colliding?
int boxCollides(int x, int y) {
  const int h = 5;
  int x0 = fcellX(x - h), x1 = fcellX(x + h);
  int y0 = fcellY(y - h), y1 = fcellY(y + h);
  for (int cy = y0; cy <= y1; cy++)
    for (int cx = x0; cx <= x1; cx++)
      if (cellSolid(cx, cy)) return 1;
  // bombs are solid once you step off them
  for (int i = 0; i < MAX_BOMBS; i++)
    if (bombs[i].active && !bombs[i].passThru) {
      int bx = centerOf(bombs[i].cx), by = centerOf(bombs[i].cy);
      if (x - h < bx + 7 && x + h > bx - 7 && y - h < by + 7 && y + h > by - 7)
        return 1;
    }
  return 0;
}

// ---------------------------------------------------------------- music
// Track/jingle tables are generated by tools/convert_music.py from
// the converted Gemini tracks (see music/PSG_CONVERSION_PLAN.md).
// Phase D full integration (2026-12-04): every floor, scene and
// boss track plus all 9 jingles are wired below. F5D/F6M follow
// the F5/F6 swap ruling (darkness file -> 5F, machine file -> 6F).
// MUS_S2 (opening) and MUS_S5 (Karen ballad) are registered in the
// table but intentionally not wired: their scenes (OP movie,
// story scenes) do not exist yet -- see MAIN_NOTES.md phase D.
#include "music_data.h"

// BGM track for the floor about to be played (0-based floor index).
static int floorTrack(int floor) {
  static const s8 T[NUM_FLOORS] = {
    MUS_F1, MUS_F2, MUS_F3, MUS_F4, MUS_F5D, MUS_F6M, MUS_F7, MUS_B2
  };
  return T[floor];
}

// Boss-music mode while playing: 0 = floor track, 1 = mid-boss,
// 2 = last-boss rage (B2RAGE), 3 = rival (B3). Set through the
// musOn* hooks below (boss.c / karen.c call them, never the music
// state directly); cleared on every floor load.
static int musBossMode = 0;

void musOnMidBossSealed(void) {
  if (musBossMode == 1) return;
  musBossMode = 1;
  gd_mus_play_jingle(JGL_J5, curFloor == 4 ? MUS_B1F5 : MUS_B1);
}
void musOnBossDown(void) {
  if (!musBossMode) return;
  musBossMode = 0;
  gd_mus_play(floorTrack(curFloor));
}
void musOnBossRage3(void) {
  if (musBossMode == 2) return;
  musBossMode = 2;
  gd_mus_play(MUS_B2RAGE);
}
void musOnRivalEngage(void) {
  if (musBossMode == 3) return;
  musBossMode = 3;
  gd_mus_play(MUS_B3);
  cutinRequest(2);   // P10: the rival's intro cut-in rides the
                     // same first-interference moment as B3.
}
void musOnKarenDown(void) {
  gd_mus_play_jingle(JGL_J4A, gd_mus_current());
}
void musOnKarenRevive(void) {
  gd_mus_play_jingle(JGL_J4B, gd_mus_current());
}
void musOnRendezvous(void) {
  gd_mus_play_jingle(JGL_J2B, gd_mus_current());
}


const s16 SFX_OPEN[][2] = { {76,6},{81,6},{88,14} };
const s16 SFX_SHOT[][2] = { {93,3},{100,5} };
const s16 SFX_PLACE[][2] = { {45,4} };
const s16 SFX_HIT[][2] = { {64,4},{57,6} };
// Phase D SE set (2026-12-04), parameterised from the delivered
// WAVs (f0 contour + duration; volumes from the RMS ratios with
// N18 = 68% mapped to vol 12, floor 6 -- see SE_INSPECTION.md).
const s16 SFX_DENY[][2] = { {41,4},{41,6} };              // N08
const s16 SFX_EHIT[][2] = { {73,3},{54,6} };              // N02 enemy hit
const s16 SFX_BOSSHIT[][2] = { {60,4},{43,8} };           // N03 boss hit
const s16 SFX_BDEATH[][2] = { {88,6},{76,6},{64,6},{52,10} }; // N04
const s16 SFX_KHIT[][2] = { {76,4},{72,6} };              // N05 Karen hit
const s16 SFX_KREV[][2] = { {67,4},{71,4},{74,4},{79,8} };   // N06
const s16 SFX_KICK[][2] = { {65,3},{53,4} };              // N10 kick
const s16 SFX_APPEAR[][2] = { {69,3},{76,3},{81,3},{88,6} }; // N12
const s16 SFX_TELE[][2] = { {83,3},{83,3},{83,4} };        // N14 telegraph
const s16 SFX_EAT[][2] = { {74,4},{69,4},{65,6} };         // N15 eat
const s16 SFX_SLEEP[][2] = { {79,8},{74,8},{69,12} };      // N16 sleep
const s16 SFX_REVEAL[][2] = { {57,3},{57,4} };             // N17 reveal
const s16 SFX_BLESS[][2] = { {72,5},{76,5},{79,5},{84,10} }; // N20

// ---------------------------------------------------------------- game setup
// Load floor `idx` and fully (re)initialise every per-floor state.
// keepHp > 0: the player's HP carries over from the previous floor
// (provisional rule: HP carries over, no recovery between floors --
// SPEC V1 does not specify floor-clear recovery; see MAIN_NOTES.md).
// Karen always starts the floor fresh (HP full, not down, on the spawn
// cell): her down/path/flee state is per-floor by definition.
// The P-01/P-04 lesson applies per floor, not just per run: the rate
// cache, Karen's path/flee state and the danger signature must never
// leak from one floor into the next.

// difficulty-scaled behaviour parameters (C3 wires the rest)
int decideCdNow(void) {   // enemy decision cadence: EASY widened
  return difficulty == 0 ? 28 : difficulty == 2 ? 12 : 20;   // 2026-12-04
}
int kickCdNow(void) { return difficulty == 0 ? 240 : difficulty == 2 ? 90 : 120; }

// 2026-12-05 (darkness revamp 2; design by Gemini gemini-4-hydrogen
// via the 2026-12-05 order, audited + integrated here -- see
// MAIN_NOTES): independent one-point switch for two dark-floor
// additions -- (1) defeating the mid-boss lifts the floor's
// darkness for the rest of the floor, (2) once >= half of a room's
// paintable cells (kind 0/3) are painted, the room and its
// connected corridors latch lit. 0 restores the fix4 darkness
// exactly. Render side only; no game logic reads any of this.
// The state lives here (not with DARK_REVAMP at the tile bases)
// because loadFloor / updatePlay below use it and C needs the
// declarations first; the lighting itself is consulted from
// cellLitAt(), which reads only these tables, so cellTileBase
// stays a pure lookup and the renderPlay light-ring diff sees a
// position-independent value (no flicker when the lights move).
static const int DARK_REVAMP2 = 1;
#define DARK_MAX_ROOMS 16            // matches GEN_MAX_AREAS
static u8 darkLitCell[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
static u16 darkBfsQ[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
static u16 roomPaintDenom[DARK_MAX_ROOMS] __attribute__((section(".sbss"), aligned(4)));
static u8 roomLit[DARK_MAX_ROOMS] __attribute__((section(".sbss"), aligned(4)));
static u8 darkCleared = 0;         // mid-boss down: darkness lifted
static u8 prevMbDefeated = 0;      // edge detection for the above
static int lastDarkPaintedNow = -1;   // tally only on paint change
static void buildFieldMap(void);   // defined with the tile code
static void darkMarkLit(int x, int y) {
  if (!darkLitCell[y][x]) {
    darkLitCell[y][x] = 1;
    queueCellDirty(x, y);
  }
}
// Light room r completely, plus the whole connected corridor
// component (area 0xFF, kind 0 -- relay cells included) touching
// it. Corridor seeds are taken from the room's non-wall cells so
// the flood never leaks through a wall into a disconnected pocket.
static void darkLightRoomAndCorridors(int r) {
  int qHead = 0, qTail = 0;
  static const int dx[4] = { 1, -1, 0, 0 };
  static const int dy[4] = { 0, 0, 1, -1 };
  for (int y = 0; y < ROWS; y++) {
    for (int x = 0; x < COLS; x++) {
      if (areaLayer[y][x] == (u8)r) {
        darkMarkLit(x, y);
        u8 k = cellKind[y][x];
        if (k != 1 && k != 2 && k != 5) {
          for (int d = 0; d < 4; d++) {
            int nx = x + dx[d], ny = y + dy[d];
            if (nx >= 0 && nx < COLS && ny >= 0 && ny < ROWS &&
                areaLayer[ny][nx] == 0xFF && cellKind[ny][nx] == 0 &&
                !darkLitCell[ny][nx]) {
              darkMarkLit(nx, ny);
              darkBfsQ[qTail++] = (u16)(ny * COLS + nx);
            }
          }
        }
      }
    }
  }
  while (qHead < qTail) {
    int li = darkBfsQ[qHead++];
    int x = li % COLS, y = li / COLS;
    for (int d = 0; d < 4; d++) {
      int nx = x + dx[d], ny = y + dy[d];
      if (nx >= 0 && nx < COLS && ny >= 0 && ny < ROWS &&
          areaLayer[ny][nx] == 0xFF && cellKind[ny][nx] == 0 &&
          !darkLitCell[ny][nx]) {
        darkMarkLit(nx, ny);
        darkBfsQ[qTail++] = (u16)(ny * COLS + nx);
      }
    }
  }
  // audit safeguard: the dirty queue silently drops entries past
  // 320; if this lighting filled it, some cells may not have been
  // queued -- fall back to a full redraw so the map is exact.
  if (dirtyN >= 320) buildFieldMap();
}

void loadFloor(int idx, int keepHp) {
  hitstopClear();   // a freeze earned on the old floor never leaks in
  musBossMode = 0;  // phase D: boss-music mode is per-floor
  const FloorDef *fd = &FLOORS[idx];
  prepareFloor(idx);   // C-A: fills genMap / placements (generated or fixed)
  totalPaintable = 0;
  stairsX = -1; stairsY = -1;   // the boss floor has no stairs cell
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      char c = genMap[y][x];
      painted[y][x] = 0;
      switch (c) {
        case '#': cellKind[y][x] = 1; break;
        case 'X': cellKind[y][x] = 2; break;
        case 'b': cellKind[y][x] = 3; totalPaintable++; break;
        case 'S': cellKind[y][x] = 4; stairsX = x; stairsY = y; totalPaintable++; break;
        case '~': cellKind[y][x] = 5; break;   // water: never paintable
        case 'P': cellKind[y][x] = 0; spawnX = x; spawnY = y; totalPaintable++; break;
        default:  cellKind[y][x] = 0; totalPaintable++; break;
      }
      convDir[y][x] = genConv[y][x];
      instLayer[y][x] = genInst[y][x];   // P7: installations (6F)
    }
  // initial paint: floor around the spawn (Chebyshev distance <= paintR,
  // with the blessing modifier applied; never below 0)
  int pr = fd->paintR + bless.paint;
  if (pr < 0) pr = 0;
  for (int y = spawnY - pr; y <= spawnY + pr; y++)
    for (int x = spawnX - pr; x <= spawnX + pr; x++)
      if (x >= 0 && y >= 0 && x < COLS && y < ROWS && cellKind[y][x] == 0)
        painted[y][x] = 1;
  // C0: seed the incremental counter with one load-time scan
  paintedNow = 0;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) if (painted[y][x]) paintedNow++;
  paintListReset();    // P0/O1: seed the painted-cell list from the
                       // same painted[][] state (see field.h)
  trapListRebuild();   // P0/O2: seed the trap-cell list from the
                       // trapLayer prepareFloor just filled
  // ruling 43: decoration placement (deterministic per floor layout)
  memset(decoLayer, 0, sizeof(decoLayer));
  decoN = 0;
  for (int i = 0; i < 8; i++) sparkBorn[i] = -1000;
  for (int i = 0; i < 4; i++) vortBorn[i] = -1000;
  karenIdeaT = 0;
  if (idx == 7) {
    // 8F arena: the monopolized-colour throne + crimson carpet
    static const u8 THR[4][2] = { {15, 7}, {16, 7}, {15, 8}, {16, 8} };
    static const u8 CARP[4][2] = { {15, 9}, {16, 9}, {15, 10}, {16, 10} };
    for (int q = 0; q < 4; q++) {
      decoLayer[THR[q][1]][THR[q][0]] = (u8)(3 + q);
      decoCells[decoN][0] = THR[q][0]; decoCells[decoN][1] = THR[q][1]; decoN++;
    }
    for (int q = 0; q < 4; q++) {
      decoLayer[CARP[q][1]][CARP[q][0]] = 7;
      decoCells[decoN][0] = CARP[q][0]; decoCells[decoN][1] = CARP[q][1]; decoN++;
    }
  } else if (idx == 4) {
    // 5F darkness: braziers / glow shrooms on wall-adjacent floor
    // cells, spaced apart, alternating kinds (light objects)
    int placed = 0;
    for (int y = 1; y < ROWS - 1 && placed < 8; y++)
      for (int x = 1; x < COLS - 1 && placed < 8; x++) {
        if (cellKind[y][x] != 0 || trapLayer[y][x] || convDir[y][x] != 0xFF)
          continue;
        if ((x == spawnX && y == spawnY) || (x == stairsX && y == stairsY))
          continue;
        if (!(cellKind[y - 1][x] == 1 || cellKind[y + 1][x] == 1 ||
              cellKind[y][x - 1] == 1 || cellKind[y][x + 1] == 1))
          continue;
        int ok = 1;
        for (int i = 0; i < decoN && ok; i++) {
          int dx = x - decoCells[i][0]; if (dx < 0) dx = -dx;
          int dy = y - decoCells[i][1]; if (dy < 0) dy = -dy;
          if (dx + dy < 5) ok = 0;
        }
        for (int i = 0; i < MAX_ENEMIES && ok; i++)
          if (curEnemyStart[i][0] == x && curEnemyStart[i][1] == y) ok = 0;
        if (!ok) continue;
        decoLayer[y][x] = (u8)((placed & 1) ? 2 : 1);
        decoCells[decoN][0] = (u8)x; decoCells[decoN][1] = (u8)y; decoN++;
        placed++;
      }
  }
  pl.p.x = centerOf(spawnX); pl.p.y = centerOf(spawnY);
  pl.hp = keepHp > 0 ? keepHp : PLAYER_HP;
  pl.invuln = 0; pl.face = 0;
  ka.p.x = pl.p.x; ka.p.y = pl.p.y;   // same cell as player (painted)
  ka.hp = KAREN_HP; ka.down = 0; ka.invuln = 0;
  ka.cooldown = 0; ka.bubble = 0; ka.face = 3;
  // step 3: 5F darkness (render-side only; generation stays PLAIN)
  darkFloor = (idx == 4);
  lastDarkPlCx = spawnX; lastDarkPlCy = spawnY;
  lastDarkKaCx = spawnX; lastDarkKaCy = spawnY; lastDarkKaDown = 0;
  for (int i = 0; i < MAX_ENEMIES; i++) {
    if (i < fd->enemyCount && !(idx == 6 && i == 0)) {
      // (7F slot 0 is the rival's cell -- he replaces that enemy)
      en[i].p.x = centerOf(curEnemyStart[i][0]); en[i].p.y = centerOf(curEnemyStart[i][1]);
      en[i].hp = ENEMY_HP; en[i].alive = 1;
    } else { en[i].alive = 0; en[i].hp = 0; en[i].p.x = 0; en[i].p.y = 0; }
    en[i].type = enemyTypeForSlot(idx, i);
    en[i].kickCd = 0; en[i].kickTele = 0; en[i].kickIdx = -1; en[i].kickDir = 0;
    en[i].stripT = 0;
    en[i].specMode = 0; en[i].specT = 0; en[i].specDir = 0;   // phase E P8
    en[i].stunChain = 0; en[i].bulletGuard = 0; en[i].bulletHits = 0;
    en[i].dir = i % 4; en[i].stun = 0;
    en[i].moveTick = 0; en[i].slide = 0; en[i].flash = 0; en[i].decideCd = i * 4;  // C0: stagger decisions across frames
  }
  // intro front-load (2026-12-03 ruling): on floor 1, enemy 0 --
  // the one the V9 fix-up placed on the frontier ring -- keeps
  // the frontier anchor until Karen's first bullet lands
  // (enemy.c). genIntroLast is prepareFloor's handoff, set only
  // for the generated floor 1 with the feature on, so fixed and
  // fallback floors never arm it.
  if (idx == 0 && genIntroLast) introAnchorArm(&en[0]);
  for (int i = 0; i < MAX_BOMBS; i++) { bombs[i].active = 0; bombs[i].sdir = -1; }
  // phase C5: boss state (F8 only; boss start = enemyStart[0])
  if (fd->boss) {
    bossActive = 1; bossDefeated = 0;
    bossMaxHp = difficulty == 0 ? 6 : difficulty == 2 ? 12 : 8;
    bossHp = bossMaxHp; bossRage = 1;
    bossP.x = centerOf(curEnemyStart[0][0]); bossP.y = centerOf(curEnemyStart[0][1]);
    bossDir = 0; bossMoveTick = 0; bossDecideCd = 0; bossFlash = 0;
    bossStun = 0; bossState = 0; bossStateT = 0; bossAtkCd = 300;
    bossCrush = 0; bossBigAlt = 1; bossSummonAlt = 1; bossHitByBlast = 0;
    bossSumX = -1; bossCutinShown = 0;
  } else bossActive = 0;
  // steps 4/5: mid-bosses on 3F / 5F (at a respawn-candidate cell,
  // spread over the rooms), the rival on 7F (first enemy start cell
  // of the fixed arena; the regular enemies keep the other slots)
  if (idx == 2) mbSpawn(1, curSpawnPts[2][0], curSpawnPts[2][1]);
  else if (idx == 4) mbSpawn(2, curSpawnPts[2][0], curSpawnPts[2][1]);
  else mbActive = 0;
  // 2026-12-04 boss-fight package: on mid-boss floors the stairs
  // are gated by the boss's defeat, not by territory (the stairs
  // check in updatePlay), and the boss's room is a sealable arena
  // when the generator provided one (GenParams.arena). On the
  // fixed / fallback maps there is no room map, so no lock-in --
  // the defeat gate still applies.
  mbGate = (idx == 2 || idx == 4);
  mbDefeated = 0; mbSealed = 0; mbArenaRoom = -1; mbDoorN = 0;
  if (mbGate) mbArenaSetup(curSpawnPts[2][0], curSpawnPts[2][1]);
  if (idx == 6) rvSpawn(curEnemyStart[0][0], curEnemyStart[0][1]);
  else rvActive = 0;
  blast.active = 0; blast.hitMask = 0; bullet.active = 0;
  heroGunFloorReset();   // 2026-12-04: no shot or cooldown leaks
                         // across floors (herogun.c)
  playFrames = 0; msgTimer = 0; msgKind = 0; hintShown = 0; firstBombDone = 0;
  trapCd = 0; plSleepT = 0; trapHintShown = 0;
  karenDownThisFloor = 0; floorOpenFrame = -1;
  // darkness revamp 2: per-floor lighting state + the room tally
  // denominators (prepareFloor has already filled cellKind /
  // areaLayer for this floor; the scan runs once per floor load)
  darkCleared = 0; prevMbDefeated = 0; lastDarkPaintedNow = -1;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) darkLitCell[y][x] = 0;
  for (int r = 0; r < DARK_MAX_ROOMS; r++) {
    roomLit[r] = 0;
    roomPaintDenom[r] = 0;
  }
  if (DARK_REVAMP2 && darkFloor && areaValid) {
    for (int y = 0; y < ROWS; y++) {
      for (int x = 0; x < COLS; x++) {
        u8 a = areaLayer[y][x];
        if (a < DARK_MAX_ROOMS) {
          u8 k = cellKind[y][x];
          if (k == 0 || k == 3) roomPaintDenom[a]++;
        }
      }
    }
  }
  if (medalNewQueue) {   // medal banner at the floor start (phase C4)
    msgKind = 13; msgTimer = 180; medalNewQueue = 0;
  }
  stairsOpen = 0; openJingleDone = 0; rendezReady = 0;
  respawnTimer = respawnFor(idx); pendingSpawnX = -1; pendingSpawnY = -1;
  timerResetFloor(idx);   // phase E P3: arm this floor's time limit
  louieFloorStart(idx);   // phase E P5: rescue / return roll / re-sync
  picoFloorStart(idx);    // phase E P6: Pico waits on 4F (until acquired)
  bumperFloorStart(idx);  // phase E P7: adopt the instLayer pair
  // per-floor reset of every cached / carried-over state (P-01/P-04)
  // ruling 43 items: fresh field per floor; the item stream is
  // re-seeded per (run, floor) like the gameplay stream
  floorItemDrops = 0;
  for (int i = 0; i < MAX_ITEMS; i++) fieldItems[i].active = 0;
  itemRng = (runSeed ^ (0x9E3779B9u + (u32)(idx + 1) * 0x85EBCA6Bu)) | 1u;
  aBufT = 0;
  punchCd = 0;
  rateCache = -1;
  kPathLen = 0; kPathIdx = 0; kTargetX = -1; kTargetY = -1; kRepathCd = 0;
  kFleeing = 0; kFleeX = -1; kFleeY = -1; kFleeSig = -1; kReturnBoost = 0;
  dangerSig = -1; anyDanger = 0;
  dirtyN = 0;
  floorChanged = 1;
  // the camera is snapped onto the player by enterPlay()
}


// Run seed (AUTOGEN_DESIGN.md sec. 9): one seed per run, mixed from
// (a) a persistent run counter in SRAM and (b) the frame count when
// START was pressed on the title screen. The counter + last seed are
// stored in a small SRAM block at offset 6144 (magic "B2S1"; offset
// 4096 belongs to the generation record block below, and the
// AUTOTEST debug log uses offsets < 2860, so nothing collides), so
// a reported layout can be reproduced exactly from (seed, floor).
// AUTOTEST builds keep the historical fixed seed and never touch
// the counter: test runs stay hermetic and deterministic.
#define RUNCTR_OFF 6144
static u32 computeRunSeed(void) {
#ifdef AUTOTEST
  return 0xB0B2D2u;
#else
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  u32 counter = 0;
  if (sram[RUNCTR_OFF + 0] == 'B' && sram[RUNCTR_OFF + 1] == '2' &&
      sram[RUNCTR_OFF + 2] == 'S' && sram[RUNCTR_OFF + 3] == '1')
    counter = (u32)sram[RUNCTR_OFF + 4] | ((u32)sram[RUNCTR_OFF + 5] << 8) |
              ((u32)sram[RUNCTR_OFF + 6] << 16) | ((u32)sram[RUNCTR_OFF + 7] << 24);
  u32 seed = 0xB0B2D2u ^ (counter * 0x9E3779B9u) ^
             ((u32)frameCount * 0x85EBCA6Bu) ^ ((u32)frameCount << 16);
  if (seed == 0) seed = 0xB0B2D2u;
  if (frameCount > 0) {   // a real run start, not the boot-time load
    counter++;
    sram[RUNCTR_OFF + 0] = 'B'; sram[RUNCTR_OFF + 1] = '2';
    sram[RUNCTR_OFF + 2] = 'S'; sram[RUNCTR_OFF + 3] = '1';
    sram[RUNCTR_OFF + 4] = (u8)(counter & 0xFF);
    sram[RUNCTR_OFF + 5] = (u8)((counter >> 8) & 0xFF);
    sram[RUNCTR_OFF + 6] = (u8)((counter >> 16) & 0xFF);
    sram[RUNCTR_OFF + 7] = (u8)((counter >> 24) & 0xFF);
    sram[RUNCTR_OFF + 8] = (u8)(seed & 0xFF);
    sram[RUNCTR_OFF + 9] = (u8)((seed >> 8) & 0xFF);
    sram[RUNCTR_OFF + 10] = (u8)((seed >> 16) & 0xFF);
    sram[RUNCTR_OFF + 11] = (u8)((seed >> 24) & 0xFF);
  }
  return seed;
#endif
}

// ------------------------------------------------- generation records
// SRAM block at offset 4096 in the format defined by the paired-seed
// audit tool (~/workspace/bomdan2/autogen_audit/README.md):
//   +0 u32 magic 'B2GN' (0x4E473242), +4 u32 runSeed,
//   +8 u8 count, +9 u8 version (1), +10 u16 reserved,
//   +12 N x { u8 floor (1-based), u8 tries, u8 fallback, u8 reserved,
//             u32 floorSeed, u32 mapHash }
// mapHash is the BSP-stage hash (see gen_floor.c). The tool's
// `verify-sav` re-derives floorSeed / mapHash from the recorded run
// seed on the host and compares -- that is the connection check for
// the whole seed pipeline. Written in every build (AUTOTEST too:
// the check runs on AUTOTEST .sav files).
#define GENREC_OFF 4096

void genRecordReset(u32 seed) {
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  sram[GENREC_OFF + 0] = 'B'; sram[GENREC_OFF + 1] = '2';
  sram[GENREC_OFF + 2] = 'G'; sram[GENREC_OFF + 3] = 'N';
  sram[GENREC_OFF + 4] = (u8)(seed & 0xFF);
  sram[GENREC_OFF + 5] = (u8)((seed >> 8) & 0xFF);
  sram[GENREC_OFF + 6] = (u8)((seed >> 16) & 0xFF);
  sram[GENREC_OFF + 7] = (u8)((seed >> 24) & 0xFF);
  sram[GENREC_OFF + 8] = 0;   // count
  sram[GENREC_OFF + 9] = 1;   // format version
  sram[GENREC_OFF + 10] = 0; sram[GENREC_OFF + 11] = 0;
}

void genRecordFloor(int idx, int tries, int fallback,
                           u32 floorSeed, u32 mapHash) {
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  int base = GENREC_OFF + 12 + idx * 12;
  sram[base + 0] = (u8)(idx + 1);   // floor, 1-based
  sram[base + 1] = (u8)tries;
  sram[base + 2] = (u8)fallback;
  sram[base + 3] = 0;
  sram[base + 4] = (u8)(floorSeed & 0xFF);
  sram[base + 5] = (u8)((floorSeed >> 8) & 0xFF);
  sram[base + 6] = (u8)((floorSeed >> 16) & 0xFF);
  sram[base + 7] = (u8)((floorSeed >> 24) & 0xFF);
  sram[base + 8] = (u8)(mapHash & 0xFF);
  sram[base + 9] = (u8)((mapHash >> 8) & 0xFF);
  sram[base + 10] = (u8)((mapHash >> 16) & 0xFF);
  sram[base + 11] = (u8)((mapHash >> 24) & 0xFF);
  if (sram[GENREC_OFF + 8] < idx + 1) sram[GENREC_OFF + 8] = (u8)(idx + 1);
}

// Start a fresh run: back to floor 1, cumulative timer and the frame-cost
// diagnostics reset (P-08: diagnostics are per-run, accumulated across
// the floors of one run so the worst frame of the whole run is visible).
// ------------------------------------------------------------- medals (C4)
// Mechanism first (ruling 13): a data-driven definition table, run-
// local counters, and reflection into a persistent SRAM block at
// floor clear / game over / run clear ONLY (never per frame). The 12
// definitions follow DRAFT_PENDING sec. 3 (unapproved draft) as data;
// #9/#10/#11 hang on reserved event ids that the midboss / rival
// content (phase D+) will fire through medalEvent(). The SRAM block
// (offset 6656, magic "B2MD", own version + checksum) can be reset
// independently of the debug log / generation records / run counter.
#define MEDAL_OFF 6656
enum { MK_RATE50, MK_FIRST_CLEAR, MK_CUM_PAINT, MK_RATE100, MK_SPEEDY,
       MK_RUN_NODOWN, MK_NODOWN_FLOORS, MK_CUM_STUN, MK_EVENT, MK_BOSS };
typedef struct { int kind; int param; int nameTxt; int hintTxt; } MedalDef;
static const MedalDef MEDAL_DEFS[12] = {
  { MK_RATE50,        0,     TXT_M1N,  TXT_M1H  },
  { MK_FIRST_CLEAR,   0,     TXT_M2N,  TXT_M2H  },
  { MK_CUM_PAINT,     10000, TXT_M3N,  TXT_M3H  },
  { MK_RATE100,       0,     TXT_M4N,  TXT_M4H  },
  { MK_SPEEDY,        1800,  TXT_M5N,  TXT_M5H  },   // open -> climb within 30 s
  { MK_RUN_NODOWN,    0,     TXT_M6N,  TXT_M6H  },
  { MK_NODOWN_FLOORS, 3,     TXT_M7N,  TXT_M7H  },
  { MK_CUM_STUN,      100,   TXT_M8N,  TXT_M8H  },
  { MK_EVENT,         1,     TXT_M9N,  TXT_M9H  },   // EVENT_MIDBOSS1
  { MK_EVENT,         2,     TXT_M10N, TXT_M10H },   // EVENT_MIDBOSS2
  { MK_EVENT,         3,     TXT_M11N, TXT_M11H },   // EVENT_RIVAL
  { MK_BOSS,          0,     TXT_M12N, TXT_M12H },
};
static u16 medalFlags = 0;        // bit i = medal i owned
static u8  medalDiffMask = 0;     // boss medal: difficulties cleared
static u32 medalCumPaint = 0, medalCumStun = 0;
static u16 medalNoDownFloors = 0;
static u8  medalBestRate[NUM_FLOORS];
static int medalLoaded = 0;

static void medalLoad(void) {
  if (medalLoaded) return;
  medalLoaded = 1;
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  if (sram[MEDAL_OFF + 0] != 'B' || sram[MEDAL_OFF + 1] != '2' ||
      sram[MEDAL_OFF + 2] != 'M' || sram[MEDAL_OFF + 3] != 'D' ||
      sram[MEDAL_OFF + 4] != 1) return;   // no valid block: start empty
  int sum = 0;
  for (int i = 8; i < 30; i++) sum += sram[MEDAL_OFF + i];
  int stored = sram[MEDAL_OFF + 6] | (sram[MEDAL_OFF + 7] << 8);
  if (sum != stored) return;              // corrupt: start empty
  medalFlags = sram[MEDAL_OFF + 8] | (sram[MEDAL_OFF + 9] << 8);
  medalDiffMask = sram[MEDAL_OFF + 10];
  medalCumPaint = sram[MEDAL_OFF + 12] | (sram[MEDAL_OFF + 13] << 8) |
                  (sram[MEDAL_OFF + 14] << 16) | ((u32)sram[MEDAL_OFF + 15] << 24);
  medalCumStun = sram[MEDAL_OFF + 16] | (sram[MEDAL_OFF + 17] << 8) |
                 (sram[MEDAL_OFF + 18] << 16) | ((u32)sram[MEDAL_OFF + 19] << 24);
  medalNoDownFloors = sram[MEDAL_OFF + 20] | (sram[MEDAL_OFF + 21] << 8);
  for (int i = 0; i < NUM_FLOORS; i++) medalBestRate[i] = sram[MEDAL_OFF + 22 + i];
}
static void medalSave(void) {
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  sram[MEDAL_OFF + 8] = (u8)(medalFlags & 0xFF);
  sram[MEDAL_OFF + 9] = (u8)(medalFlags >> 8);
  sram[MEDAL_OFF + 10] = medalDiffMask;
  sram[MEDAL_OFF + 11] = 0;
  sram[MEDAL_OFF + 12] = (u8)(medalCumPaint & 0xFF);
  sram[MEDAL_OFF + 13] = (u8)((medalCumPaint >> 8) & 0xFF);
  sram[MEDAL_OFF + 14] = (u8)((medalCumPaint >> 16) & 0xFF);
  sram[MEDAL_OFF + 15] = (u8)((medalCumPaint >> 24) & 0xFF);
  sram[MEDAL_OFF + 16] = (u8)(medalCumStun & 0xFF);
  sram[MEDAL_OFF + 17] = (u8)((medalCumStun >> 8) & 0xFF);
  sram[MEDAL_OFF + 18] = (u8)((medalCumStun >> 16) & 0xFF);
  sram[MEDAL_OFF + 19] = (u8)((medalCumStun >> 24) & 0xFF);
  sram[MEDAL_OFF + 20] = (u8)(medalNoDownFloors & 0xFF);
  sram[MEDAL_OFF + 21] = (u8)(medalNoDownFloors >> 8);
  for (int i = 0; i < NUM_FLOORS; i++) sram[MEDAL_OFF + 22 + i] = medalBestRate[i];
  int sum = 0;
  for (int i = 8; i < 30; i++) sum += sram[MEDAL_OFF + i];
  sram[MEDAL_OFF + 0] = 'B'; sram[MEDAL_OFF + 1] = '2';
  sram[MEDAL_OFF + 2] = 'M'; sram[MEDAL_OFF + 3] = 'D';
  sram[MEDAL_OFF + 4] = 1; sram[MEDAL_OFF + 5] = 0;
  sram[MEDAL_OFF + 6] = (u8)(sum & 0xFF);
  sram[MEDAL_OFF + 7] = (u8)((sum >> 8) & 0xFF);
}
static int medalCount(void) {
  int n = 0;
  for (int i = 0; i < 12; i++) if (medalFlags & (1 << i)) n++;
  return n;
}
static void medalGrant(int idx) {
  if (medalFlags & (1 << idx)) return;
  medalFlags |= (1 << idx);
  medalNewQueue |= (1 << idx);
  dbgLog(65, idx, 0);
}
// cumulative-threshold medals, re-checked at every reflection point
static void medalEvaluateCumulative(void) {
  for (int i = 0; i < 12; i++) {
    if (medalFlags & (1 << i)) continue;
    const MedalDef *d = &MEDAL_DEFS[i];
    if (d->kind == MK_CUM_PAINT && (int)medalCumPaint >= d->param) medalGrant(i);
    if (d->kind == MK_CUM_STUN && (int)medalCumStun >= d->param) medalGrant(i);
    if (d->kind == MK_NODOWN_FLOORS && (int)medalNoDownFloors >= d->param) medalGrant(i);
  }
}
static void medalReflectCommon(void) {
  medalCumPaint += runPaintCells; runPaintCells = 0;
  medalCumStun += runStunCount; runStunCount = 0;
  if (floorOpenFrame >= 0) medalGrant(0);          // reached 50% once
  medalEvaluateCumulative();
}
static void medalFloorClear(void) {
  int r = ratePercent();
  if (r > medalBestRate[curFloor]) medalBestRate[curFloor] = (u8)r;
  if (!karenDownThisFloor) medalNoDownFloors++;
  if (!(medalFlags & (1 << 1))) medalGrant(1);     // first floor clear
  if (r >= 100) medalGrant(3);                     // full paint clear
  if (floorOpenFrame >= 0 && playFrames - floorOpenFrame <= 1800)
    medalGrant(4);                                 // speedy rendezvous
  medalReflectCommon();
  medalSave();
}
static void medalRunEnd(int cleared) {
  medalReflectCommon();
  if (cleared && !karenDownThisRun) medalGrant(5);   // unbroken run
  medalEvaluateCumulative();
  medalSave();
}

// reserved event hook for the midboss / rival content (phase D+)
void medalEvent(int eventId) {
  for (int i = 0; i < 12; i++)
    if (MEDAL_DEFS[i].kind == MK_EVENT && MEDAL_DEFS[i].param == eventId)
      medalGrant(i);
  medalSave();
}

// boss down (phase C5): the boss medal, framed by difficulty
void medalBossDown(void) {
  medalDiffMask |= (u8)(1 << difficulty);
  medalGrant(11);
}

void resetGame(void) {
  hitstopClear();   // no freeze carries into a fresh run
  runPaintCells = 0; runStunCount = 0; karenDownThisRun = 0;
#if defined(AUTOTEST_EASY) || defined(AUTOTEST_EASYRDV)
  difficulty = 0;   // test variants: force EASY (ruling 14/26 checks)
#endif
  curFloor = 0;
  runFrames = 0;
  medalLoad();    // phase C4: persistent medal block (own checksum)
  blessReset();   // blessings live for one run only (stage 2)
  itemReset();    // items share the run-only contract (ruling 30/43)
  routeResetRun();   // P4: no route effect carries into a new run
  rankReset();       // P4: and no stale grade
  runDamageTaken = 0;
  maxFrameCost = 0; maxUpdCost = 0; maxRenCost = 0; maxKarCost = 0; maxBfsCost = 0;
  bfsRuns = 0;
  runSeed = computeRunSeed();
  gd_rng_seed(runSeed);
  louieResetRun();           // phase E P5: no companion state carries over
  picoResetRun();            // phase E P6: the gun is per-run too
  genRecordReset(runSeed);   // paired-seed audit record block (C-A)
  loadFloor(0, 0);
}

// ---------------------------------------------------------------- debug log (AUTOTEST only, SRAM)
#ifdef AUTOTEST
__attribute__((used)) static const char SAVE_MAGIC[] = "SRAM_V113";
static int dbgIdx = 0;
static int keyIdx = 0;
// Key events (floor snapshots / transitions / blessing / clear / costs)
// are ALSO mirrored into a dedicated SRAM region at offset 2048 (counter
// byte at 2048, entries at 2052). The main ring (256 entries) overflows
// with bot chatter on long multi-floor runs; the key region holds 200
// entries and the key events of a full 8-floor run number ~80.
static int isKeyCause(int cause) {
  return cause == 8 || cause == 9 || cause == 20 || cause == 21 ||
         cause == 22 || (cause >= 40 && cause <= 50) ||
         (cause >= 52 && cause <= 71) ||   // phase C scenario checks
         (cause >= 72 && cause <= 95) ||   // M1-follow scenario checks
         (cause >= 110 && cause <= 117) ||   // phase E P4 route / rank
         (cause >= 118 && cause <= 127) ||   // phase E P5 louie
         (cause >= 128 && cause <= 134) ||   // phase E P6 pico / gun
                                           // (135 = gun fired, ring only:
                                           // too frequent for the key log)
         (cause >= 147 && cause <= 155) ||   // phase E P7 bumper
         (cause >= 156 && cause <= 161) ||   // corridor ruling test
         (cause >= 162 && cause <= 167) ||   // karen bullet retune test
         (cause >= 168 && cause <= 170) ||   // speed unit test
         (cause >= 172 && cause <= 183) ||   // phase E P8 new species
                                           // (171 = an octopus strip:
                                           // ring only -- it can fire
                                           // every 45f in real play and
                                           // would flood the key log)
         cause == 228 || cause == 229 ||   // phase D music audit:
         cause == 230 || cause == 232 ||   // track starts / changes /
                                           // jingle starts (231 step
                                           // ticks stay ring-only)
         (cause >= 235 && cause <= 238);   // P10 cut-in / ED audit
                                           // (233/234 = OP audit,
                                           // ring only: single-run)
}
void dbgLog(int cause, int a, int b) {
  volatile u8 *sram = (volatile u8 *)0x0E000000;
  int base = 16 + (dbgIdx & 255) * 4;
  sram[base + 0] = (u8)((playFrames >> 2) & 0xFF);
  sram[base + 1] = (u8)cause;
  sram[base + 2] = (u8)a;
  sram[base + 3] = (u8)b;
  dbgIdx++;
  sram[0] = (u8)(dbgIdx & 0xFF);
  if (isKeyCause(cause) && keyIdx < 200) {
    int kb = 2052 + keyIdx * 4;
    sram[kb + 0] = (u8)((playFrames >> 2) & 0xFF);
    sram[kb + 1] = (u8)cause;
    sram[kb + 2] = (u8)a;
    sram[kb + 3] = (u8)b;
    keyIdx++;
    sram[2048] = (u8)keyIdx;
  }
}
#else
void dbgLog(int cause, int a, int b) { (void)cause; (void)a; (void)b; }
#endif

int hurtCause = 0;   // 1 blast-instant, 2 blast-linger, 3 contact
                     // 4 trap blast (phase C2)

static int pickupKind = -1;   // item kind behind the pickup banner
                              // (msgKind 15, 2026-12-03 ruling)

int runDamageTaken = 0;   // P4: HP actually lost this run (rank input);
                          // intercepted hits and Karen's damage
                          // never reach the pl.hp-- below

static int deathCause = 0, deathEnemyType = -1, deathBoss = 0;
static int deathMid = 0;   // M1-follow step 4: killed by a mid-boss
static int deathRate = 0, deathKarenDown = 0;

int lastContactType = -1, lastContactBoss = 0;
int lastContactMid = 0;   // M1-follow step 4: mid-boss contact

// ---------------------------------------------------------------- damage
// P1 / DI: the installed damage interceptor (NULL = none; game.h).
static DamageInterceptor damageInterceptor = 0;
void setDamageInterceptor(DamageInterceptor fn) { damageInterceptor = fn; }

void hurtPlayer(int fromX, int fromY) {
  // P1 / DI: an interceptor (Louie's shoulder-block, phase E) may
  // absorb this hit before any of the regular rules run.
  if (damageInterceptor && damageInterceptor(fromX, fromY)) return;
  if (pl.invuln > 0) return;
  // (Two negations used to sit here: the B-hold bomb guard --
  // abolished as a system by the 2026-12-04 ruling -- and the
  // ruling-43 barrier shield item, retired by the 2026-12-03
  // ruling. A hit that reaches this point now always lands.)
  pl.hp--; runDamageTaken++;   // P4: rank counts real HP loss only
  pl.invuln = 90 + bless.invuln;
  if (pl.hp <= 0) {   // ruling 27: remember how this run ended
    deathCause = hurtCause; deathEnemyType = lastContactType;
    deathBoss = lastContactBoss;
    deathMid = lastContactMid;
  }
  dbgLog(hurtCause, pl.hp, (fcellY(pl.p.y) << 4) | fcellX(pl.p.x));
  gd_sfx_sweep(220, 55, 16, 12);
  // knockback away from source
  int dx = pl.p.x - fromX, dy = pl.p.y - fromY;
  for (int i = 0; i < 6; i++) {
    if (dx > 0 && !boxCollides(pl.p.x + 1, pl.p.y)) pl.p.x++;
    if (dx < 0 && !boxCollides(pl.p.x - 1, pl.p.y)) pl.p.x--;
    if (dy > 0 && !boxCollides(pl.p.x, pl.p.y + 1)) pl.p.y++;
    if (dy < 0 && !boxCollides(pl.p.x, pl.p.y - 1)) pl.p.y--;
  }
}

// ---------------------------------------------------------------- update
// Move an entity with axis separation + lane assist. spd in px/frame.
static void moveEntity(Pos *p, int dx, int dy, int spd) {
  // lane assist: when moving horizontally, drift toward the row center
  if (dx != 0) {
    int cy = centerOf(fcellY(p->y));
    if (p->y < cy && !boxCollides(p->x, p->y + 1)) p->y++;
    else if (p->y > cy && !boxCollides(p->x, p->y - 1)) p->y--;
  }
  if (dy != 0) {
    int cx = centerOf(fcellX(p->x));
    if (p->x < cx && !boxCollides(p->x + 1, p->y)) p->x++;
    else if (p->x > cx && !boxCollides(p->x - 1, p->y)) p->x--;
  }
  for (int i = 0; i < spd; i++) {
    if (dx > 0 && !boxCollides(p->x + 1, p->y)) p->x++;
    else if (dx < 0 && !boxCollides(p->x - 1, p->y)) p->x--;
    if (dy > 0 && !boxCollides(p->x, p->y + 1)) p->y++;
    else if (dy < 0 && !boxCollides(p->x, p->y - 1)) p->y--;
  }
}

// P2 kick (ruling 29, Bomdan 1's tryKick ported): while the player
// holds a direction into a resting, solid bomb, kick it that way --
// but only with the kick glove (item kind 6). Bomdan 1's conditions:
// the cell beyond the bomb must be free floor (not solid, no other
// bomb). Ruling 29 originally also required that cell to be
// painted (the slide was paint-bound end to end); the 2026-12-04
// ruling removed the paint bound, so unpainted floor no longer
// blocks either the kick or the slide (see bomb.c). Direction
// uses bomb.c's slide convention: 0 +x, 1 -x, 2 +y, 3 -y.
static void tryPlayerKick(int dx, int dy) {
  int bx = fcellX(pl.p.x) + dx, by = fcellY(pl.p.y) + dy;
  if (bx < 0 || by < 0 || bx >= COLS || by >= ROWS) return;
  for (int i = 0; i < MAX_BOMBS; i++) {
    Bomb *b = &bombs[i];
    if (!b->active || b->cx != bx || b->cy != by) continue;
    if (b->sdir >= 0 || b->passThru) return;   // sliding / not solid yet
    int ax = bx + dx, ay = by + dy;
    if (ax < 0 || ay < 0 || ax >= COLS || ay >= ROWS) return;
    if (cellSolid(ax, ay) || bombAt(ax, ay)) return;
    kickBomb(b, dx > 0 ? 0 : dx < 0 ? 1 : dy > 0 ? 2 : 3);
    gd_sfx_noise(10, 2, 0, 8);
    return;
  }
}

// Punch glove (2026-12-02 ruling, constraints adopted by the
// user): with item kind 7 held, an R press breaks the soft block
// directly ahead (the faced cell). The constraints keep the bomb
// the star of the run: a punched block NEVER drops an item and
// the floor is NOT painted (drops and paint stay the bomb's job),
// and a 30f cooldown after each successful break keeps punching
// from becoming a block-clearing chore. (Kind 7 simply never
// drops if the feature is cut.) Returns 1 when a block actually
// broke, 0 when the press did nothing (cooldown / no soft block
// ahead) -- updatePlayer answers a 0 with the deny blip, so an
// R press is never met with silence (2026-12-03 ruling).
#define PUNCH_CD_F 30
static int tryPunch(void) {
  if (punchCd > 0) return 0;
  static const int FDX[4] = { 0, 0, -1, 1 };   // face: 0 down 1 up 2 left 3 right
  static const int FDY[4] = { 1, -1, 0, 0 };
  int tx = fcellX(pl.p.x) + FDX[pl.face], ty = fcellY(pl.p.y) + FDY[pl.face];
  if (tx < 0 || ty < 0 || tx >= COLS || ty >= ROWS) return 0;
  if (cellKind[ty][tx] != 3) return 0;         // soft blocks only
  cellKind[ty][tx] = 0;                        // NO drop roll, NO paintCell
  queueCellDirty(tx, ty);
  spawnSparkle(tx, ty);
  dangerSig = -1;   // the blast geometry changed under the predictor
  gd_sfx_noise(14, 2, 0, 14);
  punchCd = PUNCH_CD_F;
  dbgLog(141, tx, ty);
  hitstopRequest(HITSTOP_BLOCK_F);   // a break is a break (blast or fist)
  return 1;
}

// Half-pixel remainder for the player's 0.5-unit speed (see the
// movement code in updatePlayer). Plain .bss int, no buffer.
static int playerMoveAcc = 0;

static void updatePlayer(u16 held, u16 pressed) {
  // phase C2: the sleep trap takes all control away until it wears off
  if (plSleepT > 0) { aBufT = 0; return; }
  // B: the hero gun (2026-12-04 ruling). It fires on its own
  // cooldown cadence while B is held, moving or standing; the
  // sleep return above blocks it like every other input. The
  // module is self-contained (herogun.c) and heroGunEnabled is
  // its single off switch.
  heroGunInput(held);
  {
    int dx = 0, dy = 0;
    if (held & KEY_LEFT)  { dx = -1; pl.face = 2; }
    else if (held & KEY_RIGHT) { dx = 1; pl.face = 3; }
    else if (held & KEY_UP)    { dy = -1; pl.face = 1; }
    else if (held & KEY_DOWN)  { dy = 1; pl.face = 0; }
    if (dx || dy) {
      // 2026-12-02 ruling (play-test feedback): player speed in
      // 0.5 px units -- base 2.0, +0.5 per speed item (cap 2, so
      // 2.0 / 2.5 / 3.0), bless.speed in the same unit. The total
      // is kept in half-pixels and the odd half accumulates across
      // frames (2.5 averages out as 2,3,2,3...), so moveEntity and
      // its lane assist keep working in whole pixels exactly as
      // before. playerMoveAcc is reset whenever the player is not
      // moving (the else below), so a fresh press never starts
      // with a pre-charged half step.
      playerMoveAcc += 4 + bless.speed + itemMods.speed;
      int steps = playerMoveAcc >> 1;
      playerMoveAcc &= 1;
      moveEntity(&pl.p, dx, dy, steps);
    } else playerMoveAcc = 0;
    // P2: contact kick (needs the glove; a no-op without it, so the
    // feature is fully disabled by never granting item kind 6)
    if ((dx || dy) && itemMods.kick) tryPlayerKick(dx, dy);
    // punch glove: R breaks the soft block ahead. A press that
    // cannot do anything -- no glove, cooldown running, or no
    // soft block ahead -- gets the shared deny blip instead of
    // silence (2026-12-03 ruling, design review point 3; the
    // same treatment the placement buffer already had).
    if (pressed & KEY_R) {
      if (!itemMods.punch || !tryPunch()) gd_sfx_seq(SFX_DENY, 1, 9);
    }
    // --- placement with a short press buffer ---
    // A bare press used to be a silent no-op whenever placement was
    // momentarily impossible -- most often because the player was
    // still standing on the bomb they had just placed (the same-cell
    // rule), which is exactly the "standing still, A does nothing"
    // feel reported in play tests. A press is now buffered for 12f
    // and retried every frame, so stepping off the bomb (or a slot
    // freeing up) completes it; if the buffer expires unplaced, a
    // dull deny blip says so -- a press is never met with silence.
    if (pressed & KEY_A) aBufT = 12;
    if (aBufT > 0) {
      if (placeBomb()) aBufT = 0;
      else if (--aBufT == 0) gd_sfx_seq(SFX_DENY, 1, 9);
    }
  }
  if (pl.invuln > 0) pl.invuln--;
  if (punchCd > 0) punchCd--;
  // ruling 43 items: stepping onto a field item picks it up
  {
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    for (int i = 0; i < MAX_ITEMS; i++)
      if (fieldItems[i].active && fieldItems[i].cx == pcx && fieldItems[i].cy == pcy) {
        fieldItems[i].active = 0;
        applyItem(fieldItems[i].kind);
        // 2026-12-03 ruling (pickup readability): announce the
        // pickup in the banner -- the item's icon + name for
        // 75f (~1.25 s), non-blocking (msgTimer drives it like
        // every other banner). It only claims the banner when no
        // other timed message is running (or to refresh itself),
        // so it never hides a trap / boss / Karen message; the
        // pickup sound is applyItem's SFX_OPEN.
        if (msgTimer <= 0 || msgKind == 15) {
          msgKind = 15; msgTimer = 75;
          pickupKind = fieldItems[i].kind;
        }
      }
  }
}

static int trapFaintHere(int cx, int cy);

// ------------------------------------------------------------- traps (C2)
// The three Bomdan 1 trap kinds, kept (SPEC 6 / phase-C design notes):
// blast (HP-1), sleep (180 f without
// control), warp (teleport to a floor cell at BFS distance >= 6 over
// passable ground). One-shot each; only the player triggers them.
static void trapWarp(int sx, int sy) {
  for (int i = 0; i < COLS * ROWS; i++) (&bfsDist[0][0])[i] = -1;
  int head = 0, tail = 0;
  bfsDist[sy][sx] = 0; bfsQX[tail] = (u8)sx; bfsQY[tail] = (u8)sy; tail++;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  while (head < tail) {
    int cx = bfsQX[head], cy = bfsQY[head]; head++;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (bfsDist[ny][nx] >= 0 || cellSolid(nx, ny) || bombAt(nx, ny)) continue;
      bfsDist[ny][nx] = (s16)(bfsDist[cy][cx] + 1);
      bfsQX[tail] = (u8)nx; bfsQY[tail] = (u8)ny; tail++;
    }
  }
  bfsVisitN = tail;   // P0/O3: this BFS wrote bfsDist directly (not
                      // via bfsPainted), so hand its visit record to
                      // the epoch clear in bfsPainted (see karen.h)
  // Gemini review 2 point 9b: the old candidate list stopped at the
  // first 64 cells in row-major order, biasing warps toward the top
  // of the map. Reservoir sampling picks uniformly from ALL eligible
  // cells with no list at all.
  int nc = 0, pickX = -1, pickY = -1;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) {
      if (bfsDist[y][x] < 6 || cellKind[y][x] != 0 || trapLayer[y][x]) continue;
      if (x == stairsX && y == stairsY) continue;
      int occ = 0;
      for (int i = 0; i < MAX_ENEMIES; i++)
        if (en[i].alive && fcellX(en[i].p.x) == x && fcellY(en[i].p.y) == y) occ = 1;
      if (occ) continue;
      nc++;
      if ((int)(gd_rnd() % nc) == 0) { pickX = x; pickY = y; }
    }
  if (!nc) return;   // nowhere far enough: the trap fizzles
  pl.p.x = centerOf(pickX); pl.p.y = centerOf(pickY);
  if (pl.invuln < 60) pl.invuln = 60;
  int tx = pl.p.x - SCR_W / 2, ty = pl.p.y - VIEW_H / 2;   // snap camera
  if (tx < 0) tx = 0; if (tx > FIELD_W - SCR_W) tx = FIELD_W - SCR_W;
  if (ty < 0) ty = 0; if (ty > FIELD_H - VIEW_H) ty = FIELD_H - VIEW_H;
  camX = tx & ~3; camY = ty;
  dbgLog(54, pickX, pickY);
}

static void fireTrap(int type, int cx, int cy) {
  if (type == 1) {          // blast
    hurtCause = 4;          // death-info cause: trap (ruling 27)
    hurtPlayer(centerOf(cx), centerOf(cy));
    gd_sfx_noise(12, 2, 0, 14);
  } else if (type == 2) {   // sleep
    plSleepT = 180;
    msgKind = 11; msgTimer = 150;
    gd_sfx_seq(SFX_SLEEP, 3, 6);   // phase D: N16 sleep-trap SE
    dbgLog(53, 1, 0);
  } else if (type == 3) {   // warp
    trapWarp(cx, cy);
    gd_sfx_sweep(200, 1200, 20, 11);
  }
}

// step 3: one conveyor step for a single entity. needPaint (Karen)
// requires her current cell to be painted ground (SPEC sec. 3-2:
// she is carried on painted conveyor cells).
static void conveyorDrift(int *px, int *py, int needPaint) {
  static const int CDX[4] = { 1, -1, 0, 0 }, CDY[4] = { 0, 0, 1, -1 };
  int cx = fcellX(*px), cy = fcellY(*py);
  u8 d = convDir[cy][cx];
  if (d == 0xFF) return;
  if (needPaint && !painted[cy][cx]) return;
  int nx = *px + CDX[d], ny = *py + CDY[d];
  if (!boxCollides(nx, ny)) { *px = nx; *py = ny; }
}

static int updatePlay(u16 held, u16 pressed) {
  playFrames++;
#ifdef AUTOTEST
  if ((playFrames % 600) == 0) {   // periodic position + rate trace
    dbgLog(11, (fcellY(pl.p.y) << 4) | fcellX(pl.p.x),
               (fcellY(ka.p.y) << 4) | fcellX(ka.p.x));
    dbgLog(7, ratePercent(), paintedCount());
  }
#endif
  updatePlayer(held, pressed);
  updateBombs();
  heroGunUpdate();   // 2026-12-04: the hero gun's shot (herogun.c)
  int k0 = costNow();
  updateKaren();
  int kc = costNow() - k0; if (kc < 0) kc += 228;
  if (kc > maxKarCost) maxKarCost = kc;
  updateBullet();
  updateEnemies();
  // step 3 (6F conveyor): belts carry whoever stands on them, 1 px
  // every 2nd frame. Karen is carried only on her own painted
  // ground (SPEC sec. 3-2); big bodies (boss / mid-boss / rival)
  // are too heavy and ignore belts entirely.
  if ((frameCount & 1) == 0) {
    conveyorDrift(&pl.p.x, &pl.p.y, 0);
    conveyorDrift(&ka.p.x, &ka.p.y, 1);
    for (int i = 0; i < MAX_ENEMIES; i++)
      if (en[i].alive && en[i].stun == 0)
        conveyorDrift(&en[i].p.x, &en[i].p.y, 0);
  }
  updateRespawn();
  updateTimer();   // phase E P3: floor time limit (expiry = burst)
  updateLouie(pressed);   // phase E P5: companion tick (no-op while absent)
  updatePico();           // phase E P6: 4F gun event (no-op unless waiting)
  updateBumper();         // phase E P7: 6F launcher cycle (bumper.c)
  if (picoChoicePending()) return 3;   // -> the pierce / rapid choice (state 8)
  if (msgTimer > 0) msgTimer--;
  // phase C2: trap timers + trigger (player's centre cell only)
  if (trapCd > 0) trapCd--;
  if (plSleepT > 0) plSleepT--;
  if (pl.hp > 0 && trapCd == 0) {
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    int t = trapLayer[pcy][pcx];
    if (t) {
      trapLayer[pcy][pcx] = 0;
      trapListRemove(pcx, pcy);   // P0/O2: consumed traps leave the list
      queueCellDirty(pcx, pcy);
      trapCd = 45;
      fireTrap(t, pcx, pcy);
    }
  }
  // 2026-12-01: faint-trap refresh. When the player's room changes
  // (or the player steps to another corridor cell, for the corridor
  // proximity rule), the trap cells' faint state may flip on either
  // side of the move: re-queue every trap cell (at most a dozen).
  {
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    int pa = areaLayer[pcy][pcx];
    if (pa != faintAreaLast ||
        (pa == 0xFF && (pcx != faintCellLastX || pcy != faintCellLastY))) {
      faintAreaLast = pa; faintCellLastX = pcx; faintCellLastY = pcy;
      // P0/O2: iterate the trap-cell list (ascending = the old
      // row-major order, so the dirty queue order is unchanged)
      // instead of scanning all 1024 cells for the <= ~14 traps.
      for (int i = 0; i < trapListN; i++) {
        int x = trapList[i] % COLS, y = trapList[i] / COLS;
        trapFaint[y][x] = trapFaintHere(x, y) ? 1 : 0;
        queueCellDirty(x, y);
      }
    }
  }

  // camera follows the player, clamped to the field
  int tx = pl.p.x - SCR_W / 2;
  int ty = pl.p.y - VIEW_H / 2;
  if (tx < 0) tx = 0; if (tx > FIELD_W - SCR_W) tx = FIELD_W - SCR_W;
  if (ty < 0) ty = 0; if (ty > FIELD_H - VIEW_H) ty = FIELD_H - VIEW_H;
  if (camX < tx) { camX += 6; if (camX > tx) camX = tx; }
  else if (camX > tx) { camX -= 6; if (camX < tx) camX = tx; }
  if (camY < ty) { camY += 6; if (camY > ty) camY = ty; }
  else if (camY > ty) { camY -= 6; if (camY < ty) camY = ty; }
  camX &= ~3;   // keep word-aligned for the fast window copy (<=3px offset)

  // boss floor (phase C5): no stairs -- defeat the boss to clear
  if (FLOORS[curFloor].boss) {
    updateBoss();
    if (pl.hp <= 0) return 2;
    if (bossDefeated) return 1;
    return 0;
  }
  updateMidBoss();   // steps 4/5: no-ops off their floors
  mbArenaUpdate();   // 2026-12-04: arena lock-in (boss.c)
  updateRival();
  // stairs opening: on mid-boss floors (mbGate) the boss's defeat
  // opens the stairs and the territory rule does not apply there
  // (2026-12-04 ruling; painting still feeds the run rank)
  int openNow = mbGate ? mbDefeated
                       : (ratePercent() >= openRateNow());
  if (!stairsOpen && stairsX >= 0 && openNow) {
    stairsOpen = 1; floorOpenFrame = playFrames;
    queueCellDirty(stairsX, stairsY);
    if (!openJingleDone) {
      openJingleDone = 1; msgKind = 3; msgTimer = 180;
      gd_mus_play_jingle(JGL_J2A, floorTrack(curFloor));
    }
  }
  // darkness revamp 2 (dark floors only): the mid-boss's defeat
  // lifts the darkness (full redraw -- the 320-entry dirty queue
  // cannot carry a whole floor), and the per-room paint tally runs
  // only on frames where the painted count changed, walking the
  // painted-cell list rather than the whole map.
  if (DARK_REVAMP2 && darkFloor) {
    int mbNow = mbDefeated ? 1 : 0;
    if (mbNow && !prevMbDefeated && !darkCleared) {
      darkCleared = 1;
      buildFieldMap();
    }
    prevMbDefeated = (u8)mbNow;
    if (areaValid && !darkCleared && paintedNow != lastDarkPaintedNow) {
      lastDarkPaintedNow = paintedNow;
      u16 numer[DARK_MAX_ROOMS];
      for (int r = 0; r < DARK_MAX_ROOMS; r++) numer[r] = 0;
      for (int i = 0; i < paintListN; i++) {
        int li = paintList[i];
        int x = li % COLS, y = li / COLS;
        u8 a = areaLayer[y][x];
        if (a < DARK_MAX_ROOMS) {
          u8 k = cellKind[y][x];
          if (k == 0 || k == 3) numer[a]++;
        }
      }
      for (int r = 0; r < DARK_MAX_ROOMS; r++) {
        if (!roomLit[r] && roomPaintDenom[r] > 0 &&
            (int)numer[r] * 2 >= (int)roomPaintDenom[r]) {
          roomLit[r] = 1;
          darkLightRoomAndCorridors(r);
        }
      }
    }
  }
  // rendezvous state (Sakurai point 3 / SPEC 4-5): stairs glow + HUD
  // change the moment Karen is in climbing position.
  {
    int rr = (stairsOpen && karenAtStairs()) ? 1 : 0;
    if (rr != rendezReady) {
      rendezReady = rr; queueCellDirty(stairsX, stairsY);
      if (rr) musOnRendezvous();   // phase D: J2b rendezvous jingle
    }
  }
  // phase D fallback: on a mid-boss floor without an arena (fixed
  // / fallback maps), the boss track starts the first time the
  // player shares the boss's room instead of at the seal.
  if (mbGate && mbActive && !mbSealed && !musBossMode &&
      areaLayer[fcellY(pl.p.y)][fcellX(pl.p.x)] ==
          areaLayer[fcellY(mbP.y)][fcellX(mbP.x)]) {
    musOnMidBossSealed();
    if (!mbCutinShown) {   // P10: no arena on this map, so the
      mbCutinShown = 1;    // first shared room is the intro (the
      cutinRequest(mbKind == 1 ? 0 : 1);   // seal path in boss.c
    }                        // shares the same once-only flag)
  }
  // standing on the stairs?
  if (fcellX(pl.p.x) == stairsX && fcellY(pl.p.y) == stairsY) {
    if (stairsOpen) {
      if (karenAtStairs()) return 1;                    // climb together
      if (msgTimer == 0) {
        // waiting text distinguishes "on her way" from "no path connects"
        msgKind = karenCanReachStairs() ? 4 : 6;
        msgTimer = 90;
      }
    } else {
      if (msgTimer == 0) { msgKind = 1; msgTimer = 90; }
    }
  }
  if (pl.hp <= 0) return 2;
  return 0;
}


// ---------------------------------------------------------------- rendering
// Play screen: Mode 0 hardware rendering (the GBA-native approach).
//   BG0: field tilemap, 64x64 tiles (512x512 px) -- the 32x32 field
//        fills it exactly; hardware scroll registers do the camera,
//        so there is no per-frame field copy at all.
//   BG1: HUD + banner layer (priority in front).
//   OBJ: player / Karen / enemies / bombs / blasts / arrows as sprites.
// Title / clear / game-over screens keep the Mode 4 software path (fb).
// Field/HUD tiles and the small sprites are generated procedurally at
// init from the same rect art the Mode 4 prototype used. The player and
// Karen use converted 16x32 art from the sprite pipeline instead
// (char_sprites.h, generated by tools/gen_char_sprites.py).

#define BG0_MAP   ((u16 *)0x06008000)
#define BG1_MAP   ((u16 *)0x0600C000)
#define BG0_TILES ((u8 *)0x06000000)
#define BG1_TILES ((u8 *)0x06004000)
#define OBJ_TILES ((u8 *)0x06010000)

static void vramCopy16(const u8 *src, u8 *dst, int bytes) {
  const u16 *s = (const u16 *)src; u16 *d = (u16 *)dst;
  for (int i = 0; i < bytes / 2; i++) d[i] = s[i];
}

// ---- tile generation helpers: draw into an EWRAM work buffer, then split
static u8 tileBuf[16 * 16];       // 16x16 work buffer
static u8 sprBuf[32 * 40];        // 32x40 work buffer for sprite painting

static void useBuf(u8 *buf, int w, int h) {
  drawTarget = buf; drawStride = w; drawClipW = w; drawClipH = h;
}
static void useFb(void) {
  drawTarget = fb; drawStride = SCR_W; drawClipW = SCR_W; drawClipH = SCR_H;
}

// split the 16x16 tileBuf into 4 8x8 tiles and upload at tile index `base`
static void uploadCellTiles(u8 *vram, int base) {
  static const int QX[4] = { 0, 8, 0, 8 }, QY[4] = { 0, 0, 8, 8 };
  u8 tile[64];
  for (int q = 0; q < 4; q++) {
    for (int r = 0; r < 8; r++)
      for (int c = 0; c < 8; c++)
        tile[r * 8 + c] = tileBuf[(QY[q] + r) * 16 + (QX[q] + c)];
    vramCopy16(tile, vram + (base + q) * 64, 64);
  }
}
static void uploadTile8(u8 *vram, int base, const u8 *px8) {
  vramCopy16(px8, vram + base * 64, 64);
}

// Wall autotile (SPEC_V1 sec. 2-4): 16 variants by the 4-neighbour
// wall mask (up=1, right=2, down=4, left=8 -- the bit order of the
// user-shared reference renderer). tileWallMask is set by
// genFieldTiles() before each wall variant is drawn; an exposed edge
// (neighbour is not a wall) gets a light rim + dark seam, so wall
// masses read as one surface with a face toward open floor.
static int tileWallMask = 15;
// M1-follow step 3: variant selectors read by drawTileArt, set by
// genFieldTiles before each variant is drawn (same pattern as
// tileWallMask): tileConvDir >= 0 draws a conveyor arrow for that
// direction on a floor tile; tileDark draws the darkness variant.
static int tileConvDir = -1;
static int tileDark = 0;

// conveyor arrow (drawn in +x form, transformed per direction)
static void drawConvArrow(int dir, u8 col) {
  static const u8 RX[7] = { 2, 10, 10, 10, 10, 10, 10 };
  static const u8 RY[7] = { 7, 4, 5, 6, 7, 9, 10 };
  static const u8 RW[7] = { 8, 2, 3, 4, 5, 4, 3 };
  static const u8 RH[7] = { 2, 1, 1, 1, 2, 1, 1 };
  for (int i = 0; i < 7; i++) {
    int x = RX[i], y = RY[i], w = RW[i], h = RH[i];
    if (dir == 1) { x = 16 - x - w; }
    else if (dir == 2) { int t = x; x = y; y = t; t = w; w = h; h = t; }
    else if (dir == 3) { int nx = 16 - y - h, ny = x, nw = h, nh = w;
                         x = nx; y = ny; w = nw; h = nh; }
    fillRect(x, y, w, h, col);
  }
}

// cell art, drawn at local (0,0) into tileBuf -- same shapes as proto1
static void drawTileArt(int kind, int isPainted, int parity, int open, int arrowPhase, int glow) {
  useBuf(tileBuf, 16, 16);
  for (int i = 0; i < 256; i++) tileBuf[i] = 0;
  if (kind == 5) {           // water (step 3): never painted, waves
    fillRect(0, 0, 16, 16, C_WATER);
    fillRect(2 + parity * 3, 5, 5, 1, C_WATER2);
    fillRect(8 - parity * 2, 11, 5, 1, C_WATER2);
    return;
  }
  if (kind == 0 && tileDark) {   // darkness variant (step 3): the
                                 // painted colour glows faintly
    fillRect(0, 0, 16, 16, isPainted ? C_DARKPNT : C_BLACK);
    if (isPainted) fillRect(0, 0, 16, 1, C_DARK);
    return;
  }
  if (kind == 1) {           // wall (autotile variant tileWallMask)
    int m = tileWallMask;
    fillRect(0, 0, 16, 16, C_WALL);
    if (m == 15) {           // fully buried: the classic brick face
      fillRect(1, 1, 14, 6, C_WALL2);
      fillRect(1, 8, 14, 1, C_DARK);
      fillRect(7, 1, 1, 6, C_DARK);
      return;
    }
    if (!(m & 1)) { fillRect(0, 0, 16, 3, C_WALL2); fillRect(0, 3, 16, 1, C_DARK); }
    if (!(m & 4)) { fillRect(0, 13, 16, 3, C_WALL2); fillRect(0, 12, 16, 1, C_DARK); }
    if (!(m & 8)) { fillRect(0, 0, 3, 16, C_WALL2); fillRect(3, 0, 1, 16, C_DARK); }
    if (!(m & 2)) { fillRect(13, 0, 3, 16, C_WALL2); fillRect(12, 0, 1, 16, C_DARK); }
    return;
  }
  if (kind == 2) {           // hard block
    fillRect(0, 0, 16, 16, C_HARD);
    fillRect(2, 2, 12, 12, C_HARD2);
    fillRect(4, 4, 8, 8, C_HARD);
    return;
  }
  if (isPainted) {
    fillRect(0, 0, 16, 16, C_PAINT);
    if (parity == 0) fillRect(0, 0, 16, 16, C_PAINT2);
    fillRect(0, 0, 16, 1, C_PAINT2);
  } else {
    fillRect(0, 0, 16, 16, parity ? C_FLOOR : C_FLOOR2);
  }
  if (kind == 0 && tileConvDir >= 0)   // conveyor belt (step 3)
    drawConvArrow(tileConvDir, isPainted ? C_BULLET : C_GRAY);
  if (kind == 4) {           // stairs
    if (open) {
      fillRect(1, 1, 14, 14, C_GOLD);
      fillRect(3, 11, 10, 3, C_DARK);
      fillRect(4, 8, 8, 2, C_DARK);
      fillRect(5, 5, 6, 2, C_DARK);
      if (arrowPhase) {
        fillRect(7, 2, 2, 3, C_DARK);
        fillRect(6, 4, 4, 2, C_DARK);
      }
      if (glow) {   // rendezvous ready: bright pulsing frame (SPEC 4-5)
        u8 fc = arrowPhase ? C_WHITE : C_GOLD;
        fillRect(0, 0, 16, 2, fc); fillRect(0, 14, 16, 2, fc);
        fillRect(0, 0, 2, 16, fc); fillRect(14, 0, 2, 16, fc);
      }
    } else {
      fillRect(1, 1, 14, 14, C_GRAY);
      fillRect(3, 11, 10, 3, C_DARK);
      fillRect(4, 8, 8, 2, C_DARK);
      fillRect(5, 5, 6, 2, C_DARK);
      fillRect(4, 3, 8, 2, C_RED);   // closed mark
    }
    return;
  }
  if (kind == 3) {           // soft block (crate)
    fillRect(0, 0, 16, 16, C_SOFT);
    fillRect(1, 1, 14, 14, C_SOFT2);
    fillRect(2, 2, 12, 2, C_SOFT);
    fillRect(2, 12, 12, 2, C_SOFT);
    fillRect(7, 2, 2, 12, C_SOFT);
    return;
  }
}

static int trapBase[3];              // phase C2: revealed-trap tiles by type
static int trapFaintBase[3][2];      // 2026-12-01: faint same-room trap
                                     // tiles [type][floor parity]: the
                                     // trap art dithered 50% with the
                                     // unpainted floor (a ghost image)
static int cellBase[5][2][2];        // [kind][painted][parity] -> BG0 tile base
static int waterBase[2];             // step 3: water tiles by parity
static int instBase[2];              // P7: [0] launcher / [1] bumper pad
                                     // tile bases (6F only; see below)
static void drawDeviceArt(int which);   // P7: defined after genFieldTiles
static int convBase[4][2];           // step 3: [dir][painted] conveyor tiles
static int darkBase[2][2];           // step 3: [painted][parity] darkness tiles
static int darkWallBase = 0, darkHardBase = 0, darkSoftBase = 0;
                                     // 2026-12-05: 5F dim outline tiles
// 2026-12-05 ruling (5F darkness revamp): one-point switch for
// the three render-side changes -- (1) painted cells count as lit
// (restored colour relights its cell, so the visible area grows
// with your paint), (2) Karen's lantern becomes a spotlight disc
// of radius 3 (was a Chebyshev-2 square), (3) unlit walls / hard /
// soft blocks render as dim outlines and field entities are
// culled by the same light rule. 0 restores the pre-ruling
// darkness exactly. Render only; no game logic reads any of this.
static const int DARK_REVAMP = 1;
static int wallBase[16];             // wall autotile variants by 4-neighbour mask
static int stairsBase[2][2];         // [painted][arrowPhase]
static int stairsGlowBase[2][2];     // [painted][phase] rendezvous glow
static int nextBg0Tile = 0;
// ruling 43: deco tile bases (hourly material composites)
static int brazierBase[2][2];        // [painted][flame frame]
static int shroomBase[2][2];         // [painted][glow frame]
static int throneBase[2][4];         // [painted][quadrant]
static int carpetBase = 0;
static int bridgeBase = 0;           // wooden bridge over 1-wide water

static int genCellTiles(int kind, int painted, int parity, int open, int phase, int glow) {
  drawTileArt(kind, painted, parity, open, phase, glow);
  int base = nextBg0Tile;
  uploadCellTiles(BG0_TILES, base);
  nextBg0Tile += 4;
  return base;
}

// ruling 43: upload pre-rendered 16x16 art (hourly_bg.h, tile order)
static int genCellTilesData(const u8 *data) {
  int base = nextBg0Tile;
  vramCopy16(data, BG0_TILES + base * 64, 256);
  nextBg0Tile += 4;
  return base;
}

// 2026-12-05: build a dim-outline variant of a pre-rendered 16x16
// cell at an existing tile base: every non-zero palette index is
// bucketed by its palette luminance into the three dim shades, so
// the art's shading structure survives as a silhouette.
static void genDimCellDataAt(const u8 *data, int base) {
  static u8 buf[256];
  const u16 *pal = (const u16 *)0x05000000;
  for (int i = 0; i < 256; i++) {
    int v = data[i];
    if (!v) { buf[i] = 0; continue; }
    u16 c = pal[v];
    int lum = (int)(c & 31) + (int)((c >> 5) & 31) + (int)((c >> 10) & 31);
    buf[i] = (u8)(lum < 24 ? C_DIM0 : lum < 48 ? C_DIM1 : C_DIM2);
  }
  vramCopy16(buf, BG0_TILES + base * 64, 256);
}

static void genFieldTiles(void) {
  u8 zero[64] = { 0 };
  uploadTile8(BG0_TILES, 0, zero);   // tile 0: black/empty
  nextBg0Tile = 1;
  // ruling 43: floor / hard / soft / trap / stairs / water / conveyor
  // art comes from the adopted hourly material (hourly_bg.h); walls
  // keep the procedural autotile (the material has no autotile set)
  // and darkness keeps its procedural glow tiles.
  {
    static const u8 *const HFLOOR[2][2] = {
      { hourlyFloorTiles_0_0, hourlyFloorTiles_0_1 },
      { hourlyFloorTiles_1_0, hourlyFloorTiles_1_1 } };
    static const u8 *const HTRAP[3] = {
      hourlyTrapTiles_0, hourlyTrapTiles_1, hourlyTrapTiles_2 };
    static const u8 *const HWATER[2] = {
      hourlyWaterTiles_0, hourlyWaterTiles_1 };
    // main.c conveyor dirs: 0 right, 1 left, 2 down, 3 up (the
    // generator's own order is right/left/up/down, hence the swap)
    static const u8 *const HCONV[4][2] = {
      { hourlyConvTiles_0_0_0, hourlyConvTiles_0_1_0 },
      { hourlyConvTiles_1_0_0, hourlyConvTiles_1_1_0 },
      { hourlyConvTiles_3_0_0, hourlyConvTiles_3_1_0 },
      { hourlyConvTiles_2_0_0, hourlyConvTiles_2_1_0 } };
    static const u8 *const HBRAZ[2][2] = {
      { hourlyBrazierTiles_0_0, hourlyBrazierTiles_0_1 },
      { hourlyBrazierTiles_1_0, hourlyBrazierTiles_1_1 } };
    static const u8 *const HSHROOM[2][2] = {
      { hourlyShroomTiles_0_0, hourlyShroomTiles_0_1 },
      { hourlyShroomTiles_1_0, hourlyShroomTiles_1_1 } };
    static const u8 *const HTHRONE[2][4] = {
      { hourlyThroneTiles_0_0, hourlyThroneTiles_0_1,
        hourlyThroneTiles_0_2, hourlyThroneTiles_0_3 },
      { hourlyThroneTiles_1_0, hourlyThroneTiles_1_1,
        hourlyThroneTiles_1_2, hourlyThroneTiles_1_3 } };
    for (int parity = 0; parity < 2; parity++)
      for (int p = 0; p < 2; p++)
        cellBase[0][p][parity] = genCellTilesData(HFLOOR[p][parity]);
    for (int m = 0; m < 16; m++) {
      tileWallMask = m;
      wallBase[m] = genCellTiles(1, 0, 0, 0, 0, 0);
    }
    tileWallMask = 15;
    cellBase[1][0][0] = cellBase[1][0][1] = cellBase[1][1][0] = cellBase[1][1][1] =
      wallBase[15];
    cellBase[2][0][0] = cellBase[2][0][1] = cellBase[2][1][0] = cellBase[2][1][1] =
      genCellTilesData(hourlyHardTiles);
    cellBase[3][0][0] = cellBase[3][0][1] = cellBase[3][1][0] = cellBase[3][1][1] =
      genCellTilesData(hourlyCrateTiles);
    for (int t = 0; t < 3; t++)
      trapBase[t] = genCellTilesData(HTRAP[t]);
    // faint variants: checkerboard-dither the trap art with the
    // unpainted floor art of the same parity -- the trap reads as a
    // ghost under the floor, no extra palette entries needed
    for (int t = 0; t < 3; t++)
      for (int parity = 0; parity < 2; parity++) {
        static u8 blend[256];
        const u8 *ta = HTRAP[t], *fl = HFLOOR[0][parity];
        for (int i = 0; i < 256; i++) {
          int px = i & 15, py = i >> 4;
          blend[i] = ((px + py) & 1) ? ta[i] : fl[i];
        }
        trapFaintBase[t][parity] = genCellTilesData(blend);
      }
    {
      int closed = genCellTilesData(hourlyStairsTiles);
      int open = genCellTilesData(hourlyStairsOpenTiles);
      int glow = genCellTilesData(hourlyStairsGlowTiles);
      for (int p = 0; p < 2; p++) {
        cellBase[4][p][0] = cellBase[4][p][1] = closed;
        stairsBase[p][0] = stairsGlowBase[p][0] = open;
        stairsBase[p][1] = stairsGlowBase[p][1] = glow;
      }
    }
    for (int parity = 0; parity < 2; parity++)
      waterBase[parity] = genCellTilesData(HWATER[parity]);
    for (int d = 0; d < 4; d++)
      for (int p = 0; p < 2; p++)
        convBase[d][p] = genCellTilesData(HCONV[d][p]);
    for (int p = 0; p < 2; p++)
      for (int f = 0; f < 2; f++) {
        brazierBase[p][f] = genCellTilesData(HBRAZ[p][f]);
        shroomBase[p][f] = genCellTilesData(HSHROOM[p][f]);
      }
    for (int p = 0; p < 2; p++)
      for (int q = 0; q < 4; q++)
        throneBase[p][q] = genCellTilesData(HTHRONE[p][q]);
    carpetBase = genCellTilesData(hourlyCarpetTiles);
    bridgeBase = genCellTilesData(hourlyBridgeTiles);
  }
  tileDark = 1;
  for (int p = 0; p < 2; p++)
    for (int parity = 0; parity < 2; parity++)
      darkBase[p][parity] = genCellTiles(0, p, parity, 0, 0, 0);
  tileDark = 0;
  // 2026-12-05 ruling (5F darkness revamp): dim outline variants
  // for walls / hard / soft blocks, generated on 5F only into the
  // throne slots (throneBase[0][0..2]): throne / carpet deco is
  // placed on 8F only, so those tiles are dead on 5F (the same
  // reuse pattern as the P7 device art in the water slots on 6F).
  darkWallBase = darkHardBase = darkSoftBase = 0;
  if (DARK_REVAMP && curFloor == 4) {
    tileWallMask = 15;
    drawTileArt(1, 0, 0, 0, 0, 0);
    for (int i = 0; i < 256; i++) {
      u8 v = tileBuf[i];
      tileBuf[i] = (u8)(v == C_WALL2 ? C_DIM2 : v == C_WALL ? C_DIM1 : C_DIM0);
    }
    uploadCellTiles(BG0_TILES, throneBase[0][0]);
    darkWallBase = throneBase[0][0];
    genDimCellDataAt(hourlyHardTiles, throneBase[0][1]);
    darkHardBase = throneBase[0][1];
    genDimCellDataAt(hourlyCrateTiles, throneBase[0][2]);
    darkSoftBase = throneBase[0][2];
  }
  // P7 (E7): the launcher / bumper art reuses the two water tile
  // slots on 6F ONLY. The BG0 tile budget is exhausted -- the raw
  // count already runs past the 256-tile BG0 area (nextBg0Tile
  // reaches 265; the tail of the darkness set overlaps the BG1
  // area harmlessly because BG1 uses few tiles) -- so appending
  // fresh device tiles would push further into BG1. 6F has no
  // water cells (the CONVEYOR theme never makes kind 5), so its
  // water slots are dead there; on every other floor the water
  // art above stands and instBase is never consulted (instLayer
  // is empty). Provisional procedural art, like Louie's / Pico's /
  // the punch glove's stand-ins; a real art pass re-allocates VRAM.
  if (curFloor == 5) {
    drawDeviceArt(0); uploadCellTiles(BG0_TILES, waterBase[0]);
    instBase[0] = waterBase[0];
    drawDeviceArt(1); uploadCellTiles(BG0_TILES, waterBase[1]);
    instBase[1] = waterBase[1];
  }
}

// P7: provisional device art (see the genFieldTiles note). which:
// 0 = launcher (a floor turret with a gold muzzle), 1 = bumper pad
// (a red-and-gold ring). Drawn over plain floor, unpainted look;
// the painted/unpainted distinction is not carried (provisional).
static void drawDeviceArt(int which) {
  useBuf(tileBuf, 16, 16);
  for (int i = 0; i < 256; i++) tileBuf[i] = 0;
  fillRect(0, 0, 16, 16, C_FLOOR2);
  if (which == 0) {
    fillRect(2, 2, 12, 12, C_DARK);
    fillRect(3, 3, 10, 10, C_GRAY);
    fillRect(5, 5, 6, 6, C_HARD2);
    fillRect(7, 7, 2, 2, C_GOLD);
  } else {
    fillRect(3, 3, 10, 10, C_RED);
    fillRect(5, 5, 6, 6, C_GOLD);
    fillRect(7, 7, 2, 2, C_WHITE);
  }
}

// step 3 (5F darkness): is this cell lit? The player's torch
// lights Chebyshev 4; Karen's lantern lights the cells around her
// (and goes out while she is down). With the 2026-12-05 revamp
// (DARK_REVAMP, declared with the tile bases above) a painted
// cell is lit by its own restored colour, and Karen's light is a
// radius-3 disc; before the revamp she lit a Chebyshev-2 square
// and painted floor only glowed faintly (SPEC sec. 3-2).
static int cellLitAt(int cx, int cy, int pcx, int pcy,
                     int kcx, int kcy, int kDown) {
  // darkness revamp 2: boss-cleared floors and latched rooms /
  // corridors are lit regardless of the light sources' positions
  // (position-independent, so the renderPlay ring diff agrees on
  // both evaluations and lit areas never flicker)
  if (DARK_REVAMP2 &&
      (darkCleared ||
       (cx >= 0 && cx < COLS && cy >= 0 && cy < ROWS && darkLitCell[cy][cx])))
    return 1;
  if (DARK_REVAMP && painted[cy][cx]) return 1;
  int dx = cx - pcx; if (dx < 0) dx = -dx;
  int dy = cy - pcy; if (dy < 0) dy = -dy;
  if ((dx > dy ? dx : dy) <= 4) return 1;
  if (!kDown) {
    dx = cx - kcx; if (dx < 0) dx = -dx;
    dy = cy - kcy; if (dy < 0) dy = -dy;
    if (DARK_REVAMP) { if (dx * dx + dy * dy <= 9) return 1; }
    else if ((dx > dy ? dx : dy) <= 2) return 1;
  }
  return 0;
}
static int cellLit(int cx, int cy) {
  if (!darkFloor) return 1;
  return cellLitAt(cx, cy, fcellX(pl.p.x), fcellY(pl.p.y),
                   fcellX(ka.p.x), fcellY(ka.p.y), ka.down > 0);
}

// 2026-12-05 ruling: field entities follow the same light rule as
// the floor -- an entity standing on an unlit, unpainted cell is
// not drawn (cellLit is 1 on every non-dark floor, so this is a
// no-op everywhere else).
static int entHidden(int cx, int cy) {
  return DARK_REVAMP && !cellLit(cx, cy);
}

// 2026-12-01 trap easing: does the trap at (cx,cy) faint-show for
// the player's current position? Same room (equal non-0xFF area
// ids), or -- corridor traps have no room -- the player on a
// corridor cell within Chebyshev 3 of the trap.
static int trapFaintHere(int cx, int cy) {
  int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
  int pa = areaLayer[pcy][pcx];
  int ta = areaLayer[cy][cx];
  if (ta != 0xFF) return pa == ta;
  if (pa != 0xFF) return 0;
  int dx = cx - pcx; if (dx < 0) dx = -dx;
  int dy = cy - pcy; if (dy < 0) dy = -dy;
  return (dx > dy ? dx : dy) <= 3;
}

static int cellTileBase(int cx, int cy) {
  int kind = cellKind[cy][cx];
  int p = painted[cy][cx] ? 1 : 0;
  // ruling 43: decoration (braziers / shrooms glow through the 5F
  // darkness by design; throne / carpet live on the lit 8F arena)
  {
    int dc = decoLayer[cy][cx];
    if (dc == 1) return brazierBase[p][(frameCount >> 4) & 1];
    if (dc == 2) return shroomBase[p][(frameCount >> 4) & 1];
    if (dc >= 3 && dc <= 6) return throneBase[p][dc - 3];
    if (dc == 7) return carpetBase;
  }
  if (kind == 5) {
    // ruling 43: a 1-cell-wide water gap with floor on both sides
    // reads as a crossing: use the wooden bridge art there
    if (cy > 0 && cy < ROWS - 1 &&
        cellKind[cy - 1][cx] == 0 && cellKind[cy + 1][cx] == 0)
      return bridgeBase;
    return waterBase[(cx + cy) & 1];   // water (step 3)
  }
  if (darkFloor && kind != 4 && !cellLit(cx, cy)) {
    // in the dark: unpainted floor fades to the dark tiles (with
    // the revamp, painted cells count as lit and never reach
    // here); structure keeps a dim outline so the room shape
    // stays readable (2026-12-05 ruling); everything else fades
    // to black (the stairs stay exempt: a gold landmark)
    if (kind == 0) return darkBase[p][(cx + cy) & 1];
    if (DARK_REVAMP) {
      if (kind == 1 && darkWallBase) return darkWallBase;
      if (kind == 2 && darkHardBase) return darkHardBase;
      if (kind == 3 && darkSoftBase) return darkSoftBase;
    }
    return 0;
  }
  if (kind == 1) {           // wall: pick the autotile variant whose
                             // mask matches the wall neighbours (the
                             // map edge counts as wall, like the
                             // reference renderer)
    int m = 0;
    if (cy == 0 || cellKind[cy - 1][cx] == 1) m |= 1;
    if (cx == COLS - 1 || cellKind[cy][cx + 1] == 1) m |= 2;
    if (cy == ROWS - 1 || cellKind[cy + 1][cx] == 1) m |= 4;
    if (cx == 0 || cellKind[cy][cx - 1] == 1) m |= 8;
    return wallBase[m];
  }
  if (kind == 4 && stairsOpen) {
    // ruling 43: open/glow are the material's gold-tinted variants;
    // rendezvous-ready blinks faster (SPEC 4-5 pulse)
    if (rendezReady) return stairsGlowBase[p][(frameCount >> 4) & 1];
    return stairsBase[p][(frameCount >> 5) & 1];
  }
  if (kind == 0 && trapLayer[cy][cx]) {
    if (p) return trapBase[trapLayer[cy][cx] - 1];   // revealed (ruling 7)
    // 2026-12-01: unpainted but same room as the player: faint ghost
    // (trapFaint is a table refreshed by the play update; calling
    // trapFaintHere from here crashed the BLESS long-run on 3F --
    // see MAIN_NOTES -- so cellTileBase must stay a pure lookup)
    if (trapFaint[cy][cx])
      return trapFaintBase[trapLayer[cy][cx] - 1][(cx + cy) & 1];
  }
  if (kind == 0 && instLayer[cy][cx])   // P7: 6F installations
    return instBase[instLayer[cy][cx] - 1];
  if (kind == 0 && convDir[cy][cx] != 0xFF)   // conveyor belt (step 3)
    return convBase[convDir[cy][cx]][p];
  return cellBase[kind][p][(cx + cy) & 1];
}

static void bg0Write(int tx, int ty, u16 e) {
  // 64x64-tile map (32x32 cells at 2x2 tiles each): four screen
  // blocks in a 2x2 arrangement, block = (tx>>5) + ((ty>>5)<<1),
  // 1024 u16 entries per block -- the 4-block addressing of the
  // user-shared reference renderer (shiren_fixed_block_ref/
  // render_bg3_ref.c), generalised from the old 2-block form. (The
  // historical bug here added 2048 entries for the right half and
  // rendered the field's left half black; the display audit's
  // reverse-transitions / keys scenarios cover this function.)
  int block = (tx >> 5) + ((ty >> 5) << 1);
  BG0_MAP[(block << 10) + (ty & 31) * 32 + (tx & 31)] = e;
}
static void writeCellMap(int cx, int cy) {
  int base = cellTileBase(cx, cy);
  int tx = cx * 2, ty = cy * 2;
  bg0Write(tx, ty, base);     bg0Write(tx + 1, ty, base + 1);
  bg0Write(tx, ty + 1, base + 2); bg0Write(tx + 1, ty + 1, base + 3);
}
static void buildFieldMap(void) {
  for (int i = 0; i < 4096; i++) BG0_MAP[i] = 0;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) writeCellMap(x, y);
  dirtyN = 0;
}

// ---- sprites: paint with the Mode 4 entity routines into sprBuf, extract
static int sprHero[3][2], sprKaren[3][2], sprKarenDown, sprEnemy[5][2], sprEnemyF[5], sprBomb, sprBombPulse;
static int sprBullet, sprArrowR, sprArrowD, sprArrowRK, sprArrowDK;
static int sprAlert;        // 16x16 warn marker (ruling 43 material)
static int sprBoss[3];      // dragon art: [0 normal, 1 charge, 2 rage] (flash = palette white-out)
static int sprMid[2][2];    // mid-boss art: [kind][0 normal, 1 action] (flash = palette white-out)
static int sprRival[3][2];  // rival art: [dir][walk]
// ruling 43 material sprite bases
static int sprStreamHorz[2], sprStreamVert[2], sprStreamCenter[2], sprStreamEnd[4];
static int sprRing[2], sprStunStar[2], sprTele[2], sprVortex[2], sprSparkle;
static int sprEmote[8], sprItem[7];
static int sprNewEnemy[3][2];   // stage 3: slime / bat / rock-walker
static int sprLouie[3];      // phase E P5: Louie colours (4bpp tile
                             // numbers in 32-byte units, palette bank 1)
static int sprLouieCloud;    // phase E P5: his rain cloud (same format)
static int sprPunch;         // punch-glove item icon (4bpp, bank 1;
                             // 32-byte units like sprLouie)
static int sprRouteEnemy[4][2];  // phase E P8: route-only species
                             // (4bpp tile32, shared palette on the
                             // rival's bank -- see genSprites)
static int nextObjTile = 0;

static int uploadSpr16(void) {
  // extract the 16x16 box at sprBuf (8,16) and upload as 4 tiles
  // (entity at pixel (24,24) lands at buffer (16,24) with camX=8, camY=24)
  for (int r = 0; r < 16; r++)
    for (int c = 0; c < 16; c++)
      tileBuf[r * 16 + c] = sprBuf[(16 + r) * 32 + (8 + c)];
  int base = nextObjTile;
  uploadCellTiles(OBJ_TILES, base);
  nextObjTile += 4;
  return base;
}
static void sprBegin(void) {
  for (int i = 0; i < 32 * 40; i++) sprBuf[i] = 0;
  useBuf(sprBuf, 32, 40);
  camX = 8; camY = 24;   // entity at pixel (24,24) lands at buffer (16,16)
}
static void sprEnd(void) { camX = 0; camY = 0; }

static void drawBomb(Bomb *b);   // fwd: the bomb painter below is reused

// upload a 32x32 sprite from a 32x32 pixel buffer (1D OBJ mapping:
// tiles consecutive in row-major order over the 4x4 tile grid)
static int uploadSpr32(const u8 *buf) {
  int base = nextObjTile;
  u8 tile[64];
  for (int ty = 0; ty < 4; ty++)
    for (int tx = 0; tx < 4; tx++) {
      for (int r = 0; r < 8; r++)
        for (int c = 0; c < 8; c++)
          tile[r * 8 + c] = buf[(ty * 8 + r) * 32 + tx * 8 + c];
      uploadTile8(OBJ_TILES, nextObjTile++, tile);
    }
  return base;
}
// upload a 16x32 character sprite (8 tiles x 64 bytes, 1D mapping),
// return tile base
static int uploadSprChar(const u8 *tiles) {
  int base = nextObjTile;
  vramCopy16(tiles, OBJ_TILES + base * 64, 16 * 32);
  nextObjTile += 8;
  return base;
}
// upload pre-tiled sprite data (1D OBJ mapping), nTiles 8x8 tiles
static int uploadSprData(const u8 *data, int nTiles) {
  int base = nextObjTile;
  vramCopy16(data, OBJ_TILES + base * 64, nTiles * 64);
  nextObjTile += nTiles;
  return base;
}

// upload one 16x16 4bpp sprite (128 bytes = 4 tiles of 32 bytes);
// returns the tile number in 32-byte units, which is the numbering
// a 4bpp OAM entry uses. Costs 2 of the 64-byte units nextObjTile
// counts. (Only Louie uses this -- see the note in genSprites.)
static int uploadSpr4bpp(const u8 *data) {
  int base32 = nextObjTile * 2;
  vramCopy16(data, OBJ_TILES + nextObjTile * 64, 128);
  nextObjTile += 2;
  return base32;
}

// upload one 32x32 4bpp sprite (512 bytes = 16 tiles of 32 bytes);
// returns the tile number in 32-byte units. Costs 8 of the 64-byte
// units nextObjTile counts. (Phase E P8: the mid-bosses, after
// their lossless 8bpp -> 4bpp transcode in sprites_p8.h.)
static int uploadSpr32_4bpp(const u8 *data) {
  int base32 = nextObjTile * 2;
  vramCopy16(data, OBJ_TILES + nextObjTile * 64, 512);
  nextObjTile += 8;
  return base32;
}

// load a converted sprite's own palette into the OBJ palette at base+idx
static void loadObjPal(int base, const u16 *pal) {
  u16 *opal = (u16 *)0x05000200;
  for (int i = 1; i < 16; i++) opal[base + i] = pal[i];
}

static void genSprites(void) {
  u8 zero[64] = { 0 };
  uploadTile8(OBJ_TILES, 0, zero);
  nextObjTile = 1;
  int saveFrame = frameCount;
  // Player / Karen: converted 16x32 art (decision 20, 2026-11-27:
  // shrunk from 32x64 to 1x2 cells at the user's call). Phase B
  // (2026-11-28): direction + walk-cycle frames, adopted by the user
  // from the Gemini app material (hero sides + all Karen poses) plus
  // the sheet-derived hero front-walk / back poses, unified under one
  // palette per character by tools/prep_char_frames.py. All six frames
  // per character are uploaded once here (floor entry), so the
  // per-frame render cost is only an OAM tile-base choice. Karen's
  // down pose reuses her front stand frame.
  for (int d = 0; d < 3; d++)
    for (int f = 0; f < 2; f++) {
      sprHero[d][f] = uploadSprChar(heroTiles[d * 2 + f]);
      sprKaren[d][f] = uploadSprChar(karenTiles[d * 2 + f]);
    }
  loadObjPal(HERO_PAL_BASE, heroPal);
  sprKarenDown = sprKaren[CHAR_DIR_FRONT][0];
  loadObjPal(KAREN_PAL_BASE, karenPal);
  // Enemies / mid-bosses / rival / boss: adopted Gemini art (rulings
  // 41-42, 2026-11-30), converted by tools/gen_enemy_boss_sprites.py
  // into enemy_boss_sprites.h. All frames are pre-tiled with their
  // own palettes, so floor entry is a straight VRAM copy per frame;
  // the flash / stun enemy variants and the mid-boss flash are
  // derived in the generator (white silhouette / gold stars), not
  // painted at runtime like the provisional art was.
  // phase E P8 tile reclamation: enemy types 0-4 and the mid-bosses
  // are uploaded from the 4bpp transcodes in sprites_p8.h instead
  // of the 8bpp originals. The transcode is lossless (every pixel
  // already lived inside the type's own palette bank; the flash
  // silhouette's absolute C_WHITE becomes bank-relative 15, with
  // enemyPal4's entry 15 set to the same white -- verified by the
  // generator), so the art on screen is unchanged while the cost
  // drops from 124 units to 62. The freed units host the route-only
  // species at the end of this function.
  for (int t = 0; t < 5; t++) {
    loadObjPal(ENEMY_PAL_BASE + 16 * t, enemyPal4[t]);
    for (int f = 0; f < 2; f++)
      sprEnemy[t][f] = uploadSpr4bpp(enemyTiles4[t][f]);
    // ruling 43: the stun tile variants are gone (stun is the shared
    // star overlay sprite now); the flash keeps ONE frame-0 silhouette
    // (a flash lasts 8f, so the frozen walk frame is unmissable)
    sprEnemyF[t] = uploadSpr4bpp(enemyFlash4[t]);
  }
  for (int k = 0; k < 2; k++) {
    loadObjPal(MID_PAL_BASE + 16 * k, midPal[k]);
    sprMid[k][0] = uploadSpr32_4bpp(midTiles4[k][0]);
    sprMid[k][1] = uploadSpr32_4bpp(midTiles4[k][1]);
    // flash is a palette white-out now (the mid-boss is unique on
    // screen, so recolouring its palette cannot hit a bystander)
  }
  for (int d = 0; d < 3; d++)
    for (int f = 0; f < 2; f++)
      sprRival[d][f] = uploadSprChar(rivalTiles[d * 2 + f]);
  loadObjPal(RIVAL_PAL_BASE, rivalPal);
  // phase E P8: the route-only species share ONE palette, loaded
  // over the rival's bank on the two floors where they can appear
  // (4F / 6F). The rival exists only on 7F, and nothing rewrites
  // this bank mid-floor, so the borrow is conflict-free. (The
  // mid-boss banks were the other candidate, but the mid-boss
  // white-out restore writes those back on floor transitions --
  // bank 11 has no such machinery.)
  if (curFloor == 3 || curFloor == 5)
    loadObjPal(RIVAL_PAL_BASE, routeEnemyPal);
  // ruling 43: the boss keeps only its normal + rage palettes. The
  // charge art was re-quantized onto the normal palette (generator),
  // and the flash is a palette white-out of the normal palette. The
  // freed ranges host the item palette (208) and the new-enemy
  // palette (240).
  loadObjPal(BOSS_PAL_BASE, bossPal[0]);
  loadObjPal(BOSS_PAL_BASE + 32, bossPal[2]);
  sprBoss[0] = uploadSprData(bossTiles[0], 16);
  sprBoss[1] = uploadSprData(bossChargeTiles, 16);
  sprBoss[2] = uploadSprData(bossTiles[2], 16);
  loadObjPal(ITEM_PAL_BASE, itemPal);
  loadObjPal(NEWEN_PAL_BASE, newEnemyPal);
  {
    Bomb b; b.active = 1; b.cx = 1; b.cy = 1; b.fuse = 100; b.passThru = 0;
    frameCount = 0;
    sprBegin(); drawBomb(&b); sprBomb = uploadSpr16(); sprEnd();
    b.fuse = 10;
    sprBegin(); drawBomb(&b); sprBombPulse = uploadSpr16(); sprEnd();
  }
  // ruling 43: directional blast streams + effect/marker sprites
  // (SET 06 / 05 / 03 / 08 material, pre-tiled in hourly_sprites.h)
  for (int v = 0; v < 2; v++) {
    sprStreamHorz[v] = uploadSprData(sprStreamHorzTiles[v], 4);
    sprStreamVert[v] = uploadSprData(sprStreamVertTiles[v], 4);
    sprStreamCenter[v] = uploadSprData(sprStreamCenterTiles[v], 4);
    sprRing[v] = uploadSprData(sprRingTiles[v], 4);
    sprStunStar[v] = uploadSprData(sprStunStarTiles[v], 4);
    sprTele[v] = uploadSprData(sprTeleTiles[v], 4);
    sprVortex[v] = uploadSprData(sprVortexTiles[v], 4);
  }
  // P5 VRAM recovery: end[1] is the exact horizontal mirror of
  // end[0] and end[3] the exact vertical mirror of end[2]
  // (byte-verified against hourly_sprites.h), so only two sets are
  // uploaded and renderPlay draws the other two through the OAM
  // flip flags. Frees 8 OBJ tile units for Louie (below).
  sprStreamEnd[0] = uploadSprData(sprStreamEndTiles[0], 4);
  sprStreamEnd[1] = sprStreamEnd[0];
  sprStreamEnd[2] = uploadSprData(sprStreamEndTiles[2], 4);
  sprStreamEnd[3] = sprStreamEnd[2];
  sprSparkle = uploadSprData(sprSparkleTiles[0], 4);
  for (int e = 0; e < 8; e++)
    sprEmote[e] = uploadSprData(sprEmoteTiles[e], 4);
  for (int i = 0; i < 7; i++)
    sprItem[i] = uploadSprData(sprItemTiles[i], 4);
  for (int t = 0; t < 3; t++)
    for (int f = 0; f < 2; f++)
      sprNewEnemy[t][f] = uploadSprData(newEnemyTiles[t][f], 4);
  {   // bullet (8x8)
    u8 t[64] = { 0 };
    useBuf(t, 8, 8);
    fillRect(2, 2, 4, 4, C_BULLET);
    sprBullet = nextObjTile;
    uploadTile8(OBJ_TILES, sprBullet, t);
    nextObjTile += 1;
  }
  // alert marker (16x16, ruling 43 material): Karen is fleeing a
  // predicted blast (SPEC 4-4)
  sprAlert = uploadSprData(sprAlertTiles, 4);
  {   // arrows (8x8): right and down triangles, gold (stairs) + cyan (Karen)
    const u8 acols[2] = { C_GOLD, C_BULLET };
    int *outs[2][2] = { { &sprArrowR, &sprArrowD }, { &sprArrowRK, &sprArrowDK } };
    for (int v = 0; v < 2; v++) {
      u8 t[64] = { 0 };
      useBuf(t, 8, 8);
      fillRect(1, 3, 4, 2, acols[v]); fillRect(5, 2, 1, 4, acols[v]); fillRect(6, 3, 1, 2, acols[v]);
      *outs[v][0] = nextObjTile;
      uploadTile8(OBJ_TILES, nextObjTile, t);
      nextObjTile += 1;
      u8 t2[64] = { 0 };
      useBuf(t2, 8, 8);
      fillRect(3, 1, 2, 4, acols[v]); fillRect(2, 5, 4, 1, acols[v]); fillRect(3, 6, 2, 1, acols[v]);
      *outs[v][1] = nextObjTile;
      uploadTile8(OBJ_TILES, nextObjTile, t2);
      nextObjTile += 1;
    }
  }
  // phase E P5: Louie (3 colours) + his rain cloud. The 256-colour
  // OBJ tile area is otherwise full (510/512 units before P5), so
  // he is drawn as 4bpp sprites on palette bank 1 (the base C_*
  // colours setPalette loads): 2 units per 16x16 frame instead of
  // 4, in the room the stream-end dedup above freed.
  for (int c = 0; c < 3; c++) sprLouie[c] = uploadSpr4bpp(louieSprData(c));
  sprLouieCloud = uploadSpr4bpp(louieCloudData());
  // punch-glove item icon (2026-12-02 ruling): 4bpp like Louie --
  // the 256-colour area has exactly 2 units left after Louie, and
  // this takes them (tile budget now 512/512; any further sprite
  // needs a reclamation like the stream-end dedup first).
  sprPunch = uploadSpr4bpp(punchSprTiles4);
  // phase E P8: the route-only species (SET 11 retake art, 4bpp,
  // one shared palette -- see the borrow in the rival block above).
  // 4 species x 2 frames x 2 units = 16 units, paid for by the
  // enemy / mid-boss 4bpp transcode at the top of this function
  // (freed 62). Tile budget after P8: 466/512.
  for (int t = 0; t < 4; t++)
    for (int f = 0; f < 2; f++)
      sprRouteEnemy[t][f] = uploadSpr4bpp(routeEnemyTiles4[t][f]);
  frameCount = saveFrame;
  useFb();
}

// ---- entity painters (draw into the current drawTarget; used with sprBuf
// ---- during sprite generation, coordinates via scrX/scrY)
static int scrX(int fx) { return fx - camX; }
static int scrY(int fy) { return FIELD_Y + fy - camY; }

// (The player/Karen painters are gone: both characters now use the
// converted 16x32 pipeline art -- see genSprites / char_sprites.h.)

static void drawBomb(Bomb *b) {
  int x = scrX(b->cx * TILE), y = scrY(b->cy * TILE);
  int pulse = (b->fuse < 30) ? ((frameCount & 4) ? 1 : 0) : 0;
  fillRect(x + 3, y + 4, 10, 10, C_BOMB);
  fillRect(x + 2, y + 6, 12, 6, C_BOMB);
  fillRect(x + 5, y + 6, 3, 3, C_BOMB_HI);
  fillRect(x + 7, y + 2, 2, 2, C_GRAY);
  if (pulse) fillRect(x + 3, y + 4, 10, 10, C_RED);
  fillRect(x + 10, y + 1, 2, 2, (frameCount & 8) ? C_GOLD : C_BLAST2); // spark
}

// ---- BG1 (HUD) tiles
static int hTransp, hSolid, hDark, hDigit[13], hHeart, hHeartEmpty, hHeartDress, hHeartDark;
static int hStairsOpen, hStairsClosed, hStairsReady, hGauge[4];   // gauge: 0 track, 1 fill, 2 warn, 3 done
static int hBreak[3];   // ruling 43: boss break-gauge icons (BG1, 16x16)
static int hLblJin, hLblJinW, hLblHpj, hLblHpjW, hLblKhpj, hLblKhpjW;
static int hLblFloor, hLblFloorW;   // "floor" label (row 1) + number digit
// Banner texts are NOT all pre-generated: BG1 has room for 256 tiles and
// the full set would overflow into BG0's map area. Instead a fixed
// 28x2-tile window is reserved and the visible banner's tiles are loaded
// into it on change (loadBannerText).
#define BANNER_COLS 28
static int bannerTileBase = 0;
static int nextBg1Tile = 0;

static int genHudTileSolid(u8 col) {
  u8 t[64];
  for (int i = 0; i < 64; i++) t[i] = col;
  int base = nextBg1Tile++;
  uploadTile8(BG1_TILES, base, t);
  return base;
}

// unpack a pre-rendered text image into BG1 tiles (2 rows tall), returns base
static int genTextTiles(int idx, int *outW, int *outRows) {
  const TextImg *t = &TEXT_IMGS[idx];
  int cols = (t->w + 7) / 8;
  int rows = (t->h + 7) / 8;
  int base = nextBg1Tile;
  u8 tile[64];
  for (int ty = 0; ty < rows; ty++)
    for (int tx = 0; tx < cols; tx++) {
      for (int i = 0; i < 64; i++) tile[i] = C_HUD;
      int stride = (t->w + 7) / 8;
      for (int r = 0; r < 8; r++) {
        int py = ty * 8 + r;
        if (py >= t->h) break;
        for (int c = 0; c < 8; c++) {
          int px = tx * 8 + c;
          if (px >= t->w) break;
          if (t->data[py * stride + (px >> 3)] & (0x80 >> (px & 7)))
            tile[r * 8 + c] = C_TEXT;
        }
      }
      uploadTile8(BG1_TILES, nextBg1Tile++, tile);
    }
  *outW = cols; *outRows = rows;
  return base;
}

static void genHudTiles(void) {
  u8 zero[64] = { 0 };
  uploadTile8(BG1_TILES, 0, zero);
  nextBg1Tile = 1;
  hTransp = 0;
  hSolid = genHudTileSolid(C_HUD);
  hDark = genHudTileSolid(C_DARK);
  {   // digit / symbol tiles: glyph on HUD background
    u8 t[64];
    for (int g = 0; g < 13; g++) {
      for (int i = 0; i < 64; i++) t[i] = C_HUD;
      useBuf(t, 8, 8);
      drawGlyph(1, 0, g, C_TEXT);
      hDigit[g] = nextBg1Tile;
      uploadTile8(BG1_TILES, nextBg1Tile++, t);
    }
    useFb();
  }
  {   // heart tiles (7x5 art on HUD bg)
    u8 t[64];
    const u8 cols[4] = { C_HEART, C_GRAY, C_DRESS, C_DARK };
    int *outs[4] = { &hHeart, &hHeartEmpty, &hHeartDress, &hHeartDark };
    for (int v = 0; v < 4; v++) {
      for (int i = 0; i < 64; i++) t[i] = C_HUD;
      useBuf(t, 8, 8);
      fillRect(1, 1, 2, 2, cols[v]); fillRect(4, 1, 2, 2, cols[v]);
      fillRect(0, 2, 7, 2, cols[v]);
      fillRect(2, 4, 3, 2, cols[v]);
      *outs[v] = nextBg1Tile;
      uploadTile8(BG1_TILES, nextBg1Tile++, t);
    }
    useFb();
  }
  {   // stairs mini icons
    u8 t[64];
    const u8 cols[2] = { C_GOLD, C_GRAY };
    int *outs[2] = { &hStairsOpen, &hStairsClosed };
    for (int v = 0; v < 2; v++) {
      for (int i = 0; i < 64; i++) t[i] = C_HUD;
      useBuf(t, 8, 8);
      fillRect(1, 1, 6, 6, cols[v]);
      fillRect(2, 5, 4, 1, C_DARK);
      fillRect(3, 3, 2, 1, C_DARK);
      *outs[v] = nextBg1Tile;
      uploadTile8(BG1_TILES, nextBg1Tile++, t);
    }
    useFb();
  }
  {   // stairs "ready" icon: gold with a white frame (rendezvous possible)
    u8 t[64];
    for (int i = 0; i < 64; i++) t[i] = C_HUD;
    useBuf(t, 8, 8);
    fillRect(0, 0, 8, 1, C_WHITE); fillRect(0, 7, 8, 1, C_WHITE);
    fillRect(0, 0, 1, 8, C_WHITE); fillRect(7, 0, 1, 8, C_WHITE);
    fillRect(1, 1, 6, 6, C_GOLD);
    fillRect(2, 5, 4, 1, C_DARK);
    fillRect(3, 3, 2, 1, C_DARK);
    hStairsReady = nextBg1Tile;
    uploadTile8(BG1_TILES, nextBg1Tile++, t);
    useFb();
  }
  {   // gauge tiles (ruling 43: SET 03 territory-gauge art slices;
      // state 2 is the same art on the red-shifted palette, state 3
      // is the rainbow "goal clear" art shown once the stairs open)
    static const u8 *const HG[4] = {
      hourlyGaugeTiles_0, hourlyGaugeTiles_1,
      hourlyGaugeTiles_2, hourlyGaugeTiles_3 };
    for (int v = 0; v < 4; v++) {
      hGauge[v] = nextBg1Tile;
      uploadTile8(BG1_TILES, nextBg1Tile++, HG[v]);
    }
  }
  {   // boss break-gauge icons (16x16 = 4 BG1 tiles each)
    static const u8 *const HB[3] = {
      hourlyBreakTiles_0, hourlyBreakTiles_1, hourlyBreakTiles_2 };
    for (int v = 0; v < 3; v++) {
      hBreak[v] = nextBg1Tile;
      for (int q = 0; q < 4; q++)
        uploadTile8(BG1_TILES, nextBg1Tile++, HB[v] + q * 64);
    }
  }
  int dummy;
  hLblJin = genTextTiles(TXT_JIN, &hLblJinW, &dummy);
  hLblHpj = genTextTiles(TXT_HPJ, &hLblHpjW, &dummy);
  hLblKhpj = genTextTiles(TXT_KHPJ, &hLblKhpjW, &dummy);
  hLblFloor = genTextTiles(TXT_FLOORJ, &hLblFloorW, &dummy);   // 1 tile row tall
  bannerTileBase = nextBg1Tile;
  nextBg1Tile += BANNER_COLS * 2;   // reserved window for the live banner
}

static void bg1Write(int tx, int ty, u16 e);   // fwd (defined below)

// Load one pre-rendered text into the banner tile window at grid column
// `goff` (row-major, BANNER_COLS wide). Returns the text's width in tiles.
static int loadBannerText(int idx, int goff) {
  const TextImg *t = &TEXT_IMGS[idx];
  int cols = (t->w + 7) / 8;
  int rows = (t->h + 7) / 8;
  int stride = (t->w + 7) / 8;
  u8 tile[64];
  for (int ty = 0; ty < rows; ty++)
    for (int tx = 0; tx < cols; tx++) {
      for (int i = 0; i < 64; i++) tile[i] = C_HUD;
      for (int r = 0; r < 8; r++) {
        int py = ty * 8 + r;
        if (py >= t->h) break;
        for (int c = 0; c < 8; c++) {
          int px = tx * 8 + c;
          if (px >= t->w) break;
          if (t->data[py * stride + (px >> 3)] & (0x80 >> (px & 7)))
            tile[r * 8 + c] = C_TEXT;
        }
      }
      uploadTile8(BG1_TILES, bannerTileBase + ty * BANNER_COLS + goff + tx, tile);
    }
  return cols;
}
static int bannerTextCols(int idx) { return (TEXT_IMGS[idx].w + 7) / 8; }
static int bannerTextRows(int idx) { return (TEXT_IMGS[idx].h + 7) / 8; }
// write a loaded banner text (at grid column goff) into the BG1 map
static void bannerMapWrite(int idx, int goff) {
  int cols = bannerTextCols(idx), rows = bannerTextRows(idx);
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++)
      bg1Write(1 + goff + c, 17 + r, bannerTileBase + r * BANNER_COLS + goff + c);
}

// ---- BG1 map helpers
static void bg1Write(int tx, int ty, u16 e) { BG1_MAP[ty * 32 + tx] = e; }
static void bg1WriteTiles(int base, int cols, int rows, int tx0, int ty0) {
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++)
      bg1Write(tx0 + c, ty0 + r, base + r * cols + c);
}

static void buildHudStatic(void) {
  for (int i = 0; i < 1024; i++) BG1_MAP[i] = hTransp;
  // HUD band: rows 0-1 solid, row 2 = gauge row (written dynamically)
  for (int tx = 0; tx < 30; tx++) {
    bg1Write(tx, 0, hSolid);
    bg1Write(tx, 1, hSolid);
    bg1Write(tx, 2, hGauge[0]);
  }
  bg1WriteTiles(hLblJin, hLblJinW, 2, 0, 0);
  bg1WriteTiles(hLblHpj, hLblHpjW, 2, 10, 0);
  bg1WriteTiles(hLblKhpj, hLblKhpjW, 2, 22, 0);
  // current floor: label on row 1 under the rate digits; the number
  // itself is written by hudUpdate() next to it (col 3 + label width)
  bg1WriteTiles(hLblFloor, hLblFloorW, 1, 3, 1);
}

// dynamic HUD state (rewritten only on change)
static int lastRate = -1, lastPlHp = -1, lastKaHp = -1, lastKaDown = -1;
static int lastStairsOpen = -1, lastGaugeFill = -1, lastGaugeCol = -1;
static int lastBreakHud = -1;   // ruling 43: shown break-gauge state
static int lastBanner = -1, lastBannerNeed = -1, lastRespSec = -2;
static int lastPickupKind = -1;  // pickup kind the banner currently shows
static int lastTimerSec = -2;   // phase E P3: floor-limit readout
static int lastFloor = -1;

static void hudUpdate(void) {
  int r = ratePercent();
  if (r != lastRate) {
    lastRate = r;
    // digits at tile cols 3.. : value then %
    int vals[3]; int n = 0;
    if (r >= 100) { vals[n++] = r / 100; vals[n++] = (r / 10) % 10; vals[n++] = r % 10; }
    else if (r >= 10) { vals[n++] = r / 10; vals[n++] = r % 10; }
    else vals[n++] = r;
    int tx = 3;
    for (int i = 0; i < n; i++) bg1Write(tx++, 0, hDigit[vals[i]]);
    bg1Write(tx++, 0, hDigit[10]);   // %
    while (tx < 7) bg1Write(tx++, 0, hSolid);
  }
  // current floor number (row 1, right after the "floor" label)
  if (curFloor != lastFloor) {
    lastFloor = curFloor;
    bg1Write(3 + hLblFloorW, 1, hDigit[curFloor + 1]);
  }
  // stairs icon: 0 closed, 1 open, 2/3 open + rendezvous ready (blinking)
  int iconState = !stairsOpen ? 0 :
                  rendezReady ? 2 + ((frameCount >> 4) & 1) : 1;
  if (iconState != lastStairsOpen) {
    lastStairsOpen = iconState;
    bg1Write(8, 0, iconState == 0 ? hStairsClosed :
                   iconState == 1 ? hStairsOpen : hStairsReady);
  }
  if (pl.hp != lastPlHp) {
    lastPlHp = pl.hp;
    for (int i = 0; i < PLAYER_HP; i++)
      bg1Write(17 + i, 0, i < pl.hp ? hHeart : hHeartEmpty);
  }
  int kaDownNow = ka.down > 0 ? 1 : 0;
  if (ka.hp != lastKaHp || kaDownNow != lastKaDown) {
    lastKaHp = ka.hp; lastKaDown = kaDownNow;
    for (int i = 0; i < KAREN_HP; i++)
      bg1Write(26 + i, 0, kaDownNow ? hHeartDark : (i < ka.hp ? hHeartDress : hHeartEmpty));
  }
  // respawn gauge (row 2): filled columns + colour. While the
  // mid-boss arena is sealed, reinforcements are stopped anyway,
  // so the row doubles as the boss's break gauge (2026-12-04:
  // the fight's HP must be readable on screen).
  int fill, col;
  int rf = respawnFor(curFloor);
  if (mbSealed && mbActive) {
    fill = mbMaxHp > 0 ? mbHp * 30 / mbMaxHp : 0; col = 2;
  }
  else if (stairsOpen) { fill = 30; col = 3; }
  else if (rf <= 0) { fill = 0; col = 1; }   // boss floor: no reinforcements
  else {
    fill = (rf - respawnTimer) * 30 / rf;
    col = pendingSpawnX >= 0 ? 2 : 1;
  }
  if (fill != lastGaugeFill || col != lastGaugeCol) {
    lastGaugeFill = fill; lastGaugeCol = col;
    for (int tx = 0; tx < 30; tx++)
      bg1Write(tx, 2, tx < fill ? hGauge[col] : hGauge[0]);
  }
  // ruling 43: boss break gauge (cols 20-21, rows 0-1) while a boss
  // or mid-boss telegraph is live; it borrows the respawn-seconds
  // cells, which are restored when the telegraph ends
  int breakShow = -1;
  if (bossActive && !bossDefeated && bossState == 1) breakShow = bossCrush;
  else if (mbActive && mbState == 1) breakShow = mbCrush;
  if (breakShow > 2) breakShow = 2;
  if (breakShow != lastBreakHud) {
    if (lastBreakHud >= 0 && breakShow < 0) {
      bg1Write(20, 0, hSolid); bg1Write(21, 0, hSolid);
      bg1Write(20, 1, hSolid); bg1Write(21, 1, hSolid);
      lastRespSec = -2;   // force the seconds to redraw below
    }
    lastBreakHud = breakShow;
    if (breakShow >= 0) {
      bg1Write(20, 0, hBreak[breakShow]);
      bg1Write(21, 0, hBreak[breakShow] + 1);
      bg1Write(20, 1, hBreak[breakShow] + 2);
      bg1Write(21, 1, hBreak[breakShow] + 3);
    }
  }
  // P-06: respawn countdown in seconds (row 1, cols 20-21)
  int respSec = (stairsOpen || rf <= 0) ? -1 : (respawnTimer + 59) / 60;
  if (breakShow < 0 && respSec != lastRespSec) {
    lastRespSec = respSec;
    if (respSec < 0) { bg1Write(20, 1, hSolid); bg1Write(21, 1, hSolid); }
    else {
      bg1Write(20, 1, hDigit[respSec / 10]);
      bg1Write(21, 1, hDigit[respSec % 10]);
    }
  }
  // P3: floor time limit -- remaining seconds, 3 digits (row 1,
  // cols 17-19: the only free HUD cells, between the HP label and
  // the respawn seconds at 20-21). Same change-only digit-tile
  // pattern as the respawn countdown above; blank on limit-less
  // floors (boss floor). The countdown itself is the warning: the
  // burst lands the moment it reaches 0.
  // Staging (2026-12-03 ruling): the readout is fed by
  // timerHudSecondsLeft(), so the cells stay blank until the final
  // TIMER_HUD_SHOW_SEC seconds -- the respawn countdown above is
  // the one always-on clock.
  int tSec = timerHudSecondsLeft();
  if (tSec != lastTimerSec) {
    lastTimerSec = tSec;
    if (tSec < 0) {
      bg1Write(17, 1, hSolid); bg1Write(18, 1, hSolid); bg1Write(19, 1, hSolid);
    } else {
      if (tSec > 999) tSec = 999;
      bg1Write(17, 1, hDigit[tSec / 100]);
      bg1Write(18, 1, hDigit[(tSec / 10) % 10]);
      bg1Write(19, 1, hDigit[tSec % 10]);
    }
  }
  // (HUD row 1 cols 26-29 used to be the guard gauge; the guard
  // system was abolished by the 2026-12-04 ruling, so the cells
  // simply stay blank now.)
  // banner (rows 17-18): prompt until first bomb, else timed messages,
  // else the persistent rendezvous / reinforcement-stop states
  int banner = 0, need = 0;   // 0 none, else msgKind, 7 ready, 8 stop, 9 prompt
  if (!firstBombDone) banner = 9;
  else if (msgTimer > 0) { banner = msgKind; need = openRateNow() - r; if (need < 1) need = 1; }
  else if (rendezReady) banner = 7;    // "kaidan ikeru!"
  else if (stairsOpen) banner = 8;     // "zouin stop"
  if (banner != lastBanner || (banner == 1 && need != lastBannerNeed) ||
      (banner == 15 && pickupKind != lastPickupKind)) {
    lastBanner = banner; lastBannerNeed = need; lastPickupKind = pickupKind;
    for (int ty = 17; ty <= 18; ty++)
      for (int tx = 0; tx < 30; tx++)
        bg1Write(tx, ty, ty == 17 && (tx == 0 || tx == 29) ? hDark : hTransp);
    if (banner == 0) return;
    for (int ty = 17; ty <= 18; ty++)
      for (int tx = 1; tx < 29; tx++) bg1Write(tx, ty, hSolid);
    if (banner == 9) {
      int g = (BANNER_COLS - bannerTextCols(TXT_PROMPT1)) / 2;
      loadBannerText(TXT_PROMPT1, g);
      bannerMapWrite(TXT_PROMPT1, g);
    } else if (banner == 15) {
      // pickup banner: the item's name, left-shifted to make room
      // for its icon sprite at the banner's left end (renderPlay
      // pushes it at priority 0 while msgKind 15 is up)
      static const int ITM_TXT[8] = { TXT_ITM0, TXT_ITM1, TXT_ITM2, TXT_ITM3,
                                      TXT_ITM4, -1,     TXT_ITM6, TXT_ITM7 };
      int idx = (pickupKind >= 0 && pickupKind < 8) ? ITM_TXT[pickupKind] : -1;
      if (idx >= 0) { loadBannerText(idx, 3); bannerMapWrite(idx, 3); }
    } else if (banner == 1) {
      int atoCols = loadBannerText(TXT_ATO, 2);
      bannerMapWrite(TXT_ATO, 2);
      int tx = 1 + 2 + atoCols;   // map column just after "ato"
      int ndig = 1;
      if (need >= 10) { bg1Write(tx++, 17, hDigit[need / 10]); bg1Write(tx++, 17, hDigit[need % 10]); ndig = 2; }
      else bg1Write(tx++, 17, hDigit[need]);
      int g = 2 + atoCols + ndig;
      loadBannerText(TXT_DEHIRAKU, g);
      bannerMapWrite(TXT_DEHIRAKU, g);
    } else {
      int idx = banner == 2 ? TXT_HINTKAREN : banner == 3 ? TXT_HIRAKU :
                banner == 4 ? TXT_WAITKAREN : banner == 5 ? TXT_KDOWN :
                banner == 6 ? TXT_WAITNO : banner == 7 ? TXT_IKERU :
                banner == 10 ? TXT_TRAPHINT : banner == 11 ? TXT_SLEEPJ :
                banner == 12 ? TXT_BOSSANGER : banner == 13 ? TXT_MEDALGET :
                banner == 14 ? TXT_KAREVIVE :
                banner == 16 ? (mbKind == 1 ? TXT_MB1NAME : TXT_MB2NAME) :
                TXT_STOPJ;
      int g = (BANNER_COLS - bannerTextCols(idx)) / 2;
      loadBannerText(idx, g);
      bannerMapWrite(idx, g);
    }
  }
}

// ---- OAM assembly + per-frame play-screen application
typedef struct { u16 a0, a1, a2, fill; } OamEnt;
static OamEnt oamShadow[128];
static int oamN = 0;

static void oamClear(void) {
  for (int i = 0; i < 128; i++) { oamShadow[i].a0 = 0x0200; oamShadow[i].a1 = 0; oamShadow[i].a2 = 0; oamShadow[i].fill = 0; }
  oamN = 0;
}
// 16x16 (size=1) or 8x8 (size=0) sprite; tileBase in 64-byte tile units.
// Screen-space position; caller handles visibility.
static void oamPush(int sx, int sy, int tileBase, int size, int hflip, int vflip) {
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)((sy & 0xFF) | 0x2000);                    // 256-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (size << 14) | (hflip ? 0x1000 : 0) | (vflip ? 0x2000 : 0));
  o->a2 = (u16)((tileBase * 2) | (1 << 10));              // priority 1 (behind BG1 HUD)
  o->fill = 0;
}
// P-09: partial-visibility clipping. A sprite is hidden only when it is
// fully off screen; while it straddles an edge the hardware clips it, so
// entities slide in/out smoothly instead of popping in at the left/top
// edge. Negative coordinates work because oamPush masks X to 9 bits and
// Y to 8 bits (GBA interprets X 496..511 as -16..-1, Y 240..255 likewise).
static int spr16Visible(int sx, int sy) {
  return sx > -16 && sx < SCR_W && sy > -16 && sy < SCR_H;
}
static int spr8Visible(int sx, int sy) {
  return sx > -8 && sx < SCR_W && sy > -8 && sy < SCR_H;
}
// centre-origin 16x16 entity sprite; skipped only if fully off screen
static void oamPushEntity(int fx, int fy, int tileBase) {
  int sx = fx - 8 - camX, sy = FIELD_Y + fy - 8 - camY;
  if (!spr16Visible(sx, sy)) return;
  oamPush(sx, sy, tileBase, 1, 0, 0);
}
// 16x16 16-colour (4bpp) sprite; tile32 in 32-byte units, bank =
// OBJ palette bank. Screen-space position. (Only Louie uses this:
// the 256-colour tile area had no room for him -- see genSprites.)
static void oamPush4bpp(int sx, int sy, int tile32, int bank) {
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)(sy & 0xFF);                          // 16-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (1 << 14));           // size 1 = 16x16
  o->a2 = (u16)(tile32 | (1 << 10) | (bank << 12));  // priority 1
  o->fill = 0;
}
// Priority-0 variants of the two pushes above: drawn in front of
// the BG1 HUD/banner layer. Only the pickup banner's icon uses
// them (2026-12-03 ruling) -- everything in the field stays at
// priority 1, behind the HUD.
static void oamPushFront(int sx, int sy, int tileBase, int size) {
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)((sy & 0xFF) | 0x2000);                    // 256-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (size << 14));
  o->a2 = (u16)(tileBase * 2);                            // priority 0
  o->fill = 0;
}
static void oamPushFront4bpp(int sx, int sy, int tile32, int bank) {
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)(sy & 0xFF);                          // 16-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (1 << 14));           // size 1 = 16x16
  o->a2 = (u16)(tile32 | (bank << 12));               // priority 0
  o->fill = 0;
}
static void oamPushEntity4bpp(int fx, int fy, int tile32, int bank) {
  int sx = fx - 8 - camX, sy = FIELD_Y + fy - 8 - camY;
  if (!spr16Visible(sx, sy)) return;
  oamPush4bpp(sx, sy, tile32, bank);
}
// 16x32 tall sprite (shape=tall, size=2), 256 colours; screen-space pos
// (GBA tall sizes: 0=8x16, 1=8x32, 2=16x32, 3=32x64 -- size 1 would
// render only an 8px-wide strip of the art)
static void oamPushTall(int sx, int sy, int tileBase, int hflip) {
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)((sy & 0xFF) | 0x2000 | (2 << 14));       // 256-colour, tall
  o->a1 = (u16)((sx & 0x1FF) | (2 << 14) | (hflip ? 0x1000 : 0));  // size 2 = 16x32, + H-Flip
  o->a2 = (u16)((tileBase * 2) | (1 << 10));             // priority 1
  o->fill = 0;
}
// 16x32 character sprite (1x2 cells): horizontally centred on the entity
// point, with the sprite's bottom edge on the entity's feet (fy + 8, the
// bottom of the 16x16 logic box). Skipped only if fully off screen
// (P-09 rule). The caller picks the direction/walk frame's tile base;
// left-facing passes hflip=1 to mirror the right-facing side art.
static void oamPushBig(int fx, int fy, int tileBase, int hflip) {
  int sx = fx - 8 - camX, sy = FIELD_Y + fy + 8 - 32 - camY;
  if (!(sx > -16 && sx < SCR_W && sy > -32 && sy < SCR_H)) return;
  oamPushTall(sx, sy, tileBase, hflip);
}
// Direction/walk frame choice for a character (phase B): face 0=down
// (front art), 1=up (back art), 2=left (side art, H-flipped), 3=right
// (side art). While the character actually moved this frame, the walk
// frame alternates every 8 frames; standing still always shows the
// stand frame of the current facing.
static int charTile(const int spr[3][2], int face, int moving) {
  int dir = (face == 0) ? CHAR_DIR_FRONT : (face == 1) ? CHAR_DIR_BACK : CHAR_DIR_SIDE;
  int walk = moving ? ((frameCount >> 3) & 1) : 0;
  return spr[dir][walk];
}
// 32x32 sprite (boss / mid-boss): centred on the entity point,
// with the same vertical anchor as the 16x32 character art
// (bottom at fy + 8)
static void oamPushBarrier(int fx, int fy, int tileBase) {
  int sx = fx - 16 - camX, sy = FIELD_Y + fy + 8 - 32 - camY;
  if (!(sx > -32 && sx < SCR_W && sy > -32 && sy < SCR_H)) return;
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)((sy & 0xFF) | 0x2000);                    // 256-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (2 << 14));                // size 2 = 32x32
  o->a2 = (u16)((tileBase * 2) | (1 << 10));              // priority 1
  o->fill = 0;
}
// 32x32 16-colour (4bpp) sprite at the same anchor as oamPushBarrier;
// tile32 in 32-byte units. (Phase E P8: the mid-bosses after their
// 4bpp transcode.)
static void oamPushBarrier4bpp(int fx, int fy, int tile32, int bank) {
  int sx = fx - 16 - camX, sy = FIELD_Y + fy + 8 - 32 - camY;
  if (!(sx > -32 && sx < SCR_W && sy > -32 && sy < SCR_H)) return;
  if (oamN >= 128) return;
  OamEnt *o = &oamShadow[oamN++];
  o->a0 = (u16)(sy & 0xFF);                               // 16-colour, square
  o->a1 = (u16)((sx & 0x1FF) | (2 << 14));                // size 2 = 32x32
  o->a2 = (u16)(tile32 | (1 << 10) | (bank << 12));       // priority 1
  o->fill = 0;
}
static void oamPushCell(int cx, int cy, int tileBase) {
  int sx = cx * TILE - camX, sy = FIELD_Y + cy * TILE - camY;
  if (!spr16Visible(sx, sy)) return;
  oamPush(sx, sy, tileBase, 1, 0, 0);
}

static void oamPushArrow(int fx, int fy, int tileR, int tileD) {
  int sx = fx - camX, sy = FIELD_Y + fy - camY;
  if (sx >= 0 && sx < SCR_W && sy >= FIELD_Y && sy < SCR_H) return; // on screen
  int ax = sx; if (ax < 8) ax = 8; if (ax > SCR_W - 9) ax = SCR_W - 9;
  int ay = sy; if (ay < FIELD_Y + 8) ay = FIELD_Y + 8; if (ay > SCR_H - 9) ay = SCR_H - 9;
  int dx = fx - (camX + SCR_W / 2), dy = fy - (camY + VIEW_H / 2);
  int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
  if (adx >= ady) oamPush(ax - 4, ay - 4, tileR, 0, dx < 0, 0);
  else oamPush(ax - 4, ay - 4, tileD, 0, 0, dy < 0);
}

static int lastStairsPhase = -1;
static int lastDecoPhase = -1;   // ruling 43: deco animation phase
static int lastBossFlashW = -1;  // ruling 43: palette white-out states
static int lastMbFlashW = -1, lastMbPalKind = 0;
// Phase B walk animation: a character counts as moving when its pixel
// position changed since the previous rendered frame (renderPlay runs
// exactly once per play frame). Blocked movement therefore keeps the
// stand frame, which matches what the player sees.
static int prevPlX = -1, prevPlY = -1, prevKaX = -1, prevKaY = -1;
static int prevRvX = -1, prevRvY = -1;

static void renderPlay(void) {
  REG_BG0HOFS = (u16)camX;
  REG_BG0VOFS = (u16)((camY - 24) & 0x1FF);   // field at map offset (0,0); the 24px HUD band sits on BG1 in front
  // step 3 (5F darkness): when a light source crosses a cell
  // boundary, re-queue the cells whose lit state changed (the ring
  // difference between the old and new light boxes). Runs only on
  // cell-change frames; the queue below drains them over ~2 frames.
  if (darkFloor) {
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    int kcx = fcellX(ka.p.x), kcy = fcellY(ka.p.y);
    int kd = ka.down > 0 ? 1 : 0;
    if (pcx != lastDarkPlCx || pcy != lastDarkPlCy ||
        kcx != lastDarkKaCx || kcy != lastDarkKaCy || kd != lastDarkKaDown) {
      for (int pass = 0; pass < 2; pass++) {
        int ocx = pass == 0 ? lastDarkPlCx : lastDarkKaCx;
        int ocy = pass == 0 ? lastDarkPlCy : lastDarkKaCy;
        int ncx = pass == 0 ? pcx : kcx;
        int ncy = pass == 0 ? pcy : kcy;
        int rad = pass == 0 ? 5 : 3;
        int x0 = (ocx < ncx ? ocx : ncx) - rad, x1 = (ocx > ncx ? ocx : ncx) + rad;
        int y0 = (ocy < ncy ? ocy : ncy) - rad, y1 = (ocy > ncy ? ocy : ncy) + rad;
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
        if (x1 >= COLS) x1 = COLS - 1; if (y1 >= ROWS) y1 = ROWS - 1;
        for (int y = y0; y <= y1; y++)
          for (int x = x0; x <= x1; x++) {
            int was = cellLitAt(x, y, lastDarkPlCx, lastDarkPlCy,
                                lastDarkKaCx, lastDarkKaCy, lastDarkKaDown);
            int now = cellLitAt(x, y, pcx, pcy, kcx, kcy, kd);
            if (was != now) queueCellDirty(x, y);
          }
      }
      lastDarkPlCx = pcx; lastDarkPlCy = pcy;
      lastDarkKaCx = kcx; lastDarkKaCy = kcy; lastDarkKaDown = kd;
    }
  }
  // C0 cost dispersion (PHASE_C_DESIGN_NOTES 6-2, measure 1; Gemini
  // flushDirtyCellsBudgeted proposal integrated with a call site):
  // flush at most DIRTY_FLUSH_PER_FRAME dirty cells per frame, FIFO;
  // the rest carry over to later frames. Logic (painted[][]) updates
  // immediately; only the BG map reflection lags by a few frames.
  // Per-frame dirty additions are bounded by one detonation's blast
  // cells plus their wall-mask neighbours (plus stairs toggles), well
  // under the 320-entry queue, so carry-over cannot overflow the
  // queue in practice.
  {
    // step 3: on the darkness floor the light ring adds bursts of
    // tile changes; drain a little faster there (measured headroom)
    const int DIRTY_FLUSH_PER_FRAME = 16;
    int budget = darkFloor ? 24 : DIRTY_FLUSH_PER_FRAME;
    int count = dirtyN < budget ? dirtyN : budget;
    for (int i = 0; i < count; i++) writeCellMap(dirtyCells[i][0], dirtyCells[i][1]);
    if (count < dirtyN) {
      int rem = dirtyN - count;
      memmove(dirtyCells[0], dirtyCells[count], rem * 2);
      dirtyN = rem;
    } else {
      dirtyN = 0;
    }
  }
  int phase = rendezReady ? (frameCount >> 4) & 1 : (frameCount >> 5) & 1;
  if (stairsOpen && phase != lastStairsPhase) writeCellMap(stairsX, stairsY);
  lastStairsPhase = phase;
  // ruling 43: deco flame/glow frames flip every 16 frames
  {
    int dphase = (frameCount >> 4) & 1;
    if (dphase != lastDecoPhase) {
      lastDecoPhase = dphase;
      for (int i = 0; i < decoN; i++)
        queueCellDirty(decoCells[i][0], decoCells[i][1]);
    }
  }

  // ruling 43: palette white-out flashes (boss / mid-boss) --
  // each palette rewrite fires only on a state change, so the
  // per-frame cost is a few comparisons
  {
    u16 *opal = (u16 *)0x05000200;
    int bw = (bossActive && bossFlash > 0) ? 1 : 0;
    if (bw != lastBossFlashW) {
      lastBossFlashW = bw;
      for (int i = 1; i < 16; i++)
        opal[BOSS_PAL_BASE + i] = bw ? (u16)0x7BDE : bossPal[0][i];
    }
    int mk = mbActive ? mbKind : 0;
    int mw = (mbActive && mbFlash > 0) ? 1 : 0;
    if (mk != lastMbPalKind || mw != lastMbFlashW) {
      if (lastMbPalKind >= 1)
        for (int i = 1; i < 16; i++)
          opal[MID_PAL_BASE + 16 * (lastMbPalKind - 1) + i] =
            midPal[lastMbPalKind - 1][i];
      if (mk >= 1)
        for (int i = 1; i < 16; i++)
          opal[MID_PAL_BASE + 16 * (mk - 1) + i] =
            mw ? (u16)0x7BDE : midPal[mk - 1][i];
      lastMbPalKind = mk; lastMbFlashW = mw;
    }
  }

  oamClear();
  // field items (ruling 43): gentle 2-step bob
  for (int i = 0; i < MAX_ITEMS; i++)
    if (fieldItems[i].active &&
        !entHidden(fieldItems[i].cx, fieldItems[i].cy)) {
      int bob = ((frameCount >> 4) & 1) ? -1 : 0;
      int sx = fieldItems[i].cx * TILE - camX;
      int sy = FIELD_Y + fieldItems[i].cy * TILE + bob - camY;
      if (spr16Visible(sx, sy)) {
        // kind 7 (punch glove) is the one 4bpp icon (see genSprites)
        if (fieldItems[i].kind == 7) oamPush4bpp(sx, sy, sprPunch, 1);
        else oamPush(sx, sy, sprItem[fieldItems[i].kind], 1, 0, 0);
      }
    }
  if (blast.active) {
    // ruling 43: directional stream art -- centre / segment / end cap
    // per cell, from the direction recorded in detonate()
    int fr = (blast.timer > (BLAST_TIME / 2)) ? 0 : 1;
    static const int BDX[4] = { 1, -1, 0, 0 }, BDY[4] = { 0, 0, 1, -1 };
    for (int i = 0; i < blastListN; i++) {
      int cx = blastList[i][0], cy = blastList[i][1];
      int dir = blastDirList[i];
      int bt;
      if (dir == 0) bt = sprStreamCenter[fr];
      else {
        int d = dir - 1;
        int nx = cx + BDX[d], ny = cy + BDY[d];
        int tip = !(nx >= 0 && ny >= 0 && nx < COLS && ny < ROWS &&
                    blast.cells[ny][nx]);
        if (tip) {
          // P5: end[1] / end[3] share end[0] / end[2]'s tiles and
          // are drawn through the OAM flip flags instead (exact
          // mirrors, byte-verified) -- see genSprites.
          int sx = cx * TILE - camX, sy = FIELD_Y + cy * TILE - camY;
          if (spr16Visible(sx, sy))
            oamPush(sx, sy, sprStreamEnd[d], 1, d == 1, d == 3);
          continue;
        }
        bt = (d < 2) ? sprStreamHorz[fr] : sprStreamVert[fr];
      }
      oamPushCell(cx, cy, bt);
    }
  }
  if (pendingSpawnX >= 0 && !entHidden(pendingSpawnX, pendingSpawnY))
    oamPushCell(pendingSpawnX, pendingSpawnY, sprRing[(frameCount >> 4) & 1]);
  if (bossActive && bossState == 1)   // big-move area
    for (int y = bossTy0; y <= bossTy1; y++)
      for (int x = bossTx0; x <= bossTx1; x++)
        if (x >= 0 && y >= 0 && x < COLS && y < ROWS && !entHidden(x, y))
          oamPushCell(x, y, sprTele[(frameCount >> 3) & 1]);
  if (bossActive && bossState == 3 && (frameCount & 16) &&
      !entHidden(bossSumX, bossSumY))  // summon spot
    oamPushCell(bossSumX, bossSumY, sprTele[(frameCount >> 3) & 1]);
  if (mbActive && mbState == 1) {   // mid-boss telegraph area:
    // the stripper's target 3x3, or the eater's own 3x3 (vacuum)
    int tcx = mbKind == 2 ? mbTx : fcellX(mbP.x);
    int tcy = mbKind == 2 ? mbTy : fcellY(mbP.y);
    for (int y = tcy - 1; y <= tcy + 1; y++)
      for (int x = tcx - 1; x <= tcx + 1; x++)
        if (x >= 0 && y >= 0 && x < COLS && y < ROWS && !entHidden(x, y))
          oamPushCell(x, y, sprTele[(frameCount >> 3) & 1]);
  }
  for (int i = 0; i < MAX_BOMBS; i++)
    if (bombs[i].active) {
      int bt = (bombs[i].fuse < 30 && (frameCount & 4)) ? sprBombPulse : sprBomb;
      if (bombs[i].sdir >= 0) {   // kicked bomb: pixel-position push
        int sx = bombs[i].sx - camX, sy = FIELD_Y + bombs[i].sy - camY;
        if (spr16Visible(sx, sy)) oamPush(sx, sy, bt, 1, 0, 0);
      } else oamPushCell(bombs[i].cx, bombs[i].cy, bt);
    }
  if (bumperBombActive()) {   // phase E P7: the neutral flying bomb
    int bt = (bumperBombFuse() < 30 && (frameCount & 4))
                 ? sprBombPulse : sprBomb;
    int sx = bumperBombPx() - camX, sy = FIELD_Y + bumperBombPy() - camY;
    if (spr16Visible(sx, sy)) oamPush(sx, sy, bt, 1, 0, 0);
  }
  for (int i = 0; i < MAX_ENEMIES; i++)
    if (en[i].alive) {
      if (entHidden(fcellX(en[i].p.x), fcellY(en[i].p.y))) continue;
      // ruling 43: flash = the shared frame-0 silhouette; stun = the
      // normal art + the shared star overlay (no per-type variants)
      int flash = en[i].flash > 0 ||
                  (en[i].kickTele > 0 && (frameCount & 4));
      int wframe = (frameCount >> 4) & 1;
      if (en[i].type == 11 && en[i].specMode == 0) {
        // phase E P8: the disguised prism mimic is drawn as a floor
        // item (the heart), bobbing exactly like the real thing --
        // no stun stars, no flash: any tell would give it away
        int bob = ((frameCount >> 4) & 1) ? -1 : 0;
        oamPushEntity(en[i].p.x, en[i].p.y + bob, sprItem[3]);
        continue;
      }
      if (en[i].type >= 8) {
        // phase E P8: route-only species -- 4bpp on their shared
        // bank (the rival's, borrowed on 4F/6F; see genSprites).
        // One palette for all four, so a hit blinks them out like
        // the ruling-43 species below.
        if (flash && (frameCount & 2)) continue;
        oamPushEntity4bpp(en[i].p.x, en[i].p.y,
                          sprRouteEnemy[en[i].type - 8][wframe],
                          RIVAL_PAL_BASE / 16);
      } else if (en[i].type >= 5) {
        // the three new types share ONE palette, so a palette
        // white-out would flash all of them: blink-hide instead
        if (flash && (frameCount & 2)) continue;
        oamPushEntity(en[i].p.x, en[i].p.y,
                      sprNewEnemy[en[i].type - 5][wframe]);
      }
      // phase E P8: types 0-4 are 4bpp since the transcode (their
      // flash silhouette is bank-relative white now -- sprites_p8.h)
      else if (flash) oamPushEntity4bpp(en[i].p.x, en[i].p.y,
                                        sprEnemyF[en[i].type],
                                        ENEMY_PAL_BASE / 16 + en[i].type);
      else oamPushEntity4bpp(en[i].p.x, en[i].p.y,
                             sprEnemy[en[i].type][wframe],
                             ENEMY_PAL_BASE / 16 + en[i].type);
      if (en[i].stun > 0) {
        int sx = en[i].p.x - 8 - camX, sy = FIELD_Y + en[i].p.y - 22 - camY;
        if (spr16Visible(sx, sy))
          oamPush(sx, sy, sprStunStar[(frameCount >> 3) & 1], 1, 0, 0);
      }
      // phase E P8: a telegraphing gear roller wears the warning
      // marker (the same visual language as the spawn telegraphs)
      if (en[i].type == 10 && en[i].specMode == 1)
        oamPushCell(fcellX(en[i].p.x), fcellY(en[i].p.y),
                    sprTele[(frameCount >> 3) & 1]);
    }
  if (bossActive && !entHidden(fcellX(bossP.x), fcellY(bossP.y)))
    // dragon frames: charge (big-move telegraph) > rage (stage 2+,
    // the single rage artwork covers stages 2-3) > normal; the hit
    // flash is the palette white-out above
    oamPushBarrier(bossP.x, bossP.y,
                   sprBoss[bossState == 1 ? 1 : bossRage >= 2 ? 2 : 0]);
  if (mbActive && !entHidden(fcellX(mbP.x), fcellY(mbP.y)))
    oamPushBarrier4bpp(mbP.x, mbP.y,
                       sprMid[mbKind - 1][((mbState == 1) ||
                          (mbKind == 1 && mbEatT > 0)) ? 1 : 0],
                       MID_PAL_BASE / 16 + (mbKind - 1));
  if (rvActive && !(rvFlash > 0 && (frameCount & 2))) {   // blink on hit
    int rvMoving = (rvP.x != prevRvX || rvP.y != prevRvY);
    prevRvX = rvP.x; prevRvY = rvP.y;
    if (!entHidden(fcellX(rvP.x), fcellY(rvP.y)))
      oamPushBig(rvP.x, rvP.y, charTile(sprRival, rvFace, rvMoving), rvFace == 2);
  }
  {
    int kaMoving = (ka.p.x != prevKaX || ka.p.y != prevKaY) && ka.down == 0;
    prevKaX = ka.p.x; prevKaY = ka.p.y;
    oamPushBig(ka.p.x, ka.p.y,
               ka.down > 0 ? sprKarenDown : charTile(sprKaren, ka.face, kaMoving),
               ka.face == 2);
  }
  if (louieVisible()) {   // phase E P5: the companion (4bpp, bank 1;
                          // his colour is fixed whenever he is visible)
    int lc = louieColor(); if (lc < 0) lc = 0;
    oamPushEntity4bpp(louieDrawX(), louieDrawY(), sprLouie[lc], 1);
  }
  if (louieRainActive()) {   // his rain cloud hangs over its 5x5 area
    int sx = louieRainCellX() * TILE - camX;
    int sy = FIELD_Y + louieRainCellY() * TILE - 14 - camY;
    if (spr16Visible(sx, sy)) oamPush4bpp(sx, sy, sprLouieCloud, 1);
  }
  if (difficulty == 0 && stairsOpen && !rendezReady && ka.down == 0 &&
      stairsX >= 0) {   // ruling 26: guidepost arrow over Karen (EASY)
    int dx = stairsX - fcellX(ka.p.x), dy = stairsY - fcellY(ka.p.y);
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int sx = ka.p.x - 4 - camX, sy = FIELD_Y + ka.p.y - 42 - camY;
    if (spr8Visible(sx, sy)) {
      if (adx >= ady) oamPush(sx, sy, sprArrowRK, 0, dx < 0, 0);
      else oamPush(sx, sy, sprArrowDK, 0, 0, dy < 0);
    }
  }
  if (kFleeing && ka.down == 0) {   // warn marker while she flees a blast
    int sx = ka.p.x - 8 - camX, sy = FIELD_Y + ka.p.y - 40 - camY;
    if (spr16Visible(sx, sy))
      oamPush(sx, sy, sprAlert, 1, 0, 0);
  }
  {
    int plMoving = (pl.p.x != prevPlX || pl.p.y != prevPlY);
    prevPlX = pl.p.x; prevPlY = pl.p.y;
    if (!(pl.invuln > 0 && (frameCount & 3) < 2 && pl.hp > 0))
      oamPushBig(pl.p.x, pl.p.y, charTile(sprHero, pl.face, plMoving), pl.face == 2);
  }
  if (msgKind == 15 && msgTimer > 0 && pickupKind >= 0) {
    // pickup banner icon (2026-12-03 ruling): the item's own
    // sprite at the banner's left end (rows 17-18 = y 136..151),
    // at sprite priority 0 so it sits IN FRONT of the BG1 banner
    // (every field sprite uses priority 1, behind the HUD). The
    // punch glove is the 4bpp special case, as in the field draw.
    if (pickupKind == 7) oamPushFront4bpp(10, 136, sprPunch, 1);
    else if (pickupKind < 7) oamPushFront(10, 136, sprItem[pickupKind], 1);
  }
  if (bullet.active) {
    int sx = bullet.x - 4 - camX, sy = FIELD_Y + bullet.y - 4 - camY;
    if (spr8Visible(sx, sy))
      oamPush(sx, sy, sprBullet, 0, 0, 0);
  }
  if (hgActive) {   // the hero gun's shot (2026-12-04): same tile
    int sx = hgX - 4 - camX, sy = FIELD_Y + hgY - 4 - camY;
    if (spr8Visible(sx, sy))
      oamPush(sx, sy, sprBullet, 0, 0, 0);
  }
  for (int i = 0; i < 4; i++) {   // phase E P6: Pico's gun bullets
    int gx, gy;                   // share the light bullet's tile
    if (gunBulletAt(i, &gx, &gy)) {
      int sx = gx - 4 - camX, sy = FIELD_Y + gy - 4 - camY;
      if (spr8Visible(sx, sy))
        oamPush(sx, sy, sprBullet, 0, 0, 0);
    }
  }
  // ruling 43: paint sparkles / strip vortices (frame-stamped fx)
  for (int i = 0; i < 8; i++)
    if (frameCount - sparkBorn[i] < 12)
      oamPushCell(sparkFx[i][0], sparkFx[i][1], sprSparkle);
  for (int i = 0; i < 4; i++)
    if (frameCount - vortBorn[i] < 24)
      oamPushCell(vortFx[i][0], vortFx[i][1],
                  sprVortex[((frameCount - vortBorn[i]) >> 2) & 1]);
  // ruling 43: emote bubbles (SET 08; the face portraits are NOT
  // used -- ruling 43 rejected them). Karen's state, in priority
  // order: down (zzz) > just revived (idea) > HP 1 (sweat) > cannot
  // shoot (dots) > rendezvous ready (heart) > stairs open (question)
  {
    int ke = -1;
    if (ka.down > 0) ke = 6;
    else if (karenIdeaT > 0) ke = 3;
    else if (ka.hp == 1) ke = 7;
    else if (ka.bubble > 0) ke = 1;
    else if (rendezReady) ke = 2;
    else if (stairsOpen) ke = 5;
    if (ke >= 0) {
      int sx = ka.p.x - 8 - camX, sy = FIELD_Y + ka.p.y - 42 - camY;
      if (spr16Visible(sx, sy)) oamPush(sx, sy, sprEmote[ke], 1, 0, 0);
    }
    int pe = -1;
    if (msgKind == 13 && msgTimer > 0) pe = 4;     // music (medal)
    if (pe >= 0) {
      int sx = pl.p.x - 8 - camX, sy = FIELD_Y + pl.p.y - 42 - camY;
      if (spr16Visible(sx, sy)) oamPush(sx, sy, sprEmote[pe], 1, 0, 0);
    }
  }
  if (stairsX >= 0)
    oamPushArrow(centerOf(stairsX), centerOf(stairsY), sprArrowR, sprArrowD);
  oamPushArrow(ka.p.x, ka.p.y, sprArrowRK, sprArrowDK);
  DMA3COPY(oamShadow, (void *)0x07000000, (128 * 2) | DMA32);   // 128 entries x 4 halfwords
  hudUpdate();
}

// ---- play-screen setup / teardown
static void setPalette(void);   // defined with the palette tables
                                // below; enterPlay restores it (see
                                // the 2026-12-05 note inside)
static void enterPlay(void) {
  // Tile graphics are (re)generated on EVERY floor entry, not just the
  // first: the Mode 4 screens (title / blessing / floor card / clear /
  // game over) draw through flushAndFlip(), whose fb copies land at
  // 0x06000000 and 0x0600A000 -- right on top of the BG0/BG1 tile area,
  // both screen blocks and the OBJ tile area. The maps are rebuilt
  // below on every entry, but until 2026-11-28 the graphics were only
  // generated once (a former gfxReady gate), so from floor 2 on the
  // field rendered the leftover floor-card image as "tiles": one flat
  // dark screen, sprites and HUD garbled -- the user's "floor 2 starts
  // pitch black" report. Regeneration is idempotent (all three gen*
  // functions reset their tile counters), so always run it.
  {
    // Gemini review 2 point 2 (insurance, adopted): forced blank
    // across the whole transition, so no frame can ever show the
    // half-rebuilt VRAM while DMA / tile generation is in flight.
    REG_DISPCNT = 0x0080;   // forced blank
    // switch the display first: tile generation overwrites the Mode 4
    // framebuffer area of VRAM, so the title must not be displayed from it
    REG_BG0CNT = 0xD081;   // screen base 16 (matches BG0_MAP at SB16), 64x64
    REG_BG1CNT = 0x1884;
    REG_DISPCNT = 0x1340 | 0x0080;   // mode set, still blanked
    // 2026-12-05 (user report: "the moment I met the 3F mid-boss
    // the screen went pitch black"): the boss cut-in (state 11)
    // rewrites the whole BG palette every frame through
    // loadStillPaletteFade() and ends at fade 0 -- an all-black BG
    // palette. Its exits come back here, and until now nothing on
    // this path re-installed the game palette (setPalette() ran
    // only at boot, on title start and on the ED exits), so the
    // field rendered black for the rest of the run; only the OBJ
    // sprites stayed visible. Restore the palette on EVERY play
    // entry, before tile generation: genDimCellDataAt() buckets
    // the 5F dim-outline tiles by the live palette's luminance, so
    // the palette must already be the game's when tiles are built.
    setPalette();
    genFieldTiles();
    genSprites();
    genHudTiles();
  }
  buildFieldMap();
  buildHudStatic();
  lastRate = -1; lastPlHp = -1; lastKaHp = -1; lastKaDown = -1;
  lastStairsOpen = -1; lastGaugeFill = -1; lastGaugeCol = -1;
  lastBanner = -1; lastBannerNeed = -1; lastRespSec = -2; lastStairsPhase = -1;
  lastFloor = -1;
  lastBreakHud = -1; lastDecoPhase = -1;   // ruling 43 resets
  lastBossFlashW = -1; lastMbFlashW = -1; lastMbPalKind = 0;
  oamClear();
  DMA3COPY(oamShadow, (void *)0x07000000, (128 * 2) | DMA32);
  REG_BG0CNT = 0xD081;   // prio 1, char base 0, 256 colours, screen base 16, 64x64
  REG_BG1CNT = 0x1884;   // prio 0, char base 1, 256 colours, screen base 24, 32x32
  REG_BG0HOFS = 0; REG_BG0VOFS = 0; REG_BG1HOFS = 0; REG_BG1VOFS = 0;
  REG_DISPCNT = 0x1340;  // mode 0 + BG0 + BG1 + OBJ + 1D sprite mapping
  // snap the camera onto the player (each floor's spawn differs; sprite
  // generation above clobbers camX/camY, so this must come last)
  camX = pl.p.x - SCR_W / 2;
  if (camX < 0) camX = 0; if (camX > FIELD_W - SCR_W) camX = FIELD_W - SCR_W;
  camX &= ~3;
  camY = pl.p.y - VIEW_H / 2;
  if (camY < 0) camY = 0; if (camY > FIELD_H - VIEW_H) camY = FIELD_H - VIEW_H;
  useFb();
}
static void exitPlay(void) {
  // No forced blank here: this transition is a single register write
  // (no DMA window), and the same-frame flushAndFlip in main() already
  // re-displays a clean Mode 4 frame (see REVERSE_TRANSITION_AUDIT).
  // The forced-blank insurance of Gemini review 2 point 2 is applied
  // where the long VRAM-rebuild window actually is: enterPlay().
  REG_DISPCNT = MODE_4 | BG2_ENABLE;
  useFb();
}

// ------------------------------------------------- stills (P10, Mode 4)
// The adopted OP art (2026-12-04 ruling) ships as per-still
// palettes whose UI colours sit at the standard C_* indices (plus
// the HPAL_S05 badge block on the title palette), so the existing
// text/badge drawing code works unchanged over the art. Loading a
// still palette replaces the BG palette setPalette() installed;
// every exit from the title back into the game re-runs
// setPalette() (see the state-0 start handler).
static void loadStillPalette(const u16 *pal) {
  u16 *bgpal = (u16 *)0x05000000;
  for (int i = 0; i < 256; i++) bgpal[i] = pal[i];
}
// fade16: 0 (black) .. 16 (full)
static void loadStillPaletteFade(const u16 *pal, int fade16) {
  u16 *bgpal = (u16 *)0x05000000;
  for (int i = 0; i < 256; i++) {
    u16 c = pal[i];
    int r = (c & 31) * fade16 / 16;
    int g = ((c >> 5) & 31) * fade16 / 16;
    int b = ((c >> 10) & 31) * fade16 / 16;
    bgpal[i] = (u16)(r | (g << 5) | (b << 10));
  }
}

// Opening movie (P10): six cuts in the approved story order
// (colourful past -> colour drained -> Karen -> the meeting ->
// the dragon -> the departure), each with its subtitle lines.
#define OP_CUT_FRAMES 270   // 4.5 s per cut
#define OP_FADE_FRAMES 24
#define OP_CUTS 6
static const u8 *const OP_IMG[OP_CUTS] = {
  op_mv01_img, op_mv02_img, op_mv03_img,
  op_mv04_img, op_mv05_img, op_mv06_img
};
static const u16 *const OP_PAL[OP_CUTS] = {
  op_mv01_pal, op_mv02_pal, op_mv03_pal,
  op_mv04_pal, op_mv05_pal, op_mv06_pal
};
static const int OP_SUB[OP_CUTS][2] = {
  { TXT_OPSUB1,  -1 },
  { TXT_OPSUB2A, TXT_OPSUB2B },
  { TXT_OPSUB3A, TXT_OPSUB3B },
  { TXT_OPSUB4A, TXT_OPSUB4B },
  { TXT_OPSUB5A, TXT_OPSUB5B },
  { TXT_OPSUB6A, TXT_OPSUB6B },
};
static int opFrame = 0, opDrawnCut = -1;
static int opLeaving = 0, opLeaveFade = 16;

static void renderOpCut(int cut) {
  LZ77UnCompWram(OP_IMG[cut], fb);
  int l1 = OP_SUB[cut][0], l2 = OP_SUB[cut][1];
  if (l2 < 0) {
    drawTextImgCS(l1, 138, C_TEXT);
  } else {
    drawTextImgCS(l1, 130, C_TEXT);
    drawTextImgCS(l2, 145, C_TEXT);
  }
}

// ----------------------------------------------------------------
// Boss-intro cut-ins + ending movie (P10, 2026-12-04 ruling).
// Both ride the OP movie's still-display base (Mode 4 framebuffer,
// per-still palettes, palette-scaled fades). The ED sequence is a
// data table over scene_stills.h: when the ED cut-2 retake lands,
// replacing it is a one-file swap + regen + rebuild.
#define CUTIN_HOLD_FRAMES 150   // 2.5 s at full brightness
#define CUTIN_FADE_FRAMES 24
static const u8 *const CUTIN_IMG[4] = {
  cutin_mb1_img, cutin_mb2_img, cutin_rival_img, cutin_lastboss_img
};
static const u16 *const CUTIN_PAL[4] = {
  cutin_mb1_pal, cutin_mb2_pal, cutin_rival_pal, cutin_lastboss_pal
};
#define ED_CUT_FRAMES 270   // same pacing as the OP cuts
#define ED_FADE_FRAMES 24
#define ED_CUTS 4
static const u8 *const ED_IMG[ED_CUTS] = {
  ed_mv01_img, ed_mv02_img, ed_mv03_img, ed_mv04_img
};
static const u16 *const ED_PAL[ED_CUTS] = {
  ed_mv01_pal, ed_mv02_pal, ed_mv03_pal, ed_mv04_pal
};
static const int ED_SUB[ED_CUTS][2] = {
  { TXT_EDSUB1,  -1 },
  { TXT_EDSUB2A, TXT_EDSUB2B },
  { TXT_EDSUB3A, TXT_EDSUB3B },
  { TXT_EDSUB4A, TXT_EDSUB4B },
};
static int edFrame = 0, edDrawnCut = -1;
static int edLeaving = 0, edLeaveFade = 16;

static void renderEdCut(int cut) {
  LZ77UnCompWram(ED_IMG[cut], fb);
  int l1 = ED_SUB[cut][0], l2 = ED_SUB[cut][1];
  if (l2 < 0) {
    drawTextImgCS(l1, 138, C_TEXT);
  } else {
    drawTextImgCS(l1, 130, C_TEXT);
    drawTextImgCS(l2, 145, C_TEXT);
  }
}

// Cut-in requests come from the boss module (boss.c) and the
// music hooks in this file via cutinRequest(); the state-1
// handler picks a request up after updatePlay() and interrupts
// into state 11. Plain AUTOTEST builds keep requests inert so
// every scripted baseline is untouched; AUTOTEST_CUTIN and
// AUTOTEST_ED opt back in, exactly like AUTOTEST_OP does for
// the OP movie.
#if !defined(AUTOTEST) || defined(AUTOTEST_CUTIN) || defined(AUTOTEST_ED)
#define CUTIN_ENABLED 1
#else
#define CUTIN_ENABLED 0
#endif
static int pendingCutin = -1;   // cut-in id awaiting state 11
static int cutinId = -1;        // cut-in on screen in state 11
static int cutinFrame = 0;
static int cutinLeaving = 0, cutinLeaveFade = 16;

void cutinRequest(int id) {
  if (!CUTIN_ENABLED) return;
  if (pendingCutin < 0 && cutinId < 0) pendingCutin = id;
}

// ED entry is gated the same way: the final-floor clear branch in
// state 1 routes through state 12 only when this is on.
#if !defined(AUTOTEST) || defined(AUTOTEST_ED)
#define ED_ENABLED 1
#else
#define ED_ENABLED 0
#endif

// Ending-theme part switching (phase D): S4A -> S4B -> S4C on a
// frame timer counted from the run-clear moment, shared by the ED
// movie (state 12) and the result screen (state 2) so the parts
// flow across the seam (the parts have different BPMs, so the
// engine switches whole tracks; boundaries are approximate to
// the frame, inaudible as seams).
static int clearFrames = 0, clearPart = 0;
static void updateEndingMusic(void) {
  clearFrames++;
  if (clearPart == 0 && clearFrames >= 1377) {
    gd_mus_play(MUS_S4B); clearPart = 1;
  } else if (clearPart == 1 && clearFrames >= 2577) {
    gd_mus_play(MUS_S4C); clearPart = 2;
  }
}

// ---------------------------------------------------------------- screens (Mode 4)
static void renderTitle(void) {
  // P10 (2026-12-04 ruling): the adopted key visual fills the
  // screen. The art has no logo space (accepted as-is), so the
  // logo and subtitle sit over the dark cave at the top with a
  // 1 px dark shadow, and the menu rows sit over the bottom band
  // the conversion graded dark across the magic circle (see
  // tools/gen_op_stills.py). The objective lines of the old flat
  // title are no longer drawn here: the floor card and the
  // first-floor prompts teach the same points in context.
  LZ77UnCompWram(op_title_img, fb);
  loadStillPalette(op_title_pal);
  drawTextImgCS(TXT_TITLE, 5, C_GOLD);
  drawTextImgCS(TXT_SUBTITLE, 38, C_TEXT);
  {   // difficulty selector (phase C3, ruling 14): LEFT/RIGHT on
      // title. 2026-12-04 visibility pass (the owner had never
      // noticed the setting existed and always played NORMAL):
      // the label reads むずかしさ, blinking ＜ ＞ markers flank
      // the value + badge group to show it can be changed, and a
      // hint line under the controls says how (TXT_DIFFHINT).
    static const int DIFF_TXT[3] = { TXT_DEASY, TXT_DNORM, TXT_DHARD };
    int lw = TEXT_IMGS[TXT_DIFFJ].w, vw = TEXT_IMGS[DIFF_TXT[difficulty]].w;
    int aw = TEXT_IMGS[TXT_DIFFL].w;
    int total = aw + 4 + lw + 8 + vw + 6 + 16 + 4 + aw;
    int x = (SCR_W - total) / 2;
    int blink = ((frameCount >> 5) & 1) == 0;
    if (blink) drawTextImg(TXT_DIFFL, x, 122, C_GOLD);
    drawTextImg(TXT_DIFFJ, x + aw + 4, 122, C_TEXT);
    drawTextImg(DIFF_TXT[difficulty], x + aw + 4 + lw + 8, 122, C_GOLD);
    // ruling 43: difficulty badge (SET 05 material) after the value
    int bx = x + aw + 4 + lw + 8 + vw + 6;
    {
      static const u8 *const BADGE[3] = {
        hourlyBadgePix_0, hourlyBadgePix_1, hourlyBadgePix_2 };
      const u8 *bp = BADGE[difficulty];
      int by = 120;
      for (int py = 0; py < 16; py++)
        for (int px = 0; px < 16; px++) {
          u8 v = bp[py * 16 + px];
          if (v) fb[(by + py) * SCR_W + bx + px] = (u8)(HPAL_S05 + v);
        }
    }
    if (blink) drawTextImg(TXT_DIFFR, bx + 16 + 4, 122, C_GOLD);
  }
  if (((frameCount >> 5) & 1) == 0) drawTextImgCS(TXT_PRESS, 106, C_GOLD);
  drawTextImgC(TXT_CTRLS, 138, C_WHITE);
  drawTextImgC(TXT_DIFFHINT, 150, C_TEXT);
}

static void drawCostRows(int y0) {
  // frame-cost diagnostics (prototype measurement, VCOUNT lines; budget 227)
  static const int lbl[4] = { TXT_LBLTOT, TXT_LBLUPD, TXT_LBLREN, TXT_LBLKAR };
  const int vals[4] = { maxFrameCost, maxUpdCost, maxRenCost, maxKarCost };
  for (int i = 0; i < 4; i++) {
    drawTextImg(lbl[i], 62, y0 + i * 11, C_GRAY);
    drawNum(62 + 44, y0 + i * 11 + 1, vals[i], C_GRAY);
  }
}

static void renderClear(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  fillRect(0, 0, SCR_W, 10, C_PAINT);
  drawTextImgC(TXT_CLEAR, 20, C_GOLD);
  // reached floor (= floors cleared) and the run's cumulative time
  int y = 48;
  drawTextImg(TXT_FLOORB, 62, y, C_TEXT);
  drawNum(62 + TEXT_IMGS[TXT_FLOORB].w + 8, y + 2, curFloor + 1, C_TEXT);
  y += 18;
  drawTextImg(TXT_TIMEJ, 62, y, C_TEXT);
  drawTime(62 + TEXT_IMGS[TXT_TIMEJ].w + 8, y + 2, runFrames, C_TEXT);
  y += 18;
  drawTextImg(TXT_NURIJ, 62, y, C_TEXT);
  int w = drawNum(62 + TEXT_IMGS[TXT_NURIJ].w + 8, y + 2, ratePercent(), C_TEXT);
  drawGlyph(62 + TEXT_IMGS[TXT_NURIJ].w + 8 + w + 1, y + 2, 10, C_TEXT);
  y += 18;
  // phase C4: medal progress (the full list lives on the medal screen)
  drawTextImg(TXT_MEDALJ, 62, y, C_TEXT);
  w = drawNum(62 + TEXT_IMGS[TXT_MEDALJ].w + 8, y + 2, medalCount(), C_GOLD);
  drawGlyph(62 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 1, y + 2, 13, C_TEXT);
  drawNum(62 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 6, y + 2, 12, C_TEXT);
  // P4 / ruling 33 line: the run record -- rank with the time and
  // paint rate above forms the ending's one-line record (rank
  // letters are TXT_RKS..TXT_RKD, consecutive by construction).
  if (runRank >= 0) {
    y += 18;
    drawTextImg(TXT_RANKJ, 62, y, C_TEXT);
    drawTextImg(TXT_RKS + runRank,
                62 + TEXT_IMGS[TXT_RANKJ].w + 8, y - 4, C_GOLD);
  }
  drawTextImgC(TXT_TOTITLE, 150, C_GRAY);
}

static void renderGameOver(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_BLACK);
  drawTextImgC(TXT_GAMEOVER, 36, C_RED);
  // P4: the run's grade also closes a failed run (ruling 33: rank
  // is shown at run end). Label + letter at the top-right, clear of
  // the centred title and the stat rows below.
  if (runRank >= 0) {
    drawTextImg(TXT_RANKJ, 198, 12, C_GRAY);
    drawTextImg(TXT_RKS + runRank, 204, 24, C_GOLD);
  }
  // the floor the run reached
  drawTextImg(TXT_FLOORB, 62, 60, C_TEXT);
  drawNum(62 + TEXT_IMGS[TXT_FLOORB].w + 8, 62, curFloor + 1, C_TEXT);
  // ruling 27: death information -- cause, territory, Karen's state
  int causeTxt = deathCause == 4 ? TXT_DCTRAPP :
                 deathCause == 3 ? (deathBoss ? TXT_DCBOSS :
                                    deathMid ? TXT_DCMID : TXT_DCENEMY) :
                 TXT_DCBLAST;
  drawTextImg(TXT_DCAUSEJ, 62, 78, C_TEXT);
  drawTextImg(causeTxt, 62 + TEXT_IMGS[TXT_DCAUSEJ].w + 8, 78, C_GOLD);
  // Gemini review 2 point 1 (ruling 27 gap): name the enemy TYPE that
  // landed the fatal contact hit -- deathEnemyType was recorded since
  // C4 but never read out. Type names are provisional copy.
  if (deathCause == 3 && !deathBoss && !deathMid &&
      deathEnemyType >= 0 && deathEnemyType <= 11) {
    static const int ET_TXT[12] = { TXT_ET0, TXT_ET1, TXT_ET2, TXT_ET3,
                                    TXT_ET4, TXT_ET5, TXT_ET6, TXT_ET7,
                                    TXT_ET8, TXT_ET9, TXT_ET10, TXT_ET11 };
    drawTextImg(ET_TXT[deathEnemyType],
                62 + TEXT_IMGS[TXT_DCAUSEJ].w + 8 + TEXT_IMGS[causeTxt].w + 6,
                78, C_TEXT);
  }
  drawTextImg(TXT_NURIJ, 62, 96, C_TEXT);
  int w = drawNum(62 + TEXT_IMGS[TXT_NURIJ].w + 8, 98, deathRate, C_TEXT);
  drawGlyph(62 + TEXT_IMGS[TXT_NURIJ].w + 8 + w + 1, 98, 10, C_TEXT);
  drawTextImgC(deathKarenDown ? TXT_DKARENDN : TXT_DKARENOK, 114, C_TEXT);
  drawTextImg(TXT_MEDALJ, 62, 130, C_TEXT);
  w = drawNum(62 + TEXT_IMGS[TXT_MEDALJ].w + 8, 132, medalCount(), C_GOLD);
  drawGlyph(62 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 1, 132, 13, C_TEXT);
  drawNum(62 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 6, 132, 12, C_TEXT);
  drawTextImgC(TXT_RETRY, 148, C_TEXT);
}

// Card text indices per card id: name / effect / cost (stage 2,
// ruling 6). Defined here, above both of its users: the blessing
// selection screen and the pause screen's blessing list.
static const int CARD_TXT[NUM_CARDS][3] = {
  { TXT_B1N, TXT_B1E, TXT_B1C },
  { TXT_B2N, TXT_B2E, TXT_B2C },
  { TXT_B3N, TXT_B3E, TXT_B3C },
  { TXT_B4N, TXT_B4E, TXT_B4C },
  { TXT_B5N, TXT_B5E, TXT_B5C },
  { TXT_B6N, TXT_B6E, TXT_B6C },
};

// ---- pause screen (2026-12-04 ruling) -----------------------------------
// START during play freezes the run completely: updatePlay() is
// never called in state 9, so the floor timer, enemies, bombs,
// Karen, traps -- every game clock -- stand still; only the
// display clock (frameCount) and the music keep running (the
// music decision: keep playing, like the other Mode 4 menu
// states; the run's own elapsed time is playFrames-based and
// does not advance). The screen is the run's status at a glance:
// current floor, territory rate, run elapsed time, items held
// and blessings taken. START again resumes via enterPlay(),
// exactly like the Pico choice screen (state 8).
static void renderPause(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  fillRect(0, 0, SCR_W, 10, C_PAINT);
  drawTextImg(TXT_PAUSEHINT, 4, 4, C_GRAY);
  drawTextImgC(TXT_PAUSEJ, 14, C_GOLD);
  // one stats row: floor / territory rate / run elapsed time
  int x = 14, y = 46;
  drawTextImg(TXT_FLOORB, x, y, C_TEXT);
  x += TEXT_IMGS[TXT_FLOORB].w + 6;
  x += drawNum(x, y + 2, curFloor + 1, C_GOLD) + 10;
  drawTextImg(TXT_NURIJ, x, y, C_TEXT);
  x += TEXT_IMGS[TXT_NURIJ].w + 6;
  int w = drawNum(x, y + 2, ratePercent(), C_TEXT);
  drawGlyph(x + w + 1, y + 2, 10, C_TEXT);
  x += w + 13;
  drawTextImg(TXT_TIMEJ, x, y, C_TEXT);
  x += TEXT_IMGS[TXT_TIMEJ].w + 6;
  drawTime(x, y + 2, runFrames + playFrames, C_TEXT);
  // items held (left column): counted kinds show their count,
  // the two gloves are held-or-not flags
  drawTextImg(TXT_ITEMJ, 14, 66, C_GOLD);
  {
    static const int PN_TXT[8] = { TXT_PN0, TXT_PN1, TXT_PN2, 0,
                                   TXT_PN4, 0, TXT_PN6, TXT_PN7 };
    const int cnt[8] = { itemMods.bombs, itemMods.range, itemMods.speed, 0,
                         itemMods.karenPrism, 0, itemMods.kick, itemMods.punch };
    int row = 0;
    for (int k = 0; k < 8; k++) {
      if (!cnt[k]) continue;
      int iy = 82 + row * 13;
      drawTextImg(PN_TXT[k], 14, iy, C_TEXT);
      if (k <= 4)   // counted kinds (0,1,2,4): show "xN"
        drawNum(14 + TEXT_IMGS[PN_TXT[k]].w + 8, iy + 2, cnt[k], C_GOLD);
      row++;
    }
    if (row == 0) drawGlyph(14, 84, 12, C_GRAY);   // "-" when empty
  }
  // blessings taken (right column), in the order they were picked
  drawTextImg(TXT_BLESSOWNJ, 130, 66, C_GOLD);
  for (int i = 0; i < blessTakenN; i++) {
    int id = blessTaken[i];
    if (id < 0 || id >= NUM_CARDS) continue;
    drawTextImg(CARD_TXT[id][0], 130, 82 + i * 13, C_TEXT);
  }
  if (blessTakenN == 0) drawGlyph(130, 84, 12, C_GRAY);
}

// ---- medal screen (phase C4): the record screen, reached from the
// clear screen. Names and conditions were approved by ruling 40;
// owned medals show their name in gold, unowned ones show the
// condition hint instead (DRAFT_PENDING sec. 3 display policy:
// hints, never "???").
static void renderMedals(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  fillRect(0, 0, SCR_W, 10, C_PAINT);
  drawTextImg(TXT_MEDALJ, 16, 18, C_GOLD);
  int w = drawNum(16 + TEXT_IMGS[TXT_MEDALJ].w + 8, 20, medalCount(), C_GOLD);
  drawGlyph(16 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 1, 20, 13, C_TEXT);
  drawNum(16 + TEXT_IMGS[TXT_MEDALJ].w + 8 + w + 6, 20, 12, C_TEXT);
  for (int i = 0; i < 12; i++) {
    int x = 16 + (i / 6) * 116, y = 44 + (i % 6) * 17;
    int owned = (medalFlags & (1 << i)) != 0;
    if (owned) drawTextImg(MEDAL_DEFS[i].nameTxt, x, y, C_GOLD);
    else       drawTextImg(MEDAL_DEFS[i].hintTxt, x, y + 1, C_GRAY);
  }
  drawTextImgC(TXT_TOTITLE, 150, C_GRAY);
}

// ---- stage 2: floor card (SPEC 3-1 step 6) --------------------------------
// Shown for ~2 s at every floor start (skippable). Floor number +
// theme name (ruling 21 assignments) + a story beat (step 6, SPEC
// 7-2 / DRAFT sec. 2 -- PROVISIONAL draft text) + a first-timer hint
// naming the floor's new enemy roles / gimmick (step 7).
static const int FLOOR_NAME_TXT[NUM_FLOORS] = {
  TXT_FN1, TXT_FN2, TXT_FN3, TXT_FN4, TXT_FN5, TXT_FN6, TXT_FN7, TXT_FN8
};
static void renderFloorCard(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  fillRect(0, 108, SCR_W, 52, C_PAINT2);
  fillRect(0, 104, SCR_W, 4, C_PAINT);
  // "floor" label + number, centred as a unit
  int wLbl = TEXT_IMGS[TXT_FLOORB].w;
  int x = (SCR_W - (wLbl + 8 + numWidth(curFloor + 1))) / 2;
  drawTextImg(TXT_FLOORB, x, 36, C_TEXT);
  drawNum(x + wLbl + 8, 38, curFloor + 1, C_GOLD);
  drawTextImgC(FLOOR_NAME_TXT[curFloor], 56, C_GOLD);
  drawTextImgC(TXT_ST1 + curFloor, 76, C_BULLET);   // story beat
  {   // difficulty on the floor card too (phase C3)
    static const int DIFF_TXT[3] = { TXT_DEASY, TXT_DNORM, TXT_DHARD };
    drawTextImgC(DIFF_TXT[difficulty], 94, C_GRAY);
  }
  drawTextImgC(TXT_FH1 + curFloor, 118, C_TEXT);   // first-timer hint
  drawTextImgC(TXT_CARDHINT, 140, C_GRAY);
}

// ---- stage 2: blessing selection (ruling 6) -------------------------------
// 3 cards are offered; LEFT/RIGHT (or UP/DOWN) moves the cursor, A decides.
// Card text indices per card id live in CARD_TXT, defined above
// renderPause (the pause screen's blessing list uses them too).
static void renderBless(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  drawTextImgC(TXT_BLESSJ, 8, C_GOLD);
  for (int i = 0; i < 3; i++) {
    int y = 30 + i * 40;
    int sel = (i == blessCursor);
    fillRect(12, y, SCR_W - 24, 36, sel ? C_PAINT : C_HUD);
    if (sel) {   // gold frame around the selected card
      fillRect(12, y, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y + 34, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y, 2, 36, C_GOLD);
      fillRect(SCR_W - 14, y, 2, 36, C_GOLD);
    }
    int id = blessOffer[i];
    drawTextImg(CARD_TXT[id][0], 20, y + 3, sel ? C_GOLD : C_TEXT);
    drawTextImg(CARD_TXT[id][1], 20, y + 17, C_TEXT);
    drawTextImg(CARD_TXT[id][2], 20, y + 27, C_RED);
  }
  drawTextImgC(TXT_BLESSHINT, 150, C_GRAY);
}

// ---- phase E P4: route choice (rulings 35 / F2) ---------------------------
// Two cards like the blessing screen: LEFT/UP = safe, RIGHT/DOWN =
// danger, A decides. Danger arms the NEXT floor only (F3) with more
// / stronger enemies, a higher item drop rate, and a strong-only
// blessing in the draw that follows this screen. All copy is
// provisional, like the blessing cards.
static void renderRoute(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  drawTextImgC(TXT_ROUTEJ, 8, C_GOLD);
  for (int i = 0; i < 2; i++) {
    int y = 36 + i * 48;
    int sel = (i == routeCursor);
    fillRect(12, y, SCR_W - 24, 42, sel ? C_PAINT : C_HUD);
    if (sel) {   // gold frame around the selected card
      fillRect(12, y, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y + 40, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y, 2, 42, C_GOLD);
      fillRect(SCR_W - 14, y, 2, 42, C_GOLD);
    }
    if (i == 0) {
      drawTextImg(TXT_SAFEN, 20, y + 4, sel ? C_GOLD : C_TEXT);
      drawTextImg(TXT_SAFEE, 20, y + 22, C_TEXT);
    } else {
      drawTextImg(TXT_DANN, 20, y + 4, sel ? C_GOLD : C_RED);
      drawTextImg(TXT_DANE1, 20, y + 20, C_TEXT);
      drawTextImg(TXT_DANE2, 20, y + 31, C_TEXT);
    }
  }
  drawTextImgC(TXT_BLESSHINT, 150, C_GRAY);
}

// ---- phase E P6: Pico's gun choice (rulings 31 / F9) ----------------------
// Same two-card shape as the route screen: LEFT/UP = piercing,
// RIGHT/DOWN = rapid, A decides. The choice is made ONCE, when Pico
// is reached on 4F, and is fixed for the rest of the run. All copy
// is provisional, like the route cards.
static void renderPico(void) {
  fillRect(0, 0, SCR_W, SCR_H, C_DARK);
  drawTextImgC(TXT_PICOJ, 8, C_GOLD);
  for (int i = 0; i < 2; i++) {
    int y = 36 + i * 48;
    int sel = (i == picoCursor);
    fillRect(12, y, SCR_W - 24, 42, sel ? C_PAINT : C_HUD);
    if (sel) {   // gold frame around the selected card
      fillRect(12, y, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y + 40, SCR_W - 24, 2, C_GOLD);
      fillRect(12, y, 2, 42, C_GOLD);
      fillRect(SCR_W - 14, y, 2, 42, C_GOLD);
    }
    if (i == 0) {
      drawTextImg(TXT_PIERN, 20, y + 4, sel ? C_GOLD : C_TEXT);
      drawTextImg(TXT_PIERE, 20, y + 22, C_TEXT);
    } else {
      drawTextImg(TXT_RAPN, 20, y + 4, sel ? C_GOLD : C_TEXT);
      drawTextImg(TXT_RAPE, 20, y + 22, C_TEXT);
    }
  }
  drawTextImgC(TXT_BLESSHINT, 150, C_GRAY);
}

// ---------------------------------------------------------------- input / autotest
#ifdef AUTOTEST
static int dbgState = 0;   // mirror of main's state, for multi-run bots
#if defined(AUTOTEST_DIE) || defined(AUTOTEST_PAINT) || \
    defined(AUTOTEST_AVOID) || defined(AUTOTEST_CHAIN) || \
    defined(AUTOTEST_HIT) || defined(AUTOTEST_SPAWN) || defined(AUTOTEST_EDGE) || \
    defined(AUTOTEST_BUFFER) || \
    defined(AUTOTEST_TYPES) || defined(AUTOTEST_TRAP) || \
    defined(AUTOTEST_EASYRDV) || defined(AUTOTEST_BOSS) || \
    defined(AUTOTEST_GIMMICK) || defined(AUTOTEST_MIDBOSS) || \
    defined(AUTOTEST_RIVAL) || defined(AUTOTEST_SHOTS) || \
    defined(AUTOTEST_ITEMS) || defined(AUTOTEST_TYPES3) || \
    defined(AUTOTEST_KICK) || defined(AUTOTEST_TIMER) || \
    defined(AUTOTEST_HEROGUN) || defined(AUTOTEST_GUNFIX) || \
    defined(AUTOTEST_LOUIE) || defined(AUTOTEST_GUN) || \
    defined(AUTOTEST_TRAPBREAK) || defined(AUTOTEST_PUNCH) || \
    defined(AUTOTEST_BUMPER) || defined(AUTOTEST_CORRIDOR) || \
    defined(AUTOTEST_KBULLET) || defined(AUTOTEST_SPEED) || \
    defined(AUTOTEST_NEWTYPES) || defined(AUTOTEST_KAREN) || \
    defined(AUTOTEST_PICKUP)
typedef struct { int frames; u16 mask; } Seg;
#endif
#ifdef AUTOTEST_PAINT
// Paint sanity test: place one bomb at spawn, retreat diagonally to (3,12),
// wait for the detonation, then log rate / painted count.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A},                    // place bomb at (1,13)
  {20, KEY_RIGHT},               // -> (3,13)
  {12, KEY_UP},                  // -> (3,12), diagonal from the bomb
  {300, 0},                      // detonation happens in here
  {600, 0},
};
#elif defined(AUTOTEST_DIE)
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A}, {170, 0},          // stand in own blast: HP 3 -> 2
  {4, KEY_A}, {170, 0},          // HP 2 -> 1
  {4, KEY_A}, {170, 0},          // HP 1 -> 0 : game over
  {600, 0},
};
#elif defined(AUTOTEST_AVOID)
// Bomb-avoidance test (P-02): place a bomb on the spawn cell Karen shares
// with the player. She must flee to a safe painted cell and stay at HP 3.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A},                    // bomb at (1,13); Karen on the same cell
  {18, KEY_RIGHT},               // player -> (3,13)
  {10, KEY_UP},                  // player -> (3,12), outside the cross
  {420, 0},                      // detonation; Karen flees during this
};
#elif defined(AUTOTEST_CHAIN)
// Chain test (P-03): bomb 2 sits inside bomb 1's cross. When bomb 1
// detonates, bomb 2 must follow ~3f later, not live out its own fuse.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A},                    // bomb 1 at (1,13)
  {18, KEY_RIGHT},               // -> (3,13)
  {4, KEY_A},                    // bomb 2 at (3,13), inside bomb 1's cross
  {16, KEY_UP},                  // -> (3,11)
  {10, KEY_LEFT},                // -> (2,11), outside both crosses
  {420, 0},
};
#elif defined(AUTOTEST_HIT)
// One-hit-per-blast test (P-05, ruling 15): enemy 0 is pinned inside the
// blast cross for the whole blast duration (see autotestHeld). Since
// ruling 37 one blast hit kills a normal enemy outright, so blast 1
// must kill it (cause36: alive 0) -- and the hitMask is what keeps the
// SAME blast from being counted twice on anything with more HP.
// Karen is kept downed so her light bullet cannot pollute the count.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A},                    // bomb 1 at (1,13)
  {20, KEY_RIGHT},               // -> (3,13)
  {12, KEY_UP},                  // -> (3,12), outside the cross
  {180, 0},                      // blast 1 (pin window 60..170, log at 210)
  {20, KEY_LEFT},                // -> (1,12)
  {10, KEY_DOWN},                // -> (1,13)
  {4, KEY_A},                    // bomb 2 at (1,13)
  {20, KEY_RIGHT},               // -> (3,13)
  {12, KEY_UP},                  // -> (3,12)
  {240, 0},                      // blast 2 (pin window 316..430, log at 460)
};
#elif defined(AUTOTEST_SPAWN)
// Unpainted-priority respawn test (P-07): the player idles; the scenario
// state is arranged directly in autotestHeld (farthest spawn point
// painted, respawn timer forced). The spawn itself is logged (cause16).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {600, 0},
};
#elif defined(AUTOTEST_EDGE)
// Left-edge partial-drawing check (P-09): the player and enemy 1 are
// pinned in autotestHeld so the enemy sits half off the left screen
// edge. For screenshot capture, not a pass/fail log test.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {3600, 0},
};
#elif defined(AUTOTEST_BUFFER)
// Press-buffer test: place bomb 1, release A, then tap A for a single
// frame while still standing on bomb 1 (the same-cell rule makes the
// press itself a no-op) and walk right. The buffered press must
// complete on the neighbouring cell within 12f, so bomb 2 exists and
// detonates too: two cause-5 detonation logs with different cx.
// Without the buffer the tap is lost and only one detonation is logged.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {4, KEY_A},                    // bomb 1 at (1,13)
  {2, 0},                        // release A (so the tap is a fresh edge)
  {1, KEY_A},                    // 1-frame tap on the bomb cell: buffered
  {18, KEY_RIGHT},               // walk off; buffer fires at (2,13)
  {16, KEY_UP},                  // retreat to (3,11), outside both crosses
  {300, 0},                      // both detonations happen in here
};
#elif defined(AUTOTEST_TYPES)
// Phase C1 enemy-type test: the state is arranged directly in
// autotestHeld (kicker + bomb, paint-keeper + painted field, one-hit
// kill). Pass = cause60 (kick fired), cause61 (bomb came to rest at
// cx 1), cause59 (one strip), cause64 (painted count dropped by the
// strip), cause62 (enemy dead after ONE blast, ruling 37).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1000, 0},
};
#elif defined(AUTOTEST_BOSS)
// Phase C5 boss test: the arrangement jumps straight to floor 8 and
// stages bomb damage / strip / telegraph crush / defeat. Pass =
// cause68 (HP 8->7 after one blast), cause70 (painted count drops by
// the 3x3 strip), cause67 x2 (crush gauge 1, 2) + cause71 (telegraph
// cancelled into stun), cause8 (run clear) + cause65 a=11 (boss medal).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1200, 0},
};
#elif defined(AUTOTEST_TYPES3)
// Ruling 43 stage 3 (new enemy types 5/6/7): slot-band snapshot,
// slime speed off/on paint, bat vs basic direction-change counts,
// rock-walker stun immunity vs the type-0 control (Karen's bullet),
// and the one-blast kill (ruling 37) for the rock walker.
// Pass: 97 x3 = (81,0) (96,18) (3,71); 98 x 104 -> 134 (dx 30 =
// interval 4); 99 x/2 68 -> 128 (dx 120 = interval 1);
// 100 bat changes > basic changes; 101 first stun 0, second ~89
// (stun read after the hit frame's decrement; was ~44 before the
// 2026-12-02 light-bullet retune raised the base stun 45 -> 90);
// 102 alive 0.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1100, 0},
};
#elif defined(AUTOTEST_KBULLET)
// Karen light-bullet retune (2026-12-02 ruling): range 2 -> 3
// cells, cooldown 55 -> 90 f, stun chain 45/22/11 -> 90/45/22 f,
// 180 f guard after the 3rd hit unchanged. Staged duel: Karen
// pinned on paint at (13,13), a type-0 enemy pinned at (16,13)
// (Chebyshev distance 3 -- OUT of the old range 2). Between hits
// the script zeroes her cooldown and the enemy's stun so each
// chain step is observed in isolation.
// Pass: 162 = (1, ~90) range-3 hit with full stun; 163 = (~90, 0)
// cooldown set at fire; 164 = (2, ~45); 165 = (3, ~22);
// 166 = (~180, 0) guard armed, chain reset; 167 = (4, 0) the
// guard lets the hit land (flash/count) but blocks the stun.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {700, 0},
};
#elif defined(AUTOTEST_KAREN)
// Autonomy test (2026-12-03 ruling): Karen autonomous + paint
// help, staged in autotestHeld on the fixed floor-1 map (row 13
// cleared to plain floor, a painted strip at (10..14, 13)).
// Phase A: enemy at (16,13) -- she walks to the BFS-nearest
// firing cell (13,13) on her own, stops and shoots; the enemy
// cell touches no paint, so a hit must NOT paint.
// Phase B: enemy at (15,13) -- its cell touches the strip, so
// the next hit paints exactly that one cell.
// Phase C: a bomb at her cell -- the flee must work as before.
// Phase D: karenSetAutonomy(0) -- the legacy follow must walk
// her to the player's cell exactly as before.
// Pass: 184 = (hits >= 1, paint delta 0); 188 = (13, 13);
// 185 = (1, 1); 186 = (1, 3); 187 = (14, 13).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1750, 0},
};
#elif defined(AUTOTEST_SPEED)
// Speed-unit test (2026-12-02 ruling): player speed in 0.5 px
// units -- base 2.0, +0.5 per speed item (cap 2). Staged in
// autotestHeld on the fixed floor-1 map: a cleared lane on row 13,
// the player teleported to (1,13) and KEY_RIGHT held for exactly
// 32 frames per phase, with itemMods.speed set to 0 / 1 / 2
// between phases. Displacement over 32 frames must be exactly
// 64 px (2.0/frame), 80 px (2.5) and 96 px (3.0) -- the even
// frame count makes the 2.5 average phase-independent.
// Pass: 168 = (64, 0), 169 = (80, 1), 170 = (96, 2).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {16, 0},                        // setup lands at frame 40 (hook)
  {32, KEY_RIGHT},                // frames 40..71: phase A (speed 0)
  {4, 0},                         // log + setup B at frame 76 (hook)
  {32, KEY_RIGHT},                // frames 76..107: phase B (speed 1)
  {4, 0},                         // log + setup C at frame 112 (hook)
  {32, KEY_RIGHT},                // frames 112..143: phase C (speed 2)
  {4, 0},                         // final log at frame 148 (hook)
  {200, 0},
};
#elif defined(AUTOTEST_NEWTYPES)
// Phase E P8 route-species test: everything is staged in
// autotestHeld on the fixed floor-1 map (the species themselves
// only spawn on danger-route 4F/6F; the tier assignment is unit-
// checked directly at the end). Four phases on en[0]: ink octopus
// stripping, lantern wisp wall-phasing, gear roller telegraph +
// charge, prism mimic disguise / reveal / chase.
// Pass: 172 = painted count drops >= 4; 173 = wisp min row <= 9
// (crossed the pillar cell (8,10)); 174 = (0, .) telegraph east;
// 175 = (0, >= 22) charge end cell; 176 = (0, 14) mimic unmoved
// and disguised; 177 = reveal (logged in enemy.c); 178 = (1, 0)
// revealed; 179 = mimic chased to cell <= 10; 180 = (8, 9);
// 181 = (10, 11); 182 = (-1, base); 183 = (8, 9) via the slot
// composition.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {2400, 0},
};
#elif defined(AUTOTEST_ITEMS)
// Ruling 43 stage 2 (items): deterministic drop rolls via the
// dedicated item stream (seed 65 -> roll 14 = drop, kind roll 65 %
// ITEM_KINDS = kind 2; seed 2 -> roll 76 = no drop). Soft blocks are
// staged on the F1 spawn row and destroyed one at a time; then a
// pickup, a real contact hit and the per-floor cap are checked.
// (The frame-400 phase proved the barrier shield until the item
// was retired by the 2026-12-03 ruling; cause93 went with it.)
// Pass: 94 x2 (kind 2), 96 snapshots (1,1) (1,1) (2,2), 95 (kind 2,
// speed 1), 98 (hp drops by the hit), 99 (active 1, drops 3 = capped).
// (P2: the pool grew to ITEM_KINDS=7 with the kick glove, so the
// staged seed changed 10 -> 65 to keep the same drop + kind 2.)
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {800, 0},
};
#elif defined(AUTOTEST_PICKUP)
// Pickup-banner test (2026-12-03 ruling): staged in autotestHeld
// on the fixed floor-1 map. An item is placed on the player's own
// cell, so the pickup fires on the next frame; the banner state
// is logged (cause190 = (msgKind, pickupKind)) and the banner
// itself is verified from screenshots (verify/itemwork_gate).
// Two kinds are exercised: 2 (speed, a sprItem icon) and 7
// (punch glove, the 4bpp icon path). firstBombDone is forced so
// the prompt banner does not mask the pickup banner (in real
// play a drop can only exist after the first bomb anyway).
// Pass: 190 = (15, 2), 191 = (15, 7), 192 = (0, .) timer spent.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {400, 0},
};
#elif defined(AUTOTEST_KICK)
// P2 kick test (ruling 29, paint bound removed by the 2026-12-04
// ruling): staged in autotestHeld -- a bomb rests at (2,13) on a
// painted lane (2..8,13); (9..11,13) are cleared floor left
// unpainted, and a hard block stands at (12,13). Phase A (no
// glove): the player pushes right into the bomb for ~110f; it
// must NOT move (cause103 = (2,-1)). The glove is granted at
// frame 154 (applyItem(6)); phase B keeps pushing: the bomb must
// slide east ACROSS the unpainted cells and settle on the last
// free cell before the hard block (cause104 = (11,-1)), and the
// cells it crossed must still be unpainted -- a slide never
// paints (cause105 = (kick 1, crossed-painted count 0)).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {20, 0},                       // setup lands at frame 40 (hook)
  {110, KEY_RIGHT},              // phase A: push without the glove
  {170, KEY_RIGHT},              // phase B: glove granted at 154
  {220, 0},
};
#elif defined(AUTOTEST_HEROGUN)
// Hero gun test (2026-12-04 ruling): staged in autotestHeld on
// the fixed floor-1 map. Phase 1: a cleared unpainted lane on
// row 13, the player at (1,13) facing east, a stunned enemy at
// (5,13) -- the far edge of the 4-cell range. Holding B must
// paint the four cells ahead (2..5,13)
// and kill the enemy with the second shot (damage 2 on the x4
// scale): cause193 = (painted 2..5 count 4, enemy alive 0). The
// number of cause190 (shot fired) entries over the 190f hold
// also pins the 24f cooldown (~8 shots). Phase 2: a soft block
// staged at (4,13) must stop the shot without breaking: cause194
// = (painted 2..3 count 2, kind at (4,13) still 3, (5,13)
// unpainted 0). Phase 3: with the sleep timer poked on, holding B
// must not fire at all: cause195 = (repainted count 0, no shot
// active 0).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {190, KEY_B},                  // phase 1: fire east down the lane
  {50, 0},                       // phase-2 staging lands at 230
  {170, KEY_B},                  // phase 2: the soft block stops it
  {40, 0},                       // sleep poked at 450
  {130, KEY_B},                  // phase 3: asleep -- no shots
  {80, 0},
};
#elif defined(AUTOTEST_GUNFIX)
// DIAGNOSTIC (2026-12-04 gunfix): real-play firing conditions the
// HEROGUN scenario never exercised -- the player is NOT at a cell
// centre. Staged in autotestHeld on the fixed floor-1 map.
//   case A (stage 30):  centre (y offset 8), fire east -> cause210
//   case B (stage 130): y offset 2, fire east          -> cause211/212
//   case C (stage 230): y offset 5, fire east          -> cause214
//   case D (stage 330): y offset 2, fire north         -> cause215
//   case E (stage 430): moving east while holding B    -> cause216
// cause217 logs (player y offset, bullet start row) at each staging.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {86, KEY_B}, {20, 0},
  {80, KEY_B}, {20, 0},
  {80, KEY_B}, {20, 0},
  {80, KEY_B}, {20, 0},
  {80, KEY_RIGHT | KEY_B}, {40, 0},
};
#elif defined(AUTOTEST_TIMER)
// P3 floor time limit test (ruling 2026-11-30): staged in
// autotestHeld -- the countdown is poked to 30f three times.
// Expiry 1 (alive 3): burst of 3 lands, alive back to the cap of 6
// (cause106 = (3,6); cause107 = (6, expired 1)). Expiry 2 (alive
// already at cap): burst adds 0 but the expiry still counts and
// re-arms (cause106 = (0,6); cause108 = (6, 2)). Expiry 3 (stairs
// open, alive 4): reinforcements are stopped, so the burst is
// suppressed (cause106 = (0,4); cause109 = (4, 3)).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {560, 0},
};
#elif defined(AUTOTEST_LOUIE)
// Phase E P5 Louie test: everything is staged in autotestHeld on
// the real generated 2F -- rescue (cause118/119), follow, the three
// colour specials (cause123/124), the shoulder-block (cause120/121)
// and the 30% reappearance rolls (cause122). The script itself
// only starts the run and idles.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {2600, 0},
};
#elif defined(AUTOTEST_GUN)
// Phase E P6 Pico gun test: staged in autotestHeld on the real
// generated 4F -- placement (cause128), the reach event + choice
// (state 8, shared handler picks PIERCE: cause129), a piercing
// duel (one shot, two lined-up enemies: cause132/133), a rapid
// duel via picoTestSetMode (cause134), and the uninstall check
// (cause130 back to mode 0). The script only starts the run.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1400, 0},
};
#elif defined(AUTOTEST_SHOTS)
// Sprite-integration screenshot staging: the bot only starts the
// run; every scene is arranged in autotestHeld (enemy row on F1,
// eater / stripper / rival spawned on F1 like the MIDBOSS / RIVAL
// scenarios do, dragon on the real F8 arena). Ruling 43 adds scene
// F: the real 5F darkness floor (brazier / shroom deco) and scene
// G: items + new enemy types staged on F1 (stages 2-3).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {2100, 0},
};
#elif defined(AUTOTEST_TRAP)
// Phase C2 trap + ruling-28 revive-safety test: arranged in
// autotestHeld. Pass = cause4 (trap blast hurt), cause53 (sleeping),
// cause54 (warped far), cause55 (Karen revived safe + invulnerable).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1100, 0},
};
#elif defined(AUTOTEST_TRAPBREAK)
// 2026-12-02 ruling (traps are destructible): staged in
// autotestHeld on the fixed floor-1 map. Pass = cause135 (a blast
// destroyed the trap on its cell, which still painted), cause136
// (stepping onto the destroyed cell does nothing), cause137 (a
// sliding bomb destroyed the trap it passed over), cause138 (with
// the feature switched OFF a blast leaves the trap intact) and
// cause140 (that intact trap still fires when stepped on).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {700, 0},
};
#elif defined(AUTOTEST_PUNCH)
// Punch glove test (2026-12-02 ruling): staged in autotestHeld --
// three soft blocks in a row at (4..6,13), the player facing east
// from (3,13). Phase A (no glove): an R press at frame 50 must do
// nothing (cause142 = (3,0)). The glove is granted at frame 100;
// the R press at 119 breaks ONLY the faced block, without painting
// it and without an item drop even on a drop-sure item seed
// (cause141 = (4,13); cause143 = (0,0); cause146 = (0,0)). The
// player is then moved to (4,13) and R is pressed again at 138,
// inside the 30f cooldown: the next block must survive (cause144 =
// (3,1)). After the cooldown, the press at 180 breaks it, and the
// block behind it is untouched (cause141 = (5,13); cause145 =
// (0,3)).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {26, 0},                       // setup lands at frame 40 (hook)
  {1, KEY_R},                    // frame 50: phase A press (no glove)
  {29, 0},
  {39, 0},                       // glove granted at frame 100 (hook)
  {1, KEY_R},                    // frame 119: punch 1 -> (4,13)
  {18, 0},                       // player moved to (4,13) at frame 130
  {1, KEY_R},                    // frame 138: inside cooldown, blocked
  {41, 0},
  {1, KEY_R},                    // frame 180: punch 2 -> (5,13)
  {220, 0},
};
#elif defined(AUTOTEST_BUMPER)
// Bomb-bumper test (phase E P7 / E7, F5): staged in autotestHeld
// on the fixed floor-1 map -- a launcher at (4,13) firing east at
// a bumper pad at (10,13), the player parked in the return path
// at (1,13) and an enemy pinned in the blast cross at (3,13).
// Pass = cause151 (installation adopted, dir east), cause149
// (bounce at the pad), cause152 (bounced, witness cell still
// unpainted), cause150 (explosion at the west wall cell (1,13)),
// cause153 (the NEUTRAL blast hurt the player AND killed the
// enemy), cause154 (the witness cell painted by that blast, bomb
// spent) and cause155 (with the feature disabled, no launch).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1000, 0},
};
#elif defined(AUTOTEST_CORRIDOR)
// Corridor ruling test (2026-12-02): everything is staged in
// autotestHeld on the real generated floors -- a placement audit
// over 1F..6F (cause156), terrain-speed trials on a straight room
// run (cause159/160), a free-roam window at a room door cell
// (cause157), a corridor-escape probe (cause158) and the
// ruling-OFF window (cause161). The script only starts the run.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {3050, 0},
};
#elif defined(AUTOTEST_GIMMICK)
// Step 3 floor-gimmick test (water / conveyor / darkness), arranged
// in autotestHeld on the fixed floor-1 map. Pass = cause80 (water is
// solid, kind 5), cause81 (blast crosses water: the water cell stays
// unpainted, the cell beyond is painted), cause82 (the player stops
// at the water's edge, cell (4,13)), cause83 (the conveyor carried
// the player +x), cause84 (a far cell renders as a dark tile while
// the player's lit cell does not).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {76, 0},                       // setup + blast (hooks at 40 / 100)
  {80, KEY_RIGHT},               // walk east into the water (100..180)
  {220, 0},                      // conveyor (200..250) + darkness (260)
};
#elif defined(AUTOTEST_MIDBOSS)
// Step 4 mid-boss test, arranged in autotestHeld. Pass = cause85
// pair (painted count drops while the eater crosses painted floor),
// cause86 pair (the stripper's 3x3 strip removes paint), cause72 x2
// + cause87 (two light bullets crush the telegraph into a stun),
// cause88 (eater defeated by a blast: inactive + medal bit 8),
// cause89 (stripper defeated: medal bit 9).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1000, 0},
};
#elif defined(AUTOTEST_RIVAL)
// Step 5 rival test, arranged in autotestHeld. Pass = cause74 (the
// rival's telegraphed kick fired) + cause90 (the bomb slid east
// from (16,7) and came to rest at cx 19, before the soft block),
// cause91 (a light bullet stunned him, HP untouched at 12),
// cause92 (blast defeat: inactive + medal bit 10).
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1000, 0},
};
#elif defined(AUTOTEST_EASYRDV)
// Phase C3 / ruling 26 test: EASY autonomous rendezvous. Karen is
// placed on a painted island cut off from the stairs, the stairs are
// forced open and the player waits ON the stairs. Pass = cause57
// (the run left the play state = rendezvous completed) with cause56
// progress logs showing Karen painting her way across.
static const Seg SCRIPT[] = {
  {10, 0}, {2, KEY_START}, {12, 0},
  {1500, 0},
};
#else
// Clear-route verification bot: BFS-steered (not fixed timing), so enemy
// knockback cannot desync it. It paints a snake of odd rows until the rate
// reaches 50% AND a painted path connects Karen to the stairs, then walks
// to the stairs and waits for Karen to arrive (rendezvous condition).
static s16 botDist[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
static u8 botQX[COLS * ROWS], botQY[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
static u8 bPathX[COLS * ROWS], bPathY[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
static int bPathLen = 0, bPathIdx = 0, bPathTx = -1, bPathTy = -1;

static int botPassable(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  if (cellSolid(cx, cy)) return 0;
  if (bombAt(cx, cy)) return 0;
  if (blast.active && blast.cells[cy][cx]) return 0;
  return 1;
}

// BFS path for the player to (tx,ty); returns 1 if a path was built.
static int botBuildPath(int tx, int ty) {
  int sx = fcellX(pl.p.x), sy = fcellY(pl.p.y);
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) botDist[y][x] = -1;
  int head = 0, tail = 0;
  botDist[sy][sx] = 0;
  botQX[tail] = (u8)sx; botQY[tail] = (u8)sy; tail++;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  while (head < tail) {
    int cx = botQX[head], cy = botQY[head]; head++;
    if (cx == tx && cy == ty) break;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (botDist[ny][nx] >= 0) continue;
      if (!botPassable(nx, ny) && !(nx == tx && ny == ty && !cellSolid(nx, ny))) continue;
      botDist[ny][nx] = botDist[cy][cx] + 1;
      botQX[tail] = (u8)nx; botQY[tail] = (u8)ny; tail++;
    }
  }
  if (botDist[ty][tx] < 0) { bPathLen = 0; return 0; }
  static u8 revX[COLS * ROWS], revY[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
  int n = 0, cx = tx, cy = ty;
  while (!(cx == sx && cy == sy)) {
    revX[n] = (u8)cx; revY[n] = (u8)cy; n++;
    int dcur = botDist[cy][cx], moved = 0;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (botDist[ny][nx] == dcur - 1) { cx = nx; cy = ny; moved = 1; break; }
    }
    if (!moved) { bPathLen = 0; return 0; }
  }
  bPathLen = n; bPathIdx = 0;
  for (int i = 0; i < n; i++) { bPathX[i] = revX[n - 1 - i]; bPathY[i] = revY[n - 1 - i]; }
  bPathTx = tx; bPathTy = ty;
  return 1;
}

// held key to move along the built path; sets *arrived when done
static u16 botFollow(int *arrived) {
  *arrived = 0;
  if (bPathIdx >= bPathLen) { *arrived = 1; return 0; }
  int tx = centerOf(bPathX[bPathIdx]), ty = centerOf(bPathY[bPathIdx]);
  int dx = tx - pl.p.x, dy = ty - pl.p.y;
  if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) { bPathIdx++; return 0; }
  if (dx > 1) return KEY_RIGHT;
  if (dx < -1) return KEY_LEFT;
  if (dy > 1) return KEY_DOWN;
  if (dy < -1) return KEY_UP;
  return 0;
}

static int paintedPathToStairs(void) {
  int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
  bfsPainted(kx, ky, 0);
  for (int y = stairsY - 1; y <= stairsY + 1; y++)
    for (int x = stairsX - 1; x <= stairsX + 1; x++)
      if (x >= 0 && y >= 0 && x < COLS && y < ROWS && bfsDist[y][x] >= 0) return 1;
  return 0;
}

// Bomb spots are generated per floor in botBuildSpots(): a snake over
// one parity lattice (spacing 4 in x, 2 in y), so the blast crosses tile
// the floor. The lattice parity is chosen per floor because stage-2
// floors vary the pillar phase: the standard floors carry pillars on
// (even, even) cells and the bot bombs from (odd, odd) cells, while
// floor 6 carries its pillars on (odd, odd) cells and the bot must bomb
// from (even, even) cells instead. (With the fixed odd lattice the bot
// stalled at 30% on floor 6: most of its spots were pillars.)
typedef struct { u8 x, y; } Spot;
static Spot botSpots[160];
static int botNSpots = 0;

static void botBuildSpots(void) {
  // pick the parity whose lattice cells are passable more often
  int bestP = 1, bestCount = -1;
  for (int p = 0; p <= 1; p++) {
    int n = 0;
    for (int y = 1; y < ROWS - 1; y++)
      for (int x = 1; x < COLS - 1; x++)
        if ((x & 1) == p && (y & 1) == p && !cellSolid(x, y)) n++;
    if (n > bestCount) { bestCount = n; bestP = p; }
  }
  int p = bestP, n = 0, rowIdx = 0;
  for (int y = ROWS - 2; y >= 1 && n < 160; y--) {
    if ((y & 1) != p) continue;
    // snake: alternate the x direction per row; the lattice spans
    // the whole map width (it was hard-coded to the old 25-wide map)
    int xs[16], nx = 0;
    for (int x = (p ? 3 : 2); x < COLS - 1 && nx < 16; x += 4) xs[nx++] = x;
    for (int i = 0; i < nx && n < 160; i++) {
      int x = (rowIdx & 1) ? xs[nx - 1 - i] : xs[i];
      if (cellSolid(x, y)) continue;
      botSpots[n].x = (u8)x; botSpots[n].y = (u8)y; n++;
    }
    rowIdx++;
  }
  botNSpots = n;
}
#define SPOTS botSpots
#define N_SPOTS botNSpots

// Gap painting (route-bot aid for generated floors): when the lattice
// is exhausted but the floor is not clear-ready, the missing piece is
// usually the painted path to the stairs -- generated corridors fall
// between lattice crosses, so no lattice bomb ever paints them
// (observed: the BLESS bot looped mode5 -> mode0 forever at rate 57%
// on a generated F1). botFindPathGap() BFSes over passable cells from
// Karen's cell to the stairs neighbourhood and returns the first
// unpainted cell on that route; bombing it paints it plus its cross,
// so the painted path grows by at least one cell per cycle. If the
// route is fully painted it returns the nearest unpainted passable
// cell instead (rate shortfall). A cell whose bombing failed (no
// retreat / unreachable) is remembered and skipped once; the mark
// clears on the next successful gap bomb or floor change.
//
// Wedge repair (2026-12-03, verify/midgate_p8/FLOORS_BISECT.md): the
// skip-once mark alone is not enough. A bomb placed on the gap cell
// can be kicked away and detonate off-target, painting nothing; the
// old mode-3 completion cleared the failure mark unconditionally, so
// the same cell was reselected forever (post-punch FLOORS wedge).
// Now every gap cycle ends through botGapCycleEnd(): if the gap cell
// is still unpainted, the failure mark STAYS on it. A cycle that also
// made no overall progress (paintedCount did not grow since the
// target was chosen -- kicked-away bombs, unreachable cells) is
// counted per cell, and a cell with 2 no-progress cycles is
// blacklisted for the rest of the floor and skipped by both scans
// in botFindPathGap(). A cell's record is dropped as soon as one of
// its cycles succeeds or makes progress; if the table ever fills,
// the weakest (fewest-strike, never a banned) record is evicted.
// The table is sized for every paintable cell of a floor: an early
// 32-entry version filled up with one-strike records on 7F (rival
// kicking bombs around) before the wedged cells could earn their
// second strike, which silently disabled the blacklist there.
static int gapActive = 0;
static Spot gapSpot;
static int gapFailX = -1, gapFailY = -1;
static int gapBasePainted = 0;   // paintedCount when the gap target was chosen
#define GAP_BAD_MAX 256
// The record table lives in .sbss (EWRAM), not .bss: pre-P8 trees had
// only ~900B of AUTOTEST stack margin, and a few hundred bytes of new
// .bss pushed the deepest bot frames into .data (illegal-opcode
// crash on the post-punch tree). Project rule: large new buffers go
// to EWRAM.
static int gapBadX[GAP_BAD_MAX] __attribute__((section(".sbss"), aligned(4)));
static int gapBadY[GAP_BAD_MAX] __attribute__((section(".sbss"), aligned(4)));
static int gapBadFails[GAP_BAD_MAX] __attribute__((section(".sbss"), aligned(4)));
static int gapBadN = 0;          // per-floor no-progress records (reset on floor change)

// Immobility watchdog (2026-12-03, same repair): the preserved
// pre-P8 trees additionally wedge on 7F with the player completely
// immobile -- a movement key is issued every frame, yet the
// position never changes (no bomb, blast, sleep or terrain block
// at fault; see FLOORS_BISECT.md). The bot had no escape keyed on
// POSITION progress: the mode-0 timeout rotates targets only
// every 1500f. Track the player position while in mode 0; 480f
// without a single pixel of movement while botFollow is asking
// for one abandons the current target through the same failure
// path as a path-build failure (a gap cycle records a
// no-progress strike, so a pinning cell blacklists itself after
// two pins). In mode 4 (walk to the stairs front) a pin instead
// falls back to mode 0's gap-painting evaluation, the same last
// resort mode 5 uses. Modes that legitimately stand still
// (2/3/5) never accumulate the counter.
static int botLastPlX = -1, botLastPlY = -1, botStillT = 0;

static int botGapBadIdx(int x, int y) {
  for (int i = 0; i < gapBadN; i++)
    if (gapBadX[i] == x && gapBadY[i] == y) return i;
  return -1;
}

static int botGapBanned(int x, int y) {
  int i = botGapBadIdx(x, y);
  return i >= 0 && gapBadFails[i] >= 2;
}

static void botGapBadRemove(int i) {
  gapBadN--;
  gapBadX[i] = gapBadX[gapBadN];
  gapBadY[i] = gapBadY[gapBadN];
  gapBadFails[i] = gapBadFails[gapBadN];
}

// End one gap cycle for cell (x, y). cellPainted = the gap cell
// itself is painted now (only possible at mode-3 completion).
static void botGapCycleEnd(int x, int y, int cellPainted) {
  int i = botGapBadIdx(x, y);
  if (cellPainted) {
    gapFailX = -1; gapFailY = -1;   // mark clears on a successful gap bomb
    if (i >= 0) botGapBadRemove(i);
    return;
  }
  gapFailX = x; gapFailY = y;       // failed cell stays marked (fix 1)
  if (paintedCount() > gapBasePainted) {
    // the bomb went off somewhere else and still painted new cells:
    // progress was made, so forget this cell's strikes
    if (i >= 0) botGapBadRemove(i);
    return;
  }
  if (i < 0) {
    if (gapBadN >= GAP_BAD_MAX) {
      // Table full: evict the weakest record (fewest strikes; a
      // banned cell's record is never evicted). If every record is
      // banned, give up recording this cell.
      int victim = -1;
      for (int j = 0; j < gapBadN; j++)
        if (gapBadFails[j] < 2 &&
            (victim < 0 || gapBadFails[j] < gapBadFails[victim]))
          victim = j;
      if (victim < 0) return;
      botGapBadRemove(victim);
    }
    i = gapBadN++;
    gapBadX[i] = x; gapBadY[i] = y; gapBadFails[i] = 0;
  }
  if (gapBadFails[i] < 2) gapBadFails[i]++;
}

static int botFindPathGap(int *gx, int *gy) {
  int sx = fcellX(ka.p.x), sy = fcellY(ka.p.y);
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++) botDist[y][x] = -1;
  int head = 0, tail = 0;
  botDist[sy][sx] = 0;
  botQX[tail] = (u8)sx; botQY[tail] = (u8)sy; tail++;
  static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
  while (head < tail) {
    int cx = botQX[head], cy = botQY[head]; head++;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (botDist[ny][nx] >= 0) continue;
      if (cellSolid(nx, ny)) continue;
      botDist[ny][nx] = botDist[cy][cx] + 1;
      botQX[tail] = (u8)nx; botQY[tail] = (u8)ny; tail++;
    }
  }
  int tx = -1, ty = -1, td = 0x7FFF;
  for (int y = stairsY - 1; y <= stairsY + 1; y++)
    for (int x = stairsX - 1; x <= stairsX + 1; x++) {
      if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
      if (botDist[y][x] >= 0 && botDist[y][x] < td) { td = botDist[y][x]; tx = x; ty = y; }
    }
  if (tx < 0) return 0;
  static u8 revX[COLS * ROWS], revY[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
  int n = 0, cx = tx, cy = ty;
  while (!(cx == sx && cy == sy)) {
    revX[n] = (u8)cx; revY[n] = (u8)cy; n++;
    int dcur = botDist[cy][cx], moved = 0;
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
      if (botDist[ny][nx] == dcur - 1) { cx = nx; cy = ny; moved = 1; break; }
    }
    if (!moved) return 0;
  }
  for (int i = n - 1; i >= 0; i--) {
    int x = revX[i], y = revY[i];
    if (!painted[y][x] && !(x == gapFailX && y == gapFailY) &&
        !botGapBanned(x, y)) { *gx = x; *gy = y; return 1; }
  }
  int bd = 0x7FFF;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++)
      if (botDist[y][x] > 0 && !painted[y][x] && botDist[y][x] < bd &&
          !(x == gapFailX && y == gapFailY) &&
          !botGapBanned(x, y)) { bd = botDist[y][x]; *gx = x; *gy = y; }
  return bd != 0x7FFF;
}

static int botMode = 0;   // 0 goto spot, 1 place, 2 goto retreat, 3 wait blast,
                          // 4 goto stairs front, 5 wait Karen, 6 goto stairs
static int botSpot = 0, botTimer = 0, botLoggedMode = -1;
static int retreatX = 0, retreatY = 0;
static int botFleeRun = 0, botFleeMute = 0;   // anti-stall: see botHeld

static int clearReady(void) {
  return ratePercent() >= openRateNow() && paintedPathToStairs();
}

static u16 botHeld(void) {
  int arrived;
  // a new floor was loaded (transition or new run): forget the old
  // floor's painting plan and start the snake from the first spot
  if (floorChanged) {
    floorChanged = 0;
    botBuildSpots();   // per-floor spot lattice (pillar phase varies)
    botMode = 0; botSpot = 0; botTimer = 0; bPathTx = -1; botLoggedMode = -1;
    botFleeRun = 0; botFleeMute = 0;
    gapActive = 0; gapFailX = -1; gapFailY = -1;
    gapBadN = 0;   // the gap blacklist is per-floor
    botLastPlX = -1; botStillT = 0;   // immobility watchdog reset
  }
  if (botMode != botLoggedMode) {
    botLoggedMode = botMode;
    dbgLog(4, botMode, botSpot);
  }
  botTimer++;
  // Immobility watchdog: count frames with zero position change
  // (modes 0 and 4 -- the two walk-to-a-target modes; the counter
  // is held at 0 in every other mode).
  if (pl.p.x == botLastPlX && pl.p.y == botLastPlY) {
    if (botMode == 0 || botMode == 4) botStillT++;
  } else {
    botLastPlX = pl.p.x; botLastPlY = pl.p.y; botStillT = 0;
  }
  // Flee from nearby enemies (not while a bomb fuse is burning: modes 2/3).
  // The bot has no combat evasion of its own; walking into slimes costs HP.
  // Anti-stall: an enemy hovering at the edge of flee range makes the
  // bot oscillate (flee right, path left) with zero net progress, and a
  // strictly-consecutive flee counter never fills because flee and
  // follow frames alternate (observed on floor 2: no painting at all,
  // death by contact). Count flee frames with +2 / -1 decay instead;
  // at the threshold, mute fleeing for 300 frames so the bot pushes
  // through (it may take a hit; HP and invulnerability absorb that).
  // The mode-0 timeout also lives below this branch and must stay
  // reachable, which the mute guarantees.
  if (botFleeMute > 0) botFleeMute--;
  // (mode 5 is excluded too: fleeing there drags the player away from
  // the stairs front and Karen faithfully follows the player, so the
  // rendezvous never happens -- observed as an endless mode-5 wait on
  // the 8-floor route. Standing ground is safe: the scenario ROMs make
  // the player invulnerable, and the plain bot has HP + invuln time.)
  // The invulnerable route scenarios (FLOORS/BLESS) skip fleeing
  // entirely: contact can neither damage nor knock back an invulnerable
  // player, so the detours and 300-frame mutes are pure overhead and
  // stretched an 8-floor route past 2700 s of wall time at stage 2.
#if defined(AUTOTEST_FLOORS) || defined(AUTOTEST_BLESS) || \
    defined(AUTOTEST_ROUTE)
  if (0) {
#else
  if (botMode != 2 && botMode != 3 && botMode != 5 && botFleeMute == 0) {
#endif
    Enemy *ne = 0; int nd = 9999;
    for (int i = 0; i < MAX_ENEMIES; i++) {
      if (!en[i].alive) continue;
      int dx = pl.p.x - en[i].p.x; if (dx < 0) dx = -dx;
      int dy = pl.p.y - en[i].p.y; if (dy < 0) dy = -dy;
      int d = dx > dy ? dx : dy;
      if (d < nd) { nd = d; ne = &en[i]; }
    }
    if (ne && nd < 44) {
      botFleeRun += 2;
      if (botFleeRun > 240) {
        botFleeRun = 0; botFleeMute = 300;
        dbgLog(38, botSpot, botMode);   // flee-stall escape was used
      } else {
        bPathTx = -1;   // force a path rebuild once clear
        int dx = pl.p.x - ne->p.x, dy = pl.p.y - ne->p.y;
        int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
        if (adx >= ady) return dx > 0 ? KEY_RIGHT : KEY_LEFT;
        return dy > 0 ? KEY_DOWN : KEY_UP;
      }
    } else if (botFleeRun > 0) botFleeRun--;
  }
  switch (botMode) {
    case 0: {   // GOTO spot (or finish painting)
      if (!gapActive &&
          (botSpot >= N_SPOTS || (botSpot > 0 && clearReady()))) {
        // Lattice exhausted (or clear-ready): if the floor is not
        // clear-ready, bomb the painted-path gap instead of heading
        // for the stairs (see botFindPathGap).
        int gx, gy;
        if (!clearReady() && botFindPathGap(&gx, &gy)) {
          gapActive = 1; gapSpot.x = (u8)gx; gapSpot.y = (u8)gy;
          gapBasePainted = paintedCount();
          botTimer = 0; bPathTx = -1;
          dbgLog(51, gx, gy);   // gap-paint target
        } else {
          botMode = 4; botTimer = 0; bPathTx = -1; return 0;
        }
      }
      Spot s = gapActive ? gapSpot : SPOTS[botSpot];
      if (!(bPathTx == s.x && bPathTy == s.y) || bPathIdx >= bPathLen ||
          (botTimer % 240) == 0)
        if (!botBuildPath(s.x, s.y)) {
          if (gapActive) { botGapCycleEnd(s.x, s.y, 0); gapActive = 0; }
          else botSpot++;
          botTimer = 0; bPathTx = -1; return 0;
        }
      u16 k = botFollow(&arrived);
      if (arrived) { botMode = 1; botTimer = 0; }
      if (botTimer > 1500) {
        dbgLog(10, botSpot, (fcellY(pl.p.y) << 4) | fcellX(pl.p.x));
        if (gapActive) { botGapCycleEnd(s.x, s.y, 0); gapActive = 0; }
        else botSpot++;
        botTimer = 0; bPathTx = -1;
      }
      return k;
    }
    case 1: {   // PLACE on the spot cell
      Spot s = gapActive ? gapSpot : SPOTS[botSpot];
      if (!(fcellX(pl.p.x) == s.x && fcellY(pl.p.y) == s.y)) { botMode = 0; botTimer = 0; return 0; }
      // Choose a retreat cell OUTSIDE the bomb's blast cross. (Diagonals of
      // a spot are all pillars on this grid, so the escape is an L-path:
      // 2 along the row, then 1 turn -- the fuse allows crossing the arm.)
      static u8 cross[ROWS][COLS];
      for (int y = 0; y < ROWS; y++) for (int x = 0; x < COLS; x++) cross[y][x] = 0;
      cross[s.y][s.x] = 1;
      static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
      for (int d = 0; d < 4; d++)
        for (int st = 1; st <= BOMB_RANGE; st++) {
          int cx = s.x + DX[d] * st, cy = s.y + DY[d] * st;
          if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) break;
          u8 k = cellKind[cy][cx];
          if (k == 1 || k == 2) break;
          cross[cy][cx] = 1;
          if (k == 3) break;
        }
      static const int CAND[8][2] = {
        {2,1},{2,-1},{-2,1},{-2,-1},{1,2},{1,-2},{-1,2},{-1,-2}
      };
      retreatX = -1;
      for (int i = 0; i < 8; i++) {
        int rx = s.x + CAND[i][0], ry = s.y + CAND[i][1];
        if (rx < 0 || ry < 0 || rx >= COLS || ry >= ROWS) continue;
        if (cellSolid(rx, ry) || cross[ry][rx]) continue;
        if (botBuildPath(rx, ry) && bPathLen <= 8) { retreatX = rx; retreatY = ry; break; }
      }
      if (retreatX < 0) {
        // Widen the search: any passable non-cross cell within the
        // same path-length budget, e.g. straight back along a 1-wide
        // corridor (all fixed CAND offsets are diagonal-ish and fail
        // there; generated floors have such corridors).
        for (int ring = 2; ring <= 5 && retreatX < 0; ring++)
          for (int dx = -ring; dx <= ring && retreatX < 0; dx++)
            for (int dy = -ring; dy <= ring; dy++) {
              int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
              if (adx + ady != ring) continue;
              int rx = s.x + dx, ry = s.y + dy;
              if (rx < 0 || ry < 0 || rx >= COLS || ry >= ROWS) continue;
              if (cellSolid(rx, ry) || cross[ry][rx]) continue;
              if (botBuildPath(rx, ry) && bPathLen <= 8) { retreatX = rx; retreatY = ry; break; }
            }
      }
      if (retreatX < 0) {
        dbgLog(13, s.x, s.y);
        if (gapActive) { botGapCycleEnd(s.x, s.y, 0); gapActive = 0; }
        else botSpot++;
        botMode = 0; botTimer = 0; return 0;
      }
      dbgLog(6, s.x, s.y);
      botMode = 2; botTimer = 0; bPathTx = -1;
      return KEY_A;
    }
    case 2: {   // GOTO retreat
      if (!(bPathTx == retreatX && bPathTy == retreatY))
        botBuildPath(retreatX, retreatY);
      u16 k = botFollow(&arrived);
      if (arrived || botTimer > 400) { botMode = 3; botTimer = 0; }
      return k;
    }
    case 3: {   // WAIT for the bomb to fully detonate
      int busy = blast.active;
      for (int i = 0; i < MAX_BOMBS; i++) if (bombs[i].active) busy = 1;
      if (!busy && botTimer > 15) {
        dbgLog(7, ratePercent(), paintedCount());
        if (gapActive) {
          // fix 1: success only if the gap cell itself got painted;
          // a bomb kicked off-target leaves the failure mark in place
          botGapCycleEnd(gapSpot.x, gapSpot.y,
                         painted[gapSpot.y][gapSpot.x] ? 1 : 0);
          gapActive = 0;
        }
        else botSpot++;
        botMode = 0; botTimer = 0; bPathTx = -1;
      }
      if (botTimer > 600) {
        if (gapActive) {
          botGapCycleEnd(gapSpot.x, gapSpot.y,
                         painted[gapSpot.y][gapSpot.x] ? 1 : 0);
          gapActive = 0;
        }
        else botSpot++;
        botMode = 0; botTimer = 0; bPathTx = -1;
      }
      return 0;
    }
    case 4: {   // GOTO a passable cell next to the stairs ("in front")
      // The cell below the stairs is a pillar on floor 3 (stairs at the
      // top-centre), so pick the first passable neighbour instead of a
      // fixed offset: below, left, right, above.
      static const int FX[4] = { 0, -1, 1, 0 }, FY[4] = { 1, 0, 0, -1 };
      int fx = -1, fy = -1;
      // Prefer a PAINTED neighbour: Karen targets the player's own cell
      // when it is painted, which guarantees she steps next to the
      // stairs. Fall back to the first passable neighbour otherwise.
      for (int pass = 0; pass < 2 && fx < 0; pass++)
        for (int d = 0; d < 4; d++) {
          int nx = stairsX + FX[d], ny = stairsY + FY[d];
          if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
          if (cellSolid(nx, ny)) continue;
          if (pass == 0 && !painted[ny][nx]) continue;
          fx = nx; fy = ny; break;
        }
      if (fx < 0) { botMode = 5; botTimer = 0; return 0; }
      // (bPathIdx >= bPathLen matters: reusing a CONSUMED path to the
      // same target cell makes botFollow report arrival instantly
      // wherever the player stands, which wedged the rendezvous in a
      // 4<->5 oscillation on a 32x32 floor whose lattice spot equalled
      // the stairs-front cell -- found by the 32x32 FLOORS run.)
      if (!(bPathTx == fx && bPathTy == fy) || bPathIdx >= bPathLen ||
          (botTimer % 240) == 0) {
        if (!botBuildPath(fx, fy)) {
          // No route to the stairs front (e.g. the front cell is
          // sealed by blocks): do NOT let botFollow's empty-path
          // arrival bounce us into mode 5 and back forever (the
          // 4<->5 oscillation also starves mode 5's own timeout,
          // since every switch resets botTimer). Fall back to the
          // gap-painting evaluation in mode 0 instead.
          botMode = 0; botSpot = botNSpots; botTimer = 0; bPathTx = -1;
          return 0;
        }
      }
      u16 k = botFollow(&arrived);
      if (botStillT > 480 && k) {
        // Pinned on the way to the stairs front: fall back to the
        // gap-painting evaluation (mode 5's last resort does the
        // same after 5400f). Painting more changes the world --
        // blasts drive the 7F rival off -- instead of pushing
        // against the pin for the full 2400f timeout.
        dbgLog(199, fx, fy);   // immobility watchdog fired (mode 4)
        botMode = 0; botSpot = botNSpots; botTimer = 0; bPathTx = -1;
        botStillT = 0;
        return 0;
      }
      if (arrived) { botMode = 5; botTimer = 0; }
      if (botTimer > 2400) { dbgLog(10, 90, (fcellY(pl.p.y) << 4) | fcellX(pl.p.x)); botTimer = 0; bPathTx = -1; }
      return k;
    }
    case 5: {   // WAIT for Karen to reach the stairs neighbourhood
      if (karenAtStairs()) { botMode = 6; botTimer = 0; bPathTx = -1; return 0; }
      // if we were knocked away from the stairs front (contact knockback
      // can still move an invulnerable player), walk back first
      {
        int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
        int ddx = pcx - stairsX; if (ddx < 0) ddx = -ddx;
        int ddy = pcy - stairsY; if (ddy < 0) ddy = -ddy;
        if (ddx > 1 || ddy > 1) { botMode = 4; botTimer = 0; bPathTx = -1; return 0; }
      }
      if ((botTimer % 1800) == 1799)
        dbgLog(30, (fcellY(ka.p.y) << 4) | fcellX(ka.p.x), ka.down > 0 ? 1 : 0);
      // last resort: paint more (a wider painted region gives Karen a
      // reachable stairs neighbour) instead of waiting forever.
      // Skip the (already complete) lattice and go straight to the
      // gap-painting evaluation in mode 0.
      if (botTimer > 5400) { botMode = 0; botSpot = botNSpots; botTimer = 0; bPathTx = -1; }
      return 0;
    }
    case 6: {   // GOTO the stairs cell itself -> clear
      if (!(bPathTx == stairsX && bPathTy == stairsY) || bPathIdx >= bPathLen)
        botBuildPath(stairsX, stairsY);
      u16 k = botFollow(&arrived);
      if (botTimer > 900) { botMode = 5; botTimer = 0; }
      return k;
    }
  }
  return 0;
}
#ifdef AUTOTEST_RETRY
// Retry regression test (P-01/P-04/P-08): clear run 1 with the normal
// bot, go back to the title, start run 2 and stand still. Run 2 must
// begin from the initial paint only (rate ~3%, stairs closed).
// Run 1 is played invulnerable: what is measured here is the state
// reset between runs, not combat survival (that is the DIE test), and
// with HP carried across 8 floors the mortal bot dies mid-run and the
// reset is never reached (observed at stage 2: game over on floor 2
// with HP 1 carried over). Run 2 stands still and needs no protection.
static int rPhase = 0, rCnt = 0;
static u16 retryBot(void) {
  if (rPhase == 0) {
    pl.invuln = 60; ka.invuln = 60;
    if (dbgState == 2) { rPhase = 1; rCnt = 0; return 0; }   // clear reached
    return botHeld();
  }
  if (rPhase == 1) {          // clear screen -> START -> title
    rCnt++;
    if (dbgState == 0) { rPhase = 2; rCnt = 0; return 0; }
    return rCnt == 5 ? KEY_START : 0;
  }
  if (rPhase == 2) {          // title -> START -> second run
    rCnt++;
    if (dbgState == 1) { rPhase = 3; rCnt = 0; return 0; }
    return rCnt == 5 ? KEY_START : 0;
  }
  if (playFrames == 30 || playFrames == 300) {
    dbgLog(31, ratePercent(), stairsOpen);
    int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
    dbgLog(32, (ky << 4) | kx, painted[ky][kx]);
  }
  return 0;
}
#endif
#ifdef AUTOTEST_BLESS
// Stage-2 blessing verification. The normal bot clears all 8 floors; the
// shared state-4 handler in autotestHeld() picks offer slot 0, and the
// offer is forced to {0,1,2} in this variant, so slot 0 is always card 0
// (blast range +1 / respawn interval -2 s). Per-floor snapshots at
// playFrames==30 log the effective parameters:
//   cause44: blast range / effective respawn interval (s)
//   cause45: opening rate (%) / simultaneous bomb limit
// Floor 1 of run 1 must show the defaults (2 / 15 / 50 / 2); floor 2 must
// show card 0 active (3 / 13 / 50 / 2). After the full clear the bot
// returns to the title and starts run 2: its floor-1 snapshot
// (cause47/48) must show the defaults again -- blessings reset on retry.
// Combat death is not what is measured here (see DIE), so both
// characters are kept invulnerable, as in AUTOTEST_FLOORS.
static int bPhase = 0, bCnt = 0, bSnapFloor = -1, bRun2Logged = 0;
static u16 blessBot(void) {
  if (bPhase == 0) {
    pl.invuln = 60; ka.invuln = 60;
    if (playFrames == 30 && bSnapFloor != curFloor) {
      bSnapFloor = curFloor;
      dbgLog(40, curFloor + 1, ratePercent());
      dbgLog(44, blastRange(), respawnFor(curFloor) / 60);
      dbgLog(45, openRateNow(), maxBombsNow());
    }
    if (dbgState == 2) { bPhase = 1; bCnt = 0; return 0; }   // clear reached
    return botHeld();
  }
  if (bPhase == 1) {          // clear screen -> START -> title
    bCnt++;
    if (dbgState == 0) { bPhase = 2; bCnt = 0; return 0; }
    // Phase C4 inserted the medal screen between clear and title
    // (clear -START-> medals -START-> title), so one press is no
    // longer enough: pulse START every 30 f until the title shows.
    // (Test-bot only; the product flow is unchanged.)
    return (bCnt % 30) == 5 ? KEY_START : 0;
  }
  if (bPhase == 2) {          // title -> START -> second run
    bCnt++;
    if (dbgState == 5 || dbgState == 1) { bPhase = 3; return 0; }
    return bCnt == 5 ? KEY_START : 0;
  }
  // run 2: log floor 1's effective parameters once (must be defaults)
  pl.invuln = 60; ka.invuln = 60;
  if (!bRun2Logged && curFloor == 0 && playFrames == 30) {
    bRun2Logged = 1;
    dbgLog(47, blastRange(), respawnFor(curFloor) / 60);
    dbgLog(48, openRateNow(), maxBombsNow());
  }
  return botHeld();
}
#endif
#ifdef AUTOTEST_ROUTE
// Phase E P4 verification. The invulnerable bot plays from 1F; the
// shared state-7 handler in autotestHeld() steers RIGHT + A at the
// branch, i.e. DANGER after 3F. This bot only observes, during play:
//   cause110 (logged by route.c): the choice (a=1, b=dangerFloor+1=4)
//   on 4F at playFrames==30:
//     cause115: the blessing offered right after the branch (still
//               in blessOffer) -- all three ids in the strong pool
//               {0,1,2} (F2)
//     cause111: (routeDangerActive, routeItemDropPct) = (1, 40)
//     cause112: initial enemy types, 4 bits each in slot order --
//               slots 0/2/4 upgraded to 6, slots 1/3/5 the 4F base
//     cause117: (respawnFor(3)/60, bless.respawn/60 + 2) -- the
//               effective interval must equal 13 + bless - 3 sec
//   on 5F at playFrames==30 (F3: the effect has expired):
//     cause113: (routeDangerActive, routeItemDropPct) = (0, 25)
//     cause116: initial enemy types = the 5F band base, unmodified
// Combat death is not measured here (see DIE), so both characters
// are kept invulnerable, as in AUTOTEST_BLESS.
static int rSnapFloor = -1;
static u16 routeBot(void) {
  pl.invuln = 60; ka.invuln = 60;
  if (dbgState != 1) return 0;
  if (playFrames == 30 && rSnapFloor != curFloor) {
    rSnapFloor = curFloor;
    if (curFloor == 3) {
      dbgLog(115, (blessOffer[0] << 4) | blessOffer[1],
                  blessOffer[2] << 4);
      dbgLog(111, routeDangerActive(), routeItemDropPct());
      dbgLog(112, (en[0].type << 4) | en[1].type,
                  (en[2].type << 4) | en[3].type);
      dbgLog(112, (en[4].type << 4) | en[5].type, 0);
      dbgLog(117, respawnFor(3) / 60, bless.respawn / 60 + 2);
    } else if (curFloor == 4) {
      dbgLog(113, routeDangerActive(), routeItemDropPct());
      dbgLog(116, (en[0].type << 4) | en[1].type,
                  (en[2].type << 4) | en[3].type);
      dbgLog(116, (en[4].type << 4) | en[5].type, 0);
    }
  }
  return botHeld();
}
#endif
#endif
static int scriptFrame = 0;
#if defined(AUTOTEST_DARKVIS) || defined(AUTOTEST_DARK5)
static int dvWantCard = 0;   // scenario -> main loop: show the
                             // floor card (see the DARKVIS block)
#endif
static u16 autotestHeld(void) {
#ifdef AUTOTEST_OP
  // P10 audit build: watch the movie untouched, then press START
  // once at frame 700 (inside cut 3) to prove the skip.
  return (scriptFrame >= 700 && scriptFrame < 702) ? KEY_START : 0;
#endif
  if (scriptFrame < 10) return 0;
  if (scriptFrame < 12) return KEY_START;
  // stage 2 shared states: the floor card (5) needs no input in test
  // ROMs (CARD_FRAMES is 2); the blessing screen (4) is decided with A
  // after a short wait -- every bot takes offer slot 0.
  {
    static int sAge = 0, sLast = -1;
    if (dbgState != sLast) { sLast = dbgState; sAge = 0; }
    sAge++;
#if defined(AUTOTEST_CUTIN) || defined(AUTOTEST_ED)
    // P10 audit builds: never touch the cut-in / ED states -- the
    // natural end (not a skip) is what the audit proves.
    if (dbgState == 11 || dbgState == 12) return 0;
#endif
    if (dbgState == 4) return sAge == 40 ? KEY_A : 0;
    if (dbgState == 8) return sAge == 40 ? KEY_A : 0;   // P6 pico
      // choice: every bot takes PIERCE (cursor starts there), so
      // the gun comes online deterministically in long runs
    if (dbgState == 7) {
      // P4 route choice: every bot takes SAFE (cursor starts there),
      // so pre-P4 event sequences are unchanged; the ROUTE variant
      // alone steers RIGHT first and picks DANGER.
#ifdef AUTOTEST_ROUTE
      if (sAge == 20) return KEY_RIGHT;
#endif
      return sAge == 40 ? KEY_A : 0;
    }
    if (dbgState == 5) return 0;
  }
#if defined(AUTOTEST_PAINT)
  if (scriptFrame == 500) dbgLog(7, ratePercent(), paintedCount());
#endif
#if defined(AUTOTEST_AVOID)
  if (scriptFrame == 500) {
    int kx = fcellX(ka.p.x), ky = fcellY(ka.p.y);
    dbgLog(33, ka.hp, (ky << 4) | kx);   // Karen HP + cell after the blast
    dbgLog(20, maxFrameCost, maxUpdCost);
    dbgLog(21, maxRenCost, maxKarCost);
    dbgLog(22, maxBfsCost, bfsRuns & 0xFF);
  }
#endif
#if defined(AUTOTEST_CHAIN)
  if (scriptFrame == 520) {
    dbgLog(35, ratePercent(), paintedCount());
    dbgLog(20, maxFrameCost, maxUpdCost);
    dbgLog(21, maxRenCost, maxKarCost);
  }
#endif
#if defined(AUTOTEST_HIT)
  // keep Karen downed: her light bullet must not damage the test enemy
  if (scriptFrame >= 24) ka.down = KAREN_DOWN_F;
  // pin enemy 0 inside the blast cross for each blast's full duration
  if ((scriptFrame >= 60 && scriptFrame < 170) ||
      (scriptFrame >= 316 && scriptFrame < 430)) {
    en[0].p.x = centerOf(2); en[0].p.y = centerOf(13);
  }
  if (scriptFrame == 210) dbgLog(36, en[0].hp, en[0].alive);  // after blast 1
  if (scriptFrame == 460) dbgLog(37, en[0].hp, en[0].alive);  // after blast 2
  if (scriptFrame == 520) {
    dbgLog(20, maxFrameCost, maxUpdCost);
    dbgLog(21, maxRenCost, maxKarCost);
    dbgLog(22, maxBfsCost, bfsRuns & 0xFF);
  }
#endif
#if defined(AUTOTEST_BOSS)
  if (scriptFrame == 40) {
    curFloor = 7; loadFloor(7, 3);   // straight to the boss arena
    pl.p.x = centerOf(8); pl.p.y = centerOf(8);
  }
  if (scriptFrame >= 40 && scriptFrame < 460) {
    pl.p.x = centerOf(8); pl.p.y = centerOf(8);
  }
  if (scriptFrame == 60) {
    bossP.x = centerOf(15); bossP.y = centerOf(15);
    bombs[0].active = 1; bombs[0].cx = 15; bombs[0].cy = 15;
    bombs[0].fuse = 10; bombs[0].passThru = 0; bombs[0].sdir = -1;
  }
  if (scriptFrame >= 60 && scriptFrame < 100) {
    bossP.x = centerOf(15); bossP.y = centerOf(15);
  }
  if (scriptFrame == 100) {
    for (int y = 14; y <= 16; y++)
      for (int x = 14; x <= 16; x++) paintCell(x, y);
    bossAtkCd = 1;   // strip fires on the next updateBoss
    dbgLog(70, paintedCount(), 0);
  }
  if (scriptFrame == 140) dbgLog(70, paintedCount(), 1);
  if (scriptFrame == 200) {
    bossHp = 5;              // rage stage 2 (of 8): big move unlocks
    bossBigAlt = 1; bossAtkCd = 1; bossCrush = 0;
    paintCell(17, 15);
    ka.p.x = centerOf(17); ka.p.y = centerOf(15);
  }
  if (scriptFrame >= 200 && scriptFrame < 400) {
    bossP.x = centerOf(15); bossP.y = centerOf(15);
    ka.p.x = centerOf(17); ka.p.y = centerOf(15);
  }
  if (scriptFrame == 320) dbgLog(71, bossState, bossStun > 0 ? 1 : 0);
  if (scriptFrame == 420) {
    bossHp = 1; bossStun = 0; bossState = 0;
    bossP.x = centerOf(15); bossP.y = centerOf(15);
    bombs[0].active = 1; bombs[0].cx = 15; bombs[0].cy = 15;
    bombs[0].fuse = 10; bombs[0].passThru = 0; bombs[0].sdir = -1;
  }
  if (scriptFrame >= 420 && scriptFrame < 460) {
    bossP.x = centerOf(15); bossP.y = centerOf(15);
  }
#endif
#if defined(AUTOTEST_GIMMICK)
  if (scriptFrame >= 24 && scriptFrame < 100) ka.down = KAREN_DOWN_F;
  if (scriptFrame == 40) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000; en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
    cellKind[13][5] = 5; cellKind[12][5] = 5;   // water east of spawn
    dbgLog(80, cellSolid(5, 13), cellKind[13][5]);
    bombs[0].active = 1; bombs[0].cx = 4; bombs[0].cy = 13;
    bombs[0].fuse = 30; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 4 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame >= 40 && scriptFrame < 100) {
    pl.p.x = centerOf(3); pl.p.y = centerOf(11);
  }
  if (scriptFrame == 100) {
    dbgLog(81, painted[13][5], painted[13][6]);
    pl.p.x = centerOf(3); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 190) dbgLog(82, fcellX(pl.p.x), fcellY(pl.p.y));
  if (scriptFrame == 200) {
    convDir[13][3] = 0;   // +x belt under the player's cell
    pl.p.x = centerOf(3); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 250) dbgLog(83, pl.p.x - centerOf(3), convDir[13][3]);
  if (scriptFrame == 260) {
    darkFloor = 1;
    dbgLog(84, cellTileBase(12, 7) == darkBase[0][(12 + 7) & 1] ? 1 : 0,
               cellTileBase(3, 13) == darkBase[painted[13][3] ? 1 : 0][(3 + 13) & 1] ? 1 : 0);
  }
#endif
#if defined(AUTOTEST_MIDBOSS)
  if (scriptFrame >= 24 && scriptFrame < 540) ka.down = KAREN_DOWN_F;
  if (scriptFrame >= 40) { pl.p.x = centerOf(3); pl.p.y = centerOf(11); }
  if (scriptFrame == 40) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000; en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
    for (int y = 5; y <= 9; y++)
      for (int x = 8; x <= 14; x++)
        if (cellKind[y][x] == 0) paintCell(x, y);
    mbSpawn(1, 12, 7);
    dbgLog(85, paintedCount(), 0);
  }
  if (scriptFrame == 400) dbgLog(85, paintedCount(), 1);
  if (scriptFrame == 420) {
    for (int y = 10; y <= 12; y++)
      for (int x = 2; x <= 4; x++)
        if (cellKind[y][x] == 0) paintCell(x, y);
    mbSpawn(2, 12, 7);
    mbAtkCd = 1;
    dbgLog(86, paintedCount(), 0);
  }
  if (scriptFrame == 520) dbgLog(86, paintedCount(), 1);
  if (scriptFrame == 540) {
    paintCell(17, 7);
    ka.down = 0; ka.hp = KAREN_HP; ka.invuln = 0; ka.cooldown = 0;
    ka.p.x = centerOf(17); ka.p.y = centerOf(7);
    mbSpawn(2, 15, 7);
    mbAtkCd = 1;
  }
  if (scriptFrame >= 540 && scriptFrame < 700) {
    ka.p.x = centerOf(17); ka.p.y = centerOf(7);
    if (mbState == 1) { mbP.x = centerOf(15); mbP.y = centerOf(7); }
  }
  if (scriptFrame == 700) dbgLog(87, mbStun > 0 ? 1 : 0, mbState);
  if (scriptFrame == 720) {
    mbSpawn(1, 15, 7); mbHp = 4;
    bombs[0].active = 1; bombs[0].cx = 15; bombs[0].cy = 7;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 15 * TILE; bombs[0].sy = 7 * TILE;
  }
  if (scriptFrame >= 720 && scriptFrame < 780) {
    mbP.x = centerOf(15); mbP.y = centerOf(7);
  }
  if (scriptFrame == 800) dbgLog(88, mbActive, (medalFlags >> 8) & 1);
  if (scriptFrame == 820) {
    mbSpawn(2, 15, 7); mbHp = 4;
    bombs[0].active = 1; bombs[0].cx = 15; bombs[0].cy = 7;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 15 * TILE; bombs[0].sy = 7 * TILE;
  }
  if (scriptFrame >= 820 && scriptFrame < 880) {
    mbP.x = centerOf(15); mbP.y = centerOf(7);
  }
  if (scriptFrame == 900) dbgLog(89, mbActive, (medalFlags >> 9) & 1);
#endif
#if defined(AUTOTEST_RIVAL)
  if (scriptFrame >= 24 && scriptFrame < 220) ka.down = KAREN_DOWN_F;
  if (scriptFrame >= 40) { pl.p.x = centerOf(3); pl.p.y = centerOf(11); }
  if (scriptFrame == 40) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000; en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
    rvSpawn(15, 7);
    bombs[0].active = 1; bombs[0].cx = 16; bombs[0].cy = 7;
    bombs[0].fuse = 100000; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 16 * TILE; bombs[0].sy = 7 * TILE;
  }
  if (scriptFrame == 200) dbgLog(90, bombs[0].cx, bombs[0].sdir);
  if (scriptFrame == 220) {
    paintCell(10, 7);
    ka.down = 0; ka.hp = KAREN_HP; ka.invuln = 0; ka.cooldown = 0;
    ka.p.x = centerOf(10); ka.p.y = centerOf(7);
  }
  if (scriptFrame >= 220 && scriptFrame < 400) {
    ka.p.x = centerOf(10); ka.p.y = centerOf(7);
    rvP.x = centerOf(12); rvP.y = centerOf(7);
  }
  if (scriptFrame == 320) dbgLog(91, rvStun > 0 ? 1 : 0, rvHp);
  if (scriptFrame == 420) {
    rvHp = 4; rvStun = 0;
    bombs[1].active = 1; bombs[1].cx = 12; bombs[1].cy = 7;
    bombs[1].fuse = 10; bombs[1].passThru = 0;
    bombs[1].sdir = -1; bombs[1].sx = 12 * TILE; bombs[1].sy = 7 * TILE;
  }
  if (scriptFrame >= 420 && scriptFrame < 480) {
    rvP.x = centerOf(12); rvP.y = centerOf(7);
  }
  if (scriptFrame == 500) dbgLog(92, rvActive, (medalFlags >> 10) & 1);
#endif
#if defined(AUTOTEST_ITEMS)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;
    for (int i = 0; i < 3; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(11 - 2 * i);
    }
    if (scriptFrame < 320 || scriptFrame >= 330) {
      pl.p.x = centerOf(3); pl.p.y = centerOf(11);
    }
  }
  if (scriptFrame == 40) {
    cellKind[13][5] = 3; cellKind[13][7] = 3; cellKind[13][9] = 3;
    itemRng = 4;   // next roll 17 < 25: drop, kind roll 34 % 8 = 2
                   // (seed re-picked for the 8-kind pool, punch patch)
    bombs[0].active = 1; bombs[0].cx = 4; bombs[0].cy = 13;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 4 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame == 100 || scriptFrame == 200 || scriptFrame == 300) {
    int act = 0;
    for (int i = 0; i < MAX_ITEMS; i++) act += fieldItems[i].active ? 1 : 0;
    dbgLog(96, act, floorItemDrops);
  }
  if (scriptFrame == 120) {
    itemRng = 2;   // next roll 76: no drop
    bombs[0].active = 1; bombs[0].cx = 6; bombs[0].cy = 13;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 6 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame == 220) {
    itemRng = 4;   // drop again (kind 2)
    bombs[0].active = 1; bombs[0].cx = 8; bombs[0].cy = 13;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 8 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame == 320) {   // step onto the first dropped item
    for (int i = 0; i < MAX_ITEMS; i++)
      if (fieldItems[i].active) {
        pl.p.x = centerOf(fieldItems[i].cx);
        pl.p.y = centerOf(fieldItems[i].cy);
        break;
      }
  }
  if (scriptFrame == 400) {   // a contact hit lands for real now:
    // this phase used to prove the barrier shield negated it, but
    // the shield was retired by the 2026-12-03 ruling, so the hit
    // must cost 1 HP (cause98 = (hp after the hit, 0)).
    pl.invuln = 0; hurtCause = 3;
    hurtPlayer(centerOf(3), centerOf(13));
    dbgLog(98, pl.hp, 0);
  }
  if (scriptFrame == 450) {   // per-floor cap blocks further drops
    floorItemDrops = ITEM_FLOOR_CAP;
    cellKind[13][11] = 3; itemRng = 4;
    bombs[0].active = 1; bombs[0].cx = 10; bombs[0].cy = 13;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 10 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame == 550) {
    int act = 0;
    for (int i = 0; i < MAX_ITEMS; i++) act += fieldItems[i].active ? 1 : 0;
    dbgLog(99, act, floorItemDrops);
  }
#endif
#if defined(AUTOTEST_PICKUP)
  if (scriptFrame == 30) {
    firstBombDone = 1;   // see the SCRIPT comment: unmask the banner
    fieldItems[0].active = 1; fieldItems[0].kind = 2;   // speed
    fieldItems[0].cx = (u8)fcellX(pl.p.x);
    fieldItems[0].cy = (u8)fcellY(pl.p.y);
  }
  if (scriptFrame == 60) dbgLog(190, msgKind, pickupKind);   // (15, 2)
  if (scriptFrame == 200) {
    fieldItems[0].active = 1; fieldItems[0].kind = 7;   // punch glove
    fieldItems[0].cx = (u8)fcellX(pl.p.x);
    fieldItems[0].cy = (u8)fcellY(pl.p.y);
  }
  if (scriptFrame == 230) dbgLog(191, msgKind, pickupKind);  // (15, 7)
  if (scriptFrame == 340) dbgLog(192, msgTimer, 0);          // (0, .): spent
#endif
#if defined(AUTOTEST_KICK)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 40) {
    for (int x = 2; x <= 11; x++) cellKind[13][x] = 0;   // clear lane
    for (int x = 2; x <= 8; x++) paintCell(x, 13);       // painted 2..8
    for (int x = 9; x <= 11; x++) unpaintCell(x, 13);    // crossed cells
                                                         // start unpainted
    cellKind[13][12] = 2;                                // the obstacle
    bombs[0].active = 1; bombs[0].cx = 2; bombs[0].cy = 13;
    bombs[0].fuse = 100000; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 2 * TILE; bombs[0].sy = 13 * TILE;
    pl.p.x = centerOf(1); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 150) dbgLog(103, bombs[0].cx, bombs[0].sdir);
  if (scriptFrame == 154) applyItem(6);   // grant the kick glove
  if (scriptFrame == 320) {
    dbgLog(104, bombs[0].cx, bombs[0].sdir);
    dbgLog(105, itemMods.kick,
           painted[13][9] + painted[13][10] + painted[13][11]);
    // diagnostics (2026-12-04 feedback-2 run): which crossed cell
    // is painted, where the player ended up, and whether the
    // staged bomb is still on its long fuse
    dbgLog(195, painted[13][9], painted[13][10]);
    dbgLog(196, painted[13][11], fcellX(pl.p.x));
    dbgLog(197, bombs[0].fuse > 90000 ? 1 : 0, paintedCount());
  }
#endif
#if defined(AUTOTEST_HEROGUN)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 1; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 30) {
    for (int x = 2; x <= 10; x++) {
      cellKind[13][x] = 0; unpaintCell(x, 13);
    }
    pl.p.x = centerOf(1); pl.p.y = centerOf(13); pl.face = 3;
    en[0].alive = 1; en[0].hp = ENEMY_HP; en[0].stun = 30000;
    en[0].p.x = centerOf(5); en[0].p.y = centerOf(13);
  }
  if (scriptFrame == 210)
    dbgLog(193, painted[13][2] + painted[13][3] + painted[13][4] +
           painted[13][5], en[0].alive);
  if (scriptFrame == 230) {
    cellKind[13][4] = 3;   // the soft block that must stop the shot
    unpaintCell(2, 13); unpaintCell(3, 13); unpaintCell(5, 13);
  }
  if (scriptFrame == 430) {
    dbgLog(194, painted[13][2] + painted[13][3], cellKind[13][4]);
    dbgLog(198, painted[13][5], 0);
  }
  if (scriptFrame == 450) {
    unpaintCell(2, 13); unpaintCell(3, 13);
    plSleepT = 200;   // asleep through the whole phase-3 B hold
  }
  if (scriptFrame == 600)
    dbgLog(195, painted[13][2] + painted[13][3], hgActive);
#endif
#if defined(AUTOTEST_GUNFIX)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 30 || scriptFrame == 130 || scriptFrame == 230) {
    for (int x = 2; x <= 12; x++) { cellKind[13][x] = 0; unpaintCell(x, 13); }
    for (int x = 2; x <= 12; x++) unpaintCell(x, 12);
    pl.p.x = centerOf(1); pl.face = 3;
    if (scriptFrame == 30) pl.p.y = centerOf(13);        // y offset 8
    if (scriptFrame == 130) pl.p.y = 13 * TILE + 2;      // y offset 2
    if (scriptFrame == 230) pl.p.y = 13 * TILE + 5;      // y offset 5
    dbgLog(217, pl.p.y % TILE, fcellY(pl.p.y - 4));
  }
  if (scriptFrame == 120) {
    dbgLog(210, painted[13][2] + painted[13][3] + painted[13][4] +
           painted[13][5], 0);
    // rendered-tile probe: the BG0 map entry actually in VRAM for
    // cells (4,13) / (5,13) vs the tile cellTileBase computes from
    // the live painted[][] state. Equal = the screen shows the
    // paint; different = the paint is logic-only (stale tile).
    dbgLog(218, BG0_MAP[832 + 2 * 4], cellTileBase(4, 13));
    dbgLog(219, BG0_MAP[832 + 2 * 5], cellTileBase(5, 13));
  }
  if (scriptFrame == 220) {
    dbgLog(211, painted[13][2] + painted[13][3] + painted[13][4] +
           painted[13][5],
           painted[12][2] + painted[12][3] + painted[12][4] +
           painted[12][5]);
    dbgLog(212, cellKind[12][2] * 100 + cellKind[12][3] * 10 +
           cellKind[12][4], cellKind[12][5]);
  }
  if (scriptFrame == 320)
    dbgLog(214, painted[13][2] + painted[13][3] + painted[13][4] +
           painted[13][5], 0);
  if (scriptFrame == 330) {
    for (int y = 8; y <= 12; y++) { cellKind[y][5] = 0; unpaintCell(5, y); }
    pl.p.x = centerOf(5); pl.p.y = 13 * TILE + 2; pl.face = 1;
  }
  if (scriptFrame == 420)
    dbgLog(215, painted[12][5] + painted[11][5],
           painted[10][5] + painted[9][5] + painted[8][5]);
  if (scriptFrame == 430) {
    for (int x = 2; x <= 12; x++) { cellKind[13][x] = 0; unpaintCell(x, 13); }
    pl.p.x = centerOf(1); pl.p.y = centerOf(13); pl.face = 3;
  }
  if (scriptFrame == 520)
    dbgLog(216, painted[13][2] + painted[13][3] + painted[13][4] +
           painted[13][5] + painted[13][6] + painted[13][7] +
           painted[13][8], fcellX(pl.p.x));
#endif
#if defined(AUTOTEST_ARENA)
  // Mid-boss arena test (2026-12-04 boss-fight package): jumps to
  // the real generated 3F and checks the whole lock-in arc:
  //   cause170 (mbArenaSetup, at the floor load) = (doors, cells)
  //   cause186 = (sealed 1, every door cell kind 2)
  //   cause196 = (stairs still closed 0 before the kill)
  //   cause187 = (stairs reached 0, spawn reached 0): no escape
  //   cause188 = (boss inactive 0, mbDefeated 1)
  //   cause189 = (stairs open 1, every door cell kind 0 again)
  if (scriptFrame == 40) loadFloor(2, 0);   // the real 3F
  if (scriptFrame >= 50) {
    ka.down = KAREN_DOWN_F;   // Karen waits this one out
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(spawnX); en[i].p.y = centerOf(spawnY);
    }
  }
  if (scriptFrame == 60) {
    // step into the arena (a non-door room cell; the boss starts
    // at the room's centre and walks to the player anyway)
    int px = -1, py = -1;
    for (int y = 0; y < ROWS && px < 0; y++)
      for (int x = 0; x < COLS && px < 0; x++) {
        if (mbArenaRoom < 0 || areaLayer[y][x] != (u8)mbArenaRoom ||
            cellKind[y][x] != 0) continue;
        int door = 0;
        for (int i = 0; i < mbDoorN; i++)
          if (mbDoors[i][0] == x && mbDoors[i][1] == y) door = 1;
        if (!door) { px = x; py = y; }
      }
    if (px >= 0) { pl.p.x = centerOf(px); pl.p.y = centerOf(py); }
    pl.invuln = 100000;   // the staged kill blast must not kill us
  }
  if (scriptFrame == 150) {
    int all2 = mbDoorN > 0;
    for (int i = 0; i < mbDoorN; i++)
      if (cellKind[mbDoors[i][1]][mbDoors[i][0]] != 2) all2 = 0;
    dbgLog(186, mbSealed, all2);
    dbgLog(196, stairsOpen, 0);
  }
  if (scriptFrame == 160) {
    // BFS over floor / stairs cells from the player: while the
    // arena is sealed, neither the stairs nor the spawn room may
    // be reachable (the doors are the room's only crossings, and
    // they are hard blocks now)
    for (int i = 0; i < COLS * ROWS; i++) (&bfsDist[0][0])[i] = -1;
    int head = 0, tail = 0;
    int sx = fcellX(pl.p.x), sy = fcellY(pl.p.y);
    bfsDist[sy][sx] = 0; bfsQX[tail] = (u8)sx; bfsQY[tail] = (u8)sy; tail++;
    static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
    while (head < tail) {
      int cx = bfsQX[head], cy = bfsQY[head]; head++;
      for (int d = 0; d < 4; d++) {
        int nx = cx + DX[d], ny = cy + DY[d];
        if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
        if (bfsDist[ny][nx] >= 0) continue;
        if (cellKind[ny][nx] != 0 && cellKind[ny][nx] != 4) continue;
        bfsDist[ny][nx] = bfsDist[cy][cx] + 1;
        bfsQX[tail] = (u8)nx; bfsQY[tail] = (u8)ny; tail++;
      }
    }
    dbgLog(187, bfsDist[stairsY][stairsX] >= 0 ? 1 : 0,
                bfsDist[spawnY][spawnX] >= 0 ? 1 : 0);
  }
  if (scriptFrame == 200) {
    mbHp = 4;   // one blast from death (the MIDBOSS staging)
    bombs[0].active = 1;
    bombs[0].cx = fcellX(mbP.x); bombs[0].cy = fcellY(mbP.y);
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1;
    bombs[0].sx = bombs[0].cx * TILE; bombs[0].sy = bombs[0].cy * TILE;
  }
  if (scriptFrame >= 200 && scriptFrame < 260) {
    mbP.x = centerOf(bombs[0].cx); mbP.y = centerOf(bombs[0].cy);
  }
  if (scriptFrame == 300) {
    int all0 = 1;
    for (int i = 0; i < mbDoorN; i++)
      if (cellKind[mbDoors[i][1]][mbDoors[i][0]] != 0) all0 = 0;
    dbgLog(188, mbActive, mbDefeated);
    dbgLog(189, stairsOpen, all0);
  }
#endif
#if defined(AUTOTEST_CUTIN)
  // P10 boss-intro cut-in audit (2026-12-04): walk every intro
  // trigger on the real floors and let each cut-in play out
  // untouched (the shared handler returns no input in state 11).
  //   phase 1 (real 3F): step into the arena -> seal -> cut-in 0
  //   phase 2 (real 5F): same -> cut-in 1
  //   phase 3 (real 7F): the rival is pinned onto the player, so
  //     his body shove is the first interference -> cut-in 2
  //   phase 4 (real 8F): the boss is placed inside confrontation
  //     range -> cut-in 3
  // Pass = cause235 x4 with a = 0, 1, 2, 3 in order, each followed
  // by cause236 (back in state 1). The arena phases mirror the
  // AUTOTEST_ARENA staging (Karen waits out, enemies pinned).
  // curFloor advances with each jump (as in AUTOTEST_BOSS):
  // updatePlay gates the 8F boss update on FLOORS[curFloor].boss.
  if (scriptFrame == 40) { curFloor = 2; loadFloor(2, 0); }
  if (scriptFrame == 800) { curFloor = 4; loadFloor(4, 0); }
  if (scriptFrame == 1600) { curFloor = 6; loadFloor(6, 0); }
  if (scriptFrame == 2400) { curFloor = 7; loadFloor(7, 0); }
  if ((scriptFrame >= 50 && scriptFrame < 800) ||
      (scriptFrame >= 810 && scriptFrame < 1600)) {
    ka.down = KAREN_DOWN_F;   // Karen waits the arena phases out
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(spawnX); en[i].p.y = centerOf(spawnY);
    }
    pl.invuln = 100000;
  }
  if (scriptFrame == 60 || scriptFrame == 820) {
    // step into the arena (a non-door room cell, as in ARENA)
    int px = -1, py = -1;
    for (int y = 0; y < ROWS && px < 0; y++)
      for (int x = 0; x < COLS && px < 0; x++) {
        if (mbArenaRoom < 0 || areaLayer[y][x] != (u8)mbArenaRoom ||
            cellKind[y][x] != 0) continue;
        int door = 0;
        for (int i = 0; i < mbDoorN; i++)
          if (mbDoors[i][0] == x && mbDoors[i][1] == y) door = 1;
        if (!door) { px = x; py = y; }
      }
    if (px >= 0) { pl.p.x = centerOf(px); pl.p.y = centerOf(py); }
    pl.invuln = 100000;
  }
  if (scriptFrame >= 1610 && scriptFrame < 2400) {
    pl.invuln = 100000;
    for (int i = 0; i < MAX_ENEMIES; i++) en[i].stun = 30000;
  }
  if (scriptFrame == 1620) {
    // the rival's shove window is |d| < 12 px against
    // (rvP.x, rvP.y - 8): park him right on the player
    rvP.x = pl.p.x + 4; rvP.y = pl.p.y + 8;
    rvShoveCd = 0; rvStun = 0;
  }
  if (scriptFrame >= 2410) pl.invuln = 100000;
  if (scriptFrame == 2420) {
    int bx = fcellX(pl.p.x) + 5;
    if (bx >= COLS - 1) bx = fcellX(pl.p.x) - 5;
    bossP.x = centerOf(bx); bossP.y = pl.p.y;
  }
#endif
#if defined(AUTOTEST_TIMER)
  if (scriptFrame >= 24) {
    pl.invuln = 100;              // observer cannot die
    ka.down = KAREN_DOWN_F;       // her bullets must not kill anyone
  }
  if (scriptFrame == 40) {
    en[3].alive = 0; en[4].alive = 0;   // alive 5 -> 3
    timerSetLeft(30);
  }
  if (scriptFrame == 130) dbgLog(107, aliveEnemies(), timerExpiredCount());
  if (scriptFrame == 200) timerSetLeft(30);   // alive at cap: burst adds 0
  if (scriptFrame == 260) dbgLog(108, aliveEnemies(), timerExpiredCount());
  if (scriptFrame == 300) {
    en[0].alive = 0; en[1].alive = 0;   // alive 6 -> 4
    stairsOpen = 1;                     // reinforcements stopped
    timerSetLeft(30);
  }
  if (scriptFrame == 400) dbgLog(109, aliveEnemies(), timerExpiredCount());
#endif
#if defined(AUTOTEST_LOUIE)
  // Stage-keeping: Karen sits out, enemies are parked stunned in a
  // corner, and the player is invulnerable EXCEPT during the
  // shoulder-block window (1500..1559), so the only damage events
  // are the two staged hurtPlayer calls.
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
    if (scriptFrame < 1500 || scriptFrame >= 1560) pl.invuln = 100;
  }
  if (scriptFrame == 40) { curFloor = 1; loadFloor(1, 3); }   // real 2F
  if (scriptFrame == 60) dbgLog(125, 1, louieState());         // = RESCUE
  if (scriptFrame == 80) {   // step onto the rescue cell -> join
    pl.p.x = louieDrawX(); pl.p.y = louieDrawY();
  }
  if (scriptFrame == 110) dbgLog(125, 2, louieState());        // = FOLLOW
  if (scriptFrame == 130) {
    // Follow test: teleport the player along a clear straight
    // corridor (2-4 cells, trap-free), then let Louie trail in.
    static const int OFF[8][2] = {
      {4, 0}, {-4, 0}, {0, 4}, {0, -4}, {2, 0}, {-2, 0}, {0, 2}, {0, -2}
    };
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y), done = 0;
    for (int o = 0; o < 8 && !done; o++) {
      int dx = OFF[o][0], dy = OFF[o][1];
      int steps = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
      int ux = (dx > 0) - (dx < 0), uy = (dy > 0) - (dy < 0), ok = 1;
      for (int s = 1; s <= steps; s++) {
        int x = pcx + ux * s, y = pcy + uy * s;
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS ||
            cellKind[y][x] != 0 || trapLayer[y][x]) { ok = 0; break; }
      }
      if (ok) {
        pl.p.x = centerOf(pcx + dx); pl.p.y = centerOf(pcy + dy);
        dbgLog(125, 3, steps);
        done = 1;
      }
    }
    if (!done) dbgLog(125, 3, 0);
  }
  if (scriptFrame == 280) {   // he must have trailed to the player
    dbgLog(126, louieCellX(), fcellX(pl.p.x));
    dbgLog(127, louieCellY(), fcellY(pl.p.y));
  }
  if (scriptFrame == 300) {
    // Specials arena: clear a lane east of the player (3 rows x
    // 11 cols), unpainted and trap-free, like the KICK lane.
    int pcx = fcellX(pl.p.x), pcy = fcellY(pl.p.y);
    for (int y = pcy - 1; y <= pcy + 1; y++)
      for (int x = pcx - 1; x <= pcx + 9; x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        if (trapLayer[y][x]) { trapLayer[y][x] = 0; trapListRemove(x, y); }
        cellKind[y][x] = 0;
        unpaintCell(x, y);
        queueCellDirty(x, y);
      }
    pl.face = 3;   // dash goes east
  }
  if (scriptFrame == 330) louieTestSetColor(0);
  if (scriptFrame == 340) louieTrySpecial();          // dash: 124 (0, n)
  if (scriptFrame == 500) louieTestSetColor(2);
  if (scriptFrame == 510) {   // unpaint the 3x3 he will stamp
    int cx = louieCellX(), cy = louieCellY();
    for (int y = cy - 1; y <= cy + 1; y++)
      for (int x = cx - 1; x <= cx + 1; x++) unpaintCell(x, y);
  }
  if (scriptFrame == 520) louieTrySpecial();          // stamp: 124 (2, n)
  if (scriptFrame == 700) louieTestSetColor(1);
  if (scriptFrame == 710) {   // unpaint the 5x5 the rain will work on
    int cx = louieCellX(), cy = louieCellY();
    for (int y = cy - 2; y <= cy + 2; y++)
      for (int x = cx - 2; x <= cx + 2; x++) unpaintCell(x, y);
  }
  if (scriptFrame == 720) louieTrySpecial();          // rain: 124 (1, n)
  if (scriptFrame == 1500) {  // shoulder-block: hp must NOT drop
    pl.invuln = 0; hurtCause = 3;
    hurtPlayer(pl.p.x + 32, pl.p.y);
  }
  if (scriptFrame == 1520) dbgLog(125, 4, louieState());       // = AWAY
  if (scriptFrame == 1540) {  // interceptor gone: this one lands
    pl.invuln = 0; hurtCause = 3;
    hurtPlayer(pl.p.x + 32, pl.p.y);
  }
  if (scriptFrame == 1560) dbgLog(125, 5, pl.hp);              // = 2
  {   // reappearance rolls: six fresh floor starts (cause122 each)
    static int rollK = 0;
    if (rollK < 6 && scriptFrame == 1600 + rollK * 30) {
      loadFloor(2 + (rollK % 5), 3);
      rollK++;
    }
  }
  if (scriptFrame == 1820) dbgLog(125, 6, louieState());
#endif
#if defined(AUTOTEST_GUN)
  // Phase E P6 gun test: staged on the real generated 4F. The
  // player is invulnerable throughout (combat death is not what is
  // measured); Karen must stay active -- she is the shooter.
  if (scriptFrame >= 24) pl.invuln = 100;
  if (scriptFrame == 40) { curFloor = 3; loadFloor(3, 3); }   // real 4F
  if (scriptFrame == 60) dbgLog(130, picoWaiting(), picoMode());
  if (scriptFrame == 80) {   // step onto Pico's cell -> state 8;
    // the shared handler confirms with A (cursor 0 = PIERCE)
    pl.p.x = centerOf(picoCellX()); pl.p.y = centerOf(picoCellY());
  }
  if (scriptFrame == 200) dbgLog(130, picoWaiting(), picoMode());
  if (scriptFrame >= 220 && scriptFrame <= 410) {
    // pin the player onto Karen: her follow target is her own
    // cell, so she holds position and keeps shooting the lane
    pl.p.x = ka.p.x; pl.p.y = ka.p.y;
  }
  if (scriptFrame == 220) {
    // Duel arena around the player's cell (Pico's cell): clear a
    // 3-row lane, paint its middle row, put Karen at the player's
    // cell and two frozen enemies in a line 2 and 3 cells away.
    int acx = fcellX(pl.p.x), acy = fcellY(pl.p.y);
    int dir = (acx <= 16) ? 1 : -1;
    int x0 = dir > 0 ? acx - 2 : acx - 5;
    int x1 = dir > 0 ? acx + 5 : acx + 2;
    for (int y = acy - 1; y <= acy + 1; y++)
      for (int x = x0; x <= x1; x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        if (trapLayer[y][x]) { trapLayer[y][x] = 0; trapListRemove(x, y); }
        cellKind[y][x] = 0;
        unpaintCell(x, y);
        queueCellDirty(x, y);
      }
    for (int x = x0; x <= x1; x++) paintCell(x, acy);
    ka.p.x = centerOf(acx); ka.p.y = centerOf(acy);
    ka.down = 0; ka.hp = KAREN_HP; ka.cooldown = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) en[i].alive = 0;
    for (int i = 0; i < 2; i++) {
      Enemy *e = &en[i];
      e->alive = 1; e->type = 0; e->hp = ENEMY_HP;
      e->p.x = centerOf(acx + (2 + i) * dir); e->p.y = centerOf(acy);
      e->stun = 30000; e->decideCd = 100000; e->moveTick = 0;
      e->flash = 0; e->stunChain = 0; e->bulletGuard = 0;
      e->bulletHits = 0;
    }
    dbgLog(130, picoWaiting(), picoMode());   // still pierce
  }
  if (scriptFrame == 250) {   // ONE piercing shot must have hit
    // BOTH lined-up enemies, 1 damage each (gun = light rules,
    // 2026-12-03 ruling: bullets damage again)
    dbgLog(132, en[0].bulletHits, en[1].bulletHits);   // (1, 1)
    dbgLog(133, en[0].hp, en[1].hp);                   // (3, 3)
  }
  if (scriptFrame == 300) {   // rapid mode, same lane: every shot
    // dies on the FIRST enemy, but they come much faster
    picoTestSetMode(2);
    en[0].bulletHits = 0; en[1].bulletHits = 0;
    en[0].bulletGuard = 0; en[0].stunChain = 0;
    ka.cooldown = 0;
  }
  if (scriptFrame == 410)    // rapid fire in 110 f (gun CD basis 55):
    // Since the 2026-12-03 ruling the duelists carry their
    // piercing-phase damage in (hp 2 each; bulletHits were reset
    // at frame 300, hp was not): en[0] dies to 2 rapid hits and
    // stops blocking the lane, en[1] then takes 2 and dies too.
    dbgLog(134, en[0].bulletHits, en[1].bulletHits);   // (2, 2)
  if (scriptFrame == 430) picoTestSetMode(0);   // uninstall -> default
  if (scriptFrame == 450) dbgLog(130, picoWaiting(), picoMode());
#endif
#if defined(AUTOTEST_TYPES3)
  if (scriptFrame >= 24) pl.invuln = 100;   // observer cannot die
  if ((scriptFrame >= 24 && scriptFrame < 620) || scriptFrame >= 940)
    ka.down = KAREN_DOWN_F;   // she only takes part in the 620-930 duel
  if (scriptFrame == 30) {
    dbgLog(97, (enemyTypeForSlot(1, 0) << 4) | enemyTypeForSlot(1, 1),
               (enemyTypeForSlot(1, 2) << 4) | enemyTypeForSlot(1, 3));
    dbgLog(97, (enemyTypeForSlot(3, 0) << 4) | enemyTypeForSlot(3, 1),
               (enemyTypeForSlot(3, 2) << 4) | enemyTypeForSlot(3, 3));
    dbgLog(97, (enemyTypeForSlot(5, 0) << 4) | enemyTypeForSlot(5, 1),
               (enemyTypeForSlot(5, 2) << 4) | enemyTypeForSlot(5, 3));
  }
  if (scriptFrame == 40) {   // slime, unpainted: interval 4 (start
    // cell 6 is past the radius-2 initial paint around the spawn)
    ka.down = KAREN_DOWN_F;
    en[0].alive = 1; en[0].type = 5; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[0].p.x = centerOf(6); en[0].p.y = centerOf(13);
    en[0].dir = 0; en[0].decideCd = 100000; en[0].moveTick = 0;
    en[1].alive = 0; en[2].alive = 0;
    dbgLog(98, en[0].p.x, 0);
  }
  if (scriptFrame == 160) dbgLog(98, en[0].p.x, 1);
  if (scriptFrame == 170) {   // slime, painted row: interval 1
    // (positions are logged halved: the SRAM log fields are u8 and
    // the full x would wrap past 255)
    for (int x = 8; x <= 28; x++)
      if (cellKind[13][x] == 3) cellKind[13][x] = 0;   // clear the lane
    for (int x = 8; x <= 28; x++) paintCell(x, 13);
    en[0].p.x = centerOf(8); en[0].p.y = centerOf(13);
    en[0].dir = 0; en[0].decideCd = 100000; en[0].moveTick = 0;
    dbgLog(99, en[0].p.x >> 1, 0);
  }
  if (scriptFrame == 290) dbgLog(99, en[0].p.x >> 1, 1);
  if (scriptFrame == 300) {   // bat (en[1]) vs basic (en[2]) turning
    en[0].alive = 0;
    en[1].alive = 1; en[1].type = 6; en[1].hp = ENEMY_HP; en[1].stun = 0;
    en[1].p.x = centerOf(12); en[1].p.y = centerOf(11);
    en[1].dir = 0; en[1].decideCd = 0;
    en[2].alive = 1; en[2].type = 0; en[2].hp = ENEMY_HP; en[2].stun = 0;
    en[2].p.x = centerOf(20); en[2].p.y = centerOf(11);
    en[2].dir = 0; en[2].decideCd = 0;
  }
  if (scriptFrame >= 300 && scriptFrame < 610 && (scriptFrame % 5) == 0) {
    static int prevBatDir = 0, prevBasDir = 0, batChg = 0, basChg = 0;
    if (scriptFrame == 300) { prevBatDir = en[1].dir; prevBasDir = en[2].dir; }
    if (en[1].dir != prevBatDir) { batChg++; prevBatDir = en[1].dir; }
    if (en[2].dir != prevBasDir) { basChg++; prevBasDir = en[2].dir; }
    if (scriptFrame == 605) dbgLog(100, batChg, basChg);
  }
  if (scriptFrame == 620) {   // rock walker vs Karen's bullet
    en[1].alive = 0; en[2].alive = 0;
    en[0].alive = 1; en[0].type = 7; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[0].decideCd = 100000;
    paintCell(13, 13); paintCell(14, 13);
    ka.down = 0; ka.hp = KAREN_HP; ka.cooldown = 0; ka.invuln = 0;
  }
  if (scriptFrame >= 620 && scriptFrame < 780) {
    en[0].p.x = centerOf(14); en[0].p.y = centerOf(13);
    ka.p.x = centerOf(13); ka.p.y = centerOf(13);
    if (en[0].bulletHits > 0) {
      static int rockLogged = 0;
      if (!rockLogged) { rockLogged = 1; dbgLog(101, en[0].stun, en[0].flash); }
    }
  }
  if (scriptFrame == 780) {   // control: type 0 takes the stun
    en[0].alive = 0;
    en[1].alive = 1; en[1].type = 0; en[1].hp = ENEMY_HP; en[1].stun = 0;
    en[1].decideCd = 100000;
    ka.cooldown = 0;
  }
  if (scriptFrame >= 780 && scriptFrame < 930) {
    en[1].p.x = centerOf(14); en[1].p.y = centerOf(13);
    ka.p.x = centerOf(13); ka.p.y = centerOf(13);
    if (en[1].bulletHits > 0) {
      static int basLogged = 0;
      if (!basLogged) { basLogged = 1; dbgLog(101, en[1].stun, en[1].flash); }
    }
  }
  if (scriptFrame == 940) {   // rock walker dies to ONE blast (ruling 37)
    ka.down = KAREN_DOWN_F;
    en[1].alive = 0;
    en[0].alive = 1; en[0].type = 7; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[0].p.x = centerOf(14); en[0].p.y = centerOf(13);
    bombs[0].active = 1; bombs[0].cx = 13; bombs[0].cy = 13;
    bombs[0].fuse = 10; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 13 * TILE; bombs[0].sy = 13 * TILE;
  }
  if (scriptFrame == 1010) dbgLog(102, en[0].alive, en[0].hp);
#endif
#if defined(AUTOTEST_KBULLET)
  if (scriptFrame >= 24) pl.invuln = 100;   // observer cannot die
  if (scriptFrame == 30) {
    for (int i = 0; i < MAX_ENEMIES; i++) en[i].alive = 0;
    en[0].alive = 1; en[0].type = 0; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[0].decideCd = 100000; en[0].moveTick = 0;
    en[0].flash = 0; en[0].stunChain = 0; en[0].bulletGuard = 0;
    en[0].bulletHits = 0;
    paintCell(13, 13);
    ka.down = 0; ka.hp = KAREN_HP; ka.cooldown = 0; ka.invuln = 0;
  }
  if (scriptFrame >= 30) {
    static int phase = 0, maxCd = 0;
    en[0].p.x = centerOf(16); en[0].p.y = centerOf(13);   // Chebyshev 3
    ka.p.x = centerOf(13); ka.p.y = centerOf(13);
    if (ka.cooldown > maxCd) maxCd = ka.cooldown;
    if (phase == 0 && en[0].bulletHits >= 1) {
      dbgLog(162, en[0].bulletHits, en[0].stun);   // (1, ~90)
      dbgLog(163, maxCd, 0);                        // (~90, 0)
      en[0].stun = 0; ka.cooldown = 0; phase = 1;
    } else if (phase == 1 && en[0].bulletHits >= 2) {
      dbgLog(164, en[0].bulletHits, en[0].stun);   // (2, ~45)
      en[0].stun = 0; ka.cooldown = 0; phase = 2;
    } else if (phase == 2 && en[0].bulletHits >= 3) {
      dbgLog(165, en[0].bulletHits, en[0].stun);   // (3, ~22)
      dbgLog(166, en[0].bulletGuard, en[0].stunChain);   // (~180, 0)
      en[0].stun = 0; ka.cooldown = 0; phase = 3;
    } else if (phase == 3 && en[0].bulletHits >= 4) {
      dbgLog(167, en[0].bulletHits, en[0].stun);   // (4, 0): guard blocks
      phase = 4;
    }
  }
#endif
#if defined(AUTOTEST_KAREN)
  if (scriptFrame >= 24) pl.invuln = 100;   // observer cannot die
  if (scriptFrame == 30) {
    for (int x = 9; x <= 17; x++) { cellKind[13][x] = 0; queueCellDirty(x, 13); }
    for (int i = 0; i < MAX_ENEMIES; i++) en[i].alive = 0;
    for (int x = 10; x <= 14; x++) paintCell(x, 13);
    ka.down = 0; ka.hp = KAREN_HP; ka.cooldown = 0; ka.invuln = 0;
    ka.p.x = centerOf(10); ka.p.y = centerOf(13);
    kPathLen = 0; kPathIdx = 0; kRepathCd = 0;
    en[0].alive = 1; en[0].type = 0; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[0].decideCd = 100000; en[0].moveTick = 0;
    en[0].flash = 0; en[0].stunChain = 0; en[0].bulletGuard = 0; en[0].bulletHits = 0;
    en[0].p.x = centerOf(16); en[0].p.y = centerOf(13);
  }
  if (scriptFrame >= 30) {
    static int paintBase = -1, paintBaseB = -1, hitsAtB = -1;
    static int loggedA = 0, loggedB = 0, fled = 0;
    respawnTimer = 100000;   // no reinforcements during the staging
    if (paintBase < 0) paintBase = paintedCount();
    if (scriptFrame < 1300) { pl.p.x = centerOf(11); pl.p.y = centerOf(13); }
    if (scriptFrame < 500) {
      en[0].p.x = centerOf(16); en[0].p.y = centerOf(13);
      // 2026-12-03 staging note: bullets deal damage again
      // (ruling-37 revert), so the staged enemy would die to the
      // 4th hit mid-phase and Karen would leave her firing cell
      // before the frame-400 read. The pin therefore also keeps
      // it alive -- this scenario measures her movement / paint
      // rules, not the enemy's survival (the kill itself is
      // covered by KBULLET phase 3 and the GUN duel).
      en[0].alive = 1; en[0].hp = ENEMY_HP;
      if (!loggedA && en[0].bulletHits >= 1) {
        dbgLog(184, en[0].bulletHits, paintedCount() - paintBase);
        loggedA = 1;
      }
    }
    if (scriptFrame == 400) dbgLog(188, fcellX(ka.p.x), fcellY(ka.p.y));
    if (scriptFrame == 500) {
      paintBaseB = paintedCount(); hitsAtB = en[0].bulletHits;
    }
    if (scriptFrame >= 500 && scriptFrame < 900) {
      en[0].p.x = centerOf(15); en[0].p.y = centerOf(13);
      en[0].alive = 1; en[0].hp = ENEMY_HP;   // see the phase-A note
      if (!loggedB && en[0].bulletHits > hitsAtB) {
        dbgLog(185, painted[13][15], paintedCount() - paintBaseB);
        loggedB = 1;
      }
    }
    if (scriptFrame == 900) {
      en[0].alive = 0;
      bombs[0].active = 1; bombs[0].cx = 13; bombs[0].cy = 13;
      bombs[0].fuse = 150; bombs[0].passThru = 0;
      bombs[0].sdir = -1; bombs[0].sx = 13 * TILE; bombs[0].sy = 13 * TILE;
    }
    if (scriptFrame > 900 && scriptFrame < 1100 &&
        fcellX(ka.p.x) == 10 && fcellY(ka.p.y) == 13) fled = 1;
    if (scriptFrame == 1200) dbgLog(186, fled, ka.hp);
    if (scriptFrame == 1300) {
      karenSetAutonomy(0);
      bombs[0].active = 0;
      ka.down = 0; ka.hp = KAREN_HP; ka.cooldown = 0;
      ka.p.x = centerOf(10); ka.p.y = centerOf(13);
      kPathLen = 0; kPathIdx = 0; kRepathCd = 0;
    }
    if (scriptFrame >= 1300) { pl.p.x = centerOf(14); pl.p.y = centerOf(13); }
    if (scriptFrame == 1600) dbgLog(187, fcellX(ka.p.x), fcellY(ka.p.y));
    if (scriptFrame == 1700) {
      dbgLog(20, maxFrameCost, maxUpdCost);
      dbgLog(21, maxRenCost, maxKarCost);
      dbgLog(22, maxBfsCost, bfsRuns & 0xFF);
    }
  }
#endif
#if defined(AUTOTEST_SPEED)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  {
    static int startX = 0;
    if (scriptFrame == 40 || scriptFrame == 76 || scriptFrame == 112) {
      if (scriptFrame == 76)  dbgLog(168, pl.p.x - startX, itemMods.speed);
      if (scriptFrame == 112) dbgLog(169, pl.p.x - startX, itemMods.speed);
      if (scriptFrame == 40)
        for (int x = 1; x <= 11; x++) cellKind[13][x] = 0;   // clear lane
      itemMods.speed = scriptFrame == 40 ? 0 : (scriptFrame == 76 ? 1 : 2);
      pl.p.x = centerOf(1); pl.p.y = centerOf(13);
      pl.face = 3;
      startX = pl.p.x;
    }
    if (scriptFrame == 148) dbgLog(170, pl.p.x - startX, itemMods.speed);
  }
#endif
#if defined(AUTOTEST_NEWTYPES)
  // Phase E P8 route-species staging (see the SCRIPT note). One
  // species at a time on en[0]; every other slot is held dead and
  // Karen is held downed, so nothing but the species under test
  // can move or shoot.
  if (scriptFrame >= 24) {
    pl.invuln = 100;
    ka.down = KAREN_DOWN_F;
    for (int i = 1; i < MAX_ENEMIES; i++) en[i].alive = 0;
  }
  if (scriptFrame == 30) {
    // arena prep: clear the soft blocks in rows 3..13 and paint
    // every open cell there (territory rate far above the 35%
    // strip guard, so the octopus can work; the stairs opening is
    // a harmless side effect -- the run cannot complete from the
    // pinned spawn cell)
    for (int y = 3; y <= 13; y++)
      for (int x = 2; x <= 23; x++) {
        if (cellKind[y][x] == 3) { cellKind[y][x] = 0; queueCellDirty(x, y); }
        if (cellKind[y][x] == 0) paintCell(x, y);
      }
  }
  {   // ---- phase 1: ink octopus (type 8) strips its own cell
    static int paintBefore = -1;
    if (scriptFrame == 40) {
      Enemy *e = &en[0];
      e->alive = 1; e->type = 8; e->hp = ENEMY_HP; e->stun = 0;
      e->p.x = centerOf(6); e->p.y = centerOf(13);
      e->dir = 0; e->decideCd = 100000; e->moveTick = 0; e->slide = 0;
      e->stripT = 0; e->specMode = 0; e->specT = 0; e->specDir = 0;
      paintBefore = paintedCount();
    }
    if (scriptFrame >= 40 && scriptFrame < 540) {
      pl.p.x = centerOf(1); pl.p.y = centerOf(13);
    }
    if (scriptFrame == 540) dbgLog(172, paintBefore, paintedCount());
  }
  {   // ---- phase 2: lantern wisp (type 9) phases through a pillar
    static int minCy = 99;
    if (scriptFrame == 560) {
      Enemy *e = &en[0];
      e->alive = 1; e->type = 9; e->hp = ENEMY_HP; e->stun = 0;
      e->p.x = centerOf(8); e->p.y = centerOf(13);
      e->dir = 3; e->decideCd = 100000; e->moveTick = 0; e->slide = 0;
      e->stripT = 0; e->specMode = 0; e->specT = 0; e->specDir = 1;
      minCy = 13;
    }
    if (scriptFrame >= 560 && scriptFrame < 1060) {
      pl.p.x = centerOf(8); pl.p.y = centerOf(9);
      int cy = fcellY(en[0].p.y);
      if (cy < minCy) minCy = cy;
    }
    if (scriptFrame == 1060) dbgLog(173, minCy, fcellY(en[0].p.y));
  }
  {   // ---- phase 3: gear roller (type 10) telegraph + charge
    if (scriptFrame == 1080) {
      Enemy *e = &en[0];
      e->alive = 1; e->type = 10; e->hp = ENEMY_HP; e->stun = 0;
      e->p.x = centerOf(4); e->p.y = centerOf(13);
      e->dir = 0; e->decideCd = 100000; e->moveTick = 0; e->slide = 0;
      e->stripT = 0; e->specMode = 0; e->specT = 25; e->specDir = 0;
    }
    if (scriptFrame >= 1080 && scriptFrame < 1500) {
      pl.p.x = centerOf(21); pl.p.y = centerOf(13);
    }
  }
  {   // ---- phase 4: prism mimic (type 11) disguise/reveal/chase
    if (scriptFrame == 1520) {
      Enemy *e = &en[0];
      e->alive = 1; e->type = 11; e->hp = ENEMY_HP; e->stun = 0;
      e->p.x = centerOf(14); e->p.y = centerOf(13);
      e->dir = 1; e->decideCd = 0; e->moveTick = 0; e->slide = 0;
      e->stripT = 0; e->specMode = 0; e->specT = 0; e->specDir = 0;
    }
    if (scriptFrame >= 1520 && scriptFrame < 1820) {
      pl.p.x = centerOf(4); pl.p.y = centerOf(13);   // far: no reveal
    }
    if (scriptFrame == 1820) {
      dbgLog(176, en[0].specMode, fcellX(en[0].p.x));
      pl.p.x = centerOf(15); pl.p.y = centerOf(13);  // step close
    }
    if (scriptFrame >= 1820 && scriptFrame < 1880) {
      pl.p.x = centerOf(15); pl.p.y = centerOf(13);
    }
    if (scriptFrame == 1880) {
      dbgLog(178, en[0].specMode, 0);
      pl.p.x = centerOf(5); pl.p.y = centerOf(13);   // flee west
    }
    if (scriptFrame >= 1880 && scriptFrame < 2280) {
      pl.p.x = centerOf(5); pl.p.y = centerOf(13);
    }
    if (scriptFrame == 2280) dbgLog(179, fcellX(en[0].p.x), 14);
  }
  if (scriptFrame == 2300) {   // ---- tier assignment unit pass,
    // armed through the REAL choice path (routeApplyChoice with
    // the cursor on danger), then cleared with routeResetRun
    int saveFloor = curFloor;
    routeCursor = 1; curFloor = 2; routeApplyChoice();   // danger -> 4F
    dbgLog(180, routeEnemyTier(3, 0), routeEnemyTier(3, 2));
    dbgLog(183, enemyTypeForSlot(3, 0), enemyTypeForSlot(3, 2));
    routeCursor = 1; curFloor = 4; routeApplyChoice();   // danger -> 6F
    dbgLog(181, routeEnemyTier(5, 0), routeEnemyTier(5, 2));
    routeResetRun();
    dbgLog(182, routeEnemyTier(3, 0), enemyTypeForSlot(3, 0));
    curFloor = saveFloor;
  }
#endif
#if defined(AUTOTEST_SHOTS)
  // Screenshot staging for the adopted-art integration check (see
  // the SCRIPT note). Scenes: A enemies (F1), B eater, C stripper,
  // D rival (B-D spawned on the F1 fixed map), E dragon (real F8).
  if (scriptFrame == 40) {
    for (int i = 0; i < 5; i++) {
      en[i].alive = 1; en[i].type = i; en[i].hp = ENEMY_HP; en[i].stun = 0;
    }
  }
  if (scriptFrame >= 40 && scriptFrame < 300) {
    pl.p.x = centerOf(11); pl.p.y = centerOf(9);
    ka.p.x = centerOf(10); ka.p.y = centerOf(9);
    en[0].p.x = centerOf(8);  en[0].p.y = centerOf(7);
    en[1].p.x = centerOf(11); en[1].p.y = centerOf(7);
    en[2].p.x = centerOf(13); en[2].p.y = centerOf(7);
    en[3].p.x = centerOf(9);  en[3].p.y = centerOf(11);
    en[4].p.x = centerOf(12); en[4].p.y = centerOf(11);
  }
  if (scriptFrame == 300) {
    for (int i = 0; i < MAX_ENEMIES; i++) en[i].alive = 0;
    mbSpawn(1, 12, 7);
  }
  if (scriptFrame >= 300 && scriptFrame < 560) {
    pl.p.x = centerOf(9); pl.p.y = centerOf(7);
    mbP.x = centerOf(12); mbP.y = centerOf(7);
    if (scriptFrame == 380 || scriptFrame == 480) mbEatT = 50;
  }
  if (scriptFrame == 560) mbSpawn(2, 12, 7);
  if (scriptFrame >= 560 && scriptFrame < 820) {
    pl.p.x = centerOf(9); pl.p.y = centerOf(7);
    mbP.x = centerOf(12); mbP.y = centerOf(7);
    if (scriptFrame == 640) mbAtkCd = 1;   // telegraph: charge pose
  }
  if (scriptFrame == 820) { mbActive = 0; rvSpawn(12, 7); }
  if (scriptFrame >= 820 && scriptFrame < 1080) {
    pl.p.x = centerOf(9); pl.p.y = centerOf(7);
    rvP.x = centerOf(12); rvP.y = centerOf(7);
    if (scriptFrame < 900) rvFace = 0;
    else if (scriptFrame < 980) rvFace = 2;
    else rvFace = 1;
  }
  if (scriptFrame == 1080) { curFloor = 7; loadFloor(7, 3); }
  if (scriptFrame >= 1080 && scriptFrame < 1450) {
    pl.p.x = centerOf(12); pl.p.y = centerOf(11);
    bossP.x = centerOf(9); bossP.y = centerOf(9);
    if (scriptFrame == 1200) { bossState = 1; bossStateT = 10000; }
    if (scriptFrame == 1300) {
      bossState = 0; bossStateT = 0; bossHp = 2;   // rage stage 3
    }
    if (scriptFrame >= 1300) bossAtkCd = 600;   // keep it posing
  }
  // scene F (ruling 43): the real 5F darkness floor -- deco braziers
  // and shrooms are placed by loadFloor; keep the pair near spawn so
  // the light radius and the glowing deco are both in frame
  if (scriptFrame == 1450) { curFloor = 4; loadFloor(4, 3); }
  if (scriptFrame >= 1450 && scriptFrame < 1750) {
    if (scriptFrame == 1451) {
      pl.p.x = centerOf(spawnX + 2); pl.p.y = centerOf(spawnY);
      ka.p.x = centerOf(spawnX + 1); ka.p.y = centerOf(spawnY);
    }
  }
  // scene G (ruling 43): the six items in a row, the three new
  // enemy types above them
  if (scriptFrame == 1750) {
    curFloor = 0; loadFloor(0, 3);
    for (int i = 0; i < 6; i++) {
      // kinds 0..4 + kick glove (6): kind 5 (shield) was retired
      // by the 2026-12-03 ruling and no longer exists to display
      fieldItems[i].active = 1; fieldItems[i].kind = (u8)(i < 5 ? i : 6);
      fieldItems[i].cx = (u8)(7 + 2 * i); fieldItems[i].cy = 11;
    }
    en[0].alive = 1; en[0].type = 5; en[0].hp = ENEMY_HP; en[0].stun = 0;
    en[1].alive = 1; en[1].type = 6; en[1].hp = ENEMY_HP; en[1].stun = 0;
    en[2].alive = 1; en[2].type = 7; en[2].hp = ENEMY_HP; en[2].stun = 0;
  }
  if (scriptFrame >= 1750) {
    pl.p.x = centerOf(11); pl.p.y = centerOf(9);
    ka.p.x = centerOf(10); ka.p.y = centerOf(9);
    en[0].p.x = centerOf(8);  en[0].p.y = centerOf(7);
    en[1].p.x = centerOf(11); en[1].p.y = centerOf(7);
    en[2].p.x = centerOf(14); en[2].p.y = centerOf(7);
  }
#endif
#if defined(AUTOTEST_DARKVIS)
  // 2026-12-05: 5F darkness revamp staging (screenshots via
  // tools/darkvis_shots.js; render-only verification, no pass/fail
  // causes). Scene A (frames 60..699): exploration near the real 5F
  // spawn -- player light, Karen's spotlight, dim wall outlines, a
  // painted patch beyond both lights carrying an enemy + an item
  // (meant to be visible) and an enemy + an item on unpainted floor
  // in the dark (meant to be hidden). Scene B (700..1099): the real
  // 5F arena with the stripper's cell painted (boss visible).
  // Scene C (1100..): the boss's own cell unpainted again while the
  // patch around it stays painted (boss hidden, floor still lit).
  static int dvKaX = -1, dvKaY = -1, dvMbX = -1, dvMbY = -1;
  static int dvEnX = -1, dvEnY = -1, dvItX = -1, dvItY = -1;
  static int dvPl2X = -1, dvPl2Y = -1, dvKa2X = -1, dvKa2Y = -1;
  static int dvPatchN = 0;
  if (scriptFrame == 40) {
    curFloor = 4; loadFloor(4, 3);
    // go through the floor card so enterPlay() rebuilds the tiles
    // and the BG map for the new floor (a bare mid-play loadFloor
    // leaves the previous floor's map on screen); the main loop
    // consumes dvWantCard right after this handler returns
    dvWantCard = 1;
  }
  if (scriptFrame == 60) {
    dvMbX = fcellX(mbP.x); dvMbY = fcellY(mbP.y);
    // Karen's staging cell: a floor cell 5..8 cells from spawn
    for (int d = 5; d <= 8 && dvKaX < 0; d++) {
      static const int OX[4] = { 1, -1, 0, 0 }, OY[4] = { 0, 0, 1, -1 };
      for (int k = 0; k < 4; k++) {
        int x = spawnX + OX[k] * d, y = spawnY + OY[k] * d;
        if (x >= 0 && y >= 0 && x < COLS && y < ROWS &&
            cellKind[y][x] == 0) { dvKaX = x; dvKaY = y; break; }
      }
    }
    if (dvKaX < 0) { dvKaX = spawnX; dvKaY = spawnY; }
    // painted patch: an anchor cell inside the camera window at
    // Chebyshev 5..7 from spawn (outside the player light) and
    // Chebyshev >= 4 from Karen's cell, plus its floor neighbours
    // that are also outside the player light
    dvPatchN = 0;
    {
      int ax = -1, ay = -1;
      for (int y = spawnY - 5; y <= spawnY + 5 && ax < 0; y++)
        for (int x = spawnX - 7; x <= spawnX + 7 && ax < 0; x++) {
          if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
          if (cellKind[y][x] != 0 || painted[y][x]) continue;
          int dp = x - spawnX; if (dp < 0) dp = -dp;
          int dpy = y - spawnY; if (dpy < 0) dpy = -dpy;
          int cp = dp > dpy ? dp : dpy;
          if (cp < 5 || cp > 7) continue;
          int dk = x - dvKaX; if (dk < 0) dk = -dk;
          int dky = y - dvKaY; if (dky < 0) dky = -dky;
          if ((dk > dky ? dk : dky) < 4) continue;
          ax = x; ay = y;
        }
      if (ax >= 0)
        for (int y = ay - 1; y <= ay + 1; y++)
          for (int x = ax - 1; x <= ax + 1; x++) {
            if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
            if (cellKind[y][x] != 0) continue;
            int dp = x - spawnX; if (dp < 0) dp = -dp;
            int dpy = y - spawnY; if (dpy < 0) dpy = -dpy;
            if ((dp > dpy ? dp : dpy) < 5) continue;
            if (!painted[y][x]) { paintCell(x, y); queueCellDirty(x, y); }
            if (dvPatchN == 0) {   // anchor carries the enemy
              en[0].stun = 30000; en[0].hp = ENEMY_HP; en[0].alive = 1;
              en[0].p.x = centerOf(x); en[0].p.y = centerOf(y);
            }
            if (dvPatchN == 4) {   // a later patch cell: an item
              fieldItems[0].active = 1; fieldItems[0].kind = 0;
              fieldItems[0].cx = (u8)x; fieldItems[0].cy = (u8)y;
            }
            dvPatchN++;
          }
    }
    // dark staging cells: unpainted floor inside the camera window
    // at Chebyshev >= 6 from spawn and >= 4 from Karen's cell
    for (int y = spawnY - 5; y <= spawnY + 5 && (dvEnX < 0 || dvItX < 0); y++)
      for (int x = spawnX - 7; x <= spawnX + 7 && (dvEnX < 0 || dvItX < 0); x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        if (cellKind[y][x] != 0 || painted[y][x]) continue;
        int dp = x - spawnX; if (dp < 0) dp = -dp;
        int dpy = y - spawnY; if (dpy < 0) dpy = -dpy;
        if ((dp > dpy ? dp : dpy) < 6) continue;
        int dk = x - dvKaX; if (dk < 0) dk = -dk;
        int dky = y - dvKaY; if (dky < 0) dky = -dky;
        if ((dk > dky ? dk : dky) < 4) continue;
        if (dvEnX < 0) { dvEnX = x; dvEnY = y; }
        else if (x != dvEnX || y != dvEnY) { dvItX = x; dvItY = y; }
      }
    if (dvEnX >= 0) {
      en[1].stun = 30000; en[1].hp = ENEMY_HP; en[1].alive = 1;
      en[1].p.x = centerOf(dvEnX); en[1].p.y = centerOf(dvEnY);
    }
    if (dvItX >= 0) {
      fieldItems[1].active = 1; fieldItems[1].kind = 1;
      fieldItems[1].cx = (u8)dvItX; fieldItems[1].cy = (u8)dvItY;
    }
    dbgLog(245, dvPatchN, dvKaX * 32 + dvKaY);
    dbgLog(246, dvEnX * 32 + dvEnY, dvItX * 32 + dvItY);
    dbgLog(248, spawnX * 32 + spawnY, dvMbX * 32 + dvMbY);
  }
  if (scriptFrame >= 60 && scriptFrame < 700) {
    pl.p.x = centerOf(spawnX); pl.p.y = centerOf(spawnY);
    ka.p.x = centerOf(dvKaX); ka.p.y = centerOf(dvKaY);
    pl.invuln = 120; ka.invuln = 120;   // the bot keeps playing
    ka.down = 0;                        // through the pinning; do
                                        // not let it end the scene
    if (dvMbX >= 0) { mbP.x = centerOf(dvMbX); mbP.y = centerOf(dvMbY); }
  }
  if (scriptFrame == 650) {
    // render probes (new-build verification of the revamp rules)
    int wfX = -1, wfY = -1, hfX = -1, hfY = -1, sfX = -1, sfY = -1;
    for (int y = 0; y < ROWS; y++)
      for (int x = 0; x < COLS; x++) {
        int dp = x - spawnX; if (dp < 0) dp = -dp;
        int dpy = y - spawnY; if (dpy < 0) dpy = -dpy;
        if ((dp > dpy ? dp : dpy) < 6) continue;
        if (cellKind[y][x] == 1 && wfX < 0) { wfX = x; wfY = y; }
        if (cellKind[y][x] == 2 && hfX < 0) { hfX = x; hfY = y; }
        if (cellKind[y][x] == 3 && sfX < 0) { sfX = x; sfY = y; }
      }
    dbgLog(250, wfX >= 0 && cellTileBase(wfX, wfY) == darkWallBase,
                hfX >= 0 && cellTileBase(hfX, hfY) == darkHardBase);
    dbgLog(251, sfX >= 0 && cellTileBase(sfX, sfY) == darkSoftBase,
                cellLit(fcellX(en[0].p.x), fcellY(en[0].p.y)) &&
                cellTileBase(fcellX(en[0].p.x), fcellY(en[0].p.y)) !=
                  darkBase[1][(fcellX(en[0].p.x) + fcellY(en[0].p.y)) & 1]);
    {
      int dirx = dvKaX > spawnX ? 1 : -1;
      dbgLog(252, cellLit(dvKaX + 3 * dirx, dvKaY),
                  entHidden(fcellX(en[1].p.x), fcellY(en[1].p.y)) &&
                  !entHidden(fcellX(en[0].p.x), fcellY(en[0].p.y)));
    }
    if (wfX >= 0) {
      // what actually landed in the BG0 map for the far wall cell?
      const u16 *bgmap = (const u16 *)0x06008000;
      int tx = wfX * 2, ty = wfY * 2;
      int midx = ((tx >> 5) + ((ty >> 5) << 1)) * 1024 +
                 (ty & 31) * 32 + (tx & 31);
      dbgLog(255, bgmap[midx] & 0x3FF, darkWallBase);
    }
  }
  if (scriptFrame == 700) {
    // scene B: stand off at Chebyshev 5..7 from the boss cell
    // (outside the player light, inside the screen), paint the
    // arena patch around the boss
    for (int y = dvMbY - 7; y <= dvMbY + 7 && dvPl2X < 0; y++)
      for (int x = dvMbX - 7; x <= dvMbX + 7 && dvPl2X < 0; x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        if (cellKind[y][x] != 0) continue;
        int dp = x - dvMbX; if (dp < 0) dp = -dp;
        int dpy = y - dvMbY; if (dpy < 0) dpy = -dpy;
        int cp = dp > dpy ? dp : dpy;
        if (cp < 5 || cp > 7) continue;
        dvPl2X = x; dvPl2Y = y;
      }
    if (dvPl2X < 0) { dvPl2X = spawnX; dvPl2Y = spawnY; }
    dvKa2X = dvPl2X; dvKa2Y = dvPl2Y;
    for (int y = dvMbY - 2; y <= dvMbY + 2; y++)
      for (int x = dvMbX - 2; x <= dvMbX + 2; x++) {
        if (x < 0 || y < 0 || x >= COLS || y >= ROWS) continue;
        if (cellKind[y][x] != 0) continue;
        paintCell(x, y); queueCellDirty(x, y);
      }
    dbgLog(247, dvPl2X * 32 + dvPl2Y, dvMbX * 32 + dvMbY);
  }
  if (scriptFrame >= 700) {
    pl.p.x = centerOf(dvPl2X); pl.p.y = centerOf(dvPl2Y);
    ka.p.x = centerOf(dvKa2X); ka.p.y = centerOf(dvKa2Y);
    pl.invuln = 120; ka.invuln = 120;
    ka.down = 0;
    if (dvMbX >= 0) { mbP.x = centerOf(dvMbX); mbP.y = centerOf(dvMbY); }
  }
  if (scriptFrame == 1000)
    dbgLog(253, !entHidden(dvMbX, dvMbY), cellLit(dvMbX, dvMbY));
  if (scriptFrame == 1100) {
    unpaintCell(dvMbX, dvMbY); queueCellDirty(dvMbX, dvMbY);
  }
  if (scriptFrame == 1200)
    dbgLog(254, entHidden(dvMbX, dvMbY),
                cellLit(dvMbX + 1, dvMbY) || cellLit(dvMbX, dvMbY + 1));
  // ---- revamp 2 scenes (2026-12-05): room/corridor latching and
  // the boss-defeat full light, probed numerically (200..208).
  // They ride this scenario's warp + pinning (the player stands at
  // dvPl2, Karen on the same cell, the boss pinned at dvMb).
  //   D (1300..1440): the room farthest from the player (not the
  //     spawn room, not the arena room) starts dark at a far cell
  //     and at a deep corridor cell (203); painting exactly half
  //     (rounded up) of its paintable cells latches both lit
  //     (204/205).
  //   E (1500..1580): unpaint everything -- the latch holds (206).
  //   F (1660..1800): a staged bomb kills the mid-boss -> the
  //     whole floor lights (207/208).
  static int d5Room = -1, d5FX = -1, d5FY = -1;
  static int d5DX = -1, d5DY = -1, d5Depth = -1, d5Denom = 0;
  static int d5Far2X = -1, d5Far2Y = -1, d5PaintN = 0;
  static u8 d5PaintList[64][2] __attribute__((section(".sbss"), aligned(4)));
  if (scriptFrame == 1300) {
    int spawnRoom = areaLayer[spawnY][spawnX];
    int bestScore = -1;
    for (int r = 0; r < DARK_MAX_ROOMS; r++) {
      if (r == spawnRoom || r == mbArenaRoom) continue;
      if (roomPaintDenom[r] < 8) continue;
      int sx = 0, sy = 0, n = 0, k0 = 0;
      for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
          if (areaLayer[y][x] == (u8)r) {
            sx += x; sy += y; n++;
            if (cellKind[y][x] == 0) k0++;
          }
      // the room must be able to reach the threshold on floor
      // cells alone (soft-block cells only count once destroyed):
      // floor cells >= ceil(denom / 2); prefer a margin so the
      // probe cell F can stay unpainted, then distance
      int need = ((int)roomPaintDenom[r] + 1) / 2;
      if (!n || k0 < need) continue;
      int cx = sx / n, cy = sy / n;
      int d = (cx > dvPl2X ? cx - dvPl2X : dvPl2X - cx) +
              (cy > dvPl2Y ? cy - dvPl2Y : dvPl2Y - cy);
      int score = d * 100 + (k0 - need);
      if (score > bestScore) { bestScore = score; d5Room = r; }
    }
    if (d5Room >= 0) {
      d5Denom = roomPaintDenom[d5Room];
      int bestD = -1;
      for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
          if (areaLayer[y][x] != (u8)d5Room || cellKind[y][x] != 0 ||
              painted[y][x]) continue;
          int dp = x - dvPl2X; if (dp < 0) dp = -dp;
          int dpy = y - dvPl2Y; if (dpy < 0) dpy = -dpy;
          int cp = dp > dpy ? dp : dpy;
          if (cp > bestD) { bestD = cp; d5FX = x; d5FY = y; }
        }
      {
        // .sbss (EWRAM): plain statics land in IWRAM .bss, whose
        // headroom under the stack is only a few hundred bytes in
        // AUTOTEST builds (a 4 KB pair there crashed the build)
        static s16 depth[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
        static u16 q[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
        int qh = 0, qt = 0;
        for (int y = 0; y < ROWS; y++)
          for (int x = 0; x < COLS; x++) depth[y][x] = -1;
        for (int y = 0; y < ROWS; y++)
          for (int x = 0; x < COLS; x++) {
            if (areaLayer[y][x] != (u8)d5Room) continue;
            u8 k = cellKind[y][x];
            if (k == 1 || k == 2 || k == 5) continue;
            static const int OX[4] = { 1, -1, 0, 0 };
            static const int OY[4] = { 0, 0, 1, -1 };
            for (int d = 0; d < 4; d++) {
              int nx = x + OX[d], ny = y + OY[d];
              if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
              if (areaLayer[ny][nx] == 0xFF && cellKind[ny][nx] == 0 &&
                  depth[ny][nx] < 0) {
                depth[ny][nx] = 1; q[qt++] = (u16)(ny * COLS + nx);
              }
            }
          }
        while (qh < qt) {
          int li = q[qh++], x = li % COLS, y = li / COLS;
          static const int OX[4] = { 1, -1, 0, 0 };
          static const int OY[4] = { 0, 0, 1, -1 };
          for (int d = 0; d < 4; d++) {
            int nx = x + OX[d], ny = y + OY[d];
            if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS) continue;
            if (areaLayer[ny][nx] == 0xFF && cellKind[ny][nx] == 0 &&
                depth[ny][nx] < 0) {
              depth[ny][nx] = (s16)(depth[y][x] + 1);
              q[qt++] = (u16)(ny * COLS + nx);
            }
          }
        }
        int bestDep = -1;
        for (int y = 0; y < ROWS; y++)
          for (int x = 0; x < COLS; x++) {
            if (depth[y][x] < 0 || painted[y][x]) continue;
            int dp = x - dvPl2X; if (dp < 0) dp = -dp;
            int dpy = y - dvPl2Y; if (dpy < 0) dpy = -dpy;
            if ((dp > dpy ? dp : dpy) < 6) continue;   // outside lights
            if (depth[y][x] > bestDep) {
              bestDep = depth[y][x]; d5DX = x; d5DY = y;
            }
          }
        d5Depth = bestDep;
      }
      for (int y = 0; y < ROWS && d5Far2X < 0; y++)
        for (int x = 0; x < COLS && d5Far2X < 0; x++) {
          u8 a = areaLayer[y][x];
          if (a >= DARK_MAX_ROOMS || (int)a == d5Room ||
              (int)a == spawnRoom || cellKind[y][x] != 0 || painted[y][x])
            continue;
          int dp = x - dvPl2X; if (dp < 0) dp = -dp;
          int dpy = y - dvPl2Y; if (dpy < 0) dpy = -dpy;
          if ((dp > dpy ? dp : dpy) < 6) continue;
          d5Far2X = x; d5Far2Y = y;
        }
    }
    dbgLog(200, d5Room, d5Denom);
    dbgLog(201, d5Depth, d5FX >= 0 && d5DX >= 0 && d5Far2X >= 0);
  }
  if (scriptFrame == 1360)
    dbgLog(203, d5FX >= 0 && !cellLit(d5FX, d5FY),
                d5DX >= 0 && !cellLit(d5DX, d5DY));
  if (scriptFrame == 1380 && d5Room >= 0) {
    int need = (d5Denom + 1) / 2;
    d5PaintN = 0;
    // pass 1 leaves the probe cell F unpainted (its lit state then
    // proves the latch, not the paint); pass 2 tops up with F
    // itself if the room has no margin (the latch evidence then
    // rests on the corridor cell and the post-unpaint probe)
    for (int pass = 0; pass < 2 && d5PaintN < need; pass++)
      for (int y = 0; y < ROWS && d5PaintN < need; y++)
        for (int x = 0; x < COLS && d5PaintN < need; x++) {
          if (areaLayer[y][x] != (u8)d5Room || cellKind[y][x] != 0 ||
              painted[y][x]) continue;
          if (pass == 0 && x == d5FX && y == d5FY) continue;
          paintCell(x, y); queueCellDirty(x, y);
          d5PaintList[d5PaintN][0] = (u8)x;
          d5PaintList[d5PaintN][1] = (u8)y;
          d5PaintN++;
        }
    dbgLog(202, d5PaintN, need);
  }
  if (scriptFrame == 1440) {
    dbgLog(204, d5Room >= 0 && roomLit[d5Room],
                d5FX >= 0 && cellLit(d5FX, d5FY));
    dbgLog(205, d5DX >= 0 && cellLit(d5DX, d5DY),
                d5FX >= 0 && darkLitCell[d5FY][d5FX]);
  }
  if (scriptFrame == 1500) {
    for (int i = 0; i < d5PaintN; i++) {
      unpaintCell(d5PaintList[i][0], d5PaintList[i][1]);
      queueCellDirty(d5PaintList[i][0], d5PaintList[i][1]);
    }
  }
  if (scriptFrame == 1580)
    dbgLog(206, d5Room >= 0 && roomLit[d5Room],
                d5FX >= 0 && cellLit(d5FX, d5FY));
  if (scriptFrame == 1660 && dvMbX >= 0) {
    mbHp = 1;   // one staged blast finishes the mid-boss
    bombs[0].active = 1; bombs[0].cx = dvMbX; bombs[0].cy = dvMbY;
    bombs[0].fuse = 10; bombs[0].passThru = 0; bombs[0].sdir = -1;
  }
  if (scriptFrame == 1800) {
    dbgLog(207, mbDefeated, darkCleared);
    dbgLog(208, d5Far2X >= 0 && cellLit(d5Far2X, d5Far2Y),
                d5Far2X >= 0 && !entHidden(d5Far2X, d5Far2Y));
  }
  // screenshot staging only (tools/darkvis_shots.js): stand in the
  // target room while it is dark (1301..1340) and again while it
  // is latched lit, before and after the unpaint (1450..1579).
  // Runs after the pinning above, so it wins for those frames;
  // every probe sits outside these windows and reads the tables
  // with the player back at dvPl2.
  if (d5FX >= 0 &&
      ((scriptFrame > 1300 && scriptFrame < 1341) ||
       (scriptFrame >= 1450 && scriptFrame < 1580))) {
    pl.p.x = centerOf(d5FX); pl.p.y = centerOf(d5FY);
  }
#endif
#if defined(AUTOTEST_EASYRDV)
  if (scriptFrame == 40) {
    // island: a painted patch around (21,3), cut off from the stairs;
    // a separate painted field (rows 8..13) pushes the rate past 50%
    // so the stairs open on their own. Player waits ON the stairs.
    en[0].stun = 30000; en[0].p.x = centerOf(21); en[0].p.y = centerOf(11);
    en[1].stun = 30000; en[1].p.x = centerOf(21); en[1].p.y = centerOf(9);
    en[2].stun = 30000; en[2].p.x = centerOf(19); en[2].p.y = centerOf(11);
    paintCell(17, 3); paintCell(18, 3); paintCell(17, 4);
    ka.p.x = centerOf(18); ka.p.y = centerOf(3);
    for (int y = 5; y <= 13; y++)
      for (int x = 1; x <= 23; x++)
        if (cellKind[y][x] == 0) paintCell(x, y);
    pl.p.x = centerOf(23); pl.p.y = centerOf(1);   // the stairs cell
    dbgLog(58, respawnFor(0) / 60, karenDownNow());   // EASY: 18 s / 420 f
  }
  if (scriptFrame >= 40) { pl.p.x = centerOf(23); pl.p.y = centerOf(1); }
  if ((scriptFrame % 60) == 0 && scriptFrame >= 60)
    dbgLog(56, fcellX(ka.p.x), fcellY(ka.p.y));
  {
    static int rdvLast = 1;
    if (rdvLast == 1 && dbgState != 1 && dbgState != 0 && dbgState != 5)
      dbgLog(57, dbgState, ratePercent());   // left play: rendezvous done
    if (dbgState == 1) rdvLast = 1; else if (dbgState != 5 && dbgState != 0) rdvLast = dbgState;
  }
#endif
#if defined(AUTOTEST_TRAP)
  if (scriptFrame >= 24 && scriptFrame < 500) ka.down = KAREN_DOWN_F;
  if (scriptFrame == 40) {
    en[1].stun = 30000; en[1].p.x = centerOf(21); en[1].p.y = centerOf(11);
    en[2].stun = 30000; en[2].p.x = centerOf(21); en[2].p.y = centerOf(9);
    // blast trap on the painted spawn row: player steps on it
    trapLayer[13][3] = 1; trapListAdd(3, 13);
    pl.p.x = centerOf(3); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 80) dbgLog(52, trapLayer[13][3], pl.hp);   // gone, HP 2
  if (scriptFrame == 120) {
    trapLayer[13][5] = 2; trapListAdd(5, 13); paintCell(5, 13);
    pl.p.x = centerOf(5); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 150) dbgLog(53, plSleepT > 0 ? 1 : 0, pl.hp);  // asleep
  if (scriptFrame == 400) {
    trapLayer[13][7] = 3; trapListAdd(7, 13); paintCell(7, 13);
    pl.p.x = centerOf(7); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 430) dbgLog(54, fcellX(pl.p.x), fcellY(pl.p.y));  // warped
  if (scriptFrame == 500) {
    // ruling 28: Karen revives next to an enemy on painted ground
    en[1].stun = 30000; en[2].stun = 30000;
    en[0].stun = 0; en[0].alive = 1; en[0].hp = ENEMY_HP;
    en[0].p.x = centerOf(3); en[0].p.y = centerOf(12);
    ka.p.x = centerOf(3); ka.p.y = centerOf(13);
    ka.hp = 0; ka.down = 1; ka.invuln = 0;
  }
  if (scriptFrame >= 500 && scriptFrame < 545) {
    en[0].p.x = centerOf(3); en[0].p.y = centerOf(12);
  }
  if (scriptFrame == 510) dbgLog(56, ka.invuln > 50 ? 1 : 0, ka.hp);  // 60f, HP2
  if (scriptFrame == 540) dbgLog(57, fcellX(ka.p.x), fcellY(ka.p.y)); // shifted
#endif
#if defined(AUTOTEST_TRAPBREAK)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 40) {
    ka.p.x = centerOf(21); ka.p.y = centerOf(5);   // park her clear
    for (int x = 2; x <= 20; x++) cellKind[13][x] = 0;   // clear lane
    // phase 1: blast trap at (6,13), short-fuse bomb at (4,13)
    trapLayer[13][6] = 1; trapListAdd(6, 13);
    bombs[0].active = 1; bombs[0].cx = 4; bombs[0].cy = 13;
    bombs[0].fuse = 30; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 4 * TILE; bombs[0].sy = 13 * TILE;
    pl.p.x = centerOf(1); pl.p.y = centerOf(13);
  }
  if (scriptFrame == 120) dbgLog(135, trapLayer[13][6], painted[13][6]);  // (0,1)
  if (scriptFrame == 140) { pl.p.x = centerOf(6); pl.p.y = centerOf(13); }
  if (scriptFrame == 200) dbgLog(136, pl.hp, trapCd);   // (3,0): never fired
  if (scriptFrame == 220) {
    // phase 2: sleep trap at (9,13); a plain-kicked bomb slides east
    trapLayer[13][9] = 2; trapListAdd(9, 13);
    bombs[0].active = 1; bombs[0].cx = 7; bombs[0].cy = 13;
    bombs[0].fuse = 100000; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 7 * TILE; bombs[0].sy = 13 * TILE;
    kickBomb(&bombs[0], 0);
  }
  if (scriptFrame == 380) dbgLog(137, trapLayer[13][9], bombs[0].cx);  // (0, rest)
  if (scriptFrame == 400) {
    // phase 3: feature OFF -- a blast must leave the trap intact
    trapBreakSetEnabled(0);
    trapLayer[13][16] = 1; trapListAdd(16, 13);
    bombs[1].active = 1; bombs[1].cx = 14; bombs[1].cy = 13;
    bombs[1].fuse = 30; bombs[1].passThru = 0;
    bombs[1].sdir = -1; bombs[1].sx = 14 * TILE; bombs[1].sy = 13 * TILE;
  }
  if (scriptFrame == 480) dbgLog(138, trapLayer[13][16], painted[13][16]);  // (1,1)
  if (scriptFrame == 500) {
    trapBreakSetEnabled(1);
    pl.p.x = centerOf(16); pl.p.y = centerOf(13);   // step on it
  }
  if (scriptFrame == 560) dbgLog(140, pl.hp, trapLayer[13][16]);  // (2,0): fired
#endif
#if defined(AUTOTEST_PUNCH)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 0; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 40) {
    for (int x = 2; x <= 9; x++) cellKind[13][x] = 0;   // clear lane
    cellKind[13][4] = 3; cellKind[13][5] = 3; cellKind[13][6] = 3;
    unpaintCell(4, 13); unpaintCell(5, 13); unpaintCell(6, 13);
    itemRng = 4;   // drop-sure seed (roll 17 < 25): a blast WOULD
                   // drop here, so a punch drop cannot hide
    pl.p.x = centerOf(3); pl.p.y = centerOf(13);
    pl.face = 3;   // facing east, toward the blocks
  }
  if (scriptFrame == 80) dbgLog(142, cellKind[13][4], itemMods.punch);  // (3,0)
  if (scriptFrame == 100) applyItem(7);   // grant the punch glove
  if (scriptFrame == 130) {
    pl.p.x = centerOf(4); pl.p.y = centerOf(13);
    pl.face = 3;
  }
  if (scriptFrame == 135) dbgLog(143, cellKind[13][4], painted[13][4]);  // (0,0)
  if (scriptFrame == 145) dbgLog(144, cellKind[13][5], punchCd > 0 ? 1 : 0);  // (3,1)
  if (scriptFrame == 200) {
    int act = 0;
    for (int i = 0; i < MAX_ITEMS; i++) act += fieldItems[i].active ? 1 : 0;
    dbgLog(145, cellKind[13][5], cellKind[13][6]);   // (0,3)
    dbgLog(146, floorItemDrops, act);               // (0,0): no drops
  }
#endif
#if defined(AUTOTEST_BUMPER)
  if (scriptFrame >= 24) {
    ka.down = KAREN_DOWN_F;   // Karen takes no part in this test
    for (int i = 1; i < MAX_ENEMIES; i++) {
      en[i].stun = 30000;
      en[i].p.x = centerOf(21); en[i].p.y = centerOf(7);
    }
  }
  if (scriptFrame == 40) {
    ka.p.x = centerOf(21); ka.p.y = centerOf(5);   // park her clear
    for (int x = 2; x <= 20; x++) cellKind[13][x] = 0;   // clear lane
    unpaintCell(3, 13);   // the paint assertion's witness cell
    instLayer[13][4] = 1; instLayer[13][10] = 2;   // launcher / pad
    bumperFloorStart(curFloor);
    en[0].alive = 1; en[0].hp = ENEMY_HP;   // stands in the cross
    pl.p.x = centerOf(1); pl.p.y = centerOf(13);
    dbgLog(151, bumperInstalled(), bumperDir());   // (1, 0): east
  }
  if (scriptFrame >= 40 && scriptFrame < 400) {
    en[0].stun = 30000;   // pinned in the future blast cross
    en[0].p.x = centerOf(3); en[0].p.y = centerOf(13);
  }
  if (scriptFrame == 60) bumperTestLaunchNow();
  if (scriptFrame == 160) dbgLog(152, bumperBounced(), painted[13][3]);
  // (1, 0): it bounced at the pad; nothing has painted yet
  if (scriptFrame == 400) {
    dbgLog(153, pl.hp, en[0].alive);   // (2, 0): the neutral blast
                                       // hurt BOTH sides
    dbgLog(154, painted[13][3], bumperBombActive());   // (1, 0)
  }
  if (scriptFrame == 420) { bumperSetEnabled(0); bumperTestLaunchNow(); }
  if (scriptFrame == 460) dbgLog(155, bumperBombActive(), 0);  // (0, 0)
  if (scriptFrame == 480) bumperSetEnabled(1);
#endif
#if defined(AUTOTEST_CORRIDOR)
  {
    static int cState = 0;   // speed trials: 0 wait, 1 bare, 2 paint,
                             // 3 slime-on-paint, 4 done
    static int doorX = -1, doorY = -1, corX = -1, corY = -1;
    static int runX = -1, runY = -1, runLen = 0, runDir = 0;
    static int startX = 0, startY = 0, trialStart = 0, paintFrames = 0;
    static int roamViol = 0, roamAlive = 0;
    static int escStart = -1, escaped = -1, offFrames = 0;
    if (scriptFrame >= 24) { ka.down = KAREN_DOWN_F; pl.invuln = 60; }
    if (scriptFrame >= 100 && doorX >= 0) {
      pl.p.x = centerOf(spawnX); pl.p.y = centerOf(spawnY);   // parked
    }
    if (scriptFrame == 40) {
      // placement audit: on every generated floor, every initial
      // enemy cell and every respawn candidate must be a room cell
      int checked = 0, viol = 0;
      for (int idx = 0; idx < 6; idx++) {
        loadFloor(idx, 3);
        if (!areaValid) viol += 100;
        for (int i = 0; i < FLOORS[idx].enemyCount; i++) {
          checked++;
          if (areaLayer[curEnemyStart[i][1]][curEnemyStart[i][0]] == 0xFF)
            viol++;
        }
        for (int i = 0; i < GEN_SPAWN_PTS; i++) {
          checked++;
          if (areaLayer[curSpawnPts[i][1]][curSpawnPts[i][0]] == 0xFF)
            viol++;
        }
      }
      loadFloor(0, 3);
      dbgLog(156, checked, viol);   // viol must be 0
    }
    if (scriptFrame == 100) {
      // geometry hunt on floor 1: a door cell (room cell outside
      // the spawn room with a corridor neighbour), a corridor cell
      // with a room neighbour, a straight unpainted room run
      static const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
      int spawnArea = areaLayer[spawnY][spawnX];
      for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
          if (doorX < 0 && cellKind[y][x] == 0 &&
              areaLayer[y][x] != 0xFF && areaLayer[y][x] != spawnArea)
            for (int d = 0; d < 4; d++)
              if (cellIsCorridor(x + DX[d], y + DY[d])) {
                doorX = x; doorY = y; break;
              }
          if (corX < 0 && cellIsCorridor(x, y))
            for (int d = 0; d < 4; d++) {
              int nx = x + DX[d], ny = y + DY[d];
              if (nx >= 0 && ny >= 0 && nx < COLS && ny < ROWS &&
                  cellKind[ny][nx] == 0 && areaLayer[ny][nx] != 0xFF) {
                corX = x; corY = y; break;
              }
            }
        }
      for (int y = 0; y < ROWS && runX < 0; y++) {
        int x = 0;
        while (x < COLS) {
          if (cellKind[y][x] == 0 && areaLayer[y][x] != 0xFF &&
              !painted[y][x]) {
            int x0 = x;
            while (x < COLS && cellKind[y][x] == 0 &&
                   areaLayer[y][x] != 0xFF && !painted[y][x]) x++;
            if (x - x0 >= 5) { runX = x0; runY = y; runLen = x - x0; }
          } else x++;
        }
      }
      for (int x = 0; x < COLS && runX < 0; x++) {   // vertical run
        int y = 0;
        while (y < ROWS) {
          if (cellKind[y][x] == 0 && areaLayer[y][x] != 0xFF &&
              !painted[y][x]) {
            int y0 = y;
            while (y < ROWS && cellKind[y][x] == 0 &&
                   areaLayer[y][x] != 0xFF && !painted[y][x]) y++;
            if (y - y0 >= 5) {
              runX = x; runY = y0; runLen = y - y0; runDir = 2;
            }
          } else y++;
        }
      }
      if (doorX < 0 || corX < 0 || runX < 0)
        dbgLog(156, 0, 200);   // setup failure marker (must not appear)
    }
    // ---- terrain-speed trials on en[2] (frames 120..) ----
    if (scriptFrame == 120 && runX >= 0) {
      en[2].alive = 1; en[2].type = 0; en[2].hp = ENEMY_HP;
      en[2].p.x = centerOf(runX); en[2].p.y = centerOf(runY);
      en[2].dir = runDir; en[2].moveTick = 0; en[2].slide = 0;
      en[2].stun = 0; en[2].decideCd = 9999; en[2].flash = 0;
      startX = en[2].p.x; startY = en[2].p.y;
      trialStart = scriptFrame; cState = 1;
    }
    if (cState >= 1 && cState <= 3) {
      en[2].decideCd = 9999; en[2].dir = runDir; en[2].slide = 0;
      en[2].stun = 0; en[2].alive = 1;
      if (((runDir == 0) ? (en[2].p.x - startX)
                         : (en[2].p.y - startY)) >= 48) {
        int frames = scriptFrame - trialStart;
        if (cState == 1) {
          dbgLog(159, frames, 0);   // bare floor: ~96f (interval 2)
          for (int i = 0; i < runLen; i++)
            paintCell(runX + (runDir == 0 ? i : 0),
                      runY + (runDir == 2 ? i : 0));
          en[2].p.x = centerOf(runX); en[2].p.y = centerOf(runY);
          en[2].moveTick = 0;
          startX = en[2].p.x; startY = en[2].p.y;
          trialStart = scriptFrame; cState = 2;
        } else if (cState == 2) {
          paintFrames = frames;     // painted: ~144f (interval 3)
          en[2].type = 5;           // slime: fastest ON paint
          en[2].p.x = centerOf(runX); en[2].p.y = centerOf(runY);
          en[2].moveTick = 0;
          startX = en[2].p.x; startY = en[2].p.y;
          trialStart = scriptFrame; cState = 3;
        } else {
          dbgLog(160, paintFrames, frames);   // slime: ~48f (interval 1)
          en[2].alive = 0; cState = 4;
        }
      }
    }
    // ---- roam window: nobody's centre cell may be a corridor ----
    if (scriptFrame == 200 && doorX >= 0) {
      en[0].alive = 1; en[0].type = 0; en[0].hp = ENEMY_HP;
      en[0].p.x = centerOf(doorX); en[0].p.y = centerOf(doorY);
      en[0].dir = 0; en[0].moveTick = 0; en[0].slide = 0;
      en[0].stun = 0; en[0].decideCd = 0; en[0].flash = 0;
    }
    if (scriptFrame >= 200 && scriptFrame <= 1500) {
      for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!en[i].alive) continue;
        roamAlive = 1;
        if (cellIsCorridor(fcellX(en[i].p.x), fcellY(en[i].p.y)))
          roamViol++;
      }
    }
    if (scriptFrame == 1500)
      dbgLog(157, roamViol > 255 ? 255 : roamViol, roamAlive);
    // ---- escape probe: an enemy placed in a corridor walks out --
    if (scriptFrame == 1560 && corX >= 0) {
      en[1].alive = 1; en[1].type = 0; en[1].hp = ENEMY_HP;
      en[1].p.x = centerOf(corX); en[1].p.y = centerOf(corY);
      en[1].dir = 0; en[1].moveTick = 0; en[1].slide = 0;
      en[1].stun = 0; en[1].decideCd = 0; en[1].flash = 0;
      escStart = scriptFrame; escaped = -1;
    }
    if (escStart > 0 && escaped < 0 && scriptFrame > escStart) {
      int cx = fcellX(en[1].p.x), cy = fcellY(en[1].p.y);
      if (cellKind[cy][cx] == 0 && areaLayer[cy][cx] != 0xFF) {
        escaped = scriptFrame - escStart;
        dbgLog(158, escaped > 255 ? 255 : escaped, 1);
      }
    }
    if (scriptFrame == 2000 && escStart > 0 && escaped < 0)
      dbgLog(158, 255, 0);   // never reached a room: fail
    // ---- ruling OFF: the corridor must be entered again ----
    if (scriptFrame == 2100 && doorX >= 0) {
      enemyRoomOnlySet(0);
      en[0].alive = 1; en[0].type = 0; en[0].hp = ENEMY_HP;
      en[0].p.x = centerOf(doorX); en[0].p.y = centerOf(doorY);
      en[0].dir = 0; en[0].moveTick = 0; en[0].slide = 0;
      en[0].stun = 0; en[0].decideCd = 0; en[0].flash = 0;
    }
    if (scriptFrame >= 2100 && scriptFrame <= 2950) {
      for (int i = 0; i < MAX_ENEMIES; i++)
        if (en[i].alive &&
            cellIsCorridor(fcellX(en[i].p.x), fcellY(en[i].p.y)))
          offFrames++;
    }
    if (scriptFrame == 2950) {
      dbgLog(161, offFrames > 255 ? 255 : offFrames,
             roamViol > 255 ? 255 : roamViol);
      enemyRoomOnlySet(1);
    }
  }
#endif
#if defined(AUTOTEST_TYPES)
  if (scriptFrame >= 24) ka.down = KAREN_DOWN_F;   // keep her out of it
  if (scriptFrame == 40) {
    // kick setup: kicker at (4,13), long-fuse bomb at (3,13)
    en[0].type = 3; en[0].stun = 0; en[0].kickCd = 0; en[0].kickTele = 0;
    en[0].p.x = centerOf(4); en[0].p.y = centerOf(13); en[0].dir = 1;
    en[1].stun = 30000; en[1].p.x = centerOf(21); en[1].p.y = centerOf(11);
    en[2].stun = 30000; en[2].p.x = centerOf(21); en[2].p.y = centerOf(9);
    bombs[0].active = 1; bombs[0].cx = 3; bombs[0].cy = 13;
    bombs[0].fuse = 100000; bombs[0].passThru = 0;
    bombs[0].sdir = -1; bombs[0].sx = 3 * TILE; bombs[0].sy = 13 * TILE;
    pl.p.x = centerOf(3); pl.p.y = centerOf(10);
  }
  if (scriptFrame == 100) dbgLog(61, bombs[0].cx, bombs[0].sdir);  // rest at cx 1
  if (scriptFrame == 120) {
    // strip setup: paint rows 9..13 (floor cells only, except the
    // keeper's own cell (4,13)); keeper pinned on that unpainted cell
    en[0].alive = 0;
    for (int y = 8; y <= 13; y++)
      for (int x = 1; x <= 23; x++)
        if (cellKind[y][x] == 0 && !(x == 4 && y == 13)) paintCell(x, y);
    en[1].type = 2; en[1].stun = 0; en[1].stripT = 0;
    dbgLog(63, ratePercent(), paintedCount());
  }
  if (scriptFrame >= 120 && scriptFrame < 290) {
    en[1].p.x = centerOf(4); en[1].p.y = centerOf(13);
  }
  if (scriptFrame == 290) dbgLog(64, ratePercent(), paintedCount());
  if (scriptFrame == 300) {
    // one-hit kill (ruling 37): fresh bomb at (5,13), enemy in the cross
    en[2].hp = ENEMY_HP; en[2].alive = 1; en[2].stun = 0; en[2].type = 0;
    bombs[1].active = 1; bombs[1].cx = 5; bombs[1].cy = 13;
    bombs[1].fuse = 35; bombs[1].passThru = 0;
    bombs[1].sdir = -1; bombs[1].sx = 5 * TILE; bombs[1].sy = 13 * TILE;
  }
  if (scriptFrame >= 300 && scriptFrame < 345) {
    en[2].p.x = centerOf(5); en[2].p.y = centerOf(12);
  }
  if (scriptFrame == 400) dbgLog(62, en[2].hp, en[2].alive);   // dead: 0 alive
#endif
#if defined(AUTOTEST_SPAWN)
  if (scriptFrame == 40) {
    // P-07 scenario, player at (3,12): distances to the spawn points are
    // (1,1)=13, (23,13)=21, (12,1)=20, (1,7)=7, (23,7)=25. Paint the
    // farthest point (23,7): the old logic would still pick it, the new
    // unpainted-first logic must pick (23,13) instead (cause16).
    pl.p.x = centerOf(3); pl.p.y = centerOf(12);
    en[0].p.x = centerOf(12); en[0].p.y = centerOf(7);   // vacate (23,13)
    painted[7][23] = 1;
    respawnTimer = TELEGRAPH_F + 2;   // pickSpawn runs 2 frames later
    dbgLog(39, painted[7][23], painted[13][23]);   // preconditions: 1, 0
  }
#endif
#if defined(AUTOTEST_EDGE)
  if (scriptFrame >= 40) {
    // P-09 visual check: pin the player mid-field so the camera settles
    // at camX=80/camY=52, and pin enemy 1 half off the left screen edge
    // (sx = 80-8-80 = -8). With partial clipping its right half must be
    // drawn at screen x 0..7; the old edge rule drew nothing at all.
    pl.p.x = centerOf(12); pl.p.y = centerOf(7);
    en[1].p.x = 80; en[1].p.y = centerOf(7);
  }
#endif
#if defined(AUTOTEST_DIE) || defined(AUTOTEST_PAINT) || \
    defined(AUTOTEST_AVOID) || defined(AUTOTEST_CHAIN) || \
    defined(AUTOTEST_HIT) || defined(AUTOTEST_SPAWN) || defined(AUTOTEST_EDGE) || \
    defined(AUTOTEST_BUFFER) || \
    defined(AUTOTEST_TYPES) || defined(AUTOTEST_TRAP) || \
    defined(AUTOTEST_EASYRDV) || defined(AUTOTEST_BOSS) || \
    defined(AUTOTEST_GIMMICK) || defined(AUTOTEST_MIDBOSS) || \
    defined(AUTOTEST_RIVAL) || defined(AUTOTEST_SHOTS) || \
    defined(AUTOTEST_ITEMS) || defined(AUTOTEST_TYPES3) || \
    defined(AUTOTEST_KICK) || defined(AUTOTEST_TIMER) || \
    defined(AUTOTEST_HEROGUN) || defined(AUTOTEST_GUNFIX) || \
    defined(AUTOTEST_LOUIE) || defined(AUTOTEST_GUN) || \
    defined(AUTOTEST_TRAPBREAK) || defined(AUTOTEST_PUNCH) || \
    defined(AUTOTEST_BUMPER) || defined(AUTOTEST_CORRIDOR) || \
    defined(AUTOTEST_KBULLET) || defined(AUTOTEST_SPEED) || \
    defined(AUTOTEST_NEWTYPES) || defined(AUTOTEST_KAREN) || \
    defined(AUTOTEST_PICKUP)
  int acc = 0;
  for (unsigned i = 0; i < sizeof(SCRIPT) / sizeof(SCRIPT[0]); i++) {
    if (scriptFrame < acc + SCRIPT[i].frames) return SCRIPT[i].mask;
    acc += SCRIPT[i].frames;
  }
  return 0;
#else
  (void)scriptFrame;
#ifdef AUTOTEST_HOLD
  // Screenshot variant: play normally until spot 12, then stand still so
  // the (intermittently presenting) emulator window can be captured mid-play.
  if (botSpot >= 12 && botMode == 0) return 0;
#endif
#ifdef AUTOTEST_RETRY
  return retryBot();
#elif defined(AUTOTEST_BLESS)
  return blessBot();
#elif defined(AUTOTEST_ROUTE)
  return routeBot();
#else
  if (dbgState != 1) return 0;   // the bot only plays: no post-mortem
                                 // mode/timeout noise on result screens
#ifdef AUTOTEST_FLOORS
  // Scenario control for the multi-floor route (test ROM only): the bot
  // is a weak player and died to random contact on floor 2 in real runs
  // (HP 1 after floor 1, one touch during a flee-mute push) -- that says
  // nothing about the skeleton under test. Keep both characters
  // invulnerable so the route measures painting / rendezvous /
  // transitions / state initialisation; combat death is covered by the
  // DIE variant with real damage. The player's HP is set to 2 once on
  // floor 1 so the HP carry-over into floor 2 is still exercised with
  // a non-full value (transition log cause43, start snapshot cause42).
  pl.invuln = 60;
  ka.invuln = 60;
  if (curFloor == 0 && playFrames == 100) pl.hp = 2;
  // Per-floor start-state snapshot (stage-1 multi-floor verification),
  // taken 30 frames into each floor -- before the first bomb placed can
  // detonate, so the rate must still be the initial paint only.
  //   cause40: floor no. / territory rate at floor start
  //   cause41: stairs-open flag (must be 0) / Karen on painted floor (1)
  //   cause42: this floor's respawn interval (s) / player HP (carry-over)
  {
    static int flLogged = -1;
    if (playFrames == 30 && flLogged != curFloor) {
      flLogged = curFloor;
      dbgLog(40, curFloor + 1, ratePercent());
      dbgLog(41, stairsOpen, painted[fcellY(ka.p.y)][fcellX(ka.p.x)]);
      dbgLog(42, FLOORS[curFloor].respawnF / 60, pl.hp);
    }
  }
#endif
#ifdef AUTOTEST_INTRO
  // Intro front-load test (2026-12-03 ruling, design review point
  // 1): the clear-route bot plays floor 1 naturally while this
  // hook observes. At playFrames 30 (before the first bomb placed
  // can detonate, so the paint is still the initial paint) the
  // generated placement of enemy 0 is logged from curEnemyStart:
  //   cause184: (Chebyshev enemy0 <-> spawn, min Chebyshev from
  //             enemy 0's cell to a painted cell) = (3..4, 1..2)
  //   cause185: (enemy 0 on a room cell 1/0, frontier anchor
  //             armed 1/0) = (1, 1)
  // The first Karen-bullet hit on enemy 0 must then land inside
  // the first minute, with painting already under way (the rate
  // jump precedes the shot in the designed sequence):
  //   cause186: (playFrames at the first hit, territory rate then)
  //   cause187: (painted count grew since floor start 1/0,
  //             enemy stunned by the hit 1/0) = (1, 1)
  // If the stairs open or 3600 frames pass with no hit, cause188
  // (bulletHits, alive) is logged instead -- its presence is the
  // failure signature. cause189 (enemy.c) marks the anchor's
  // release and must follow the first hit.
  if (curFloor == 0) {
    static int introLogged = 0, introHit = 0, introInitPaint = 0;
    if (playFrames == 30 && !introLogged) {
      introLogged = 1;
      int ex = curEnemyStart[0][0], ey = curEnemyStart[0][1];
      int adx = ex - spawnX; if (adx < 0) adx = -adx;
      int ady = ey - spawnY; if (ady < 0) ady = -ady;
      int dc = adx > ady ? adx : ady;
      int mc = 1 << 29;
      for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
          if (!painted[y][x]) continue;
          int ddx = ex - x; if (ddx < 0) ddx = -ddx;
          int ddy = ey - y; if (ddy < 0) ddy = -ddy;
          int dd = ddx > ddy ? ddx : ddy;
          if (dd < mc) mc = dd;
        }
      dbgLog(184, dc, mc);
      dbgLog(185, cellIsCorridor(ex, ey) ? 0 : 1,
             en[0].specMode == 1 ? 1 : 0);
      introInitPaint = paintedCount();
    }
    if (!introHit && en[0].bulletHits > 0) {
      introHit = 1;
      dbgLog(186, playFrames, ratePercent());
      dbgLog(187, paintedCount() > introInitPaint ? 1 : 0,
             en[0].stun > 0 ? 1 : 0);
    }
    if (!introHit && (stairsOpen || playFrames >= 3600)) {
      introHit = 2;
      dbgLog(188, en[0].bulletHits, en[0].alive);
    }
  }
#endif
  return botHeld();
#endif
#endif
}
#endif

// ---------------------------------------------------------------- main
static void setPalette(void) {
  u16 *pal = (u16 *)0x05000000;
  u16 *opal = (u16 *)0x05000200;
#define RGB(r, g, b) ((u16)(((b) << 10) | ((g) << 5) | (r)))
#define SETP(i, v) pal[i] = (v); opal[i] = (v)
  SETP(C_TRANSP, RGB(0, 0, 0));
  SETP(C_FLOOR, RGB(10, 10, 14)); SETP(C_FLOOR2, RGB(12, 12, 17));
  SETP(C_PAINT, RGB(8, 24, 28));  SETP(C_PAINT2, RGB(6, 19, 23));
  SETP(C_WALL, RGB(14, 14, 18));  SETP(C_WALL2, RGB(21, 21, 27));
  SETP(C_HARD, RGB(15, 11, 9));   SETP(C_HARD2, RGB(24, 19, 14));
  SETP(C_SOFT, RGB(21, 13, 5));   SETP(C_SOFT2, RGB(28, 19, 9));
  SETP(C_BOMB, RGB(4, 4, 6));     SETP(C_BOMB_HI, RGB(25, 25, 29));
  SETP(C_BLAST1, RGB(31, 20, 4)); SETP(C_BLAST2, RGB(31, 10, 2));
  SETP(C_WHITE, RGB(30, 30, 30)); SETP(C_SKIN, RGB(31, 22, 16));
  SETP(C_RED, RGB(28, 6, 6));     SETP(C_BLUE, RGB(6, 12, 28));
  SETP(C_HAIR, RGB(26, 14, 6));   SETP(C_DRESS, RGB(6, 22, 20));
  SETP(C_SLIME, RGB(10, 26, 10)); SETP(C_SLIME2, RGB(6, 18, 6));
  SETP(C_BLACK, RGB(2, 2, 3));    SETP(C_GOLD, RGB(31, 24, 8));
  SETP(C_HUD, RGB(8, 8, 14));     SETP(C_TEXT, RGB(29, 29, 29));
  SETP(C_BULLET, RGB(20, 30, 31)); SETP(C_GRAY, RGB(16, 16, 18));
  SETP(C_DARK, RGB(5, 5, 9));     SETP(C_HEART, RGB(30, 8, 12));
  SETP(C_SKID, RGB(18, 28, 28));
  SETP(C_WATER, RGB(6, 11, 25));  SETP(C_WATER2, RGB(12, 21, 30));
  SETP(C_DARKPNT, RGB(3, 9, 11));
  // 2026-12-05: dim shades for the 5F structure outlines (well
  // below the lit wall colours (14,14,18)/(21,21,27), above the
  // unlit floor's (2,2,3)): shadow / mid / highlight
  SETP(C_DIM0, RGB(3, 3, 5)); SETP(C_DIM1, RGB(6, 6, 10));
  SETP(C_DIM2, RGB(11, 11, 16));
  // ruling 43: hourly-material BG palettes (BG palette only; the OBJ
  // palette has its own layout and is loaded in genSprites)
  {
    static const u16 *const srcs[8] = {
      hourlyPalS01, hourlyPalS02, hourlyPalS04, hourlyPalS03,
      hourlyPalS05, hourlyPalS01Open, hourlyPalS01Glow, hourlyPalS03Red
    };
    static const int bases[8] = {
      HPAL_S01, HPAL_S02, HPAL_S04, HPAL_S03,
      HPAL_S05, HPAL_S01_OPEN, HPAL_S01_GLOW, HPAL_S03_RED
    };
    for (int s = 0; s < 8; s++)
      for (int i = 1; i < 16; i++) pal[bases[s] + i] = srcs[s][i];
  }
}

int main(void) {
  timerInit();
  irqInit();
  irqEnable(IRQ_VBLANK);
  setPalette();
  REG_DISPCNT = MODE_4 | BG2_ENABLE;
  gd_mus_set_tracks(gd_tracks, 19);
  gd_mus_set_jingles(gd_jingles, 9);
  gd_mus_init();

  int state = 0;   // 0 title, 1 play, 2 clear, 3 game over,
                   // 4 blessing selection, 5 floor card (stage 2),
                   // 6 medals, 7 route choice (phase E P4),
                   // 8 pico gun choice (phase E P6),
                   // 9 pause (2026-12-04 ruling),
                   // 10 opening movie (P10)
#ifndef AUTOTEST
  state = 10;   // product builds open with the OP movie (P10).
                // AUTOTEST builds keep booting straight to the
                // title so every scripted scenario and long-run
                // baseline is untouched; AUTOTEST_OP opts back in.
#endif
#ifdef AUTOTEST_OP
  state = 10;
#endif
  drawTarget = fb;
  resetGame();
#ifdef AUTOTEST_MUSIC
  // Phase D audit build only (placed after resetGame: the SRAM
  // log is initialised by the game setup): prove every registered
  // track and jingle starts -- gd_mus_current must report the
  // requested id (for jingles, the hand-off target MUS_F1) --
  // then hand control back to the title track. Cause 229 (tracks)
  // / 228 (jingles).
  for (int i = 0; i < 19; i++) {
    gd_mus_play(i);
    gd_mus_update();
    dbgLog(229, i, gd_mus_current());
  }
  for (int i = 0; i < 9; i++) {
    gd_mus_play_jingle(i, MUS_F1);
    gd_mus_update();
    dbgLog(228, i, gd_mus_current());
  }
  gd_mus_play(MUS_S1);
#endif
  u16 prevHeld = 0;
  int drawnState = -1, drawnPhase = -1;
  int cardTimer = 0;
  int musOn = 0;

  while (1) {
    waitVBlank();
    // Hitstop (2026-12-03 ruling, design review point 3): while
    // a freeze is pending, burn whole display frames HERE --
    // before input sampling, before frameCount -- so no game
    // clock advances at all and the frozen frames are invisible
    // to every gameplay value, the AUTOTEST script clock
    // included. The last rendered frame simply stays on screen
    // a few frames longer; the frame-cost budget never sees
    // them (they do no update or render work).
    if (state == 1 && hitstopPending() > 0) { hitstopConsume(); continue; }
    int frameState = state;

    u16 held, pressed;
#ifdef AUTOTEST
    dbgState = state;
    held = autotestHeld();
    pressed = held & ~prevHeld;
    prevHeld = held;
    scriptFrame++;
#if defined(AUTOTEST_DARKVIS) || defined(AUTOTEST_DARK5)
    if (dvWantCard) {   // scenario warp goes through the floor
      dvWantCard = 0;   // card so enterPlay() rebuilds the screen
      state = 5; cardTimer = 0; drawnState = -1;
    }
#endif
#else
    gd_input_poll();
    held = gd_held();
    pressed = gd_pressed();
#endif
    frameCount++;
#ifdef AUTOTEST_MUSIC
    // Phase D audit: log every music-track change with the game
    // state it happened in (cause 230), every jingle start/end
    // (cause 232), and every 600 frames whether the playing
    // sequence's step advanced at least once in the window
    // (cause 231: a = step moved, b = current at window end) --
    // the "current but stuck/silent" failure would show as 0.
    {
      static int musAuditPrev = -1, musAuditJgl = -1;
      static int musAuditStep = -1, musStepMoved = 0;
      int mc = gd_mus_current();
      if (mc != musAuditPrev) {
        dbgLog(230, mc, state);
        musAuditPrev = mc;
      }
      int mj = gd_mus_jingle();
      if (mj != musAuditJgl) {
        dbgLog(232, mj, mc);
        musAuditJgl = mj;
      }
      int ms = gd_mus_step();
      if (ms != musAuditStep) { musStepMoved = 1; musAuditStep = ms; }
      if ((frameCount % 600) == 0 && frameCount > 0) {
        dbgLog(231, musStepMoved, mc);
        musStepMoved = 0;
      }
    }
#endif
#ifdef AUTOTEST_OP
    // P10 audit build only: log each OP cut change with the music
    // track then current (cause 233: expect MUS_S2 from cut 0 on),
    // and the first frame after the movie ends or is skipped
    // (cause 234: state 0; the track reads MUS_S2 on that frame
    // and MUS_S1 from the next, once the title handler runs).
    if (state == 10) {
      static int opAuditCut = -1;
      int c = opFrame / OP_CUT_FRAMES;
      if (c != opAuditCut) { dbgLog(233, c, gd_mus_current()); opAuditCut = c; }
    } else {
      static int opAuditDone = 0;
      if (!opAuditDone) { dbgLog(234, state, gd_mus_current()); opAuditDone = 1; }
    }
#endif
#if defined(AUTOTEST_CUTIN) || defined(AUTOTEST_ED)
    // P10 cut-in / ED audit: log state-11 entry with the cut-in id
    // and the music then current (cause 235) and the return to
    // play (cause 236: state 1 again, world unfrozen); log each ED
    // cut change (cause 237: a = cut, b = track) and the arrival
    // on the result screen (cause 238).
    {
      static int ciAuditIn = 0, edAuditCut = -1, edAuditDone = 0;
      if (state == 11) {
        if (!ciAuditIn) { dbgLog(235, cutinId, gd_mus_current()); ciAuditIn = 1; }
      } else if (ciAuditIn) {
        dbgLog(236, state, 0);
        ciAuditIn = 0;
      }
      if (state == 12) {
        int c = edFrame / ED_CUT_FRAMES;
        if (c != edAuditCut) { dbgLog(237, c, gd_mus_current()); edAuditCut = c; }
      } else if (state == 2 && edAuditCut >= 0 && !edAuditDone) {
        dbgLog(238, edAuditCut, gd_mus_current());
        edAuditDone = 1;
      }
    }
#endif

    switch (state) {
      case 0: {
        if (gd_mus_current() != MUS_S1) { gd_mus_play(MUS_S1); musOn = 1; }
        gd_mus_update();
        int phase = ((frameCount >> 5) & 1) | (difficulty << 1);
        if (drawnState != 0 || drawnPhase != phase) {
          renderTitle(); drawnState = 0; drawnPhase = phase;
        }
        if (pressed & KEY_LEFT) difficulty = (difficulty + 2) % 3;
        if (pressed & KEY_RIGHT) difficulty = (difficulty + 1) % 3;
        if (pressed & (KEY_START | KEY_A)) {
          resetGame();
          setPalette();   // P10: leave the title still's palette
                          // behind (the floor card and everything
                          // after it use the standard palette)
          gd_mus_stop(); musOn = 0;
          state = 5; cardTimer = 0; drawnState = -1;   // floor card first
        }
        break;
      }
      case 1: {
        gd_mus_update();
        // START pauses (2026-12-04 ruling; until then START had
        // no role during play and answered with the deny blip).
        // Leaving via exitPlay() + state 9 mirrors the Pico
        // choice (state 8): updatePlay() simply stops being
        // called, so the whole game world freezes.
        if (pressed & KEY_START) {
          exitPlay();
          state = 9; drawnState = -1;
          gd_sfx_seq(SFX_OPEN, 3, 12);
          break;
        }
        int u0 = costNow();
        int r = updatePlay(held, pressed);
        int uc = costNow() - u0; if (uc < 0) uc += 228;
        if (uc > maxUpdCost) maxUpdCost = uc;
        int r0 = costNow();
        renderPlay();
        int rc = costNow() - r0; if (rc < 0) rc += 228;
        if (rc > maxRenCost) {
          maxRenCost = rc;
          dbgLog(23, r0, costNow());
          dbgLog(24, playFrames & 0xFF, (playFrames >> 8) & 0xFF);
        }
        drawnState = 1;
        if (pendingCutin >= 0) {
          if (r == 0) {
            // P10 boss-intro cut-in: freeze the world exactly
            // like the pause / Pico exits do (exitPlay out,
            // enterPlay back in). The trigger frame's update has
            // fully run -- the arena is sealed, J5 is playing --
            // and play resumes on the same frame state.
            cutinId = pendingCutin; pendingCutin = -1;
            cutinFrame = 0; cutinLeaving = 0; cutinLeaveFade = 16;
            exitPlay();
            state = 11; drawnState = -1;
            break;
          }
          pendingCutin = -1;   // a floor/run transition this frame
                               // supersedes the introduction
        }
        if (r == 1) {
          runFrames += playFrames;   // bank this floor's time into the run
          medalFloorClear();         // phase C4: reflect + evaluate
          if (curFloor + 1 < NUM_FLOORS) {
            // climb together -> blessing selection -> floor card -> next
            // floor. Player HP carries over (no recovery; provisional
            // rule, see MAIN_NOTES.md). The HP is banked now and handed
            // to loadFloor once the card is chosen (state 4).
            pendingKeepHp = pl.hp;
            exitPlay();
            if (routeIsBranchFloor(curFloor)) {
              // P4 / rulings 35 + F2: on branch floors the route
              // choice comes first; the blessing follows in state 7's
              // confirm handler (both are shown, branch first).
              routeBeginChoice();
              state = 7; drawnState = -1;
            } else {
              blessBegin();
              state = 4; drawnState = -1;
            }
            gd_sfx_seq(SFX_OPEN, 3, 12);
          } else {
            medalRunEnd(1);          // phase C4: run-clear reflection
            rankFinalize(1, (int)medalCumPaint);   // P4: grade the run
            // P10: the ending movie (state 12) plays before the
            // result screen; plain AUTOTEST builds keep the old
            // direct route so their baselines are untouched.
            state = ED_ENABLED ? 12 : 2;
            edFrame = 0; edDrawnCut = -1; edLeaving = 0; edLeaveFade = 16;
            drawnState = -1; gd_sfx_seq(SFX_OPEN, 3, 12);
            // phase D: colour-release jingle (J6) into the ending
            // theme part 1 (S4A); parts 2/3 follow on the frame
            // timer in state 2 (the parts have different BPMs, so
            // the engine switches whole tracks).
            gd_mus_play_jingle(JGL_J6, MUS_S4A); musOn = 1;
            clearFrames = 0; clearPart = 0;
            exitPlay();
            dbgLog(8, ratePercent(), paintedCount());
            dbgLog(20, maxFrameCost, maxUpdCost);
            dbgLog(21, maxRenCost, maxKarCost);
            dbgLog(22, maxBfsCost, bfsRuns & 0xFF);
          }
        }
        else if (r == 3) {
          // phase E P6: the player reached Pico on 4F -- leave the
          // play screen for the pierce / rapid choice, then resume
          // the SAME floor (no loadFloor, no time banking: the
          // floor is not finished). enterPlay() on the way back
          // rebuilds the Mode 0 screen exactly like a floor entry.
          exitPlay();
          picoBeginChoice();
          state = 8; drawnState = -1;
          gd_sfx_seq(SFX_OPEN, 3, 12);
        }
        else if (r == 2) {
          deathRate = ratePercent();       // ruling 27: final state
          deathKarenDown = ka.down > 0 ? 1 : 0;
          medalRunEnd(0);                  // phase C4: reflect on death
          rankFinalize(0, (int)medalCumPaint);   // P4: grade the run
          state = 3; drawnState = -1;
          // phase D: the game-over jingle (J3) replaces the plain
          // stop; it ends into silence (track -1).
          gd_mus_play_jingle(JGL_J3, -1); musOn = 1;
          gd_sfx_sweep(400, 40, 40, 12);
          exitPlay();
          dbgLog(9, ratePercent(), 0);
          dbgLog(20, maxFrameCost, maxUpdCost);
          dbgLog(21, maxRenCost, maxKarCost);
          dbgLog(22, maxBfsCost, bfsRuns & 0xFF);
        }
        break;
      }
      case 4: {   // blessing selection (stage 2)
        if (gd_mus_current() != MUS_S3) gd_mus_play(MUS_S3);
        if (musOn) gd_mus_update();
        if (drawnState != 4 || drawnPhase != blessCursor) {
          renderBless(); drawnState = 4; drawnPhase = blessCursor;
        }
        if (pressed & (KEY_LEFT | KEY_UP)) {
          blessCursor = (blessCursor + 2) % 3;
          gd_sfx_seq(SFX_PLACE, 1, 10);
        } else if (pressed & (KEY_RIGHT | KEY_DOWN)) {
          blessCursor = (blessCursor + 1) % 3;
          gd_sfx_seq(SFX_PLACE, 1, 10);
        } else if (pressed & (KEY_A | KEY_START)) {
          blessApply(blessCursor);
          gd_sfx_seq(SFX_OPEN, 3, 12);
          curFloor++;
          loadFloor(curFloor, pendingKeepHp);
          dbgLog(43, curFloor + 1, pendingKeepHp);  // floor reached, HP kept
          state = 5; cardTimer = 0; drawnState = -1;   // floor card next
        }
        break;
      }
      case 7: {   // route choice (phase E P4): safe / danger, then
                 // the blessing screen follows (F2: both are shown)
        if (gd_mus_current() != MUS_S3) gd_mus_play(MUS_S3);
        if (musOn) gd_mus_update();
        if (drawnState != 7 || drawnPhase != routeCursor) {
          renderRoute(); drawnState = 7; drawnPhase = routeCursor;
        }
        if (pressed & (KEY_LEFT | KEY_UP)) {
          if (routeCursor != 0) { routeCursor = 0; gd_sfx_seq(SFX_PLACE, 1, 10); }
        } else if (pressed & (KEY_RIGHT | KEY_DOWN)) {
          if (routeCursor != 1) { routeCursor = 1; gd_sfx_seq(SFX_PLACE, 1, 10); }
        } else if (pressed & (KEY_A | KEY_START)) {
          routeApplyChoice();      // arms the next floor (or not)
          gd_sfx_seq(SFX_OPEN, 3, 12);
          blessBegin();            // strong-only after danger (F2)
          state = 4; drawnState = -1;
        }
        break;
      }
      case 8: {   // pico gun choice (phase E P6): pierce / rapid,
                 // chosen once at acquisition and fixed for the run
        if (musOn) gd_mus_update();
        if (drawnState != 8 || drawnPhase != picoCursor) {
          renderPico(); drawnState = 8; drawnPhase = picoCursor;
        }
        if (pressed & (KEY_LEFT | KEY_UP)) {
          if (picoCursor != 0) { picoCursor = 0; gd_sfx_seq(SFX_PLACE, 1, 10); }
        } else if (pressed & (KEY_RIGHT | KEY_DOWN)) {
          if (picoCursor != 1) { picoCursor = 1; gd_sfx_seq(SFX_PLACE, 1, 10); }
        } else if (pressed & (KEY_A | KEY_START)) {
          picoApplyChoice();       // installs the gun (WeaponOps)
          gd_sfx_seq(SFX_OPEN, 3, 12);
          enterPlay();             // resume the same floor
          state = 1; drawnState = -1;
        }
        break;
      }
      case 9: {   // pause (2026-12-04 ruling): the game world is
                  // frozen (updatePlay is never called); the music
                  // keeps playing, as in the other menu states.
                  // START resumes the same floor via enterPlay().
        if (musOn) gd_mus_update();
        if (drawnState != 9) { renderPause(); drawnState = 9; }
        if (pressed & KEY_START) {
          gd_sfx_seq(SFX_OPEN, 3, 12);
          enterPlay();
          state = 1; drawnState = -1;
        }
        break;
      }
      case 10: {   // opening movie (P10): the six adopted cuts
                   // with the OP track (S2, registered in phase D,
                   // wired here). START / A / B fades out early
                   // into the title; the natural end does the same
                   // off the last cut's own fade-out.
        if (gd_mus_current() != MUS_S2) { gd_mus_play(MUS_S2); musOn = 1; }
        gd_mus_update();
        int cut = opFrame / OP_CUT_FRAMES;
        if (cut >= OP_CUTS) cut = OP_CUTS - 1;
        if (cut != opDrawnCut) { renderOpCut(cut); opDrawnCut = cut; }
        int local = opFrame % OP_CUT_FRAMES;
        int fade = 16;
        if (local < OP_FADE_FRAMES) fade = local * 16 / OP_FADE_FRAMES;
        if (local >= OP_CUT_FRAMES - OP_FADE_FRAMES)
          fade = (OP_CUT_FRAMES - 1 - local) * 16 / OP_FADE_FRAMES;
        if (opLeaving) {
          opLeaveFade -= 2;
          if (opLeaveFade < 0) opLeaveFade = 0;
          if (opLeaveFade < fade) fade = opLeaveFade;
          if (opLeaveFade == 0) { state = 0; drawnState = -1; }
        } else if (pressed & (KEY_START | KEY_A | KEY_B)) {
          opLeaving = 1;
        }
        loadStillPaletteFade(OP_PAL[cut], fade);
        opFrame++;
        if (opFrame >= OP_CUT_FRAMES * OP_CUTS && !opLeaving) {
          state = 0; drawnState = -1;
        }
        break;
      }
      case 11: {   // boss-intro cut-in (P10): full-screen still
                   // over the boss music -- the J5 fanfare that
                   // started on the trigger frame keeps playing
                   // (gd_mus_update), and the mid-boss name banner
                   // follows on the play screen, because msgTimer
                   // only ticks inside updatePlay. START / A / B
                   // skips to the fade-out; the natural span is
                   // fade-in 24 f + hold 150 f + fade-out 24 f.
                   // enterPlay() resumes the frozen floor.
        if (musOn) gd_mus_update();
        if (drawnState != 11) {
          LZ77UnCompWram(CUTIN_IMG[cutinId], fb);
          drawnState = 11;
        }
        int fade = 16;
        if (cutinFrame < CUTIN_FADE_FRAMES)
          fade = cutinFrame * 16 / CUTIN_FADE_FRAMES;
        if (cutinFrame >= CUTIN_FADE_FRAMES + CUTIN_HOLD_FRAMES)
          fade = (CUTIN_FADE_FRAMES + CUTIN_HOLD_FRAMES +
                  CUTIN_FADE_FRAMES - 1 - cutinFrame) * 16 /
                 CUTIN_FADE_FRAMES;
        if (cutinLeaving) {
          cutinLeaveFade -= 2;
          if (cutinLeaveFade < 0) cutinLeaveFade = 0;
          if (cutinLeaveFade < fade) fade = cutinLeaveFade;
          if (cutinLeaveFade == 0) {
            cutinId = -1;
            enterPlay();
            state = 1; drawnState = -1;
            break;
          }
        } else if (pressed & (KEY_START | KEY_A | KEY_B)) {
          cutinLeaving = 1;
        }
        loadStillPaletteFade(CUTIN_PAL[cutinId], fade);
        cutinFrame++;
        if (!cutinLeaving &&
            cutinFrame >= CUTIN_FADE_FRAMES + CUTIN_HOLD_FRAMES +
                          CUTIN_FADE_FRAMES) {
          cutinId = -1;
          enterPlay();
          state = 1; drawnState = -1;
        }
        break;
      }
      case 12: {   // ending movie (P10): the four adopted cuts
                   // (cut 2 = the adopted dragon retake, swapped
                   // in 2026-12-04 -- see scene_stills.h)
                   // with their subtitles, the ending theme
                   // S4A -> S4B -> S4C flowing on the shared part
                   // timer, then the result screen (state 2).
                   // START / A / B fades out early, like the OP.
        if (musOn) gd_mus_update();
        updateEndingMusic();
        int cut = edFrame / ED_CUT_FRAMES;
        if (cut >= ED_CUTS) cut = ED_CUTS - 1;
        if (cut != edDrawnCut) { renderEdCut(cut); edDrawnCut = cut; }
        int local = edFrame % ED_CUT_FRAMES;
        int fade = 16;
        if (local < ED_FADE_FRAMES) fade = local * 16 / ED_FADE_FRAMES;
        if (local >= ED_CUT_FRAMES - ED_FADE_FRAMES)
          fade = (ED_CUT_FRAMES - 1 - local) * 16 / ED_FADE_FRAMES;
        if (edLeaving) {
          edLeaveFade -= 2;
          if (edLeaveFade < 0) edLeaveFade = 0;
          if (edLeaveFade < fade) fade = edLeaveFade;
          if (edLeaveFade == 0) {
            setPalette();   // the result screen draws in the
                            // standard palette, not the still's
            state = 2; drawnState = -1;
            break;
          }
        } else if (pressed & (KEY_START | KEY_A | KEY_B)) {
          edLeaving = 1;
        }
        loadStillPaletteFade(ED_PAL[cut], fade);
        edFrame++;
        if (edFrame >= ED_CUT_FRAMES * ED_CUTS && !edLeaving) {
          setPalette();
          state = 2; drawnState = -1;
        }
        break;
      }
      case 5: {   // floor card (stage 2): ~2 s or any key to skip
        if (musOn) gd_mus_update();
        if (drawnState != 5) {
          renderFloorCard(); drawnState = 5;
          // phase D: floor-start jingle (J1) into the floor track.
          // musOn may be 0 here (run start from the title), so the
          // jingle also arms the music updates for this state.
          gd_mus_play_jingle(JGL_J1, floorTrack(curFloor));
          musOn = 1;
        }
        cardTimer++;
        if (cardTimer >= CARD_FRAMES ||
            (cardTimer > 15 && (pressed & (KEY_A | KEY_B | KEY_START |
                                           KEY_LEFT | KEY_RIGHT |
                                           KEY_UP | KEY_DOWN)))) {
          enterPlay();
          if (gd_mus_current() != floorTrack(curFloor)) {
            gd_mus_play(floorTrack(curFloor));
          }
          musOn = 1;
          state = 1; drawnState = -1;
        }
        break;
      }
      case 2:
        if (musOn) gd_mus_update();
        // phase D: ending theme parts 2/3 on the shared frame
        // timer (it started at the run-clear moment and ran
        // through the ED movie, state 12).
        updateEndingMusic();
        if (drawnState != 2) { renderClear(); drawnState = 2; }
        if (pressed & KEY_START) {
          // phase D: medal fanfare (J7) back into the ending theme.
          gd_mus_play_jingle(JGL_J7, gd_mus_current());
          state = 6; drawnState = -1;
        }
        break;
      case 6:   // medal screen (phase C4)
        if (musOn) gd_mus_update();
        if (drawnState != 6) { renderMedals(); drawnState = 6; }
        if (pressed & (KEY_START | KEY_A)) { state = 0; drawnState = -1; }
        break;
      case 3:
        if (musOn) gd_mus_update();
        if (drawnState != 3) { renderGameOver(); drawnState = 3; }
        if (pressed & KEY_START) { state = 0; drawnState = -1; }
        break;
    }

    // Play screen is Mode 0 (no flip while state == 1). The condition
    // is on the NEW state only, which covers both transition
    // directions:
    //  - floor card -> play: on the frame where state just became 1,
    //    flipping would clobber the DISPCNT=0x1340 that enterPlay()
    //    just set with the Mode 4 value, leaving the display stuck
    //    on the floor card forever (the original bug).
    //  - play -> blessing / clear / game over (Gemini code review
    //    1.1, proven in REVERSE_TRANSITION_AUDIT.md): exitPlay() has
    //    already switched DISPCNT to Mode 4 page 0, whose VRAM still
    //    holds Mode 0 tile data. If the flip were suppressed on this
    //    frame too (the old frameState condition), page 0 would be
    //    DISPLAYED for one frame -- tile data reinterpreted as a
    //    bitmap, i.e. a frame of noise on hardware. Flushing instead
    //    re-displays the last Mode 4 frame (the floor card) from fb
    //    for that frame: a clean, already-seen image.
    if (state != 1) flushAndFlip();
    int cost = costNow();
    if (frameState == 1 && cost > maxFrameCost) maxFrameCost = cost;
  }
  return 0;
}
