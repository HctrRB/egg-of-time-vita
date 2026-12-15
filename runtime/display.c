/* PlayStation Vita SceGxm presentation, touch mapping, and settings (display.h). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <psp2/ctrl.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#include "auto_battle.h"
#include "battle_list.h"
#include "battle_ui.h"
#include "code_hint.h"
#include "controls.h"
#include "display.h"
#include "minimap.h"
#include "movie.h"
#include "rt.h"
#include "screen_fit.h"
#include "single_screen.h"
#include "steam_edges.h"
#include "system_menu.h"
#include "touch_menu.h"
#include "ui_font.h"
#include "ui_text.h"
#include "video.h"
#include "vita_gxm.h"
#include "vita_prof.h"

#define WIDE_MARGIN_MAX (96 + VIDEO_SLIDE_MAX)

enum { LAYOUT_TOP, LAYOUT_STACKED, LAYOUT_SIDE, LAYOUT_COUNT };
enum { FILTER_PIXEL, FILTER_SHARP, FILTER_SMOOTH, FILTER_COUNT };
enum { ASPECT_ORIGINAL, ASPECT_5_3, ASPECT_16_9, ASPECT_COUNT };

typedef struct Setting {
    const char *key, *title;
    int count, value;
    const char *const *names;
    const char *const *labels;
} Setting;

static const char *const layout_names[LAYOUT_COUNT] = {"top", "stacked", "side"};
static const char *const layout_labels[LAYOUT_COUNT] = {"Top screen only", "Screens stacked", "Screens side by side"};
static const char *const aspect_names[ASPECT_COUNT] = {"original", "5x3", "16x9"};
static const char *const aspect_labels[ASPECT_COUNT] = {"Original (4:3)", "5:3", "16:9"};
static const float aspect_ratios[ASPECT_COUNT] = {4.0f / 3.0f, 5.0f / 3.0f, 16.0f / 9.0f};
static const char *const zoom_names[] = {"off", "90", "85", "77"};
static const char *const zoom_labels[] = {"Off", "90%", "85%", "77%"};
static const int zoom_totals[] = {0, 214, 226, VIDEO_ROWS_MAX};
static const char *const zoom_ui_names[] = {"smaller", "original"};
static const char *const zoom_ui_labels[] = {"Smaller", "Original size"};
static const char *const onoff_names[] = {"off", "on"};
static const char *const onoff_labels[] = {"Off", "On"};
static const char *const yesno_names[] = {"no", "yes"};
static const char *const yesno_labels[] = {"No", "Yes"};
static const char *const minimap_size_names[] = {"big", "medium", "small"};
static const char *const minimap_size_labels[] = {"Big", "Medium", "Small"};
static const float minimap_scales[] = {1.0f / 2.0f, 1.0f / 3.0f, 1.0f / 4.0f};
static const char *const minimap_bg_names[] = {"off", "on", "shadow"};
static const char *const minimap_bg_labels[] = {"Off", "Parchment", "Shadow"};
static const char *const filter_names[FILTER_COUNT] = {"pixel", "sharp", "smooth"};
static const char *const filter_labels[FILTER_COUNT] = {"Off (Pixel)", "Sharp", "Smooth"};
static const char *const color_names[] = {"ds", "light", "moderate", "strong"};
static const char *const color_labels[] = {"Original (DS)", "SNES light", "SNES moderate", "SNES strong"};
static const char *const language_names[] = {"english", "french"};
static const char *const language_labels[] = {"English", "Fran\xC3\xA7" "ais"};
static const char *const language_jp_names[] = {"japanese", "english"};
static const char *const language_jp_labels[] = {"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "English"};
static const char *const ui_language_names[] = {"auto", "en", "es", "fr", "de", "it", "ja", "ko", "zh-Hans", "zh-Hant"};
static const char *const ui_language_labels[] = {
    "Auto", "English", "Espa\xC3\xB1" "ol", "Fran\xC3\xA7" "ais", "Deutsch", "Italiano",
    "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4",
    "\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87", "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87"
};
static const int ui_language_ids[] = {
    -1, LANGUAGE_ID_ENGLISH, LANGUAGE_ID_SPANISH, LANGUAGE_ID_FRENCH, LANGUAGE_ID_GERMAN,
    LANGUAGE_ID_ITALIAN, LANGUAGE_ID_JAPANESE, LANGUAGE_ID_KOREAN, LANGUAGE_ID_CHINESE_S, LANGUAGE_ID_CHINESE_T
};
static const char *const ff_music_names[] = {"fast", "normal"};
static const char *const ff_music_labels[] = {"Sped up", "Normal speed"};
static const char *const ff_sound_names[] = {"all", "music"};
static const char *const ff_sound_labels[] = {"All", "Music only"};
static const char *const multiplier_names[] = {"off", "2", "4", "8", "10"};
static const char *const multiplier_labels[] = {"Disabled", "x2", "x4", "x8", "x10"};

static Setting settings[SET_COUNT] = {
    [SET_LANGUAGE] = {"language", "Language", 2, LANGUAGE_ENGLISH, language_names, language_labels},
    [SET_LANGUAGE_JP] = {"languagejp", "Language", 2, LANGUAGE_JP_JAPANESE, language_jp_names, language_jp_labels},
    [SET_UI_LANGUAGE] = {"uilanguage", "Menu language", 10, 0, ui_language_names, ui_language_labels},
    [SET_LAYOUT] = {"layout", "Layout", LAYOUT_COUNT, LAYOUT_TOP, layout_names, layout_labels},
    [SET_ASPECT] = {"aspect", "Aspect ratio", ASPECT_COUNT, ASPECT_16_9, aspect_names, aspect_labels},
    [SET_ZOOM] = {"zoomout", "Zoom out", 4, 0, zoom_names, zoom_labels},
    [SET_ZOOM_UI] = {"zoomtext", "Zoomed out text", 2, 0, zoom_ui_names, zoom_ui_labels},
    [SET_FILL] = {"fillsides", "Fill screen sides", 2, 0, yesno_names, yesno_labels},
    [SET_MINIMAP] = {"minimap", "Minimap", 2, 1, onoff_names, onoff_labels},
    [SET_MINIMAP_SIZE] = {"minimapsize", "Minimap size", 3, 1, minimap_size_names, minimap_size_labels},
    [SET_MINIMAP_BG] = {"minimapbg", "Minimap background", 3, MINIMAP_BG_SHADOW, minimap_bg_names, minimap_bg_labels},
    [SET_FILTER] = {"filter", "Graphics filter", FILTER_COUNT, FILTER_PIXEL, filter_names, filter_labels},
    [SET_COLOR] = {"color", "Color", 4, 1, color_names, color_labels},
    [SET_FF_MUSIC] = {"ffmusic", "Fast forward music", 2, FF_MUSIC_FAST, ff_music_names, ff_music_labels},
    [SET_FF_SOUND] = {"ffsound", "Fast forward sound", 2, FF_SOUND_ALL, ff_sound_names, ff_sound_labels},
    [SET_SKIP_LOGOS] = {"skiplogos", "Skip intro logos", 2, 0, onoff_names, onoff_labels},
    [SET_SKIP_MOVIE] = {"skipintro", "Skip intro movie", 2, 0, onoff_names, onoff_labels},
    [SET_CHEAT_EXP] = {"cheatexp", "EXP multiplier", 5, 0, multiplier_names, multiplier_labels},
    [SET_CHEAT_TP] = {"cheattp", "TP multiplier", 5, 0, multiplier_names, multiplier_labels},
    [SET_CHEAT_HP] = {"cheathp", "Infinite HP", 2, 0, onoff_names, onoff_labels},
    [SET_CHEAT_MP] = {"cheatmp", "Infinite MP", 2, 0, onoff_names, onoff_labels},
    [SET_CHEAT_GOLD] = {"cheatgold", "Infinite money", 2, 0, onoff_names, onoff_labels},
};
#define SETTING(id) (settings[id].value)

/* Steam translation selection (persisted as steamtext/steamlang in eggoftime.ini). */
static int steam_text_on;
static int steam_lang_idx;
static int steam_lang_count;
static const char **steam_lang_names;
static char saved_steam_lang[16] = "en";

typedef struct View {
    uint64_t uploaded_gen[7];
    int uploaded_w[7], uploaded_h[7], uploaded_color[7];
    uint32_t uploaded_ren_gen[7];
    int plane_visible[7];
} View;

static View primary;
static uint64_t current_frame_gen;
static uint64_t synthetic_frame_gen;
static uint32_t renderer_gen = 1u;
static int vita_vsync_ok = 1;
static int vita_diag_odd_w, vita_diag_odd_h;
static const uint32_t *vita_diag_odd_px;
static uint32_t vita_diag_odd_ren_gen;
static char vita_capture_path[256];
static int swapped;
static int ui_on;
static uint32_t *bui_px;
static int bui_on, bui_w = SCREEN_W, bui_h = SCREEN_H, bui_n;
static int tm_on;
static BuiHit bui_hits[32];
static BuiState bui_state;
static const uint32_t *bui_bottom;
static int main_w = SCREEN_W, main_h = SCREEN_H, main_crop_y;
static int reupload;
static char ini_path[1024];

/* ---- HUD overlays ---- */

#define MESSAGE_W 400
#define MESSAGE_H 16
static char message[128];
static uint32_t message_px[MESSAGE_W * MESSAGE_H];
static int message_w, message_dirty, message_bottom;
static Uint64 message_until;

#define POPUP_W 200
#define POPUP_H 41
#define POPUP_SLIDE_MS 250
static uint32_t popup_px[POPUP_W * POPUP_H];
static int popup_w, popup_dirty;
static Uint64 popup_from, popup_until;

static void message_changed(unsigned ms) {
    message_w = SDL_min(ui_text_width(message) + 8, MESSAGE_W);
    for (int i = 0; i < message_w * MESSAGE_H; i++) message_px[i] = 0xB4000000u;
    ui_draw_text_in(message_px, message_w, message, 4, 4, 0xFFFFFFFFu);
    message_dirty = 1;
    message_until = SDL_GetTicks() + ms;
}

void display_message(const char *text, unsigned ms) {
    snprintf(message, sizeof message, "%s", text);
    message_bottom = 0;
    message_changed(ms);
}

void display_hint(const char *text, unsigned ms) {
    snprintf(message, sizeof message, "%s", text);
    message_bottom = 1;
    message_changed(ms);
}

static void draw_message(void) {
    if (!message[0] || SDL_GetTicks() >= message_until) return;
    static uint32_t msg_ren_gen;
    if (message_dirty || msg_ren_gen != renderer_gen) {
        vita_gxm_upload_abgr8888(VITA_TEX_HUD_MSG, message_px, message_w, MESSAGE_H, message_w * 4);
        message_dirty = 0;
        msg_ren_gen = renderer_gen;
    }
    const int ww = VITA_SCREEN_W, wh = VITA_SCREEN_H;
    float k = SDL_max(2.0f, SDL_floorf((float)wh / 270.0f));
    float x = message_bottom ? SDL_roundf((ww - message_w * k) / 2.0f) : 4.0f * k;
    float y = message_bottom ? (float)wh - (MESSAGE_H + 8) * k : 4.0f * k;
    vita_gxm_draw_plane(VITA_TEX_HUD_MSG, 0.0f, 0.0f, (float)message_w, MESSAGE_H,
                        x, y, message_w * k, MESSAGE_H * k, 1, VITA_FILTER_PIXEL);
}

static void draw_code_hint(void) {
    enum { W = 120, LINE = 11, MAX = 8 };
    static uint32_t px[W * (LINE * MAX + 6)];
    static char drawn[512];
    static int w, h;
    static uint32_t hint_ren_gen;
    const char *lines[MAX];
    int n = ch_lines(lines, MAX);
    if (!n) return;
    char now[512] = "";
    for (int i = 0; i < n; i++) SDL_strlcat(now, lines[i], sizeof now), SDL_strlcat(now, "|", sizeof now);
    if (strcmp(now, drawn) || hint_ren_gen != renderer_gen) {
        SDL_strlcpy(drawn, now, sizeof drawn);
        w = 0, h = n * LINE + 5;
        for (int i = 0; i < n; i++) w = SDL_max(w, ui_text_width(lines[i]) + 10);
        w = SDL_min(w, W);
        for (int i = 0; i < w * h; i++) px[i] = 0xB4000000u;
        for (int i = 0; i < n; i++) ui_draw_text_in(px, w, lines[i], 5, 4 + i * LINE + (i ? 1 : 0), i ? 0xFFFFFFFFu : 0xFF80E0FFu);
        vita_gxm_upload_abgr8888(VITA_TEX_HUD_HINT, px, w, h, w * 4);
        hint_ren_gen = renderer_gen;
    }
    const int wh = VITA_SCREEN_H;
    float k = SDL_max(2.0f, SDL_floorf((float)wh / 270.0f));
    vita_gxm_draw_plane(VITA_TEX_HUD_HINT, 0.0f, 0.0f, (float)w, (float)h,
                        4.0f * k, (float)wh - (h + 4) * k, w * k, h * k, 1, VITA_FILTER_PIXEL);
}

void display_popup(const uint32_t *image, int size, const char *line1, const char *line2, unsigned ms) {
    enum { PAD = 6, GAP = 6 };
    size = image ? SDL_min(size, POPUP_H - 2 * PAD) : 0;
    int tx = PAD + (size ? size + GAP : 0), tw = POPUP_W - tx - PAD;
    char a[128], b[128];
    snprintf(a, sizeof a, "%s", line1);
    snprintf(b, sizeof b, "%s", line2);
    for (char *t = a; ui_text_width(t) > tw;) t[strlen(t) - 1] = 0;
    for (char *t = b; ui_text_width(t) > tw;) t[strlen(t) - 1] = 0;
    popup_w = tx + SDL_max(ui_text_width(a), ui_text_width(b)) + PAD;
    for (int y = 0; y < POPUP_H; y++) {
        for (int x = 0; x < popup_w; x++) {
            int rim = x == 0 || y == 0 || x == popup_w - 1 || y == POPUP_H - 1;
            popup_px[y * popup_w + x] = y < 2 ? 0xFFADC618u : rim ? 0xF0707070u : 0xE0201C18u;
        }
    }
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            uint32_t c = image[y * size + x], *d = &popup_px[(PAD + 1 + y) * popup_w + PAD + x], al = c >> 24, out = 0;
            for (int k = 0; k < 32; k += 8) out |= (((c >> k & 0xFF) * al + (*d >> k & 0xFF) * (255 - al)) / 255) << k;
            *d = out | 0xFF000000u;
        }
    }
    ui_draw_text_in(popup_px, popup_w, a, tx, 10, 0xFFFFFFFFu);
    ui_draw_text_in(popup_px, popup_w, b, tx, 23, 0xFFB0B0B0u);
    popup_from = SDL_GetTicks();
    popup_until = popup_from + ms;
    popup_dirty = 1;
}

static void draw_popup(void) {
    Uint64 now = SDL_GetTicks();
    if (!popup_w || now >= popup_until) return;
    static uint32_t pop_ren_gen;
    if (popup_dirty || pop_ren_gen != renderer_gen) {
        vita_gxm_upload_abgr8888(VITA_TEX_HUD_POPUP, popup_px, popup_w, POPUP_H, popup_w * 4);
        popup_dirty = 0;
        pop_ren_gen = renderer_gen;
    }
    const int ww = VITA_SCREEN_W, wh = VITA_SCREEN_H;
    float k = SDL_max(2.0f, SDL_floorf((float)wh / 270.0f)), w = popup_w * k;
    Uint64 edge = SDL_min(now - popup_from, popup_until - now);
    float in = edge >= POPUP_SLIDE_MS ? 1.0f : (float)edge / POPUP_SLIDE_MS;
    in = 1.0f - (1.0f - in) * (1.0f - in);
    vita_gxm_draw_plane(VITA_TEX_HUD_POPUP, 0.0f, 0.0f, (float)popup_w, POPUP_H,
                        (float)ww - (4.0f * k + w) * in, 4.0f * k, w, POPUP_H * k, 1, VITA_FILTER_PIXEL);
}

/* ---- eggoftime.ini ---- */

static int lookup(const char *const *names, int n, const char *v) {
    for (int i = 0; i < n; i++) {
        if (!strcmp(names[i], v)) return i;
    }
    return -1;
}

static void load_settings(void) {
    FILE *f = fopen(ini_path, "r");
    if (!f) return;
    char line[1100], key[32];
    while (fgets(line, sizeof line, f)) {
        int at = -1;
        if (sscanf(line, " %31[a-z] = %n", key, &at) != 1 || at < 0) continue;
        char *val = line + at;
        size_t len = strcspn(val, "\r\n");
        while (len && (val[len - 1] == ' ' || val[len - 1] == '\t')) len--;
        val[len] = 0;
        if (!strcmp(key, "steamlang")) snprintf(saved_steam_lang, sizeof saved_steam_lang, "%s", val);
        else if (!strcmp(key, "steamtext")) steam_text_on = !strcmp(val, "yes") || val[0] == '1';
        else if (!strcmp(key, "swap")) swapped = val[0] == '1';
        for (int i = 0; i < SET_COUNT; i++) {
            int v;
            if (!strcmp(key, settings[i].key) && (v = lookup(settings[i].names, settings[i].count, val)) >= 0) {
                settings[i].value = v;
            }
        }
    }
    fclose(f);
}

static void save_settings(void) {
    FILE *f = fopen(ini_path, "w");
    if (!f) return;
    fprintf(f, "# Egg of Time PS Vita display settings (System Settings menu)\n");
    fprintf(f, "swap = %d\n", swapped);
    fprintf(f, "steamtext = %s\n", steam_text_on ? "yes" : "no");
    fprintf(f, "steamlang = %s\n",
            steam_lang_names && steam_lang_idx >= 0 && steam_lang_idx < steam_lang_count ? steam_lang_names[steam_lang_idx] : saved_steam_lang);
    for (int i = 0; i < SET_COUNT; i++) {
        fprintf(f, "%s = %s\n", settings[i].key, settings[i].names[settings[i].value]);
    }
    fclose(f);
}

static void list_steam_languages(void) {
    int n = se_language_count();
    if (!n || steam_lang_names) return;
    steam_lang_names = SDL_calloc((size_t)n, sizeof *steam_lang_names);
    if (!steam_lang_names) return;
    for (int i = 0; i < n; i++) steam_lang_names[i] = se_language(i);
    steam_lang_count = n;
    int v = lookup(steam_lang_names, n, saved_steam_lang);
    if (v < 0) v = SDL_max(lookup(steam_lang_names, n, "en"), 0);
    steam_lang_idx = v;
}

/* ---- geometry ---- */

static int view_layout(const View *v) { return v == &primary ? SETTING(SET_LAYOUT) : LAYOUT_TOP; }
static int view_swapped(const View *v) { (void)v; return swapped; }
static int main_shown(const View *v) { return view_layout(v) == LAYOUT_TOP && !view_swapped(v); }
static int wide_view(void) { return ss_enabled() && main_shown(&primary); }
static int ui_tall(void) { return !SETTING(SET_ZOOM_UI); }

static int pixel_perfect_mode(void) {
    return wide_view() && SETTING(SET_ASPECT) == ASPECT_16_9 && SETTING(SET_ZOOM) == 0 && !movie_running();
}

static int menu_180_mode(void) {
    return wide_view() && SETTING(SET_ASPECT) == ASPECT_16_9 && !movie_running();
}

static void content_size(const View *v, int *w, int *h) {
    int l = view_layout(v);
    *w = l == LAYOUT_SIDE ? SCREEN_W * 2 : main_shown(v) ? main_w : SCREEN_W;
    *h = l == LAYOUT_STACKED ? SCREEN_H * 2 : main_shown(v) ? (main_crop_y ? main_h - 2 * main_crop_y : main_h) : SCREEN_H;
}

static float view_ratio(void) {
    return aspect_ratios[SETTING(SET_ASPECT)];
}

static int wide_margin(void) {
    if (!wide_view()) return 0;
    if (pixel_perfect_mode()) return 32;
    return SDL_clamp(((int)SDL_lroundf(SCREEN_H * view_ratio()) - SCREEN_W) / 2, 0, WIDE_MARGIN_MAX);
}

static void zoom_view(int *rows, int *margin) {
    *rows = *margin = 0;
    if (!wide_view()) return;
    int total = zoom_totals[SETTING(SET_ZOOM)], most = SCREEN_W + 2 * VIDEO_MARGIN_MAX;
    float ratio = view_ratio();
    if (total * ratio > most) total = (int)((float)most / ratio);
    int shown = total > SCREEN_H + 1 ? SDL_min((total - SCREEN_H) / 2, (VIDEO_ROWS_MAX - SCREEN_H) / 2) : 0;
    *rows = shown;
    if (!*rows) return;
    *margin = SDL_clamp(((int)SDL_lroundf((float)(SCREEN_H + 2 * shown) * ratio) - SCREEN_W) / 2, 0, VIDEO_MARGIN_MAX);
}

static int screen_slot(const View *v, int screen, int *x, int *y) {
    int slot = screen ^ view_swapped(v), l = view_layout(v);
    if (v != &primary || (l == LAYOUT_TOP && slot != 0)) return 0;
    *x = slot && l == LAYOUT_SIDE ? SCREEN_W : 0;
    *y = slot && l == LAYOUT_STACKED ? SCREEN_H : 0;
    return 1;
}

static int layer_rect(const View *v, int *x, int *y, int *w, int *h) {
    if (main_shown(v)) {
        content_size(v, w, h);
        return screen_slot(v, 0, x, y);
    }
    *w = SCREEN_W, *h = SCREEN_H;
    return screen_slot(v, 0, x, y) || screen_slot(v, 1, x, y);
}

static SDL_FRect dest_rect(const View *v) {
    int cw, ch;
    content_size(v, &cw, &ch);
    if (main_shown(v)) {
        if (cw <= SCREEN_W && ch <= SCREEN_H) return vita_fit(4.0f / 3.0f);
        float ratio = aspect_ratios[SETTING(SET_ASPECT)];
        if (ratio <= 0.0f) ratio = 16.0f / 9.0f;
        return vita_fit(ratio);
    }
    return vita_fit(ch > 0 ? (float)cw / (float)ch : 4.0f / 3.0f);
}

static int menu_rect(const View *v, SDL_FRect *r) {
    int x, y, w, h, cw, ch;
    if (!layer_rect(v, &x, &y, &w, &h)) return 0;
    content_size(v, &cw, &ch);
    SDL_FRect d = dest_rect(v);
    *r = (SDL_FRect){0.0f, d.y + (float)y * d.h / ch, (float)VITA_SCREEN_W, (float)h * d.h / ch};
    return r->h > 0;
}

static void log_layout(void) {
    int l = view_layout(&primary);
    static int logged = -1;
    if (l != logged) rt_log("layout: %s", layout_names[l]), logged = l;
}

/* ---- minimap ---- */

static int minimap_allowed(const View *v) { return v == &primary && ss_enabled() && main_shown(v); }
#define MINIMAP_MARGIN 4
static float minimap_scale(void) { return minimap_scales[SETTING(SET_MINIMAP_SIZE)]; }

static int minimap_shown(const View *v) {
    return SETTING(SET_MINIMAP) && minimap_allowed(v) && !sysmenu_is_open() &&
           ss_minimap_rows() >= MINIMAP_MARGIN + (int)SDL_ceilf(SS_MAP_H * minimap_scale());
}

static int minimap_cut(void) {
    return SETTING(SET_MINIMAP) && SETTING(SET_MINIMAP_BG) != MINIMAP_BG_PARCHMENT && minimap_allowed(&primary);
}

#define MINIMAP_SHADOW_ALPHA 0.55f
#define MINIMAP_SHADOW_MARGIN 6
static SDL_Rect minimap_box;

static int upload_minimap(void) {
    const VideoBottomTop *bt = video_bottom_top();
    int col_set = SETTING(SET_COLOR);
    int cut = minimap_cut();

    static uint32_t last_hash;
    static int last_col = -1, last_cut = -1;
    static uint32_t last_ren_gen;
    uint32_t h = 2166136261u;
    for (int y = 0; y < SS_MAP_H; y++) {
        const uint16_t *row = &bt->px[SS_MAP_Y + y][SS_MAP_X];
        for (int x = 0; x < SS_MAP_W; x += 4) h = (h ^ row[x]) * 16777619u;
    }
    if (h == last_hash && col_set == last_col && cut == last_cut && last_ren_gen == renderer_gen) return 0;
    last_hash = h, last_col = col_set, last_cut = cut, last_ren_gen = renderer_gen;

    static uint16_t *mm_px;
    if (!mm_px) {
        mm_px = SDL_malloc((size_t)SS_MAP_W * SS_MAP_H * sizeof(uint16_t));
        if (!mm_px) return 0;
    }
    uint16_t *px = mm_px;
    for (int y = 0; y < SS_MAP_H; y++) {
        const uint16_t *src = &bt->px[SS_MAP_Y + y][SS_MAP_X];
        uint16_t *dst = &px[y * SS_MAP_W];
        int x0 = 0, x1 = SS_MAP_W;
        while (x0 < x1 && (src[x0] & 0x7FFFu) == 0u) x0++;
        while (x1 > x0 && (src[x1 - 1] & 0x7FFFu) == 0u) x1--;
        if (x0 > 0) memset(dst, 0, (size_t)x0 * sizeof(uint16_t));
        for (int x = x0; x < x1; x++) dst[x] = (uint16_t)(src[x] | 0x8000u);
        if (x1 < SS_MAP_W) memset(dst + x1, 0, (size_t)(SS_MAP_W - x1) * sizeof(uint16_t));
    }

    if (cut) {
        static uint8_t keep_base[SS_MAP_W * SS_MAP_H];
        static int keep_valid;
        static uint32_t last_under_hash, last_pal_hash;
        static int last_hofs, last_vofs;
        uint32_t uh = 2166136261u, ph = 2166136261u;
        for (int y = 0; y < SS_MAP_H; y += 2) {
            for (int x = 0; x < SS_MAP_W; x += 4) {
                uh = (uh ^ ((uint32_t)bt->under_color[SS_MAP_Y + y][SS_MAP_X + x] |
                            ((uint32_t)bt->under_layer[SS_MAP_Y + y][SS_MAP_X + x] << 16))) * 16777619u;
            }
        }
        for (int i = 0; i < 256; i++) ph = (ph ^ bt->palette[i]) * 16777619u;
        if (!keep_valid || uh != last_under_hash || ph != last_pal_hash ||
            bt->bg3_hofs != last_hofs || bt->bg3_vofs != last_vofs) {
            keep_valid = minimap_cutout(bt, keep_base);
            last_under_hash = uh, last_pal_hash = ph, last_hofs = bt->bg3_hofs, last_vofs = bt->bg3_vofs;
        }
        if (keep_valid) {
            for (int y = 0; y < SS_MAP_H; y++) {
                for (int x = 0; x < SS_MAP_W; x++) {
                    int idx = y * SS_MAP_W + x;
                    int keep = keep_base[idx] || (bt->layer[SS_MAP_Y + y][SS_MAP_X + x] == 4);
                    if (!keep) px[idx] = 0u;
                }
            }
        }
    }

    int x0 = SS_MAP_W, y0 = SS_MAP_H, x1 = -1, y1 = -1;
    for (int y = 0; y < SS_MAP_H; y++) {
        const uint16_t *row = &px[y * SS_MAP_W];
        int rx0 = 0, rx1 = SS_MAP_W - 1;
        while (rx0 <= rx1 && !row[rx0]) rx0++;
        if (rx0 > rx1) continue;
        while (rx1 > rx0 && !row[rx1]) rx1--;
        if (rx0 < x0) x0 = rx0;
        if (rx1 > x1) x1 = rx1;
        if (y < y0) y0 = y;
        y1 = y;
    }
    if (x1 < 0) {
        minimap_box = (SDL_Rect){0};
    } else {
        x0 = SDL_max(x0 - MINIMAP_SHADOW_MARGIN, 0), y0 = SDL_max(y0 - MINIMAP_SHADOW_MARGIN, 0);
        x1 = SDL_min(x1 + MINIMAP_SHADOW_MARGIN, SS_MAP_W - 1), y1 = SDL_min(y1 + MINIMAP_SHADOW_MARGIN, SS_MAP_H - 1);
        minimap_box = (SDL_Rect){x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    }
    vita_gxm_upload_u1555(VITA_TEX_MINIMAP, px, SS_MAP_W, SS_MAP_H, col_set);
    return 1;
}

static void draw_minimap_vita(float ox, float oy, float n) {
    float k = minimap_scale() * n, at = MINIMAP_MARGIN * n;
    int px_fit = (k >= 1.0f && SDL_fabsf(k - SDL_roundf(k)) < 0.01f);
    if (px_fit) k = SDL_roundf(k);
    float w = SDL_roundf(SS_MAP_W * k), h = SDL_roundf(SS_MAP_H * k);
    const SDL_Rect *b = &minimap_box;
    if (SETTING(SET_MINIMAP_BG) == MINIMAP_BG_SHADOW && b->w > 0) {
        float bx = SDL_roundf(b->x * k), by = SDL_roundf(b->y * k);
        float bw = SDL_roundf((b->x + b->w) * k - bx), bh = SDL_roundf((b->y + b->h) * k - by);
        vita_gxm_draw_rect(ox + at + bx, oy + at + by, bw, bh, 0.0f, 0.0f, 0.0f, MINIMAP_SHADOW_ALPHA);
    }
    int filter = px_fit ? VITA_FILTER_PIXEL : VITA_FILTER_BILINEAR;
    vita_gxm_draw_plane(VITA_TEX_MINIMAP, 0.0f, 0.0f, (float)SS_MAP_W, (float)SS_MAP_H,
                        ox + at, oy + at, w, h, 1, filter);
}

/* ---- overlay / battle UI / presentation ---- */

static uint32_t vita_ov_hash;
static int vita_ov_w, vita_ov_h, vita_ov_kind;
static uint32_t vita_ov_ren_gen;

/* Battle controls often leave a large transparent band between the help
 * text and commands. Derive the gap from the actual uploaded texture. */
static int battle_gap_start, battle_gap_end;

static void battle_find_gap(const uint32_t *px, int w, int h) {
    static const uint32_t blank[VIDEO_LINE_MAX];
    int run = 0, longest = 0;
    battle_gap_start = battle_gap_end = 0;
    for (int y = 0; y < h; y++) {
        if (memcmp(px + y * w, blank, (size_t)w * sizeof *px)) {
            run = 0;
        } else if (++run > longest) {
            longest = run;
            battle_gap_start = y + 1 - run;
            battle_gap_end = y + 1;
        }
    }
}

static void battle_expand_bottom(uint32_t *dst, const uint16_t *src) {
    int i = 0;
#ifdef __ARM_NEON
    const uint16x8_t mask = vdupq_n_u16(31);
    for (; i + 8 <= SCREEN_W * SCREEN_H; i += 8) {
        uint16x8_t p = vld1q_u16(src + i);
        uint8x8_t r = vmovn_u16(vandq_u16(p, mask));
        uint8x8_t g = vmovn_u16(vandq_u16(vshrq_n_u16(p, 5), mask));
        uint8x8_t b = vmovn_u16(vandq_u16(vshrq_n_u16(p, 10), mask));
        uint8x8x4_t rgba;
        rgba.val[0] = vorr_u8(vshl_n_u8(r, 3), vshr_n_u8(r, 2));
        rgba.val[1] = vorr_u8(vshl_n_u8(g, 3), vshr_n_u8(g, 2));
        rgba.val[2] = vorr_u8(vshl_n_u8(b, 3), vshr_n_u8(b, 2));
        rgba.val[3] = vdup_n_u8(255);
        vst4_u8((uint8_t *)(dst + i), rgba);
    }
#endif
    for (; i < SCREEN_W * SCREEN_H; i++) dst[i] = egg_px_to_abgr(src[i]);
}

static int vita_upload_overlay_if_dirty(int kind, const uint32_t *px, int w, int h) {
    uint32_t hash = 2166136261u;
    const int n = w * h;
    for (int i = 0; i < n; i += 4) hash = (hash ^ px[i]) * 16777619u;
    if (hash == vita_ov_hash && w == vita_ov_w && h == vita_ov_h &&
        kind == vita_ov_kind && vita_ov_ren_gen == renderer_gen && !reupload) {
        return 0;
    }
    if (kind == 2) battle_find_gap(px, w, h);
    vita_gxm_upload_abgr8888(VITA_TEX_OVERLAY, px, w, h, w * 4);
    vita_ov_hash = hash, vita_ov_w = w, vita_ov_h = h, vita_ov_kind = kind, vita_ov_ren_gen = renderer_gen;
    return 1;
}

static void battle_ui_frame(const uint32_t *bottom) {
    int cw, ch, lx, ly;
    SDL_FRect m;
    bui_on = tm_on = 0;
    if (sysmenu_is_open() && layer_rect(&primary, &lx, &ly, &cw, &ch) && menu_rect(&primary, &m)) {
        if (!bui_px) bui_px = SDL_malloc((size_t)VIDEO_LINE_MAX * VIDEO_ROWS_MAX * sizeof(uint32_t));
        if (!bui_px) return;
        if (main_shown(&primary) && SETTING(SET_ASPECT) == ASPECT_16_9 && m.h > 0.0f &&
            SDL_fabsf(m.w / m.h - 16.0f / 9.0f) < 0.01f) {
            bui_w = 320;
            bui_h = 180;
        } else {
            battle_ui_size(cw, ch, SETTING(SET_ZOOM_UI), &bui_w, &bui_h);
            bui_w = SDL_clamp((int)SDL_lroundf((float)bui_h * m.w / m.h), bui_w, VIDEO_LINE_MAX);
        }
        static int logged_w, logged_h;
        if (bui_w != logged_w || bui_h != logged_h) rt_log("menu layer: %d x %d", bui_w, bui_h), logged_w = bui_w, logged_h = bui_h;
        tm_on = bui_w <= VIDEO_LINE_MAX && bui_h <= VIDEO_ROWS_MAX && tmenu_compose(bui_px, bui_w, bui_h);
        if (tm_on && vita_upload_overlay_if_dirty(1, bui_px, bui_w, bui_h)) {
            vita_prof_record_upload(VITA_PLANE_BUI, (uint64_t)bui_w * (uint64_t)bui_h * 4u);
        }
        return;
    }
    if (!ss_battle_ui_wanted() || !main_shown(&primary)) {
        battle_list_leave();
        if (bui_px) {
            SDL_free(bui_px);
            bui_px = NULL;
        }
        return;
    }
    if (!bui_px) bui_px = SDL_malloc((size_t)VIDEO_LINE_MAX * VIDEO_ROWS_MAX * sizeof(uint32_t));
    if (!bui_px) return;
    content_size(&primary, &cw, &ch);
    battle_ui_size(cw, ch, SETTING(SET_ZOOM) ? SETTING(SET_ZOOM_UI) : 0, &bui_w, &bui_h);
    if (bui_w > VIDEO_LINE_MAX || bui_h > VIDEO_ROWS_MAX) return;
    static int logged_w, logged_h;
    if (bui_w != logged_w || bui_h != logged_h) rt_log("battle UI: %d x %d", bui_w, bui_h), logged_w = bui_w, logged_h = bui_h;
    battle_ui_set_acting(battle_list_acting());
    battle_ui_set_auto(auto_battle_on());
    bui_n = battle_ui_compose(bui_px, bui_w, bui_h, bottom, battle_list_frame(bottom), bui_hits, (int)SDL_arraysize(bui_hits),
                              &bui_state);
    bui_on = bui_n > 0;
    bui_bottom = bottom;
    if (bui_on && vita_upload_overlay_if_dirty(2, bui_px, bui_w, bui_h)) {
        vita_prof_record_upload(VITA_PLANE_BUI, (uint64_t)bui_w * (uint64_t)bui_h * 4u);
    }
}

static void vita_find_ui_bbox(const uint16_t *ui, int w, int h, int *ox0, int *oy0, int *ox1, int *oy1) {
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int row = 0; row < h; row++) {
        const uint16_t *r = ui + (size_t)row * (size_t)w;
#ifdef __ARM_NEON
        int col = 0;
        uint16x8_t acc = vdupq_n_u16(0u);
        for (; col + 8 <= w; col += 8) acc = vorrq_u16(acc, vld1q_u16(r + col));
        uint64x1_t any = vorr_u64(vreinterpret_u64_u16(vget_low_u16(acc)), vreinterpret_u64_u16(vget_high_u16(acc)));
        int row_has = vget_lane_u64(any, 0) != 0u;
        if (!row_has) {
            for (; col < w; col++) {
                if (r[col]) { row_has = 1; break; }
            }
        }
        if (!row_has) continue;
#endif
        int rx0 = 0, rx1 = w - 1;
        while (rx0 <= rx1 && !r[rx0]) rx0++;
        if (rx0 > rx1) continue;
        while (rx1 > rx0 && !r[rx1]) rx1--;
        if (rx0 < x0) x0 = rx0;
        if (rx1 > x1) x1 = rx1;
        if (row < y0) y0 = row;
        y1 = row;
    }
    *ox0 = x0, *oy0 = y0, *ox1 = x1, *oy1 = y1;
}

static void draw_black_margins(SDL_FRect d) {
    if (d.x > 0.0f) vita_gxm_draw_rect(0.0f, 0.0f, d.x, (float)VITA_SCREEN_H, 0.0f, 0.0f, 0.0f, 1.0f);
    float rx = d.x + d.w;
    if (rx < (float)VITA_SCREEN_W) vita_gxm_draw_rect(rx, 0.0f, (float)VITA_SCREEN_W - rx, (float)VITA_SCREEN_H, 0.0f, 0.0f, 0.0f, 1.0f);
    if (d.y > 0.0f) vita_gxm_draw_rect(d.x, 0.0f, d.w, d.y, 0.0f, 0.0f, 0.0f, 1.0f);
    float by = d.y + d.h;
    if (by < (float)VITA_SCREEN_H) vita_gxm_draw_rect(d.x, by, d.w, (float)VITA_SCREEN_H - by, 0.0f, 0.0f, 0.0f, 1.0f);
}

/* Keep one transparent texel for linear filtering and align transfers to 16 bytes. */
static int ui_upload_left(int x) { return x > 0 ? (x - 1) & ~7 : 0; }

static void draw_vita_ui_bbox(float ox, float oy, float kx, float ky, int x, int y, int cw, int ch,
                              int bx, int by, int bw, int bh, int draw_filter) {
    if (!ui_on || bw <= 0 || bh <= 0) return;
    float src_x = 0.0f, src_y = 0.0f, src_w = 0.0f, src_h = 0.0f;
    float dst_x = 0.0f, dst_y = 0.0f, dst_w = 0.0f, dst_h = 0.0f;
    if (main_crop_y) {
        src_x = 0.0f, src_y = 0.0f, src_w = (float)cw, src_h = (float)ch;
        dst_x = ox + (float)x * kx, dst_y = oy + (float)y * ky, dst_w = (float)cw * kx, dst_h = (float)ch * ky;
    } else if (SETTING(SET_ZOOM_UI)) {
        float columns = (float)cw * SCREEN_H / (float)ch;
        src_x = ((float)main_w - columns) * 0.5f, src_y = 0.0f, src_w = columns, src_h = (float)SCREEN_H;
        dst_x = ox + (float)x * kx, dst_y = oy + (float)y * ky, dst_w = (float)cw * kx, dst_h = (float)ch * ky;
    } else if (ui_tall()) {
        src_x = 0.0f, src_y = 0.0f, src_w = (float)cw, src_h = (float)ch;
        dst_x = ox + (float)x * kx, dst_y = oy + (float)y * ky, dst_w = (float)cw * kx, dst_h = (float)ch * ky;
    } else {
        float top = (float)(ch - SCREEN_H) * 0.5f;
        src_x = 0.0f, src_y = 0.0f, src_w = (float)cw, src_h = (float)SCREEN_H;
        dst_x = ox + (float)x * kx, dst_y = oy + ((float)y + top) * ky, dst_w = (float)cw * kx, dst_h = (float)SCREEN_H * ky;
    }
    float ix0 = SDL_max(src_x, (float)bx), iy0 = SDL_max(src_y, (float)by);
    float ix1 = SDL_min(src_x + src_w, (float)(bx + bw)), iy1 = SDL_min(src_y + src_h, (float)(by + bh));
    if (ix1 <= ix0 || iy1 <= iy0) return;
    float dx = dst_x + (ix0 - src_x) * (dst_w / src_w);
    float dy = dst_y + (iy0 - src_y) * (dst_h / src_h);
    float dw = (ix1 - ix0) * (dst_w / src_w);
    float dh = (iy1 - iy0) * (dst_h / src_h);
    vita_gxm_draw_plane(VITA_TEX_UI, ix0 - (float)ui_upload_left(bx), iy0 - (float)by, ix1 - ix0, iy1 - iy0, dx, dy, dw, dh, 1, draw_filter);
}

static void draw_vita_world_layers(float ox, float oy, float kx, float ky, int cw, int ch,
                                   int draw_filter, int ux, int uy, int uw, int uh) {
    for (int screen = 0; screen < 2; screen++) {
        int x, y;
        if (!screen_slot(&primary, screen, &x, &y)) continue;
        int use_main = (screen == 0 && main_shown(&primary));
        int slot = (screen == 1) ? VITA_TEX_BOTTOM : VITA_TEX_MAIN;
        int w = use_main ? main_w : SCREEN_W;
        int h = use_main ? ch : SCREEN_H;
        vita_gxm_draw_plane(slot, 0.0f, 0.0f, (float)w, (float)h,
                            ox + (float)x * kx, oy + (float)y * ky,
                            (float)w * kx, (float)h * ky, 0, draw_filter);
        if (use_main) {
            draw_vita_ui_bbox(ox, oy, kx, ky, x, y, cw, ch, ux, uy, uw, uh, draw_filter);
            if (bui_on) {
                float dx = ox + x * kx, dy = oy + y * ky, dw = cw * kx;
                /* Keep the original quad for fractional scaling and small gaps.
                 * For integer scaling leave a transparent guard row on both sides. */
                if (battle_gap_end - battle_gap_start >= bui_h / 5 && bui_h == ch &&
                    ky >= 1.0f && ky == SDL_floorf(ky)) {
                    int top = battle_gap_start + 1, bottom = battle_gap_end - 1;
                    if (battle_gap_start)
                        vita_gxm_draw_plane(VITA_TEX_OVERLAY, 0, 0, bui_w, top,
                                            dx, dy, dw, top * ky, 1, draw_filter);
                    if (battle_gap_end < bui_h)
                        vita_gxm_draw_plane(VITA_TEX_OVERLAY, 0, bottom, bui_w, bui_h - bottom,
                                            dx, dy + bottom * ky, dw, (bui_h - bottom) * ky, 1, draw_filter);
                } else {
                    vita_gxm_draw_plane(VITA_TEX_OVERLAY, 0, 0, bui_w, bui_h, dx, dy, dw, ch * ky, 1, draw_filter);
                }
            }
        }
    }
    if (minimap_shown(&primary)) {
        float mm_n = (main_shown(&primary) && !main_crop_y) ? (ky * (float)ch / (float)SCREEN_H) : ky;
        draw_minimap_vita(ox, oy, mm_n);
    }
}

int display_init(void) {
    snprintf(ini_path, sizeof ini_path, "%seggoftime.ini", rt_data_dir());
    load_settings();
    video_set_frameskip(1); /* Auto frameskip on heavy PPU scenes */
    vita_vsync_ok = 1;
    se_init();
    list_steam_languages();
    if (!vita_gxm_init()) {
        rt_log("vita_gxm_init failed");
        return 0;
    }
    rt_log("vita display: direct SceGxm 960x544 vsync=1 frameskip=auto");
    log_layout();
    return 1;
}

void display_frame_vita(const VitaFrameView *view, int new_frame) {
    static uint64_t last_present_start_ns;
    static uint32_t *vita_bottom_abgr;
    static int ui_bx, ui_by, ui_bw, ui_bh;
    uint64_t upload_us = 0;
    if (!view) return;

    if (new_frame && current_frame_gen == synthetic_frame_gen) {
        current_frame_gen++;
        synthetic_frame_gen = current_frame_gen;
    }

    int pp = pixel_perfect_mode();
    int menu180 = menu_180_mode();
    int asked_margin = SDL_min(wide_margin(), WIDE_MARGIN_MAX);
    int asked_zoom_rows = 0, asked_zoom_margin = 0;
    video_set_wide_margin(asked_margin);
    zoom_view(&asked_zoom_rows, &asked_zoom_margin);
    video_set_zoom(asked_zoom_rows, asked_zoom_margin);
    video_set_fill_sides(SETTING(SET_FILL));
    video_set_frameskip(1);
    video_set_steam_edges(0);
    video_set_track_bottom(SETTING(SET_MINIMAP) && minimap_allowed(&primary));
    int sx, sy;
    video_set_bottom_shown(screen_slot(&primary, 1, &sx, &sy));
    video_set_camera_smoothing(0);
    video_set_ui_edges(ui_tall());
    video_set_ui_crop180(pp);
    video_set_menu_180(menu180);

    main_w = view->main_w > 0 ? view->main_w : SCREEN_W;
    main_h = view->main_h > 0 ? view->main_h : SCREEN_H;
    main_crop_y = (pp && main_w == 320 && main_h == SCREEN_H) ? 6 : 0;
    ui_on = view->ui_on && view->ui != NULL;

    if (new_frame || reupload) {
        uint64_t up_t0 = __builtin_expect(vita_prof_active, 0) ? SDL_GetTicksNS() : 0u;
        int shown[3] = {0};
        for (int screen = 0, tx, ty; screen < 2; screen++) {
            if (!screen_slot(&primary, screen, &tx, &ty)) continue;
            int tex = (screen == 0 && main_shown(&primary)) ? 2 : screen;
            shown[tex] = 1;
        }
        int color = SETTING(SET_COLOR);
        int main_tex_idx = shown[2] ? 2 : (shown[0] ? 0 : -1);
        if (main_tex_idx >= 0) {
            const uint16_t *src = (main_tex_idx == 2) ? view->main : view->top;
            int w = (main_tex_idx == 2) ? main_w : SCREEN_W;
            int crop_y = (main_tex_idx == 2) ? main_crop_y : 0;
            int h = (main_tex_idx == 2) ? (main_h - 2 * crop_y) : SCREEN_H;
            int src_stride = (main_tex_idx == 2)
                                 ? (view->main_stride > 0 ? view->main_stride : main_w)
                                 : SCREEN_W;
            int need = !primary.plane_visible[main_tex_idx] || reupload ||
                       primary.uploaded_gen[main_tex_idx] != current_frame_gen ||
                       primary.uploaded_w[main_tex_idx] != w ||
                       primary.uploaded_h[main_tex_idx] != h ||
                       primary.uploaded_color[main_tex_idx] != color ||
                       primary.uploaded_ren_gen[main_tex_idx] != renderer_gen;
            primary.plane_visible[main_tex_idx] = 1;
            if (need && src) {
                vita_gxm_upload_u1555_strided(VITA_TEX_MAIN, src + (size_t)crop_y * (size_t)src_stride, w, h,
                                              src_stride, color);
                primary.uploaded_gen[main_tex_idx] = current_frame_gen;
                primary.uploaded_w[main_tex_idx] = w;
                primary.uploaded_h[main_tex_idx] = h;
                primary.uploaded_color[main_tex_idx] = color;
                primary.uploaded_ren_gen[main_tex_idx] = renderer_gen;
                vita_prof_record_upload(main_tex_idx, (uint64_t)w * (uint64_t)h * 2u);
            }
        } else {
            primary.plane_visible[0] = 0;
            primary.plane_visible[2] = 0;
        }

        if (shown[1] && view->bottom) {
            int need = !primary.plane_visible[1] || reupload ||
                       primary.uploaded_gen[1] != current_frame_gen ||
                       primary.uploaded_color[1] != color ||
                       primary.uploaded_ren_gen[1] != renderer_gen;
            primary.plane_visible[1] = 1;
            if (need) {
                vita_gxm_upload_u1555(VITA_TEX_BOTTOM, view->bottom, SCREEN_W, SCREEN_H, color);
                primary.uploaded_gen[1] = current_frame_gen;
                primary.uploaded_w[1] = SCREEN_W;
                primary.uploaded_h[1] = SCREEN_H;
                primary.uploaded_color[1] = color;
                primary.uploaded_ren_gen[1] = renderer_gen;
                vita_prof_record_upload(VITA_PLANE_BOTTOM, (uint64_t)SCREEN_W * (uint64_t)SCREEN_H * 2u);
            }
        } else {
            primary.plane_visible[1] = 0;
        }

        if (minimap_shown(&primary) && upload_minimap()) {
            vita_prof_record_upload(VITA_PLANE_MINIMAP, (uint64_t)SS_MAP_W * (uint64_t)SS_MAP_H * 2u);
        }

        if (ui_on && shown[2]) {
            int uh = main_crop_y ? (SCREEN_H - 2 * main_crop_y) : (view->ui_h > 0 ? view->ui_h : (ui_tall() ? main_h : SCREEN_H));
            int need = !primary.plane_visible[5] || reupload ||
                       primary.uploaded_gen[5] != current_frame_gen ||
                       primary.uploaded_w[5] != main_w ||
                       primary.uploaded_h[5] != uh ||
                       primary.uploaded_color[5] != color ||
                       primary.uploaded_ren_gen[5] != renderer_gen;
            primary.plane_visible[5] = 1;
            if (need) {
                int x0, y0, x1, y1;
                const uint16_t *ui_base = view->ui + (size_t)main_crop_y * (size_t)main_w;
                vita_find_ui_bbox(ui_base, main_w, uh, &x0, &y0, &x1, &y1);
                if (x1 >= x0 && y1 >= y0) {
                    ui_bx = x0, ui_by = y0, ui_bw = x1 - x0 + 1, ui_bh = y1 - y0 + 1;
                    int left = ui_upload_left(x0);
                    int span = SDL_min(main_w, (x1 + 2 + 7) & ~7) - left;
                    vita_gxm_upload_u1555_strided(VITA_TEX_UI, ui_base + (size_t)y0 * main_w + left,
                                                   span, ui_bh, main_w, color);
                    vita_prof_record_upload(VITA_PLANE_UI, (uint64_t)span * (uint64_t)ui_bh * 2u);
                } else {
                    ui_bw = ui_bh = 0;
                }
                primary.uploaded_gen[5] = current_frame_gen;
                primary.uploaded_w[5] = main_w;
                primary.uploaded_h[5] = uh;
                primary.uploaded_color[5] = color;
                primary.uploaded_ren_gen[5] = renderer_gen;
            }
        } else {
            primary.plane_visible[5] = 0;
            ui_bw = ui_bh = 0;
        }

        if (!sysmenu_is_open() && ss_battle_ui_wanted() && main_shown(&primary) && view->bottom) {
            if (!vita_bottom_abgr) vita_bottom_abgr = SDL_malloc((size_t)SCREEN_W * SCREEN_H * sizeof(uint32_t));
            if (vita_bottom_abgr) {
                battle_expand_bottom(vita_bottom_abgr, view->bottom);
                battle_ui_frame(vita_bottom_abgr);
            }
        } else {
            if (vita_bottom_abgr) {
                SDL_free(vita_bottom_abgr);
                vita_bottom_abgr = NULL;
            }
            battle_ui_frame(NULL);
        }
        reupload = 0;
        if (up_t0) upload_us = (SDL_GetTicksNS() - up_t0) / 1000u;
    }

    int cw, ch;
    content_size(&primary, &cw, &ch);
    SDL_FRect dest = dest_rect(&primary);
    int filter_set = SETTING(SET_FILTER);
    int vfilter = (filter_set == FILTER_PIXEL) ? VITA_FILTER_PIXEL
                  : (filter_set == FILTER_SHARP) ? VITA_FILTER_SHARP
                  : VITA_FILTER_BILINEAR;

    const int do_prof = __builtin_expect(vita_prof_active, 0);
    uint64_t pres_t0 = do_prof ? SDL_GetTicksNS() : 0u;
    uint64_t interval_us = (do_prof && last_present_start_ns) ? (pres_t0 - last_present_start_ns) / 1000u : 0u;
    if (do_prof) last_present_start_ns = pres_t0;

    float kx = dest.w / (float)cw, ky = dest.h / (float)ch;
    int exact_int = (SDL_fabsf(kx - SDL_roundf(kx)) < 0.001f) &&
                    (SDL_fabsf(ky - SDL_roundf(ky)) < 0.001f) &&
                    (kx >= 1.0f && ky >= 1.0f);
    int use_sharp = !exact_int && (vfilter == VITA_FILTER_SHARP) && vita_gxm_begin_offscreen(cw * 2, ch * 2);
    if (use_sharp) {
        draw_vita_world_layers(0.0f, 0.0f, 2.0f, 2.0f, cw, ch, VITA_FILTER_PIXEL, ui_bx, ui_by, ui_bw, ui_bh);
        vita_gxm_end_offscreen();
        vita_gxm_begin_frame(1);
        draw_black_margins(dest);
        vita_gxm_draw_offscreen(dest.x, dest.y, dest.w, dest.h);
    } else {
        int draw_f = (vfilter == VITA_FILTER_BILINEAR) ? VITA_FILTER_BILINEAR : VITA_FILTER_PIXEL;
        vita_gxm_begin_frame(1);
        draw_black_margins(dest);
        draw_vita_world_layers(dest.x, dest.y, kx, ky, cw, ch, draw_f, ui_bx, ui_by, ui_bw, ui_bh);
    }

    SDL_FRect m;
    if (tm_on && menu_rect(&primary, &m)) {
        int menu_f = (vfilter == VITA_FILTER_BILINEAR) ? VITA_FILTER_BILINEAR : VITA_FILTER_PIXEL;
        vita_gxm_draw_plane(VITA_TEX_OVERLAY, 0.0f, 0.0f, (float)bui_w, (float)bui_h, m.x, m.y, m.w, m.h, 1, menu_f);
    }
    if (vita_diag_odd_px) {
        if (vita_diag_odd_ren_gen != renderer_gen) {
            vita_gxm_upload_abgr8888(VITA_TEX_HUD_POPUP, vita_diag_odd_px, vita_diag_odd_w, vita_diag_odd_h, vita_diag_odd_w * 4);
            vita_diag_odd_ren_gen = renderer_gen;
        }
        vita_gxm_draw_plane(VITA_TEX_HUD_POPUP, 0.0f, 0.0f, (float)vita_diag_odd_w, (float)vita_diag_odd_h,
                            (float)VITA_SCREEN_W - 16.0f - (float)vita_diag_odd_w * 4.0f, 16.0f,
                            (float)vita_diag_odd_w * 4.0f, (float)vita_diag_odd_h * 4.0f, 1, VITA_FILTER_PIXEL);
    }
    draw_code_hint();
    draw_message();
    draw_popup();
    vita_gxm_end_frame();
    if (vita_capture_path[0]) {
        uint32_t *cap = SDL_malloc((size_t)VITA_SCREEN_W * VITA_SCREEN_H * 4u);
        if (cap) {
            vita_gxm_read_front_pixels(cap, VITA_SCREEN_W * 4);
            uint32_t non_black = 0, hash = 2166136261u;
            for (int i = 0; i < VITA_SCREEN_W * VITA_SCREEN_H; i++) {
                if (cap[i] & 0x00FFFFFFu) non_black++;
                hash = (hash ^ cap[i]) * 16777619u;
            }
            SDL_Surface *s = SDL_CreateSurfaceFrom(VITA_SCREEN_W, VITA_SCREEN_H, SDL_PIXELFORMAT_ABGR8888, cap, VITA_SCREEN_W * 4);
            bool saved = s && SDL_SaveBMP(s, vita_capture_path);
            if (s) SDL_DestroySurface(s);
            SDL_free(cap);
            rt_log("vita_gxm capture: %s saved=%d non_black=%u/%u hash=0x%08x",
                   vita_capture_path, saved ? 1 : 0, non_black, (unsigned)(VITA_SCREEN_W * VITA_SCREEN_H), hash);
        }
        vita_capture_path[0] = '\0';
    }
    if (do_prof) {
        uint64_t pres_us = (SDL_GetTicksNS() - pres_t0) / 1000u;
        vita_prof_record_frame(new_frame, interval_us, pres_us, upload_us, 0);
    }
}

void display_frame_rgb32(const uint32_t *const screens[3], const uint32_t *ui, int width, int height, int new_frame) {
    static uint16_t *bridge_top, *bridge_bot, *bridge_main, *bridge_ui;
    if (!bridge_top) {
        bridge_top = SDL_malloc((size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
        bridge_bot = SDL_malloc((size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t));
        bridge_main = SDL_malloc((size_t)VIDEO_LINE_MAX * VIDEO_ROWS_MAX * sizeof(uint16_t));
        bridge_ui = SDL_malloc((size_t)VIDEO_LINE_MAX * VIDEO_ROWS_MAX * sizeof(uint16_t));
    }
    int mw = SDL_clamp(width, SCREEN_W, VIDEO_LINE_MAX);
    int mh = SDL_clamp(height, SCREEN_H, VIDEO_ROWS_MAX);
    if (bridge_top && screens[0]) {
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++) bridge_top[i] = egg_abgr_to_px(screens[0][i]);
    }
    if (bridge_bot && screens[1]) {
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++) bridge_bot[i] = egg_abgr_to_px(screens[1][i]);
    }
    if (bridge_main && screens[2]) {
        for (int i = 0; i < mw * mh; i++) bridge_main[i] = egg_abgr_to_px(screens[2][i]);
    }
    if (bridge_ui && ui) {
        for (int i = 0; i < mw * mh; i++) {
            uint32_t c = ui[i];
            bridge_ui[i] = (c >> 24) >= 0x80u ? egg_abgr_to_px(c) : 0u;
        }
    }
    if (new_frame) {
        current_frame_gen++;
        synthetic_frame_gen = current_frame_gen;
        reupload = 1;
    }
    VitaFrameView fv = {
        .top = bridge_top, .bottom = bridge_bot, .main = bridge_main, .ui = ui ? bridge_ui : NULL,
        .main_w = mw, .main_h = mh, .ui_on = ui != NULL, .ui_h = mh, .serial = current_frame_gen
    };
    display_frame_vita(&fv, new_frame);
}

/* ---- settings API ---- */

const char *display_setting_title(int id) { return settings[id].title; }
static int is_language(int id) { return id == SET_LANGUAGE || id == SET_LANGUAGE_JP; }
static int steam_languages(void) { return se_available() ? se_language_count() : 0; }

int display_setting_count(int id) { return settings[id].count + (is_language(id) ? steam_languages() : 0); }

int display_setting_get(int id) {
    if (is_language(id) && *display_steam_text_language()) return settings[id].count + steam_lang_idx;
    return settings[id].value;
}

int display_main_only(void) { return main_shown(&primary); }

int display_setting_shown(int id) {
    switch (id) {
    case SET_LANGUAGE: return !RT_JAPAN;
    case SET_LANGUAGE_JP: return RT_JAPAN;
    case SET_UI_LANGUAGE: return 1;
    case SET_LAYOUT: return 1;
    case SET_ASPECT: return SETTING(SET_LAYOUT) == LAYOUT_TOP;
    case SET_ZOOM: return SETTING(SET_LAYOUT) == LAYOUT_TOP;
    case SET_ZOOM_UI: return SETTING(SET_LAYOUT) == LAYOUT_TOP && SETTING(SET_ZOOM) != 0;
    case SET_FILL: return SETTING(SET_LAYOUT) == LAYOUT_TOP && (SETTING(SET_ASPECT) != ASPECT_ORIGINAL || SETTING(SET_ZOOM));
    case SET_MINIMAP: return minimap_allowed(&primary);
    case SET_MINIMAP_SIZE:
    case SET_MINIMAP_BG: return SETTING(SET_MINIMAP) && minimap_allowed(&primary);
    case SET_FILTER:
    case SET_COLOR: return 1;
    case SET_FF_MUSIC:
    case SET_FF_SOUND: return controls_pad_input(CTL_FAST_FORWARD) >= 0;
    default: return 1;
    }
}

const char *display_steam_text_language(void) {
    int n = se_available() && steam_text_on ? se_language_count() : 0;
    return n ? se_language(steam_lang_idx >= 0 && steam_lang_idx < n ? steam_lang_idx : 0) : "";
}

int display_ui_language(void) {
    int u = SETTING(SET_UI_LANGUAGE);
    if (u > 0 && u < (int)SDL_arraysize(ui_language_ids)) return ui_language_ids[u];
    int l = ui_language_of(display_steam_text_language());
    return l >= 0 ? l : display_language();
}

int display_language(void) {
    if (RT_JAPAN) return SETTING(SET_LANGUAGE_JP) == LANGUAGE_JP_ENGLISH ? LANGUAGE_ID_ENGLISH : LANGUAGE_ID_JAPANESE;
    const char *st = display_steam_text_language();
    if (st && *st) return !SDL_strcmp(st, "fr") ? LANGUAGE_ID_FRENCH : LANGUAGE_ID_ENGLISH;
    return SETTING(SET_LANGUAGE) == LANGUAGE_FRENCH ? LANGUAGE_ID_FRENCH : LANGUAGE_ID_ENGLISH;
}

const char *display_setting_label(int id, int v) {
    if (is_language(id) && v >= settings[id].count) {
        static char buf[64];
        snprintf(buf, sizeof buf, "%s (Steam)", ui_language_name(se_language(v - settings[id].count)));
        return buf;
    }
    return settings[id].labels[v];
}

void display_setting_set(int id, int v) {
    if (is_language(id)) {
        steam_text_on = v >= settings[id].count;
        if (steam_text_on) {
            int si = v - settings[id].count;
            steam_lang_idx = si;
            const char *code = se_language(si);
            if (code) snprintf(saved_steam_lang, sizeof saved_steam_lang, "%s", code);
            if (!RT_JAPAN) {
                settings[SET_LANGUAGE].value = (code && !SDL_strcmp(code, "fr")) ? LANGUAGE_FRENCH : LANGUAGE_ENGLISH;
            }
        } else {
            settings[id].value = v;
        }
        save_settings();
        return;
    }
    settings[id].value = v;
    switch (id) {
    case SET_LAYOUT:
        log_layout();
        reupload = 1;
        break;
    case SET_FILTER:
    case SET_COLOR:
        reupload = 1;
        break;
    default: break;
    }
    save_settings();
}

/* ---- touch & coordinate mapping ---- */

int display_screen_point(float wx, float wy, int screen, int *x, int *y) {
    int cw, ch, sx, sy;
    if (!screen_slot(&primary, screen, &sx, &sy)) return 0;
    content_size(&primary, &cw, &ch);
    SDL_FRect d = dest_rect(&primary);
    float ux = 0, uy = 0;
    if (!vita_unproject(d, (SDL_FRect){0, 0, (float)cw, (float)ch}, wx, wy, &ux, &uy)) return 0;
    float cx = ux - sx, cy = uy - sy;
    if (screen == 0 && main_shown(&primary)) {
        if (main_w == 320 && main_h == 180) {
            if (cx < 0 || cy < 0 || cx >= 320 || cy >= 180) return 0;
            *x = (int)cx, *y = (int)cy;
            return 1;
        }
        cx -= (float)(cw - SCREEN_W) / 2.0f;
        cy += main_crop_y ? (float)main_crop_y : -(float)(ch - SCREEN_H) / 2.0f;
    }
    if (cx < 0 || cy < 0 || cx >= SCREEN_W || cy >= SCREEN_H) return 0;
    *x = (int)cx, *y = (int)cy;
    return 1;
}

int display_window_point(int screen, int x, int y, float *wx, float *wy) {
    int cw, ch, sx, sy;
    if (!screen_slot(&primary, screen, &sx, &sy)) return 0;
    content_size(&primary, &cw, &ch);
    SDL_FRect d = dest_rect(&primary);
    float fx = (float)(x + sx) + 0.5f, fy = (float)(y + sy) + 0.5f;
    if (screen == 0 && main_shown(&primary) && main_crop_y) {
        fx += (float)(cw - SCREEN_W) * 0.5f;
        fy -= (float)main_crop_y;
    }
    if (wx) *wx = d.x + fx * d.w / cw;
    if (wy) *wy = d.y + fy * d.h / ch;
    return 1;
}

int display_touch(float wx, float wy, int *x, int *y) { return display_screen_point(wx, wy, 1, x, y); }
int display_battle_ui_shown(void) { return bui_on; }
int display_battle_state(void) { return bui_on ? (int)bui_state : BUI_NONE; }

int display_battle_lit_at(int bx, int by) {
    BuiButton b[48];
    int n = bui_on ? battle_ui_buttons(bui_bottom, b, 48) : 0;
    for (int i = 0; i < n; i++)
        if (b[i].lit && bx >= b[i].x && bx < b[i].x + b[i].w && by >= b[i].y && by < b[i].y + b[i].h) return 1;
    return 0;
}

int display_battle_tap(float wx, float wy, int *bx, int *by, int *lit, float *row) {
    int cw, ch, sx, sy;
    if (!bui_on || !screen_slot(&primary, 0, &sx, &sy)) return BUI_HIT_NONE;
    content_size(&primary, &cw, &ch);
    SDL_FRect d = dest_rect(&primary);
    float ux = 0, uy = 0;
    if (!vita_unproject(d, (SDL_FRect){0, 0, (float)cw, (float)ch}, wx, wy, &ux, &uy)) return BUI_HIT_NONE;
    float cx = ux - sx, cy = uy - sy;
    int lx = (int)SDL_floorf(cx * bui_w / cw), ly = (int)SDL_floorf(cy * bui_h / ch);
    *row = cy * bui_h / ch;
    for (int i = 0; i < bui_n; i++) {
        const BuiHit *h = &bui_hits[i];
        if (lx < h->x0 || lx >= h->x1 || ly < h->y0 || ly >= h->y1) continue;
        *bx = h->bx, *by = h->by, *lit = h->lit;
        return h->action;
    }
    return BUI_HIT_NONE;
}

int display_menu_point(float wx, float wy, int *lx, float *ly) {
    SDL_FRect m;
    if (!tm_on || !menu_rect(&primary, &m)) return 0;
    float ux = 0, uy = 0;
    if (!vita_unproject(m, (SDL_FRect){0, 0, (float)bui_w, (float)bui_h}, wx, wy, &ux, &uy)) return 0;
    *lx = (int)SDL_floorf(ux), *ly = uy;
    return 1;
}

int display_battle_layer_point(int lx, int ly, float *wx, float *wy) {
    int cw, ch, sx, sy, rw, rh;
    SDL_FRect m;
    if (tm_on && menu_rect(&primary, &m)) {
        if (wx) *wx = m.x + (lx + 0.5f) * m.w / bui_w;
        if (wy) *wy = m.y + (ly + 0.5f) * m.h / bui_h;
        return 1;
    }
    if (!bui_on || !layer_rect(&primary, &sx, &sy, &rw, &rh)) return 0;
    content_size(&primary, &cw, &ch);
    SDL_FRect d = dest_rect(&primary);
    float cx = (lx + 0.5f) * rw / bui_w + sx, cy = (ly + 0.5f) * rh / bui_h + sy;
    if (wx) *wx = d.x + cx * d.w / cw;
    if (wy) *wy = d.y + cy * d.h / ch;
    return 1;
}

void display_capture(const char *path) { snprintf(vita_capture_path, sizeof vita_capture_path, "%s", path ? path : ""); }
void display_set_frame_gen(uint64_t gen) { current_frame_gen = gen; }
void display_invalidate_all(void) { renderer_gen++, reupload = 1; }
int display_vita_vsync_active(void) { return vita_vsync_ok; }

int display_overlay_active(void) {
    Uint64 now = SDL_GetTicks();
    return (message[0] && now < message_until) || (popup_w && now < popup_until) ||
           vita_capture_path[0] != 0 || vita_diag_odd_px != NULL;
}

void display_run_vita_diag(void) {
    enum { DIAG_W = 340, DIAG_H = 192, ODD_W = 19, ODD_H = 17 };
    uint32_t *base = SDL_calloc(DIAG_W * DIAG_H, 4);
    uint32_t *alpha = SDL_calloc(DIAG_W * DIAG_H, 4);
    uint32_t *odd = SDL_calloc(ODD_W * ODD_H, 4);
    uint32_t *blank = SDL_calloc(SCREEN_W * SCREEN_H, 4);
    if (!base || !alpha || !odd || !blank) {
        SDL_free(base), SDL_free(alpha), SDL_free(odd), SDL_free(blank);
        return;
    }
    for (int y = 0; y < DIAG_H; y++) {
        for (int x = 0; x < DIAG_W; x++) {
            uint32_t c;
            if (x == 0 || y == 0 || x == DIAG_W - 1 || y == DIAG_H - 1) c = 0xFFFFFFFFu;
            else if (x < DIAG_W / 4) c = 0xFF0000FFu;
            else if (x < DIAG_W / 2) c = 0xFF00FF00u;
            else if (x < 3 * DIAG_W / 4) c = 0xFFFF0000u;
            else {
                uint8_t g = (uint8_t)(y * 255 / (DIAG_H - 1));
                c = 0xFF000000u | ((uint32_t)g << 16) | ((uint32_t)g << 8) | g;
            }
            base[y * DIAG_W + x] = c;
            if (y >= 48 && y < 144 && x >= 40 && x < DIAG_W - 40) {
                uint8_t a = (x == 40 || y == 48 || x == DIAG_W - 41 || y == 143) ? 0xFFu : 0x80u;
                alpha[y * DIAG_W + x] = ((uint32_t)a << 24) | 0x00FFFF00u;
            }
        }
    }
    for (int y = 0; y < ODD_H; y++) {
        for (int x = 0; x < ODD_W; x++) {
            if (x == 0 || y == 0 || x == ODD_W - 1 || y == ODD_H - 1) odd[y * ODD_W + x] = 0xFFFF00FFu;
            else odd[y * ODD_W + x] = ((x ^ y) & 1) ? 0xFFFFFFFFu : 0xFF202020u;
        }
    }
    vita_diag_odd_px = odd, vita_diag_odd_w = ODD_W, vita_diag_odd_h = ODD_H, vita_diag_odd_ren_gen = 0;
    const uint32_t *const screens[3] = {blank, blank, base};
    int old_zoom_ui = SETTING(SET_ZOOM_UI);
    SETTING(SET_ZOOM_UI) = 0;
    display_message("Vita Diag: ABGR / Alpha / 1px / 19x17", 2000);
    for (int f = 0; f < 120; f++) {
        SDL_Event e;
        int stop = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) stop = 1;
        }
        SceCtrlData pad;
        if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0 && pad.buttons) stop = 1;
        display_set_frame_gen((uint64_t)(f + 1));
        display_frame_rgb32(screens, alpha, DIAG_W, DIAG_H, f == 0);
        if (stop) break;
    }
    SETTING(SET_ZOOM_UI) = old_zoom_ui;
    vita_diag_odd_px = NULL, vita_diag_odd_w = 0, vita_diag_odd_h = 0;
    display_invalidate_all();
    SDL_free(base), SDL_free(alpha), SDL_free(odd), SDL_free(blank);
}
