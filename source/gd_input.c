// gd_input -- see gd_input.h.
#include <gba_input.h>
#include "gd_input.h"

static u16 curHeld, curPressed, curReleased;
static int frameNo;
static int tapWindow = 12;         // frames (Bomdan A_TAP_WINDOW)
static int lastTapFrame[16];       // per button bit: frame of last press
static u16 tapArmed;               // bits whose last press is in-window

void gd_input_poll(void) {
    scanKeys();
    curHeld = keysHeld();
    curPressed = keysDown();
    curReleased = keysUp();
    frameNo++;
    // age out armed taps
    for (int b = 0; b < 16; b++) {
        if ((tapArmed & (1u << b)) &&
            frameNo - lastTapFrame[b] > tapWindow)
            tapArmed &= ~(1u << b);
    }
}

u16 gd_held(void) { return curHeld; }
u16 gd_pressed(void) { return curPressed; }
u16 gd_released(void) { return curReleased; }
int gd_input_frame(void) { return frameNo; }

void gd_input_set_tap_window(int frames) { tapWindow = frames; }

int gd_double_tapped(u16 key) {
    if (!(curPressed & key)) return 0;
    // find the (single) bit; callers pass one KEY_* bit
    int b = 0;
    while (b < 16 && !(key & (1u << b))) b++;
    if (b >= 16) return 0;
    if ((tapArmed & (1u << b)) &&
        frameNo - lastTapFrame[b] <= tapWindow) {
        tapArmed &= ~(1u << b); // consume: a third press starts over
        return 1;
    }
    lastTapFrame[b] = frameNo;
    tapArmed |= (1u << b);
    return 0;
}

void gd_input_reset_taps(void) {
    tapArmed = 0;
}

int gd_repeated(u16 key, int delay, int rate) {
    if (curPressed & key) return 1;
    if (!(curHeld & key)) return 0;
    // frames held: derive from the poll counter by tracking per-bit
    // press frame in a small side table
    static int pressFrame[16];
    static u16 wasHeld;
    for (int b = 0; b < 16; b++) {
        if ((curHeld & (1u << b)) && !(wasHeld & (1u << b)))
            pressFrame[b] = frameNo;
    }
    wasHeld = curHeld;
    int b = 0;
    while (b < 16 && !(key & (1u << b))) b++;
    if (b >= 16) return 0;
    int heldFor = frameNo - pressFrame[b];
    if (heldFor < delay) return 0;
    if (rate <= 0) return 0;
    return ((heldFor - delay) % rate) == 0;
}
