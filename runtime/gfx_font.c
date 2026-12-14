/* Extra message font glyphs for multilingual Steam text translations (gfx_font.h).
 *
 * The game draws text letter by letter into 4-bit tile buffers in RAM via main 0x0203d518 (draw glyph) and
 * main 0x0203d4fc (advance width). When Steam translations introduce characters missing from the DS ROM's
 * msgcmn.fnt (such as Spanish accents, inverted punctuation, or CJK/Korean glyphs via fallback TTF faces),
 * rt_font_draw_glyph and rt_font_advance synthesize native 2bpp glyphs using either loaded fallback TTF faces
 * or the built-in accented Latin pixel bitmaps. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "dispatch.h"
#include "gfx_font.h"
#include "gfx_rom.h"
#include "rt.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "third_party/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define DRAW_GLYPH GAME_ADDR(0x0203d518u, 0x0203d548u)
#define ADVANCE GAME_ADDR(0x0203d4fcu, 0x0203d52cu)
#define FONTS 4
#define GLYPH_W 16 /* pixels of a glyph row the game draws */
#define HEIGHT_MAX 16

typedef struct Glyph {
    uint32_t gen;                         /* built for this generation of its font (0: not yet) */
    int adv;
    uint8_t native[HEIGHT_MAX][GLYPH_W];  /* pixel values 0-3 */
} Glyph;

typedef struct Font {
    char path[128];
    int height, count, cell_w;
    uint16_t ascii[128];
    uint32_t *chars;                      /* by glyph: a character, 0 none */
    Glyph *glyphs;
    uint32_t gen, data;                   /* data: the font file in RAM */
    int small;                            /* 1 for msg/small/msgcmn.fnt */
    uint32_t *extra;                      /* characters past the font's own (gfxfont_extra) */
    Glyph *extra_glyphs;
    int extra_count, extra_cap;
    uint16_t *extra_of;                   /* by character (BMP): its extra index + 1, 0 none */
} Font;

static Font fonts[FONTS];
static int font_count;

/* Fallback TrueType faces for extra characters (optional on Vita if bundled or placed on ux0:). */
typedef struct Face { uint8_t *data; stbtt_fontinfo info; int ascent, descent; } Face;
#define FACES 6
static Face faces[FACES];
static int face_count;
static SDL_AtomicInt extras_on;
static SDL_InitState extra_lock_init;
static SDL_Mutex *extra_lock;

static SDL_Mutex *get_extra_lock(void) {
    if (SDL_ShouldInit(&extra_lock_init)) {
        extra_lock = SDL_CreateMutex();
        SDL_SetInitialized(&extra_lock_init, true);
    }
    return extra_lock;
}

static Font *font_for(const char *path) {
    for (int i = 0; i < font_count; i++) {
        if (!strcmp(fonts[i].path, path)) return &fonts[i];
    }
    const GfxFile *file = gfx_find(path);
    if (!file || font_count == FONTS) return NULL;
    GfxBlob b = gfx_open(file);
    GfxFont gf;
    Font *f = NULL;
    if (gfx_read_font(&b, &gf) && gf.height <= HEIGHT_MAX && gf.bpp == 2) {
        f = &fonts[font_count++];
        memset(f, 0, sizeof *f);
        snprintf(f->path, sizeof f->path, "%s", path);
        f->small = strstr(path, "/small/") != NULL;
        f->height = gf.height, f->count = gf.count, f->cell_w = gf.cell_w;
        f->gen = 1;
        f->chars = calloc((size_t)gf.count, sizeof *f->chars);
        f->glyphs = calloc((size_t)gf.count, sizeof *f->glyphs);
        for (int c = 0; c < 128; c++) f->ascii[c] = (uint16_t)gfx_le16(gf.data + 12 + c * 2);
        for (int c = 32; c < 127; c++) {
            if (f->ascii[c] < gf.count && !f->chars[f->ascii[c]]) f->chars[f->ascii[c]] = (uint32_t)c;
        }
    }
    gfx_close(&b);
    return f;
}

int gfxfont_fallback(const char *file) {
    size_t n;
    void *data = face_count < FACES ? SDL_LoadFile(file, &n) : NULL;
    if (!data) return 0;
    Face *fc = &faces[face_count];
    int at = stbtt_GetFontOffsetForIndex(data, 0), gap;
    if (at < 0 || !stbtt_InitFont(&fc->info, data, at)) {
        SDL_free(data);
        return 0;
    }
    fc->data = data;
    stbtt_GetFontVMetrics(&fc->info, &fc->ascent, &fc->descent, &gap);
    if (fc->ascent <= fc->descent) fc->ascent = fc->descent + 1;
    face_count++;
    return 1;
}

/* Fixed glyph number for character c so text in RAM / save states stays deterministic across sessions. */
static int extra_number(uint32_t c) {
    if (c >= 0xE000 && c <= 0xEFFF) return -1;
    return c < 0x1000 ? 0xE000 + (int)c : c <= 0xFFFD ? (int)c : -1;
}

static Glyph *extra_glyph(Font *f, int i);

static Glyph *extra_for(Font *f, int g) {
    uint32_t c = g >= 0xE000 && g <= 0xEFFF ? (uint32_t)(g - 0xE000) : (uint32_t)g;
    if (g > 0xFFFF || !f->extra_of || !f->extra_of[c]) return NULL;
    return extra_glyph(f, f->extra_of[c] - 1);
}

/* Built-in pixel bitmap fallback for Spanish/German/Italian/French accented glyphs when no TTF face is loaded
 * (essential on PS Vita where no system TTF directory exists). */
typedef struct BuiltinGlyph { uint32_t cp; const char *rows[8]; } BuiltinGlyph;
static const BuiltinGlyph builtin_extra_glyphs[] = {
    {0x00A1, {".#.", "...", ".#.", ".#.", ".#.", ".#.", ".#.", "..."}}, /* ¡ */
    {0x00AA, {".##.", "#..#", ".###", "....", "####", "....", "....", "...."}}, /* ª */
    {0x00B1, {"....", "..#.", ".###", "..#.", "....", ".###", "....", "...."}}, /* ± */
    {0x00B4, {"..#.", ".#..", "....", "....", "....", "....", "....", "...."}}, /* ´ */
    {0x00BA, {".##.", "#..#", ".##.", "....", "####", "....", "....", "...."}}, /* º */
    {0x00BF, {"...", ".#.", "...", ".#.", "#..", "#.#", ".##", "..."}}, /* ¿ */
    {0x00C0, {".#..", "..#.", ".##.", "#..#", "####", "#..#", "#..#", "...."}}, /* À */
    {0x00C1, {"..#.", ".#..", ".##.", "#..#", "####", "#..#", "#..#", "...."}}, /* Á */
    {0x00C4, {"#..#", "....", ".##.", "#..#", "####", "#..#", "#..#", "...."}}, /* Ä */
    {0x00C8, {".#..", "..#.", "####", "#...", "###.", "#...", "####", "...."}}, /* È */
    {0x00C9, {"..#.", ".#..", "####", "#...", "###.", "#...", "####", "...."}}, /* É */
    {0x00CC, {"#..", ".#.", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Ì */
    {0x00CD, {"..#", ".#.", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Í */
    {0x00D1, {".##.", "....", "#..#", "##.#", "#.##", "#..#", "#..#", "...."}}, /* Ñ */
    {0x00D2, {".#..", "..#.", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ò */
    {0x00D3, {"..#.", ".#..", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ó */
    {0x00D6, {"#..#", "....", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ö */
    {0x00D9, {".#..", "..#.", "#..#", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ù */
    {0x00DA, {"..#.", ".#..", "#..#", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ú */
    {0x00DC, {"#..#", "....", "#..#", "#..#", "#..#", "#..#", ".##.", "...."}}, /* Ü */
    {0x00DF, {".##.", "#..#", "#.#.", "#..#", "#..#", "#..#", "#.#.", "...."}}, /* ß */
    {0x00E0, {".#..", "..#.", ".###", "...#", ".###", "#..#", ".###", "...."}}, /* à */
    {0x00E1, {"..#.", ".#..", ".###", "...#", ".###", "#..#", ".###", "...."}}, /* á */
    {0x00E2, {".##.", "#..#", ".###", "...#", ".###", "#..#", ".###", "...."}}, /* â */
    {0x00E4, {"#..#", "....", ".###", "...#", ".###", "#..#", ".###", "...."}}, /* ä */
    {0x00E7, {"....", "....", ".###", "#...", "#...", ".###", "..#.", ".##."}}, /* ç */
    {0x00E8, {".#..", "..#.", ".##.", "#..#", "####", "#...", ".###", "...."}}, /* è */
    {0x00E9, {"..#.", ".#..", ".##.", "#..#", "####", "#...", ".###", "...."}}, /* é */
    {0x00EA, {".##.", "#..#", ".##.", "#..#", "####", "#...", ".###", "...."}}, /* ê */
    {0x00EC, {"#.", ".#", "#.", "#.", "#.", "#.", "#.", ".."}}, /* ì */
    {0x00ED, {".#", "#.", ".#", ".#", ".#", ".#", ".#", ".."}}, /* í */
    {0x00F1, {".#.#", "#.#.", "###.", "#..#", "#..#", "#..#", "#..#", "...."}}, /* ñ */
    {0x00F2, {".#..", "..#.", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* ò */
    {0x00F3, {"..#.", ".#..", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* ó */
    {0x00F4, {".##.", "#..#", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* ô */
    {0x00F6, {"#..#", "....", ".##.", "#..#", "#..#", "#..#", ".##.", "...."}}, /* ö */
    {0x00F9, {".#..", "..#.", "#..#", "#..#", "#..#", "#..#", ".###", "...."}}, /* ù */
    {0x00FA, {"..#.", ".#..", "#..#", "#..#", "#..#", "#..#", ".###", "...."}}, /* ú */
    {0x00FC, {"#..#", "....", "#..#", "#..#", "#..#", "#..#", ".###", "...."}}, /* ü */
    {0x2013, {"....", "....", "....", "####", "....", "....", "....", "...."}}, /* – */
    {0x2014, {".....", ".....", ".....", "#####", ".....", ".....", ".....", "....."}}, /* — */
    {0x2018, {".#", "#.", "#.", "..", "..", "..", "..", ".."}}, /* ‘ */
    {0x2019, {"#.", "#.", ".#", "..", "..", "..", "..", ".."}}, /* ’ */
    {0x201A, {"..", "..", "..", "..", "..", "#.", "#.", ".#"}}, /* ‚ */
    {0x201C, {".#.#", "#.#.", "#.#.", "....", "....", "....", "....", "...."}}, /* “ */
    {0x201D, {"#.#.", "#.#.", ".#.#", "....", "....", "....", "....", "...."}}, /* ” */
    {0x201E, {"....", "....", "....", "....", "....", "#.#.", "#.#.", ".#.#"}}, /* „ */
};

static const BuiltinGlyph *find_builtin_extra(uint32_t cp) {
    for (size_t i = 0; i < SDL_arraysize(builtin_extra_glyphs); i++) {
        if (builtin_extra_glyphs[i].cp == cp) return &builtin_extra_glyphs[i];
    }
    return NULL;
}

static int render_builtin_extra(const Font *f, const BuiltinGlyph *bg, uint8_t native[HEIGHT_MAX][GLYPH_W]) {
    int h = f->height;
    int gw = (int)strlen(bg->rows[0]);
    if (gw > GLYPH_W - 2) gw = GLYPH_W - 2;
    int y0 = h > 9 ? (h - 9) / 2 : 0;
    for (int r = 0; r < 8 && y0 + r < h; r++) {
        for (int c = 0; c < gw; c++) {
            if (bg->rows[r][c] == '#') {
                native[y0 + r][c] = 1;
                if (c + 1 < GLYPH_W && !native[y0 + r][c + 1]) native[y0 + r][c + 1] = 3;
                if (y0 + r + 1 < h && !native[y0 + r + 1][c]) native[y0 + r + 1][c] = 3;
                if (y0 + r + 1 < h && c + 1 < GLYPH_W && !native[y0 + r + 1][c + 1]) native[y0 + r + 1][c + 1] = 3;
            }
        }
    }
    return SDL_clamp(gw + 2, 2, GLYPH_W);
}

int gfxfont_extra(int small, uint32_t c) {
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    Font *f = font_for(small ? "msg/small/msgcmn.fnt" : "msg/big/msgcmn.fnt");
    int g = extra_number(c);
    if (!f || g < 0) {
        SDL_UnlockMutex(mtx);
        return -1;
    }
    if (!f->extra_of && !(f->extra_of = calloc(0x10000, sizeof *f->extra_of))) {
        SDL_UnlockMutex(mtx);
        return -1;
    }
    if (f->extra_of[c]) {
        SDL_UnlockMutex(mtx);
        return g;
    }
    int have = 0;
    for (int k = 0; !have && k < face_count; k++) have = stbtt_FindGlyphIndex(&faces[k].info, (int)c) != 0;
    if (!have && find_builtin_extra(c)) have = 1;
    if (!have || f->extra_count == 0xFFFF) {
        SDL_UnlockMutex(mtx);
        return -1;
    }
    if (f->extra_count == f->extra_cap) {
        int cap = f->extra_cap ? f->extra_cap * 2 : 256;
        uint32_t *e = realloc(f->extra, (size_t)cap * sizeof *e);
        if (e) f->extra = e;
        Glyph *ng = e ? realloc(f->extra_glyphs, (size_t)cap * sizeof *ng) : NULL;
        if (!ng) {
            SDL_UnlockMutex(mtx);
            return -1;
        }
        memset(ng + f->extra_cap, 0, (size_t)(cap - f->extra_cap) * sizeof *ng);
        f->extra_glyphs = ng, f->extra_cap = cap;
    }
    f->extra[f->extra_count] = c;
    f->extra_of[c] = (uint16_t)(f->extra_count + 1);
    f->extra_count++;
    SDL_SetAtomicInt(&extras_on, 1);
    SDL_UnlockMutex(mtx);
    return g;
}

void gfxfont_extra_reset(void) {
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    for (int i = 0; i < font_count; i++) {
        Font *f = &fonts[i];
        for (int k = 0; k < f->extra_count; k++) f->extra_glyphs[k].gen = 0;
        f->extra_count = 0;
        if (f->extra_of) memset(f->extra_of, 0, 0x10000 * sizeof *f->extra_of);
    }
    for (int k = 0; k < face_count; k++) SDL_free(faces[k].data);
    face_count = 0;
    SDL_SetAtomicInt(&extras_on, 0);
    SDL_UnlockMutex(mtx);
}

int gfxfont_extra_native(int small, int g, int *adv_out, uint8_t out[16][16]) {
    if (g < GFXFONT_EXTRA || g > 0xFFFF) return 0;
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    Font *f = NULL;
    for (int i = 0; i < font_count; i++) {
        if (fonts[i].small == !!small) {
            f = &fonts[i];
            break;
        }
    }
    if (!f) {
        SDL_UnlockMutex(mtx);
        return 0;
    }
    if (!f->gen) f->gen = 1;
    Glyph *gl = extra_for(f, g);
    if (!gl) {
        SDL_UnlockMutex(mtx);
        return 0;
    }
    if (adv_out) *adv_out = gl->adv;
    if (out) memcpy(out, gl->native, sizeof gl->native);
    SDL_UnlockMutex(mtx);
    return 1;
}

int gfxfont_extras(void) { return SDL_GetAtomicInt(&extras_on); }

static int ttf_glyph_native(const Font *f, const stbtt_fontinfo *info, int ascent, int descent, int gi, uint8_t *px) {
    int h = f->height, w = GLYPH_W, rows = h;
    float k = (float)(f->height - 2) / (float)(ascent - descent);
    float base = 1.0f + (float)(h - 2) / 2.0f + (float)(ascent + descent) / 2.0f * k;
    float shift = base - floorf(base);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBoxSubpixel(info, gi, k, k, 0, shift, &x0, &y0, &x1, &y1);
    uint8_t letter[HEIGHT_MAX * GLYPH_W] = {0};
    if (x1 > x0 && y1 > y0) {
        int bw = x1 - x0, bh = y1 - y0;
        uint8_t *bmp = malloc((size_t)bw * bh);
        if (bmp) {
            stbtt_MakeGlyphBitmapSubpixel(info, bmp, bw, bh, bw, k, k, 0, shift, gi);
            int top = (int)floorf(base) + y0;
            for (int j = 0; j < bh; j++) {
                for (int i = 0; i < bw; i++) {
                    int x = x0 + i, y = top + j;
                    if (x >= 0 && y >= 0 && x < w && y < rows && bmp[j * bw + i] >= 64) letter[y * w + x] = 1;
                }
            }
            free(bmp);
        }
    }
    uint8_t right[HEIGHT_MAX * GLYPH_W] = {0};
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < w; x++) {
            for (int i = 0; i <= 1 && i <= x && !right[y * w + x]; i++) right[y * w + x] = letter[y * w + x - i];
        }
    }
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < w; x++) {
            int shadow = 0;
            for (int j = 0; j <= 1 && j <= y && !shadow; j++) shadow = right[(y - j) * w + x];
            px[y * w + x] = letter[y * w + x] ? 1 : shadow ? 3 : 0;
        }
    }
    int aw, lsb;
    stbtt_GetGlyphHMetrics(info, gi, &aw, &lsb);
    return SDL_clamp((int)lroundf((float)aw * k) + 1, 1, GLYPH_W);
}

static Glyph *extra_glyph(Font *f, int i) {
    Glyph *gl = &f->extra_glyphs[i];
    if (gl->gen == f->gen) return gl;
    int h = f->height, gi = 0;
    const stbtt_fontinfo *info = NULL;
    int ascent = 0, descent = 0;
    for (int k = 0; !info && k < face_count; k++) {
        if ((gi = stbtt_FindGlyphIndex(&faces[k].info, (int)f->extra[i]))) {
            info = &faces[k].info, ascent = faces[k].ascent, descent = faces[k].descent;
        }
    }
    gl->gen = f->gen;
    memset(gl->native, 0, sizeof gl->native);
    gl->adv = 0;
    if (!info) {
        const BuiltinGlyph *bg = find_builtin_extra(f->extra[i]);
        if (bg) gl->adv = render_builtin_extra(f, bg, gl->native);
        return gl;
    }
    uint8_t px[GLYPH_W * HEIGHT_MAX];
    gl->adv = ttf_glyph_native(f, info, ascent, descent, gi, px);
    for (int y = 0; y < h; y++) memcpy(gl->native[y], px + y * GLYPH_W, GLYPH_W);
    return gl;
}

static Glyph *glyph(Font *f, int g) {
    if (g >= GFXFONT_EXTRA) return extra_for(f, g);
    if (g < 0 || g >= f->count) return NULL;
    Glyph *gl = &f->glyphs[g];
    if (gl->gen == f->gen) return gl;
    int h = f->height;
    gl->gen = f->gen;
    memset(gl->native, 0, sizeof gl->native);
    uint32_t rec = f->data + rt_r32(f->data + GFX_FONT_TABLE + 4u * (uint32_t)g);
    int bpr = (int)rt_r8(rec + 1);
    gl->adv = (int)rt_r8(rec);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < GLYPH_W && x < bpr * 4; x++) {
            gl->native[y][x] = (uint8_t)(rt_r8(rec + 2 + (uint32_t)(y * bpr + x / 4)) >> (x % 4 * 2) & 3);
        }
    }
    return gl;
}

/* ---- game call wrappers ---- */

static Font *font_at(uint32_t data) {
    if (!data) return NULL;
    int height = (int)rt_r8(data + 8), count = (int)rt_r16(data + 10);
    for (int i = 0; i < font_count; i++) {
        Font *f = &fonts[i];
        if (f->height != height || f->count != count) continue;
        f->data = data;
        return f;
    }
    return NULL;
}

void rt_font_draw_glyph(CPU *cpu) {
    int is_extra = (int)R[3] >= GFXFONT_EXTRA;
    int on = SDL_GetAtomicInt(&extras_on) || is_extra;
    Font *f = on ? font_at(rt_r32(R[0])) : NULL;
    if (!f || !is_extra) {
        rt_call_wrapped(cpu, "main", DRAW_GLYPH);
        return;
    }
    uint32_t buf = R[1], wt = R[2], sp = R[13];
    int x = (int)rt_r16(sp), y = (int)rt_r16(sp + 4), color = (int)rt_r8(sp + 8);
    SDL_Mutex *emtx = get_extra_lock();
    SDL_LockMutex(emtx);
    Glyph *gl = glyph(f, (int)R[3]);
    if (!gl) {
        SDL_UnlockMutex(emtx);
        R[0] = 0;
        return;
    }
    uint8_t native_copy[HEIGHT_MAX][GLYPH_W];
    int adv_copy = gl->adv;
    memcpy(native_copy, gl->native, sizeof native_copy);
    SDL_UnlockMutex(emtx);

    int h = f->height;
    int tx0 = x >> 3, ty0 = y >> 3;
    uint32_t shadow = color == 6 ? 0x000F000Fu : 0x11111111u;
    uint32_t add = (uint32_t)((2 * color + 1) & 0xFF) * 0x11111111u;
    uint32_t at = buf + (uint32_t)tx0 * 32 + (uint32_t)(y & 7) * 4 + (uint32_t)ty0 * wt * 32;
    int s = (x & 7) * 4;
    for (int row = 0; row < h; row++) {
        const uint8_t *nrow = native_copy[row];
        uint32_t lo = 0, hi = 0;
        for (int i = 0; i < 8; i++) lo |= (uint32_t)nrow[i] << 4 * i, hi |= (uint32_t)nrow[8 + i] << 4 * i;
        if (lo | hi) {
            uint32_t words[3] = {lo << s, hi << s | (s ? lo >> (32 - s) : 0), s ? hi >> (32 - s) : 0};
            for (int i = 0; i < 3; i++) {
                uint32_t w = words[i];
                if (!w) continue;
                uint32_t m3 = ((w + 0x11111111u) & 0x44444444u) >> 2;
                m3 *= 15;
                uint32_t keep = shadow & m3, v = w & ~m3;
                uint32_t m12 = ((((v & 0x77777777u) + 0x77777777u) | v) & 0x88888888u) >> 3;
                m12 *= 15;
                v = (v + (add & m12)) | keep;
                uint32_t a = at + 32u * (uint32_t)i;
                rt_w32(a, (rt_r32(a) & ~m12) | v);
            }
        }
        at += (y + row + 1) & 7 ? 4 : (wt - 1) * 32 + 4;
    }
    R[0] = (uint32_t)adv_copy;
}

static uint32_t utf8_next(const char **p) {
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = *s++;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more) c &= 0x3Fu >> more;
    while (more-- && (*s & 0xC0) == 0x80) c = c << 6 | (*s++ & 0x3F);
    *p = (const char *)s;
    return c;
}

int gfxfont_game_text(CPU *cpu, uint32_t slot, uint32_t buf, int wt, const char *text, int x, int y, int colour) {
    uint32_t data = rt_r32(slot);
    if (!data) return 0;
    const Font *f = font_at(data);
    int count = (int)rt_r16(data + 10), glyphs[64], adv[64], space[64], n = 0, width = x, spaces = 0;
    for (const char *p = text; *p;) {
        if (n == 64) return 0;
        uint32_t c = utf8_next(&p), g = c < 128 ? rt_r16(data + 12 + 2 * c) : 0xFFFF;
        for (int i = 0; f && f->chars && g == 0xFFFF && i < f->count; i++) if (f->chars[i] == c) g = (uint32_t)i;
        if (g >= (uint32_t)count) return 0;
        glyphs[n] = (int)g, adv[n] = (int)rt_call_game(cpu, ADVANCE, slot, g, 0), space[n] = c == ' ', spaces += c == ' ';
        width += adv[n++];
    }
    for (int i = 0; width > wt * 8 && spaces && i < n * 8; i++) {
        int k = i % n;
        if (space[k] && adv[k] > 1) adv[k]--, width--;
    }
    if (width > wt * 8) return 0;
    for (int i = 0; i < n; i++) {
        R[13] -= 12;
        rt_w16(R[13], (uint16_t)x), rt_w16(R[13] + 4, (uint16_t)y), rt_w8(R[13] + 8, (uint8_t)colour);
        uint32_t lr = R[14];
        R[0] = slot, R[1] = buf, R[2] = (uint32_t)wt, R[3] = (uint32_t)glyphs[i];
        RT_CALL_ADDR(DRAW_GLYPH, 0xFFFF0000u);
        R[14] = lr;
        R[13] += 12;
        x += adv[i];
    }
    return 1;
}

void rt_font_advance(CPU *cpu) {
    int extra = (int)R[1] >= GFXFONT_EXTRA;
    Font *f = extra ? font_at(rt_r32(R[0])) : NULL;
    if (f) {
        SDL_Mutex *emtx = get_extra_lock();
        SDL_LockMutex(emtx);
        Glyph *gl = glyph(f, (int)R[1]);
        uint32_t adv = gl ? (uint32_t)gl->adv : 0u;
        SDL_UnlockMutex(emtx);
        R[0] = adv;
        return;
    }
    rt_call_wrapped(cpu, "main", ADVANCE);
}
