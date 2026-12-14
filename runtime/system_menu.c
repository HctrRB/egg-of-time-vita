/* System Settings menu for PlayStation Vita (system_menu.h): language, layout, aspect ratio, zoom,
 * minimap, graphics filter, color, intro skips, fast-forward audio, cheats, and PS Vita Controls
 * (12 physical buttons + 4 right-stick directions). */
#include <SDL3/SDL.h>

#include "controls.h"
#include "display.h"
#include "resume.h"
#include "rt.h"
#include "single_screen.h"
#include "system_menu.h"
#include "ui_font.h"
#include "ui_panel.h"
#include "ui_text.h"
#include "video.h"

#define REPEAT_DELAY_MS 400
#define REPEAT_MS 110
#define RESUME_MS 100 /* START held for the game after closing from pause */

#define ROW_CONTROLS SET_COUNT
#define ROW_CHEATS (SET_COUNT + 1)
#define ROW_QUIT (SET_COUNT + 2)
#define ROW_COUNT (SET_COUNT + 3)
#define ROW_RESET CTL_COUNT /* Controls page's last row */
#define ROWS_SHOWN 8

static const char *const descriptions[ROW_COUNT] = {
    [SET_LANGUAGE] = "Game text. Applies at the next start.",
    [SET_LANGUAGE_JP] = "Game text. Applies at the next start.",
    [SET_UI_LANGUAGE] = "Runtime menu language. Auto follows the game.",
    [SET_LAYOUT] = "Which screens are shown, and how.",
    [SET_ASPECT] = "Wider shows more of the world.",
    [SET_ZOOM] = "More of the world, at a smaller scale.",
    [SET_ZOOM_UI] = "Text boxes zoom out too, or keep their size.",
    [SET_FILL] = "Repeat small rooms' tiles beside them.",
    [SET_MINIMAP] = "The bottom screen's map, at the top left.",
    [SET_MINIMAP_SIZE] = "How much of the screen the map takes.",
    [SET_MINIMAP_BG] = "Behind the map: its parchment or a shadow.",
    [SET_FILTER] = "How the pixels are scaled up.",
    [SET_COLOR] = "Deepens colors toward the SNES.",
    [SET_FF_MUSIC] = "Normal speed may delay music cues.",
    [SET_FF_SOUND] = "Music only mutes sound effects.",
    [SET_SKIP_LOGOS] = "Starts at the intro movie, without the logos.",
    [SET_SKIP_MOVIE] = "Starts at the title screen, without the movie.",
    [SET_CHEAT_EXP] = "Multiplies the EXP won in battle.",
    [SET_CHEAT_TP] = "Multiplies the TP won in battle.",
    [SET_CHEAT_HP] = "Keeps the party's HP at its maximum.",
    [SET_CHEAT_MP] = "Keeps the party's MP at its maximum.",
    [SET_CHEAT_GOLD] = "Keeps the gold at 9,999,999.",
    [ROW_CONTROLS] = "PS Vita buttons and right stick.",
    [ROW_CHEATS] = "EXP and TP multipliers, infinite HP, MP, money.",
    [ROW_QUIT] = "Back to the title screen. Deletes the resume point.",
};

static int place, cursor;
static SDL_AtomicInt open_now;
static int top;
static int cheats_page, settings_cursor, settings_top;
static int confirm_lang, yes;
static int quit_asked;
static int controls_page, ctl_cursor, ctl_top;
static int released_wait;
static uint32_t prev_keys, blocked;
static Uint64 repeat_at, resume_until;
static uint32_t visual_gen = 1u;

static int row_shown(int i) {
    if (cheats_page) return i >= SET_CHEATS && i < SET_COUNT;
    return i >= SET_COUNT || (i < SET_CHEATS && display_setting_shown(i));
}

static int page_rows(int *rows) {
    int n = 0;
    for (int i = 0; i < ROW_COUNT; i++) {
        if (row_shown(i)) rows[n++] = i;
    }
    return n;
}

static void cursor_step(int dir) {
    int rows[ROW_COUNT], n = page_rows(rows), at = 0;
    for (int r = 0; r < n; r++) if (rows[r] == cursor) at = r;
    cursor = rows[(at + dir + n) % n];
}

static void controls_input(uint32_t act) {
    if (act & (KEY_B | KEY_SELECT)) controls_page = 0;
    if (act & KEY_UP) ctl_cursor = (ctl_cursor + ROW_RESET) % (ROW_RESET + 1);
    if (act & KEY_DOWN) ctl_cursor = (ctl_cursor + 1) % (ROW_RESET + 1);
    if (act & KEY_A) {
        if (ctl_cursor == ROW_RESET) {
            controls_reset();
            display_message(ui_text("Controls: defaults restored"), 2000);
        } else {
            controls_capture_start(ctl_cursor);
        }
    }
}

static void apply(uint32_t act, uint32_t keys, int left, Uint64 now);

static uint32_t input(uint32_t keys) {
    uint32_t pressed = keys & ~prev_keys;
    Uint64 now = SDL_GetTicks();
    prev_keys = keys;
    if (place == SS_MENU_NONE) {
        if ((pressed & KEY_SELECT) && (place = ss_menu_place()) != SS_MENU_NONE) {
            cursor = top = confirm_lang = controls_page = cheats_page = quit_asked = 0;
            yes = 0;
            blocked = keys;
            int rows[ROW_COUNT];
            page_rows(rows);
            cursor = rows[0];
            visual_gen++;
            return 0;
        }
        blocked &= keys;
        return (keys & ~blocked) | (now < resume_until ? KEY_START : 0);
    }
    uint32_t dirs = keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT), act = pressed;
    if (pressed & dirs) {
        repeat_at = now + REPEAT_DELAY_MS;
    } else if (dirs && now >= repeat_at) {
        act |= dirs;
        repeat_at = now + REPEAT_MS;
    }
    int left = ss_menu_place() != place;
    apply(act, keys, left, now);
    if (act || left) visual_gen++;
    return 0;
}

static void set_value(int i, int v) {
    display_setting_set(i, v);
    visual_gen++;
    rt_menu_cursor_sound();
    if ((i == SET_LANGUAGE || i == SET_LANGUAGE_JP) && display_language() != rt_language()) {
        confirm_lang = 1;
        yes = 0;
    }
}

static void apply(uint32_t act, uint32_t keys, int left, Uint64 now) {
    if (controls_capturing()) {
        if (!left) {
            released_wait = 1;
            return;
        }
        controls_capture_cancel();
    }
    if (released_wait) {
        if (keys && !left) return;
        released_wait = 0;
        act = 0;
    }
    if (confirm_lang && !left) {
        if (act & (KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN)) yes = !yes;
        if (act & (KEY_A | KEY_B)) {
            confirm_lang = 0;
            if ((act & KEY_A) && yes) {
                rt_state_request = RT_STATE_REBOOT;
                place = SS_MENU_NONE;
                blocked = keys;
            } else {
                display_message(ui_text("Language: applies at the next start"), 2500);
            }
        }
        return;
    }
    if (controls_page && !left) {
        controls_input(act);
        return;
    }
    if (cheats_page && (act & (KEY_B | KEY_SELECT)) && !left) {
        cheats_page = 0;
        cursor = settings_cursor;
        top = settings_top;
        return;
    }
    if (quit_asked && act && !left) {
        quit_asked = 0;
        if ((act & KEY_A) && cursor == ROW_QUIT) {
            resume_quit_to_title();
            place = SS_MENU_NONE;
            blocked = keys;
        }
        return;
    }
    if ((act & (KEY_B | KEY_SELECT)) || left) {
        if (place == SS_MENU_PAUSE && !left) resume_until = now + RESUME_MS;
        place = SS_MENU_NONE;
        blocked = keys;
        return;
    }
    if (act & KEY_UP) cursor_step(-1);
    if (act & KEY_DOWN) cursor_step(1);
    if (cursor == ROW_CONTROLS) {
        if (act & KEY_A) controls_page = 1, ctl_cursor = 0, ctl_top = 0;
    } else if (cursor == ROW_CHEATS) {
        if (act & KEY_A) settings_cursor = cursor, settings_top = top, cheats_page = 1, cursor = SET_CHEATS, top = 0;
    } else if (cursor == ROW_QUIT) {
        if (act & KEY_A) quit_asked = 1;
    } else if (act & (KEY_LEFT | KEY_RIGHT)) {
        int n = display_setting_count(cursor);
        set_value(cursor, (display_setting_get(cursor) + ((act & KEY_RIGHT) ? 1 : n - 1)) % n);
    }
}

static int cursor_at(void) {
    int page = controls_page ? 1 : cheats_page ? 2 : 0;
    int at = controls_page ? ctl_cursor : cursor;
    return place == SS_MENU_NONE ? -1 : confirm_lang ? (0x40000 | yes) : (page << 16 | at);
}

uint32_t sysmenu_input(uint32_t keys) {
    int was = cursor_at();
    uint32_t game_keys = input(keys);
    int now = cursor_at();
    if (was >= 0 && now >= 0 && was != now && (was >> 16) == (now >> 16)) rt_menu_cursor_sound();
    SDL_SetAtomicInt(&open_now, place != SS_MENU_NONE);
    return game_keys;
}

int sysmenu_is_open(void) { return SDL_GetAtomicInt(&open_now); }

/* ---- fallback 256x192 drawing ---- */

static void b_sign(uint32_t *s, int cx, int cy) {
    for (int y = -8; y <= 8; y++) {
        for (int x = -8; x <= 8; x++) {
            int d = x * x + y * y;
            if (d <= 64) s[(cy + y) * SCREEN_W + cx + x] = d > 49 ? ui_rgb(16, 16, 16) : ui_rgb(240, 240, 240);
        }
    }
    ui_draw_text_flat(s, "B", cx - 1, cy - 3, ui_rgb(24, 24, 24));
}

#define ROW_Y 27
#define ROW_PITCH 17
#define ROW_H 16

static void scroll_arrow(uint32_t *s, int dir, int lit) {
    int cy = dir < 0 ? 7 : 16;
    for (int k = 0; k < 4; k++) {
        int y = cy + (dir < 0 ? k - 2 : 2 - k);
        for (int x = 241 - k; x <= 241 + k; x++) s[y * SCREEN_W + x] = lit ? UI_WHITE : ui_rgb(90, 99, 107);
    }
}

static void scroll_to(uint32_t *s, int *top_p, int at, int n) {
    *top_p = SDL_clamp(*top_p, at - ROWS_SHOWN + 1, at);
    *top_p = SDL_clamp(*top_p, 0, SDL_max(n - ROWS_SHOWN, 0));
    if (n > ROWS_SHOWN) scroll_arrow(s, -1, *top_p > 0), scroll_arrow(s, 1, *top_p + ROWS_SHOWN < n);
}

static const char *fit(const char *text, int w) {
    static char buf[256];
    if (ui_text_width(text) <= w) return text;
    for (size_t n = SDL_min(SDL_strlen(text), sizeof buf - 3);; n--) {
        if ((text[n] & 0xC0) == 0x80) continue;
        SDL_memcpy(buf, text, n);
        SDL_memcpy(buf + n, "..", 3);
        if (n == 0 || ui_text_width(buf) <= w) break;
    }
    return buf;
}

static void centered(uint32_t *s, const char *text, UiRect r, uint32_t color) {
    ui_draw_text(s, text, r.x + (r.w - ui_text_width(text)) / 2, r.y + 4, color);
}

static const char *row_title(int i) {
    if (i == ROW_CONTROLS) return ui_text("Controls");
    if (i == ROW_CHEATS) return ui_text("Cheats");
    if (i == ROW_QUIT) return ui_text("Quit to title");
    return ui_text(display_setting_title(i));
}

static const char *row_value(int i, int w) {
    if (i == ROW_CONTROLS) return ui_text("{A} change");
    if (i == ROW_CHEATS) {
        int on = 0;
        for (int c = SET_CHEATS; c < SET_COUNT; c++) on |= display_setting_get(c);
        return ui_text(on ? "On" : "Off");
    }
    if (i == ROW_QUIT) return fit(ui_text(quit_asked && cursor == ROW_QUIT ? "Sure? {A} Yes  {B} No" : "{A} quit"), w);
    return fit(ui_text(display_setting_label(i, display_setting_get(i))), w);
}

static void confirm_lang_lines(const char **out) {
    static const char *const language[] = {"Restart the game now?", "The new language needs a restart.", "Unsaved progress will be lost."};
    for (int i = 0; i < 3; i++) out[i] = ui_text(language[i]);
}

static void dialog(uint32_t *s, UiRect r, const char *const *lines, int n) {
    ui_panel(s, r, &UI_BAR);
    for (int i = 0; i < n; i++) ui_draw_text(s, lines[i], (SCREEN_W - ui_text_width(lines[i])) / 2, r.y + 10 + 12 * i, UI_WHITE);
}

static void draw_lines(uint32_t *s, const char *text, int x, int y, int w, uint32_t color) {
    if (ui_text_width(text) <= w) {
        ui_draw_text(s, text, x, y, color);
        return;
    }
    char line[256];
    size_t len = SDL_strlcpy(line, text, sizeof line), cut = 0;
    for (size_t i = 1; i < len && i < sizeof line - 1; i++) {
        if (line[i] != ' ') continue;
        line[i] = 0;
        int fits = ui_text_width(line) <= w;
        line[i] = ' ';
        if (!fits) break;
        cut = i;
    }
    if (!cut) {
        ui_draw_text(s, fit(text, w), x, y, color);
        return;
    }
    line[cut] = 0;
    ui_draw_text(s, line, x, y, color);
    ui_draw_text(s, fit(line + cut + 1, w), x, y + 10, color);
}

static void draw_controls(uint32_t *s) {
    ui_draw_text(s, ui_text("Controls"), 12, 8, UI_WHITE);
    centered(s, "PS Vita", (UiRect){146, 4, 104, 16}, UI_GREY);
    scroll_to(s, &ctl_top, ctl_cursor, ROW_RESET + 1);
    int capturing = controls_capturing();
    for (int r = ctl_top; r <= ROW_RESET && r < ctl_top + ROWS_SHOWN; r++) {
        int y = ROW_Y + (r - ctl_top) * ROW_PITCH, sel = r == ctl_cursor;
        if (r == ROW_RESET) {
            UiRect b = {6, y, 244, ROW_H};
            ui_panel(s, b, sel ? &UI_BUTTON_LIT : &UI_BUTTON);
            if (sel) ui_frame(s, b, UI_TEAL);
            centered(s, ui_text("Reset to defaults"), b, sel ? UI_WHITE : UI_GREY);
            continue;
        }
        UiRect lr = {6, y, 136, ROW_H}, cell = {146, y, 104, ROW_H};
        ui_panel(s, lr, sel ? &UI_BUTTON_LIT : &UI_BUTTON);
        ui_draw_text(s, ui_text(controls_name(r)), lr.x + 6, y + 4, sel ? UI_WHITE : UI_GREY);
        ui_panel(s, cell, &UI_BUTTON);
        if (sel) ui_frame(s, cell, UI_TEAL);
        const char *v = sel && capturing ? ui_text("Press...") : ui_text(controls_pad_label(r));
        centered(s, v, cell, sel ? UI_YELLOW : UI_WHITE);
    }
}

void sysmenu_draw(uint32_t *s) {
    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) s[y * SCREEN_W + x] = (y & 1) ? ui_rgb(24, 24, 24) : ui_rgb(16, 16, 16);
    }
    ui_panel(s, (UiRect){0, 0, 256, 24}, &UI_BAR);
    if (controls_page) {
        draw_controls(s);
    } else {
        const char *title = ui_text(cheats_page ? "Cheats" : "System Settings");
        ui_draw_text(s, title, (SCREEN_W - ui_text_width(title)) / 2, 8, UI_WHITE);
        int rows[ROW_COUNT], n = page_rows(rows), at = 0;
        for (int r = 0; r < n; r++) if (rows[r] == cursor) at = r;
        scroll_to(s, &top, at, n);
        int lw = 112;
        for (int r = 0; r < n; r++) lw = SDL_max(lw, ui_text_width(row_title(rows[r])) + 12);
        lw = SDL_min(lw, 140);
        for (int r = top; r < n && r < top + ROWS_SHOWN; r++) {
            int i = rows[r], y = ROW_Y + (r - top) * ROW_PITCH, ty = y + 4, sel = i == cursor;
            UiRect lr = {6, y, lw, ROW_H}, vr = {lw + 10, y, 240 - lw, ROW_H};
            ui_panel(s, lr, sel ? &UI_BUTTON_LIT : &UI_BUTTON);
            ui_panel(s, vr, &UI_BUTTON);
            if (sel) ui_frame(s, vr, UI_TEAL);
            ui_draw_text(s, fit(row_title(i), lw - 12), lr.x + 6, ty, sel ? UI_WHITE : UI_GREY);
            const char *v = row_value(i, vr.w - (i < SET_COUNT ? 24 : 12));
            ui_draw_text(s, v, vr.x + (vr.w - ui_text_width(v)) / 2, ty, sel ? UI_YELLOW : UI_WHITE);
            if (sel && i < SET_COUNT) {
                ui_draw_text(s, "<", vr.x + 5, ty, UI_WHITE);
                ui_draw_text(s, ">", vr.x + vr.w - 8, ty, UI_WHITE);
            }
        }
    }

    const char *footer = ui_text(descriptions[cursor]);
    if (confirm_lang) footer = ui_text("{A} confirm.  {B} not now.");
    else if (controls_page && controls_capturing() && controls_capture_conflict()) {
        static char used[96];
        SDL_snprintf(used, sizeof used, ui_text("%s uses that one. Press another."), ui_text(controls_capture_conflict()));
        footer = used;
    } else if (controls_page && controls_capturing()) {
        footer = ui_text("Press a button.");
    } else if (controls_page) {
        footer = ui_text(ctl_cursor == ROW_RESET ? "{A} restore the default controls."
                         : ctl_cursor == CTL_EXIT_GAME ? "Hold for 3 seconds to exit the game."
                                                       : "{A} change.");
    }
    ui_panel(s, (UiRect){0, 166, 222, 26}, &UI_BAR);
    draw_lines(s, footer, 8, ui_text_width(footer) <= 208 ? 175 : 170, 208, UI_WHITE);
    ui_panel(s, (UiRect){224, 166, 32, 26}, &UI_BAR);
    b_sign(s, 240, 179);
    if (confirm_lang) {
        const char *lines[3];
        confirm_lang_lines(lines);
        dialog(s, (UiRect){28, 52, 200, 86}, lines, 3);
        for (int i = 0; i < 2; i++) {
            UiRect b = {64 + 72 * i, 106, 56, 20};
            int sel = (i == 0) == yes;
            ui_panel(s, b, sel ? &UI_BUTTON_LIT : &UI_BUTTON);
            if (sel) ui_frame(s, b, UI_TEAL);
            const char *label = ui_text(i == 0 ? "Yes" : "No");
            ui_draw_text(s, label, b.x + (b.w - ui_text_width(label)) / 2, b.y + 6, sel ? UI_WHITE : UI_GREY);
        }
    }
}

void sysmenu_draw_select_button(uint32_t *s, int x1, int y1) {
    UiRect r = {x1 - SELECT_BUTTON_W, y1 - SELECT_BUTTON_H, SELECT_BUTTON_W, SELECT_BUTTON_H};
    ui_panel(s, r, &UI_BUTTON);
    ui_draw_text(s, "SELECT", r.x + (r.w - ui_text_width("SELECT")) / 2, r.y + 3, UI_WHITE);
}

/* ---- touch_menu.c model ---- */

int sysmenu_page(void) {
    return controls_page ? SM_PAGE_CONTROLS : cheats_page ? SM_PAGE_CHEATS : SM_PAGE_SETTINGS;
}

static void press(uint32_t keys) {
    if (place == SS_MENU_NONE) return;
    int was = cursor_at();
    released_wait = 0;
    apply(keys, 0, 0, SDL_GetTicks());
    visual_gen++;
    int now = cursor_at();
    if (now >= 0 && was != now && (was >> 16) == (now >> 16)) rt_menu_cursor_sound();
    SDL_SetAtomicInt(&open_now, place != SS_MENU_NONE);
}

void sysmenu_go(int page) {
    if (place == SS_MENU_NONE || page == sysmenu_page()) return;
    if (controls_capturing()) controls_capture_cancel();
    confirm_lang = 0;
    quit_asked = 0;
    if (sysmenu_page() != SM_PAGE_SETTINGS) press(KEY_B);
    static const int row_of[] = {[SM_PAGE_CHEATS] = ROW_CHEATS, [SM_PAGE_CONTROLS] = ROW_CONTROLS};
    if (page != SM_PAGE_SETTINGS) cursor = row_of[page], press(KEY_A);
}

int sysmenu_rows(int *rows, int max) {
    int all[ROW_COUNT + 32], n = 0;
    if (controls_page) {
        for (int r = 0; r <= ROW_RESET; r++) all[n++] = r;
    } else {
        n = page_rows(all);
    }
    n = SDL_min(n, max);
    SDL_memcpy(rows, all, (size_t)n * sizeof *rows);
    return n;
}

SmRow sysmenu_row(int row, int value_w) {
    SmRow r = {SM_ROW_ACTION, "", "", "", 0, 0, 0};
    if (controls_page) {
        if (row < 0 || row > ROW_RESET) return r;
        r.lit = row == ctl_cursor;
        if (row == ROW_RESET) {
            r.title = ui_text("Reset to defaults");
            r.description = ui_text("{A} restore the default controls.");
            return r;
        }
        int capturing = controls_capturing() && r.lit;
        r.kind = SM_ROW_BINDING;
        r.title = ui_text(controls_name(row));
        r.value = capturing ? ui_text("Press...") : ui_text(controls_pad_label(row));
        if (capturing && controls_capture_conflict()) {
            static char used[96];
            SDL_snprintf(used, sizeof used, ui_text("%s uses that one. Press another."), ui_text(controls_capture_conflict()));
            r.description = used;
        } else if (capturing) {
            r.description = ui_text("Press a button.");
        } else if (row == CTL_EXIT_GAME) {
            r.description = ui_text("Hold for 3 seconds to exit the game.");
        } else {
            r.description = ui_text("{A} change.");
        }
        return r;
    }
    r.lit = row == cursor;
    r.title = row_title(row);
    r.value = row_value(row, value_w);
    r.description = ui_text(descriptions[row]);
    if (row < SET_COUNT) {
        r.count = display_setting_count(row);
        r.current = display_setting_get(row);
        char off[32];
        SDL_strlcpy(off, display_setting_label(row, 0), sizeof off);
        int two = r.count == 2 && (!SDL_strcmp(off, "Off") || !SDL_strcmp(off, "No"));
        r.kind = two ? SM_ROW_SWITCH : SM_ROW_CHOICE;
    }
    return r;
}

const char *sysmenu_choice_label(int row, int value) {
    return ui_text(display_setting_label(row, value));
}

void sysmenu_press(int row, uint32_t keys) {
    if (place == SS_MENU_NONE) return;
    if (controls_page) ctl_cursor = row;
    else cursor = row;
    press(keys);
}

void sysmenu_pick(int row, int value) {
    if (place == SS_MENU_NONE || controls_page || row < 0 || row >= SET_COUNT) return;
    cursor = row;
    set_value(row, value);
}

int sysmenu_question(const char **lines, int max, int *yes_chosen) {
    if (place == SS_MENU_NONE || max < 3) return 0;
    *yes_chosen = yes;
    if (confirm_lang) {
        confirm_lang_lines(lines);
        return 3;
    }
    if (quit_asked) {
        lines[0] = ui_text("Quit to title?");
        lines[1] = ui_text("Deletes the resume point.");
        return 2;
    }
    return 0;
}

void sysmenu_answer(int yes_chosen) {
    if (confirm_lang) yes = yes_chosen, press(KEY_A);
    else if (quit_asked) press(yes_chosen ? KEY_A : KEY_B);
}

int sysmenu_section_of(int row) {
    switch (sysmenu_page()) {
    case SM_PAGE_CHEATS: return SM_SEC_CHEATS;
    case SM_PAGE_CONTROLS: return SM_SEC_CONTROLS;
    default: break;
    }
    switch (row) {
    case SET_LAYOUT: case SET_ASPECT: case SET_ZOOM: case SET_ZOOM_UI: case SET_FILL:
    case SET_MINIMAP: case SET_MINIMAP_SIZE: case SET_MINIMAP_BG: return SM_SEC_SCREENS;
    case SET_FILTER: case SET_COLOR: return SM_SEC_PICTURE;
    case SET_FF_MUSIC: case SET_FF_SOUND: return SM_SEC_SOUND;
    case ROW_CHEATS: return SM_SEC_CHEATS;
    case ROW_CONTROLS: return SM_SEC_CONTROLS;
    default: return SM_SEC_GAME;
    }
}

const char *sysmenu_section_title(int sec) {
    static const char *const titles[SM_SEC_COUNT] = {"Game", "Screens", "Picture", "Sound", "Cheats", "Controls"};
    return sec >= 0 && sec < SM_SEC_COUNT ? ui_text(titles[sec]) : "";
}

uint32_t sysmenu_visual_gen(void) {
    if (controls_capturing()) return ++visual_gen;
    return visual_gen;
}
