// item.c -- run blessings (card choices) and field items.
#include "common.h"
#include "item.h"
#include "game.h"
#include "route.h"   // P4: the post-branch blessing can be strong-only

// ---------------------------------------------------------------- blessings
// Stage 2 (ruling 6): on every floor clear the player picks 1 of 3 cards.
// Every card is "territory-style + tradeoff": a play-style effect paired
// with a cost, never a plain numeric buff. The accumulated modifiers live
// for the rest of the RUN only and are zeroed by resetGame() (so a retry
// from the title starts clean). All card text is provisional (see
// MAIN_NOTES.md stage-2 section).

BlessMods bless;

// card id -> modifier deltas, in BlessMods field order
static const BlessMods CARD_DEFS[NUM_CARDS] = {
  // range bombs fuse respawn paint open rendez karenCd karenDown invuln speed
  {  1, 0,   0, -120, 0, 0, 0,  0,   0,  0, 0 },  // 0 wide blast / faster spawns
  {  0, 1,  45,    0, 0, 0, 0,  0,   0,  0, 0 },  // 1 triple bombs / slow fuse
  {  0, 0,   0,    0, 1, 5, 0,  0,   0,  0, 0 },  // 2 wide first paint / 55%
  {  0, 0,   0,    0, 0, 0, 1, 20,   0,  0, 0 },  // 3 wide rendezvous / slow bullet
  {  0, 0,   0,    0, -1, 0, 0, 0,   0, 45, 0 },  // 4 long invuln / narrow paint
  {  0, 0,   0,    0, 0, 0, 0,  0, 180,  0, 2 },  // 5 fast feet / long Karen down
  // (card 5 speed: 2 in the 0.5px unit system = the +1.0 px/frame
  //  it gave before the 2026-12-02 speed-unit ruling)
};

int blessOffer[3];       // card ids currently offered
int blessCursor = 0;     // selection cursor on the blessing screen
int pendingKeepHp = 0;   // player HP banked while choosing a card

// Card ids taken so far this run, in the order they were picked
// (at most one per floor). Recorded for the pause screen's
// status list (2026-12-04 ruling); reset with the other run
// state in blessReset().
int blessTaken[NUM_FLOORS];
int blessTakenN = 0;

// ---------------------------------------------------------------- items
// Ruling 30 (modest item drops), implemented early with the ruling-43
// material (SET 02 item art). Drop rule: a soft block destroyed by a
// blast rolls on a DEDICATED rng stream (so item luck can never shift
// gameplay randomness): 25% chance, at most ITEM_FLOOR_CAP items per
// floor, kind uniform over the ITEM_KINDS kinds. (Drop chance was 15% at
// first implementation; raised to 25% by the 2026-12-01 balance
// ruling to give the player more recovery chances.) Effects accumulate for the
// rest of the RUN, exactly like blessings, and reset with them.
// Per-kind accumulation caps keep a lucky run from running away:
// bombs +1 (the MAX_BOMBS array caps the total anyway), range +2,
// speed 2 (each +0.5 px/frame since the 2026-12-02 ruling), Karen
// prism 2 (cooldown -10 each, bullet range +1 at 1+).

ItemMods itemMods;

FieldItem fieldItems[MAX_ITEMS];
int floorItemDrops = 0;
u32 itemRng = 1;

void itemReset(void) { memset(&itemMods, 0, sizeof(itemMods)); }

void applyItem(int kind) {
  switch (kind) {
    case 0: if (itemMods.bombs < 1) itemMods.bombs++; break;
    case 1: if (itemMods.range < 2) itemMods.range++; break;
    case 2: if (itemMods.speed < 2) itemMods.speed++; break;
    case 3: if (pl.hp < PLAYER_HP) pl.hp++; break;
    case 4: if (itemMods.karenPrism < 2) itemMods.karenPrism++; break;
    // kind 5 was the barrier shield, retired by the 2026-12-03
    // ruling: it is no longer dropped (bomb.c skips it) and has
    // no effect here. The numbering gap is kept on purpose so the
    // surviving kinds keep their ids (and sprite slots).
    case 6: itemMods.kick = 1; break;   // P2: kick glove (ruling 29)
    case 7: itemMods.punch = 1; break;  // punch glove (2026-12-02 ruling)
  }
  gd_sfx_seq(SFX_BLESS, 4, 7);   // phase D: N20 blessing-grant SE
  dbgLog(95, kind, itemMods.bombs * 100 + itemMods.range * 10 + itemMods.speed);
}

void blessReset(void) {
  memset(&bless, 0, sizeof(bless));
  blessTakenN = 0;
}

// P4 / F2: the "strong" blessing pool. When the player picks the
// danger route, the blessing drawn right after the choice comes
// from this pool only (still 1 card of 3 offered). Which cards
// count as strong is a PROVISIONAL balance call (F7 class): the
// three proactive territory cards -- blast range (0), bomb count
// (1) and first-paint / opening rate (2). Flagged for the user to
// re-tier at the M3 balance pass.
static const int STRONG_CARDS[3] = { 0, 1, 2 };

void blessBegin(void) {
  // P4: a pending danger choice makes this one draw strong-only;
  // consume the flag so exactly one draw is affected.
  int strong = routeBlessStrongOnly();
  if (strong) routeConsumeBlessStrong();
  // draw 3 distinct cards out of NUM_CARDS (or the strong pool)
#ifdef AUTOTEST_BLESS
  blessOffer[0] = 0; blessOffer[1] = 1; blessOffer[2] = 2;  // deterministic
#else
  int n = 0;
  while (n < 3) {
    int c = strong ? STRONG_CARDS[gd_rrange(3)] : gd_rrange(NUM_CARDS);
    int dup = 0;
    for (int i = 0; i < n; i++) if (blessOffer[i] == c) dup = 1;
    if (!dup) blessOffer[n++] = c;
  }
#endif
  blessCursor = 0;
}

void blessApply(int offerIdx) {
  const BlessMods *d = &CARD_DEFS[blessOffer[offerIdx]];
  bless.range += d->range; bless.bombs += d->bombs; bless.fuse += d->fuse;
  bless.respawn += d->respawn; bless.paint += d->paint; bless.open += d->open;
  bless.rendez += d->rendez; bless.karenCd += d->karenCd;
  bless.karenDown += d->karenDown; bless.invuln += d->invuln;
  bless.speed += d->speed;
  if (blessTakenN < NUM_FLOORS) blessTaken[blessTakenN++] = blessOffer[offerIdx];
  dbgLog(46, blessOffer[offerIdx], offerIdx);
}
