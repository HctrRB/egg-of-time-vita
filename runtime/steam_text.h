/* Steam multilingual text translations on PlayStation Vita (steam_text.c). */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Before the game starts: indexes the ROM's text files and serves the Steam language chosen in settings. */
void st_init(void);
/* Each frame (VBlank, game thread): a Steam language chosen in System Settings is served at once, and the game's
 * copies of the text files in RAM rewritten (the files are served with room for any language while a Steam copy is
 * connected). Text already drawn keeps its language until the game draws it again. */
void st_frame(void);
/* Powering the game on again (System Settings' restart), the game stopped: serves the language now chosen. */
void st_power_on(void);
/* The Steam language served (a code of the copy's Localize folders), "" the game's own text. */
const char *st_served(void);
/* Thread-safe copy of st_served() into dst. */
void st_served_copy(char *dst, size_t cap);
/* The bytes text file `path` (msg/big/mesk3.msg...) serves now, the language's or the ROM's; NULL if none. Game thread,
 * or before the game starts. */
const uint8_t *st_file_bytes(const char *path, uint32_t *size);
/* Thread-safe heap copy (SDL_malloc) of st_file_bytes(path, size); caller frees with SDL_free. */
uint8_t *st_file_copy(const char *path, uint32_t *size);
