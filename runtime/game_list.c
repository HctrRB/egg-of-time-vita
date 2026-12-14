/* A list of the game's items drawn from its own data (see game_list.h).
 *
 * An item's id: its kind (high nibble: 0 weapon, 1 armor, 2 helm, 3 accessory, 4 item...) and number; main
 * 0x02040204 turns it into the string of the item names' text (main 0x0205fb2c: the first by kind). The text file
 * (msg/big/item.msg, or msg/small/sfc_item.msg: whichever the game's buttons show) is read as the ROM's file table
 * holds it (a Steam translation's when one is served), in the slot of the language the game runs in; its codes are
 * the glyphs of the message font of its folder (msgcmn.fnt, 2 bits a pixel: 1 and 2 the letter, 3 its shadow), and
 * that font's ASCII table gives the digits of a count.
 *
 * The buttons are the game's own steel: at each pixel, one shown whose letters do not cover it there. The names'
 * place (and the counts', right-aligned) and colours are found once by matching the buttons the game shows. Game
 * thread (single_screen.c's compose). */
#include "game_list.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx_font.h"
#include "gfx_rom.h"
#include "rt.h"
#include "steam_text.h"
#include "ui_text.h"

#define ITEM_BASE 0x0205fb2cu /* main: u16 by kind (id >> 12), its first item's string (main 0x02040204) */
enum { GLYPHS = 48, SOURCE_COUNT = 2 };

/* A text file of item names and the font its codes are glyphs of. */
typedef struct Source {
    GfxBlob font_blob;
    GfxFont font;
    char msg_path[96];
    char served_lang[16];
    uint8_t *msg_owned;
    const uint8_t *msg;
    uint32_t msg_size;
    int slots, strings, small, font_ok, ok;
} Source;
static const char *const SOURCES[SOURCE_COUNT][2] = {{"msg/big/msgcmn.fnt", "msg/big/item.msg"},
                                                     {"msg/small/msgcmn.fnt", "msg/small/sfc_item.msg"}};
static Source src[SOURCE_COUNT];
static int ready; /* 1 read, -1 none there */

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static int bind_source_msg(Source *o) {
    if (!o->font_ok || !o->msg_path[0]) return 0;
    char served[16];
    st_served_copy(served, sizeof served);
    if (o->ok && !SDL_strcmp(o->served_lang, served)) return 1;
    SDL_free(o->msg_owned);
    o->msg_owned = NULL;
    o->msg = NULL;
    o->msg_size = 0;
    o->slots = 0;
    o->strings = 0;
    o->ok = 0;
    SDL_strlcpy(o->served_lang, served, sizeof o->served_lang);

    uint32_t sz = 0;
    uint8_t *owned = st_file_copy(o->msg_path, &sz);
    const uint8_t *m = owned;
    if (!m || sz < 16) {
        SDL_free(owned);
        owned = NULL;
        const GfxFile *mf = gfx_find(o->msg_path);
        if (!mf || mf->size < 16) return 0;
#ifdef EGG_VITA
        uint8_t *buf = SDL_malloc(mf->size);
        if (!buf || !rt_rom_read(mf->offset, buf, mf->size)) {
            SDL_free(buf);
            return 0;
        }
        owned = buf;
        m = buf;
        sz = mf->size;
#else
        m = rt_rom.data + mf->offset;
        sz = mf->size;
#endif
    }
    if (memcmp(m, "\0\0\0\0TEXT", 8) != 0) {
        SDL_free(owned);
        return 0;
    }
    o->msg_owned = owned;
    o->msg = m, o->msg_size = sz, o->slots = m[8], o->strings = m[9] | m[10] << 8 | m[11] << 16;
    return o->ok = o->slots && 16 + 4ull * (uint64_t)o->slots * (uint64_t)o->strings <= o->msg_size;
}

static int open_source(Source *o, const char *font, const char *msg) {
    const GfxFile *ff = gfx_find(font);
    if (!ff) return 0;
    o->font_blob = gfx_open(ff);
    if (!gfx_read_font(&o->font_blob, &o->font)) {
        gfx_close(&o->font_blob);
        return 0;
    }
    o->small = strstr(font, "/small/") != NULL;
    o->font_ok = 1;
    SDL_strlcpy(o->msg_path, msg, sizeof o->msg_path);
    o->served_lang[0] = '\x01'; /* force initial bind */
    return bind_source_msg(o);
}

static int load(void) {
    if (ready) {
        if (ready > 0) {
            for (int i = 0; i < SOURCE_COUNT; i++) {
                if (src[i].font_ok) bind_source_msg(&src[i]);
            }
        }
        return ready > 0;
    }
    ready = -1;
    if (!gfx_find(SOURCES[0][0])) gfx_list_files();
    for (int i = 0; i < SOURCE_COUNT; i++)
        if (open_source(&src[i], SOURCES[i][0], SOURCES[i][1])) ready = 1;
    return ready > 0;
}

/* The text file's slot for the language the game runs in (USA and Europe: English 1, French 3; Japan: 0). */
static int lang_slot(const Source *o) { return o->slots < 4 ? 0 : rt_language() == LANGUAGE_ID_FRENCH ? 3 : 1; }

/* The glyphs of string s (at most GLYPHS); their count. */
static int name_glyphs(const Source *o, int s, int *g) {
    if (s < 0 || s >= o->strings) return 0;
    uint32_t i = (uint32_t)(s * o->slots + lang_slot(o)), total = (uint32_t)(o->slots * o->strings);
    uint32_t a = le32(o->msg + 16 + 4 * i), b = i + 1 < total ? le32(o->msg + 20 + 4 * i) : o->msg_size;
    if (a > b || b > o->msg_size) return 0;
    int n = 0;
    for (uint32_t p = a; p < b && n < GLYPHS;) { /* UTF-8 over the game's codes; the last byte ends it */
        const uint8_t *m = o->msg;
        uint32_t c = m[p];
        if (c < 0x80 || c >= 0xF0) p++;
        else if (c < 0xE0 && p + 1 < b) c = (c & 0x1F) << 6 | (m[p + 1] & 0x3F), p += 2;
        else if (p + 2 < b) c = (c & 0x0F) << 12 | (uint32_t)(m[p + 1] & 0x3F) << 6 | (m[p + 2] & 0x3F), p += 3;
        else p++;
        if (p >= b) break; /* the end code */
        if ((int)c < o->font.count || ((int)c >= GFXFONT_EXTRA && c <= 0xFFFDu)) g[n++] = (int)c;
    }
    return n;
}

/* The glyphs of number v in the font (its ASCII table, after the header); their count, 0 if it lacks a digit. */
static int number_glyphs(const Source *o, int v, int *g) {
    char s[12];
    int n = SDL_snprintf(s, sizeof s, "%d", v);
    for (int i = 0; i < n; i++) {
        const uint8_t *t = o->font.data + 12 + 2 * (uint8_t)s[i];
        int gl = t[0] | t[1] << 8;
        if (gl >= o->font.count) return 0;
        g[i] = gl;
    }
    return n;
}

static int item_string(uint16_t id) { return (int)rt_r16(ITEM_BASE + 2u * (uint32_t)(id >> 12)) + (id & 0xFFF); }

static int width_of(const Source *o, const int *g, int n) {
    int w = 0;
    for (int k = 0; k < n; k++) {
        if (g[k] >= GFXFONT_EXTRA) {
            int adv = 0;
            if (gfxfont_extra_native(o->small, g[k], &adv, NULL)) w += adv;
            continue;
        }
        const uint8_t *r = gfx_font_glyph(&o->font, g[k]);
        if (r) w += r[0];
    }
    return w;
}

/* Glyphs g drawn as pixel values (0-3) into a band-sized mask (width w) from (x, y), inside the button's edge. */
static void glyphs_mask(const Source *o, const int *g, int n, int x, int y0, int w, uint8_t *mask) {
    for (int k = 0; k < n; k++) {
        if (g[k] >= GFXFONT_EXTRA) {
            int adv = 0;
            uint8_t native[16][16];
            if (!gfxfont_extra_native(o->small, g[k], &adv, native)) continue;
            int fh = o->font.height < 16 ? o->font.height : 16;
            for (int y = 0; y < fh; y++) {
                int py = y0 + y;
                if (py < GL_GAP + GL_EDGE || py >= GL_GAP + GL_BUTTON_H - GL_EDGE) continue;
                for (int gx = 0; gx < 16; gx++) {
                    int v = native[y][gx], px = x + gx;
                    if (v && px >= GL_EDGE && px < w - GL_EDGE) mask[py * w + px] = (uint8_t)v;
                }
            }
            x += adv;
            continue;
        }
        const uint8_t *r = gfx_font_glyph(&o->font, g[k]);
        if (!r) continue;
        for (int y = 0; y < o->font.height; y++)
            for (int gx = 0; gx < r[1] * 8 / o->font.bpp; gx++) {
                int v = gfx_font_px(&o->font, r, gx, y), px = x + gx, py = y0 + y;
                if (v && px >= GL_EDGE && px < w - GL_EDGE && py >= GL_GAP + GL_EDGE && py < GL_GAP + GL_BUTTON_H - GL_EDGE)
                    mask[py * w + px] = (uint8_t)v;
            }
        x += r[0];
    }
}

/* Item i's name (at the place found, or the one given) and count into a band-sized mask. */
static void item_mask(const GameList *l, const Source *o, int i, int delta, int dx, int dy, int rx, int cdy, uint8_t *mask) {
    int g[GLYPHS], n = name_glyphs(o, item_string(l->ids[i]) + delta, g);
    memset(mask, 0, (size_t)(l->bw * GL_PITCH));
    glyphs_mask(o, g, n, dx, dy, l->bw, mask);
    if (rx >= 0 && l->counts[i] >= 0 && (n = number_glyphs(o, l->counts[i], g)) > 0)
        glyphs_mask(o, g, n, rx - width_of(o, g, n), cdy, l->bw, mask);
}

/* ---- matching the game's buttons ---- */

const uint32_t *gl_band(const GameList *l, const uint32_t *bottom, int k) {
    return &bottom[(l->first_y + k * GL_PITCH) * 256 + l->bx];
}

static int saturated(uint32_t p) {
    int r = p & 0xFF, g = p >> 8 & 0xFF, b = p >> 16 & 0xFF;
    return SDL_max(r, SDL_max(g, b)) - SDL_min(r, SDL_min(g, b)) >= 60;
}

int gl_lit_row(const GameList *l, const uint32_t *bottom) {
    int lit = -1;
    for (int k = 0; k < l->shown; k++) {
        if (!saturated(gl_band(l, bottom, k)[(GL_GAP + GL_BUTTON_H / 2) * 256])) continue;
        if (lit >= 0) return -1;
        lit = k;
    }
    return lit;
}

static int in_edge(const GameList *l, int x, int y) {
    return x < GL_EDGE || x >= l->bw - GL_EDGE || y < GL_GAP + GL_EDGE || y >= GL_GAP + GL_BUTTON_H - GL_EDGE;
}

/* How many of the masks' pixels the rows shown have in one colour per value (want: those colours, found as it
 * goes); total: the pixels looked at. */
static int agreement(const GameList *l, const uint32_t *bottom, uint8_t (*masks)[GL_MAX_W * GL_PITCH], int rows,
                     uint32_t *want, int *total) {
    int same = 0;
    *total = 0;
    for (int k = 0; k < rows; k++) {
        const uint32_t *s = gl_band(l, bottom, k);
        const uint8_t *mk = masks[k];
        for (int y = 0; y < GL_PITCH; y++) {
            const uint32_t *srow = s + y * 256;
            const uint8_t *mrow = mk + y * l->bw;
            for (int x = 0; x < l->bw; x++) {
                int v = mrow[x];
                if (!v) continue;
                uint32_t p = srow[x];
                if (!want[v]) want[v] = p;
                (*total)++, same += p == want[v];
            }
        }
    }
    return same;
}

typedef struct GlPt { uint16_t x; uint8_t y, v; } GlPt;
enum { GL_PT_CAP = 1536, GL_RASTER_W = 256, GL_RASTER_H = 16 };

static int raster_glyph_pts(const Source *o, const int *g, int n, GlPt *pts, int cap) {
    static uint8_t tmp[GL_RASTER_H * GL_RASTER_W];
    int fh = o->font.height < GL_RASTER_H ? o->font.height : GL_RASTER_H;
    memset(tmp, 0, (size_t)fh * GL_RASTER_W);
    int x = 0;
    for (int k = 0; k < n; k++) {
        if (g[k] >= GFXFONT_EXTRA) {
            int adv = 0;
            uint8_t native[16][16];
            if (!gfxfont_extra_native(o->small, g[k], &adv, native)) continue;
            for (int y = 0; y < fh; y++) {
                for (int gx = 0; gx < 16; gx++) {
                    int v = native[y][gx], px = x + gx;
                    if (v && px >= 0 && px < GL_RASTER_W) tmp[y * GL_RASTER_W + px] = (uint8_t)v;
                }
            }
            x += adv;
            continue;
        }
        const uint8_t *r = gfx_font_glyph(&o->font, g[k]);
        if (!r) continue;
        int gw = r[1] * 8 / o->font.bpp;
        for (int y = 0; y < fh; y++) {
            for (int gx = 0; gx < gw; gx++) {
                int v = gfx_font_px(&o->font, r, gx, y), px = x + gx;
                if (v && px >= 0 && px < GL_RASTER_W) tmp[y * GL_RASTER_W + px] = (uint8_t)v;
            }
        }
        x += r[0];
    }
    int count = 0;
    for (int y = 0; y < fh; y++) {
        const uint8_t *row = &tmp[y * GL_RASTER_W];
        for (int c = 0; c < GL_RASTER_W; c++) {
            if (row[c] && count < cap) {
                pts[count++] = (GlPt){(uint16_t)c, (uint8_t)y, row[c]};
            }
        }
    }
    return count;
}

int gl_match(GameList *l, const uint32_t *bottom, int top, int lit) {
    static uint8_t masks[8][GL_MAX_W * GL_PITCH];
    static GlPt row_pts[8][GL_PT_CAP];
    if (!load() || l->bw > GL_MAX_W) return 0;
    int rows = SDL_min(SDL_min(l->shown, 8), l->count - top), best = 0, bsrc = 0, bdx = 0, bdy = 0, bdelta = 0, total;
    const uint32_t *bands[8];
    for (int k = 0; k < rows; k++) bands[k] = gl_band(l, bottom, k);
    const int x_lo = GL_EDGE, x_hi = l->bw - GL_EDGE;
    const int y_lo = GL_GAP + GL_EDGE, y_hi = GL_GAP + GL_BUTTON_H - GL_EDGE;

    for (int si = 0; si < SOURCE_COUNT; si++) {
        if (!src[si].ok) continue;
        const Source *o = &src[si];
        for (int delta = -1; delta <= 0; delta++) {
            int npts[8], sum_pts = 0;
            for (int k = 0; k < rows; k++) {
                int g[GLYPHS], gn = name_glyphs(o, item_string(l->ids[top + k]) + delta, g);
                npts[k] = raster_glyph_pts(o, g, gn, row_pts[k], GL_PT_CAP);
                sum_pts += npts[k];
            }
            if (sum_pts < 40) continue;
            int max_miss = (sum_pts * 3) / 100;
            for (int dy = GL_GAP; dy <= GL_GAP + GL_BUTTON_H - o->font.height; dy++) {
                for (int dx = GL_EDGE; dx <= 40; dx++) {
                    uint32_t want[4] = {0};
                    int same = 0, tot = 0, miss = 0;
                    for (int k = 0; k < rows && miss <= max_miss; k++) {
                        const uint32_t *s = bands[k];
                        const GlPt *pts = row_pts[k];
                        int np = npts[k];
                        for (int p = 0; p < np; p++) {
                            int py = dy + pts[p].y;
                            if (py < y_lo || py >= y_hi) continue;
                            int px = dx + pts[p].x;
                            if (px < x_lo || px >= x_hi) continue;
                            uint32_t col = s[py * 256 + px];
                            int v = pts[p].v;
                            if (!want[v]) want[v] = col;
                            tot++;
                            if (col == want[v]) same++;
                            else if (++miss > max_miss) break;
                        }
                    }
                    if (miss <= max_miss && tot >= 40 && same * 100 >= tot * 97 && same > best) {
                        best = same, bsrc = si, bdx = dx, bdy = dy, bdelta = delta;
                    }
                }
            }
        }
    }
    if (!best) return 0;
    const Source *o = &src[bsrc];
    uint32_t colour[4] = {0};
    for (int k = 0; k < rows; k++) item_mask(l, o, top + k, bdelta, bdx, bdy, -1, 0, masks[k]);
    int name_same = agreement(l, bottom, masks, rows, colour, &total);
    int name_total = total;
    /* the counts, right-aligned: where all the masks keep the names' colours with the most pixels */
    int brx = -1, bcdy = bdy, cbest = 0, any = 0;
    int cnpts[8], cw[8], sum_cpts = 0;
    for (int k = 0; k < rows; k++) {
        cnpts[k] = 0, cw[k] = 0;
        if (l->counts[top + k] >= 0) {
            any = 1;
            int g[GLYPHS], gn = number_glyphs(o, l->counts[top + k], g);
            if (gn > 0) {
                cw[k] = width_of(o, g, gn);
                cnpts[k] = raster_glyph_pts(o, g, gn, row_pts[k], GL_PT_CAP);
                sum_cpts += cnpts[k];
            }
        }
    }
    int cmax_miss = ((name_total + sum_cpts) * 3) / 100 - (name_total - name_same);
    for (int cdy = bdy - 2; any && cdy <= bdy + 2; cdy++) {
        for (int rx = l->bw / 2; rx <= l->bw - GL_EDGE; rx++) {
            uint32_t want[4];
            memcpy(want, colour, sizeof want);
            int csame = name_same, ctot = name_total, cmiss = 0;
            for (int k = 0; k < rows && cmiss <= cmax_miss; k++) {
                int np = cnpts[k];
                if (!np) continue;
                int cx = rx - cw[k];
                const uint32_t *s = bands[k];
                const GlPt *pts = row_pts[k];
                for (int p = 0; p < np; p++) {
                    int py = cdy + pts[p].y;
                    if (py < y_lo || py >= y_hi) continue;
                    int px = cx + pts[p].x;
                    if (px < x_lo || px >= x_hi) continue;
                    uint32_t col = s[py * 256 + px];
                    int v = pts[p].v;
                    if (!want[v]) want[v] = col;
                    ctot++;
                    if (col == want[v]) csame++;
                    else if (++cmiss > cmax_miss) break;
                }
            }
            if (cmiss <= cmax_miss && csame * 100 >= ctot * 97 && csame > cbest) cbest = csame, brx = rx, bcdy = cdy;
        }
    }
    if (any && brx < 0) return 0;
    l->src = bsrc, l->dx = bdx, l->dy = bdy, l->delta = bdelta, l->count_rx = brx, l->count_dy = bcdy;
    memcpy(l->colour, colour, sizeof colour);
    for (int k = 0; k < rows; k++) item_mask(l, o, top + k, bdelta, bdx, bdy, brx, bcdy, masks[k]);
    for (int y = 0; y < GL_PITCH; y++) /* the steel: a button's showing no letter there (the edge: an unlit one's) */
        for (int x = 0; x < l->bw; x++) {
            int got = 0;
            for (int k = 0; k < rows && !got; k++) {
                if (masks[k][y * l->bw + x] || (k == lit && in_edge(l, x, y))) continue;
                l->steel[y * l->bw + x] = gl_band(l, bottom, k)[y * 256 + x], got = 1;
            }
            if (!got) l->steel[y * l->bw + x] = x ? l->steel[y * l->bw + x - 1] : 0; /* letters on all: beside */
        }
    l->matched = 1;
    return 1;
}

void gl_keep_rim(GameList *l, const uint32_t *bottom, int lit) {
    if (lit < 0) return;
    for (int y = 0; y < GL_PITCH; y++) memcpy(&l->lit_rim[y * l->bw], &gl_band(l, bottom, lit)[y * 256], (size_t)l->bw * 4);
    l->has_lit_rim = 1;
}

void gl_draw(const GameList *l, uint32_t *main, int off, int cur) {
    if (!l->matched) return;
    static uint8_t mask[GL_MAX_W * GL_PITCH];
    static const GameList *mask_list;
    static int mask_item = -1, mask_id = -1, mask_n = -2;
    for (int y = l->my0; y < l->my1; y++) {
        int c = y - l->my0 + off, i = c / GL_PITCH, r = c % GL_PITCH;
        if (i >= l->count) continue;
        if (mask_list != l || i != mask_item || l->ids[i] != mask_id || l->counts[i] != mask_n) {
            item_mask(l, &src[l->src], i, l->delta, l->dx, l->dy, l->count_rx, l->count_dy, mask);
            mask_list = l, mask_item = i, mask_id = l->ids[i], mask_n = l->counts[i];
        }
        uint32_t *d = &main[y * 256 + l->mx];
        const uint32_t *steel = &l->steel[r * l->bw], *rim = &l->lit_rim[r * l->bw];
        int chosen = i == cur && l->has_lit_rim && r >= GL_GAP && r < GL_GAP + GL_BUTTON_H; /* the gaps: backdrop */
        for (int x = 0; x < l->bw; x++) {
            int v = mask[r * l->bw + x];
            d[x] = v ? l->colour[v] : chosen && in_edge(l, x, r) ? rim[x] : steel[x];
        }
    }
}

/* ---- text from any of the game's text files, for other lists (extras_list.c) ---- */

enum { TEXT_FILES = 8 };
static struct { char msg[48]; Source o[SOURCE_COUNT]; int tried; } texts[TEXT_FILES];

/* The text file msg (a name in msg/big and msg/small) with each folder's font; NULL if neither is read. */
static Source *text_source(const char *msg, int fs) {
    for (int i = 0; i < TEXT_FILES; i++) {
        if (!texts[i].tried) {
            SDL_strlcpy(texts[i].msg, msg, sizeof texts[i].msg);
            texts[i].tried = 1;
            if (!gfx_find("msg/big/msgcmn.fnt")) gfx_list_files();
            static const char *const dirs[SOURCE_COUNT] = {"msg/big/", "msg/small/"};
            for (int k = 0; k < SOURCE_COUNT; k++) {
                char font[64], path[96];
                SDL_snprintf(font, sizeof font, "%smsgcmn.fnt", dirs[k]);
                /* the small folder's items: sfc_item.msg */
                SDL_snprintf(path, sizeof path, "%s%s%s", dirs[k], k && !SDL_strcmp(msg, "item.msg") ? "sfc_" : "", msg);
                open_source(&texts[i].o[k], font, path);
            }
        }
        if (!SDL_strcmp(texts[i].msg, msg)) {
            if (texts[i].o[fs].font_ok) bind_source_msg(&texts[i].o[fs]);
            return texts[i].o[fs].ok ? &texts[i].o[fs] : NULL;
        }
    }
    return NULL;
}

int gl_text_glyphs(const char *msg, int fs, int s, int *g) {
    const Source *o = text_source(msg, fs);
    return o ? name_glyphs(o, s, g) : 0;
}

int gl_text_number(const char *msg, int fs, const char *digits, int *g) {
    const Source *o = text_source(msg, fs);
    int n = 0;
    for (; o && digits[n] && n < GLYPHS; n++) {
        const uint8_t *t = o->font.data + 12 + 2 * (uint8_t)digits[n];
        int gl = t[0] | t[1] << 8;
        if (gl >= o->font.count) return 0;
        g[n] = gl;
    }
    return o ? n : 0;
}

int gl_text_width(const char *msg, int fs, const int *g, int n) {
    const Source *o = text_source(msg, fs);
    return o ? width_of(o, g, n) : 0;
}

int gl_text_height(const char *msg, int fs) {
    const Source *o = text_source(msg, fs);
    return o ? o->font.height : 0;
}

void gl_text_put(const char *msg, int fs, const int *g, int n, int x, int y, uint8_t *mask, int w, int h) {
    const Source *o = text_source(msg, fs);
    for (int k = 0; o && k < n; k++) {
        if (g[k] >= GFXFONT_EXTRA) {
            int adv = 0;
            uint8_t native[16][16];
            if (!gfxfont_extra_native(o->small, g[k], &adv, native)) continue;
            int fh = o->font.height < 16 ? o->font.height : 16;
            for (int gy = 0; gy < fh; gy++) {
                int py = y + gy;
                if (py < 0 || py >= h) continue;
                for (int gx = 0; gx < 16; gx++) {
                    int v = native[gy][gx], px = x + gx;
                    if (v && px >= 0 && px < w) mask[py * w + px] = (uint8_t)v;
                }
            }
            x += adv;
            continue;
        }
        const uint8_t *r = gfx_font_glyph(&o->font, g[k]);
        if (!r) continue;
        for (int gy = 0; gy < o->font.height; gy++)
            for (int gx = 0; gx < r[1] * 8 / o->font.bpp; gx++) {
                int v = gfx_font_px(&o->font, r, gx, gy), px = x + gx, py = y + gy;
                if (v && px >= 0 && px < w && py >= 0 && py < h) mask[py * w + px] = (uint8_t)v;
            }
        x += r[0];
    }
}

/* ---- the finger ---- */

static SDL_AtomicInt pub;       /* on: 1 << 24 | count << 16 | top << 8 | cur; else 0 */
static SDL_AtomicInt geometry;  /* my0 | view << 8 | touch_x << 16 | first_y << 24 */
static SDL_AtomicInt offset8;   /* the scroll, in 1/256 rows */
static SDL_AtomicInt pick;      /* 1 + an item */
static SDL_AtomicInt touch_row; /* 1 + a row */
static SDL_AtomicInt y_shift;   /* rows skipped above my0 in 320x180 menu layout */

void gl_set_y_shift(int dy) { SDL_SetAtomicInt(&y_shift, dy); }

void gl_publish(const GameList *l, int on, int top, int cur) {
    if (on) SDL_SetAtomicInt(&geometry, l->my0 | (l->my1 - l->my0) << 8 | (l->bx + l->bw / 2) << 16 | l->first_y << 24);
    SDL_SetAtomicInt(&pub, on ? 1 << 24 | SDL_min(l->count, 255) << 16 | (top & 0xFF) << 8 | (cur & 0xFF) : 0);
    if (!on) SDL_SetAtomicInt(&pick, 0);
}

int gl_place(GlPlace *p) {
    int v = SDL_GetAtomicInt(&pub), g = SDL_GetAtomicInt(&geometry);
    if (!v) return 0;
    *p = (GlPlace){v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF, (g & 0xFF) - SDL_GetAtomicInt(&y_shift),
                   g >> 8 & 0xFF, g >> 16 & 0xFF, g >> 24 & 0xFF};
    return 1;
}

void gl_set_offset(float offset) { SDL_SetAtomicInt(&offset8, (int)(offset * 256.0f)); }

int gl_offset(const GameList *l) {
    float max = (float)SDL_max(l->count * GL_PITCH - (l->my1 - l->my0), 0);
    return (int)SDL_clamp(SDL_GetAtomicInt(&offset8) / 256.0f, 0.0f, max);
}

void gl_pick(int item) { SDL_SetAtomicInt(&pick, 1 + item); }

int gl_take_pick(void) { return SDL_SetAtomicInt(&pick, 0) - 1; }

void gl_touch_row(int k) { SDL_SetAtomicInt(&touch_row, 1 + k); }

int gl_touch(int *bx, int *by) {
    int r = SDL_SetAtomicInt(&touch_row, 0), g = SDL_GetAtomicInt(&geometry);
    if (!r) return 0;
    *bx = g >> 16 & 0xFF, *by = (g >> 24 & 0xFF) + (r - 1) * GL_PITCH + GL_PITCH / 2;
    return 1;
}
