/* PlayStation Vita SceGxm presentation and display settings (display.c). Host thread only. */
#pragma once

#include <stdint.h>

#include "video.h"

int display_init(void); /* loads settings, probes translations resources.bin, initializes SceGxm; 0 on failure */

/* Presents a 16-bit frame directly through SceGxm (zero-copy streaming planes). */
void display_frame_vita(const VitaFrameView *view, int new_frame);
/* Presents 32-bit startup/choice/diagnostic screens through SceGxm. */
void display_frame_rgb32(const uint32_t *const screens[3], const uint32_t *ui, int width, int height, int new_frame);

/* Screen and touch coordinate mapping in 960x544 native Vita coordinates. */
int display_screen_point(float wx, float wy, int screen, int *x, int *y);
int display_window_point(int screen, int x, int y, float *wx, float *wy);
int display_touch(float wx, float wy, int *x, int *y);

/* One-screen DS-mode battle UI (battle_ui.c) and touch System Settings (touch_menu.c). */
int display_battle_ui_shown(void);
int display_battle_tap(float wx, float wy, int *bx, int *by, int *lit, float *row);
int display_battle_lit_at(int bx, int by);
int display_battle_state(void);
int display_battle_layer_point(int lx, int ly, float *wx, float *wy);
int display_menu_point(float wx, float wy, int *lx, float *ly);

/* HUD overlays: top-left toast, bottom-center hint, and top-right popup. */
void display_message(const char *text, unsigned ms);
void display_hint(const char *text, unsigned ms);
void display_popup(const uint32_t *image, int size, const char *line1, const char *line2, unsigned ms);
void display_capture(const char *path);

/* PlayStation Vita System Settings enum; values are persisted in ux0:data/eggoftime/eggoftime.ini. */
enum {
    SET_LANGUAGE, SET_LANGUAGE_JP, SET_UI_LANGUAGE,
    SET_LAYOUT, SET_ASPECT, SET_ZOOM, SET_ZOOM_UI, SET_FILL,
    SET_MINIMAP, SET_MINIMAP_SIZE, SET_MINIMAP_BG,
    SET_FILTER, SET_COLOR,
    SET_FF_MUSIC, SET_FF_SOUND,
    SET_SKIP_LOGOS, SET_SKIP_MOVIE,
    SET_CHEAT_EXP, SET_CHEAT_TP, SET_CHEAT_HP, SET_CHEAT_MP, SET_CHEAT_GOLD,
    SET_COUNT
};
#define SET_CHEATS SET_CHEAT_EXP

enum { LANGUAGE_ENGLISH, LANGUAGE_FRENCH };
enum { LANGUAGE_JP_JAPANESE, LANGUAGE_JP_ENGLISH };
enum { MINIMAP_BG_OFF, MINIMAP_BG_PARCHMENT, MINIMAP_BG_SHADOW };
enum { FF_MUSIC_FAST, FF_MUSIC_NORMAL };
enum { FF_SOUND_ALL, FF_SOUND_MUSIC };

int display_language(void);
int display_ui_language(void);
const char *display_steam_text_language(void);
const char *display_setting_title(int id);
int display_setting_count(int id);
int display_setting_get(int id);
int display_setting_shown(int id);
int display_main_only(void);
const char *display_setting_label(int id, int value);
void display_setting_set(int id, int value);

void display_set_frame_gen(uint64_t gen);
void display_invalidate_all(void);
int display_vita_vsync_active(void);
int display_overlay_active(void);
void display_run_vita_diag(void);
