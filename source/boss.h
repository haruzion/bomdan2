// boss.c -- the F8 boss, the two mid-bosses and the F7 rival.
#ifndef BOMDAN2_BOSS_H
#define BOMDAN2_BOSS_H
#include "common.h"

void mbSpawn(int kind, int cx, int cy);
void mbArenaSetup(int cx, int cy);
void mbArenaUpdate(void);
void mbArenaUnseal(void);
void rvSpawn(int cx, int cy);
void bossBulletHit(void);
void bossBlastHit(void);
void updateBoss(void);
void mbBulletHit(void);
void mbBlastHit(void);
void updateMidBoss(void);
void rvBulletHit(void);
void rvBlastHit(void);
void updateRival(void);

#endif  // BOMDAN2_BOSS_H
