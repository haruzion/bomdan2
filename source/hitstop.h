// hitstop.h -- brief world freeze on kills / block breaks
// (2026-12-03 ruling, design review point 3: the game had no
// "stop" in its feel; enemy kills and soft-block breaks flowed
// past on SFX and sparkles alone).
//
// The freeze lives on the DISPLAY-frame axis only: while a
// freeze is pending, the main loop burns whole frames before
// input sampling, so no game clock (playFrames, frameCount,
// the AUTOTEST script clock) ever advances and every gameplay
// value -- key logs included -- is bit-identical to the
// no-freeze game. The player simply sees the world hold still
// for a few frames at the moment of impact.
//
// Tuning lives in the two constants below (one place); the
// final values are set by the user's real-hardware comparison.
// hitstopSetEnabled(0) disables the feature entirely and the
// game behaves exactly as before this module existed.
#ifndef BOMDAN2_HITSTOP_H
#define BOMDAN2_HITSTOP_H

#define HITSTOP_KILL_F  5   // enemy kill (hurtEnemy funnel);
                            // 3 -> 5 by the 2026-12-04 ruling
                            // (hands-on feedback: "no contrast")
#define HITSTOP_BLOCK_F 2   // soft-block break (blast or punch)
// Simultaneous-kill bonus (2026-12-04): each additional enemy
// that dies inside the same freeze chain adds +1 f, capped at
// +HITSTOP_KILL_CHAIN_MAX, so a multi-kill lands harder than a
// single kill without ever summing without bound.
#define HITSTOP_KILL_CHAIN_MAX 2

// Ask for a freeze of `frames` display frames. Concurrent
// requests do not accumulate: the longest one wins (a blast
// that breaks 3 blocks and kills 2 enemies is one impact).
void hitstopRequest(int frames);
// Ask for the kill freeze (enemyApplyDamage's death funnel).
// Kills that land while a previous kill freeze is still pending
// -- i.e. kills from the same update, since updates never run
// during a freeze -- extend it by the chain bonus above.
void hitstopRequestKill(void);
// Frames of freeze still pending (main loop).
int hitstopPending(void);
// Burn one frozen display frame (main loop, once per frame
// while hitstopPending() > 0).
void hitstopConsume(void);
// Drop any pending freeze (floor load / run reset, so a freeze
// earned on one floor never leaks into the next).
void hitstopClear(void);
// DI switch: 0 = feature off, requests become no-ops and any
// pending freeze is dropped.
void hitstopSetEnabled(int on);

#endif  // BOMDAN2_HITSTOP_H
