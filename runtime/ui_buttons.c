/* PS Vita button icons for runtime texts (ui_buttons.h). */
#include "ui_buttons.h"

#include <stdlib.h>
#include <string.h>

#include "controls.h"

static const char *const names[] = {"A", "B", "X", "Y", "L", "R", "START", "SELECT"}; /* CTL_A..CTL_SELECT */

#define DARK 0xFF6A6A6Au
#define FACE_BG 0xFF585858u
#define WHITE 0xFFFFFFFFu

/* Fallback when an action is unbound. */
static const UiButtonFace unbound_ds[] = {
    {"A", UI_BTN_ROUND, DARK, WHITE, 0},       {"B", UI_BTN_ROUND, DARK, WHITE, 0},
    {"X", UI_BTN_ROUND, DARK, WHITE, 0},       {"Y", UI_BTN_ROUND, DARK, WHITE, 0},
    {"L", UI_BTN_SHOULDER, DARK, WHITE, 0},    {"R", UI_BTN_SHOULDER, DARK, WHITE, 0},
    {"START", UI_BTN_PILL, DARK, WHITE, 0},    {"SELECT", UI_BTN_PILL, DARK, WHITE, 0},
};

UiButtonFace ui_pad_face(int n) {
    switch (n) {
    case CTL_PAD_CROSS:    return (UiButtonFace){"", UI_BTN_ROUND, FACE_BG, 0xFFE8B27Cu, UI_SYM_CROSS};
    case CTL_PAD_CIRCLE:   return (UiButtonFace){"", UI_BTN_ROUND, FACE_BG, 0xFF6666FFu, UI_SYM_CIRCLE};
    case CTL_PAD_SQUARE:   return (UiButtonFace){"", UI_BTN_ROUND, FACE_BG, 0xFFC999E3u, UI_SYM_SQUARE};
    case CTL_PAD_TRIANGLE: return (UiButtonFace){"", UI_BTN_ROUND, FACE_BG, 0xFFB0E040u, UI_SYM_TRIANGLE};
    case CTL_PAD_L:        return (UiButtonFace){"L", UI_BTN_SHOULDER, DARK, WHITE, 0};
    case CTL_PAD_R:        return (UiButtonFace){"R", UI_BTN_SHOULDER, DARK, WHITE, 0};
    case CTL_PAD_START:    return (UiButtonFace){"START", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_SELECT:   return (UiButtonFace){"SELECT", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_DPAD_UP:    return (UiButtonFace){"UP", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_DPAD_DOWN:  return (UiButtonFace){"DOWN", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_DPAD_LEFT:  return (UiButtonFace){"LEFT", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_DPAD_RIGHT: return (UiButtonFace){"RIGHT", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_RS_UP:    return (UiButtonFace){"RS UP", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_RS_DOWN:  return (UiButtonFace){"RS DOWN", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_RS_LEFT:  return (UiButtonFace){"RS LEFT", UI_BTN_PILL, DARK, WHITE, 0};
    case CTL_PAD_RS_RIGHT: return (UiButtonFace){"RS RIGHT", UI_BTN_PILL, DARK, WHITE, 0};
    default:               return (UiButtonFace){"?", UI_BTN_PILL, DARK, WHITE, 0};
    }
}

static const UiButtonFace *pad_face(int n) {
    static UiButtonFace face;
    face = ui_pad_face(n);
    return &face;
}

const UiButtonFace *ui_button_token(const char *s, int *len) {
    if (s[0] != '{') return NULL;
    if (!strncmp(s + 1, "PAD:", 4)) {
        char *end;
        long n = strtol(s + 5, &end, 10);
        if (end == s + 5 || *end != '}') return NULL;
        *len = (int)(end + 1 - s);
        return pad_face((int)n);
    }
    for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) {
        size_t n = strlen(names[i]);
        if (!strncmp(s + 1, names[i], n) && s[1 + n] == '}') {
            *len = (int)n + 2;
            int pad = controls_pad_input(CTL_A + i);
            return pad >= 0 ? pad_face(pad) : &unbound_ds[i];
        }
    }
    return NULL;
}
