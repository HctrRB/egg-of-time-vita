/* Direct SceGxm presenter for PlayStation Vita (zero SDL_Renderer CDRAM overhead). */
#pragma once

#ifdef EGG_VITA

#include <stdint.h>

#define VITA_SCREEN_W 960
#define VITA_SCREEN_H 544

enum {
    VITA_FILTER_PIXEL = 0,
    VITA_FILTER_SHARP = 1,
    VITA_FILTER_BILINEAR = 2
};

enum {
    VITA_TEX_MAIN = 0,
    VITA_TEX_BOTTOM = 1,
    VITA_TEX_UI = 2,
    VITA_TEX_MINIMAP = 3,
    VITA_TEX_OVERLAY = 4,
    VITA_TEX_HUD_MSG = 5,
    VITA_TEX_HUD_POPUP = 6,
    VITA_TEX_HUD_HINT = 7,
    VITA_TEX_COUNT = 8
};

int vita_gxm_init(void);
void vita_gxm_shutdown(void);

void vita_gxm_upload_u1555(int slot, const uint16_t *src, int w, int h, int col_set);
void vita_gxm_upload_u1555_strided(int slot, const uint16_t *src, int w, int h, int src_stride_px, int col_set);
void vita_gxm_upload_abgr8888(int slot, const uint32_t *src, int w, int h, int src_pitch_bytes);

int vita_gxm_begin_offscreen(int w, int h);
void vita_gxm_end_offscreen(void);
void vita_gxm_draw_offscreen(float dx, float dy, float dw, float dh);

void vita_gxm_begin_frame(int vsync);
void vita_gxm_draw_rect(float x, float y, float w, float h, float r, float g, float b, float a);
void vita_gxm_draw_plane(int slot, float sx, float sy, float sw, float sh,
                         float dx, float dy, float dw, float dh,
                         int blend, int filter_mode);
void vita_gxm_end_frame(void);

void vita_gxm_read_front_pixels(uint32_t *dst_abgr, int dst_pitch_bytes);

#endif /* EGG_VITA */
