/* System Settings touch interface for PlayStation Vita (touch_menu.c): sections on the left,
 * settings/controls rows on the right, simultaneously controllable with front touch and Vita buttons. */
#ifndef EGG_TOUCH_MENU_H
#define EGG_TOUCH_MENU_H

#include <stdint.h>

#include "system_menu.h"
#include "ui_panel.h"

typedef struct TmLayout {
    int w, h;
    UiRect back, sections[SM_SEC_COUNT], list, footer;
    int rows_shown;
} TmLayout;

void tmenu_layout(int w, int h, TmLayout *l);

enum { TM_HIT_NONE, TM_HIT_BACK, TM_HIT_SECTION, TM_HIT_ROW, TM_HIT_LEFT, TM_HIT_RIGHT, TM_HIT_CHOICE, TM_HIT_YES, TM_HIT_NO };
typedef struct TmHit {
    int what, index;
} TmHit;

TmHit tmenu_hit(int x, int y);
int tmenu_compose(uint32_t *layer, int w, int h);
void tmenu_finger(int down, int x, float y, uint64_t ms);
void tmenu_section_step(int dir);
int tmenu_wanted(void);

#endif
