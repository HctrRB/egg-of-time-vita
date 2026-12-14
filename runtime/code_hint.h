/* Code doors hint (code_hint.c): while the game waits for a code entered with the DS buttons
 * (Lara's password, Zabie door lock, crane controls), a box at the bottom left maps L, R, A, B, X, Y
 * to their current PS Vita bindings. The code itself is never shown. */
#pragma once

#include <stdint.h>

/* Each frame (VBlank, game thread), with the DS keys held (KEY_*): follows the field's text box and a code's prompt. */
void ch_frame(uint32_t keys);
/* The hint is shown now (any thread). */
int ch_shown(void);
/* Its lines ("Code buttons", then "L: {PAD:n}"...: ui_buttons.h's tokens), n of them; 0 when not shown. */
int ch_lines(const char *lines[], int max);
