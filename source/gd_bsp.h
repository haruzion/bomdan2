// gd_bsp -- BSP room-and-corridor floor generation + BFS utilities,
// generalised from Bomdan's generator.
//
// VENDORED COPY for Bomdan 2 (phase C-A, AUTOGEN_DESIGN.md): identical
// to gba-dev-kit/lib/gd_bsp except for one extension -- corridors can
// be carved wider than 1 cell (GdBsp.corridor_w). Bomdan 2's design
// rule is "corridors are 2 cells wide in principle" because Karen can
// only walk on painted cells and needs room to pass / flee. The kit
// original stays untouched for other projects.
//
// The generation shape (Bomdan's, proven over ~100 shipped builds):
//  1. Start with one area = the whole map (inset by the outer wall).
//  2. Repeated split passes alternate axes. A pass splits areas
//     that are long enough (len >= 13 in cell units for Bomdan's
//     23x17 map: two minimum rooms of 6 plus a gap row/column),
//     skips 40% of candidates at random so room sizes vary, and
//     caps the area count. The split line leaves a 1-cell gap,
//     which becomes corridor space.
//  3. Each area gets a room carved inside it with random margins;
//     the room's cells are stamped with the area index (areaId),
//     which gameplay later uses for room-scoped logic (Bomdan:
//     monster-house triggers fire on areaId, never on corridors).
//  4. Consecutive room centres are joined with L-shaped corridors.
//  5. VALIDATE, don't trust: flood-fill from the first room and
//     require every room to be reachable; on failure regenerate
//     (Bomdan wraps generation in an attempt loop with a fallback
//     layout behind it). Generation bugs become invisible retries,
//     never unwinnable floors.
//
// The audits that keep this honest are in docs/AUDIT_CHECKLISTS.md
// (paired-seed generation audits: feed identical seed streams to
// the old and new build and diff the statistics).
#ifndef GD_BSP_H
#define GD_BSP_H

#include <gba_types.h>

typedef struct { s16 x, y, w, h; } GdRect;

#define GD_BSP_MAX_AREAS 16

typedef struct {
    int w, h;              // map size in cells
    u8 *cells;             // w*h: cell_wall / cell_floor (caller's)
    u8 *area;              // w*h: area index per cell, 0xFF = none
    u8 cell_wall, cell_floor;
    GdRect rooms[GD_BSP_MAX_AREAS];
    int room_count;
    // tuning (set before generating; gd_bsp_defaults fills Bomdan's)
    int min_split_len;     // minimum area extent that may split (13)
    int skip_pct;          // % of split candidates skipped (40)
    int max_areas;         // cap on areas (9)
    int room_margin_max;   // max random inset per side (2)
    int corridor_w;        // Bomdan 2 extension: corridor width in
                           // cells (1 = kit behaviour, 2-3 = wide)
} GdBsp;

void gd_bsp_defaults(GdBsp *b);

// One generation attempt. Returns 1 when the layout validated
// (all rooms connected). Uses gd_rng -- seed it first.
int gd_bsp_generate(GdBsp *b);

// Generate with retries (fresh randomness per attempt). Returns 1
// on the first valid layout; on total failure the last attempt's
// layout remains in the buffers (check your fallback).
int gd_bsp_generate_retry(GdBsp *b, int tries);

// BFS distance between two cells over non-wall cells, or -1.
// (Bomdan uses this everywhere: spawn safety distances, farthest-
// room selection for rewards, stairs placement checks.)
int gd_bsp_bfs(const GdBsp *b, int sx, int sy, int tx, int ty);

// Fill a caller-provided s16 distance map (w*h, -1 = unreachable)
// by BFS from (sx, sy).
void gd_bsp_bfs_fill(const GdBsp *b, int sx, int sy, s16 *dist);

#endif // GD_BSP_H
