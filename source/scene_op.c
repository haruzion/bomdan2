// scene_op.c -- the opening movie scene (state 10, P10). See
// scene_op.h. Extracted from main.c in the 2026-12-06 refactor:
// everything below is the former inline state-10 handler plus its
// private tables and renderer, moved unchanged. The scene runs
// exactly once per boot (product builds enter state 10 at
// startup; it is never re-entered), so its counters keep their
// static initial values and need no reset entry point.
#include <gba.h>
#include <gba_compression.h>   // LZ77UnCompWram (P10 stills)
#include "gd_audio.h"
#include "music_data.h"        // MUS_S2
#include "text_data.h"         // TXT_OPSUB*
#include "op_stills.h"         // op_mv* stills (tools/gen_op_stills.py)
#include "common.h"            // fb, C_TEXT
#include "game.h"              // loadStillPaletteFade, drawTextImgCS
#include "scene_op.h"

// Opening movie (P10): six cuts in the approved story order
// (colourful past -> colour drained -> Karen -> the meeting ->
// the dragon -> the departure), each with its subtitle lines.
#define OP_FADE_FRAMES 24
static const u8 *const OP_IMG[OP_CUTS] = {
  op_mv01_img, op_mv02_img, op_mv03_img,
  op_mv04_img, op_mv05_img, op_mv06_img
};
static const u16 *const OP_PAL[OP_CUTS] = {
  op_mv01_pal, op_mv02_pal, op_mv03_pal,
  op_mv04_pal, op_mv05_pal, op_mv06_pal
};
static const int OP_SUB[OP_CUTS][2] = {
  { TXT_OPSUB1,  -1 },
  { TXT_OPSUB2A, TXT_OPSUB2B },
  { TXT_OPSUB3A, TXT_OPSUB3B },
  { TXT_OPSUB4A, TXT_OPSUB4B },
  { TXT_OPSUB5A, TXT_OPSUB5B },
  { TXT_OPSUB6A, TXT_OPSUB6B },
};
static int opFrame = 0, opDrawnCut = -1;
static int opLeaving = 0, opLeaveFade = 16;

static void renderOpCut(int cut) {
  LZ77UnCompWram(OP_IMG[cut], fb);
  int l1 = OP_SUB[cut][0], l2 = OP_SUB[cut][1];
  if (l2 < 0) {
    drawTextImgCS(l1, 138, C_TEXT);
  } else {
    drawTextImgCS(l1, 130, C_TEXT);
    drawTextImgCS(l2, 145, C_TEXT);
  }
}

int sceneOpFrame(void) { return opFrame; }

// The six adopted cuts with the OP track (S2, registered in
// phase D, wired here). START / A / B fades out early into the
// title; the natural end does the same off the last cut's own
// fade-out.
int sceneOpUpdate(u16 pressed, int *drawnState, int *musOn) {
  int next = 10;
  if (gd_mus_current() != MUS_S2) { gd_mus_play(MUS_S2); *musOn = 1; }
  gd_mus_update();
  int cut = opFrame / OP_CUT_FRAMES;
  if (cut >= OP_CUTS) cut = OP_CUTS - 1;
  if (cut != opDrawnCut) { renderOpCut(cut); opDrawnCut = cut; }
  int local = opFrame % OP_CUT_FRAMES;
  int fade = 16;
  if (local < OP_FADE_FRAMES) fade = local * 16 / OP_FADE_FRAMES;
  if (local >= OP_CUT_FRAMES - OP_FADE_FRAMES)
    fade = (OP_CUT_FRAMES - 1 - local) * 16 / OP_FADE_FRAMES;
  if (opLeaving) {
    opLeaveFade -= 2;
    if (opLeaveFade < 0) opLeaveFade = 0;
    if (opLeaveFade < fade) fade = opLeaveFade;
    if (opLeaveFade == 0) { next = 0; *drawnState = -1; }
  } else if (pressed & (KEY_START | KEY_A | KEY_B)) {
    opLeaving = 1;
  }
  loadStillPaletteFade(OP_PAL[cut], fade);
  opFrame++;
  if (opFrame >= OP_CUT_FRAMES * OP_CUTS && !opLeaving) {
    next = 0; *drawnState = -1;
  }
  return next;
}
