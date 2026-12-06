// gd_bsp -- see gd_bsp.h. The split pass mirrors Bomdan's bspPass
// (inclusive-extent math, 1-cell gap at the split line).
#include "gd_bsp.h"
#include "gd_rng.h"

void gd_bsp_defaults(GdBsp *b) {
    b->min_split_len = 13;
    b->skip_pct = 40;
    b->max_areas = 9;
    b->room_margin_max = 2;
    b->corridor_w = 1;
}

// One split pass over the area list along `axis` (0 = vertical cut,
// 1 = horizontal cut). Returns 1 if anything split.
static int bspPass(GdRect *areas, int *count, const GdBsp *b, int axis) {
    int n = *count, added = 0, did = 0;
    GdRect add[GD_BSP_MAX_AREAS];
    for (int i = 0; i < n; i++) {
        GdRect a = areas[i];
        int len = axis == 0 ? a.w - 1 : a.h - 1;   // inclusive extent
        if (len < b->min_split_len) continue;
        if (n > 1 && gd_rrange(100) < b->skip_pct) continue;
        if (n + added >= b->max_areas) break;
        int margin = len - (b->min_split_len - 1);
        int base = axis == 0 ? a.x : a.y;
        int half = (b->min_split_len - 1) / 2;    // min room extent 6
        int div = base + half + (1 + gd_rrange(margin)) - 1;
        if (axis == 0) {
            add[added++] = (GdRect){ (s16)(div + 1), a.y,
                                     (s16)((a.x + a.w - 1) - div), a.h };
            areas[i].w = (s16)(div - a.x);
        } else {
            add[added++] = (GdRect){ a.x, (s16)(div + 1),
                                     a.w, (s16)((a.y + a.h - 1) - div) };
            areas[i].h = (s16)(div - a.y);
        }
        did = 1;
    }
    for (int i = 0; i < added && *count < GD_BSP_MAX_AREAS; i++)
        areas[(*count)++] = add[i];
    return did;
}

static void carveH1(GdBsp *b, int x0, int x1, int y) {
    if (y < 0 || y >= b->h) return;
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    for (int x = x0; x <= x1; x++)
        if (x >= 0 && x < b->w) b->cells[y * b->w + x] = b->cell_floor;
}
static void carveV1(GdBsp *b, int y0, int y1, int x) {
    if (x < 0 || x >= b->w) return;
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; y++)
        if (y >= 0 && y < b->h) b->cells[y * b->w + x] = b->cell_floor;
}

// Bomdan 2 extension: carve a corridor corridor_w cells wide. The
// extra lanes are clipped to the map interior (rows/cols 1..n-2) so
// the outer wall ring is never breached. Width offsets: w=1 -> {0},
// w=2 -> {0,+1}, w=3 -> {-1,0,+1}.
static void carveH(GdBsp *b, int x0, int x1, int y) {
    int w = b->corridor_w < 1 ? 1 : b->corridor_w;
    int lo = -((w - 1) / 2), hi = w / 2;
    for (int o = lo; o <= hi; o++) {
        int yy = y + o;
        if (yy < 1 || yy > b->h - 2) continue;
        carveH1(b, x0, x1, yy);
    }
}
static void carveV(GdBsp *b, int y0, int y1, int x) {
    int w = b->corridor_w < 1 ? 1 : b->corridor_w;
    int lo = -((w - 1) / 2), hi = w / 2;
    for (int o = lo; o <= hi; o++) {
        int xx = x + o;
        if (xx < 1 || xx > b->w - 2) continue;
        carveV1(b, y0, y1, xx);
    }
}

int gd_bsp_generate(GdBsp *b) {
    int W = b->w, H = b->h;
    for (int i = 0; i < W * H; i++) {
        b->cells[i] = b->cell_wall;
        b->area[i] = 0xFF;
    }
    // areas: start from the map inset by 1 (the outer wall ring)
    GdRect areas[GD_BSP_MAX_AREAS];
    int count = 1;
    areas[0] = (GdRect){ 1, 1, (s16)(W - 2), (s16)(H - 2) };
    // alternate split passes until nothing splits
    for (int pass = 0; pass < 8; pass++) {
        int did = bspPass(areas, &count, b, pass & 1);
        if (!did && pass >= 1) {
            // try the other axis once more before giving up
            if (!bspPass(areas, &count, b, (pass + 1) & 1)) break;
        }
    }
    // carve a room inside each area
    b->room_count = count;
    for (int i = 0; i < count; i++) {
        GdRect a = areas[i];
        int mx = b->room_margin_max;
        int ix = gd_rrange(mx + 1), iy = gd_rrange(mx + 1);
        int iw = gd_rrange(mx + 1), ih = gd_rrange(mx + 1);
        GdRect r = { (s16)(a.x + ix), (s16)(a.y + iy),
                     (s16)(a.w - ix - iw), (s16)(a.h - iy - ih) };
        if (r.w < 3) r.w = 3;
        if (r.h < 3) r.h = 3;
        if (r.x + r.w > a.x + a.w) r.w = a.x + a.w - r.x;
        if (r.y + r.h > a.y + a.h) r.h = a.y + a.h - r.y;
        b->rooms[i] = r;
        for (int y = r.y; y < r.y + r.h; y++)
            for (int x = r.x; x < r.x + r.w; x++) {
                b->cells[y * W + x] = b->cell_floor;
                b->area[y * W + x] = (u8)i;
            }
    }
    // connect consecutive room centres with L corridors
    for (int i = 1; i < count; i++) {
        int x0 = b->rooms[i - 1].x + b->rooms[i - 1].w / 2;
        int y0 = b->rooms[i - 1].y + b->rooms[i - 1].h / 2;
        int x1 = b->rooms[i].x + b->rooms[i].w / 2;
        int y1 = b->rooms[i].y + b->rooms[i].h / 2;
        if (gd_rrange(2)) { carveH(b, x0, x1, y0); carveV(b, y0, y1, x1); }
        else              { carveV(b, y0, y1, x0); carveH(b, x0, x1, y1); }
    }
    // validate: flood fill from room 0's centre must reach every room
    {
        // Big scratch lives in EWRAM (.sbss), not IWRAM: IWRAM is
        // only 32 KB total and Bomdan blew it once (r34). Any
        // buffer of a few KB or more goes to EWRAM from day one.
        static u8 seen[64 * 64] __attribute__((section(".sbss")));
        static u8 qx[64 * 64] __attribute__((section(".sbss")));
        static u8 qy[64 * 64] __attribute__((section(".sbss")));
        if (W * H > 64 * 64) return 0; // validation buffer bound
        for (int i = 0; i < W * H; i++) seen[i] = 0;
        int qh = 0, qt = 0;
        int sx = b->rooms[0].x + b->rooms[0].w / 2;
        int sy = b->rooms[0].y + b->rooms[0].h / 2;
        qx[qt] = (u8)sx; qy[qt] = (u8)sy; qt++;
        seen[sy * W + sx] = 1;
        const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
        while (qh < qt) {
            int x = qx[qh], y = qy[qh]; qh++;
            for (int d = 0; d < 4; d++) {
                int nx = x + dx[d], ny = y + dy[d];
                if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                if (seen[ny * W + nx] ||
                    b->cells[ny * W + nx] == b->cell_wall) continue;
                seen[ny * W + nx] = 1;
                qx[qt] = (u8)nx; qy[qt] = (u8)ny; qt++;
            }
        }
        for (int i = 0; i < count; i++) {
            int cx = b->rooms[i].x + b->rooms[i].w / 2;
            int cy = b->rooms[i].y + b->rooms[i].h / 2;
            if (!seen[cy * W + cx]) return 0;
        }
    }
    return 1;
}

int gd_bsp_generate_retry(GdBsp *b, int tries) {
    for (int i = 0; i < tries; i++)
        if (gd_bsp_generate(b)) return 1;
    return 0;
}

void gd_bsp_bfs_fill(const GdBsp *b, int sx, int sy, s16 *dist) {
    int W = b->w, H = b->h;
    for (int i = 0; i < W * H; i++) dist[i] = -1;
    if (sx < 0 || sy < 0 || sx >= W || sy >= H) return;
    static u8 qx[64 * 64] __attribute__((section(".sbss")));
    static u8 qy[64 * 64] __attribute__((section(".sbss")));
    if (W * H > 64 * 64) return;
    int qh = 0, qt = 0;
    qx[qt] = (u8)sx; qy[qt] = (u8)sy; qt++;
    dist[sy * W + sx] = 0;
    const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
    while (qh < qt) {
        int x = qx[qh], y = qy[qh]; qh++;
        for (int d = 0; d < 4; d++) {
            int nx = x + dx[d], ny = y + dy[d];
            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
            if (dist[ny * W + nx] >= 0 ||
                b->cells[ny * W + nx] == b->cell_wall) continue;
            dist[ny * W + nx] = dist[y * W + x] + 1;
            qx[qt] = (u8)nx; qy[qt] = (u8)ny; qt++;
        }
    }
}

int gd_bsp_bfs(const GdBsp *b, int sx, int sy, int tx, int ty) {
    static s16 dist[64 * 64] __attribute__((section(".sbss")));
    if (b->w * b->h > 64 * 64) return -1;
    gd_bsp_bfs_fill(b, sx, sy, dist);
    if (tx < 0 || ty < 0 || tx >= b->w || ty >= b->h) return -1;
    return dist[ty * b->w + tx];
}
