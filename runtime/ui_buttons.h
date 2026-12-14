/* PS Vita button icons for runtime texts (ui_buttons.c): "{A}" draws the icon of the PS Vita input mapped
 * to DS button A; "{PAD:n}" draws PS Vita input n's icon (controls.h: CTL_PAD_*). */
#pragma once

#include <stdint.h>

/* Icon shape: round face button, shoulder button (rounded corners), or small pill (START, SELECT, D-pad, RS). */
enum { UI_BTN_ROUND, UI_BTN_SHOULDER, UI_BTN_PILL };
/* PlayStation face button geometric symbol. */
enum { UI_SYM_NONE, UI_SYM_CROSS, UI_SYM_CIRCLE, UI_SYM_SQUARE, UI_SYM_TRIANGLE };

typedef struct UiButtonFace {
    const char *label;
    int shape;
    uint32_t fill, ink;
    int symbol;
} UiButtonFace;

/* Returns the icon whose token starts s ("{A}", "{SELECT}", "{PAD:0}"...), *len its byte length; NULL if none. */
const UiButtonFace *ui_button_token(const char *s, int *len);
/* Returns the PS Vita face/pill icon for CTL_PAD_* input n. */
UiButtonFace ui_pad_face(int n);
