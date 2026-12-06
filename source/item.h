// item.c -- run blessings (card choices) and field items.
#ifndef BOMDAN2_ITEM_H
#define BOMDAN2_ITEM_H
#include "common.h"

void itemReset(void);
void applyItem(int kind);
void blessReset(void);
void blessBegin(void);
void blessApply(int offerIdx);

// Blessing cards taken this run (item.c), for the pause screen.
extern int blessTaken[NUM_FLOORS];
extern int blessTakenN;

#endif  // BOMDAN2_ITEM_H
