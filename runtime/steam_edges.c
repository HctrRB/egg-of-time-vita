/* PlayStation Vita ARC1 resources.bin reader for Steam multilingual translations (steam_edges.h).
 * Probes ux0:data/eggoftime/ and app0:resources.bin; extracts only Localize/<lang>/msg/ entries on demand. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "inflate.h"
#include "rt.h"
#include "steam_edges.h"

typedef struct Entry {
    const char *name;
    uint32_t off, size;
} Entry;

static char archive[1100];
static Entry *entries;
static int entry_count;
static SDL_AtomicInt found;
static char languages[16][16];
static int language_count;

static void unmask(uint8_t *p, size_t n, uint32_t seed) {
    uint32_t v = 0x19000000u + seed;
    for (size_t i = 0; i < n; i++) {
        v = v * 0x41C64E6Du + 12345u;
        p[i] ^= (uint8_t)(v >> 24);
    }
}

static uint8_t *read_at(const char *path, uint32_t off, uint32_t size) {
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (!io) return NULL;
    uint8_t *p = malloc(size ? size : 1);
    if (p && (SDL_SeekIO(io, off, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(io, p, size) != size)) free(p), p = NULL;
    SDL_CloseIO(io);
    return p;
}

static uint8_t *unpack(const char *path, uint32_t off, uint32_t size, size_t *len) {
    uint8_t *raw = size >= 4 ? read_at(path, off, size) : NULL;
    if (!raw) return NULL;
    unmask(raw, size, off);
    uint32_t n = (uint32_t)raw[0] << 24 | (uint32_t)raw[1] << 16 | (uint32_t)raw[2] << 8 | raw[3];
    uint8_t *out = malloc(n ? n : 1);
    long got = out ? rt_gunzip(raw + 4, size - 4, out, n) : -1;
    free(raw);
    if (got != (long)n) {
        free(out);
        return NULL;
    }
    *len = n;
    return out;
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}

static uint8_t *steam_file(const char *name, size_t *len) {
    Entry key = {name, 0, 0};
    const Entry *e = entries ? bsearch(&key, entries, (size_t)entry_count, sizeof *entries, by_name) : NULL;
    return e ? unpack(archive, e->off, e->size, len) : NULL;
}

uint8_t *se_read(const char *name, size_t *len) { return se_available() ? steam_file(name, len) : NULL; }

int se_has(const char *name) {
    Entry key = {name, 0, 0};
    return se_available() && entries && bsearch(&key, entries, (size_t)entry_count, sizeof *entries, by_name);
}

static int open_archive(const char *path) {
    uint8_t *h = read_at(path, 0, 16);
    if (!h) return 0;
    unmask(h, 16, 0);
    int ok = !memcmp(h, "ARC1", 4);
    uint32_t list_off = h[8] | (uint32_t)h[9] << 8 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 24;
    uint32_t list_size = h[12] | (uint32_t)h[13] << 8 | (uint32_t)h[14] << 16 | (uint32_t)h[15] << 24;
    free(h);
    size_t n = 0;
    uint8_t *list = ok ? unpack(path, list_off, list_size, &n) : NULL;
    if (!list || n < 4) {
        free(list);
        return 0;
    }
    uint32_t count = list[0] | (uint32_t)list[1] << 8 | (uint32_t)list[2] << 16 | (uint32_t)list[3] << 24;
    if (count > (n - 4) / 12) count = 0;
    entries = calloc(count ? count : 1, sizeof *entries);
    int k = 0;
    for (uint32_t i = 0; i < count && entries; i++) {
        const uint8_t *p = list + 4 + 12 * i;
        uint32_t at = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (at >= n || !memchr(list + at, 0, n - at)) continue;
        entries[k].name = (const char *)list + at;
        entries[k].off = p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
        entries[k].size = p[8] | (uint32_t)p[9] << 8 | (uint32_t)p[10] << 16 | (uint32_t)p[11] << 24;
        k++;
    }
    entry_count = k;
    if (!k) return 0;
    qsort(entries, (size_t)k, sizeof *entries, by_name);
    snprintf(archive, sizeof archive, "%s", path);
    return 1;
}

static void list_languages(void) {
    language_count = 0;
    for (int i = 0; i < entry_count && language_count < (int)SDL_arraysize(languages); i++) {
        const char *n = entries[i].name, *slash;
        if (strncmp(n, "Localize/", 9) || !(slash = strchr(n + 9, '/')) || strncmp(slash, "/msg/", 5)) continue;
        size_t len = (size_t)(slash - n - 9);
        if (!len || len >= sizeof languages[0]) continue;
        if (language_count && !strncmp(languages[language_count - 1], n + 9, len) && !languages[language_count - 1][len]) continue;
        memcpy(languages[language_count], n + 9, len);
        languages[language_count++][len] = 0;
    }
}

void se_init(void) {
    static const char *const vita_paths[] = {
        "ux0:data/eggoftime/resources.bin",
        "ux0:data/eggoftime/steam/resources.bin",
        "ux0:data/eggoftime/Steam/resources.bin",
        "app0:resources.bin",
    };
    int ok = 0;
    for (size_t i = 0; !ok && i < SDL_arraysize(vita_paths); i++) ok = open_archive(vita_paths[i]);
    if (ok) {
        rt_log("Steam translations archive: %s", archive);
        list_languages();
    }
    SDL_SetAtomicInt(&found, ok);
}

int se_available(void) { return SDL_GetAtomicInt(&found); }
int se_language_count(void) { return se_available() ? language_count : 0; }
const char *se_language(int i) { return languages[i]; }
