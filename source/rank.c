// rank.c -- run rank computation (phase E P4). See rank.h.
#include "common.h"
#include "rank.h"
#include "game.h"   // dbgLog

int runRank = -1;
int rankScore = 0;

void rankReset(void) {
  runRank = -1;
  rankScore = 0;
}

void rankFinalize(int cleared, int totalPaintCells) {
  // Territory: up to 30 pts (1 pt per 60 cells; a full run paints
  // on the order of 1800 cells).
  int paintPts = totalPaintCells / 60;
  if (paintPts > 30) paintPts = 30;
  // Time: up to 30 pts, clear runs only. Par is 20 min for full
  // marks, -1 pt per extra minute (the design target is a
  // 25-35 min run, so S demands a genuinely fast clear).
  int timePts = 0;
  if (cleared) {
    int overMin = (runFrames / 3600) - 20;   // 3600 f = 1 min
    timePts = 30 - overMin;
    if (timePts < 0) timePts = 0;
    if (timePts > 30) timePts = 30;
  }
  // Damage: 40 pts, -4 per HP lost.
  int dmgPts = 40 - 4 * runDamageTaken;
  if (dmgPts < 0) dmgPts = 0;
  rankScore = paintPts + timePts + dmgPts;
  runRank = rankScore >= 80 ? 0 :
            rankScore >= 65 ? 1 :
            rankScore >= 50 ? 2 :
            rankScore >= 35 ? 3 : 4;
  dbgLog(114, runRank, rankScore);
}
