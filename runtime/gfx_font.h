/* Extra font glyph renderer for Steam multilingual translations on PlayStation Vita (gfx_font.c). */
#pragma once

#include <stdint.h>

#include "recomp.h"

/* Extra glyph numbers past the game's built-in font tables (used by steam_text.c). */
#define GFXFONT_EXTRA 0x1000

/* Registers a fallback .ttf/.otf/.ttc font (e.g. NotoSansCJK-Regular.ttc); 0 on failure. */
int gfxfont_fallback(const char *file);
/* Registers a fallback font, preferring a TTC face matching Steam language lang when present. */
int gfxfont_fallback_lang(const char *file, const char *lang);
/* Returns the extra glyph number for Unicode code point c in big/small font, or -1 if unavailable. */
int gfxfont_extra(int small, uint32_t c);
/* Clears registered extra glyphs and fallback TTF faces. */
void gfxfont_extra_reset(void);
/* Optional native pixel masks for the selected Steam region. */
void gfxfont_load_pixels(const char *lang);
/* Registers Unicode code point c for ROM glyph index g in big/small font. */
void gfxfont_set_char(int small, int g, uint32_t c);
/* Thread-safe snapshot of a unified crisp glyph (ROM text or GFXFONT_EXTRA); returns 1 if overridden cleanly. */
int gfxfont_glyph_native(int small, int g, int *adv_out, uint8_t out[16][16]);
/* Thread-safe snapshot of an extra glyph's native 2-bpp pixels (0-3) and advance width. */
int gfxfont_extra_native(int small, int g, int *adv_out, uint8_t out[16][16]);
int gfxfont_extras(void);

/* Draws a short string using the game's own font routines into a 4-bpp tile buffer in RAM. */
int gfxfont_game_text(CPU *cpu, uint32_t slot, uint32_t buf, int wt, const char *text, int x, int y, int colour);
