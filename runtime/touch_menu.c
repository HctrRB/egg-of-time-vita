/* System Settings touch screen for PlayStation Vita (touch_menu.h). */
#include "touch_menu.h"

#include <stdlib.h>

#include <SDL3/SDL.h>

#include "battle_ui.h"
#include "rt.h"
#include "ui_font.h"
#include "ui_panel.h"
#include "ui_text.h"

enum {
    HEAD_H = 24,
    FOOT_H = 26,
    ROW_H = 24,
    CHOICE_H = 18,
    CHOICES_INLINE = 5,
    MAX_ROWS = 64,
    MAX_HITS = 160,
    SCRATCH_W = 960,
};

typedef struct Hit {
    UiRect r;
    TmHit h;
    int kind, count;
} Hit;

static struct {
    int was_open;
    int sec, settings_sec;
    unsigned present;
    int last_lit;
    float offset, max;
    BuiScroll scroll;
    int choice;
    float coffset, cmax;
    BuiScroll cscroll;
    int pressed, dragged, ignore, in_list;
    Hit start;
    TmLayout lay;
    Hit hits[MAX_HITS];
    int nhits;
} T = {.present = ~0u, .choice = -1, .last_lit = -1};

static uint32_t *scratch;

int tmenu_wanted(void) { return 1; }

void tmenu_layout(int w, int h, TmLayout *l) {
    int lw = SDL_clamp(w * 30 / 100, 72, 120);
    l->w = w, l->h = h;
    l->back = (UiRect){3, 3, lw - 6, HEAD_H - 6};
    int top = HEAD_H + 2, avail = h - top - 2, sh = SDL_min(18, (avail - 2 * (SM_SEC_COUNT - 1)) / SM_SEC_COUNT);
    for (int i = 0; i < SM_SEC_COUNT; i++) l->sections[i] = (UiRect){3, top + i * (sh + 2), lw - 6, sh};
    l->list = (UiRect){lw, HEAD_H + 2, w - lw - 3, h - HEAD_H - 2 - FOOT_H - 2};
    l->footer = (UiRect){lw - 3, h - FOOT_H, w - lw + 3, FOOT_H};
    l->rows_shown = l->list.h / ROW_H;
}

static void add_hit(UiRect r, int what, int index, int kind, int count) {
    if (T.nhits < MAX_HITS) T.hits[T.nhits++] = (Hit){r, {what, index}, kind, count};
}

static int inside(UiRect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static UiRect clip(UiRect a, UiRect b) {
    int x0 = SDL_max(a.x, b.x), y0 = SDL_max(a.y, b.y), x1 = SDL_min(a.x + a.w, b.x + b.w), y1 = SDL_min(a.y + a.h, b.y + b.h);
    return (UiRect){x0, y0, SDL_max(x1 - x0, 0), SDL_max(y1 - y0, 0)};
}

static Hit hit_at(int x, int y) {
    for (int i = T.nhits - 1; i >= 0; i--)
        if (inside(T.hits[i].r, x, y)) return T.hits[i];
    return (Hit){{0, 0, 0, 0}, {TM_HIT_NONE, -1}, 0, 0};
}

TmHit tmenu_hit(int x, int y) { return hit_at(x, y).h; }

static const char *fit(const char *text, int w) {
    static char buf[256];
    if (!text) return "";
    if (ui_text_width(text) <= w) return text;
    for (size_t n = SDL_min(SDL_strlen(text), sizeof buf - 3);; n--) {
        if ((text[n] & 0xC0) == 0x80) continue;
        SDL_memcpy(buf, text, n);
        SDL_memcpy(buf + n, "..", 3);
        if (n == 0 || ui_text_width(buf) <= w) break;
    }
    return buf;
}

static void text(uint32_t *s, int sw, const char *t, int x, int y, int w, uint32_t color) {
    ui_draw_text_in(s, sw, fit(t, w), x, y, color);
}

static void text_centred(uint32_t *s, int sw, const char *t, UiRect r, uint32_t color) {
    const char *f = fit(t, r.w - 4);
    ui_draw_text_in(s, sw, f, r.x + (r.w - ui_text_width(f)) / 2, r.y + (r.h - UI_FONT_H) / 2, color);
}

static void put(uint32_t *layer, int w, UiRect c, int x, int y, int sw, int sh) {
    for (int py = SDL_max(y, c.y); py < SDL_min(y + sh, c.y + c.h); py++)
        for (int px = SDL_max(x, c.x); px < SDL_min(x + sw, c.x + c.w); px++) {
            uint32_t p = scratch[(py - y) * sw + px - x];
            if (p) layer[py * w + px] = p;
        }
}

static void clear_scratch(int sw, int sh) {
    if (scratch) SDL_memset(scratch, 0, (size_t)sw * (size_t)sh * sizeof *scratch);
}

static void button(uint32_t *s, int sw, UiRect r, int lit) {
    ui_panel_in(s, sw, r, lit ? &UI_BUTTON_LIT : &UI_BUTTON);
    if (lit) ui_frame_in(s, sw, r, UI_TEAL);
}

static void draw_row(int id, const SmRow *r, int rw, int x, int y) {
    int rh = ROW_H - 2, ty = (rh - UI_FONT_H) / 2;
    clear_scratch(rw, rh);
    UiRect lc = T.lay.list, whole = clip((UiRect){x, y, rw, rh}, lc);
    uint32_t label = r->lit ? UI_WHITE : UI_GREY, value = r->lit ? UI_YELLOW : UI_WHITE;
    button(scratch, rw, (UiRect){0, 0, rw, rh}, r->lit);
    switch (r->kind) {
    case SM_ROW_CHOICE: {
        int vw = SDL_clamp(rw * 45 / 100, 60, 120);
        UiRect box = {rw - vw - 3, 3, vw, rh - 6};
        ui_panel_in(scratch, rw, box, &UI_BUTTON);
        if (r->lit) ui_frame_in(scratch, rw, box, UI_TEAL);
        text(scratch, rw, r->title, 6, ty, box.x - 9, label);
        text_centred(scratch, rw, r->value, (UiRect){box.x + 14, box.y, box.w - 28, box.h}, value);
        ui_draw_text_in(scratch, rw, "<", box.x + 5, ty, UI_WHITE);
        ui_draw_text_in(scratch, rw, ">", box.x + box.w - 9, ty, UI_WHITE);
        int many = r->count > CHOICES_INLINE;
        add_hit(whole, many ? TM_HIT_ROW : TM_HIT_RIGHT, id, r->kind, r->count);
        add_hit(clip((UiRect){x + box.x, y, 18, rh}, lc), TM_HIT_LEFT, id, r->kind, r->count);
        add_hit(clip((UiRect){x + box.x + box.w - 18, y, 21, rh}, lc), TM_HIT_RIGHT, id, r->kind, r->count);
        return;
    }
    case SM_ROW_SWITCH: {
        UiRect sw = {rw - 43, (rh - 14) / 2, 40, 14};
        int on = r->current != 0;
        ui_panel_in(scratch, rw, sw, on ? &UI_BUTTON_LIT : &UI_BUTTON);
        if (on) ui_frame_in(scratch, rw, sw, UI_TEAL);
        text_centred(scratch, rw, r->value, sw, on ? UI_WHITE : UI_GREY);
        text(scratch, rw, r->title, 6, ty, sw.x - 9, label);
        break;
    }
    case SM_ROW_BINDING: {
        int cw = SDL_clamp(rw * 42 / 100, 64, 116);
        UiRect cell = {rw - cw - 3, 3, cw, rh - 6};
        text(scratch, rw, r->title, 6, ty, cell.x - 9, label);
        ui_panel_in(scratch, rw, cell, &UI_BUTTON);
        if (r->lit) ui_frame_in(scratch, rw, cell, UI_TEAL);
        text_centred(scratch, rw, r->value, cell, value);
        break;
    }
    default: {
        int vw = r->value[0] ? SDL_min(ui_text_width(r->value), rw / 2) : 0;
        text(scratch, rw, r->title, 6, ty, rw - vw - 24, label);
        text(scratch, rw, r->value, rw - vw - 16, ty, vw, value);
        ui_draw_text_in(scratch, rw, ">", rw - 10, ty, UI_WHITE);
        break;
    }
    }
    add_hit(whole, TM_HIT_ROW, id, r->kind, r->count);
}

static int page_of(int sec) {
    switch (sec) {
    case SM_SEC_CHEATS: return SM_PAGE_CHEATS;
    case SM_SEC_CONTROLS: return SM_PAGE_CONTROLS;
    default: return SM_PAGE_SETTINGS;
    }
}

static int view_rows(int *rows) {
    int all[MAX_ROWS], n = sysmenu_rows(all, MAX_ROWS), k = 0;
    int settings = sysmenu_page() == SM_PAGE_SETTINGS;
    if (settings) {
        unsigned present = 0;
        for (int i = 0; i < n; i++) present |= 1u << sysmenu_section_of(all[i]);
        T.present = present;
    }
    for (int i = 0; i < n; i++)
        if (!settings || sysmenu_section_of(all[i]) == T.sec) rows[k++] = all[i];
    return k;
}

static void follow_menu(void) {
    int page = sysmenu_page();
    if (page != SM_PAGE_SETTINGS) {
        static const int sec_of[] = {[SM_PAGE_CHEATS] = SM_SEC_CHEATS, [SM_PAGE_CONTROLS] = SM_SEC_CONTROLS};
        if (T.sec != sec_of[page]) T.sec = sec_of[page], T.offset = 0, T.scroll = (BuiScroll){0};
        return;
    }
    int all[MAX_ROWS], n = sysmenu_rows(all, MAX_ROWS), lit = -1;
    for (int i = 0; i < n && lit < 0; i++)
        if (sysmenu_row(all[i], 8).lit) lit = all[i];
    int sec = lit >= 0 ? sysmenu_section_of(lit) : T.settings_sec;
    if (page_of(sec) != SM_PAGE_SETTINGS) sec = T.settings_sec;
    if (sec != T.sec) T.sec = sec, T.offset = 0, T.scroll = (BuiScroll){0};
    T.settings_sec = sec;
}

static void backdrop(uint32_t *layer, int w, int h) {
    for (int y = 0; y < h; y++) {
        uint32_t c = (y & 1) ? ui_rgb(24, 24, 24) : ui_rgb(16, 16, 16);
        for (int x = 0; x < w; x++) layer[y * w + x] = c;
    }
}

static void lines(uint32_t *layer, int w, const char *t, UiRect r) {
    if (!t || !t[0]) return;
    int tw = r.w - 12;
    if (ui_text_width(t) <= tw) {
        ui_draw_text_in(layer, w, t, r.x + 6, r.y + (r.h - UI_FONT_H) / 2, UI_WHITE);
        return;
    }
    char line[256];
    size_t len = SDL_strlcpy(line, t, sizeof line), cut = 0;
    for (size_t i = 1; i < len && i < sizeof line - 1; i++) {
        if (line[i] != ' ') continue;
        line[i] = 0;
        int fits = ui_text_width(line) <= tw;
        line[i] = ' ';
        if (!fits) break;
        cut = i;
    }
    if (!cut) {
        text(layer, w, t, r.x + 6, r.y + (r.h - UI_FONT_H) / 2, tw, UI_WHITE);
        return;
    }
    line[cut] = 0;
    ui_draw_text_in(layer, w, line, r.x + 6, r.y + 4, UI_WHITE);
    text(layer, w, line + cut + 1, r.x + 6, r.y + 14, tw, UI_WHITE);
}

static void draw_choices(uint32_t *layer, int w) {
    UiRect p = T.lay.list;
    ui_panel_in(layer, w, p, &UI_BAR);
    SmRow r = sysmenu_row(T.choice, 8);
    int n = r.count, cur = r.current;
    UiRect in = {p.x + 4, p.y + 4, p.w - 8, p.h - 8};
    T.cmax = SDL_max((float)(n * CHOICE_H - in.h), 0.0f);
    T.coffset = SDL_clamp(T.coffset, 0.0f, T.cmax);
    for (int i = 0; i < n; i++) {
        int y = in.y + i * CHOICE_H - (int)T.coffset;
        if (y + CHOICE_H <= in.y || y >= in.y + in.h) continue;
        clear_scratch(in.w, CHOICE_H - 2);
        button(scratch, in.w, (UiRect){0, 0, in.w, CHOICE_H - 2}, i == cur);
        text_centred(scratch, in.w, sysmenu_choice_label(T.choice, i), (UiRect){0, 0, in.w, CHOICE_H - 2}, i == cur ? UI_YELLOW : UI_WHITE);
        put(layer, w, in, in.x, y, in.w, CHOICE_H - 2);
        add_hit(clip((UiRect){in.x, y, in.w, CHOICE_H - 2}, in), TM_HIT_CHOICE, i, 0, n);
    }
}

static void draw_question(uint32_t *layer, int w, int h, const char **q, int n, int yes) {
    int pw = SDL_min(w - 20, 240), ph = 20 + 12 * n + 34;
    UiRect p = {(w - pw) / 2, (h - ph) / 2, pw, ph};
    ui_panel_in(layer, w, p, &UI_BAR);
    for (int i = 0; i < n; i++) text_centred(layer, w, q[i], (UiRect){p.x, p.y + 8 + 12 * i, p.w, UI_FONT_H + 2}, UI_WHITE);
    for (int i = 0; i < 2; i++) {
        UiRect b = {p.x + p.w / 2 - 70 + 76 * i, p.y + p.h - 30, 64, 22};
        int lit = (i == 0) == (yes != 0);
        button(layer, w, b, lit);
        text_centred(layer, w, ui_text(i == 0 ? "Yes" : "No"), b, lit ? UI_WHITE : UI_GREY);
        add_hit(b, i == 0 ? TM_HIT_YES : TM_HIT_NO, 0, 0, 0);
    }
}

static void forget(void) {
    T.choice = -1, T.offset = T.coffset = 0, T.scroll = T.cscroll = (BuiScroll){0};
    T.last_lit = -1, T.sec = T.settings_sec = SM_SEC_GAME, T.nhits = 0;
    free(scratch);
    scratch = NULL;
}

int tmenu_compose(uint32_t *layer, int w, int h) {
    if (!sysmenu_is_open()) {
        if (T.was_open) forget();
        T.was_open = 0;
        return 0;
    }
    T.was_open = 1;
    if (w > SCRATCH_W) return 0;
    if (!scratch) {
        scratch = calloc((size_t)SCRATCH_W * 192u, sizeof(uint32_t));
        if (!scratch) return 0;
    }
    tmenu_layout(w, h, &T.lay);
    TmLayout *l = &T.lay;
    T.nhits = 0;
    follow_menu();
    backdrop(layer, w, h);

    int rows[MAX_ROWS], n = view_rows(rows), content = 0, lit = -1;
    const char *about = "";
    static char about_buf[256];
    for (int i = 0; i < n; i++) {
        SmRow r = sysmenu_row(rows[i], 120);
        if (r.lit) {
            lit = rows[i];
            SDL_strlcpy(about_buf, r.description ? r.description : "", sizeof about_buf);
            about = about_buf;
            if (rows[i] != T.last_lit) {
                T.last_lit = rows[i];
                T.offset = (float)SDL_clamp((int)T.offset, content + ROW_H - l->list.h, content);
            }
        }
        content += ROW_H;
    }
    if (T.choice >= 0 && (sysmenu_page() != SM_PAGE_SETTINGS || lit != T.choice)) T.choice = -1;
    T.max = SDL_max((float)(content - l->list.h), 0.0f);
    T.offset = SDL_clamp(T.offset, 0.0f, T.max);
    for (int i = 0, y = l->list.y - (int)T.offset; i < n; i++) {
        if (y + ROW_H > l->list.y && y < l->list.y + l->list.h) {
            int vw = SDL_clamp(l->list.w * 45 / 100, 60, 120) - 28;
            SmRow r = sysmenu_row(rows[i], vw);
            draw_row(rows[i], &r, l->list.w, l->list.x, y);
            put(layer, w, l->list, l->list.x, y, l->list.w, ROW_H - 2);
        }
        y += ROW_H;
    }

    ui_panel_in(layer, w, (UiRect){0, 0, w, HEAD_H}, &UI_BAR);
    button(layer, w, l->back, 0);
    text_centred(layer, w, ui_text("< Back"), l->back, UI_WHITE);
    add_hit(l->back, TM_HIT_BACK, 0, 0, 0);
    text_centred(layer, w, sysmenu_section_title(T.sec), (UiRect){l->list.x, 0, l->list.w, HEAD_H}, UI_WHITE);
    for (int s = 0, slot = 0; s < SM_SEC_COUNT; s++) {
        if (!(T.present >> s & 1)) continue;
        UiRect b = l->sections[slot++];
        button(layer, w, b, s == T.sec);
        text_centred(layer, w, sysmenu_section_title(s), b, s == T.sec ? UI_WHITE : UI_GREY);
        add_hit(b, TM_HIT_SECTION, s, 0, 0);
    }
    ui_panel_in(layer, w, l->footer, &UI_BAR);
    lines(layer, w, about, l->footer);

    const char *q[3];
    int yes, nq = sysmenu_question(q, 3, &yes);
    if (nq) {
        T.nhits = 0, T.choice = -1;
        draw_question(layer, w, h, q, nq, yes);
    } else if (T.choice >= 0) {
        T.nhits = 0;
        draw_choices(layer, w);
    }
    return 1;
}

static void open_section(int s) {
    int page = page_of(s);
    if (page != SM_PAGE_SETTINGS) {
        sysmenu_go(page);
        return;
    }
    if (sysmenu_page() != SM_PAGE_SETTINGS) sysmenu_go(SM_PAGE_SETTINGS);
    T.sec = T.settings_sec = s, T.offset = 0, T.scroll = (BuiScroll){0};
    int all[MAX_ROWS], n = sysmenu_rows(all, MAX_ROWS);
    for (int i = 0; i < n; i++)
        if (sysmenu_section_of(all[i]) == s) {
            sysmenu_press(all[i], 0);
            T.last_lit = all[i];
            break;
        }
}

static void act(const Hit *h) {
    const char *q[3];
    int yes;
    if (sysmenu_question(q, 3, &yes)) {
        if (h->h.what == TM_HIT_YES || h->h.what == TM_HIT_NO || h->h.what == TM_HIT_BACK) sysmenu_answer(h->h.what == TM_HIT_YES);
        return;
    }
    if (T.choice >= 0) {
        if (h->h.what == TM_HIT_CHOICE) sysmenu_pick(T.choice, h->h.index);
        T.choice = -1;
        return;
    }
    int id = h->h.index;
    switch (h->h.what) {
    case TM_HIT_BACK:
        if (sysmenu_page() != SM_PAGE_SETTINGS) sysmenu_go(SM_PAGE_SETTINGS);
        else {
            int all[MAX_ROWS], n = sysmenu_rows(all, MAX_ROWS);
            if (n) sysmenu_press(all[0], KEY_B);
        }
        break;
    case TM_HIT_SECTION: open_section(id); break;
    case TM_HIT_LEFT: sysmenu_press(id, KEY_LEFT); break;
    case TM_HIT_RIGHT: sysmenu_press(id, KEY_RIGHT); break;
    case TM_HIT_ROW:
        switch (h->kind) {
        case SM_ROW_SWITCH: sysmenu_press(id, KEY_RIGHT); break;
        case SM_ROW_CHOICE:
            sysmenu_press(id, 0);
            T.choice = id, T.cscroll = (BuiScroll){0};
            T.coffset = (float)(sysmenu_row(id, 8).current * CHOICE_H - (T.lay.list.h - 8) / 2);
            break;
        default: sysmenu_press(id, KEY_A); break;
        }
        break;
    }
}

void tmenu_section_step(int dir) {
    const char *q[3];
    int yes;
    if (!sysmenu_is_open() || T.choice >= 0 || sysmenu_question(q, 3, &yes)) return;
    for (int s = T.sec + dir; s >= 0 && s < SM_SEC_COUNT; s += dir)
        if (T.present >> s & 1) {
            open_section(s);
            return;
        }
}

void tmenu_finger(int down, int x, float y, uint64_t ms) {
    if (!sysmenu_is_open()) {
        if (T.was_open) forget();
        T.was_open = 0;
        T.ignore = down, T.pressed = 0;
        return;
    }
    if (T.ignore) {
        if (!down) T.ignore = 0;
        return;
    }
    int choices = T.choice >= 0;
    if (down && !T.pressed) {
        T.pressed = 1, T.dragged = 0;
        T.start = hit_at(x, (int)y);
        T.in_list = inside(T.lay.list, x, (int)y);
    }
    float *off = choices ? &T.coffset : &T.offset, max = choices ? T.cmax : T.max;
    if (battle_ui_scroll(choices ? &T.cscroll : &T.scroll, off, max, down && T.pressed && T.in_list, y, ms)) T.dragged = 1;
    if (!down && T.pressed) {
        T.pressed = 0;
        if (!T.dragged) act(&T.start);
    }
}
