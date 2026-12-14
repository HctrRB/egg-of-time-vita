/* Zero-cost inline stubs for desktop/Android/Steam/dumper modules excluded on PlayStation Vita. */
#pragma once

#ifdef EGG_VITA

#include <stddef.h>
#include <stdint.h>
#include <SDL3/SDL.h>

typedef struct GfxHdTile GfxHdTile;
typedef struct SteamTrack SteamTrack;
typedef struct LaItem LaItem;
typedef struct SeSource SeSource;

/* ---- second_display.c ---- */
static inline int second_display_on(void) { return 0; }
static inline void second_display_submit(const uint32_t *px, int w, int h, int linear, const uint32_t *hd, int k,
                                         SDL_Rect hd_rect, int lcd) {
    (void)px; (void)w; (void)h; (void)linear; (void)hd; (void)k; (void)hd_rect; (void)lcd;
}
static inline int second_display_touch(int *x, int *y) {
    (void)x; (void)y;
    return 0;
}

/* ---- android_files.c ---- */
static inline void android_files_find(char *data_dir, size_t n) {
    if (data_dir && n) data_dir[0] = '\0';
}
static inline void android_files_log(void) {}
static inline int android_storage_screen(uint32_t (*extra_keys)(uint64_t now)) {
    (void)extra_keys;
    return 1;
}
static inline int android_view_rom(char *out, size_t n) {
    if (out && n) out[0] = '\0';
    return 0;
}
static inline void android_set_portrait(int on) { (void)on; }

/* ---- shader.c ---- */
static inline void shader_scan(void) {}
static inline int shader_init(struct SDL_Renderer *ren) {
    (void)ren;
    return 0;
}
static inline int shader_count(void) { return 0; }
static inline const char *shader_key(int i) {
    (void)i;
    return "";
}
static inline const char *shader_label(int i) {
    (void)i;
    return "";
}
static inline int shader_run(int slot, int i, struct SDL_Texture *in, struct SDL_Texture *out, uint64_t frame) {
    (void)slot; (void)i; (void)in; (void)out; (void)frame;
    return 0;
}

/* ---- gfx_mod.c ---- */
static inline void gfxmod_load(void) {}
static inline int gfxmod_hd_scale(void) { return 0; }
static inline uint32_t gfxmod_find(const uint8_t *tile, int bpp8) {
    (void)tile; (void)bpp8;
    return 0;
}
static inline const GfxHdTile *gfxmod_tile(uint32_t n) {
    (void)n;
    return NULL;
}

/* ---- gfx_dump.c ---- */
static inline void gfxdump_start(void) {}
static inline int gfxdump_running(void) { return 0; }
static inline void gfxdump_progress(int *done, int *total, float *share) {
    if (done) *done = 0;
    if (total) *total = 0;
    if (share) *share = 0.0f;
}
static inline int gfxdump_finished(int *images) {
    if (images) *images = 0;
    return 0;
}

/* ---- sound_dump.c ---- */
static inline void sounddump_start(void) {}
static inline float sounddump_effect_loudness(const char *seq) {
    (void)seq;
    return 0.0f;
}
static inline int sounddump_running(void) { return 0; }
static inline void sounddump_progress(int *done, int *total, float *share) {
    if (done) *done = 0;
    if (total) *total = 0;
    if (share) *share = 0.0f;
}
static inline int sounddump_finished(int *files) {
    if (files) *files = 0;
    return 0;
}

/* ---- steam_music.c ---- */
static inline int steam_music_has(const char *seq) {
    (void)seq;
    return 0;
}
static inline int steam_music_get(const char *seq, SteamTrack **out) {
    (void)seq;
    if (out) *out = NULL;
    return -1;
}
static inline void steam_music_release(SteamTrack *t) { (void)t; }
static inline int steam_sound_get(const char *seq, SteamTrack **out) {
    (void)seq;
    if (out) *out = NULL;
    return -1;
}
static inline void steam_music_check(void) {}

/* ---- steam_presence.c ---- */
static inline void sp_start(void) {}
static inline void sp_frame(void) {}

/* ---- local_achievements.c ---- */
static inline void la_init(int (*active)(void)) { (void)active; }
static inline void la_frame(void) {}
static inline void la_state_loaded(void) {}
static inline void la_poll(void) {}
static inline int la_list(const LaItem **items) {
    if (items) *items = NULL;
    return 0;
}
static inline int la_unlocked_count(void) { return 0; }
static inline void la_reset(void) {}

#endif /* EGG_VITA */
