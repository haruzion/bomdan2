// scene_op.c -- the opening movie scene (state 10, P10): the six
// adopted cuts with subtitles over the OP track (S2). Extracted
// from main.c as the first scene-module split (2026-12-06
// refactor, following the Gemini app code review); behaviour is
// unchanged -- main.c's state-10 case is a one-line call into
// sceneOpUpdate().
#ifndef BOMDAN2_SCENE_OP_H
#define BOMDAN2_SCENE_OP_H

#include <gba_types.h>

#define OP_CUT_FRAMES 270   // 4.5 s per cut
#define OP_CUTS 6

// One frame of the opening movie. Returns the next game state:
// 10 while the movie runs, 0 (title) once it ends or is skipped.
// On the exit frame *drawnState is set to -1, exactly as the
// former inline handler did; *musOn is set to 1 when the OP
// track is (re)started.
int sceneOpUpdate(u16 pressed, int *drawnState, int *musOn);

// The current movie frame. The AUTOTEST_OP audit in main.c reads
// it to log cut changes; the counter itself stays private to
// scene_op.c.
int sceneOpFrame(void);

#endif  // BOMDAN2_SCENE_OP_H
