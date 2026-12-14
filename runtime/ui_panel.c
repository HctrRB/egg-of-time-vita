/* The runtime's own panels, drawn as the game draws its menus (System Settings, the start-up screens): see
 * ui_panel.h. */
#include <SDL3/SDL.h>

#include "ui_panel.h"
#include "video.h"

const UiStyle UI_BAR = {{57, 66, 74}, {206, 206, 214}, {57, 66, 74}, {165, 165, 173}, {99, 107, 115},
                         {123, 132, 140}, {57, 66, 74}, 16};
const UiStyle UI_BUTTON = {{8, 16, 16}, {99, 99, 99}, {8, 16, 16}, {82, 82, 82}, {49, 49, 57},
                            {57, 62, 66}, {28, 34, 36}, 9};
const UiStyle UI_BUTTON_LIT = {{49, 49, 49}, {214, 214, 214}, {49, 49, 49}, {181, 181, 181}, {140, 140, 140},
                                {140, 140, 148}, {90, 99, 107}, 16};

uint32_t ui_rgb(int r, int g, int b) {
    r = SDL_clamp(r, 0, 255), g = SDL_clamp(g, 0, 255), b = SDL_clamp(b, 0, 255);
    return 0xFF000000u | (uint32_t)b << 16 | (uint32_t)g << 8 | (uint32_t)r;
}

static uint32_t noise(int x, int y) { /* fixed per pixel, so the texture does not shimmer */
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

void ui_panel(uint32_t *s, UiRect r, const UiStyle *st) { ui_panel_in(s, SCREEN_W, r, st); }

void ui_panel_in(uint32_t *s, int stride, UiRect r, const UiStyle *st) {
    if (r.w <= 0 || r.h <= 0) return;
    const uint32_t edge_px = ui_rgb(st->edge.r, st->edge.g, st->edge.b);
    const uint32_t rim_lit_px = ui_rgb(st->rim_lit.r, st->rim_lit.g, st->rim_lit.b);
    const uint32_t rim_shade_px = ui_rgb(st->rim_shade.r, st->rim_shade.g, st->rim_shade.b);
    const uint32_t in_lit_px = ui_rgb(st->inner_lit.r, st->inner_lit.g, st->inner_lit.b);
    const uint32_t in_shade_px = ui_rgb(st->inner_shade.r, st->inner_shade.g, st->inner_shade.b);
    const uint32_t n_span = (uint32_t)(2 * st->noise + 1);
    const int n_bias = st->noise;
    for (int y = 0; y < r.h; y++) {
        uint32_t *row = &s[(r.y + y) * stride + r.x];
        const int top = y, bottom = r.h - 1 - y;
        const int dy = top < bottom ? top : bottom;
        const int base_r = st->fill_top.r + (st->fill_bottom.r - st->fill_top.r) * y / r.h;
        const int base_g = st->fill_top.g + (st->fill_bottom.g - st->fill_top.g) * y / r.h;
        const int base_b = st->fill_top.b + (st->fill_bottom.b - st->fill_top.b) * y / r.h;
        for (int x = 0; x < r.w; x++) {
            const int left = x, right = r.w - 1 - x;
            const int dx = left < right ? left : right;
            const int d = dx < dy ? dx : dy;
            if (d == 0) {
                row[x] = edge_px;
            } else if (d == 1) {
                const int lit = (left < top ? left : top) <= (right < bottom ? right : bottom);
                row[x] = lit ? rim_lit_px : rim_shade_px;
            } else if (d == 2) {
                const int lit = (left < top ? left : top) <= (right < bottom ? right : bottom);
                row[x] = lit ? in_lit_px : in_shade_px;
            } else {
                const uint32_t h = noise(r.x + x, r.y + y);
                const int n = (int)(((h & 0xFFFFu) * n_span) >> 16) - n_bias;
                row[x] = ui_rgb(base_r + n, base_g + n, base_b + n);
            }
        }
    }
}

void ui_frame(uint32_t *s, UiRect r, uint32_t color) { ui_frame_in(s, SCREEN_W, r, color); }

void ui_frame_in(uint32_t *s, int stride, UiRect r, uint32_t color) {
    for (int y = r.y; y < r.y + r.h; y++) {
        for (int x = r.x; x < r.x + r.w; x++) {
            if (x - r.x < 2 || r.x + r.w - x <= 2 || y - r.y < 2 || r.y + r.h - y <= 2) s[y * stride + x] = color;
        }
    }
}
