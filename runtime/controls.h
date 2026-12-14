/* PS Vita button and right-stick mapping (controls.c): maps physical Vita buttons and right analog stick
 * directions to each DS button, fast forward, save/load state, and Exit game; saved in controls.ini. Host thread only. */
#pragma once

#include <stdint.h>

/* The mapped actions, in the menu's order. */
enum {
    CTL_A, CTL_B, CTL_X, CTL_Y, CTL_L, CTL_R, CTL_START, CTL_SELECT,
    CTL_UP, CTL_DOWN, CTL_LEFT, CTL_RIGHT,
    CTL_FAST_FORWARD, CTL_SAVE_STATE, CTL_LOAD_STATE, CTL_EXIT_GAME,
    CTL_COUNT
};

/* Mappable PS Vita physical inputs (12 buttons + 4 right analog stick directions). */
enum {
    CTL_PAD_NONE = -1,
    CTL_PAD_CROSS = 0,
    CTL_PAD_CIRCLE,
    CTL_PAD_SQUARE,
    CTL_PAD_TRIANGLE,
    CTL_PAD_L,
    CTL_PAD_R,
    CTL_PAD_START,
    CTL_PAD_SELECT,
    CTL_PAD_DPAD_UP,
    CTL_PAD_DPAD_DOWN,
    CTL_PAD_DPAD_LEFT,
    CTL_PAD_DPAD_RIGHT,
    CTL_PAD_RS_UP,
    CTL_PAD_RS_DOWN,
    CTL_PAD_RS_LEFT,
    CTL_PAD_RS_RIGHT,
    CTL_PAD_COUNT
};

void controls_init(void);      /* initializes sceCtrl analog mode and loads controls.ini */
void controls_poll_vita(void); /* polls native Vita controller state once per frame and advances capture */
uint32_t controls_read(void);  /* DS keys (KEY_*) currently held; left stick also drives the D-pad */
int controls_held(int action); /* returns 1 if the action's Vita input is held */

const char *controls_name(int action);
const char *controls_pad_label(int action); /* "{PAD:n}" (ui_buttons.h), or "-" */
int controls_pad_input(int action);         /* CTL_PAD_* input, or CTL_PAD_NONE */
int controls_pad_default(int action);       /* default CTL_PAD_* input */

/* Rebinding: captures the next newly pressed PS Vita button or right-stick direction.
 * Swaps with another action that already uses the input; optional slots (Fast forward, Save/Load state)
 * start unbound and cannot steal an input from a required DS button. Exit game is held (3 s) and may
 * share its input with any action. Times out after CAPTURE_MS if nothing is pressed. */
void controls_capture_start(int action);
void controls_capture_cancel(void);
int controls_capturing(void);
const char *controls_capture_conflict(void); /* NULL if none */
void controls_reset(void);                   /* restores default Vita mapping and saves controls.ini */
