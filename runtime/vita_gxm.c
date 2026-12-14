/* Direct SceGxm presenter for PlayStation Vita:
 * - Static ~9.25 MiB CDRAM budget (3 x 2 MiB display buffers + ~3.25 MiB streaming arena), 0 B depth/stencil
 * - Direct write-combined CDRAM upload to U1U5U5U5_ABGR LINEAR textures (aligned to 8 px)
 * - HSR-friendly opaque primary quad + tight-box alpha overlays
 *
 * Precompiled .gxp shaders below are from SDL3 (src/render/vitagxm/SDL_render_vita_gxm_shaders.h):
 *   Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>
 *   zlib License: provided 'as-is' without express or implied warranty; origin not misrepresented. */
#include "vita_gxm.h"

#ifdef EGG_VITA

#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#include <SDL3/SDL.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/types.h>

#include "rt.h"
#include "video.h"
#include "vita_prof.h"

#define ALIGN_UP(v, a) (((v) + ((a) - 1u)) & ~((a) - 1u))

enum {
    VITA_DISP_BUFFERS = 3,
    VITA_PENDING_SWAPS = 2,
    VITA_RING_SIZE = 64u * 1024u,
    VITA_TEX_MAX_BUFS = 3,
    VITA_TEX_ARENA_ALIGN = 64u,
    VITA_SHARP_MAX_W = 1024,
    VITA_SHARP_MAX_H = 512,
    VITA_SHARP_BUF_BYTES = 2u * 1024u * 1024u,
    VITA_LINEAR_INDICES = 64
};

typedef struct VitaColor {
    float r, g, b, a;
} VitaColor;

typedef struct VitaColorVertex {
    float x, y;
    VitaColor color;
} VitaColorVertex;

typedef struct VitaTexVertex {
    float x, y, u, v;
    VitaColor color;
} VitaTexVertex;

typedef struct VitaDisplayData {
    void *address;
    int wait_vblank;
} VitaDisplayData;

typedef struct VitaTexSlot {
    void *bufs[VITA_TEX_MAX_BUFS];
    SceGxmTexture gxm_tex[VITA_TEX_MAX_BUFS];
    int buf_w[VITA_TEX_MAX_BUFS];
    int buf_h[VITA_TEX_MAX_BUFS];
    uint8_t buf_init[VITA_TEX_MAX_BUFS];
    uint8_t buf_filt[VITA_TEX_MAX_BUFS];
    uint32_t buf_bytes;
    int max_w;
    int max_h;
    int bpp;
    int num_bufs;
    int cur_buf;
    int cur_w;
    int cur_h;
    int aligned_w;
    uint8_t ready;
} VitaTexSlot;

typedef struct VitaGxmMemBlock {
    SceUID uid;
    void *ptr;
    uint32_t size;
    int mapped;
} VitaGxmMemBlock;

/* ---- Precompiled SDL3 Vita GXM shaders (zlib License) ---- */

#define gxm_shader_color_f_size 212
static const unsigned char gxm_shader_color_f[gxm_shader_color_f_size] = {
    0x47, 0x58, 0x50, 0x00, 0x01, 0x05, 0x50, 0x03,
    0xd4, 0x00, 0x00, 0x00, 0x9c, 0xd6, 0x9b, 0xf7,
    0x78, 0x00, 0x5d, 0x31, 0x01, 0x10, 0x18, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xac, 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x78, 0x00, 0x00, 0x00, 0x74, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x6c, 0x00, 0x00, 0x00, 0xc0, 0x3d, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x58, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x50, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x04,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x0f, 0xa0, 0xd0, 0x0e, 0x00, 0x00, 0x00, 0x00,
    0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x07, 0x44, 0xfa, 0x02, 0x80, 0x19, 0xa0,
    0x7e, 0x0d, 0x80, 0x40,
};

#define gxm_shader_color_v_size 368
static const unsigned char gxm_shader_color_v[gxm_shader_color_v_size] = {
    0x47, 0x58, 0x50, 0x00, 0x01, 0x05, 0x50, 0x03,
    0x6d, 0x01, 0x00, 0x00, 0x09, 0xce, 0x4e, 0xc2,
    0xe1, 0xcd, 0x24, 0xbc, 0x00, 0x00, 0x19, 0x00,
    0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00,
    0x08, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x09, 0x00, 0x00, 0x00,
    0x98, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
    0x74, 0x00, 0x00, 0x00, 0x88, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,
    0xb8, 0x00, 0x00, 0x00, 0xc0, 0x3d, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xac, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xac, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x9c, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x94, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x8c, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xf3, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x19, 0x00, 0x09,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x06, 0x43, 0x00, 0x61,
    0x86, 0x81, 0xa2, 0x00, 0x07, 0x53, 0x40, 0x61,
    0x86, 0x81, 0xa2, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x40, 0x01, 0x04, 0xf8, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x44, 0xfa,
    0x80, 0x00, 0x08, 0x83, 0x21, 0x1d, 0x80, 0x38,
    0x00, 0x00, 0xf0, 0x83, 0x20, 0x0d, 0x80, 0x38,
    0x0a, 0x84, 0xb9, 0xff, 0xbc, 0x0d, 0xc0, 0x40,
    0x02, 0x11, 0x45, 0xcf, 0x80, 0x8f, 0xb1, 0x18,
    0x00, 0x11, 0x01, 0xc0, 0x81, 0x81, 0xb1, 0x18,
    0x01, 0xd1, 0x42, 0xc0, 0x81, 0x81, 0xb1, 0x18,
    0x40, 0x00, 0x10, 0x41, 0x09, 0x05, 0x82, 0x38,
    0x00, 0x00, 0x20, 0xa0, 0x00, 0x50, 0x27, 0xfb,
    0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x30, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x2a, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x21, 0x00, 0x00, 0x00, 0x01, 0xe4, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x61, 0x50, 0x6f, 0x73, 0x69, 0x74, 0x69, 0x6f,
    0x6e, 0x00, 0x61, 0x43, 0x6f, 0x6c, 0x6f, 0x72,
    0x00, 0x77, 0x76, 0x70, 0x00, 0x00, 0x00, 0x00,
};

#define gxm_shader_texture_f_size 288
static const unsigned char gxm_shader_texture_f[gxm_shader_texture_f_size] = {
    0x47, 0x58, 0x50, 0x00, 0x01, 0x05, 0x50, 0x03,
    0x20, 0x01, 0x00, 0x00, 0xeb, 0x4f, 0xb5, 0xba,
    0x60, 0xb2, 0xd0, 0x8d, 0x05, 0x18, 0x18, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
    0xc4, 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00,
    0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x05, 0x00, 0x00, 0x00,
    0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x78, 0x00, 0x00, 0x00, 0x74, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x84, 0x00, 0x00, 0x00, 0xc0, 0x3d, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x78, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x68, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x58, 0x00, 0x00, 0x00,
    0x64, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x04,
    0x01, 0x00, 0x01, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x00, 0xa9, 0xd0, 0x0e, 0x00, 0x00, 0x00, 0x00,
    0xf0, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x07, 0x44, 0xfa, 0x00, 0x00, 0x00, 0x00,
    0x40, 0x09, 0x00, 0xf8, 0x02, 0x80, 0x99, 0xaf,
    0xbc, 0x0d, 0xc0, 0x40, 0x06, 0x82, 0xb9, 0xaf,
    0xbc, 0x0d, 0x80, 0x40, 0x7c, 0x0f, 0x04, 0x00,
    0x86, 0x47, 0xa4, 0x10, 0x30, 0x00, 0x00, 0x00,
    0x02, 0x04, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x74, 0x65, 0x78, 0x00,
};

#define gxm_shader_texture_v_size 400
static const unsigned char gxm_shader_texture_v[gxm_shader_texture_v_size] = {
    0x47, 0x58, 0x50, 0x00, 0x01, 0x05, 0x50, 0x03,
    0x8f, 0x01, 0x00, 0x00, 0x60, 0x1e, 0x69, 0x97,
    0x82, 0x7e, 0x0c, 0xac, 0x00, 0x00, 0x19, 0x00,
    0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x08, 0x01, 0x00, 0x00, 0x70, 0x00, 0x00, 0x00,
    0x0c, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x0a, 0x00, 0x00, 0x00,
    0x98, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
    0x74, 0x00, 0x00, 0x00, 0x88, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,
    0xc0, 0x00, 0x00, 0x00, 0xc0, 0x3d, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xb4, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xb4, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0xa4, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x9c, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x94, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x33, 0x0f, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x0a,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x06, 0x43, 0x00, 0x61,
    0x86, 0x81, 0xa2, 0x00, 0x07, 0x53, 0x40, 0x61,
    0x86, 0x81, 0xa2, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x40, 0x01, 0x04, 0xf8, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x44, 0xfa,
    0x01, 0x0e, 0x01, 0x01, 0x02, 0x00, 0x10, 0xfa,
    0x80, 0x00, 0x08, 0x83, 0x21, 0x25, 0x80, 0x38,
    0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x14, 0xfa,
    0x00, 0x00, 0xf0, 0x83, 0x20, 0x0d, 0x80, 0x38,
    0x0a, 0x84, 0xb9, 0xff, 0xbc, 0x0d, 0xc0, 0x40,
    0x02, 0x11, 0x45, 0xcf, 0x80, 0x8f, 0xb1, 0x18,
    0x00, 0x11, 0x01, 0xc0, 0x81, 0x81, 0xb1, 0x18,
    0x01, 0xd1, 0x42, 0xc0, 0x81, 0x81, 0xb1, 0x18,
    0x00, 0x00, 0x20, 0xa0, 0x00, 0x50, 0x27, 0xfb,
    0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x40, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x3a, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00,
    0x34, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00,
    0x2b, 0x00, 0x00, 0x00, 0x01, 0xe4, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x61, 0x50, 0x6f, 0x73, 0x69, 0x74, 0x69, 0x6f,
    0x6e, 0x00, 0x61, 0x54, 0x65, 0x78, 0x63, 0x6f,
    0x6f, 0x72, 0x64, 0x00, 0x61, 0x43, 0x6f, 0x6c,
    0x6f, 0x72, 0x00, 0x77, 0x76, 0x70, 0x00, 0x00,
};

static const float color_exps[4] = {1.0f, 1.1f, 1.2f, 1.4f};

static struct {
    int initialized;
    int gxm_started;

    VitaGxmMemBlock vdm_ring;
    VitaGxmMemBlock vertex_ring;
    VitaGxmMemBlock fragment_ring;
    VitaGxmMemBlock fragment_usse_ring;
    VitaGxmMemBlock patcher_buf;
    VitaGxmMemBlock patcher_v_usse;
    VitaGxmMemBlock patcher_f_usse;
    VitaGxmMemBlock disp_buf[VITA_DISP_BUFFERS];
    VitaGxmMemBlock tex_arena;
    VitaGxmMemBlock ring_pool[VITA_DISP_BUFFERS];
    VitaGxmMemBlock linear_idx_mem;
    VitaGxmMemBlock sharp_mem;

    SceGxmContextParams ctx_params;
    void *host_mem;
    SceGxmContext *ctx;
    SceGxmRenderTarget *render_target;
    SceGxmColorSurface disp_surf[VITA_DISP_BUFFERS];
    SceGxmDepthStencilSurface ds_disabled;
    SceGxmSyncObject *disp_sync[VITA_DISP_BUFFERS];
    VitaDisplayData disp_data[VITA_DISP_BUFFERS];

    SceGxmShaderPatcher *patcher;
    SceGxmShaderPatcherId color_vid;
    SceGxmShaderPatcherId color_fid;
    SceGxmShaderPatcherId tex_vid;
    SceGxmShaderPatcherId tex_fid;
    SceGxmVertexProgram *color_vp;
    SceGxmFragmentProgram *color_fp_opaque;
    SceGxmFragmentProgram *color_fp_blend;
    SceGxmVertexProgram *tex_vp;
    SceGxmFragmentProgram *tex_fp_opaque;
    SceGxmFragmentProgram *tex_fp_blend;
    const SceGxmProgramParameter *color_wvp_param;
    const SceGxmProgramParameter *tex_wvp_param;

    uint16_t *linear_indices;
    uint32_t ring_used;
    uint32_t cur_ring;
    int ring_frame_open;
    uint32_t back_idx;
    uint32_t front_idx;

    float ortho[16];
    int in_scene;
    int in_offscreen;
    uint32_t err_logged;

    /* State cache inside active scene to avoid redundant GPU state changes. */
    SceGxmVertexProgram *bound_vp;
    SceGxmFragmentProgram *bound_fp;
    int wvp_dirty;

    VitaTexSlot slots[VITA_TEX_COUNT];

    /* Lazy 2-pass Sharp offscreen render target (2 MiB CDRAM when Sharp active). */
    SceGxmRenderTarget *sharp_rt;
    SceGxmColorSurface sharp_surf;
    SceGxmTexture sharp_tex;
    int sharp_w;
    int sharp_h;
    int sharp_aligned_w;

    /* Compact 192 B + 32 B SET_COLOR 5-bit LUT. */
    int gamma_for;
    uint16_t r5_lut[32];
    uint16_t g5_lut[32];
    uint16_t b5_lut[32];
    uint8_t gamma5[32];
} gxm;

static void init_ortho(float *m, float l, float r, float b, float t) {
    memset(m, 0, sizeof(float) * 16u);
    m[0x0] = 2.0f / (r - l);
    m[0xC] = -(r + l) / (r - l);
    m[0x5] = 2.0f / (t - b);
    m[0xD] = -(t + b) / (t - b);
    m[0xA] = -2.0f;
    m[0xE] = 1.0f;
    m[0xF] = 1.0f;
}

static void gxm_log_err_once(uint32_t bit, const char *what, int rc) {
    if (rc < 0 && !(gxm.err_logged & bit)) {
        gxm.err_logged |= bit;
        rt_log("vita_gxm: %s failed: 0x%08x", what, (unsigned)rc);
    }
}

static void *patcher_alloc(void *user_data, unsigned int size) {
    (void)user_data;
    return malloc(size);
}

static void patcher_free(void *user_data, void *mem) {
    (void)user_data;
    free(mem);
}

static void display_callback(const void *callback_data) {
    const VitaDisplayData *dd = (const VitaDisplayData *)callback_data;
    SceDisplayFrameBuf fb;
    memset(&fb, 0, sizeof(fb));
    fb.size = sizeof(fb);
    fb.base = dd->address;
    fb.pitch = VITA_SCREEN_W;
    fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    fb.width = VITA_SCREEN_W;
    fb.height = VITA_SCREEN_H;
    sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
    if (dd->wait_vblank) {
        sceDisplayWaitVblankStart();
    }
}

static int alloc_gxm_block(VitaGxmMemBlock *blk, const char *name, SceKernelMemBlockType type,
                           uint32_t size, unsigned int gxm_attribs) {
    memset(blk, 0, sizeof(*blk));
    blk->uid = -1;
    uint32_t align = (type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW) ? (256u * 1024u) : (4u * 1024u);
    size = ALIGN_UP(size, align);
    blk->uid = sceKernelAllocMemBlock(name, type, size, NULL);
    if (blk->uid < 0) {
        rt_log("vita_gxm: alloc %s (%u B) failed: 0x%08x", name, size, (unsigned)blk->uid);
        return 0;
    }
    int rc = sceKernelGetMemBlockBase(blk->uid, &blk->ptr);
    if (rc < 0) {
        rt_log("vita_gxm: base %s failed: 0x%08x", name, (unsigned)rc);
        sceKernelFreeMemBlock(blk->uid);
        blk->uid = -1;
        return 0;
    }
    if (gxm_attribs != 0) {
        rc = sceGxmMapMemory(blk->ptr, size, gxm_attribs);
        if (rc < 0) {
            rt_log("vita_gxm: map %s failed: 0x%08x", name, (unsigned)rc);
            sceKernelFreeMemBlock(blk->uid);
            blk->uid = -1;
            blk->ptr = NULL;
            return 0;
        }
        blk->mapped = 1;
    }
    blk->size = size;
    return 1;
}

static void free_gxm_block(VitaGxmMemBlock *blk) {
    if (blk->ptr && blk->mapped) {
        sceGxmUnmapMemory(blk->ptr);
    }
    if (blk->uid >= 0) {
        sceKernelFreeMemBlock(blk->uid);
    }
    memset(blk, 0, sizeof(*blk));
    blk->uid = -1;
}

static int alloc_usse_block(VitaGxmMemBlock *blk, const char *name, uint32_t size,
                            int is_vertex, unsigned int *usse_off) {
    memset(blk, 0, sizeof(*blk));
    blk->uid = -1;
    size = ALIGN_UP(size, 4096u);
    blk->uid = sceKernelAllocMemBlock(name, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, size, NULL);
    if (blk->uid < 0) {
        rt_log("vita_gxm: usse alloc %s failed: 0x%08x", name, (unsigned)blk->uid);
        return 0;
    }
    int rc = sceKernelGetMemBlockBase(blk->uid, &blk->ptr);
    if (rc < 0) {
        rt_log("vita_gxm: usse base %s failed: 0x%08x", name, (unsigned)rc);
        sceKernelFreeMemBlock(blk->uid);
        blk->uid = -1;
        return 0;
    }
    rc = is_vertex ? sceGxmMapVertexUsseMemory(blk->ptr, size, usse_off)
                   : sceGxmMapFragmentUsseMemory(blk->ptr, size, usse_off);
    if (rc < 0) {
        rt_log("vita_gxm: usse map %s failed: 0x%08x", name, (unsigned)rc);
        sceKernelFreeMemBlock(blk->uid);
        blk->uid = -1;
        blk->ptr = NULL;
        return 0;
    }
    blk->mapped = is_vertex ? 2 : 3;
    blk->size = size;
    return 1;
}

static void free_usse_block(VitaGxmMemBlock *blk) {
    if (blk->ptr) {
        if (blk->mapped == 2) sceGxmUnmapVertexUsseMemory(blk->ptr);
        else if (blk->mapped == 3) sceGxmUnmapFragmentUsseMemory(blk->ptr);
    }
    if (blk->uid >= 0) {
        sceKernelFreeMemBlock(blk->uid);
    }
    memset(blk, 0, sizeof(*blk));
    blk->uid = -1;
}

static void ensure_frame_ring(void) {
    if (!gxm.ring_frame_open) {
        gxm.cur_ring = (gxm.cur_ring + 1u) % VITA_DISP_BUFFERS;
        gxm.ring_used = 0;
        gxm.ring_frame_open = 1;
    }
}

static void *ring_alloc(uint32_t bytes) {
    uint32_t off = ALIGN_UP(gxm.ring_used, 16u);
    if (off + bytes > VITA_RING_SIZE) {
        rt_log("vita_gxm: vertex ring overflow (%u + %u)", off, bytes);
        return NULL;
    }
    gxm.ring_used = off + bytes;
    return (uint8_t *)gxm.ring_pool[gxm.cur_ring].ptr + off;
}

static int init_shaders(void) {
    static const SceGxmBlendInfo blend_info_none = {
        .colorFunc = SCE_GXM_BLEND_FUNC_NONE,
        .alphaFunc = SCE_GXM_BLEND_FUNC_NONE,
        .colorSrc = SCE_GXM_BLEND_FACTOR_ZERO,
        .colorDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO,
        .alphaDst = SCE_GXM_BLEND_FACTOR_ZERO,
        .colorMask = SCE_GXM_COLOR_MASK_ALL
    };
    static const SceGxmBlendInfo blend_alpha = {
        .colorFunc = SCE_GXM_BLEND_FUNC_ADD,
        .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
        .colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA,
        .colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaSrc = SCE_GXM_BLEND_FACTOR_ONE,
        .alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorMask = SCE_GXM_COLOR_MASK_ALL
    };

    const SceGxmProgram *const cv = (const SceGxmProgram *)gxm_shader_color_v;
    const SceGxmProgram *const cf = (const SceGxmProgram *)gxm_shader_color_f;
    const SceGxmProgram *const tv = (const SceGxmProgram *)gxm_shader_texture_v;
    const SceGxmProgram *const tf = (const SceGxmProgram *)gxm_shader_texture_f;

    if (sceGxmProgramCheck(cv) < 0 || sceGxmProgramCheck(cf) < 0 ||
        sceGxmProgramCheck(tv) < 0 || sceGxmProgramCheck(tf) < 0) {
        rt_log("vita_gxm: shader program check failed");
        return 0;
    }
    if (sceGxmShaderPatcherRegisterProgram(gxm.patcher, cv, &gxm.color_vid) < 0 ||
        sceGxmShaderPatcherRegisterProgram(gxm.patcher, cf, &gxm.color_fid) < 0 ||
        sceGxmShaderPatcherRegisterProgram(gxm.patcher, tv, &gxm.tex_vid) < 0 ||
        sceGxmShaderPatcherRegisterProgram(gxm.patcher, tf, &gxm.tex_fid) < 0) {
        rt_log("vita_gxm: register shader program failed");
        return 0;
    }

    const SceGxmProgramParameter *cp_pos = sceGxmProgramFindParameterByName(cv, "aPosition");
    const SceGxmProgramParameter *cp_col = sceGxmProgramFindParameterByName(cv, "aColor");
    SceGxmVertexAttribute c_attr[2] = {
        {
            .streamIndex = 0,
            .offset = 0,
            .format = SCE_GXM_ATTRIBUTE_FORMAT_F32,
            .componentCount = 2,
            .regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(cp_pos)
        },
        {
            .streamIndex = 0,
            .offset = 8,
            .format = SCE_GXM_ATTRIBUTE_FORMAT_F32,
            .componentCount = 4,
            .regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(cp_col)
        }
    };
    SceGxmVertexStream c_stream = {
        .stride = sizeof(VitaColorVertex),
        .indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT
    };
    if (sceGxmShaderPatcherCreateVertexProgram(gxm.patcher, gxm.color_vid, c_attr, 2, &c_stream, 1, &gxm.color_vp) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.color_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                 SCE_GXM_MULTISAMPLE_NONE, &blend_info_none, cv, &gxm.color_fp_opaque) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.color_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                 SCE_GXM_MULTISAMPLE_NONE, &blend_alpha, cv, &gxm.color_fp_blend) < 0) {
        rt_log("vita_gxm: create color shader programs failed");
        return 0;
    }

    const SceGxmProgramParameter *tp_pos = sceGxmProgramFindParameterByName(tv, "aPosition");
    const SceGxmProgramParameter *tp_uv = sceGxmProgramFindParameterByName(tv, "aTexcoord");
    const SceGxmProgramParameter *tp_col = sceGxmProgramFindParameterByName(tv, "aColor");
    SceGxmVertexAttribute t_attr[3] = {
        {
            .streamIndex = 0,
            .offset = 0,
            .format = SCE_GXM_ATTRIBUTE_FORMAT_F32,
            .componentCount = 2,
            .regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(tp_pos)
        },
        {
            .streamIndex = 0,
            .offset = 8,
            .format = SCE_GXM_ATTRIBUTE_FORMAT_F32,
            .componentCount = 2,
            .regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(tp_uv)
        },
        {
            .streamIndex = 0,
            .offset = 16,
            .format = SCE_GXM_ATTRIBUTE_FORMAT_F32,
            .componentCount = 4,
            .regIndex = (uint16_t)sceGxmProgramParameterGetResourceIndex(tp_col)
        }
    };
    SceGxmVertexStream t_stream = {
        .stride = sizeof(VitaTexVertex),
        .indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT
    };
    if (sceGxmShaderPatcherCreateVertexProgram(gxm.patcher, gxm.tex_vid, t_attr, 3, &t_stream, 1, &gxm.tex_vp) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.tex_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                 SCE_GXM_MULTISAMPLE_NONE, &blend_info_none, tv, &gxm.tex_fp_opaque) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.tex_fid, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                 SCE_GXM_MULTISAMPLE_NONE, &blend_alpha, tv, &gxm.tex_fp_blend) < 0) {
        rt_log("vita_gxm: create texture shader programs failed");
        return 0;
    }

    gxm.color_wvp_param = sceGxmProgramFindParameterByName(cv, "wvp");
    gxm.tex_wvp_param = sceGxmProgramFindParameterByName(tv, "wvp");
    if (!gxm.color_wvp_param || !gxm.tex_wvp_param) {
        rt_log("vita_gxm: missing wvp parameter");
        return 0;
    }
    return 1;
}

static int init_tex_arena(void) {
    static const struct {
        int slot;
        int max_w;
        int max_h;
        int bpp;
        int bufs;
    } specs[VITA_TEX_COUNT] = {
        {VITA_TEX_MAIN, VIDEO_LINE_MAX, VIDEO_ROWS_MAX, 2, 3},
        {VITA_TEX_BOTTOM, SCREEN_W, SCREEN_H, 2, 3},
        {VITA_TEX_UI, VIDEO_LINE_MAX, VIDEO_ROWS_MAX, 2, 3},
        {VITA_TEX_MINIMAP, 204, 140, 2, 2},
        {VITA_TEX_OVERLAY, VIDEO_LINE_MAX, VIDEO_ROWS_MAX, 4, 2},
        {VITA_TEX_HUD_MSG, 400, 16, 4, 2},
        {VITA_TEX_HUD_POPUP, 200, 41, 4, 2},
        {VITA_TEX_HUD_HINT, 120, 94, 4, 2}
    };

    uint32_t total = 0;
    for (int i = 0; i < VITA_TEX_COUNT; i++) {
        uint32_t aligned_max_w = ALIGN_UP((uint32_t)specs[i].max_w, 8u);
        uint32_t stride = aligned_max_w * (uint32_t)specs[i].bpp;
        uint32_t one = ALIGN_UP(stride * (uint32_t)specs[i].max_h, VITA_TEX_ARENA_ALIGN);
        total += one * (uint32_t)specs[i].bufs;
    }
    if (!alloc_gxm_block(&gxm.tex_arena, "egg_cdram_tex", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         total, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE)) {
        return 0;
    }

    uint8_t *base = (uint8_t *)gxm.tex_arena.ptr;
    uint32_t off = 0;
    for (int i = 0; i < VITA_TEX_COUNT; i++) {
        int s = specs[i].slot;
        uint32_t aligned_max_w = ALIGN_UP((uint32_t)specs[i].max_w, 8u);
        uint32_t stride = aligned_max_w * (uint32_t)specs[i].bpp;
        uint32_t one = ALIGN_UP(stride * (uint32_t)specs[i].max_h, VITA_TEX_ARENA_ALIGN);
        VitaTexSlot *slot = &gxm.slots[s];
        slot->max_w = specs[i].max_w;
        slot->max_h = specs[i].max_h;
        slot->bpp = specs[i].bpp;
        slot->num_bufs = specs[i].bufs;
        slot->buf_bytes = one;
        for (int b = 0; b < specs[i].bufs; b++) {
            slot->bufs[b] = base + off;
            off += one;
        }
    }

    vita_prof_pool_set(VITA_POOL_TEXTURES, (uint64_t)gxm.tex_arena.size);
    return 1;
}

static void destroy_sharp_rt(void) {
    if (gxm.sharp_rt) {
        if (gxm.ctx) sceGxmFinish(gxm.ctx);
        sceGxmDestroyRenderTarget(gxm.sharp_rt);
        gxm.sharp_rt = NULL;
    }
    free_gxm_block(&gxm.sharp_mem);
    gxm.sharp_w = 0;
    gxm.sharp_h = 0;
    gxm.sharp_aligned_w = 0;
}

int vita_gxm_init(void) {
    if (gxm.initialized) return 1;
    memset(&gxm, 0, sizeof(gxm));
    gxm.gamma_for = -1;
    gxm.vdm_ring.uid = -1;
    gxm.vertex_ring.uid = -1;
    gxm.fragment_ring.uid = -1;
    gxm.fragment_usse_ring.uid = -1;
    gxm.patcher_buf.uid = -1;
    gxm.patcher_v_usse.uid = -1;
    gxm.patcher_f_usse.uid = -1;
    for (int i = 0; i < VITA_DISP_BUFFERS; i++) gxm.disp_buf[i].uid = -1;
    gxm.tex_arena.uid = -1;
    for (int i = 0; i < VITA_DISP_BUFFERS; i++) gxm.ring_pool[i].uid = -1;
    gxm.linear_idx_mem.uid = -1;
    gxm.sharp_mem.uid = -1;

    SceGxmInitializeParams init_params;
    memset(&init_params, 0, sizeof(init_params));
    init_params.flags = 0;
    init_params.displayQueueMaxPendingCount = VITA_PENDING_SWAPS;
    init_params.displayQueueCallback = display_callback;
    init_params.displayQueueCallbackDataSize = sizeof(VitaDisplayData);
    /* 2 MiB parameter buffer is ample for our < 16 2D quads/frame and saves 14 MiB of CDRAM vs 16 MiB default. */
    init_params.parameterBufferSize = 2u * 1024u * 1024u;
    int rc = sceGxmInitialize(&init_params);
    if (rc < 0) {
        rt_log("vita_gxm: sceGxmInitialize failed: 0x%08x", (unsigned)rc);
        return 0;
    }
    gxm.gxm_started = 1;

    unsigned int frag_usse_off = 0;
    if (!alloc_gxm_block(&gxm.vdm_ring, "egg_vdm_ring", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE, SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_gxm_block(&gxm.vertex_ring, "egg_vtx_ring", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE, SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_gxm_block(&gxm.fragment_ring, "egg_frag_ring", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE, SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_usse_block(&gxm.fragment_usse_ring, "egg_frag_usse",
                          SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE, 0, &frag_usse_off)) {
        vita_gxm_shutdown();
        return 0;
    }

    gxm.host_mem = malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    if (!gxm.host_mem) {
        rt_log("vita_gxm: hostMem alloc failed");
        vita_gxm_shutdown();
        return 0;
    }
    memset(&gxm.ctx_params, 0, sizeof(gxm.ctx_params));
    gxm.ctx_params.hostMem = gxm.host_mem;
    gxm.ctx_params.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    gxm.ctx_params.vdmRingBufferMem = gxm.vdm_ring.ptr;
    gxm.ctx_params.vdmRingBufferMemSize = gxm.vdm_ring.size;
    gxm.ctx_params.vertexRingBufferMem = gxm.vertex_ring.ptr;
    gxm.ctx_params.vertexRingBufferMemSize = gxm.vertex_ring.size;
    gxm.ctx_params.fragmentRingBufferMem = gxm.fragment_ring.ptr;
    gxm.ctx_params.fragmentRingBufferMemSize = gxm.fragment_ring.size;
    gxm.ctx_params.fragmentUsseRingBufferMem = gxm.fragment_usse_ring.ptr;
    gxm.ctx_params.fragmentUsseRingBufferMemSize = gxm.fragment_usse_ring.size;
    gxm.ctx_params.fragmentUsseRingBufferOffset = frag_usse_off;
    rc = sceGxmCreateContext(&gxm.ctx_params, &gxm.ctx);
    if (rc < 0) {
        rt_log("vita_gxm: sceGxmCreateContext failed: 0x%08x", (unsigned)rc);
        vita_gxm_shutdown();
        return 0;
    }

    rc = sceGxmDepthStencilSurfaceInitDisabled(&gxm.ds_disabled);
    if (rc < 0) {
        rt_log("vita_gxm: ds_disabled init failed: 0x%08x", (unsigned)rc);
        vita_gxm_shutdown();
        return 0;
    }
    sceGxmSetFrontDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetFrontStencilFunc(gxm.ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP,
                              SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
    sceGxmSetBackStencilFunc(gxm.ctx, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP,
                             SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP, 0xFF, 0xFF);
    sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(gxm.ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontPolygonMode(gxm.ctx, SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    sceGxmSetViewportEnable(gxm.ctx, SCE_GXM_VIEWPORT_ENABLED);

    SceGxmRenderTargetParams rt_params;
    memset(&rt_params, 0, sizeof(rt_params));
    rt_params.width = VITA_SCREEN_W;
    rt_params.height = VITA_SCREEN_H;
    rt_params.scenesPerFrame = 1;
    rt_params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rt_params.driverMemBlock = -1;
    rc = sceGxmCreateRenderTarget(&rt_params, &gxm.render_target);
    if (rc < 0) {
        rt_log("vita_gxm: sceGxmCreateRenderTarget failed: 0x%08x", (unsigned)rc);
        vita_gxm_shutdown();
        return 0;
    }

    for (int i = 0; i < VITA_DISP_BUFFERS; i++) {
        uint32_t fb_bytes = (uint32_t)(VITA_SCREEN_W * VITA_SCREEN_H * 4);
        if (!alloc_gxm_block(&gxm.disp_buf[i], "egg_fb_cdram", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                             fb_bytes, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE)) {
            vita_gxm_shutdown();
            return 0;
        }
        uint32_t *fb = (uint32_t *)gxm.disp_buf[i].ptr;
        for (uint32_t px = 0; px < (uint32_t)(VITA_SCREEN_W * VITA_SCREEN_H); px++) {
            fb[px] = 0xFF000000u;
        }
        rc = sceGxmColorSurfaceInit(&gxm.disp_surf[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                                    SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                    SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                                    VITA_SCREEN_W, VITA_SCREEN_H, VITA_SCREEN_W,
                                    gxm.disp_buf[i].ptr);
        if (rc < 0) {
            rt_log("vita_gxm: color surface init %d failed: 0x%08x", i, (unsigned)rc);
            vita_gxm_shutdown();
            return 0;
        }
        rc = sceGxmSyncObjectCreate(&gxm.disp_sync[i]);
        if (rc < 0) {
            rt_log("vita_gxm: sync object %d failed: 0x%08x", i, (unsigned)rc);
            vita_gxm_shutdown();
            return 0;
        }
        gxm.disp_data[i].address = gxm.disp_buf[i].ptr;
        gxm.disp_data[i].wait_vblank = 1;
    }

    unsigned int pv_off = 0, pf_off = 0;
    if (!alloc_gxm_block(&gxm.patcher_buf, "egg_patch_buf", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         64u * 1024u, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE) ||
        !alloc_usse_block(&gxm.patcher_v_usse, "egg_patch_v_usse", 64u * 1024u, 1, &pv_off) ||
        !alloc_usse_block(&gxm.patcher_f_usse, "egg_patch_f_usse", 64u * 1024u, 0, &pf_off)) {
        vita_gxm_shutdown();
        return 0;
    }
    SceGxmShaderPatcherParams p_params;
    memset(&p_params, 0, sizeof(p_params));
    p_params.hostAllocCallback = patcher_alloc;
    p_params.hostFreeCallback = patcher_free;
    p_params.bufferMem = gxm.patcher_buf.ptr;
    p_params.bufferMemSize = gxm.patcher_buf.size;
    p_params.vertexUsseMem = gxm.patcher_v_usse.ptr;
    p_params.vertexUsseMemSize = gxm.patcher_v_usse.size;
    p_params.vertexUsseOffset = pv_off;
    p_params.fragmentUsseMem = gxm.patcher_f_usse.ptr;
    p_params.fragmentUsseMemSize = gxm.patcher_f_usse.size;
    p_params.fragmentUsseOffset = pf_off;
    rc = sceGxmShaderPatcherCreate(&p_params, &gxm.patcher);
    if (rc < 0) {
        rt_log("vita_gxm: sceGxmShaderPatcherCreate failed: 0x%08x", (unsigned)rc);
        vita_gxm_shutdown();
        return 0;
    }

    if (!alloc_gxm_block(&gxm.linear_idx_mem, "egg_lin_idx", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         VITA_LINEAR_INDICES * sizeof(uint16_t), SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_gxm_block(&gxm.ring_pool[0], "egg_vpool0", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         VITA_RING_SIZE, SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_gxm_block(&gxm.ring_pool[1], "egg_vpool1", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         VITA_RING_SIZE, SCE_GXM_MEMORY_ATTRIB_READ) ||
        !alloc_gxm_block(&gxm.ring_pool[2], "egg_vpool2", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         VITA_RING_SIZE, SCE_GXM_MEMORY_ATTRIB_READ)) {
        vita_gxm_shutdown();
        return 0;
    }
    gxm.linear_indices = (uint16_t *)gxm.linear_idx_mem.ptr;
    for (uint16_t i = 0; i < VITA_LINEAR_INDICES; i++) {
        gxm.linear_indices[i] = i;
    }

    if (!init_shaders() || !init_tex_arena()) {
        vita_gxm_shutdown();
        return 0;
    }

    init_ortho(gxm.ortho, 0.0f, (float)VITA_SCREEN_W, (float)VITA_SCREEN_H, 0.0f);
    /* Start front_idx on the last buffer so frame 0 passes distinct old/new sync objects
     * to sceGxmDisplayQueueAddEntry (old == new deadlocks real PS Vita hardware). */
    gxm.front_idx = VITA_DISP_BUFFERS - 1u;
    gxm.back_idx = 0u;
    gxm.initialized = 1;
    rt_log("vita_gxm: direct SceGxm active (CDRAM display=%.2f MiB, tex=%.2f MiB, depth=0 B)",
           (double)(3u * gxm.disp_buf[0].size) / (1024.0 * 1024.0),
           (double)gxm.tex_arena.size / (1024.0 * 1024.0));
    return 1;
}

void vita_gxm_shutdown(void) {
    if (!gxm.gxm_started && !gxm.initialized) return;
    if (gxm.ctx) {
        if (gxm.in_scene) {
            sceGxmEndScene(gxm.ctx, NULL, NULL);
            gxm.in_scene = 0;
            gxm.in_offscreen = 0;
        }
        sceGxmFinish(gxm.ctx);
    }
    sceGxmDisplayQueueFinish();

    destroy_sharp_rt();

    if (gxm.patcher) {
        if (gxm.color_fp_opaque) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, gxm.color_fp_opaque);
        if (gxm.color_fp_blend) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, gxm.color_fp_blend);
        if (gxm.color_vp) sceGxmShaderPatcherReleaseVertexProgram(gxm.patcher, gxm.color_vp);
        if (gxm.tex_fp_opaque) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, gxm.tex_fp_opaque);
        if (gxm.tex_fp_blend) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, gxm.tex_fp_blend);
        if (gxm.tex_vp) sceGxmShaderPatcherReleaseVertexProgram(gxm.patcher, gxm.tex_vp);
        if (gxm.color_fid) sceGxmShaderPatcherUnregisterProgram(gxm.patcher, gxm.color_fid);
        if (gxm.color_vid) sceGxmShaderPatcherUnregisterProgram(gxm.patcher, gxm.color_vid);
        if (gxm.tex_fid) sceGxmShaderPatcherUnregisterProgram(gxm.patcher, gxm.tex_fid);
        if (gxm.tex_vid) sceGxmShaderPatcherUnregisterProgram(gxm.patcher, gxm.tex_vid);
        sceGxmShaderPatcherDestroy(gxm.patcher);
        gxm.patcher = NULL;
    }

    free_gxm_block(&gxm.tex_arena);
    for (int i = VITA_DISP_BUFFERS - 1; i >= 0; i--) {
        free_gxm_block(&gxm.ring_pool[i]);
    }
    free_gxm_block(&gxm.linear_idx_mem);

    free_usse_block(&gxm.patcher_f_usse);
    free_usse_block(&gxm.patcher_v_usse);
    free_gxm_block(&gxm.patcher_buf);

    for (int i = 0; i < VITA_DISP_BUFFERS; i++) {
        free_gxm_block(&gxm.disp_buf[i]);
        if (gxm.disp_sync[i]) {
            sceGxmSyncObjectDestroy(gxm.disp_sync[i]);
            gxm.disp_sync[i] = NULL;
        }
    }
    if (gxm.render_target) {
        sceGxmDestroyRenderTarget(gxm.render_target);
        gxm.render_target = NULL;
    }
    if (gxm.ctx) {
        sceGxmDestroyContext(gxm.ctx);
        gxm.ctx = NULL;
    }
    free(gxm.host_mem);
    gxm.host_mem = NULL;
    free_usse_block(&gxm.fragment_usse_ring);
    free_gxm_block(&gxm.fragment_ring);
    free_gxm_block(&gxm.vertex_ring);
    free_gxm_block(&gxm.vdm_ring);

    if (gxm.gxm_started) {
        sceGxmTerminate();
    }
    vita_prof_pool_set(VITA_POOL_TEXTURES, 0);
    memset(&gxm, 0, sizeof(gxm));
}

static void ensure_color_lut(int col_set) {
    if (col_set < 1 || col_set > 3) col_set = 1;
    if (gxm.gamma_for == col_set) return;
    float exp_val = color_exps[col_set];
    for (int i = 0; i < 32; i++) {
        uint32_t mapped = (uint32_t)lroundf(31.0f * powf((float)i / 31.0f, exp_val));
        if (mapped > 31u) mapped = 31u;
        gxm.r5_lut[i] = (uint16_t)mapped;
        gxm.g5_lut[i] = (uint16_t)(mapped << 5);
        gxm.b5_lut[i] = (uint16_t)(mapped << 10);
        gxm.gamma5[i] = (uint8_t)mapped;
    }
    gxm.gamma_for = col_set;
}

/* Sequential write-combined NEON streaming copy from cached USER_RW into USER_CDRAM_RW.
 * Preserves full CPU<->GPU cache coherency on real PS Vita hardware without DMAC stale-cache hazards
 * or intermediate staging buffers. */
static void gxm_wc_copy(uint8_t *dst_cdram, const uint8_t *src_ram, uint32_t bytes) {
    uint32_t i = 0;
#ifdef __ARM_NEON
    for (; i + 64u <= bytes; i += 64u) {
        __builtin_prefetch(src_ram + i + 128u, 0, 0);
        uint8x16_t v0 = vld1q_u8(src_ram + i);
        uint8x16_t v1 = vld1q_u8(src_ram + i + 16u);
        uint8x16_t v2 = vld1q_u8(src_ram + i + 32u);
        uint8x16_t v3 = vld1q_u8(src_ram + i + 48u);
        vst1q_u8(dst_cdram + i, v0);
        vst1q_u8(dst_cdram + i + 16u, v1);
        vst1q_u8(dst_cdram + i + 32u, v2);
        vst1q_u8(dst_cdram + i + 48u, v3);
    }
    for (; i + 16u <= bytes; i += 16u) {
        vst1q_u8(dst_cdram + i, vld1q_u8(src_ram + i));
    }
#endif
    if (i < bytes) {
        memcpy(dst_cdram + i, src_ram + i, bytes - i);
    }
}

void vita_gxm_upload_u1555_strided(int slot_id, const uint16_t *src, int w, int h, int src_stride_px, int col_set) {
    if (!gxm.initialized || !src || slot_id < 0 || slot_id >= VITA_TEX_COUNT || w <= 0 || h <= 0) return;
    VitaTexSlot *slot = &gxm.slots[slot_id];
    if (src_stride_px < w) src_stride_px = w;
    if (slot->bpp != 2 || w > slot->max_w || h > slot->max_h) {
        rt_log("vita_gxm: u1555 slot %d out of range (%dx%d)", slot_id, w, h);
        return;
    }
    int aligned_w = (int)ALIGN_UP((uint32_t)w, 8u);
    uint32_t row_bytes = (uint32_t)w * 2u;
    uint32_t byte_stride = (uint32_t)aligned_w * 2u;
    uint32_t src_byte_stride = (uint32_t)src_stride_px * 2u;
    uint32_t total_bytes = byte_stride * (uint32_t)h;
    int next_buf = (slot->cur_buf + 1) % slot->num_bufs;
    uint8_t *dst_cdram = (uint8_t *)slot->bufs[next_buf];

    if (col_set <= 0) {
        if (w == aligned_w && src_stride_px == aligned_w) {
            gxm_wc_copy(dst_cdram, (const uint8_t *)src, total_bytes);
        } else {
            const uint8_t *sbytes = (const uint8_t *)src;
            for (int y = 0; y < h; y++) {
                gxm_wc_copy(dst_cdram + (size_t)y * byte_stride, sbytes + (size_t)y * src_byte_stride, row_bytes);
            }
        }
    } else {
        ensure_color_lut(col_set);
        const uint16_t *r5 = gxm.r5_lut;
        const uint16_t *g5 = gxm.g5_lut;
        const uint16_t *b5 = gxm.b5_lut;
        /* Transform each row in cached L1 (1 KiB) then flush to CDRAM in one clean WC burst. */
        uint16_t row_tmp[VIDEO_LINE_MAX] __attribute__((aligned(16)));
#ifdef __ARM_NEON
        uint8x8x4_t tbl;
        tbl.val[0] = vld1_u8(&gxm.gamma5[0]);
        tbl.val[1] = vld1_u8(&gxm.gamma5[8]);
        tbl.val[2] = vld1_u8(&gxm.gamma5[16]);
        tbl.val[3] = vld1_u8(&gxm.gamma5[24]);
        const uint16x8_t m31 = vdupq_n_u16(31u);
        const uint16x8_t m_a = vdupq_n_u16(0x8000u);
        for (int y = 0; y < h; y++) {
            const uint16_t *srow = src + (size_t)y * (size_t)src_stride_px;
            uint16_t *drow = (w <= VIDEO_LINE_MAX) ? row_tmp : (uint16_t *)(dst_cdram + (size_t)y * byte_stride);
            int x = 0;
            for (; x + 32 <= w; x += 32) {
                __builtin_prefetch(srow + x + 64, 0, 0);
                uint16x8_t p0 = vld1q_u16(srow + x);
                uint16x8_t p1 = vld1q_u16(srow + x + 8);
                uint16x8_t p2 = vld1q_u16(srow + x + 16);
                uint16x8_t p3 = vld1q_u16(srow + x + 24);

                uint16x8_t o0 = vorrq_u16(vandq_u16(p0, m_a),
                                          vorrq_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(p0, m31)))),
                                                    vorrq_u16(vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p0, 5), m31)))), 5),
                                                              vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p0, 10), m31)))), 10))));
                uint16x8_t o1 = vorrq_u16(vandq_u16(p1, m_a),
                                          vorrq_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(p1, m31)))),
                                                    vorrq_u16(vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p1, 5), m31)))), 5),
                                                              vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p1, 10), m31)))), 10))));
                uint16x8_t o2 = vorrq_u16(vandq_u16(p2, m_a),
                                          vorrq_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(p2, m31)))),
                                                    vorrq_u16(vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p2, 5), m31)))), 5),
                                                              vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p2, 10), m31)))), 10))));
                uint16x8_t o3 = vorrq_u16(vandq_u16(p3, m_a),
                                          vorrq_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(p3, m31)))),
                                                    vorrq_u16(vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p3, 5), m31)))), 5),
                                                              vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, vmovn_u16(vandq_u16(vshrq_n_u16(p3, 10), m31)))), 10))));
                vst1q_u16(drow + x, o0);
                vst1q_u16(drow + x + 8, o1);
                vst1q_u16(drow + x + 16, o2);
                vst1q_u16(drow + x + 24, o3);
            }
            for (; x + 8 <= w; x += 8) {
                uint16x8_t p = vld1q_u16(srow + x);
                uint8x8_t r = vmovn_u16(vandq_u16(p, m31));
                uint8x8_t g = vmovn_u16(vandq_u16(vshrq_n_u16(p, 5), m31));
                uint8x8_t b = vmovn_u16(vandq_u16(vshrq_n_u16(p, 10), m31));
                uint16x8_t rm = vmovl_u8(vtbl4_u8(tbl, r));
                uint16x8_t gm = vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, g)), 5);
                uint16x8_t bm = vshlq_n_u16(vmovl_u8(vtbl4_u8(tbl, b)), 10);
                uint16x8_t out_p = vorrq_u16(vandq_u16(p, m_a), vorrq_u16(rm, vorrq_u16(gm, bm)));
                vst1q_u16(drow + x, out_p);
            }
            for (; x < w; x++) {
                uint16_t p = srow[x];
                drow[x] = (uint16_t)((p & 0x8000u) | r5[p & 31u] | g5[(p >> 5) & 31u] | b5[(p >> 10) & 31u]);
            }
            if (w <= VIDEO_LINE_MAX) {
                gxm_wc_copy(dst_cdram + (size_t)y * byte_stride, (const uint8_t *)row_tmp, row_bytes);
            }
        }
#else
        (void)row_tmp;
        int pairs = w / 2;
        for (int y = 0; y < h; y++) {
            const uint16_t *srow = src + (size_t)y * (size_t)src_stride_px;
            uint32_t *d32 = (uint32_t *)(dst_cdram + (size_t)y * byte_stride);
            for (int i = 0; i < pairs; i++) {
                uint16_t p0 = srow[i * 2];
                uint16_t p1 = srow[i * 2 + 1];
                uint32_t q0 = (uint32_t)((p0 & 0x8000u) | r5[p0 & 31u] | g5[(p0 >> 5) & 31u] | b5[(p0 >> 10) & 31u]);
                uint32_t q1 = (uint32_t)((p1 & 0x8000u) | r5[p1 & 31u] | g5[(p1 >> 5) & 31u] | b5[(p1 >> 10) & 31u]);
                d32[i] = q0 | (q1 << 16);
            }
            if (w & 1) {
                uint16_t p = srow[w - 1];
                uint16_t *d16 = (uint16_t *)(dst_cdram + (size_t)y * byte_stride);
                d16[w - 1] = (uint16_t)((p & 0x8000u) | r5[p & 31u] | g5[(p >> 5) & 31u] | b5[(p >> 10) & 31u]);
            }
        }
#endif
    }
    __sync_synchronize();

    if (!slot->buf_init[next_buf] || slot->buf_w[next_buf] != w || slot->buf_h[next_buf] != h) {
        SceGxmTexture *tex = &slot->gxm_tex[next_buf];
        int rc = sceGxmTextureInitLinear(tex, dst_cdram, SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ABGR,
                                         (unsigned int)w, (unsigned int)h, 0);
        gxm_log_err_once(1u << 0, "sceGxmTextureInitLinear(u1555)", rc);
        if (rc < 0) return;
        sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        slot->buf_w[next_buf] = w;
        slot->buf_h[next_buf] = h;
        slot->buf_init[next_buf] = 1;
        slot->buf_filt[next_buf] = (uint8_t)SCE_GXM_TEXTURE_FILTER_POINT;
    }

    slot->cur_buf = next_buf;
    slot->cur_w = w;
    slot->cur_h = h;
    slot->aligned_w = aligned_w;
    slot->ready = 1;
}

void vita_gxm_upload_u1555(int slot_id, const uint16_t *src, int w, int h, int col_set) {
    vita_gxm_upload_u1555_strided(slot_id, src, w, h, w, col_set);
}

void vita_gxm_upload_abgr8888(int slot_id, const uint32_t *src, int w, int h, int src_pitch_bytes) {
    if (!gxm.initialized || !src || slot_id < 0 || slot_id >= VITA_TEX_COUNT || w <= 0 || h <= 0) return;
    VitaTexSlot *slot = &gxm.slots[slot_id];
    if (slot->bpp != 4 || w > slot->max_w || h > slot->max_h || src_pitch_bytes < w * 4) {
        rt_log("vita_gxm: abgr8888 slot %d out of range (%dx%d)", slot_id, w, h);
        return;
    }
    int aligned_w = (int)ALIGN_UP((uint32_t)w, 8u);
    uint32_t row_bytes = (uint32_t)w * 4u;
    uint32_t byte_stride = (uint32_t)aligned_w * 4u;
    uint32_t total_bytes = byte_stride * (uint32_t)h;
    int next_buf = (slot->cur_buf + 1) % slot->num_bufs;
    uint8_t *dst_cdram = (uint8_t *)slot->bufs[next_buf];

    if (w == aligned_w && (uint32_t)src_pitch_bytes == byte_stride) {
        gxm_wc_copy(dst_cdram, (const uint8_t *)src, total_bytes);
    } else {
        const uint8_t *sbytes = (const uint8_t *)src;
        for (int y = 0; y < h; y++) {
            gxm_wc_copy(dst_cdram + (size_t)y * byte_stride, sbytes + (size_t)y * (size_t)src_pitch_bytes, row_bytes);
        }
    }
    __sync_synchronize();

    if (!slot->buf_init[next_buf] || slot->buf_w[next_buf] != w || slot->buf_h[next_buf] != h) {
        SceGxmTexture *tex = &slot->gxm_tex[next_buf];
        int rc = sceGxmTextureInitLinear(tex, dst_cdram, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,
                                         (unsigned int)w, (unsigned int)h, 0);
        gxm_log_err_once(1u << 2, "sceGxmTextureInitLinear(abgr8888)", rc);
        if (rc < 0) return;
        sceGxmTextureSetMinFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(tex, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetUAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        slot->buf_w[next_buf] = w;
        slot->buf_h[next_buf] = h;
        slot->buf_init[next_buf] = 1;
        slot->buf_filt[next_buf] = (uint8_t)SCE_GXM_TEXTURE_FILTER_POINT;
    }

    slot->cur_buf = next_buf;
    slot->cur_w = w;
    slot->cur_h = h;
    slot->aligned_w = aligned_w;
    slot->ready = 1;
}

static void bind_color_state(int blend) {
    SceGxmFragmentProgram *fp = blend ? gxm.color_fp_blend : gxm.color_fp_opaque;
    int vp_changed = (gxm.bound_vp != gxm.color_vp);
    if (vp_changed) {
        sceGxmSetVertexProgram(gxm.ctx, gxm.color_vp);
        gxm.bound_vp = gxm.color_vp;
    }
    if (gxm.bound_fp != fp) {
        sceGxmSetFragmentProgram(gxm.ctx, fp);
        gxm.bound_fp = fp;
    }
    if (vp_changed || gxm.wvp_dirty) {
        void *ubuf = NULL;
        int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &ubuf);
        gxm_log_err_once(1u << 4, "sceGxmReserveVertexDefaultUniformBuffer(color)", rc);
        if (rc >= 0 && ubuf) sceGxmSetUniformDataF(ubuf, gxm.color_wvp_param, 0, 16, gxm.ortho);
        gxm.wvp_dirty = 0;
    }
}

static void bind_tex_state(int blend, const SceGxmTexture *tex) {
    SceGxmFragmentProgram *fp = blend ? gxm.tex_fp_blend : gxm.tex_fp_opaque;
    int vp_changed = (gxm.bound_vp != gxm.tex_vp);
    if (vp_changed) {
        sceGxmSetVertexProgram(gxm.ctx, gxm.tex_vp);
        gxm.bound_vp = gxm.tex_vp;
    }
    if (gxm.bound_fp != fp) {
        sceGxmSetFragmentProgram(gxm.ctx, fp);
        gxm.bound_fp = fp;
    }
    if (vp_changed || gxm.wvp_dirty) {
        void *ubuf = NULL;
        int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &ubuf);
        gxm_log_err_once(1u << 5, "sceGxmReserveVertexDefaultUniformBuffer(tex)", rc);
        if (rc >= 0 && ubuf) sceGxmSetUniformDataF(ubuf, gxm.tex_wvp_param, 0, 16, gxm.ortho);
        gxm.wvp_dirty = 0;
    }
    gxm_log_err_once(1u << 6, "sceGxmSetFragmentTexture", sceGxmSetFragmentTexture(gxm.ctx, 0, tex));
}

static void set_viewport_and_ortho(int w, int h) {
    float sw = (float)w * 0.5f;
    float sh = (float)h * 0.5f;
    sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, (unsigned int)(w - 1), (unsigned int)(h - 1));
    sceGxmSetViewport(gxm.ctx, sw, sw, sh, -sh, 0.5f, 0.5f);
    init_ortho(gxm.ortho, 0.0f, (float)w, (float)h, 0.0f);
    gxm.wvp_dirty = 1;
}

int vita_gxm_begin_offscreen(int w, int h) {
    if (!gxm.initialized || gxm.in_scene || w <= 0 || h <= 0) return 0;
    if (w > VITA_SHARP_MAX_W || h > VITA_SHARP_MAX_H) {
        rt_log("vita_gxm: sharp offscreen %dx%d exceeds %dx%d budget", w, h, VITA_SHARP_MAX_W, VITA_SHARP_MAX_H);
        return 0;
    }
    ensure_frame_ring();
    if (!gxm.sharp_mem.ptr) {
        if (!alloc_gxm_block(&gxm.sharp_mem, "egg_sharp_rt", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                             VITA_SHARP_BUF_BYTES, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE)) {
            return 0;
        }
    }
    /* Allocate the Sharp render target once at fixed max size so zone transitions (340 <-> 256)
     * never stall the GPU with sceGxmFinish() or destroy/recreate SceGxmRenderTarget. */
    if (!gxm.sharp_rt) {
        SceGxmRenderTargetParams rt_params;
        memset(&rt_params, 0, sizeof(rt_params));
        rt_params.width = (uint16_t)VITA_SHARP_MAX_W;
        rt_params.height = (uint16_t)VITA_SHARP_MAX_H;
        rt_params.scenesPerFrame = 1;
        rt_params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        rt_params.driverMemBlock = -1;
        if (sceGxmCreateRenderTarget(&rt_params, &gxm.sharp_rt) < 0 ||
            sceGxmColorSurfaceInit(&gxm.sharp_surf, SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                                   SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                   SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                                   (unsigned int)VITA_SHARP_MAX_W, (unsigned int)VITA_SHARP_MAX_H,
                                   (unsigned int)VITA_SHARP_MAX_W, gxm.sharp_mem.ptr) < 0 ||
            sceGxmTextureInitLinear(&gxm.sharp_tex, gxm.sharp_mem.ptr, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,
                                    (unsigned int)VITA_SHARP_MAX_W, (unsigned int)VITA_SHARP_MAX_H, 0) < 0) {
            rt_log("vita_gxm: sharp target %dx%d creation failed", VITA_SHARP_MAX_W, VITA_SHARP_MAX_H);
            destroy_sharp_rt();
            return 0;
        }
        sceGxmTextureSetMinFilter(&gxm.sharp_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&gxm.sharp_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&gxm.sharp_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&gxm.sharp_tex, SCE_GXM_TEXTURE_ADDR_CLAMP);
        gxm.sharp_aligned_w = VITA_SHARP_MAX_W;
    }
    gxm.sharp_w = w;
    gxm.sharp_h = h;

    int rc = sceGxmBeginScene(gxm.ctx, 0, gxm.sharp_rt, NULL, NULL, NULL, &gxm.sharp_surf, &gxm.ds_disabled);
    if (rc < 0) {
        rt_log("vita_gxm: begin offscreen failed: 0x%08x", (unsigned)rc);
        return 0;
    }
    gxm.in_scene = 1;
    gxm.in_offscreen = 1;
    gxm.bound_vp = NULL;
    gxm.bound_fp = NULL;
    float sw = (float)w * 0.5f;
    float sh = (float)h * 0.5f;
    /* SCE_GXM_REGION_CLIP_INSIDE clips tiles outside [0..w-1, 0..h-1] of the fixed 1024x512 target. */
    sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_INSIDE, 0, 0, (unsigned int)(w - 1), (unsigned int)(h - 1));
    sceGxmSetViewport(gxm.ctx, sw, sw, sh, -sh, 0.5f, 0.5f);
    init_ortho(gxm.ortho, 0.0f, (float)w, (float)h, 0.0f);
    gxm.wvp_dirty = 1;
    return 1;
}

void vita_gxm_end_offscreen(void) {
    if (!gxm.in_scene || !gxm.in_offscreen) return;
    gxm_log_err_once(1u << 7, "sceGxmEndScene(offscreen)", sceGxmEndScene(gxm.ctx, NULL, NULL));
    gxm.in_scene = 0;
    gxm.in_offscreen = 0;
}

void vita_gxm_begin_frame(int vsync) {
    if (!gxm.initialized || gxm.in_scene) return;
    ensure_frame_ring();
    gxm.disp_data[gxm.back_idx].wait_vblank = vsync ? 1 : 0;

    int rc = sceGxmBeginScene(gxm.ctx, 0, gxm.render_target, NULL, NULL,
                              gxm.disp_sync[gxm.back_idx],
                              &gxm.disp_surf[gxm.back_idx],
                              &gxm.ds_disabled);
    if (rc < 0) {
        rt_log("vita_gxm: sceGxmBeginScene failed: 0x%08x", (unsigned)rc);
        return;
    }
    gxm.in_scene = 1;
    gxm.in_offscreen = 0;
    gxm.bound_vp = NULL;
    gxm.bound_fp = NULL;
    set_viewport_and_ortho(VITA_SCREEN_W, VITA_SCREEN_H);
}

void vita_gxm_draw_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (!gxm.in_scene || w <= 0.0f || h <= 0.0f) return;
    VitaColorVertex *v = (VitaColorVertex *)ring_alloc(4u * sizeof(VitaColorVertex));
    if (!v) return;
    const VitaColor col = {r, g, b, a};
    v[0] = (VitaColorVertex){x, y, col};
    v[1] = (VitaColorVertex){x + w, y, col};
    v[2] = (VitaColorVertex){x, y + h, col};
    v[3] = (VitaColorVertex){x + w, y + h, col};

    bind_color_state(a < 0.999f);
    gxm_log_err_once(1u << 8, "sceGxmSetVertexStream(color)", sceGxmSetVertexStream(gxm.ctx, 0, v));
    gxm_log_err_once(1u << 9, "sceGxmDraw(color)",
                     sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, gxm.linear_indices, 4));
}

static void draw_quad_tex(const SceGxmTexture *tex, float u0, float v0, float u1, float v1,
                          float dx, float dy, float dw, float dh, int blend) {
    VitaTexVertex *v = (VitaTexVertex *)ring_alloc(4u * sizeof(VitaTexVertex));
    if (!v) return;
    const VitaColor white = {1.0f, 1.0f, 1.0f, 1.0f};
    v[0] = (VitaTexVertex){dx, dy, u0, v0, white};
    v[1] = (VitaTexVertex){dx + dw, dy, u1, v0, white};
    v[2] = (VitaTexVertex){dx, dy + dh, u0, v1, white};
    v[3] = (VitaTexVertex){dx + dw, dy + dh, u1, v1, white};

    bind_tex_state(blend, tex);
    gxm_log_err_once(1u << 10, "sceGxmSetVertexStream(tex)", sceGxmSetVertexStream(gxm.ctx, 0, v));
    gxm_log_err_once(1u << 11, "sceGxmDraw(tex)",
                     sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, SCE_GXM_INDEX_FORMAT_U16, gxm.linear_indices, 4));
}

void vita_gxm_draw_plane(int slot_id, float sx, float sy, float sw, float sh,
                         float dx, float dy, float dw, float dh,
                         int blend, int filter_mode) {
    if (!gxm.in_scene || slot_id < 0 || slot_id >= VITA_TEX_COUNT || dw <= 0.0f || dh <= 0.0f) return;
    VitaTexSlot *slot = &gxm.slots[slot_id];
    if (!slot->ready || slot->cur_w <= 0 || slot->cur_h <= 0 || slot->aligned_w <= 0) return;

    SceGxmTexture *tex = &slot->gxm_tex[slot->cur_buf];
    SceGxmTextureFilter filt = (filter_mode == VITA_FILTER_BILINEAR)
                               ? SCE_GXM_TEXTURE_FILTER_LINEAR
                               : SCE_GXM_TEXTURE_FILTER_POINT;
    if (slot->buf_filt[slot->cur_buf] != (uint8_t)filt) {
        sceGxmTextureSetMinFilter(tex, filt);
        sceGxmTextureSetMagFilter(tex, filt);
        slot->buf_filt[slot->cur_buf] = (uint8_t)filt;
    }

    float inv_w = 1.0f / (float)slot->cur_w;
    float inv_h = 1.0f / (float)slot->cur_h;
    draw_quad_tex(tex, sx * inv_w, sy * inv_h, (sx + sw) * inv_w, (sy + sh) * inv_h,
                  dx, dy, dw, dh, blend);
}

void vita_gxm_draw_offscreen(float dx, float dy, float dw, float dh) {
    if (!gxm.in_scene || gxm.in_offscreen || !gxm.sharp_rt || gxm.sharp_w <= 0 || gxm.sharp_h <= 0) return;
    /* Inset by half a texel on the sub-rect boundary to prevent bilinear bleed past (sharp_w, sharp_h). */
    float u0 = 0.5f / (float)VITA_SHARP_MAX_W;
    float v0 = 0.5f / (float)VITA_SHARP_MAX_H;
    float u1 = ((float)gxm.sharp_w - 0.5f) / (float)VITA_SHARP_MAX_W;
    float v1 = ((float)gxm.sharp_h - 0.5f) / (float)VITA_SHARP_MAX_H;
    draw_quad_tex(&gxm.sharp_tex, u0, v0, u1, v1, dx, dy, dw, dh, 0);
}

void vita_gxm_end_frame(void) {
    if (!gxm.initialized || !gxm.in_scene) return;
    gxm_log_err_once(1u << 12, "sceGxmEndScene(main)", sceGxmEndScene(gxm.ctx, NULL, NULL));
    gxm.in_scene = 0;

    gxm_log_err_once(1u << 13, "sceGxmDisplayQueueAddEntry",
                     sceGxmDisplayQueueAddEntry(gxm.disp_sync[gxm.front_idx],
                                                gxm.disp_sync[gxm.back_idx],
                                                &gxm.disp_data[gxm.back_idx]));
    gxm.ring_frame_open = 0;
    gxm.front_idx = gxm.back_idx;
    gxm.back_idx = (gxm.back_idx + 1u) % VITA_DISP_BUFFERS;
}

void vita_gxm_read_front_pixels(uint32_t *dst_abgr, int dst_pitch_bytes) {
    if (!gxm.initialized || !dst_abgr || dst_pitch_bytes < VITA_SCREEN_W * 4) return;
    sceGxmFinish(gxm.ctx);
    const uint8_t *src = (const uint8_t *)gxm.disp_buf[gxm.front_idx].ptr;
    uint8_t *dst = (uint8_t *)dst_abgr;
    for (int y = 0; y < VITA_SCREEN_H; y++) {
        memcpy(dst + (size_t)y * (size_t)dst_pitch_bytes,
               src + (size_t)y * (size_t)(VITA_SCREEN_W * 4),
               (size_t)(VITA_SCREEN_W * 4));
    }
}

#endif /* EGG_VITA */
