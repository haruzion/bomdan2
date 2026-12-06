// gfx.c -- software framebuffer drawing base (glyphs, numbers, rects).
#ifndef BOMDAN2_GFX_H
#define BOMDAN2_GFX_H
#include "common.h"

void drawGlyph(int x, int y, int g, u8 col);
int drawNum(int x, int y, int v, u8 col);
int numWidth(int v);
void drawTime(int x, int y, int frames, u8 col);
void fillRect(int x, int y, int w, int h, u8 col);
void flushAndFlip(void);
void waitVBlank(void);
void timerInit(void);
u32 timerNow(void);
int costNow(void);

#endif  // BOMDAN2_GFX_H
