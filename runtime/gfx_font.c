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
#include "ui_font.h"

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
    uint8_t valid;
    uint8_t native[HEIGHT_MAX][GLYPH_W];  /* pixel values 0-3 */
} Glyph;

typedef struct Font {
    char path[128];
    int height, count, cell_w;
    uint16_t ascii[128];
    uint32_t *chars;                      /* by glyph: Unicode code point, 0 none */
    uint8_t *rom_adv;                     /* original advance width from ROM font */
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

/* tools/font/fusion_tables.py: sorted BMP key + 11 bytes (9x9) + 7 bytes (7x7). */
enum { PIXEL_RECORD = 20 };
static uint8_t *pixel_data;
static size_t pixel_count;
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

static void register_eur_chars(Font *f) {
    typedef struct Map { uint16_t g; uint32_t cp; } Map;
    static const Map eur_big[] = {
        {25, 0x00E9}, {59, 0x00E8}, {60, 0x00E0}, {64, 0x00EA}, {74, 0x00E2},
        {78, 0x00C9}, {79, 0x00F4}, {84, 0x00E7}, {87, 0x00EE}, {92, 0x00F9},
        {95, 0x00C2}, {97, 0x0153}, {99, 0x00FB}, {100, 0x00AB}, {101, 0x00BB},
        {103, 0x00B0}, {104, 0x00C0}, {105, 0x00C7}, {108, 0x00B2}, {109, 0x00EF},
        {115, 0x00CA}, {116, 0x00D4}, {119, 0x0152}, {124, 0x00ED}, {129, 0x00FA},
        {136, 0x00F6}, {143, 0x00B3},
    };
    static const Map eur_small[] = {
        {24, 0x00E9}, {52, 0x00E8}, {56, 0x00C9}, {60, 0x00B2}, {69, 0x00E0},
        {70, 0x00EA}, {77, 0x0152}, {83, 0x00E7}, {84, 0x00E2}, {85, 0x00EE},
        {88, 0x0153}, {89, 0x00F4}, {92, 0x00EF}, {93, 0x00C2}, {95, 0x00F9},
        {96, 0x00F6}, {97, 0x00C7}, {99, 0x00B3},
    };
    if (rt_rom.code[3] != 'P') return;
    const Map *m = f->small ? eur_small : eur_big;
    size_t n = f->small ? SDL_arraysize(eur_small) : SDL_arraysize(eur_big);
    for (size_t i = 0; i < n; i++) {
        if ((int)m[i].g < f->count && !f->chars[m[i].g]) f->chars[m[i].g] = m[i].cp;
    }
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
        f->rom_adv = calloc((size_t)gf.count, sizeof *f->rom_adv);
        f->glyphs = calloc((size_t)gf.count, sizeof *f->glyphs);
        for (int g = 0; g < gf.count; g++) {
            const uint8_t *gr = gfx_font_glyph(&gf, g);
            if (gr) f->rom_adv[g] = gr[0];
        }
        for (int c = 0; c < 128; c++) f->ascii[c] = (uint16_t)gfx_le16(gf.data + 12 + c * 2);
        for (int c = 32; c < 127; c++) {
            if (f->ascii[c] < gf.count && !f->chars[f->ascii[c]]) f->chars[f->ascii[c]] = (uint32_t)c;
        }
        register_eur_chars(f);
    }
    gfx_close(&b);
    return f;
}

static void fonts_ensure_locked(void) {
    if (font_count >= 2) return;
    if (!gfx_find("msg/big/msgcmn.fnt")) gfx_list_files();
    font_for("msg/big/msgcmn.fnt");
    font_for("msg/small/msgcmn.fnt");
}

static int ascii_icmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return ca - cb;
    }
    return 0;
}

static int is_ascii_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int has_ci_substr(const char *s, const char *needle) {
    size_t n = strlen(needle);
    for (const char *p = s; *p; p++) {
        if (strlen(p) >= n && ascii_icmp(p, needle, n) == 0) return 1;
    }
    return 0;
}

static int has_region_tag(const char *s, const char *tag) {
    size_t n = strlen(tag);
    for (const char *p = s; *p; p++) {
        if (strlen(p) < n || ascii_icmp(p, tag, n) != 0) continue;
        int ok_prev = (p == s) || !is_ascii_alpha(p[-1]) || (p - s >= 3 && ascii_icmp(p - 3, "cjk", 3) == 0);
        int ok_next = !is_ascii_alpha(p[n]);
        if (ok_prev && ok_next) return 1;
    }
    return 0;
}

static void read_face_name(const stbtt_fontinfo *info, char *out, size_t cap) {
    static const int name_ids[] = {6, 4, 1};
    out[0] = '\0';
    for (size_t i = 0; i < SDL_arraysize(name_ids); i++) {
        int len = 0;
        const char *s = stbtt_GetFontNameString(info, &len, 3, 1, 0x0409, name_ids[i]);
        if (s && len >= 2) {
            size_t o = 0;
            for (int k = 1; k < len && o + 1 < cap; k += 2) {
                unsigned char hi = (unsigned char)s[k - 1], lo = (unsigned char)s[k];
                if (!hi && lo >= 0x20 && lo < 0x7F) out[o++] = (char)lo;
            }
            out[o] = '\0';
            if (o > 0) return;
        }
        s = stbtt_GetFontNameString(info, &len, 1, 0, 0, name_ids[i]);
        if (s && len > 0) {
            size_t o = 0;
            for (int k = 0; k < len && o + 1 < cap; k++) {
                unsigned char c = (unsigned char)s[k];
                if (c >= 0x20 && c < 0x7F) out[o++] = (char)c;
            }
            out[o] = '\0';
            if (o > 0) return;
        }
    }
}

static int face_matches_lang(const char *name, const char *lang) {
    if (!name || !*name || !lang || !*lang) return 0;
    if (!strcmp(lang, "zh-Hant"))
        return has_region_tag(name, "tc") || has_ci_substr(name, "hant") ||
               has_ci_substr(name, "jhenghei") || has_ci_substr(name, "mingliu");
    if (!strcmp(lang, "zh-Hans"))
        return has_region_tag(name, "sc") || has_ci_substr(name, "hans") ||
               has_ci_substr(name, "yahei") || has_ci_substr(name, "simsun");
    if (!strcmp(lang, "ko"))
        return has_region_tag(name, "kr") || has_ci_substr(name, "malgun") || has_ci_substr(name, "dotum");
    if (!strcmp(lang, "ja"))
        return has_region_tag(name, "jp") || has_ci_substr(name, "yugothic") || has_ci_substr(name, "msgothic");
    return 0;
}

static int pick_ttc_index(const uint8_t *data, size_t size, const char *lang, int *nfonts_out, char *name_out,
                          size_t name_cap) {
    int n = size >= 12u ? stbtt_GetNumberOfFonts(data) : 0;
    if (nfonts_out) *nfonts_out = n;
    name_out[0] = '\0';
    if (n <= 1) {
        stbtt_fontinfo info;
        int off0 = n == 1 ? stbtt_GetFontOffsetForIndex(data, 0) : -1;
        if (off0 >= 0 && (size_t)off0 + 12u <= size && stbtt_InitFont(&info, data, off0)) {
            read_face_name(&info, name_out, name_cap);
        }
        return 0;
    }
    for (int pass = 0; pass < 2 && lang && *lang; pass++) {
        for (int i = 0; i < n; i++) {
            int off = stbtt_GetFontOffsetForIndex(data, i);
            stbtt_fontinfo info;
            if (off < 0 || (size_t)off + 12u > size || !stbtt_InitFont(&info, data, off)) continue;
            char nm[128];
            read_face_name(&info, nm, sizeof nm);
            if (!pass && has_ci_substr(nm, "mono")) continue;
            if (face_matches_lang(nm, lang)) {
                snprintf(name_out, name_cap, "%s", nm);
                return i;
            }
        }
    }
    stbtt_fontinfo info;
    int off0 = stbtt_GetFontOffsetForIndex(data, 0);
    if (off0 >= 0 && (size_t)off0 + 12u <= size && stbtt_InitFont(&info, data, off0)) {
        read_face_name(&info, name_out, name_cap);
    }
    return 0;
}

static int sfnt_typo_metrics(const uint8_t *data, size_t size, int fontstart, int *ta_out, int *td_out) {
    if (fontstart < 0 || (size_t)fontstart + 12u > size) return 0;
    const uint8_t *hdr = data + fontstart;
    uint32_t nt = (uint32_t)(hdr[4] << 8 | hdr[5]);
    if ((size_t)fontstart + 12u + nt * 16u > size) return 0;
    for (uint32_t i = 0; i < nt; i++) {
        const uint8_t *rec = hdr + 12 + i * 16u;
        if (memcmp(rec, "OS/2", 4) != 0) continue;
        uint32_t off = ((uint32_t)rec[8] << 24) | ((uint32_t)rec[9] << 16) | ((uint32_t)rec[10] << 8) | rec[11];
        uint32_t len = ((uint32_t)rec[12] << 24) | ((uint32_t)rec[13] << 16) | ((uint32_t)rec[14] << 8) | rec[15];
        if (len < 72u || (uint64_t)off + 72u > size) return 0;
        const uint8_t *os2 = data + off;
        *ta_out = (int)(int16_t)(os2[68] << 8 | os2[69]);
        *td_out = (int)(int16_t)(os2[70] << 8 | os2[71]);
        return 1;
    }
    return 0;
}

int gfxfont_fallback_lang(const char *file, const char *lang) {
    if (!file || !*file || face_count >= FACES) return 0;
    size_t n = 0;
    void *data = SDL_LoadFile(file, &n);
    if (!data) {
        rt_log("font: cannot open %s (%s)", file, SDL_GetError());
        return 0;
    }
    Face *fc = &faces[face_count];
    int nfonts = 0;
    char face_name[128];
    int idx = pick_ttc_index((const uint8_t *)data, n, lang, &nfonts, face_name, sizeof face_name);
    int at = n >= 12u ? stbtt_GetFontOffsetForIndex(data, idx) : -1, gap = 0;
    if (at < 0 || (size_t)at + 12u > n || !stbtt_InitFont(&fc->info, data, at)) {
        rt_log("font: invalid TTF/TTC %s (face %d/%d)", file, idx, nfonts);
        SDL_free(data);
        return 0;
    }
    fc->data = data;
    stbtt_GetFontVMetrics(&fc->info, &fc->ascent, &fc->descent, &gap);
    float em_scale = stbtt_ScaleForMappingEmToPixels(&fc->info, 1.0f);
    int upem = em_scale > 0.0f ? (int)lroundf(1.0f / em_scale) : 1000;
    if (upem <= 0) upem = 1000;
    /* CJK fonts (e.g. Noto Sans CJK) often pad hhea ascent-descent to ~1.45*em; normalize to OS/2 typo box. */
    int ta = 0, td = 0;
    if (sfnt_typo_metrics((const uint8_t *)data, n, at, &ta, &td) && ta > td &&
        (fc->ascent - fc->descent) > (upem * 120) / 100 && (ta - td) < (fc->ascent - fc->descent)) {
        fc->ascent = ta;
        fc->descent = td;
    }
    if (fc->ascent - fc->descent > (upem * 130) / 100) {
        fc->ascent = (upem * 88) / 100;
        fc->descent = -(upem - fc->ascent);
    }
    if (fc->ascent <= fc->descent) fc->ascent = fc->descent + 1;
    face_count++;
    rt_log("font: loaded %s (face %d/%d: %s, span=%d, upem=%d)", file, idx, nfonts,
           face_name[0] ? face_name : "default", fc->ascent - fc->descent, upem);
    return 1;
}

int gfxfont_fallback(const char *file) { return gfxfont_fallback_lang(file, NULL); }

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

/* Crisp 1bpp glyph overrides modeled on ui_font.c (SELECT reference) with width <= ROM advance. */
typedef struct CrispGlyph { uint32_t cp; const char *rows[UI_FONT_H]; } CrispGlyph;

static const CrispGlyph big_tight_glyphs[] = {
    {'/', {"..#", "..#", ".#.", ".#.", ".#.", "#..", "#..", "..."}},
    {'?', {"##.", "..#", "..#", ".#.", ".#.", "...", ".#.", "..."}},
    {'_', {"...", "...", "...", "...", "...", "...", "...", "###"}},
    {0x00BF, {"...", ".#.", "...", ".#.", "#..", "#.#", ".#.", "..."}}, /* ¿ */
};

static const CrispGlyph small_tight_glyphs[] = {
    {' ', {".", ".", ".", ".", ".", ".", ".", "."}},
    {'"', {"#.#", "#.#", "...", "...", "...", "...", "...", "..."}},
    {'/', {"..#", "..#", ".#.", ".#.", ".#.", "#..", "#..", "..."}},
    {'?', {"##.", "..#", ".#.", ".#.", "...", "...", ".#.", "..."}},
    {'_', {"...", "...", "...", "...", "...", "...", "...", "###"}},
    {'A', {".#.", "#.#", "#.#", "###", "#.#", "#.#", "#.#", "..."}},
    {'B', {"##.", "#.#", "#.#", "##.", "#.#", "#.#", "##.", "..."}},
    {'C', {".##", "#..", "#..", "#..", "#..", "#..", ".##", "..."}},
    {'D', {"##.", "#.#", "#.#", "#.#", "#.#", "#.#", "##.", "..."}},
    {'E', {"###", "#..", "#..", "##.", "#..", "#..", "###", "..."}},
    {'F', {"###", "#..", "#..", "##.", "#..", "#..", "#..", "..."}},
    {'G', {".##", "#..", "#..", "#.#", "#.#", "#.#", ".##", "..."}},
    {'H', {"#.#", "#.#", "#.#", "###", "#.#", "#.#", "#.#", "..."}},
    {'J', {"..#", "..#", "..#", "..#", "#.#", "#.#", ".#.", "..."}},
    {'K', {"#.#", "#.#", "##.", "#..", "##.", "#.#", "#.#", "..."}},
    {'L', {"#..", "#..", "#..", "#..", "#..", "#..", "###", "..."}},
    {'O', {".#.", "#.#", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}},
    {'P', {"##.", "#.#", "#.#", "##.", "#..", "#..", "#..", "..."}},
    {'Q', {".#.", "#.#", "#.#", "#.#", "#.#", "##.", ".##", "..."}},
    {'R', {"##.", "#.#", "#.#", "##.", "#.#", "#.#", "#.#", "..."}},
    {'S', {".##", "#..", "#..", ".#.", "..#", "..#", "##.", "..."}},
    {'U', {"#.#", "#.#", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}},
    {'V', {"#.#", "#.#", "#.#", "#.#", "#.#", ".#.", ".#.", "..."}},
    {'X', {"#.#", "#.#", "#.#", ".#.", "#.#", "#.#", "#.#", "..."}},
    {'Z', {"###", "..#", "..#", ".#.", "#..", "#..", "###", "..."}},
    {'a', {"...", "...", ".##", "..#", ".##", "#.#", ".##", "..."}},
    {'b', {"#..", "#..", "##.", "#.#", "#.#", "#.#", "##.", "..."}},
    {'d', {"..#", "..#", ".##", "#.#", "#.#", "#.#", ".##", "..."}},
    {'e', {"...", "...", ".#.", "#.#", "###", "#..", ".##", "..."}},
    {'g', {"...", "...", ".##", "#.#", "#.#", ".##", "..#", "##."}},
    {'h', {"#..", "#..", "##.", "#.#", "#.#", "#.#", "#.#", "..."}},
    {'n', {"...", "...", "##.", "#.#", "#.#", "#.#", "#.#", "..."}},
    {'o', {"...", "...", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}},
    {'p', {"...", "...", "##.", "#.#", "#.#", "##.", "#..", "#.."}},
    {'q', {"...", "...", ".##", "#.#", "#.#", ".##", "..#", "..#"}},
    {'r', {"..", "..", "##", "#.", "#.", "#.", "#.", ".."}},
    {'s', {"...", "...", ".##", "#..", ".#.", "..#", "##.", "..."}},
    {'u', {"...", "...", "#.#", "#.#", "#.#", "#.#", ".##", "..."}},
    {'y', {"...", "...", "#.#", "#.#", "#.#", ".##", "..#", "##."}},
    {'z', {"...", "...", "###", "..#", ".#.", "#..", "###", "..."}},
    {0x00BF, {"...", ".#.", "...", ".#.", "#..", "#.#", ".#.", "..."}}, /* ¿ */
    {0x00C0, {"#..", ".#.", ".#.", "#.#", "###", "#.#", "#.#", "..."}}, /* À */
    {0x00C1, {"..#", ".#.", ".#.", "#.#", "###", "#.#", "#.#", "..."}}, /* Á */
    {0x00C2, {".#.", "#.#", ".#.", "#.#", "###", "#.#", "#.#", "..."}}, /* Â */
    {0x00C4, {"#.#", "...", ".#.", "#.#", "###", "#.#", "#.#", "..."}}, /* Ä */
    {0x00C7, {".##", "#..", "#..", "#..", "#..", "#..", ".##", ".#."}}, /* Ç */
    {0x00C8, {"#..", ".#.", "###", "#..", "##.", "#..", "###", "..."}}, /* È */
    {0x00C9, {"..#", ".#.", "###", "#..", "##.", "#..", "###", "..."}}, /* É */
    {0x00CA, {".#.", "#.#", "###", "#..", "##.", "#..", "###", "..."}}, /* Ê */
    {0x00CB, {"#.#", "...", "###", "#..", "##.", "#..", "###", "..."}}, /* Ë */
    {0x00CC, {"#..", ".#.", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Ì */
    {0x00CD, {"..#", ".#.", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Í */
    {0x00CE, {".#.", "#.#", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Î */
    {0x00CF, {"#.#", "...", "###", ".#.", ".#.", ".#.", "###", "..."}}, /* Ï */
    {0x00D1, {"###", "...", "#.#", "###", "#.#", "#.#", "#.#", "..."}}, /* Ñ */
    {0x00D2, {"#..", ".#.", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ò */
    {0x00D3, {"..#", ".#.", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ó */
    {0x00D4, {".#.", "#.#", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ô */
    {0x00D6, {"#.#", "...", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ö */
    {0x00D9, {"#..", ".#.", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ù */
    {0x00DA, {"..#", ".#.", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ú */
    {0x00DB, {".#.", "#.#", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Û */
    {0x00DC, {"#.#", "...", "#.#", "#.#", "#.#", "#.#", ".#.", "..."}}, /* Ü */
    {0x00DF, {".#.", "#.#", "#.#", "#.#", "#.#", "#.#", "#..", "..."}}, /* ß */
    {0x00E0, {"#..", ".#.", ".##", "..#", ".##", "#.#", ".##", "..."}}, /* à */
    {0x00E1, {"..#", ".#.", ".##", "..#", ".##", "#.#", ".##", "..."}}, /* á */
    {0x00E2, {".#.", "#.#", ".##", "..#", ".##", "#.#", ".##", "..."}}, /* â */
    {0x00E4, {"#.#", "...", ".##", "..#", ".##", "#.#", ".##", "..."}}, /* ä */
    {0x00E7, {"...", "...", ".##", "#..", "#..", "#..", ".##", ".#."}}, /* ç */
    {0x00E8, {"#..", ".#.", ".#.", "#.#", "###", "#..", ".##", "..."}}, /* è */
    {0x00E9, {"..#", ".#.", ".#.", "#.#", "###", "#..", ".##", "..."}}, /* é */
    {0x00EA, {".#.", "#.#", ".#.", "#.#", "###", "#..", ".##", "..."}}, /* ê */
    {0x00EB, {"#.#", "...", ".#.", "#.#", "###", "#..", ".##", "..."}}, /* ë */
    {0x00F1, {"###", "...", "##.", "#.#", "#.#", "#.#", "#.#", "..."}}, /* ñ */
    {0x00F2, {"#..", ".#.", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* ò */
    {0x00F3, {"..#", ".#.", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* ó */
    {0x00F4, {".#.", "#.#", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* ô */
    {0x00F6, {"#.#", "...", ".#.", "#.#", "#.#", "#.#", ".#.", "..."}}, /* ö */
    {0x00F9, {"#..", ".#.", "#.#", "#.#", "#.#", "#.#", ".##", "..."}}, /* ù */
    {0x00FA, {"..#", ".#.", "#.#", "#.#", "#.#", "#.#", ".##", "..."}}, /* ú */
    {0x00FB, {".#.", "#.#", "#.#", "#.#", "#.#", "#.#", ".##", "..."}}, /* û */
    {0x00FC, {"#.#", "...", "#.#", "#.#", "#.#", "#.#", ".##", "..."}}, /* ü */
    {0x0152, {".####", "#.#..", "#.###", "#.#..", ".####", ".....", ".....", "....."}}, /* Œ */
    {0x0153, {".....", ".....", ".##.#", "#.#.#", "#.###", "#.#..", ".##.#", "....."}}, /* œ */
    {0x00AB, {"...", "...", ".#.", "#.#", ".#.", "...", "...", "..."}}, /* « */
    {0x00BB, {"...", "...", "#.#", ".#.", "#.#", "...", "...", "..."}}, /* » */
    {0x00AA, {".##", "..#", ".##", "#.#", ".##", "...", "###", "..."}}, /* ª */
    {0x2013, {"...", "...", "...", "###", "...", "...", "...", "..."}}, /* – */
    {0x2014, {"....", "....", "....", "####", "....", "....", "....", "...."}}, /* — */
    {0x201C, {"#.#", "#.#", "...", "...", "...", "...", "...", "..."}}, /* “ */
    {0x201D, {"#.#", "#.#", "...", "...", "...", "...", "...", "..."}}, /* ” */
    {0x201E, {"...", "...", "...", "...", "...", "#.#", "#.#", "..."}}, /* „ */
};

static const CrispGlyph *find_crisp_in(const CrispGlyph *t, size_t n, uint32_t cp) {
    for (size_t i = 0; i < n; i++) {
        if (t[i].cp == cp) return &t[i];
    }
    return NULL;
}

static int lookup_crisp_bitmap(int small, uint32_t cp, const char *rows[UI_FONT_H], int *gw_out) {
    const CrispGlyph *ov = small ? find_crisp_in(small_tight_glyphs, SDL_arraysize(small_tight_glyphs), cp)
                                 : find_crisp_in(big_tight_glyphs, SDL_arraysize(big_tight_glyphs), cp);
    if (ov) {
        for (int r = 0; r < UI_FONT_H; r++) rows[r] = ov->rows[r];
        *gw_out = (int)strlen(ov->rows[0]);
        return 1;
    }
    return ui_font_glyph(cp, rows, gw_out);
}

static int render_1bpp_glyph(const char *const rows[UI_FONT_H], int gw, int h, int y0,
                             uint8_t native[HEIGHT_MAX][GLYPH_W]) {
    memset(native, 0, HEIGHT_MAX * GLYPH_W);
    if (gw > GLYPH_W - 1) gw = GLYPH_W - 1;
    for (int r = 0; r < UI_FONT_H; r++) {
        int py = y0 + r;
        if (py < 0 || py >= h) continue;
        const char *row = rows[r];
        for (int c = 0; c < gw && row[c]; c++) {
            if (row[c] == '#') native[py][c] = 1;
        }
    }
    for (int r = 0; r < UI_FONT_H; r++) {
        int sy = y0 + r + 1;
        if (sy < 0 || sy >= h) continue;
        const char *row = rows[r];
        for (int c = 0; c < gw && row[c]; c++) {
            if (row[c] == '#' && c + 1 < GLYPH_W && !native[sy][c + 1]) native[sy][c + 1] = 3;
        }
    }
    return SDL_clamp(gw + 1, 2, GLYPH_W);
}

static int pixel_glyph(int h, uint32_t cp, Glyph *gl);

int gfxfont_extra(int small, uint32_t c) {
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    fonts_ensure_locked();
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
    const char *dummy_rows[UI_FONT_H];
    int dummy_w = 0;
    int have = lookup_crisp_bitmap(small, c, dummy_rows, &dummy_w);
    for (int k = 0; !have && k < face_count; k++) have = stbtt_FindGlyphIndex(&faces[k].info, (int)c) != 0;
    if (!have) have = pixel_glyph(f->height, c, NULL);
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

void gfxfont_load_pixels(const char *lang) {
    char path[64];
    snprintf(path, sizeof path, "app0:fonts/%s.bin", lang);
    size_t n = 0;
    uint8_t *data = SDL_LoadFile(path, &n);
    if (!data || n < 4 + PIXEL_RECORD || (n - 4) % PIXEL_RECORD || memcmp(data, "FP01", 4)) {
        SDL_free(data);
        rt_log("font: unavailable pixel table %s, using outline fonts", path);
        return;
    }
    SDL_Mutex *lock = get_extra_lock();
    SDL_LockMutex(lock);
    SDL_free(pixel_data);
    pixel_data = data;
    pixel_count = (n - 4) / PIXEL_RECORD;
    SDL_UnlockMutex(lock);
    rt_log("font: loaded %s (Fusion Pixel 10/8)", path);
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
    SDL_free(pixel_data);
    pixel_data = NULL;
    pixel_count = 0;
    SDL_SetAtomicInt(&extras_on, 0);
    SDL_UnlockMutex(mtx);
}

void gfxfont_set_char(int small, int g, uint32_t c) {
    if (!c) return;
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    fonts_ensure_locked();
    Font *f = font_for(small ? "msg/small/msgcmn.fnt" : "msg/big/msgcmn.fnt");
    if (f && g >= 0 && g < f->count && !f->chars[g]) {
        f->chars[g] = c;
        f->glyphs[g].gen = 0;
    }
    SDL_UnlockMutex(mtx);
}

int gfxfont_extras(void) { return SDL_GetAtomicInt(&extras_on); }

static int ttf_glyph_native(const Font *f, const stbtt_fontinfo *info, int ascent, int descent, int gi, uint8_t *px) {
    const int h = f->height, w = GLYPH_W, rows = h;
    const float body_px = (float)h - 0.5f;
    const float span = (float)(ascent - descent);
    const float k = body_px / (span > 0.0f ? span : 1000.0f);
    const float base = (float)(h - 1) + (float)descent * k;
    const float shift = base - floorf(base);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(info, gi, k, k, 0, shift, &x0, &y0, &x1, &y1);
    uint8_t letter[HEIGHT_MAX * GLYPH_W] = {0};
    int max_x = -1;
    if (x1 > x0 && y1 > y0) {
        const int bw = x1 - x0, bh = y1 - y0;
        uint8_t *bmp = malloc((size_t)bw * (size_t)bh);
        if (bmp) {
            stbtt_MakeGlyphBitmapSubpixel(info, bmp, bw, bh, bw, k, k, 0, shift, gi);
            int top = (int)floorf(base) + y0;
            if (top < 0) top = 0;
            if (bh <= h - 1 && top + bh > h - 1) top = h - 1 - bh;
            else if (top + bh > h) top = h - bh;
            if (top < 0) top = 0;
            const int xoff = x0 < 0 ? -x0 : 0;
            /* Thin punctuation can fall entirely below the normal cutoff at 8–10 px.
             * Keep the original result whenever at least one visible pixel survives. */
            int peak = 0;
            for (int j = 0; j < bh && top + j < rows && peak < 96; j++)
                for (int i = 0; i < bw && x0 + xoff + i < w - 1; i++)
                    if (bmp[j * bw + i] > peak) peak = bmp[j * bw + i];
            const int cutoff = peak >= 96 ? 96 : (peak * 2 + 2) / 3;
            for (int j = 0; j < bh; j++) {
                const int y = top + j;
                if (y < 0 || y >= rows) continue;
                for (int i = 0; i < bw; i++) {
                    const int x = x0 + xoff + i;
                    if (x >= 0 && x < w - 1 && cutoff && bmp[j * bw + i] >= cutoff) {
                        letter[y * w + x] = 1;
                        if (x > max_x) max_x = x;
                    }
                }
            }
            free(bmp);
        }
    }
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < w; x++) {
            const int shadow = (y > 0 && x > 0) ? letter[(y - 1) * w + (x - 1)] : 0;
            px[y * w + x] = letter[y * w + x] ? 1 : shadow ? 3 : 0;
        }
    }
    int aw = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(info, gi, &aw, &lsb);
    int adv = (int)lroundf((float)aw * k);
    if (max_x >= 0 && adv < max_x + 2) adv = max_x + 2;
    return SDL_clamp(adv, 2, GLYPH_W);
}

/* Use the original DS cell height. Keep the final column clear even of
 * shadow, so adjacent ideographs have a gap without adding a column to every cell. */
static int pixel_glyph(int h, uint32_t cp, Glyph *gl) {
    if ((h != 10 && h != 8) || cp < 0x3001 || cp > 0xD7AF) return 0;
    size_t lo = 0, hi = pixel_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const uint8_t *rec = pixel_data + 4 + mid * PIXEL_RECORD;
        uint32_t key = rec[0] | ((uint32_t)rec[1] << 8);
        if (key < cp) lo = mid + 1;
        else if (key > cp) hi = mid;
        else {
            const uint8_t *mask = rec + (h == 10 ? 2 : 13);
            int ink = 0;
            for (int y = 0; y < h - 1; y++) {
                for (int x = 0; x < h - 1; x++) {
                    int bit = y * (h - 1) + x;
                    if (!(mask[bit >> 3] & (1u << (bit & 7)))) continue;
                    if (!gl) return 1; /* coverage query when no outline is available */
                    gl->native[y][x] = 1;
                    if (x + 1 < h - 1) gl->native[y + 1][x + 1] = 3;
                    ink = 1;
                }
            }
            if (!ink) return 0;
            gl->adv = h;
            gl->valid = 1;
            return 1;
        }
    }
    return 0;
}

static int build_crisp_glyph(const Font *f, uint32_t cp, int rom_adv, Glyph *gl) {
    gl->gen = f->gen;
    gl->valid = 0;
    gl->adv = 0;
    memset(gl->native, 0, sizeof gl->native);

    const char *rows[UI_FONT_H];
    int gw = 0;
    if (lookup_crisp_bitmap(f->small, cp, rows, &gw)) {
        int adv = render_1bpp_glyph(rows, gw, f->height, f->small ? 0 : 1, gl->native);
        if (rom_adv > 0 && adv > rom_adv) adv = rom_adv;
        gl->adv = adv;
        gl->valid = 1;
        return 1;
    }

    if (!rom_adv && pixel_glyph(f->height, cp, gl)) return 1;

    int gi = 0;
    const stbtt_fontinfo *info = NULL;
    int ascent = 0, descent = 0;
    for (int k = 0; !info && k < face_count; k++) {
        if ((gi = stbtt_FindGlyphIndex(&faces[k].info, (int)cp))) {
            info = &faces[k].info, ascent = faces[k].ascent, descent = faces[k].descent;
        }
    }
    if (!info) return 0;

    uint8_t px[GLYPH_W * HEIGHT_MAX];
    gl->adv = ttf_glyph_native(f, info, ascent, descent, gi, px);
    for (int y = 0; y < f->height; y++) memcpy(gl->native[y], px + y * GLYPH_W, GLYPH_W);
    gl->valid = 1;
    return 1;
}

static Glyph *extra_glyph(Font *f, int i) {
    Glyph *gl = &f->extra_glyphs[i];
    if (gl->gen == f->gen) return gl->valid ? gl : NULL;
    build_crisp_glyph(f, f->extra[i], 0, gl);
    return gl->valid ? gl : NULL;
}

static Glyph *glyph_locked(Font *f, int g) {
    if (g >= GFXFONT_EXTRA) return extra_for(f, g);
    if (g < 0 || g >= f->count || !f->chars || !f->chars[g]) return NULL;
    Glyph *gl = &f->glyphs[g];
    if (gl->gen == f->gen) return gl->valid ? gl : NULL;
    build_crisp_glyph(f, f->chars[g], f->rom_adv ? f->rom_adv[g] : 0, gl);
    return gl->valid ? gl : NULL;
}

/* ---- game call wrappers ---- */

static Font *font_at_locked(uint32_t data) {
    if (!data) return NULL;
    fonts_ensure_locked();
    int height = (int)rt_r8(data + 8), count = (int)rt_r16(data + 10);
    for (int i = 0; i < font_count; i++) {
        Font *f = &fonts[i];
        if (f->height != height || f->count != count) continue;
        f->data = data;
        return f;
    }
    return NULL;
}

int gfxfont_glyph_native(int small, int g, int *adv_out, uint8_t out[16][16]) {
    SDL_Mutex *mtx = get_extra_lock();
    SDL_LockMutex(mtx);
    fonts_ensure_locked();
    Font *f = NULL;
    for (int i = 0; i < font_count; i++) {
        if (fonts[i].small == !!small) {
            f = &fonts[i];
            break;
        }
    }
    if (!f || !f->gen) {
        SDL_UnlockMutex(mtx);
        return 0;
    }
    Glyph *gl = glyph_locked(f, g);
    if (!gl) {
        SDL_UnlockMutex(mtx);
        return 0;
    }
    if (adv_out) *adv_out = gl->adv;
    if (out) memcpy(out, gl->native, sizeof gl->native);
    SDL_UnlockMutex(mtx);
    return 1;
}

int gfxfont_extra_native(int small, int g, int *adv_out, uint8_t out[16][16]) {
    if (g < GFXFONT_EXTRA || g > 0xFFFF) return 0;
    return gfxfont_glyph_native(small, g, adv_out, out);
}

void rt_font_draw_glyph(CPU *cpu) {
    int g = (int)R[3];
    SDL_Mutex *emtx = get_extra_lock();
    SDL_LockMutex(emtx);
    Font *f = font_at_locked(rt_r32(R[0]));
    Glyph *gl = f ? glyph_locked(f, g) : NULL;
    if (!gl) {
        SDL_UnlockMutex(emtx);
        rt_call_wrapped(cpu, "main", DRAW_GLYPH);
        return;
    }
    uint8_t native_copy[HEIGHT_MAX][GLYPH_W];
    int adv_copy = gl->adv;
    int h = f->height;
    memcpy(native_copy, gl->native, sizeof native_copy);
    SDL_UnlockMutex(emtx);

    uint32_t buf = R[1], wt = R[2], sp = R[13];
    int x = (int)rt_r16(sp), y = (int)rt_r16(sp + 4), color = (int)rt_r8(sp + 8);
    int tx0 = x >> 3, ty0 = y >> 3;
    if (x < 0 || y < 0 || tx0 >= (int)wt) {
        R[0] = (uint32_t)adv_copy;
        return;
    }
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
                if (!w || tx0 + i >= (int)wt) continue;
                uint32_t m3 = ((w + 0x11111111u) & 0x44444444u) >> 2;
                m3 *= 15;
                uint32_t keep = shadow & m3, v = w & ~m3;
                uint32_t m12 = ((((v & 0x77777777u) + 0x77777777u) | v) & 0x88888888u) >> 3;
                m12 *= 15;
                v = (v + (add & m12)) | keep;
                uint32_t a = at + 32u * (uint32_t)i;
                uint32_t cur = rt_r32(a);
                /* Paint shadow only on empty pixels so an adjacent letter body is never smudged grey. */
                uint32_t empty = (~((((cur & 0x77777777u) + 0x77777777u) | cur) & 0x88888888u) >> 3) * 15u;
                uint32_t m_sh = m3 & empty;
                rt_w32(a, (cur & ~(m12 | m_sh)) | (v & m12) | (keep & m_sh));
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
    int count = (int)rt_r16(data + 10), glyphs[64], adv[64], space[64], n = 0, width = x, spaces = 0;
    uint32_t cps[64];
    for (const char *p = text; *p;) {
        if (n == 64) return 0;
        cps[n] = utf8_next(&p);
        space[n] = cps[n] == ' ';
        spaces += space[n];
        n++;
    }
    SDL_Mutex *emtx = get_extra_lock();
    SDL_LockMutex(emtx);
    const Font *f = font_at_locked(data);
    for (int i = 0; i < n; i++) {
        uint32_t c = cps[i], g = c < 128 ? rt_r16(data + 12 + 2 * c) : 0xFFFF;
        for (int k = 0; f && f->chars && g == 0xFFFF && k < f->count; k++) if (f->chars[k] == c) g = (uint32_t)k;
        if (g >= (uint32_t)count) {
            SDL_UnlockMutex(emtx);
            return 0;
        }
        glyphs[i] = (int)g;
    }
    SDL_UnlockMutex(emtx);
    for (int i = 0; i < n; i++) {
        adv[i] = (int)rt_call_game(cpu, ADVANCE, slot, (uint32_t)glyphs[i], 0);
        width += adv[i];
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
    SDL_Mutex *emtx = get_extra_lock();
    SDL_LockMutex(emtx);
    Font *f = font_at_locked(rt_r32(R[0]));
    Glyph *gl = f ? glyph_locked(f, (int)R[1]) : NULL;
    if (gl) {
        uint32_t adv = (uint32_t)gl->adv;
        SDL_UnlockMutex(emtx);
        R[0] = adv;
        return;
    }
    SDL_UnlockMutex(emtx);
    rt_call_wrapped(cpu, "main", ADVANCE);
}
