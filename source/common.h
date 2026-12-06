// Bomdan 2 -- shared declarations for the module split (refactor,
// 2026-12-01). Types, constants and the shared game state are
// declared here; each module's public functions live in its own
// header (gfx.h, field.h, ...). This header only DECLARES:
// every variable below is defined exactly once, in its owning
// module (noted per group).
#ifndef BOMDAN2_COMMON_H
#define BOMDAN2_COMMON_H

#include <gba.h>
#include <string.h>
#include "gd_input.h"
#include "gd_rng.h"
#include "gd_audio.h"
#include "gen_floor.h"

// NOTE: the generated data headers (text_data.h, char_sprites.h,
// enemy_boss_sprites.h, hourly_sprites.h, hourly_bg.h) define
// their tables as header-local statics, so they are included
// ONLY by main.c -- exactly as in the pre-split monolith -- or
// the tables would be duplicated into every module.

// ---------------------------------------------------------------- constants
#define SCR_W 240
#define SCR_H 160
#define TILE 16
#define COLS 32
#define ROWS 32
#define FIELD_W (COLS * TILE)   // 512
#define FIELD_H (ROWS * TILE)   // 512
#define VIEW_H (SCR_H - 24)     // 136 px of field visible vertically
#define FIELD_Y 24              // HUD band height (3 tile rows on BG1)
#define MAX_BOMBS 3             // array capacity; the base simultaneous
                                // limit is BASE_BOMBS (blessing can raise it)
#define BASE_BOMBS 2
#define BOMB_FUSE 110
#define BLAST_TIME 22
#define BOMB_RANGE 2
#define PLAYER_HP 3
#define OPEN_RATE 50            // percent needed to open the stairs
#define MAX_ENEMIES 6
#define KAREN_HP 3
#define KAREN_DOWN_F 600        // 10 s down
#define KAREN_REVIVE_HP 2       // half recovery (decision 8)
// phase C1 / ruling 37: normal enemies die to ONE bomb blast.
// 2026-12-03 ruling (revert to ruling 37; the 2026-12-01
// no-damage interval is superseded): Karen's light bullet and
// Pico's gun deal 1 damage per hit, so four bullet hits kill.
// The damage lands even inside the stun guard below -- only the
// stun is guarded (the boss crush gauge is unaffected).
// Internal scale x4: enemy HP 4, bomb hit 4 (one blast kills).
// Anti-stun-lock safeguard: consecutive bullet hits on the SAME
// enemy stun for 90 -> 45 -> 22 f, and the 3rd hit arms a 180 f
// guard during which bullets connect (and damage) but cannot
// re-stun -- see bulletHitEnemy().
#define ENEMY_HP 4
#define BOMB_ENEMY_DMG 4
#define RESPAWN_F 900           // floor-1 respawn interval (15 s); per-floor value lives in FLOORS[]
#define TELEGRAPH_F 120         // spawn warning 2 s before
#define NUM_FLOORS 8            // stage 2: full 8 floors (SPEC sec. 2)
#ifdef AUTOTEST
#define CARD_FRAMES 2           // floor card is near-instant in test ROMs
#else                           // so the scripted scenarios keep their timing
#define CARD_FRAMES 110         // ~1.8 s on hardware, skippable
#endif

#define NUM_CARDS 6
#define MAX_ITEMS 6
#define ITEM_FLOOR_CAP 3
#define ITEM_DROP_PCT 25
#define ITEM_KINDS 8          // kind ids 0..7: 0..4 classic, 6 kick glove
                              // (P2), 7 punch glove (2026-12-02 ruling).
                              // Kind 5 (barrier shield) was retired by
                              // the 2026-12-03 ruling; the drop roll in
                              // bomb.c skips it (7 live kinds, uniform).

// palette indices
enum {
  C_TRANSP = 0,
  C_FLOOR, C_FLOOR2, C_PAINT, C_PAINT2, C_WALL, C_WALL2, C_HARD, C_HARD2,
  C_SOFT, C_SOFT2, C_BOMB, C_BOMB_HI, C_BLAST1, C_BLAST2,
  C_WHITE, C_SKIN, C_RED, C_BLUE, C_HAIR, C_DRESS, C_SLIME, C_SLIME2,
  C_BLACK, C_GOLD, C_HUD, C_TEXT, C_BULLET, C_GRAY, C_DARK, C_HEART,
  C_SKID,
  C_WATER, C_WATER2, C_DARKPNT,   // M1-follow step 3: water / dark paint
  C_DIM0, C_DIM1, C_DIM2          // 2026-12-05: 5F dim outline shades
};

#define IWRAM_DATA __attribute__((section(".iwram"), aligned(4)))

// ---------------------------------------------------------------- types
typedef struct {
  int enemyCount;                 // initial enemies on this floor
  int respawnF;                   // frames between reinforcements (SPEC 5-2);
                                  // 0 = no generic respawn (boss floor)
  int paintR;                     // initial paint radius around spawn (K5)
  int enemyStart[MAX_ENEMIES][2]; // initial enemy cells (cell coords)
  int spawnPts[5][2];             // respawn candidate cells (P-07)
  int boss;                       // 1 = boss floor (stage 2: no stairs,
                                  // reaching it is a provisional clear)
} FloorDef;

typedef struct { int x, y; } Pos;   // pixel coords of center, field space

typedef struct {
  Pos p; int hp; int invuln; int face; // face: 0 down 1 up 2 left 3 right
} Player;

typedef struct {
  Pos p; int hp; int down; int invuln; int cooldown; int bubble; int face;
} Karen;

typedef struct {
  Pos p; int hp; int alive; int dir; int stun; int moveTick; int slide;
  int flash; int decideCd;
  int type;        // phase C1: 0 basic, 1 flanker, 2 paint-keeper,
                   // 3 kicker, 4 no-skid (shoes); ruling 43: 5 slime,
                   // 6 bat, 7 rock walker; phase E P8 (danger route
                   // only): 8 ink octopus, 9 lantern wisp, 10 gear
                   // roller, 11 prism mimic
  int stunChain;   // consecutive Karen-bullet stuns taken (0..2)
  int bulletGuard; // frames of bullet-stun immunity after a 3rd hit
  int bulletHits;  // total Karen-bullet hits taken (test observability)
  int kickCd;      // kicker: cooldown until the next kick wind-up
  int kickTele;    // kicker: wind-up frames left (>0 = frozen, flashing)
  int kickIdx;     // kicker: bomb index targeted by the wind-up
  int kickDir;     // kicker: direction the bomb will fly
  int stripT;      // paint-keeper (ruling 38): frames toward a strip
  // phase E P8 (route-only species 8-11): small per-species state
  // machine, meaning depends on type --
  //   wisp (9):    specT = sway clock, specDir = sway sign (+1/-1),
  //                specMode = step counter (movement is pixel drift)
  //   roller (10): specMode = 0 roam / 1 telegraph / 2 charge /
  //                3 recover; specT = per-mode timer (charge: steps
  //                taken); specDir = charge direction
  //   mimic (11):  specMode = 0 disguised (still, drawn as an item)
  //                / 1 revealed (chases the player)
  //   octopus (8): unused (its strip reuses stripT)
  int specMode;
  int specT;
  int specDir;
} Enemy;

typedef struct {
  int active; int cx, cy; int fuse; int passThru;
  int sx, sy;      // phase C1: pixel top-left while kicked (sdir >= 0)
  int sdir;        // -1 = resting, 0..3 = sliding direction
                   // (a P2 paintBound field used to live here: the
                   // 2026-12-04 ruling removed the paint bound on
                   // player kicks, so every slide now runs to the
                   // first obstacle, whoever kicked)
} Bomb;

typedef struct {
  int active; int cx, cy; int timer;
  u8 cells[ROWS][COLS];
  u8 hitMask;   // P-05 (ruling 15): bit i = enemy i already damaged by THIS
                // explosion; one blast instance hits each enemy at most once
} Blast;

typedef struct {
  int active; int x, y; Enemy *target; int step;
  int bigT;    // 0 = enemy target; 1 = F8 boss (phase C5);
               // 2 = mid-boss, 3 = rival (M1-follow steps 4/5)
} Bullet;

typedef struct {
  int range;      // blast cross length modifier (cells)
  int bombs;      // simultaneous-bomb limit modifier
  int fuse;       // bomb fuse modifier (frames)
  int respawn;    // respawn interval modifier (frames, negative = faster)
  int paint;      // initial paint radius modifier
  int open;       // stairs opening rate modifier (percent points)
  int rendez;     // rendezvous radius: 0 = adjacent (Chebyshev 1), 1 = 2
  int karenCd;    // Karen light-bullet cooldown modifier (frames)
  int karenDown;  // Karen down-time modifier (frames)
  int invuln;     // player post-hit invulnerability modifier (frames)
  int speed;      // player move speed modifier, in 0.5 px/frame
                  // units (2026-12-02 ruling; card 5 = 2 units =
                  // the +1.0 px it always gave)
} BlessMods;

typedef struct {
  int bombs;        // simultaneous-bomb limit modifier (cap 1)
  int range;        // blast range modifier (cap 2)
  int speed;        // player speed items held (cap 2); each point
                    // is +0.5 px/frame (2026-12-02 ruling)
  int karenPrism;   // Karen strengthening count (cap 2)
  int kick;         // P2: kick glove held -- walking into a resting
                    // bomb kicks it (paint-bound slide, ruling 29)
  int punch;        // 2026-12-02 ruling: punch glove held -- the R
                    // button breaks the soft block directly ahead
                    // (no item drop, no paint, 30f cooldown)
} ItemMods;

typedef struct { u8 active, kind, cx, cy; } FieldItem;

// ---------------------------------------------------------------- shared state
// run / floor state (defined in field.c)
extern int difficulty, curFloor, runFrames, floorChanged;
extern const FloorDef FLOORS[NUM_FLOORS];
extern u8 cellKind[ROWS][COLS], painted[ROWS][COLS];
extern u8 trapLayer[ROWS][COLS], convDir[ROWS][COLS];
extern u8 areaLayer[ROWS][COLS], trapFaint[ROWS][COLS];
extern int darkFloor;
extern int faintAreaLast, faintCellLastX, faintCellLastY;
extern int lastDarkPlCx, lastDarkPlCy, lastDarkKaCx, lastDarkKaCy, lastDarkKaDown;
extern int trapCd, plSleepT, trapHintShown;
extern int paintedNow;
extern int runPaintCells, runStunCount;
extern int runDamageTaken;   // HP actually lost this run (P4: rank input)
extern int karenDownThisFloor, karenDownThisRun, floorOpenFrame;
extern u16 medalNewQueue;
extern char genMap[ROWS][COLS + 1];
extern int curEnemyStart[MAX_ENEMIES][2], curSpawnPts[5][2];
extern u32 runSeed;
extern int genAttemptsLast, genNarrowLast, genFallbackLast;
extern int genIntroLast;
extern u8 genConv[ROWS][COLS];
extern u8 dirtyCells[320][2];
extern int dirtyN;
extern u8 decoLayer[ROWS][COLS];
extern u8 decoCells[24][2];
extern int decoN;
extern int totalPaintable, stairsX, stairsY, spawnX, spawnY, camX, camY;
extern int rateCache;

// entities (player: game.c; karen/bullet: karen.c; enemies:
// enemy.c; bombs/blast: bomb.c)
extern Player pl;
extern Karen ka;
extern Enemy en[MAX_ENEMIES];
extern Bomb bombs[MAX_BOMBS];
extern Blast blast;
extern Bullet bullet;
extern u8 blastList[48][2];
extern int blastListN;
extern u8 blastDirList[48];

// blast danger prediction (defined in bomb.c)
extern u8 dangerMap[ROWS][COLS];
extern int dangerSig, anyDanger;

// karen path state (defined in karen.c)
extern s16 bfsDist[ROWS][COLS];
extern u8 bfsQX[COLS * ROWS], bfsQY[COLS * ROWS];
extern int kPathLen, kPathIdx, kTargetX, kTargetY, kRepathCd;
extern int kFleeing, kFleeX, kFleeY, kFleeSig, kReturnBoost;

// respawn state (defined in enemy.c)
extern int respawnTimer, pendingSpawnX, pendingSpawnY;

// boss / mid-boss / rival state (defined in boss.c)
extern int bossActive, bossDefeated;
extern Pos bossP;
extern int bossHp, bossMaxHp, bossRage, bossDir, bossMoveTick, bossDecideCd;
extern int bossFlash, bossStun, bossState, bossStateT, bossAtkCd, bossCrush;
extern int bossTx0, bossTy0, bossTx1, bossTy1;
extern int bossBigAlt, bossSummonAlt, bossHitByBlast, bossSumX, bossSumY;
extern int bossCutinShown;   // P10: last-boss intro cut-in fired
extern int mbActive, mbKind;
extern Pos mbP;
extern int mbHp, mbMaxHp, mbFlash, mbStun, mbDir, mbMoveTick, mbDecideCd;
extern int mbCellX, mbCellY, mbState, mbStateT, mbAtkCd, mbCrush, mbEatT, mbTx, mbTy, mbHitByBlast;
// 2026-12-04 mid-boss boss-fight package (boss.c): mbGate marks a
// floor whose stairs open on the mid-boss's defeat instead of the
// 50% territory rule; mbSealed is the arena lock-in state.
extern int mbDefeated, mbGate, mbSealed, mbArenaRoom, mbDoorN;
extern int mbCutinShown;   // P10: mid-boss intro cut-in fired
extern int mbDoors[16][2];
extern int rvActive;
extern Pos rvP;
extern int rvHp, rvFlash, rvStun, rvFace, rvDir, rvMoveTick, rvDecideCd;
extern int rvKickCd, rvKickTele, rvKickIdx, rvKickDir, rvShoveCd, rvHitByBlast;

// blessings / items (defined in item.c)
extern BlessMods bless;
extern int blessOffer[3], blessCursor, pendingKeepHp;
extern ItemMods itemMods;
extern FieldItem fieldItems[MAX_ITEMS];
extern int floorItemDrops;
extern u32 itemRng;

// game flow state (defined in game.c)
extern int frameCount, karenIdeaT, playFrames;
extern int msgTimer, msgKind, hintShown, firstBombDone;
extern int stairsOpen, openJingleDone, rendezReady;
extern int maxFrameCost, maxUpdCost, maxRenCost, maxKarCost, maxBfsCost, bfsRuns;
extern int hurtCause;
extern int lastContactType, lastContactBoss, lastContactMid;

// framebuffer / draw state (defined in gfx.c)
extern u8 fb[SCR_W * SCR_H];
extern u8 *drawTarget;
extern int drawStride, drawClipW, drawClipH, displayPage;

// SFX tables (defined in game.c, with the music data)
extern const s16 SFX_OPEN[][2], SFX_SHOT[][2], SFX_PLACE[][2];
extern const s16 SFX_HIT[][2], SFX_DENY[][2];
// Phase D (2026-12-04): parameterised from the delivered SE WAVs
// (music/se_work/SE_INSPECTION.md; volumes follow the RMS ratios).
extern const s16 SFX_EHIT[][2], SFX_BOSSHIT[][2], SFX_KHIT[][2];
extern const s16 SFX_KREV[][2], SFX_KICK[][2], SFX_APPEAR[][2];
extern const s16 SFX_TELE[][2], SFX_EAT[][2], SFX_SLEEP[][2];
extern const s16 SFX_REVEAL[][2], SFX_BLESS[][2], SFX_BDEATH[][2];

// Music event hooks (defined in main.c with the track wiring).
// Boss/Karen modules call these instead of touching the music
// state directly, so the track policy lives in one place.
void musOnMidBossSealed(void);    // J5 fanfare -> boss track
void musOnBossDown(void);         // boss defeated -> floor track
void musOnBossRage3(void);        // 8F rage stage 3 -> B2RAGE
void musOnRivalEngage(void);      // first rival interference -> B3
void musOnKarenDown(void);        // J4a
void musOnKarenRevive(void);      // J4b -> current track
void musOnRendezvous(void);       // J2b -> current track

// P10 boss-intro cut-ins (defined in main.c with the scene-state
// wiring, same hook pattern as the musOn* calls): id 0 = 3F
// mid-boss, 1 = 5F mid-boss, 2 = 7F rival, 3 = 8F last boss.
// Inert in plain AUTOTEST builds (see main.c), so scripted
// baselines never see the interruption.
void cutinRequest(int id);

// ---------------------------------------------------------------- tiny helpers
static inline int fcellX(int px) { return px / TILE; }
static inline int fcellY(int py) { return py / TILE; }
static inline int centerOf(int c) { return c * TILE + TILE / 2; }

static inline int itemRoll(void) {   // dedicated stream: LCG, returns 0..99
  itemRng = itemRng * 1103515245u + 12345u;
  return (int)((itemRng >> 16) % 100);
}
static inline int karenRangeNow(void) { return 3 + (itemMods.karenPrism > 0 ? 1 : 0); }
static inline int karenCdNow(void) {
  int cd = 90 + bless.karenCd - 10 * itemMods.karenPrism;
  return cd < 25 ? 25 : cd;
}
// Pico's gun keeps its own cooldown basis (P6 spec): the 2026-12-02
// light-bullet retune (base CD 55 -> 90) must not leak into the gun,
// so the gun reads this preserved formula instead of karenCdNow().
static inline int gunCdNow(void) {
  int cd = 55 + bless.karenCd - 10 * itemMods.karenPrism;
  return cd < 25 ? 25 : cd;
}

// Effective parameters: base value + accumulated blessing /
// item modifiers (blessings reset per run, items per run too).
static inline int blastRange(void) {
  int r = BOMB_RANGE + bless.range + itemMods.range;
  return r < 1 ? 1 : r;
}
static inline int maxBombsNow(void) {
  int n = BASE_BOMBS + bless.bombs + itemMods.bombs;
  return n > MAX_BOMBS ? MAX_BOMBS : n;   // the bombs[] array is the cap
}
static inline int bombFuseNow(void) { return BOMB_FUSE + bless.fuse; }
static inline int openRateNow(void) {
  int r = OPEN_RATE + bless.open;
  if (r < 1) r = 1; if (r > 100) r = 100;
  return r;
}
static inline int rendezRadius(void) {
  int r = 1 + bless.rendez;
  if (difficulty == 0 && r < 2) r = 2;   // ruling 26: EASY rendezvous
  return r;
}
// Karen's down duration with difficulty applied (ruling 14: EASY 7 s)
static inline int karenDownNow(void) {
  int v = KAREN_DOWN_F + bless.karenDown - (difficulty == 0 ? 180 : 0);
  return v < 60 ? 60 : v;
}
// P1 / DI (RouteMods): the respawn composition also draws its route
// term from route.c -- see route.h for the accessor family. Declared
// here because the inline below composes it; route.c defines it.
int routeRespawnMod(void);
// respawn interval of a floor with blessings applied; 0 = no respawn
// (boss floor). The SPEC 5-2 floor of 9 s (540f) is never undercut.
static inline int respawnFor(int idx) {
  int base = FLOORS[idx].respawnF;
  if (base <= 0) return 0;
  int v = base + bless.respawn + routeRespawnMod()
        + (difficulty == 0 ? 300 : 0);  // EASY +5 s (2026-12-04:
                                        // widened from +3 s)
  return v < 540 ? 540 : v;
}


#endif  // BOMDAN2_COMMON_H
