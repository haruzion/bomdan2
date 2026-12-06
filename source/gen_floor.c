// gen_floor -- see gen_floor.h. Pipeline (SPEC_V1 sec. 2-4):
// fixed-block geometry -> entrance widening -> placement ->
// obstacles (P9 interior pass first, when enabled) -> theme
// injection -> V1..V9 validation -> retry / fail.
#include "gen_floor.h"
#include "gd_rng.h"
#include <string.h>

#define EWRAM_BSS __attribute__((section(".sbss"), aligned(4)))

// Working buffers in EWRAM (never IWRAM: Bomdan r34 lesson).
static u8  gKind[GEN_CELLS] EWRAM_BSS;   // final kinds (see gen_floor.h)
static u8  gArea[GEN_CELLS] EWRAM_BSS;   // room block id per cell,
                                         // 0xFF = corridor / relay / wall
static u8  gTrap[GEN_CELLS] EWRAM_BSS;
static u8  gConv[GEN_CELLS] EWRAM_BSS;   // conveyor layer (0xFF = none)
static u8  gInst[GEN_CELLS] EWRAM_BSS;   // installation layer (P7:
                                         // 0 = none, 1 = bomb-bumper
                                         // launcher, 2 = bumper pad)
static u8  gResv[GEN_CELLS] EWRAM_BSS;   // reserved for entities
static s16 gDist[GEN_CELLS] EWRAM_BSS;   // BFS distance from spawn
static int gCand[GEN_CELLS] EWRAM_BSS;   // candidate cell indices
static u8  gQx[GEN_CELLS] EWRAM_BSS;
static u8  gQy[GEN_CELLS] EWRAM_BSS;
static u8  gCorrDist[GEN_CELLS] EWRAM_BSS;  // corridor distance from
                                            // the nearest room (0xFF =
                                            // not a corridor cell)
static int gWidenTargets[GEN_CELLS] EWRAM_BSS;  // corridor cells the
                                                // ruling-24 pass must
                                                // leave 2-wide (V7)
static u8  gDoorZone[GEN_CELLS] EWRAM_BSS;  // room-entrance protection
                                            // (2026-12-01): door cells
                                            // and their neighbours --
                                            // hard blocks never go here

static const int DX4[4] = { 1, -1, 0, 0 };
static const int DY4[4] = { 0, 0, 1, -1 };

static int cellIdx(int x, int y) { return y * GEN_COLS + x; }
static int cheb(int x0, int y0, int x1, int y1) {
    int dx = x0 - x1; if (dx < 0) dx = -dx;
    int dy = y0 - y1; if (dy < 0) dy = -dy;
    return dx > dy ? dx : dy;
}
// passable for distance / connectivity purposes: everything except
// walls and hard blocks (soft blocks count: they can be destroyed).
// Water (kind 5) never counts: nobody can walk or paint there, so a
// land pocket cut off by the river must fail validation (V2).
static int passableKind(u8 k) { return k != 1 && k != 2 && k != 5; }

static void shuffle(int *a, int n) {
    for (int i = n - 1; i > 0; i--) {
        int j = gd_rrange(i + 1);
        int t = a[i]; a[i] = a[j]; a[j] = t;
    }
}

// BFS over floor cells ONLY (kind 0) from (sx,sy); returns 1 when
// every kind-0 cell is reached. Used by soft-block placement, which
// must hold the stricter guarantee (see the placement code): with
// soft blocks counted as solid, the floor graph stays connected.
static int allFloorReached(int sx, int sy) {
    for (int i = 0; i < GEN_CELLS; i++) gDist[i] = -1;
    int qh = 0, qt = 0;
    gQx[qt] = (u8)sx; gQy[qt] = (u8)sy; qt++;
    gDist[cellIdx(sx, sy)] = 0;
    while (qh < qt) {
        int x = gQx[qh], y = gQy[qh]; qh++;
        for (int d = 0; d < 4; d++) {
            int nx = x + DX4[d], ny = y + DY4[d];
            if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
            int ni = cellIdx(nx, ny);
            if (gDist[ni] >= 0 || gKind[ni] != 0) continue;
            gDist[ni] = 1;
            gQx[qt] = (u8)nx; gQy[qt] = (u8)ny; qt++;
        }
    }
    for (int i = 0; i < GEN_CELLS; i++)
        if (gKind[i] == 0 && gDist[i] < 0) return 0;
    return 1;
}

// BFS over gKind (passableKind) from (sx,sy); fills gDist (-1 = none).
static void bfsKind(int sx, int sy) {
    for (int i = 0; i < GEN_CELLS; i++) gDist[i] = -1;
    int qh = 0, qt = 0;
    gQx[qt] = (u8)sx; gQy[qt] = (u8)sy; qt++;
    gDist[cellIdx(sx, sy)] = 0;
    while (qh < qt) {
        int x = gQx[qh], y = gQy[qh]; qh++;
        for (int d = 0; d < 4; d++) {
            int nx = x + DX4[d], ny = y + DY4[d];
            if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
            int ni = cellIdx(nx, ny);
            if (gDist[ni] >= 0 || !passableKind(gKind[ni])) continue;
            gDist[ni] = (s16)(gDist[cellIdx(x, y)] + 1);
            gQx[qt] = (u8)nx; gQy[qt] = (u8)ny; qt++;
        }
    }
}

// ------------------------------------------------------------------
// Fixed-block geometry stage. This stage is mirrored bit-for-bit by
// the paired-seed audit's host reference generator
// (autogen_audit/host_gen/gen_audit_host.c): same private Xorshift32
// stream, same consumption order, same parameters. Do not change one
// without the other.
//
// CANONICAL GEOMETRY (keep in sync with gen_audit_host.c):
//   state: u32 fbState, seeded with the attempt sub-seed (0 -> 1)
//   fb_rand: x ^= x<<13; x ^= x>>17; x ^= x<<5
//   fb_range(lo,hi) = lo + fb_rand() % (hi-lo+1)
//   blocks in (by,bx) order over the 3x3 grid, origin (1+bx*10, 1+by*10):
//     relay roll: fb_rand()%100 < relayPct && relays < relayMax
//       relay: x = ox+fb_range(2,7), y = oy+fb_range(2,7), 1x1 floor
//       room:  w = fb_range(roomMin,roomMax), h = fb_range(roomMin,roomMax)
//              x = ox+fb_range(1,9-w), y = oy+fb_range(1,9-h)
//   edges: 12 adjacencies (right / down), Fisher-Yates with fb_rand
//   spanning pass + 2 extra loops, crank corridors; corridor endpoint
//   rows/cols use fb_range(y+1, y+h-2) for rooms (corner avoidance),
//   the relay coordinate itself for relay points.
//   Output encoding: kind 1 = wall, 0 = floor (rooms + corridors +
//   relays); area = block index for room cells, 0xFF otherwise.
//   Hash: FNV-1a over the kind bytes (wall=1 / floor=0), row-major.
static u32 fbState;
static u32 fb_rand(void) {
    u32 x = fbState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fbState = x;
    return x;
}
static int fb_range(int lo, int hi) {
    return lo + (int)(fb_rand() % (u32)(hi - lo + 1));
}

typedef struct { u8 x, y, w, h, is_room; } FbBlock;
static FbBlock fbBlocks[9];
static u8 fbParent[9];

static u8 fb_find(u8 i) {
    while (fbParent[i] != i) i = fbParent[i];
    return i;
}
static void fb_unite(u8 a, u8 b) {
    u8 ra = fb_find(a), rb = fb_find(b);
    if (ra != rb) fbParent[ra] = rb;
}
static void fb_dig(int x, int y) {
    int i = cellIdx(x, y);
    if (gKind[i] == 1) gKind[i] = 0;   // corridors never overwrite floor
}
static void fb_connect_h(const FbBlock *L, const FbBlock *R) {
    int y1 = L->is_room ? fb_range(L->y + 1, L->y + L->h - 2) : L->y;
    int y2 = R->is_room ? fb_range(R->y + 1, R->y + R->h - 2) : R->y;
    int x1 = L->x + L->w;
    int x2 = R->x - 1;
    int mid = (x1 + x2) / 2;
    for (int x = x1; x <= mid; x++) fb_dig(x, y1);
    for (int x = mid; x <= x2; x++) fb_dig(x, y2);
    int ymin = y1 < y2 ? y1 : y2, ymax = y1 < y2 ? y2 : y1;
    for (int y = ymin; y <= ymax; y++) fb_dig(mid, y);
}
static void fb_connect_v(const FbBlock *T, const FbBlock *B) {
    int x1 = T->is_room ? fb_range(T->x + 1, T->x + T->w - 2) : T->x;
    int x2 = B->is_room ? fb_range(B->x + 1, B->x + B->w - 2) : B->x;
    int y1 = T->y + T->h;
    int y2 = B->y - 1;
    int mid = (y1 + y2) / 2;
    for (int y = y1; y <= mid; y++) fb_dig(x1, y);
    for (int y = mid; y <= y2; y++) fb_dig(x2, y);
    int xmin = x1 < x2 ? x1 : x2, xmax = x1 < x2 ? x2 : x1;
    for (int x = xmin; x <= xmax; x++) fb_dig(x, mid);
}

// Geometry stage outputs (file-scope, read by attempt()).
static int geoRooms, geoRelays, geoFloor;
static u32 geoHash;

static void fb_generate(const GenParams *gp, u32 subSeed) {
    fbState = subSeed ? subSeed : 1;
    for (int i = 0; i < GEN_CELLS; i++) { gKind[i] = 1; gArea[i] = 0xFF; }
    geoRooms = 0; geoRelays = 0;

    for (int by = 0; by < 3; by++) {
        for (int bx = 0; bx < 3; bx++) {
            int idx = by * 3 + bx;
            fbParent[idx] = (u8)idx;
            int ox = 1 + bx * 10, oy = 1 + by * 10;
            FbBlock *b = &fbBlocks[idx];
            if ((int)(fb_rand() % 100) < gp->relayPct &&
                geoRelays < gp->relayMax) {
                b->is_room = 0; b->w = 1; b->h = 1;
                b->x = (u8)(ox + fb_range(2, 7));
                b->y = (u8)(oy + fb_range(2, 7));
                gKind[cellIdx(b->x, b->y)] = 0;
                geoRelays++;
            } else {
                b->is_room = 1;
                b->w = (u8)fb_range(gp->roomMin, gp->roomMax);
                b->h = (u8)fb_range(gp->roomMin, gp->roomMax);
                b->x = (u8)(ox + fb_range(1, 9 - b->w));
                b->y = (u8)(oy + fb_range(1, 9 - b->h));
                for (int y = b->y; y < b->y + b->h; y++)
                    for (int x = b->x; x < b->x + b->w; x++) {
                        int i = cellIdx(x, y);
                        gKind[i] = 0; gArea[i] = (u8)idx;
                    }
                geoRooms++;
            }
        }
    }

    // adjacency edges (right / down), Fisher-Yates shuffle
    typedef struct { u8 a, b, horiz; } FbEdge;
    FbEdge edges[12];
    int ecnt = 0;
    for (int by = 0; by < 3; by++)
        for (int bx = 0; bx < 3; bx++) {
            int idx = by * 3 + bx;
            if (bx + 1 < 3) { edges[ecnt].a = (u8)idx; edges[ecnt].b = (u8)(idx + 1); edges[ecnt].horiz = 1; ecnt++; }
            if (by + 1 < 3) { edges[ecnt].a = (u8)idx; edges[ecnt].b = (u8)(idx + 3); edges[ecnt].horiz = 0; ecnt++; }
        }
    for (int i = ecnt - 1; i > 0; i--) {
        int j = (int)(fb_rand() % (u32)(i + 1));
        FbEdge t = edges[i]; edges[i] = edges[j]; edges[j] = t;
    }
    int extra = 2;
    for (int i = 0; i < ecnt; i++) {
        int a = edges[i].a, b = edges[i].b;
        int need = fb_find((u8)a) != fb_find((u8)b);
        if (need || extra > 0) {
            if (edges[i].horiz) fb_connect_h(&fbBlocks[a], &fbBlocks[b]);
            else                fb_connect_v(&fbBlocks[a], &fbBlocks[b]);
            if (need) fb_unite((u8)a, (u8)b);
            else extra--;
        }
    }

    geoFloor = 0;
    for (int i = 0; i < GEN_CELLS; i++) if (gKind[i] == 0) geoFloor++;
    u32 h = 2166136261u;
    for (int i = 0; i < GEN_CELLS; i++) {
        h ^= (u32)gKind[i];   // wall=1 / floor=0, as the host encodes
        h *= 16777619u;
    }
    geoHash = h;
}

// ------------------------------------------------------------------
// Entrance widening (ruling 24): corridors are 1 cell wide, except
// within 2 cells of a room entrance, where they are widened to 2
// cells so Karen has a sidestepping space near rooms. Corridor
// distance is measured along corridor cells from the room-adjacent
// cell (distance 0); targets are distances 0 and 1 (the "2 cells
// from the entrance" starting value of SPEC sec. 2-4). A target cell
// counts as wide enough when it has a passable neighbour on BOTH
// axes; otherwise a perpendicular wall neighbour is dug. The target
// list is snapshotted before digging and rechecked by V7 after
// obstacle placement.
static int widenTargetN;

static int widen_entrances(void) {
    for (int i = 0; i < GEN_CELLS; i++) gCorrDist[i] = 0xFF;
    int qh = 0, qt = 0;
    for (int y = 0; y < GEN_ROWS; y++)
        for (int x = 0; x < GEN_COLS; x++) {
            int i = cellIdx(x, y);
            if (gKind[i] != 0 || gArea[i] != 0xFF) continue;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX4[d], ny = y + DY4[d];
                if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS)
                    continue;
                if (gArea[cellIdx(nx, ny)] != 0xFF) {
                    gCorrDist[i] = 0;
                    gQx[qt] = (u8)x; gQy[qt] = (u8)y; qt++;
                    break;
                }
            }
        }
    while (qh < qt) {
        int x = gQx[qh], y = gQy[qh]; qh++;
        int cd = gCorrDist[cellIdx(x, y)];
        if (cd >= 1) continue;   // only distances 0 and 1 are targets
        for (int d = 0; d < 4; d++) {
            int nx = x + DX4[d], ny = y + DY4[d];
            if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
            int ni = cellIdx(nx, ny);
            if (gKind[ni] != 0 || gArea[ni] != 0xFF) continue;
            if (gCorrDist[ni] != 0xFF) continue;
            gCorrDist[ni] = (u8)(cd + 1);
            gQx[qt] = (u8)nx; gQy[qt] = (u8)ny; qt++;
        }
    }
    widenTargetN = 0;
    for (int i = 0; i < GEN_CELLS; i++)
        if (gCorrDist[i] <= 1) gWidenTargets[widenTargetN++] = i;

    int dugTotal = 0;
    for (int round = 0; round < 2; round++) {
        int dug = 0;
        for (int t = 0; t < widenTargetN; t++) {
            int i = gWidenTargets[t];
            int x = i % GEN_COLS, y = i / GEN_COLS;
            int hPass = (x > 0 && gKind[i - 1] != 1) ||
                        (x < GEN_COLS - 1 && gKind[i + 1] != 1);
            int vPass = (y > 0 && gKind[i - GEN_COLS] != 1) ||
                        (y < GEN_ROWS - 1 && gKind[i + GEN_COLS] != 1);
            if (hPass && vPass) continue;
            // dig on the axis that has no passage (perpendicular
            // widening); try the positive side first
            for (int s = 0; s < 2; s++) {
                int nx = x, ny = y;
                if (!hPass) nx = x + (s == 0 ? 1 : -1);
                else        ny = y + (s == 0 ? 1 : -1);
                if (nx < 1 || ny < 1 || nx >= GEN_COLS - 1 ||
                    ny >= GEN_ROWS - 1) continue;
                int ni = cellIdx(nx, ny);
                if (gKind[ni] != 1) continue;
                gKind[ni] = 0;   // area stays 0xFF (corridor)
                dug++;
                break;
            }
        }
        dugTotal += dug;
        if (!dug) break;
    }
    return dugTotal;
}

// ------------------------------------------------------------------
// One generation attempt. Returns a fail mask: 0 = success,
// bit 0 (value 1) = pre-validation failure, bit v (v=1..9) = Vv failed.
// On success the results sit in the file-scope outputs below.
static int outSpawnX, outSpawnY, outStairsX, outStairsY;
static int outEnemy[GEN_MAX_ENEMIES][2];
static int outSpawnPts[GEN_SPAWN_PTS][2];
static int outNarrowPct, outCorridor, outNarrow, outPaintable, outRawFloor;
static int outRooms, outRelays, outWidened;
static u32 outBspHash;
static int outTrapTarget;
static int outWater, outBelt, outInstDist;
static int outInteriorRooms, outInteriorPillars;

static int attempt(const GenParams *gp, u32 subSeed) {
    gd_rng_seed(subSeed);
    memset(gTrap, 0, sizeof(gTrap));
    memset(gConv, 0xFF, sizeof(gConv));
    memset(gInst, 0, sizeof(gInst));
    memset(gResv, 0, sizeof(gResv));
    outTrapTarget = 0;
    outWater = 0; outBelt = 0; outInstDist = 0;
    outInteriorRooms = 0; outInteriorPillars = 0;

    // ---- 1. Fixed-block geometry (SPEC_V1 sec. 2-4)
    fb_generate(gp, subSeed);
    outBspHash = geoHash;   // recorded even if later stages fail:
                            // the host reference mirrors this stage
    outRooms = geoRooms;
    outRelays = geoRelays;
    outRawFloor = geoFloor;

    // ---- 2. Entrance widening (ruling 24)
    outWidened = widen_entrances();

    // ---- 3. Placement
    // room floor counts + centroids (rooms = blocks with area ids)
    int areaCount[GEN_MAX_AREAS], areaSumX[GEN_MAX_AREAS],
        areaSumY[GEN_MAX_AREAS];
    int arenaArea = -1;   // mid-boss arena room (stage 3b), -1 = none
    for (int a = 0; a < GEN_MAX_AREAS; a++)
        areaCount[a] = areaSumX[a] = areaSumY[a] = 0;
    for (int y = 0; y < GEN_ROWS; y++)
        for (int x = 0; x < GEN_COLS; x++) {
            int i = cellIdx(x, y);
            if (gKind[i] == 0 && gArea[i] != 0xFF) {
                areaCount[gArea[i]]++;
                areaSumX[gArea[i]] += x; areaSumY[gArea[i]] += y;
            }
        }
    // spawn: a random room with enough floor; cell nearest centroid
    int elig[GEN_MAX_AREAS], nElig = 0;
    for (int a = 0; a < GEN_MAX_AREAS; a++)
        if (areaCount[a] >= 6) elig[nElig++] = a;
    if (nElig == 0) return 1;
    int spawnArea = elig[gd_rrange(nElig)];
    int scx = areaSumX[spawnArea] / areaCount[spawnArea];
    int scy = areaSumY[spawnArea] / areaCount[spawnArea];
    int spawnI = -1, bestD = 1 << 30;
    for (int y = 0; y < GEN_ROWS; y++)
        for (int x = 0; x < GEN_COLS; x++) {
            int i = cellIdx(x, y);
            if (gKind[i] != 0 || gArea[i] != (u8)spawnArea) continue;
            int d = cheb(x, y, scx, scy);
            if (d < bestD) { bestD = d; spawnI = i; }
        }
    if (spawnI < 0) return 1;
    outSpawnX = spawnI % GEN_COLS; outSpawnY = spawnI / GEN_COLS;
    gResv[spawnI] = 1;
    bfsKind(outSpawnX, outSpawnY);   // kinds are 0/1 here: floor BFS

    // stairs: farthest area's farthest cell (Bomdan 1 farthest-room rule)
    int stairsI = -1, stairsBest = -1;
    for (int y = 0; y < GEN_ROWS; y++)
        for (int x = 0; x < GEN_COLS; x++) {
            int i = cellIdx(x, y);
            if (gKind[i] != 0 || gResv[i]) continue;
            if (gArea[i] == (u8)spawnArea) continue;
            if (gDist[i] > stairsBest) { stairsBest = gDist[i]; stairsI = i; }
        }
    if (stairsI < 0) {   // single-area map: farthest floor cell overall
        for (int i = 0; i < GEN_CELLS; i++)
            if (gKind[i] == 0 && !gResv[i] && gDist[i] > stairsBest) {
                stairsBest = gDist[i]; stairsI = i;
            }
    }
    if (stairsI < 0 || stairsBest < 8) return 1;   // degenerate map
    outStairsX = stairsI % GEN_COLS; outStairsY = stairsI / GEN_COLS;
    gResv[stairsI] = 1;

    // enemies: ROOM floor cells at BFS distance >= 6, spread out
    // (2026-12-02 ruling: spawns are room-only, matching the
    // movement restriction -- no enemies in corridors, ever)
    {
        int n = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if (gKind[i] == 0 && !gResv[i] && gDist[i] >= 6 &&
                gArea[i] != 0xFF) gCand[n++] = i;
        if (n < gp->enemyCount) return 1;
        shuffle(gCand, n);
        int placed = 0;
        for (int sep = 3; sep >= 0 && placed < gp->enemyCount; sep--) {
            for (int k = 0; k < n && placed < gp->enemyCount; k++) {
                int i = gCand[k];
                if (gResv[i]) continue;
                int x = i % GEN_COLS, y = i / GEN_COLS, ok = 1;
                for (int e = 0; e < placed; e++)
                    if (cheb(x, y, outEnemy[e][0], outEnemy[e][1]) < sep) ok = 0;
                if (!ok) continue;
                outEnemy[placed][0] = x; outEnemy[placed][1] = y;
                gResv[i] = 1; placed++;
            }
        }
        if (placed < gp->enemyCount) return 1;
        for (int e = gp->enemyCount; e < GEN_MAX_ENEMIES; e++) {
            outEnemy[e][0] = -1; outEnemy[e][1] = -1;
        }
    }

    // respawn candidates: 5 floor cells spread over >= 3 rooms
    {
        int areas[GEN_MAX_AREAS], na = 0;
        for (int a = 0; a < GEN_MAX_AREAS; a++)
            if (areaCount[a] > 0) areas[na++] = a;
        shuffle(areas, na);
        int placed = 0;
        for (int k = 0; k < na && placed < GEN_SPAWN_PTS; k++) {
            int a = areas[k];
            int cx = areaSumX[a] / areaCount[a], cy = areaSumY[a] / areaCount[a];
            int bi = -1, bd = 1 << 30;
            for (int y = 0; y < GEN_ROWS; y++)
                for (int x = 0; x < GEN_COLS; x++) {
                    int i = cellIdx(x, y);
                    if (gKind[i] != 0 || gResv[i] || gArea[i] != (u8)a) continue;
                    int d = cheb(x, y, cx, cy);
                    if (d < bd) { bd = d; bi = i; }
                }
            if (bi < 0) continue;
            outSpawnPts[placed][0] = bi % GEN_COLS;
            outSpawnPts[placed][1] = bi / GEN_COLS;
            gResv[bi] = 1; placed++;
        }
        if (placed < GEN_SPAWN_PTS) {   // top up from free ROOM cells
            // (2026-12-02 ruling: respawn points are room-only too)
            int n = 0;
            for (int i = 0; i < GEN_CELLS; i++)
                if (gKind[i] == 0 && !gResv[i] && gArea[i] != 0xFF)
                    gCand[n++] = i;
            shuffle(gCand, n);
            for (int k = 0; k < n && placed < GEN_SPAWN_PTS; k++) {
                int i = gCand[k];
                outSpawnPts[placed][0] = i % GEN_COLS;
                outSpawnPts[placed][1] = i / GEN_COLS;
                gResv[i] = 1; placed++;
            }
        }
        if (placed < GEN_SPAWN_PTS) return 1;
    }

    // ---- 3b. Mid-boss arena (2026-12-04 ruling): on arena floors
    // the mid-boss gets the largest room that is neither the spawn
    // room nor the stairs room, at least 25 geometry floor cells,
    // and spawnPts[2] (the cell loadFloor spawns the mid-boss on)
    // moves to the room's centroid cell. No qualifying room fails
    // the attempt as a placement failure, so an accepted floor
    // always has a sealable arena (see boss.c mbArenaSetup).
    //
    // ---- 3c. Arena expansion + protection (2026-12-04 fix, owner
    // hands-on report: "the mid-boss's room was not a big room").
    // The 3b guarantee was measured at the GEOMETRY stage, but the
    // obstacle stages then treated the arena like any other room:
    // host measurement over 1000 seeds/floor showed an average of
    // ~12 pillar / hard / soft cells inside it, leaving 20.2 open
    // cells on average (min 4), and the runtime lock-in condition
    // (mbArenaSetup: >= 20 open cells) failed on ~47% of floors --
    // no seal, and a cramped fight even when it did seal. Rooms are
    // at most 6x6 by construction, so selection alone can never
    // promise a boss-fight space (the fixed boss arenas are 16x15
    // and 18x18). The fix therefore does two things:
    //   (1) EXPAND the chosen room inside its own 10x10 block,
    //       carving wall cells only, toward 7x7; a room that cannot
    //       reach 6x6 fails the attempt. 7x7 of clear floor gives
    //       the player and the (large, chasing) mid-boss lanes to
    //       dodge blast crosses in; 6x6 / 36 cells is the floor.
    //   (2) PROTECT it: stages 4a/4 keep every pillar, hard block
    //       and soft block out of the arena (they honour
    //       arenaArea), so the generated open area IS the fight
    //       area and the lock-in threshold is met by construction.
    // Carving is deterministic and consumes no RNG, and every
    // change below is inert when gp->arena == 0 (arenaArea stays
    // -1 and (u8)arenaArea == 0xFF, which the existing candidate
    // filters already exclude), so non-arena floors stay
    // bit-identical.
    if (gp->arena) {
        int stairsArea = gArea[stairsI];
        int bestCount = 24;   // strictly greater: >= 25 cells
        for (int a = 0; a < GEN_MAX_AREAS; a++) {
            if (a == spawnArea || a == stairsArea) continue;
            if (areaCount[a] > bestCount) {
                bestCount = areaCount[a];
                arenaArea = a;
            }
        }
        if (arenaArea < 0) return 1;
        {   // (1) expansion: grow the room rectangle within the
            // room-placement envelope of its own block (offsets
            // 1..8), one side at a time, only into a full wall
            // segment; corridor floor is never absorbed.
            int rx0 = GEN_COLS, ry0 = GEN_ROWS, rx1 = -1, ry1 = -1;
            for (int i = 0; i < GEN_CELLS; i++) {
                if (gArea[i] != (u8)arenaArea) continue;
                int x = i % GEN_COLS, y = i / GEN_COLS;
                if (x < rx0) rx0 = x;
                if (x > rx1) rx1 = x;
                if (y < ry0) ry0 = y;
                if (y > ry1) ry1 = y;
            }
            int bx0 = (rx0 - 1) / 10 * 10 + 2;   // block origin + 1
            int by0 = (ry0 - 1) / 10 * 10 + 2;
            int bx1 = bx0 + 7, by1 = by0 + 7;    // block origin + 8
            int grew = 1;
            while (grew) {
                grew = 0;
                if (rx1 - rx0 + 1 < 7 && rx0 > bx0) {
                    int ok = 1;
                    for (int y = ry0; y <= ry1; y++)
                        if (gKind[cellIdx(rx0 - 1, y)] != 1) { ok = 0; break; }
                    if (ok) {
                        for (int y = ry0; y <= ry1; y++) {
                            int i = cellIdx(rx0 - 1, y);
                            gKind[i] = 0; gArea[i] = (u8)arenaArea;
                            areaCount[arenaArea]++;
                            areaSumX[arenaArea] += rx0 - 1;
                            areaSumY[arenaArea] += y;
                        }
                        rx0--; grew = 1;
                    }
                }
                if (rx1 - rx0 + 1 < 7 && rx1 < bx1) {
                    int ok = 1;
                    for (int y = ry0; y <= ry1; y++)
                        if (gKind[cellIdx(rx1 + 1, y)] != 1) { ok = 0; break; }
                    if (ok) {
                        for (int y = ry0; y <= ry1; y++) {
                            int i = cellIdx(rx1 + 1, y);
                            gKind[i] = 0; gArea[i] = (u8)arenaArea;
                            areaCount[arenaArea]++;
                            areaSumX[arenaArea] += rx1 + 1;
                            areaSumY[arenaArea] += y;
                        }
                        rx1++; grew = 1;
                    }
                }
                if (ry1 - ry0 + 1 < 7 && ry0 > by0) {
                    int ok = 1;
                    for (int x = rx0; x <= rx1; x++)
                        if (gKind[cellIdx(x, ry0 - 1)] != 1) { ok = 0; break; }
                    if (ok) {
                        for (int x = rx0; x <= rx1; x++) {
                            int i = cellIdx(x, ry0 - 1);
                            gKind[i] = 0; gArea[i] = (u8)arenaArea;
                            areaCount[arenaArea]++;
                            areaSumX[arenaArea] += x;
                            areaSumY[arenaArea] += ry0 - 1;
                        }
                        ry0--; grew = 1;
                    }
                }
                if (ry1 - ry0 + 1 < 7 && ry1 < by1) {
                    int ok = 1;
                    for (int x = rx0; x <= rx1; x++)
                        if (gKind[cellIdx(x, ry1 + 1)] != 1) { ok = 0; break; }
                    if (ok) {
                        for (int x = rx0; x <= rx1; x++) {
                            int i = cellIdx(x, ry1 + 1);
                            gKind[i] = 0; gArea[i] = (u8)arenaArea;
                            areaCount[arenaArea]++;
                            areaSumX[arenaArea] += x;
                            areaSumY[arenaArea] += ry1 + 1;
                        }
                        ry1++; grew = 1;
                    }
                }
            }
            if (rx1 - rx0 + 1 < 6 || ry1 - ry0 + 1 < 6) return 1;
            bfsKind(outSpawnX, outSpawnY);   // distances over the
                                             // carved cells too
        }
        int acx = areaSumX[arenaArea] / areaCount[arenaArea];
        int acy = areaSumY[arenaArea] / areaCount[arenaArea];
        int bi = -1, bd = 1 << 30;
        for (int i = 0; i < GEN_CELLS; i++) {
            if (gKind[i] != 0 || gResv[i] ||
                gArea[i] != (u8)arenaArea) continue;
            int d = cheb(i % GEN_COLS, i / GEN_COLS, acx, acy);
            if (d < bd) { bd = d; bi = i; }
        }
        if (bi < 0) return 1;
        outSpawnPts[2][0] = bi % GEN_COLS;
        outSpawnPts[2][1] = bi / GEN_COLS;
        gResv[bi] = 1;   // obstacle stages keep the boss cell clear
    }

    // ---- 4. Obstacles: hard blocks on room cells, never adjacent
    // to another hard block, never next to the stairs (V3/V5 need a
    // paintable neighbour), and never sealing off a floor pocket:
    // every placement is connectivity-checked.
    //
    // Entrance protection (2026-12-01, user ruling): hard blocks
    // never go on a room entrance or around it. A DOOR cell is a
    // room cell (area != 0xFF) 4-adjacent to a corridor cell (area
    // == 0xFF, relays included); the protected zone is the door
    // cells plus their 4-neighbours, i.e. the doorway and the cell
    // right behind it stay clear -- the same "2 cells at the
    // entrance" zone ruling 24 widens on the corridor side. The
    // exclusion is applied at candidate collection, so it holds
    // for the current random placement and for any future grid
    // placement that draws from the same candidate set.
    memset(gDoorZone, 0, sizeof(gDoorZone));
    for (int y = 0; y < GEN_ROWS; y++)
        for (int x = 0; x < GEN_COLS; x++) {
            int i = cellIdx(x, y);
            if (gKind[i] != 0 || gArea[i] == 0xFF) continue;
            int door = 0;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX4[d], ny = y + DY4[d];
                if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS)
                    continue;
                int ni = cellIdx(nx, ny);
                if (gKind[ni] == 0 && gArea[ni] == 0xFF) door = 1;
            }
            if (!door) continue;
            gDoorZone[i] = 1;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX4[d], ny = y + DY4[d];
                if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS)
                    continue;
                gDoorZone[cellIdx(nx, ny)] = 1;
            }
        }
    // ---- 4a. Hybrid interior (P9 / E9; DECISIONS 2026-11-30:
    // the skeleton stays the fixed-block dungeon, and a Bomberman-
    // style interior applies to SOME rooms only, never the whole
    // floor). The chosen rooms get hard-block pillars on a
    // spacing-2 grid: room-local odd/odd cells whose 4 neighbours
    // all belong to the same room, so a pillar never hugs a wall
    // or a doorway and keeps a 1-cell lane on every side (the grid
    // pitch stays wide enough for Karen, per the same ruling).
    // Pillars obey exactly the disciplines of the random hard
    // placement below -- door zone, reserved cells, stairs
    // neighbourhood, and a per-pillar connectivity check -- and
    // they count toward the hardCount budget, so the paintable
    // statistics (ruling 23) do not move. The soft pass below then
    // draws interior-room cells first, so an interior room also
    // holds its share of soft blocks without changing the tuned
    // softCount total. interior == 0 skips the whole pass without
    // consuming any RNG, keeping generation bit-identical.
    int interiorRoomFlag[GEN_MAX_AREAS];
    for (int a = 0; a < GEN_MAX_AREAS; a++) interiorRoomFlag[a] = 0;
    if (gp->interior > 0) {
        // room rectangles from the area map (rooms are rectangles
        // by construction; the cell-count check keeps that honest)
        int rMinX[9], rMinY[9], rMaxX[9], rMaxY[9], rCnt[9];
        for (int a = 0; a < 9; a++) {
            rMinX[a] = rMinY[a] = 99; rMaxX[a] = rMaxY[a] = -1;
            rCnt[a] = 0;
        }
        for (int i = 0; i < GEN_CELLS; i++) {
            if (gArea[i] == 0xFF) continue;
            int a = gArea[i], x = i % GEN_COLS, y = i / GEN_COLS;
            if (x < rMinX[a]) rMinX[a] = x;
            if (x > rMaxX[a]) rMaxX[a] = x;
            if (y < rMinY[a]) rMinY[a] = y;
            if (y > rMaxY[a]) rMaxY[a] = y;
            rCnt[a]++;
        }
        int elig[9], nElig = 0;
        for (int a = 0; a < 9; a++) {
            if (rCnt[a] == 0) continue;
            if (a == arenaArea) continue;   // 3c: the mid-boss arena
                                            // never gets pillars
            int w = rMaxX[a] - rMinX[a] + 1;
            int h = rMaxY[a] - rMinY[a] + 1;
            if (w >= 4 && h >= 4 && rCnt[a] == w * h)
                elig[nElig++] = a;
        }
        shuffle(elig, nElig);
        int want = outRooms / 3;   // about a third of the rooms
        if (want < 1) want = 1;
        if (want > 3) want = 3;
        int doneRooms = 0;
        for (int e = 0; e < nElig && doneRooms < want; e++) {
            int a = elig[e];
            int placedHere = 0;
            for (int y = rMinY[a]; y <= rMaxY[a]; y++)
                for (int x = rMinX[a]; x <= rMaxX[a]; x++) {
                    int lx = x - rMinX[a], ly = y - rMinY[a];
                    if ((lx & 1) == 0 || (ly & 1) == 0) continue;
                    int i = cellIdx(x, y);
                    if (gKind[i] != 0 || gArea[i] != (u8)a ||
                        gResv[i] || gDoorZone[i]) continue;
                    if (cheb(x, y, outStairsX, outStairsY) <= 1)
                        continue;
                    int inner = 1;
                    for (int d = 0; d < 4; d++)
                        if (gArea[cellIdx(x + DX4[d], y + DY4[d])] !=
                            (u8)a) inner = 0;
                    if (!inner) continue;
                    gKind[i] = 2;
                    bfsKind(outSpawnX, outSpawnY);
                    int ok = 1;
                    for (int j = 0; j < GEN_CELLS; j++)
                        if (gKind[j] == 0 && gDist[j] < 0) {
                            ok = 0; break;
                        }
                    if (!ok) { gKind[i] = 0; continue; }
                    placedHere++;
                }
            if (placedHere > 0) {
                interiorRoomFlag[a] = 1;
                outInteriorRooms++;
                outInteriorPillars += placedHere;
                doneRooms++;
            }
        }
    }
    {
        int n = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if (gKind[i] == 0 && !gResv[i] && gArea[i] != 0xFF &&
                gArea[i] != (u8)arenaArea &&
                !gDoorZone[i]) gCand[n++] = i;
        shuffle(gCand, n);
        int placed = outInteriorPillars;   // pillars share the
                                           // hardCount budget
        for (int k = 0; k < n && placed < gp->hardCount; k++) {
            int i = gCand[k], x = i % GEN_COLS, y = i / GEN_COLS, ok = 1;
            if (cheb(x, y, outStairsX, outStairsY) <= 1) continue;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX4[d], ny = y + DY4[d];
                if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
                if (gKind[cellIdx(nx, ny)] == 2) ok = 0;
            }
            if (!ok) continue;
            gKind[i] = 2;
            bfsKind(outSpawnX, outSpawnY);   // kinds are 0/1/2 here
            for (int j = 0; j < GEN_CELLS; j++)
                if (gKind[j] == 0 && gDist[j] < 0) { ok = 0; break; }
            if (!ok) { gKind[i] = 0; continue; }
            placed++;
        }
        // a few blocks short is fine (V1's range absorbs it); a big
        // shortfall means the rooms were too cramped to host the set
        if (placed < gp->hardCount - 10) return 1;
    }
    {
        // Soft blocks get the same connectivity discipline as hard
        // blocks, in the strict form: a placement stands only if the
        // floor graph stays connected with soft blocks counted as
        // SOLID. The looser reading (soft = passable because it can
        // be bombed open) is unsound: soft blocks can seal a pocket
        // in combination with walls / hard blocks / each other so
        // that no outside cell is even adjacent to the sealing block
        // (observed on the AUTOTEST seed's floor 3: the stairs pocket
        // was walled off by two soft blocks whose only outside
        // neighbours were another block and a wall -- an impossible
        // floor for a human player too, which V2 could not see
        // because passableKind counts soft as passable).
        // P9: interior-room candidates are collected (and
        // shuffled) first, other rooms second, so interior rooms
        // reliably hold soft blocks too; the placed total still
        // stops at softCount. With no interior rooms the first
        // group is empty and the second group's shuffle consumes
        // the RNG stream exactly like the pre-P9 single shuffle.
        int n = 0;
        for (int pass = 0; pass < 2; pass++) {
            int start = n;
            for (int i = 0; i < GEN_CELLS; i++) {
                if (gKind[i] != 0 || gResv[i] || gArea[i] == 0xFF ||
                    gArea[i] == (u8)arenaArea)
                    continue;
                if (cheb(i % GEN_COLS, i / GEN_COLS,
                         outSpawnX, outSpawnY) <= 1) continue;
                int inInt = interiorRoomFlag[gArea[i]] ? 1 : 0;
                if (inInt != (pass == 0 ? 1 : 0)) continue;
                gCand[n++] = i;
            }
            for (int k = n - 1; k > start; k--) {
                int j = start + gd_rrange(k - start + 1);
                int t = gCand[k]; gCand[k] = gCand[j]; gCand[j] = t;
            }
        }
        int placed = 0;
        for (int k = 0; k < n && placed < gp->softCount; k++) {
            int i = gCand[k];
            gKind[i] = 3;
            if (!allFloorReached(outSpawnX, outSpawnY)) {
                gKind[i] = 0;
                continue;
            }
            placed++;
        }
        // like hard blocks: a few short is fine, a big shortfall
        // means the rooms were too cramped for the set
        if (placed < gp->softCount - 4) return 1;
    }
    gKind[stairsI] = 4;   // stairs cell becomes its own kind (paintable)

    // ---- 5. Trap injection (floor 3 theme): floor cells outside
    // the initial paint, away from the stairs and entities.
    if (gp->theme == GEN_THEME_TRAP) {
        int target = gp->trapCount >= 0 ? gp->trapCount
                                         : 8 + gd_rrange(4);   // 8..11
        // (2026-12-01: was 10..14 -- trap count eased after real-
        // hardware feedback that traps killed too often)
        outTrapTarget = target;
        int n = 0;
        for (int i = 0; i < GEN_CELLS; i++) {
            int x = i % GEN_COLS, y = i / GEN_COLS;
            if (gKind[i] != 0 || gResv[i]) continue;
            if (cheb(x, y, outSpawnX, outSpawnY) <= gp->paintR) continue;
            if (cheb(x, y, outStairsX, outStairsY) <= 1) continue;
            // no traps inside the mid-boss arena (2026-12-04): a
            // warp trap in there would break the lock-in
            if (arenaArea >= 0 && gArea[i] == (u8)arenaArea) continue;
            gCand[n++] = i;
        }
        shuffle(gCand, n);
        int placed = 0;
        int typeOff = gd_rrange(3);   // phase C2: trap types cycle
        for (int k = 0; k < n && placed < target; k++) {   // 1 blast /
            gTrap[gCand[k]] = 1 + ((placed + typeOff) % 3);   // 2 sleep
            placed++;                                          // 3 warp
        }
        if (placed < target) return 1;
    }

    // ---- 5b. Gimmick injection (M1-follow step 3): water river on
    // 4F, conveyor belts on 6F. Like the trap injection this runs
    // AFTER placement, so the mirrored geometry stage and the
    // placement RNG order stay untouched. Connectivity of the land
    // that remains is re-proven by V2 on the stage-6 distances
    // (passableKind now excludes water).
    if (gp->theme == GEN_THEME_WATER) {
        // Water areas ("ponds") grown inside rooms. A full-span
        // river cannot work on this geometry: the fixed-block
        // corridors are 1 cell wide and form a near-tree, so almost
        // every crossing cell is a severing cell (measured: a river
        // kept only 1..5 cells under a per-cell connectivity check).
        // Instead, 3-4 rooms get a pond blob grown cell by cell from
        // the room's centroid; every conversion must keep ALL land
        // reachable (per-cell check, the soft-block discipline), so
        // a pond can shrink a room but never seal it. Reserved
        // cells, the initial-paint area, the stairs' neighbourhood
        // and the ruling-24 widening targets are never converted.
        static u8 isWiden[GEN_CELLS];
        memset(isWiden, 0, sizeof(isWiden));
        for (int t = 0; t < widenTargetN; t++) isWiden[gWidenTargets[t]] = 1;
        // V7 also reads the targets' NEIGHBOURS (a target needs a
        // passable neighbour on both axes), so protect those too
        for (int t = 0; t < widenTargetN; t++) {
            int i = gWidenTargets[t];
            int x = i % GEN_COLS, y = i / GEN_COLS;
            for (int d = 0; d < 4; d++) {
                int nx = x + DX4[d], ny = y + DY4[d];
                if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS)
                    continue;
                isWiden[cellIdx(nx, ny)] = 1;
            }
        }
        // room list (area ids with enough floor), shuffled
        int areas[GEN_MAX_AREAS], na = 0;
        for (int a = 0; a < GEN_MAX_AREAS; a++) {
            int cnt = 0, sx = 0, sy = 0;
            for (int i = 0; i < GEN_CELLS; i++)
                if (gKind[i] == 0 && gArea[i] == (u8)a) {
                    cnt++; sx += i % GEN_COLS; sy += i / GEN_COLS;
                }
            if (cnt >= 12) areas[na++] = a;
            (void)sx; (void)sy;
        }
        for (int i = na - 1; i > 0; i--) {
            int j = gd_rrange(i + 1);
            int t = areas[i]; areas[i] = areas[j]; areas[j] = t;
        }
        int totalTarget = 20 + gd_rrange(9);  // 20..28 water cells
        int pondTotal = 0, ponds = 0;
        for (int r = 0; r < na && ponds < 6; r++) {
            if (pondTotal >= totalTarget) break;
            int a = areas[r];
            // seed: the room cell nearest the room centroid
            int cnt = 0, sx = 0, sy = 0;
            for (int i = 0; i < GEN_CELLS; i++)
                if (gKind[i] == 0 && gArea[i] == (u8)a) {
                    cnt++; sx += i % GEN_COLS; sy += i / GEN_COLS;
                }
            if (cnt == 0) continue;
            int cx0 = sx / cnt, cy0 = sy / cnt, seed = -1, best = 1 << 30;
            for (int i = 0; i < GEN_CELLS; i++)
                if (gKind[i] == 0 && gArea[i] == (u8)a) {
                    int d = cheb(i % GEN_COLS, i / GEN_COLS, cx0, cy0);
                    if (d < best) { best = d; seed = i; }
                }
            int target = 7 + gd_rrange(5);    // 7..11 cells per pond
            int grown = 0, guard = 0;
            int frontier[64], nf = 0;
            frontier[nf++] = seed;
            while (grown < target && nf > 0 && guard++ < 400) {
                int pick = gd_rrange(nf);
                int i = frontier[pick];
                frontier[pick] = frontier[--nf];
                int x = i % GEN_COLS, y = i / GEN_COLS;
                if (gKind[i] != 0 || gArea[i] != (u8)a || gResv[i] ||
                    isWiden[i]) continue;
                if (cheb(x, y, outSpawnX, outSpawnY) <= gp->paintR)
                    continue;                 // keep the first paint dry
                if (cheb(x, y, outStairsX, outStairsY) <= 1)
                    continue;                 // keep the stairs shore
                gKind[i] = 5;
                // strict check (the audit's gate): with soft blocks
                // AND water counted as solid, every floor / stairs
                // cell must stay reachable from the spawn
                {
                    for (int j = 0; j < GEN_CELLS; j++) gDist[j] = -1;
                    int qh = 0, qt = 0;
                    gQx[qt] = (u8)outSpawnX; gQy[qt] = (u8)outSpawnY; qt++;
                    gDist[cellIdx(outSpawnX, outSpawnY)] = 0;
                    while (qh < qt) {
                        int x = gQx[qh], y = gQy[qh]; qh++;
                        for (int d = 0; d < 4; d++) {
                            int nx = x + DX4[d], ny = y + DY4[d];
                            if (nx < 0 || ny < 0 || nx >= GEN_COLS ||
                                ny >= GEN_ROWS) continue;
                            int ni = cellIdx(nx, ny);
                            if (gDist[ni] >= 0 ||
                                (gKind[ni] != 0 && gKind[ni] != 4)) continue;
                            gDist[ni] = 1;
                            gQx[qt] = (u8)nx; gQy[qt] = (u8)ny; qt++;
                        }
                    }
                }
                int ok = 1;
                for (int j = 0; j < GEN_CELLS; j++)
                    if ((gKind[j] == 0 || gKind[j] == 4) &&
                        gDist[j] < 0) { ok = 0; break; }
                if (ok) {
                    // V2's softer criterion too: a soft block whose
                    // every land neighbour became water would be an
                    // unreachable paintable cell
                    bfsKind(outSpawnX, outSpawnY);
                    for (int j = 0; j < GEN_CELLS; j++)
                        if ((gKind[j] == 0 || gKind[j] == 3 ||
                             gKind[j] == 4) && gDist[j] < 0) { ok = 0; break; }
                }
                if (!ok) { gKind[i] = 0; continue; }
                grown++;
                for (int d = 0; d < 4; d++) {
                    int nx = x + DX4[d], ny = y + DY4[d];
                    if (nx < 0 || ny < 0 || nx >= GEN_COLS ||
                        ny >= GEN_ROWS) continue;
                    int ni = cellIdx(nx, ny);
                    if (gKind[ni] == 0 && gArea[ni] == (u8)a && nf < 64)
                        frontier[nf++] = ni;
                }
            }
            pondTotal += grown;
            if (grown > 0) ponds++;
        }
        outWater = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if (gKind[i] == 5) outWater++;
    }
    if (gp->theme == GEN_THEME_CONVEYOR) {
        // Up to five belt strips of 4..8 consecutive floor cells
        // along a row or column, each running one way (rooms are
        // only 4-6 cells wide, so strips are short; the V11 gate is
        // on the total). Belts stay plain paintable floor underneath
        // (kind 0); only the conv layer marks them. Reserved /
        // stairs cells are never used.
        int placedBelts = 0, guard = 0;
        while (placedBelts < 5 && guard++ < 60) {
            int horiz = gd_rrange(2);
            int line = 2 + gd_rrange(GEN_ROWS - 4);
            int start = 2 + gd_rrange(GEN_COLS - 10);
            int len = 4 + gd_rrange(5);
            int dir = horiz ? (gd_rrange(2) ? 0 : 1)
                            : (gd_rrange(2) ? 2 : 3);
            int ok = 1;
            for (int s = 0; s < len && ok; s++) {
                int x = horiz ? start + s : line;
                int y = horiz ? line : start + s;
                if (x < 1 || y < 1 || x >= GEN_COLS - 1 ||
                    y >= GEN_ROWS - 1) { ok = 0; break; }
                int i = cellIdx(x, y);
                if (gKind[i] != 0 || gResv[i] || gConv[i] != 0xFF) ok = 0;
            }
            if (!ok) continue;
            for (int s = 0; s < len; s++) {
                int x = horiz ? start + s : line;
                int y = horiz ? line : start + s;
                gConv[cellIdx(x, y)] = (u8)dir;
                outBelt++;
            }
            placedBelts++;
        }
        // P7 (E7, F5): the bomb-bumper installation -- exactly one
        // launcher and one bumper pad on a straight lane of plain
        // floor, rolled fresh for every floor (F5: placement is
        // random per generation). The launcher cell sits outside
        // the initial paint and away from the stairs; every lane
        // cell (and the pad) must be unreserved floor with no belt
        // (the device tile replaces the belt tile in the renderer,
        // so the two never share a cell). Installations stay plain
        // paintable floor underneath (kind 0), like the belts, so
        // connectivity is untouched. If no lane fits, gInst stays
        // empty and V12 fails the attempt; the retry loop rolls
        // another layout.
        {
            int n = 0;
            for (int i = 0; i < GEN_CELLS; i++) {
                int x = i % GEN_COLS, y = i / GEN_COLS;
                if (gKind[i] != 0 || gResv[i] || gConv[i] != 0xFF)
                    continue;
                if (cheb(x, y, outSpawnX, outSpawnY) <= gp->paintR)
                    continue;
                if (cheb(x, y, outStairsX, outStairsY) <= 1)
                    continue;
                gCand[n++] = i;
            }
            shuffle(gCand, n);
            int done = 0;
            for (int k = 0; k < n && !done; k++) {
                int li = gCand[k];
                int lx = li % GEN_COLS, ly = li / GEN_COLS;
                int dirs[4] = { 0, 1, 2, 3 };
                for (int a = 3; a > 0; a--) {
                    int j = gd_rrange(a + 1);
                    int t = dirs[a]; dirs[a] = dirs[j]; dirs[j] = t;
                }
                for (int dd = 0; dd < 4 && !done; dd++) {
                    int d = dirs[dd];
                    // the distance order is shuffled too, so the
                    // lane length spreads over 4..6 instead of
                    // always taking the first fit (4)
                    int dists[3] = { 4, 5, 6 };
                    for (int a = 2; a > 0; a--) {
                        int j = gd_rrange(a + 1);
                        int t = dists[a]; dists[a] = dists[j]; dists[j] = t;
                    }
                    for (int di = 0; di < 3 && !done; di++) {
                        int dist = dists[di];
                        int bx = lx + DX4[d] * dist;
                        int by = ly + DY4[d] * dist;
                        if (bx < 1 || by < 1 || bx >= GEN_COLS - 1 ||
                            by >= GEN_ROWS - 1) continue;
                        int ok = 1;
                        for (int s = 1; s <= dist && ok; s++) {
                            int i = cellIdx(lx + DX4[d] * s,
                                            ly + DY4[d] * s);
                            if (gKind[i] != 0 || gResv[i] ||
                                gConv[i] != 0xFF) ok = 0;
                        }
                        if (!ok) continue;
                        gInst[li] = 1;
                        gInst[cellIdx(bx, by)] = 2;
                        outInstDist = dist;
                        done = 1;
                    }
                }
            }
        }
    }

    // ---- 6. Distances on the final grid (for V2/V5/V6/V9)
    bfsKind(outSpawnX, outSpawnY);

    // ---- 7. V9 fix-up (floor 1): move enemy 0 onto the ring
    // 1..2 cells (Chebyshev) outside the initial paint, so Karen's
    // light bullet (range 3 from painted ground) can reach it early.
    // Enemy 0 is exempt from V6's distance>=6 on this floor only --
    // the ring sits 3..4 cells from the spawn by construction -- but
    // a BFS distance >= 4 safety floor still applies.
    // The intro front-load staging (2026-12-03 ruling) builds on
    // this ring at RUNTIME (frontier anchor + first-shot hold in
    // enemy.c / karen.c); generation itself is deliberately left
    // exactly as it was -- an earlier draft tightened the ring to
    // paintR+2 only, but the audit showed the stricter candidate
    // set starves the generator (F1 pass rate 31.5%), so the
    // timing half of the staging moved to Karen's target scan.
    if (gp->needV9) {
        int e0 = cellIdx(outEnemy[0][0], outEnemy[0][1]);
        int minCheb = 1 << 30;
        for (int y = 0; y < GEN_ROWS; y++)
            for (int x = 0; x < GEN_COLS; x++) {
                if (gKind[cellIdx(x, y)] != 0) continue;
                if (cheb(x, y, outSpawnX, outSpawnY) > gp->paintR) continue;
                int d = cheb(outEnemy[0][0], outEnemy[0][1], x, y);
                if (d < minCheb) minCheb = d;
            }
        int inPaint = cheb(outEnemy[0][0], outEnemy[0][1],
                           outSpawnX, outSpawnY) <= gp->paintR &&
                      gDist[e0] >= 0;
        if (inPaint || minCheb < 1 || minCheb > 2 || gDist[e0] < 4) {
            int n = 0;
            for (int i = 0; i < GEN_CELLS; i++) {
                int x = i % GEN_COLS, y = i / GEN_COLS;
                if (gKind[i] != 0 || gResv[i] || gDist[i] < 4) continue;
                int mc = 1 << 30;
                for (int py = 0; py < GEN_ROWS; py++)
                    for (int px = 0; px < GEN_COLS; px++) {
                        if (gKind[cellIdx(px, py)] != 0) continue;
                        if (cheb(px, py, outSpawnX, outSpawnY) > gp->paintR)
                            continue;
                        int d = cheb(x, y, px, py);
                        if (d < mc) mc = d;
                    }
                if (mc >= 1 && mc <= 2) gCand[n++] = i;
            }
            // (2026-12-02 corridor ruling: the relocation target is
            // room-only too -- the paint ring can reach into the
            // corridor at a room entrance, so filter the candidates;
            // an empty set fails the attempt via the V9 bit above)
            {
                int m = 0;
                for (int k = 0; k < n; k++)
                    if (gArea[gCand[k]] != 0xFF) gCand[m++] = gCand[k];
                n = m;
            }
            if (n == 0) return 1 << 9;
            int pick = gCand[gd_rrange(n)];
            gResv[e0] = 0;
            outEnemy[0][0] = pick % GEN_COLS;
            outEnemy[0][1] = pick / GEN_COLS;
            gResv[pick] = 1;
        }
    }

    // ---- 8. Validation suite V1..V9
    int fail = 0;
    int paintable = 0;
    for (int i = 0; i < GEN_CELLS; i++)
        if (gKind[i] == 0 || gKind[i] == 3 || gKind[i] == 4) paintable++;
    outPaintable = paintable;
    // V1 (ruling 23): paintable total inside the accepted range, so
    // the 50% opening keeps the old pace without an exact count
    if (paintable < GEN_PAINTABLE_MIN || paintable > GEN_PAINTABLE_MAX)
        fail |= 1 << 1;
    {
        int reach = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if ((gKind[i] == 0 || gKind[i] == 3 || gKind[i] == 4) &&
                gDist[i] >= 0) reach++;
        if (reach != paintable) fail |= 1 << 2;                    // V2
    }
    {   // V3: the stairs has a paintable neighbour.
        // V5: one of those neighbours is reachable from the spawn, so
        // Karen can stand next to the stairs on painted ground.
        int anyPaint = 0, reachable = 0;
        for (int d = 0; d < 4; d++) {
            int nx = outStairsX + DX4[d], ny = outStairsY + DY4[d];
            if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
            int ni = cellIdx(nx, ny);
            if (gKind[ni] == 0 || gKind[ni] == 3) {
                anyPaint = 1;
                if (gDist[ni] >= 0) reachable = 1;
            }
        }
        if (!anyPaint) fail |= 1 << 3;                             // V3
        if (!reachable) fail |= 1 << 5;                            // V5
    }
    {   // V4: initial paint actually paints >= 12 floor cells
        int cnt = 0;
        for (int y = 0; y < GEN_ROWS; y++)
            for (int x = 0; x < GEN_COLS; x++)
                if (cheb(x, y, outSpawnX, outSpawnY) <= gp->paintR &&
                    gKind[cellIdx(x, y)] == 0) cnt++;
        if (cnt < 12 || gKind[cellIdx(outSpawnX, outSpawnY)] != 0)
            fail |= 1 << 4;                                        // V4
    }
    {   // V6: enemy / respawn placement on the final grid
        int ok = 1;
        for (int e = 0; e < gp->enemyCount; e++) {
            int i = cellIdx(outEnemy[e][0], outEnemy[e][1]);
            int minD = (gp->needV9 && e == 0) ? 4 : 6;
            if (gKind[i] != 0 || gDist[i] < minD) ok = 0;
        }
        int areaSeen[GEN_MAX_AREAS];
        for (int a = 0; a < GEN_MAX_AREAS; a++) areaSeen[a] = 0;
        int distinct = 0;
        for (int s = 0; s < GEN_SPAWN_PTS; s++) {
            int i = cellIdx(outSpawnPts[s][0], outSpawnPts[s][1]);
            if (gKind[i] != 0) ok = 0;
            if (gArea[i] != 0xFF && !areaSeen[gArea[i]]) {
                areaSeen[gArea[i]] = 1; distinct++;
            }
        }
        if (distinct < 3) ok = 0;
        if (!ok) fail |= 1 << 6;                                   // V6
    }
    {   // V7 (ruling 24): every entrance-zone corridor cell (the
        // widening targets) has a passable neighbour on both axes on
        // the final grid. The overall narrow rate is only recorded.
        int corridor = 0, narrow = 0, bad = 0;
        for (int t = 0; t < widenTargetN; t++) {
            int i = gWidenTargets[t];
            int x = i % GEN_COLS, y = i / GEN_COLS;
            int hPass = (x > 0 && passableKind(gKind[i - 1])) ||
                        (x < GEN_COLS - 1 && passableKind(gKind[i + 1]));
            int vPass = (y > 0 && passableKind(gKind[i - GEN_COLS])) ||
                        (y < GEN_ROWS - 1 && passableKind(gKind[i + GEN_COLS]));
            if (!(hPass && vPass)) bad = 1;
        }
        for (int i = 0; i < GEN_CELLS; i++) {
            if (gArea[i] != 0xFF || !passableKind(gKind[i])) continue;
            corridor++;
            int x = i % GEN_COLS, y = i / GEN_COLS;
            int hPass = (x > 0 && passableKind(gKind[i - 1])) ||
                        (x < GEN_COLS - 1 && passableKind(gKind[i + 1]));
            int vPass = (y > 0 && passableKind(gKind[i - GEN_COLS])) ||
                        (y < GEN_ROWS - 1 && passableKind(gKind[i + GEN_COLS]));
            if (!(hPass && vPass)) narrow++;
        }
        outCorridor = corridor; outNarrow = narrow;
        outNarrowPct = corridor ? (narrow * 100) / corridor : 0;
        if (bad) fail |= 1 << 7;                                   // V7
    }
    if (gp->theme == GEN_THEME_TRAP) {                             // V8
        int cnt = 0, bad = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if (gTrap[i]) {
                cnt++;
                int x = i % GEN_COLS, y = i / GEN_COLS;
                if (gKind[i] != 0 || gResv[i] ||
                    cheb(x, y, outSpawnX, outSpawnY) <= gp->paintR ||
                    cheb(x, y, outStairsX, outStairsY) <= 1) bad = 1;
            }
        if (bad || cnt != outTrapTarget) fail |= 1 << 8;
    }
    if (gp->theme == GEN_THEME_WATER) {                            // V10
        // real water areas, but not a lake: the paintable total is
        // already range-checked by V1 on the post-water grid
        if (outWater < 12 || outWater > 56) fail |= 1 << 10;
    }
    if (gp->theme == GEN_THEME_CONVEYOR) {                         // V11
        int cnt = 0, bad = 0;
        for (int i = 0; i < GEN_CELLS; i++)
            if (gConv[i] != 0xFF) {
                cnt++;
                if (gKind[i] != 0 || gResv[i]) bad = 1;
            }
        if (bad || cnt < 12 || cnt > 40) fail |= 1 << 11;
        outBelt = cnt;
    }
    if (gp->theme == GEN_THEME_CONVEYOR) {                         // V12
        // P7: exactly one launcher + one bumper pad, axis-aligned,
        // 4..6 cells apart, every lane cell plain unreserved floor.
        int nL = 0, nB = 0, li = -1, bi = -1, bad = 0;
        for (int i = 0; i < GEN_CELLS; i++) {
            if (gInst[i] == 1) { nL++; li = i; }
            else if (gInst[i] == 2) { nB++; bi = i; }
            else if (gInst[i] != 0) bad = 1;
        }
        if (nL != 1 || nB != 1) bad = 1;
        if (!bad) {
            int lx = li % GEN_COLS, ly = li / GEN_COLS;
            int bx = bi % GEN_COLS, by = bi / GEN_COLS;
            int dx = bx - lx, dy = by - ly;
            int dist = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            if ((dx != 0 && dy != 0) || dist < 4 || dist > 6) bad = 1;
            if (gKind[li] != 0 || gResv[li] ||
                gKind[bi] != 0 || gResv[bi]) bad = 1;
            if (!bad) {
                int sx = dx > 0 ? 1 : dx < 0 ? -1 : 0;
                int sy = dy > 0 ? 1 : dy < 0 ? -1 : 0;
                for (int s = 1; s < dist; s++) {
                    int i = cellIdx(lx + sx * s, ly + sy * s);
                    if (gKind[i] != 0 || gResv[i]) bad = 1;
                }
            }
            outInstDist = bad ? 0 : dist;
        }
        if (bad) fail |= 1 << 12;
    }
    if (gp->needV9) {                                              // V9
        int e0x = outEnemy[0][0], e0y = outEnemy[0][1];
        int e0 = cellIdx(e0x, e0y);
        int minCheb = 1 << 30;
        for (int y = 0; y < GEN_ROWS; y++)
            for (int x = 0; x < GEN_COLS; x++) {
                if (gKind[cellIdx(x, y)] != 0) continue;
                if (cheb(x, y, outSpawnX, outSpawnY) > gp->paintR) continue;
                int d = cheb(e0x, e0y, x, y);
                if (d < minCheb) minCheb = d;
            }
        int path = 0;
        for (int d = 0; d < 4; d++) {
            int nx = e0x + DX4[d], ny = e0y + DY4[d];
            if (nx < 0 || ny < 0 || nx >= GEN_COLS || ny >= GEN_ROWS) continue;
            if (gDist[cellIdx(nx, ny)] == gDist[e0] - 1) path = 1;
        }
        if (minCheb < 1 || minCheb > 2 || gDist[e0] < 4 || !path)
            fail |= 1 << 9;
    }
    return fail;
}

// ------------------------------------------------------------------
void gen_params_for_floor(int floorIdx, int enemyCount, int paintR,
                          GenParams *gp) {
    memset(gp, 0, sizeof(*gp));
    gp->enemyCount = enemyCount;
    gp->paintR = paintR;
    // Fixed-block geometry, SPEC_V1 sec. 2-4 starting values
    // (ruling 23): rooms 4-6, relay rate 30%, at most 3 relays so
    // at least 6 of the 9 blocks always hold rooms.
    gp->roomMin = 4;
    gp->roomMax = 6;
    gp->relayPct = 30;
    gp->relayMax = 3;
    gp->hardCount = 24;
    gp->softCount = 28;   // 2026-12-04: 16 -> 28 (x1.75) by the
                          // owner's hands-on feedback ("too few
                          // soft blocks, so item chances rarely
                          // come up -- Bomberman's story mode had
                          // a fair number"). Earlier steps: 14
                          // (2026-12-01) -> 16 (2026-12-02).
                          // Paintable total is unaffected: V1
                          // counts kinds 0/3/4 alike, so the
                          // ruling-23 range still governs the
                          // pace; what grows is how much of that
                          // total sits behind a bomb, and with it
                          // the number of item rolls per floor
                          // (25% / cap 3, both unchanged).
    gp->trapCount = 0;
    gp->needV9 = 0;
    gp->interior = 1;   // P9 hybrid interior. Only floors 1-6 are
                        // ever generated (7F/8F are fixed arenas and
                        // never reach this function), so enabling it
                        // here applies exactly to 1F-6F, per the
                        // 2026-11-30 ruling.
    switch (floorIdx) {
        case 0: gp->theme = GEN_THEME_NORMAL; gp->needV9 = 1;
                gp->intro = 1; break;
        case 1:
            // 2F "open land": fewer, larger rooms (5-6 per side).
            // Bigger rooms inflate the paintable total, so the relay
            // rate rises to keep the room count down (the relay cap
            // of 3 still applies) and the hard-block count stays at
            // the standard value to land inside the ruling-23 range.
            gp->theme = GEN_THEME_OPEN;
            gp->roomMin = 5; gp->roomMax = 6;
            gp->relayPct = 40;
            gp->hardCount = 24; gp->softCount = 24;   // 2026-12-04:
                                    // 14 -> 24 (x1.7), the same
                                    // bump as the standard floors
                                    // (2026-12-02: 12 -> 14)
            break;
        case 2:
            gp->theme = GEN_THEME_TRAP;
            gp->trapCount = -1;   // random 10..14 per attempt
            gp->arena = 1;   // 3F: mid-boss arena (2026-12-04)
            break;
        case 3:
            gp->theme = GEN_THEME_WATER;   // 4F (step 3)
            gp->softCount = 20;   // 2026-12-04: the standard 28
            // starves the river injection (V10) -- at 28 the audit
            // found a seed failing all 32 attempts; at 20 the
            // worst seed needs 15. 20 is still +25% over the
            // pre-feedback 16, and 4F's identity is the river.
            break;
        case 4:
            gp->theme = GEN_THEME_PLAIN;   // 5F: darkness is
            gp->arena = 1;   // render-side; mid-boss arena on
            break;           // (2026-12-04)
        case 5: gp->theme = GEN_THEME_CONVEYOR; break;   // 6F (step 3)
        default: gp->theme = GEN_THEME_PLAIN; break;
    }
}

u32 gen_floor_seed(u32 runSeed, int floorIdx) {
    // Reference derivation shared with the paired-seed audit tool
    // (autogen_audit/host_gen/gen_audit_host.c + paired_seed_audit.py,
    // which mirror each other exactly). Floor numbers in the tool
    // are 1-based and its formula multiplies by (floor + 1), hence
    // (floorIdx + 2) for this 0-based index. If this ever changes,
    // the tool's two copies must change with it.
    u32 x = runSeed + 0x9E3779B9u * (u32)(floorIdx + 2);
    x ^= x >> 16;
    x = x * 1664525u + 1013904223u;
    x ^= x >> 13;
    return x ? x : 0xB0B3E5u;
}

int gen_floor_generate(const GenParams *gp, u32 floorSeed,
                       u8 *kind, int *spawnX, int *spawnY,
                       int *stairsX, int *stairsY,
                       int *enemy, int *spawnPts, u8 *trap,
                       u8 *conv, u8 *inst, GenStats *stats) {
    GenStats local;
    GenStats *st = stats ? stats : &local;
    memset(st, 0, sizeof(*st));
    st->attempts = GEN_MAX_ATTEMPTS;
    for (int a = 0; a < GEN_MAX_ATTEMPTS; a++) {
        u32 sub = floorSeed + (u32)a * 0x27D4EB2Du;
        int fail = attempt(gp, sub ? sub : 1);
        if (a == 0) st->bspHash = outBspHash;   // audit record stage
        st->lastFailMask = fail;
        if (fail == 0) {
            st->attempts = a + 1;
            st->narrowPct = outNarrowPct;
            st->corridorCells = outCorridor;
            st->narrowCells = outNarrow;
            st->paintable = outPaintable;
            st->rawFloor = outRawFloor;
            st->rooms = outRooms;
            st->relays = outRelays;
            st->widened = outWidened;
            st->interiorRooms = outInteriorRooms;
            st->interiorPillars = outInteriorPillars;
            st->waterCells = outWater;
            st->beltCells = outBelt;
            memcpy(kind, gKind, GEN_CELLS);
            memcpy(trap, gTrap, GEN_CELLS);
            if (conv) memcpy(conv, gConv, GEN_CELLS);
            if (inst) memcpy(inst, gInst, GEN_CELLS);
            *spawnX = outSpawnX; *spawnY = outSpawnY;
            *stairsX = outStairsX; *stairsY = outStairsY;
            memcpy(enemy, outEnemy, sizeof(outEnemy));
            memcpy(spawnPts, outSpawnPts, sizeof(outSpawnPts));
            return 1;
        }
        if (fail & 1) st->failCount[0]++;
        for (int v = 1; v <= 12; v++)
            if (fail & (1 << v)) st->failCount[v]++;
    }
    return 0;
}

// Copy the room-id map of the most recent gen_floor_generate call
// (the accepted attempt's gArea: block index for room cells, 0xFF
// for corridors / relays / walls). main.c uses it for the faint
// trap display (2026-12-01): a trap in the player's current room
// shows faintly even before its cell is painted. Call immediately
// after a successful generate; the buffer is attempt scratch and
// the next generate overwrites it.
void gen_floor_copy_areas(u8 *out) {
    memcpy(out, gArea, GEN_CELLS);
}
