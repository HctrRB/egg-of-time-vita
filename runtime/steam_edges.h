/* PlayStation Vita ARC1 resources.bin reader for Steam multilingual text translations (steam_edges.c).
 * Reads only Localize/<lang>/msg/ entries from ux0:data/eggoftime/resources.bin (or app0:resources.bin). */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Probes PS Vita locations for resources.bin (ux0:data/eggoftime/..., app0:resources.bin). */
void se_init(void);
int se_available(void);

/* Unpacks a file from the ARC1 archive (caller frees); NULL if absent. */
uint8_t *se_read(const char *name, size_t *len);
int se_has(const char *name);

/* Lists available translation language codes (Localize/<code>/msg/). */
int se_language_count(void);
const char *se_language(int i);

/* Room edges are permanently disabled on PS Vita (no-op inline helpers for shared callers). */
#define SE_OUT (-1)
#define SE_ENTRY 0x10000
#define SE_PICTURE 0x20000
static inline int se_room(int location, int left, int right, uint32_t metatiles, uint32_t chr) {
    (void)location; (void)left; (void)right; (void)metatiles; (void)chr;
    return 0;
}
static inline int32_t se_at(int bg, int x, int y) { (void)bg; (void)x; (void)y; return SE_OUT; }
static inline void se_room_columns(int *x0, int *x1) { if (x0) *x0 = 0; if (x1) *x1 = 0; }
static inline void se_span(int *x0, int *x1) { if (x0) *x0 = 0; if (x1) *x1 = 0; }
static inline const uint8_t *se_picture(int32_t code) { (void)code; return NULL; }
