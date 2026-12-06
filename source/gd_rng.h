// gd_rng -- tiny deterministic RNG (LCG), extracted from Bomdan.
//
// Algorithm: rngState = rngState * 1664525 + 1013904223 (the classic
// Numerical Recipes LCG), output = (state >> 16) & 0x7FFF (15 bits).
// Chosen because it is fast, has no table, and -- most importantly for
// a dungeon generator -- is perfectly reproducible from a seed, which
// is what makes paired-seed generation audits possible (the same seed
// stream is fed to the old and new build and the outputs are diffed).
//
// LESSON BAKED IN (Bomdan r34): keep the state somewhere a deep call
// stack cannot stomp. Bomdan originally kept rngState in IWRAM .data;
// a deep floor-generation stack reached it mid-generation and the
// floor collapsed to a 1-room layout. The state now lives in EWRAM.
// Do the same in your project: gd_rng_state is exported so you can
// place it, or just leave the default (it sits in .ewram_data when
// GD_RNG_EWRAM is defined before including this header's .c file --
// the shipped gd_rng.c already puts it in EWRAM).
#ifndef GD_RNG_H
#define GD_RNG_H

#include <gba_types.h>

// Seed the generator. Any nonzero seed works; Bomdan's shipping seed
// was 0xB0B3E5. Note: fast successive boots can correlate early draws
// if you seed from a frame counter alone -- mix in player input
// timing if your game starts runs immediately after power-on.
void gd_rng_seed(u32 seed);

// Next 15-bit value (0..32767).
u32 gd_rnd(void);

// Uniform value in [0, n). Returns 0 for n <= 0.
int gd_rrange(int n);

// Uniform value in [lo, hi] inclusive. Returns lo for hi <= lo.
int gd_rrange_incl(int lo, int hi);

// Roll percent: returns 1 with probability pct% (pct in 0..100).
int gd_chance(int pct);

#endif // GD_RNG_H
