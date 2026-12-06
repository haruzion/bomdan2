// field.c -- cells, paint, traps, conveyor, camera, floor setup.
#include "common.h"
#include "field.h"
#include "game.h"
#include "enemy.h"   // introFrontEnabled (intro front-load master switch)

static const char FLOOR_MAPS[NUM_FLOORS][ROWS][COLS + 1] = {
  { // floor 1
    "################################",
    "#......................S########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#....b....b...b.....b...########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#.....b.....b.....b.....########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#....b....b...b.....b...########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#.....b.....b.....b.....########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#....b....b...b.....b...########",
    "#.X.X.X.X.X.X.X.X.X.X.X.########",
    "#P........b.....b.......########",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
  },
  { // floor 2
    "################################",
    "################################",
    "######################XbXbX#####",
    "###################...bbbbb#####",
    "#####XbXbX#########.##XbX.X#####",
    "#####...............##.....#####",
    "#####X.X.X###############.######",
    "#####.XPX.###############.######",
    "#####.....###############.######",
    "#####X..X.##############..######",
    "#######.################.#######",
    "#######..###############.#######",
    "########.###############.#######",
    "########.##############.....####",
    "######....#########.........####",
    "######....#########.###.....####",
    "######....#########.###.....####",
    "######....#####.....###.....####",
    "######....#####.##########.#####",
    "########.#####..##########.#####",
    "########.#####.###########.#####",
    "########.#####.###########.#####",
    "######...####.....########.#####",
    "######.######.......##......####",
    "######.###........#.##......####",
    "######.###.##.....#.##......####",
    "##......##.########.##......####",
    "##.........########.........####",
    "##......##############.....S####",
    "##......########################",
    "################################",
    "################################",
  },
  { // floor 3
    "################################",
    "################################",
    "################################",
    "################################",
    "#######.....####################",
    "#######.###.....################",
    "#######.########################",
    "#######.########################",
    "#######.################S#######",
    "#####...################.#######",
    "#####.##################.#######",
    "#####.##################.....###",
    "#####.########XbXbX#########.###",
    "#####.#####...bbbbb....#####.###",
    "####XbXbX##.##XbX.X###.###X..X##",
    "####.....##.##.X.X.###.###.X..##",
    "####X.X..##.##.....###........##",
    "####..P..##.##.....#######....##",
    "####........###.##########....##",
    "####.....######.############.###",
    "######.########.#########....###",
    "######.########..########.######",
    "######.#########.########.######",
    "######.#########.######....#####",
    "######.#########.####......#####",
    "######.#########.####.#....#####",
    "####....#######.....#.#....#####",
    "####....###...........##########",
    "####........###.....############",
    "####....#######.....############",
    "################################",
    "################################",
  },
  { // floor 4
    "################################",
    "################################",
    "################################",
    "################################",
    "######XbXb#####XbXbX############",
    "######b...#####bbbbb############",
    "######X.P.......X.X.###X.X.X####",
    "######.X.X#####X.X..###.....####",
    "######....#####...X.........####",
    "###############.....###.....####",
    "#################.##############",
    "#################.##############",
    "##############....##############",
    "#####....#####.#################",
    "#####.......##.#################",
    "#####....##.##.#########.....###",
    "#####....##.........####.....###",
    "#####....#####.####..........###",
    "#####....#####.#########.....###",
    "######.#######.##########.######",
    "######.#######..#########.######",
    "#####..########.#########..#####",
    "#####.#########.##########.#####",
    "#####.#########.##########.#####",
    "#####.########....###......#####",
    "####....##............##########",
    "####....##.###....##############",
    "####S...##.###....##############",
    "####.......###....##############",
    "####....######....##############",
    "################################",
    "################################",
  },
  { // floor 5
    "################################",
    "################################",
    "################################",
    "################################",
    "##########################XbXb##",
    "###........##########.....b...##",
    "###.######.##########.####X.PX##",
    "###.######............####b...##",
    "###.#############.##############",
    "###.#############.##############",
    "###.#############.##############",
    "###.#############.##############",
    "###.#############.##############",
    "###.#########XbXbXb#####XbXbXb##",
    "###......####.........##......##",
    "###.####.####X.X.X.##...X.X.X.##",
    "###.####...........#####......##",
    "###.#########......#####......##",
    "###....######......#######.#####",
    "######.##########.########.#####",
    "######.##########.########.#####",
    "######.##########.########.#####",
    "####......#######.########.#####",
    "####......#######.########.#####",
    "####......###......#####.....###",
    "####......###......#####.....###",
    "####.....S###.........##.....###",
    "#############......##.##.....###",
    "#####################........###",
    "########################.....###",
    "################################",
    "################################",
  },
  { // floor 6
    "################################",
    "################################",
    "################################",
    "##############XbXbX#############",
    "##############b...b..#XbXbX#####",
    "##############X.PXb#.#bbb..#####",
    "######S#######..X..#.#X.X.X#####",
    "######.##########.##...X...#####",
    "######.##########.####...X.#####",
    "######.##########..#############",
    "###....###########.#############",
    "###.##############.#############",
    "###.############X..X############",
    "###.######..........############",
    "###.######.#####.......#########",
    "##....####.#####....##.....#####",
    "##....####.#####....######.#####",
    "##....####.#####....######.#####",
    "##.........######.########...###",
    "##....###########.##########.###",
    "####...#######....##########.###",
    "######.#######.#############.###",
    "#####.....####.###########....##",
    "#####.....##....##########....##",
    "#####......#....##########....##",
    "#####......#....####..........##",
    "##########...........#####....##",
    "############....################",
    "############....################",
    "################################",
    "################################",
    "################################",
  },
  { // floor 7
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "########................########",
    "########....b.........S.########",
    "########................########",
    "########...X...X...X....########",
    "########..b....b........########",
    "########................########",
    "########................########",
    "########...X...X...X....########",
    "########................########",
    "########................########",
    "########....b.....b..b..########",
    "########...X...X...X....########",
    "########................########",
    "########.P.....b..b.....########",
    "########................########",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
  },
  { // floor 8
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "#######..................#######",
    "#######.b..............b.#######",
    "#######........b.........#######",
    "#######..................#######",
    "#######....X........X....#######",
    "#######........XX........#######",
    "#######..................#######",
    "#######..................#######",
    "#######...X....XX....X...#######",
    "#######........XX........#######",
    "#######..................#######",
    "#######..................#######",
    "#######........XX........#######",
    "#######....X........X....#######",
    "#######..................#######",
    "#######.........b........#######",
    "#######.b.......P......b.#######",
    "#######..................#######",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
    "################################",
  },
};

const FloorDef FLOORS[NUM_FLOORS] = {
  { 5, 900, 2,
    { {23,13}, {12,7}, {1,1}, {23,5}, {12,11}, {0,0} },
    { {1,1}, {23,13}, {12,1}, {1,7}, {23,7} }, 0 },
  { 5, 900, 2,
    { {25,28}, {22,24}, {27,25}, {22,28}, {26,22}, {0,0} },
    { {8,16}, {25,15}, {5,28}, {15,24}, {25,26} }, 0 },
  { 6, 780, 2,
    { {24,9}, {25,20}, {27,11}, {26,26}, {26,23}, {28,20} },
    { {16,15}, {28,16}, {6,28}, {17,28}, {25,25} }, 0 },
  { 6, 780, 2,
    { {4,29}, {7,25}, {4,26}, {7,29}, {25,24}, {5,22} },
    { {25,8}, {7,16}, {26,17}, {6,27}, {16,27} }, 0 },
  { 6, 780, 2,
    { {9,25}, {4,26}, {9,22}, {4,23}, {6,20}, {28,29} },
    { {16,16}, {27,15}, {7,24}, {16,26}, {26,27} }, 0 },
  { 6, 660, 2,
    { {6,7}, {6,10}, {3,10}, {23,25}, {5,25}, {9,22} },
    { {4,17}, {18,15}, {7,24}, {14,26}, {28,24} }, 0 },
  { 6, 660, 2,
    { {22,21}, {10,9}, {21,10}, {15,10}, {10,15}, {21,15} },
    { {9,9}, {22,10}, {14,14}, {10,21}, {22,21} }, 0 },
  { 0, 0, 2,   // phase C5: boss floor -- boss start = enemyStart[0]
    { {9,9}, {22,9}, {9,22}, {22,22}, {0,0}, {0,0} },
    { {8,15}, {23,15}, {16,8}, {8,8}, {23,23} }, 1 },
};

// run state across floors
int difficulty = 1;        // phase C: 0 EASY, 1 NORMAL, 2 HARD
                                  // (title selection UI arrives in C3;
                                  // behaviour parameters read it already)
int curFloor = 0;          // 0-based index into FLOORS[]
int runFrames = 0;         // cumulative play frames of this run
int floorChanged = 0;      // set on every floor (re)load; the
                                  // AUTOTEST bot uses it to reset itself


u8 cellKind[ROWS][COLS] IWRAM_DATA;   // 0 floor,1 wall,2 hard,3 soft,4 stairs
u8 painted[ROWS][COLS] IWRAM_DATA;
u8 trapLayer[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
                                  // trap layer (phase C2), in EWRAM:
                                  // 0 none, 1 blast, 2 sleep, 3 warp.
                                  // A trap is only VISIBLE once its
                                  // cell is painted (ruling 7).
// M1-follow step 3: conveyor layer + darkness flag (floor gimmicks).
// convDir: 0xFF = no belt, 0..3 = belt direction (+x/-x/+y/-y).
// (EWRAM like trapLayer: steps 1-5's additions pushed the IWRAM
// .bss over its 32 KB in the AUTOTEST builds; neither layer is on a
// per-pixel hot path.)
u8 convDir[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
int darkFloor = 0;         // 5F: render-side darkness
// 2026-12-01 trap easing: room-id map of the current floor (block
// index for room cells, 0xFF for corridors / fixed floors), filled
// by prepareFloor from the generator. A trap in the room the player
// currently occupies renders FAINTLY even on unpainted floor (the
// full reveal still needs paint, ruling 7). Corridor traps have no
// room; they faint-show while the player is on a nearby corridor
// cell (Chebyshev <= 3).
u8 areaLayer[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
// 1 when areaLayer holds a real generator room map for the current
// floor (generated floor, generation succeeded). Fixed / fallback
// floors leave it 0 and areaLayer all-0xFF, which must NOT be read
// as "everything is corridor" (see cellIsCorridor in field.h).
int areaValid = 0;
u8 trapFaint[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
int trapFaintHere(int cx, int cy);   // defined by cellTileBase
int faintAreaLast = -2;    // player area at the last faint
int faintCellLastX = -1;   // refresh (and player cell, for
int faintCellLastY = -1;   // the corridor-proximity rule)
int lastDarkPlCx = -1, lastDarkPlCy = -1;
int lastDarkKaCx = -1, lastDarkKaCy = -1, lastDarkKaDown = 0;
int trapCd = 0;            // re-trigger cooldown (45 f, Bomdan 1)
int plSleepT = 0;          // sleep trap: frames of lost control
int trapHintShown = 0;     // per-floor "paint reveals traps" hint

// phase C0: incremental painted-cell counter. ratePercent() /
// paintedCount() used to rescan all 1024 cells whenever the cache was
// invalidated (i.e. after every detonation) -- a worst-frame cost
// spike. All paint/unpaint transitions now go through paintCell() /
// unpaintCell(), which keep paintedNow exact in O(1).
int paintedNow = 0;

// ------------------------------------------------------------ P0 lists
// O1/O2 list storage (EWRAM .sbss like trapLayer: IWRAM .bss is full,
// and neither list sits on a per-pixel path). See field.h.
u16 paintList[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
s16 paintSlot[COLS * ROWS] __attribute__((section(".sbss"), aligned(4)));
int paintListN = 0;
void paintListReset(void) {
  paintListN = 0;
  for (int i = 0; i < COLS * ROWS; i++) paintSlot[i] = -1;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++)
      if (painted[y][x]) {
        int li = y * COLS + x;
        paintSlot[li] = (s16)paintListN;
        paintList[paintListN++] = (u16)li;
      }
}

u16 trapList[TRAPLIST_MAX] __attribute__((section(".sbss"), aligned(4)));
int trapListN = 0;
void trapListRebuild(void) {
  trapListN = 0;
  for (int y = 0; y < ROWS; y++)
    for (int x = 0; x < COLS; x++)
      if (trapLayer[y][x] && trapListN < TRAPLIST_MAX)
        trapList[trapListN++] = (u16)(y * COLS + x);
}
void trapListAdd(int cx, int cy) {
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return;
  int idx = cy * COLS + cx;
  int i = 0;
  while (i < trapListN && trapList[i] < idx) i++;
  if (i < trapListN && trapList[i] == idx) return;   // already listed
  if (trapListN >= TRAPLIST_MAX) return;
  for (int j = trapListN; j > i; j--) trapList[j] = trapList[j - 1];
  trapList[i] = (u16)idx;
  trapListN++;
}
void trapListRemove(int cx, int cy) {
  int idx = cy * COLS + cx;
  for (int i = 0; i < trapListN; i++)
    if (trapList[i] == idx) {
      for (int j = i; j + 1 < trapListN; j++) trapList[j] = trapList[j + 1];
      trapListN--;
      return;
    }
}
// 2026-12-02 (user ruling): trap destruction. Removal goes through
// exactly the same bookkeeping as step-on consumption (trapLayer +
// O2 list + dirty queue), so the faint-trap refresh and the tile
// pass never see a ghost trap.
int trapBreakEnabled = 1;
void trapBreakSetEnabled(int on) { trapBreakEnabled = on ? 1 : 0; }
int trapBreakAt(int cx, int cy) {
  if (!trapBreakEnabled) return 0;
  if (cx < 0 || cy < 0 || cx >= COLS || cy >= ROWS) return 0;
  if (!trapLayer[cy][cx]) return 0;
  trapLayer[cy][cx] = 0;
  trapListRemove(cx, cy);
  queueCellDirty(cx, cy);
  dbgLog(139, cx, cy);   // ring only (not a key cause): a destruction
                         // is otherwise invisible in the event logs
  return 1;
}
// phase C4: run-local medal counters (system below, after the SRAM
// helpers). paintCell / the bullet count genuine painting and stuns.
int runPaintCells = 0, runStunCount = 0;
int karenDownThisFloor = 0, karenDownThisRun = 0;
int floorOpenFrame = -1;   // playFrames when the stairs opened
u16 medalNewQueue = 0;     // medals earned since the last banner

// ------------------------------------------------- phase C-A: generated
// floors (AUTOGEN_DESIGN.md, ruling 21). Floors 1-6 generate their
// layout at load time from the run seed; floors 7/8 stay fixed
// arenas. loadFloor() reads ONE source -- genMap + the runtime
// placement arrays -- which prepareFloor() fills either from the
// generator or (fixed floors / generator exhaustion) from the fixed
// FLOOR_MAPS / FLOORS data, so no downstream logic changes.
char genMap[ROWS][COLS + 1] __attribute__((section(".sbss"), aligned(4)));   // EWRAM: 32x32 made the IWRAM .bss overflow (see MAIN_NOTES)
int curEnemyStart[MAX_ENEMIES][2];
int curSpawnPts[5][2];
u32 runSeed = 0;           // decided in resetGame (see below)
int genAttemptsLast = 0;   // diagnostics: attempts the last
int genNarrowLast = -1;    // generated floor needed, its
int genFallbackLast = 0;   // narrow rate, and fallback flag
int genIntroLast = 0;      // intro front-load handoff: 1 when the
                           // floor just prepared is the staged
                           // floor 1 (gp->intro, feature on, floor
                           // generated); loadFloor arms the
                           // frontier anchor on enemy 0 then

// The scripted single-floor AUTOTEST scenarios (DIE / AVOID / HIT /
// ...) are keyed to the fixed floor-1 layout cell by cell, so
// they keep the fixed maps; the route bots (FLOORS / BLESS / RETRY)
// steer by BFS over the live map and exercise the generated floors
// under the fixed AUTOTEST run seed (deterministic, design sec. 9).
#if defined(AUTOTEST_DIE) || defined(AUTOTEST_PAINT) || \
    defined(AUTOTEST_AVOID) || defined(AUTOTEST_CHAIN) || \
    defined(AUTOTEST_HIT) || defined(AUTOTEST_SPAWN) || \
    defined(AUTOTEST_EDGE) || \
    defined(AUTOTEST_BUFFER) || defined(AUTOTEST_TYPES) || \
    defined(AUTOTEST_TRAP) || defined(AUTOTEST_EASYRDV) || \
    defined(AUTOTEST_BOSS) || defined(AUTOTEST_GIMMICK) || \
    defined(AUTOTEST_MIDBOSS) || defined(AUTOTEST_RIVAL) || \
    defined(AUTOTEST_SHOTS) || defined(AUTOTEST_ITEMS) || \
    defined(AUTOTEST_TYPES3) || defined(AUTOTEST_TRAPBREAK) || \
    defined(AUTOTEST_BUMPER) || defined(AUTOTEST_NEWTYPES) || \
    defined(AUTOTEST_HEROGUN) || defined(AUTOTEST_GUNFIX)
#define GEN_FIXED_ONLY 1
#endif
int floorIsGenerated(int idx) {
#ifdef GEN_FIXED_ONLY
  (void)idx;
  return 0;
#else
  return idx < 6;   // 1F..6F generated; 7F/8F fixed arenas (sec. 8)
#endif
}

// Fill genMap / curEnemyStart / curSpawnPts / trapLayer for floor
// `idx`, generating the layout when the floor is a generated one.
// Generation runs on the gd_rng stream (seeded per attempt by the
// generator), so on success the gameplay stream is re-seeded from
// the run seed: generation can never leak into gameplay randomness,
// and a (run seed, floor) pair always produces the same floor.
// M1-follow step 3: conveyor layer for the pending floor (0xFF =
// none, 0..3 = belt direction), filled by prepareFloor, consumed by
// loadFloor. Fixed / fallback floors have no belts.
u8 genConv[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
// P7 (E7): installation layer, same prepareFloor -> loadFloor path
// as genConv (0 = none, 1 = launcher, 2 = bumper pad). genInst is
// the pending floor's copy out of the generator; instLayer is the
// live floor's copy. Both EWRAM (.sbss) like the other layers.
u8 genInst[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));
u8 instLayer[ROWS][COLS] __attribute__((section(".sbss"), aligned(4)));


// ---- generator call on a dedicated stack (2026-12-01 refactor fix)
// gen_floor_generate (with its inlined attempt/BFS) uses ~1 KB of
// stack, and the main stack's headroom is only a few dozen bytes:
// measured on the monolith, the deepest stack point during
// generation (sp 0x030078C8) sits just 36 B above the end of both
// libgba's IntrTable (0x03007828..A4) and the .data section
// (0x030078A4..). The module split's real call frames and IWRAM .bss
// growth (gp/st as plain statics pushed IntrTable up 0x8C) ate that
// margin, so generation-time stack writes landed in IntrTable /
// .data and corrupted initialised variables (observed: `difficulty`
// read back as garbage on the title screen -> DIFF_TXT[difficulty]
// out-of-bounds -> drawTextImg spun on a garbage TextImg; other
// variants crashed with illegal opcodes). Running ONLY the
// gen_floor_generate call on a private 8 KB EWRAM stack removes the
// hazard class entirely, for every build variant, without touching
// the generator or any value/condition/order. IRQs are unaffected
// (they run on the IRQ-mode stack), and the generator calls no game
// code (only gd_rng / memset / memcpy). See MAIN_NOTES.md.
static u8 genStack[8192] __attribute__((section(".sbss"), aligned(8)));
struct GenCall {
  const GenParams *gp; u32 seed;
  u8 *kind; int *sx, *sy, *tx, *ty;
  int *enemy, *pts; u8 *trap, *conv, *inst; GenStats *st;
  int result;
};
static void genCallThunk(void *p) {
  struct GenCall *c = (struct GenCall *)p;
  c->result = gen_floor_generate(c->gp, c->seed, c->kind, c->sx, c->sy,
                                 c->tx, c->ty, c->enemy, c->pts,
                                 c->trap, c->conv, c->inst, c->st);
}
__attribute__((used)) static void genCallInner(void (*fn)(void *),
                                               void *arg) { fn(arg); }
__attribute__((naked)) static void genCallOnStack(void (*fn)(void *),
                                                  void *arg,
                                                  void *stackTop) {
  // push {r4, lr}; save sp in r4; switch to the generator stack;
  // call genCallInner(fn, arg) there (a plain bl, so the return
  // interworking is the compiler's business -- a hand-rolled
  // mov lr, pc / bx pair would come back in ARM state on ARMv4T);
  // restore sp and return.
  __asm__ volatile(
    "push {r4, lr}\n"
    "mov r4, sp\n"
    "mov sp, r2\n"
    "bl genCallInner\n"
    "mov sp, r4\n"
    "pop {r4, pc}\n");
}

void prepareFloor(int idx) {
  const FloorDef *fd = &FLOORS[idx];
  int generated = 0;
  memset(trapLayer, 0, sizeof(trapLayer));
  memset(areaLayer, 0xFF, sizeof(areaLayer));
  areaValid = 0;
  memset(trapFaint, 0, sizeof(trapFaint));
  faintAreaLast = -2; faintCellLastX = -1; faintCellLastY = -1;
  memset(genConv, 0xFF, sizeof(genConv));
  memset(genInst, 0, sizeof(genInst));
  genAttemptsLast = 0; genNarrowLast = -1; genFallbackLast = 0;
  genIntroLast = 0;
  if (floorIsGenerated(idx)) {
    // gp/st are static (like the buffers below), and placed in .sbss
    // (EWRAM in this build, see genMap): as plain statics they would
    // land in IWRAM .bss and push libgba's IntrTable up by 0x8C, into
    // the stack's descent zone. The primary fix for the generation
    // stack hazard is the dedicated generator stack above
    // (genCallOnStack); this placement keeps IntrTable at its
    // monolith address as well. prepareFloor is never re-entered
    // (single caller, no IRQ path) and gen_params_for_floor /
    // gen_floor_generate fully overwrite both structs (memset
    // first), so static storage changes no behaviour. See
    // MAIN_NOTES.md.
    static GenParams gp __attribute__((section(".sbss"), aligned(4)));
    static GenStats st __attribute__((section(".sbss"), aligned(4)));
    // phase E P8: the scratch buffers live in .sbss too, for the
    // same reason as gp/st above. As plain statics they cost ~3.2 KB
    // of IWRAM .bss, and the AUTOTEST builds' main-stack headroom
    // over .bss was down to ~0.8 KB: when P8 grew the Enemy struct
    // (+104 B of .bss in total), the deepest play-time stack frames
    // (the multi-floor bots' path/gap searches) began landing in
    // the topmost .data variables and the long bot runs crashed
    // with a wild jump (bisected: the struct growth alone, with no
    // other P8 change, reproduces it). The buffers are written by
    // the generator and consumed inside this one call, never
    // re-entered, so EWRAM placement changes no behaviour -- it
    // just gives every build ~3.2 KB of stack headroom back.
    static u8 kindBuf[GEN_CELLS] __attribute__((section(".sbss"), aligned(4)));
    static u8 trapBuf[GEN_CELLS] __attribute__((section(".sbss"), aligned(4)));
    static u8 convBuf[GEN_CELLS] __attribute__((section(".sbss"), aligned(4)));
    static u8 instBuf[GEN_CELLS] __attribute__((section(".sbss"), aligned(4)));
    static int esBuf[GEN_MAX_ENEMIES][2] __attribute__((section(".sbss"), aligned(4)));
    static int spBuf[GEN_SPAWN_PTS][2] __attribute__((section(".sbss"), aligned(4)));
    int sx = -1, sy = -1, tx = -1, ty = -1;
    u32 floorSeed = gen_floor_seed(runSeed, idx);
    gen_params_for_floor(idx, fd->enemyCount, fd->paintR, &gp);
    // intro front-load master switch (enemy.c): gp->intro only
    // feeds the genIntroLast handoff (generation output is the
    // same either way), so clearing it here disarms the whole
    // runtime staging -- anchor and first-shot hold -- in the
    // same one place
    if (!introFrontEnabled) gp.intro = 0;
    struct GenCall gc = { &gp, floorSeed, kindBuf, &sx, &sy, &tx, &ty,
                          &esBuf[0][0], &spBuf[0][0], trapBuf, convBuf,
                          instBuf, &st, 0 };
    genCallOnStack(genCallThunk, &gc, genStack + sizeof(genStack));
    int genOk = gc.result;
    genRecordFloor(idx, genOk ? st.attempts : GEN_MAX_ATTEMPTS,
                   genOk ? 0 : 1, floorSeed, st.bspHash);
    if (genOk) {
      generated = 1;
      genIntroLast = gp.intro;
      genAttemptsLast = st.attempts;
      genNarrowLast = st.narrowPct;
      for (int y = 0; y < ROWS; y++) {
        for (int x = 0; x < COLS; x++) {
          u8 k = kindBuf[y * COLS + x];
          genMap[y][x] = k == 1 ? '#' : k == 2 ? 'X' : k == 3 ? 'b'
                       : k == 4 ? 'S' : k == 5 ? '~' : '.';
          genConv[y][x] = convBuf[y * COLS + x];
          genInst[y][x] = instBuf[y * COLS + x];
        }
        genMap[y][COLS] = '\0';
      }
      genMap[sy][sx] = 'P';
      memcpy(curEnemyStart, esBuf, sizeof(curEnemyStart));
      memcpy(curSpawnPts, spBuf, sizeof(curSpawnPts));
      for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
          trapLayer[y][x] = trapBuf[y * COLS + x];
      {   // room ids for the faint trap display (see areaLayer)
        static u8 areaBuf[GEN_CELLS];
        gen_floor_copy_areas(areaBuf);
        for (int y = 0; y < ROWS; y++)
          for (int x = 0; x < COLS; x++)
            areaLayer[y][x] = areaBuf[y * COLS + x];
        areaValid = 1;
      }
      // gameplay stream: deterministic per (run, floor), independent
      // of how many attempts generation needed
      gd_rng_seed(runSeed ^ (0x51F15EEDu + (u32)idx * 0x9E3779B9u));
    } else {
      genFallbackLast = 1;   // all 32 attempts failed: fixed map below
    }
  }
  if (!generated) {
    memcpy(genMap, FLOOR_MAPS[idx], sizeof(genMap));
    memcpy(curEnemyStart, fd->enemyStart, sizeof(curEnemyStart));
    memcpy(curSpawnPts, fd->spawnPts, sizeof(curSpawnPts));
  }
  dbgLog(49, genAttemptsLast, genNarrowLast < 0 ? 255 : genNarrowLast);
  if (genFallbackLast) dbgLog(50, idx + 1, 0);
}

// cells whose BG map entries must be refreshed (applied during vblank)
// (320 entries: a max-range detonation queues its blast cells plus the
// 4 neighbours of each for wall-autotile mask refresh; the budgeted
// flush in renderPlay drains the backlog over the following frames)
u8 dirtyCells[320][2];
int dirtyN = 0;
// ruling 43 (hourly material): floor decoration layer. 0 = none,
// 1 = brazier, 2 = glow shroom (5F light objects), 3..6 = throne
// quadrants TL/TR/BL/BR, 7 = boss carpet (8F). Deco cells stay
// walkable floor; only their tile art changes. (The effect-marker
// spawners live below, next to frameCount.)
u8 decoLayer[ROWS][COLS];
u8 decoCells[24][2];
int decoN = 0;
void queueCellDirty(int cx, int cy) {
  if (dirtyN < 320) { dirtyCells[dirtyN][0] = (u8)cx; dirtyCells[dirtyN][1] = (u8)cy; dirtyN++; }
}
int totalPaintable = 0;
int stairsX = 23, stairsY = 1;
int spawnX = 1, spawnY = 13;
int camX = 0, camY = 0;    // camera, field pixels (top-left of view)


int rateCache = -1;   // legacy: kept for the reset sites, unused
