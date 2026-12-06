// gd_input -- key polling with pressed/released edges, key repeat and
// double-tap detection, on top of libgba's scanKeys().
//
// Bomdan usage patterns this generalises:
//  * every frame: scanKeys() once, then keysDown()/keysHeld() reads;
//  * the glove throw (r100): a *button* double-tap -- the frame of the
//    last plain A press is remembered (aTapT) and a second press
//    within A_TAP_WINDOW frames is the throw. Direction double-taps
//    were tried first (dash / ride jump) and retired: they misfire
//    during ordinary movement. If you need a double-tap, put it on a
//    button, not on the D-pad.
//  * windows never cross screen/floor boundaries in Bomdan: the tap
//    state is reset on every floor change so a press from the
//    previous screen cannot chain. Call gd_input_reset_taps() at the
//    same points in your game.
#ifndef GD_INPUT_H
#define GD_INPUT_H

#include <gba_types.h>

// Call once per frame, before reading any of the accessors.
void gd_input_poll(void);

u16 gd_held(void);     // buttons currently down
u16 gd_pressed(void);  // buttons that went down this frame
u16 gd_released(void); // buttons that went up this frame

// Double-tap: returns 1 exactly on the frame where `key` (a single
// KEY_* bit) is pressed for the second time within the tap window.
// The window defaults to 12 frames (Bomdan's A_TAP_WINDOW).
void gd_input_set_tap_window(int frames);
int gd_double_tapped(u16 key);
void gd_input_reset_taps(void);

// Key repeat for menus: returns 1 on the initial press, then after
// `delay` frames held, again every `rate` frames.
int gd_repeated(u16 key, int delay, int rate);

// Frames since boot (the poll counter). Useful for tap windows and
// blink timers; Bomdan's frameCount plays this role.
int gd_input_frame(void);

#endif // GD_INPUT_H
