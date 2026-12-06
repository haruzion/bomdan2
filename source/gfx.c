// gfx.c -- software framebuffer drawing base.
#include "common.h"
#include "gfx.h"

u8 fb[SCR_W * SCR_H] __attribute__((section(".sbss"), aligned(4)));       // framebuffer in EWRAM
u8 *drawTarget;                // fb (Mode 4 screens) or a tile/sprite work buffer
int drawStride = SCR_W;        // row stride of drawTarget
int drawClipW = SCR_W, drawClipH = SCR_H;
int displayPage = 0;           // 0: page0 shown, draw to page1

// ---------------------------------------------------------------- tiny font
// 5x7 glyphs for digits and symbols (original, hand-made for this prototype)
static const char *DIGITS[14] = {
  "01110 10001 10011 10101 11001 10001 01110", // 0
  "00100 01100 00100 00100 00100 00100 01110", // 1
  "01110 10001 00001 00010 00100 01000 11111", // 2
  "01110 10001 00001 00110 00001 10001 01110", // 3
  "00010 00110 01010 10010 11111 00010 00010", // 4
  "11111 10000 11110 00001 00001 10001 01110", // 5
  "00110 01000 10000 11110 10001 10001 01110", // 6
  "11111 00001 00010 00100 01000 01000 01000", // 7
  "01110 10001 10001 01110 10001 10001 01110", // 8
  "01110 10001 10001 01111 00001 00010 01100", // 9
  "11001 11010 00010 00100 01000 10000 10000", // % (10)
  "00000 00100 00100 00000 00100 00100 00000", // : (11)
  "00000 00000 01110 00000 00000 00000 00000", // - (12) / dot-ish
  "00001 00010 00010 00100 01000 01000 10000", // / (13)
};

void drawGlyph(int x, int y, int g, u8 col) {
  const char *s = DIGITS[g];
  for (int r = 0; r < 7; r++)
    for (int c = 0; c < 5; c++)
      if (s[r * 6 + c] == '1') {
        int px = x + c, py = y + r;
        if (px >= 0 && px < drawClipW && py >= 0 && py < drawClipH)
          drawTarget[py * drawStride + px] = col;
      }
}

// draw an integer (no padding), returns width used
int drawNum(int x, int y, int v, u8 col) {
  char buf[8]; int n = 0;
  if (v == 0) buf[n++] = '0';
  else { char rev[8]; int m = 0; while (v > 0) { rev[m++] = '0' + (v % 10); v /= 10; } while (m) buf[n++] = rev[--m]; }
  for (int i = 0; i < n; i++) drawGlyph(x + i * 6, y, buf[i] - '0', col);
  return n * 6;
}
int numWidth(int v) { int n = 1; while (v >= 10) { v /= 10; n++; } return n * 6; }

// mm:ss at (x,y)
void drawTime(int x, int y, int frames, u8 col) {
  int sec = frames / 60;
  int w = drawNum(x, y, sec / 60, col);
  drawGlyph(x + w + 1, y, 11, col);
  int s = sec % 60;
  if (s < 10) { drawGlyph(x + w + 8, y, 0, col); drawNum(x + w + 14, y, s, col); }
  else drawNum(x + w + 8, y, s, col);
}

// ---------------------------------------------------------------- drawing
void fillRect(int x, int y, int w, int h, u8 col) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > drawClipW) w = drawClipW - x;
  if (y + h > drawClipH) h = drawClipH - y;
  if (w <= 0 || h <= 0) return;
  for (int r = 0; r < h; r++) memset(&drawTarget[(y + r) * drawStride + x], col, w);
}



void flushAndFlip(void) {
  // displayPage = page currently displayed. Draw into the other page,
  // then flip bit4 (0x10 = display page 1 at 0x0600A000).
  u16 *dst = (u16 *)(0x06000000 + (displayPage ? 0 : 0xA000));
  DMA3COPY(fb, dst, (SCR_W * SCR_H / 4) | DMA32);   // count is in words with DMA32
  displayPage ^= 1;
  REG_DISPCNT = MODE_4 | BG2_ENABLE | (displayPage ? 0x10 : 0);
}

void waitVBlank(void) {
  while (REG_VCOUNT >= 160) ;
  while (REG_VCOUNT < 160) ;
}

// lines consumed since the start of vblank (0..227), monotonic within a frame
void timerInit(void) {
  *(vu16 *)0x04000100 = 0;              // TM0 count
  *(vu16 *)0x04000102 = 0x0080 | 2;     // TM0: start, prescaler /256
  *(vu16 *)0x04000104 = 0;              // TM1 count
  *(vu16 *)0x04000106 = 0x0080 | 0x0004;// TM1: start, cascade
}
u32 timerNow(void) {             // units of 256 cycles
  return ((u32)(*(vu16 *)0x04000104) << 16) | *(vu16 *)0x04000100;
}
int costNow(void) {
  int vc = REG_VCOUNT;
  return (vc >= 160) ? (vc - 160) : (68 + vc);
}
