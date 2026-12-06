// gen_floor -- Bomdan 2 stage auto-generation (fixed-block method).
//
// Implements SPEC_V1 sec. 2-4 (rulings 22-25, 2026-11-28): floors
// 1-6 are generated on a 32x32 map by the FIXED-BLOCK method -- the
// inner 30x30 is split into a 3x3 grid of 10x10 blocks, each block
// holds one room or one corridor relay point, and a Union-Find
// spanning pass (plus 2 extra loops) guarantees full connectivity.
// The prototype is the user-shared reference code in
// shiren_fixed_block_ref/generate_dungeon_ref.c; the geometry stage
// below reproduces it (with the ruling-23 parameters) bit-for-bit so
// the paired-seed audit (autogen_audit/) can mirror it host-side.
//
// Pipeline per attempt: fixed-block geometry -> entrance widening
// (ruling 24: corridor cells within 2 cells of a room entrance are
// widened to 2 cells) -> spawn / stairs / enemy / respawn placement
// -> obstacles (with the P9 hybrid interior pass first when
// GenParams.interior is on: a few rooms get a Bomberman-style
// pillar grid) -> theme injection (traps on 3F) -> validation
// suite V1..V9. A floor that fails validation is regenerated with
// the next sub-seed (up to GEN_MAX_ATTEMPTS); the caller falls back
// to the fixed map if every attempt fails, so a generated floor can
// never be unwinnable-by-construction.
//
// Ruling 23: the stairs still open at 50% territory; instead the
// generator keeps the paintable floor count inside
// GEN_PAINTABLE_MIN..GEN_PAINTABLE_MAX (target 240) so the pace
// matches the old 233-cell floors.
//
// The generator seeds both of its RNG streams itself per attempt
// (geometry: a private Xorshift32, exactly like the reference code;
// placement: the shared gd_rng stream), so callers must re-seed
// afterwards if they need a known gameplay stream position
// (main.c does).
//
// This file is platform-free apart from gd_rng, so the offline
// paired-seed audit (tools/gen_audit.c) compiles the exact same
// code for the host and measures pass rates over many seeds.
#ifndef GEN_FLOOR_H
#define GEN_FLOOR_H

#include <gba_types.h>

#define GEN_COLS 32
#define GEN_ROWS 32
#define GEN_CELLS (GEN_COLS * GEN_ROWS)
#define GEN_MAX_ENEMIES 6
#define GEN_SPAWN_PTS 5
#define GEN_MAX_ATTEMPTS 32
#define GEN_PAINTABLE_TARGET 240   // ruling 23: centre of the range
#define GEN_PAINTABLE_MIN 200
#define GEN_PAINTABLE_MAX 280
#define GEN_MAX_AREAS 16           // 3x3 blocks = 9, plus headroom

// theme ids (SPEC_V1 sec. 3-2 / ruling 21 floor assignment)
#define GEN_THEME_NORMAL 0   // 1F: standard params + V9 bullet guarantee
#define GEN_THEME_OPEN   1   // 2F: open land, larger rooms, fewer relays
#define GEN_THEME_TRAP   2   // 3F: standard geometry + trap layer injection
#define GEN_THEME_PLAIN  3   // standard geometry, no injection
#define GEN_THEME_WATER  4   // 4F: a river of water cells (kind 5,
                             // unpaintable / unwalkable) with bridges
#define GEN_THEME_CONVEYOR 5 // 6F: conveyor belt strips (conv layer)
                             // 5F darkness is a render-side gimmick:
                             // its generation stays GEN_THEME_PLAIN

typedef struct {
    int theme;
    int enemyCount;      // initial enemies (from FloorDef)
    int paintR;          // base initial-paint radius (for V4/V9)
    int needV9;          // 1 on floor 1 (bullet-guarantee fix-up + check)
    // fixed-block geometry (SPEC_V1 sec. 2-4, ruling 23 starting values)
    int roomMin;         // room side length range (cells)
    int roomMax;
    int relayPct;        // percent of blocks turned into relay points
    int relayMax;        // hard cap on relay points (keeps >= 6 rooms)
    // obstacle / injection targets
    int hardCount;       // hard blocks (kind 2) to place
    int softCount;       // soft blocks (kind 3) to place
    int trapCount;       // traps to inject; -1 = random 8..11
    int interior;        // P9 hybrid interior (E9): 0 = off (the
                         // pass is skipped without touching the RNG
                         // stream, so generation is bit-identical
                         // to the pre-P9 generator), 1 = on
    int arena;           // mid-boss arena (2026-12-04 ruling):
                         // 1 on 3F / 5F. The placement stage picks
                         // the largest room that is neither the
                         // spawn room nor the stairs room (>= 25
                         // geometry cells), EXPANDS it inside its
                         // own block toward 7x7 (at least 6x6, or
                         // the attempt fails), and the obstacle
                         // stages keep pillars / hard / soft blocks
                         // out of it, so the final open area is at
                         // least 36 clear cells and the runtime
                         // lock-in (boss.c) always has a sealable
                         // arena. spawnPts[2] -- the mid-boss spawn
                         // cell -- moves to its centre. 0 = off
                         // (the placement stage is skipped;
                         // generation is unchanged for the other
                         // floors). The expansion + protection fix
                         // and its measurements are recorded at
                         // stage 3c in gen_floor.c.
    int intro;           // intro front-load (2026-12-03 ruling,
                         // design review point 1): 1 on floor 1 only.
                         // Does NOT change generation (the V9 ring
                         // is untouched); it only marks the floor so
                         // prepareFloor hands it on (genIntroLast)
                         // and loadFloor arms the runtime staging:
                         // the frontier anchor + first-shot hold
                         // (enemy.c / karen.c). 0 = feature off.
} GenParams;

typedef struct {
    int attempts;        // attempts used by the accepted generation
                         // (GEN_MAX_ATTEMPTS when all failed)
    int narrowPct;       // narrow-corridor rate of the accepted map
                         // (all corridor cells; informational -- the
                         // V7 gate itself only covers entrance cells)
    int corridorCells;
    int narrowCells;
    int paintable;       // paintable cells of the accepted map
    int rawFloor;        // geometry-stage floor cells (rooms +
                         // corridors + relays, before widening)
    int rooms;           // room count of the accepted map
    int relays;          // relay-point count of the accepted map
    int widened;         // cells dug by the entrance-widening pass
    int interiorRooms;   // P9: rooms that received a pillar grid
    int interiorPillars; // P9: hard pillars placed by the interior
                         // pass (counted in the hardCount budget)
    u32 bspHash;         // FNV-1a of the FIRST attempt's geometry-stage
                         // map (host encoding wall=1 / floor=0);
                         // recorded in SRAM for the paired-seed
                         // audit's verify-sav connection check
    int waterCells;      // M1-follow: water cells of the accepted map
                         // (theme WATER, else 0)
    int beltCells;       // M1-follow: conveyor cells of the accepted
                         // map (theme CONVEYOR, else 0)
    int failCount[13];   // [0] = pre-validation failures (geometry /
                         // placement); [1..12] = how many attempts
                         // failed validation item V1..V12
    int lastFailMask;    // bit v set = last attempt failed Vv
} GenStats;

// Fill `gp` with the per-floor parameter set (SPEC_V1 sec. 2-4).
// enemyCount / paintR come from FloorDef.
void gen_params_for_floor(int floorIdx, int enemyCount, int paintR,
                          GenParams *gp);

// Deterministic per-floor seed derived from the run seed.
u32 gen_floor_seed(u32 runSeed, int floorIdx);

// Generate one floor. On success returns 1 and fills:
//   kind:     GEN_CELLS bytes, cellKind-compatible
//             (0 floor, 1 wall, 2 hard, 3 soft, 4 stairs);
//             the spawn cell is plain floor (kind 0)
//   spawnX/Y, stairsX/Y: placement results (stairs -1 when none)
//   enemy:    GEN_MAX_ENEMIES*2 ints (x,y); entries past enemyCount
//             are set to (-1,-1)
//   spawnPts: GEN_SPAWN_PTS*2 ints (x,y) respawn candidates
//   trap:     GEN_CELLS bytes, trap layer (0 = none, 1 = blast,
//             2 = sleep, 3 = warp; types assigned since phase C2, the
//             generator only decides placement)
//   conv:     GEN_CELLS bytes, conveyor layer (0xFF = none,
//             0..3 = belt direction +x/-x/+y/-y); may be NULL
//   inst:     GEN_CELLS bytes, installation layer (P7: 0 = none,
//             1 = bomb-bumper launcher, 2 = bumper pad; only the
//             CONVEYOR theme places a pair); may be NULL
//   stats:    attempt / validation statistics (may be NULL)
// On total failure returns 0 and the outputs are undefined.
int gen_floor_generate(const GenParams *gp, u32 floorSeed,
                       u8 *kind, int *spawnX, int *spawnY,
                       int *stairsX, int *stairsY,
                       int *enemy, int *spawnPts, u8 *trap,
                       u8 *conv, u8 *inst, GenStats *stats);

// Copy the room-id map (block index per room cell, 0xFF elsewhere)
// of the accepted attempt of the last gen_floor_generate call.
void gen_floor_copy_areas(u8 *out);

#endif // GEN_FLOOR_H
