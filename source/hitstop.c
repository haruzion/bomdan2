// hitstop.c -- see hitstop.h. State is three plain .bss ints
// (no buffers, so the IWRAM stack-margin rule is untouched).
#include "common.h"
#include "hitstop.h"

static int hsT = 0;        // frozen display frames remaining
static int hsEnabled = 1;  // DI switch (hitstopSetEnabled)
static int hsChain = 0;    // kills in the current freeze chain
                           // (reset when the freeze fully drains)

void hitstopRequest(int frames) {
  if (!hsEnabled) return;
  if (frames > hsT) hsT = frames;   // longest wins, never sums
}

void hitstopRequestKill(void) {
  if (!hsEnabled) return;
  int bonus = hsChain < HITSTOP_KILL_CHAIN_MAX ? hsChain
                                               : HITSTOP_KILL_CHAIN_MAX;
  hsChain++;
  int f = HITSTOP_KILL_F + bonus;
  if (f > hsT) hsT = f;
}

int hitstopPending(void) { return hsT; }

void hitstopConsume(void) {
  if (hsT > 0) hsT--;
  if (hsT == 0) hsChain = 0;   // freeze drained: the next kill
                               // starts a fresh chain
}

void hitstopClear(void) { hsT = 0; hsChain = 0; }

void hitstopSetEnabled(int on) {
  hsEnabled = on ? 1 : 0;
  if (!hsEnabled) { hsT = 0; hsChain = 0; }
}
