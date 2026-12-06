// gd_rng -- see gd_rng.h for the design notes.
#include "gd_rng.h"

// EWRAM placement: see the header. A floor generator's recursion /
// large stack frames must never be able to reach this.
static u32 rngState __attribute__((section(".ewram_data"))) = 0xB0B3E5;

void gd_rng_seed(u32 seed) {
    rngState = seed ? seed : 0xB0B3E5;
}

u32 gd_rnd(void) {
    rngState = rngState * 1664525u + 1013904223u;
    return (rngState >> 16) & 0x7FFF;
}

int gd_rrange(int n) {
    return n <= 0 ? 0 : (int)(gd_rnd() % (u32)n);
}

int gd_rrange_incl(int lo, int hi) {
    return hi <= lo ? lo : lo + gd_rrange(hi - lo + 1);
}

int gd_chance(int pct) {
    if (pct <= 0) return 0;
    if (pct >= 100) return 1;
    return gd_rrange(100) < pct;
}
