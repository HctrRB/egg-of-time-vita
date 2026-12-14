/* System Settings menu (system_menu.c): PS Vita runtime settings, opened with SELECT from the game's
 * Game Settings screen, the title screen's menu, or the paused field. Host thread only, except sysmenu_is_open. */
#pragma once

#include <stdint.h>

/* Takes this frame's DS keys and returns the keys the game gets: none while the menu is open,
 * and none of the keys still held from closing it. */
uint32_t sysmenu_input(uint32_t keys);
int sysmenu_is_open(void); /* any thread */
/* Draws the menu over a 256x192 screen (fallback). */
void sysmenu_draw(uint32_t *screen);
/* Monotonic revision counter that advances whenever the menu's drawn content may have changed. */
uint32_t sysmenu_visual_gen(void);
/* Small button reading SELECT ending left of x1 and above y1: hint that SELECT opens System Settings. */
#define SELECT_BUTTON_W 36
#define SELECT_BUTTON_H 13
void sysmenu_draw_select_button(uint32_t *screen, int x1, int y1);

/* Touch System Settings model (touch_menu.c): settings, Cheats, and Controls. */
enum { SM_PAGE_SETTINGS, SM_PAGE_CHEATS, SM_PAGE_CONTROLS };
enum { SM_ROW_CHOICE, SM_ROW_SWITCH, SM_ROW_ACTION, SM_ROW_BINDING };
enum { SM_SEC_GAME, SM_SEC_SCREENS, SM_SEC_PICTURE, SM_SEC_SOUND, SM_SEC_CHEATS, SM_SEC_CONTROLS, SM_SEC_COUNT };

typedef struct SmRow {
    int kind;                                /* SM_ROW_* */
    const char *title, *value, *description; /* translated; "" when none. Valid until the next call. */
    int count, current;                      /* a setting's choices and current value */
    int lit;                                 /* the menu's cursor is on it */
} SmRow;

int sysmenu_page(void);
void sysmenu_go(int page);               /* to that page (SM_PAGE_SETTINGS: back from one) */
int sysmenu_rows(int *rows, int max);    /* the page's rows in order */
SmRow sysmenu_row(int row, int value_w); /* row metadata, value trimmed to value_w pixels */
const char *sysmenu_choice_label(int row, int value);
void sysmenu_press(int row, uint32_t keys); /* moves cursor to row and applies keys */
void sysmenu_pick(int row, int value);      /* sets a setting directly */
int sysmenu_question(const char **lines, int max, int *yes);
void sysmenu_answer(int yes);
int sysmenu_section_of(int row);
const char *sysmenu_section_title(int sec);
