// rank.c -- run rank (phase E P4, ruling 33 line): at run end the
// run is graded S..D from the composite of clear time + territory
// painted + damage taken, and the ending shows one record line
// (rank + time + paint rate). The computation is a pure function of
// its inputs so it can be host-tested on its own; main.c snapshots
// the result at the run-end transition and the end screens read it.
#ifndef BOMDAN2_RANK_H
#define BOMDAN2_RANK_H

extern int runRank;    // 0=S 1=A 2=B 3=C 4=D, -1 = no run graded yet
extern int rankScore;  // 0..100 composite (diagnostics / tuning)

// Grade the finished run. totalPaintCells is the run-wide painted
// total (medalCumPaint after medalRunEnd has banked the last
// floor), runFrames the banked play time, runDamageTaken the number
// of HP the player actually lost. Thresholds and weights are
// PROVISIONAL (F7 class balance values).
void rankFinalize(int cleared, int totalPaintCells);
void rankReset(void);

#endif  // BOMDAN2_RANK_H
