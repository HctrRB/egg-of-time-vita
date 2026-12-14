/* Loads the ROM and recreates the state the DS firmware leaves before jumping to the ARM9 entry. */
#include <stdio.h>
#include <stdlib.h>
#ifdef EGG_VITA
#include <stdatomic.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#endif

#include "cheevos.h"
#include "dispatch.h"
#include "display.h"
#include "rt.h"
#include "video.h"
#include "vita_prof.h"
#include "widescreen.h"

RtRom rt_rom;
static char rom_last_err[256];
#ifdef EGG_VITA
#define VITA_ROM_PAGE_SHIFT 16u
#define VITA_ROM_PAGE_SIZE (1u << VITA_ROM_PAGE_SHIFT) /* 64 KiB */
#define VITA_ROM_MAX_BLOCKS 2048u                       /* 128 MiB max ROM */
#define VITA_ROM_PRELOAD_PAGES 32u                      /* 2 MiB initial synchronous preload */
#define VITA_ROM_HEADROOM_BYTES (64u * 1024u * 1024u)   /* keep >= 64 MiB free user RAM */

static SceUID rom_cache_blk = -1;
static SceUID rom_fd = -1;
static SceUID rom_pre_fd = -1;
static uint8_t *rom_cache_base;
static uint32_t rom_cache_pages;
static int rom_direct_full; /* 1 when every ROM block fits 1:1 in cache (0 evictions, lock-free reads) */
static atomic_uchar page_ready[VITA_ROM_MAX_BLOCKS];
static int16_t page_of_block[VITA_ROM_MAX_BLOCKS];
static int32_t block_of_page[VITA_ROM_MAX_BLOCKS];
static uint8_t ref_bit[VITA_ROM_MAX_BLOCKS];
static uint32_t clock_hand;
static uint32_t rom_blocks_total;
static SceKernelLwMutexWork rom_mtx;
static int rom_mtx_init;
static SceUID rom_pre_thread = -1;
static atomic_int rom_pre_stop;
#endif

const char *rt_rom_last_error(void) { return rom_last_err[0] ? rom_last_err : "unknown error"; }

static void free_rom_buf(void) {
#ifdef EGG_VITA
    if (rom_pre_thread >= 0) {
        atomic_store_explicit(&rom_pre_stop, 1, memory_order_release);
        sceKernelWaitThreadEnd(rom_pre_thread, NULL, NULL);
        sceKernelDeleteThread(rom_pre_thread);
        rom_pre_thread = -1;
    }
    if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
    if (rom_fd >= 0) {
        sceIoClose(rom_fd);
        rom_fd = -1;
    }
    if (rom_pre_fd >= 0) {
        sceIoClose(rom_pre_fd);
        rom_pre_fd = -1;
    }
    if (rom_cache_blk >= 0) {
        sceKernelFreeMemBlock(rom_cache_blk);
        rom_cache_blk = -1;
    }
    rom_cache_base = NULL;
    rom_cache_pages = 0;
    rom_direct_full = 0;
    rt_rom.data = NULL;
    rt_rom.size = 0;
    rom_blocks_total = 0;
    clock_hand = 0;
    for (uint32_t i = 0; i < VITA_ROM_MAX_BLOCKS; i++) {
        atomic_store_explicit(&page_ready[i], 0, memory_order_relaxed);
        page_of_block[i] = -1;
        block_of_page[i] = -1;
        ref_bit[i] = 0;
    }
    if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
#else
    free(rt_rom.data);
    rt_rom.data = NULL;
    rt_rom.size = 0;
#endif
    vita_prof_pool_set(VITA_POOL_ROM, 0);
}

void rt_rom_close(void) {
    free_rom_buf();
#ifdef EGG_VITA
    if (rom_mtx_init) {
        sceKernelDeleteLwMutex(&rom_mtx);
        rom_mtx_init = 0;
    }
#endif
}

#ifdef EGG_VITA
static int read_rom_block_locked(uint32_t blk, uint32_t slot) {
    uint8_t *dst = rom_cache_base + (size_t)slot * VITA_ROM_PAGE_SIZE;
    SceOff off = (SceOff)blk << VITA_ROM_PAGE_SHIFT;
    size_t rem = rt_rom.size - (size_t)off;
    SceSize want = (SceSize)(rem > VITA_ROM_PAGE_SIZE ? VITA_ROM_PAGE_SIZE : rem);
    SceSize got = 0;
    while (got < want) {
        int n = sceIoPread(rom_fd, dst + got, want - got, off + (SceOff)got);
        if (n <= 0) {
            rt_log("rom_pager: sceIoPread blk=%u off=0x%llx err=0x%08x",
                   blk, (unsigned long long)(off + got), (unsigned)n);
            return 0;
        }
        got += (SceSize)n;
    }
    if (want < VITA_ROM_PAGE_SIZE) memset(dst + want, 0xFF, VITA_ROM_PAGE_SIZE - want);
    return 1;
}

static int load_page_locked(uint32_t blk) {
    if (blk >= rom_blocks_total || !rom_cache_base) return -1;
    if (rom_direct_full) {
        if (atomic_load_explicit(&page_ready[blk], memory_order_acquire)) return (int)blk;
        if (rom_fd < 0) return -1;
        if (!read_rom_block_locked(blk, blk)) return -1;
        atomic_store_explicit(&page_ready[blk], 1, memory_order_release);
        return (int)blk;
    }
    int16_t existing = page_of_block[blk];
    if (existing >= 0) {
        ref_bit[existing] = 1;
        return existing;
    }
    if (rom_fd < 0) return -1;
    uint32_t slot = clock_hand;
    for (;;) {
        if (!ref_bit[slot]) break;
        ref_bit[slot] = 0;
        slot = (slot + 1u) % rom_cache_pages;
    }
    clock_hand = (slot + 1u) % rom_cache_pages;
    int32_t old_blk = block_of_page[slot];
    if (old_blk >= 0 && (uint32_t)old_blk < VITA_ROM_MAX_BLOCKS) {
        page_of_block[old_blk] = -1;
    }
    if (!read_rom_block_locked(blk, slot)) {
        block_of_page[slot] = -1;
        ref_bit[slot] = 0;
        return -1;
    }
    page_of_block[blk] = (int16_t)slot;
    block_of_page[slot] = (int32_t)blk;
    ref_bit[slot] = 1;
    return (int)slot;
}

/* Low-priority background prefetcher: reads 64 KiB blocks on its own fd outside rom_mtx
 * so Core 0 never stalls behind a background SD read, then closes both fds once 100% resident. */
static int rom_prefetch_main(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    uint8_t *tmp = (uint8_t *)malloc(VITA_ROM_PAGE_SIZE);
    SceUID pfd = rom_pre_fd;
    rom_pre_fd = -1;
    if (!tmp || pfd < 0) {
        if (tmp) free(tmp);
        if (pfd >= 0) sceIoClose(pfd);
        return 0;
    }
    for (uint32_t blk = VITA_ROM_PRELOAD_PAGES; blk < rom_blocks_total; blk++) {
        if (atomic_load_explicit(&rom_pre_stop, memory_order_acquire)) break;
        if (atomic_load_explicit(&page_ready[blk], memory_order_acquire)) continue;
        SceOff off = (SceOff)blk << VITA_ROM_PAGE_SHIFT;
        size_t rem = rt_rom.size - (size_t)off;
        SceSize want = (SceSize)(rem > VITA_ROM_PAGE_SIZE ? VITA_ROM_PAGE_SIZE : rem);
        SceSize got = 0;
        int ok = 1;
        while (got < want) {
            if (atomic_load_explicit(&rom_pre_stop, memory_order_acquire)) { ok = 0; break; }
            int n = sceIoPread(pfd, tmp + got, want - got, off + (SceOff)got);
            if (n <= 0) { ok = 0; break; }
            got += (SceSize)n;
        }
        if (ok) {
            if (want < VITA_ROM_PAGE_SIZE) memset(tmp + want, 0xFF, VITA_ROM_PAGE_SIZE - want);
            sceKernelLockLwMutex(&rom_mtx, 1, NULL);
            if (!atomic_load_explicit(&rom_pre_stop, memory_order_acquire) &&
                !atomic_load_explicit(&page_ready[blk], memory_order_relaxed) &&
                rom_cache_base) {
                memcpy(rom_cache_base + (size_t)blk * VITA_ROM_PAGE_SIZE, tmp, VITA_ROM_PAGE_SIZE);
                atomic_store_explicit(&page_ready[blk], 1, memory_order_release);
            }
            sceKernelUnlockLwMutex(&rom_mtx, 1);
        }
        /* Yield between 64 KiB reads so Core 2 presentation and SD writes stay responsive. */
        sceKernelDelayThread(1500);
    }
    sceIoClose(pfd);
    free(tmp);
    sceKernelLockLwMutex(&rom_mtx, 1, NULL);
    if (!atomic_load_explicit(&rom_pre_stop, memory_order_acquire) && rom_fd >= 0) {
        sceIoClose(rom_fd);
        rom_fd = -1;
    }
    sceKernelUnlockLwMutex(&rom_mtx, 1);
    return 0;
}
#endif

int rt_rom_read(uint32_t offset, void *dst, size_t len) {
    if (!dst || len == 0) return 1;
    if (offset >= rt_rom.size) return 0;
    size_t avail = rt_rom.size - offset;
    if (len > avail) len = avail;
#ifdef EGG_VITA
    uint8_t *out = (uint8_t *)dst;
    size_t done = 0;
    if (rom_direct_full && rom_cache_base) {
        while (done < len) {
            uint32_t cur = offset + (uint32_t)done;
            uint32_t blk = cur >> VITA_ROM_PAGE_SHIFT;
            uint32_t in_page = cur & (VITA_ROM_PAGE_SIZE - 1u);
            if (!atomic_load_explicit(&page_ready[blk], memory_order_acquire)) {
                if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
                int slot = load_page_locked(blk);
                if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
                if (slot < 0) return 0;
            }
            size_t chunk = VITA_ROM_PAGE_SIZE - in_page;
            if (chunk > len - done) chunk = len - done;
            memcpy(out + done, rom_cache_base + (size_t)blk * VITA_ROM_PAGE_SIZE + in_page, chunk);
            done += chunk;
        }
        return 1;
    }
    if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
    int ok = 1;
    while (done < len) {
        uint32_t cur = offset + (uint32_t)done;
        uint32_t blk = cur >> VITA_ROM_PAGE_SHIFT;
        uint32_t in_page = cur & (VITA_ROM_PAGE_SIZE - 1u);
        int slot = load_page_locked(blk);
        if (slot < 0) {
            ok = 0;
            break;
        }
        size_t chunk = VITA_ROM_PAGE_SIZE - in_page;
        if (chunk > len - done) chunk = len - done;
        memcpy(out + done, rom_cache_base + (size_t)slot * VITA_ROM_PAGE_SIZE + in_page, chunk);
        done += chunk;
    }
    if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
    return ok;
#else
    if (!rt_rom.data) return 0;
    memcpy(dst, rt_rom.data + offset, len);
    return 1;
#endif
}

const uint8_t *rt_rom_pin_64k(uint32_t offset, uint32_t *avail_out) {
    if (avail_out) *avail_out = 0;
    if (offset >= rt_rom.size) return NULL;
#ifdef EGG_VITA
    uint32_t blk = offset >> VITA_ROM_PAGE_SHIFT;
    uint32_t in_page = offset & (VITA_ROM_PAGE_SIZE - 1u);
    if (rom_direct_full && rom_cache_base) {
        if (!atomic_load_explicit(&page_ready[blk], memory_order_acquire)) {
            if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
            int slot = load_page_locked(blk);
            if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
            if (slot < 0) return NULL;
        }
        uint32_t rem_rom = (uint32_t)(rt_rom.size - offset);
        uint32_t rem_page = VITA_ROM_PAGE_SIZE - in_page;
        if (avail_out) *avail_out = rem_rom < rem_page ? rem_rom : rem_page;
        return rom_cache_base + (size_t)blk * VITA_ROM_PAGE_SIZE + in_page;
    }
    if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
    int slot = load_page_locked(blk);
    if (slot < 0) {
        if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
        return NULL;
    }
    uint32_t rem_rom = (uint32_t)(rt_rom.size - offset);
    uint32_t rem_page = VITA_ROM_PAGE_SIZE - in_page;
    if (avail_out) *avail_out = rem_rom < rem_page ? rem_rom : rem_page;
    return rom_cache_base + (size_t)slot * VITA_ROM_PAGE_SIZE + in_page;
#else
    if (!rt_rom.data) return NULL;
    if (avail_out) *avail_out = (uint32_t)(rt_rom.size - offset);
    return rt_rom.data + offset;
#endif
}

void rt_rom_unpin(void) {
#ifdef EGG_VITA
    if (!rom_direct_full && rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
#endif
}

uint8_t *rt_rom_ensure_range(uint32_t offset, size_t len) {
    if (len == 0) return NULL;
    if ((uint64_t)offset + (uint64_t)len > (uint64_t)rt_rom.size) return NULL;
#ifdef EGG_VITA
    if (!rom_direct_full || !rom_cache_base) return NULL;
    uint32_t first_blk = offset >> VITA_ROM_PAGE_SHIFT;
    uint32_t last_blk = (uint32_t)(((uint64_t)offset + (uint64_t)len - 1u) >> VITA_ROM_PAGE_SHIFT);
    for (uint32_t blk = first_blk; blk <= last_blk; blk++) {
        if (!atomic_load_explicit(&page_ready[blk], memory_order_acquire)) {
            if (rom_mtx_init) sceKernelLockLwMutex(&rom_mtx, 1, NULL);
            int slot = load_page_locked(blk);
            if (rom_mtx_init) sceKernelUnlockLwMutex(&rom_mtx, 1);
            if (slot < 0) return NULL;
        }
    }
    return rom_cache_base + offset;
#else
    return rt_rom.data ? rt_rom.data + offset : NULL;
#endif
}

static uint32_t rom32(uint32_t off) {
    uint32_t v = 0;
    if (off + 4u <= sizeof rt_rom.hdr) {
        memcpy(&v, rt_rom.hdr + off, 4);
        return v;
    }
    rt_rom_read(off, &v, 4);
    return v;
}

/* Through SDL's IO on PC/Android; 16 MiB Clock-paged NitroROM cache over sceIoPread on PS Vita (< 1 s boot). */
int rt_load_rom(const char *path) {
    rom_last_err[0] = 0;
#ifdef EGG_VITA
    if (!rom_mtx_init) {
        int rc = sceKernelCreateLwMutex(&rom_mtx, "egg_rom_mtx", SCE_KERNEL_ATTR_THREAD_FIFO, 0, NULL);
        if (rc < 0) {
            snprintf(rom_last_err, sizeof rom_last_err, "Cannot create ROM mutex (0x%08x)", (unsigned)rc);
            return 0;
        }
        rom_mtx_init = 1;
    }
    free_rom_buf();
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) {
        snprintf(rom_last_err, sizeof rom_last_err, "Cannot open file (0x%08x)", (unsigned)fd);
        return 0;
    }
    SceOff size64 = sceIoLseek(fd, 0, SCE_SEEK_END);
    if (size64 < 0x200 || (uint64_t)size64 > (uint64_t)VITA_ROM_MAX_BLOCKS * VITA_ROM_PAGE_SIZE) {
        snprintf(rom_last_err, sizeof rom_last_err, "Invalid ROM size: %lld bytes", (long long)size64);
        sceIoClose(fd);
        return 0;
    }
    size_t size = (size_t)size64;
    uint32_t blocks_total = (uint32_t)((size + VITA_ROM_PAGE_SIZE - 1u) / VITA_ROM_PAGE_SIZE);
    uint32_t want_pages = blocks_total;
    SceKernelFreeMemorySizeInfo minfo;
    minfo.size = sizeof minfo;
    if (sceKernelGetFreeMemorySize(&minfo) == 0) {
        uint64_t avail_for_rom = (uint64_t)minfo.size_user > VITA_ROM_HEADROOM_BYTES
                                     ? (uint64_t)minfo.size_user - VITA_ROM_HEADROOM_BYTES
                                     : (16u * 1024u * 1024u);
        uint32_t max_pages = (uint32_t)(avail_for_rom >> VITA_ROM_PAGE_SHIFT);
        if (max_pages < 256u) max_pages = 256u;
        if (want_pages > max_pages) want_pages = max_pages;
    }
    void *base = NULL;
    SceUID blk = -1;
    SceSize cache_bytes = 0;
    static const uint32_t fallback_pages[4] = {0u, 1024u, 512u, 256u};
    for (int attempt = 0; attempt < 4; attempt++) {
        uint32_t try_pages = attempt == 0 ? want_pages : fallback_pages[attempt];
        if (try_pages > blocks_total) try_pages = blocks_total;
        if (try_pages < 256u && blocks_total >= 256u) try_pages = 256u;
        cache_bytes = (SceSize)(try_pages * VITA_ROM_PAGE_SIZE);
        blk = sceKernelAllocMemBlock("egg_rom_cache", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, cache_bytes, NULL);
        if (blk >= 0 && sceKernelGetMemBlockBase(blk, &base) >= 0 && base) {
            want_pages = try_pages;
            break;
        }
        if (blk >= 0) sceKernelFreeMemBlock(blk);
        blk = -1;
        base = NULL;
    }
    if (blk < 0 || !base) {
        vita_prof_pool_fail(VITA_POOL_ROM, (uint64_t)cache_bytes);
        snprintf(rom_last_err, sizeof rom_last_err, "Alloc ROM cache failed (free=%u MiB)",
                 (unsigned)(minfo.size_user >> 20));
        sceIoClose(fd);
        return 0;
    }
    rom_cache_blk = blk;
    rom_cache_base = (uint8_t *)base;
    rom_cache_pages = want_pages;
    rom_direct_full = (want_pages >= blocks_total);
    rom_fd = fd;
    rt_rom.data = NULL;
    rt_rom.size = size;
    rom_blocks_total = blocks_total;
    for (uint32_t i = 0; i < VITA_ROM_MAX_BLOCKS; i++) {
        atomic_store_explicit(&page_ready[i], 0, memory_order_relaxed);
        page_of_block[i] = -1;
        block_of_page[i] = -1;
        ref_bit[i] = 0;
    }
    clock_hand = 0;

    /* Preload initial ~2 MiB (header, FAT/FNT, initial overlays) in a single sequential read for < 1.0 s boot. */
    uint32_t preload_blocks = rom_blocks_total < VITA_ROM_PRELOAD_PAGES ? rom_blocks_total : VITA_ROM_PRELOAD_PAGES;
    size_t preload_bytes = (size_t)preload_blocks * VITA_ROM_PAGE_SIZE;
    if (preload_bytes > size) preload_bytes = size;
    size_t got = 0;
    while (got < preload_bytes) {
        int n = sceIoPread(rom_fd, rom_cache_base + got, (SceSize)(preload_bytes - got), (SceOff)got);
        if (n <= 0) {
            snprintf(rom_last_err, sizeof rom_last_err, "Preload sceIoPread error 0x%08x at %lu",
                     (unsigned)n, (unsigned long)got);
            free_rom_buf();
            return 0;
        }
        got += (size_t)n;
    }
    if (preload_bytes < (size_t)preload_blocks * VITA_ROM_PAGE_SIZE) {
        memset(rom_cache_base + preload_bytes, 0xFF, (size_t)preload_blocks * VITA_ROM_PAGE_SIZE - preload_bytes);
    }
    for (uint32_t b = 0; b < preload_blocks; b++) {
        atomic_store_explicit(&page_ready[b], 1, memory_order_release);
        page_of_block[b] = (int16_t)b;
        block_of_page[b] = (int32_t)b;
        ref_bit[b] = 1;
    }
    clock_hand = preload_blocks % rom_cache_pages;
    memcpy(rt_rom.hdr, rom_cache_base, sizeof rt_rom.hdr);
    vita_prof_pool_set(VITA_POOL_ROM, (uint64_t)cache_bytes);
    rt_log("vita rom cache: %u MiB (%s, preload=%u MiB)", (unsigned)(cache_bytes >> 20),
           rom_direct_full ? "full-direct lock-free" : "clock-paged",
           (unsigned)((preload_blocks * VITA_ROM_PAGE_SIZE) >> 20));
    if (rom_direct_full && preload_blocks < rom_blocks_total) {
        atomic_store_explicit(&rom_pre_stop, 0, memory_order_release);
        rom_pre_fd = sceIoOpen(path, SCE_O_RDONLY, 0);
        if (rom_pre_fd >= 0) {
            rom_pre_thread = sceKernelCreateThread("egg_rom_pre", rom_prefetch_main, 140, 16 * 1024, 0, 0x40000, NULL);
            if (rom_pre_thread >= 0) {
                if (sceKernelStartThread(rom_pre_thread, 0, NULL) < 0) {
                    sceKernelDeleteThread(rom_pre_thread);
                    rom_pre_thread = -1;
                    sceIoClose(rom_pre_fd);
                    rom_pre_fd = -1;
                }
            } else {
                sceIoClose(rom_pre_fd);
                rom_pre_fd = -1;
            }
        }
    } else if (rom_direct_full && preload_blocks >= rom_blocks_total) {
        sceIoClose(rom_fd);
        rom_fd = -1;
    }
#else
    SDL_IOStream *f = SDL_IOFromFile(path, "rb");
    if (!f) {
        snprintf(rom_last_err, sizeof rom_last_err, "Cannot open file: %s", SDL_GetError());
        return 0;
    }
    Sint64 size = SDL_GetIOSize(f);
    if (size < 0x200) {
        snprintf(rom_last_err, sizeof rom_last_err, "Invalid ROM size: %lld bytes", (long long)size);
        SDL_CloseIO(f);
        return 0;
    }
    if (rt_rom.data) free_rom_buf();
    rt_rom.data = malloc((size_t)size);
    if (!rt_rom.data) {
        vita_prof_pool_fail(VITA_POOL_ROM, (uint64_t)size);
        snprintf(rom_last_err, sizeof rom_last_err, "Out of memory (%lu bytes)", (unsigned long)size);
        SDL_CloseIO(f);
        return 0;
    }
    rt_rom.size = (size_t)size;
    size_t got = 0;
    const size_t chunk = 1024u * 1024u;
    while (got < (size_t)size) {
        size_t want = (size_t)size - got;
        if (want > chunk) want = chunk;
        size_t n = SDL_ReadIO(f, rt_rom.data + got, want);
        if (n == 0) break;
        got += n;
    }
    SDL_CloseIO(f);
    if (got != (size_t)size) {
        snprintf(rom_last_err, sizeof rom_last_err, "Short read: %lu / %lu bytes", (unsigned long)got, (unsigned long)size);
        free_rom_buf();
        return 0;
    }
    memcpy(rt_rom.hdr, rt_rom.data, sizeof rt_rom.hdr);
    vita_prof_pool_set(VITA_POOL_ROM, (uint64_t)size);
#endif
    snprintf(rt_rom.path, sizeof rt_rom.path, "%s", path);
    size_t n = strlen(path);
    const char *dot = strrchr(path, '.');
    if (dot && strpbrk(dot, "/\\") == NULL) n = (size_t)(dot - path);
    snprintf(rt_rom.save_path, sizeof rt_rom.save_path, "%.*s.sav", (int)n, path);
    snprintf(rt_rom.state_path, sizeof rt_rom.state_path, "%.*s.state", (int)n, path);
    memcpy(rt_rom.code, rt_rom.hdr + 0x0C, 4);
    rt_rom.code[4] = 0;
    return 1;
}

/* Firmware user settings (GBATEK "DS Firmware User Settings"), as the firmware copies them to RAM. */
#define USER_SETTINGS 0x027FFC80u

static void write_user_settings(uint32_t a) {
    for (uint32_t i = 0; i < 0x70; i++) rt_w8(a + i, 0);
    rt_w16(a + 0x00, 5);    /* version */
    rt_w8(a + 0x03, 1);     /* birthday month */
    rt_w8(a + 0x04, 1);     /* birthday day */
    static const char name[] = "Crono";
    for (uint32_t i = 0; i < sizeof name - 1; i++) rt_w16(a + 0x06 + 2 * i, (uint8_t)name[i]);
    rt_w16(a + 0x1A, sizeof name - 1);
    /* Touch calibration: two ADC/screen point pairs, 16 ADC units per pixel. */
    rt_w16(a + 0x58, 32 * 16); rt_w16(a + 0x5A, 32 * 16); rt_w8(a + 0x5C, 32); rt_w8(a + 0x5D, 32);
    rt_w16(a + 0x5E, 224 * 16); rt_w16(a + 0x60, 160 * 16); rt_w8(a + 0x62, 224); rt_w8(a + 0x63, 160);
    /* Language (the Japanese game has Japanese and English; the USA and European games English and French),
     * backlight max. */
    rt_w16(a + 0x64, display_language() | 3 << 4);
}

int rt_language(void) { return rt_r16(USER_SETTINGS + 0x64) & 7; }

/* Console Wi-Fi MAC address, which the ARM7 copies from firmware to RAM at power-on (OS_GetMacAddress).
 * DS Protect's emulator check (func_0204e334) treats an all-zero MAC, or the one emulators used
 * (00:09:BF:00:00:31), as an emulator; the game then routes the first time warp into a copy that never
 * ends. Any other Nintendo-OUI address is what a retail DS has. */
#define CONSOLE_MAC 0x027FFCF4u

void rt_write_console_mac(void) {
    static const uint8_t mac[6] = {0x00, 0x09, 0xBF, 0x45, 0x47, 0x47};
    for (uint32_t i = 0; i < 6; i++) rt_w8(CONSOLE_MAC + i, mac[i]);
}

int rt_console_mac_missing(void) {
    for (uint32_t i = 0; i < 6; i++) {
        if (rt_r8(CONSOLE_MAC + i)) return 0;
    }
    return 1;
}

void rt_boot(CPU *cpu) {
    uint32_t arm9_off = rom32(0x20), arm9_entry = rom32(0x24), arm9_addr = rom32(0x28), arm9_size = rom32(0x2C);
    if ((uint64_t)arm9_off + arm9_size > rt_rom.size) rt_fatal(cpu, "ARM9 binary outside ROM");
    cheevos_reset(); /* powered on again: achievements watch the new run */

    /* The firmware copies the cartridge header to 0x027FFE00 and the ARM9 binary (still compressed) to RAM. */
    for (uint32_t i = 0; i < 0x170; i++) rt_w8(0x027FFE00u + i, rt_rom.hdr[i]);
    {
        static uint8_t boot_buf[4096];
        for (uint32_t pos = 0; pos < arm9_size;) {
            uint32_t chunk = arm9_size - pos;
            if (chunk > sizeof boot_buf) chunk = sizeof boot_buf;
            if (!rt_rom_read(arm9_off + pos, boot_buf, chunk)) {
                rt_fatal(cpu, "cannot read ARM9 binary from ROM at 0x%x", arm9_off + pos);
            }
            for (uint32_t j = 0; j < chunk; j++) rt_w8(arm9_addr + pos + j, boot_buf[j]);
            pos += chunk;
        }
    }
    /* Cartridge chip ID as the firmware stores it (Macronix-style 128 MB mask ROM). */
    uint32_t chip_id = 0x00007FC2u;
    rt_w32(0x027FF800u, chip_id);
    rt_w32(0x027FF804u, chip_id);
    rt_w32(0x027FFC00u, chip_id);
    rt_w32(0x027FFC04u, chip_id);
    rt_w16(0x027FFC40u, 1); /* boot indicator: booted from cartridge */
    write_user_settings(USER_SETTINGS);
    rt_write_console_mac();

    if (arm9_entry != rt_game->entry_point) {
        rt_fatal(cpu, "ROM entry 0x%08x does not match recompiled entry 0x%08x", arm9_entry, rt_game->entry_point);
    }
    hw_reset();
    video_reset();
    ws_reset();
    pxi_reset();
    card_reset();
    rt_dispatch_invalidate();
    sched_init();
    rt_cpu_reset(cpu);
    R[13] = 0x02FFFC80u; /* temporary stack; crt0 sets its own */
    rt_log("boot: ARM9 0x%x bytes at 0x%08x, entry 0x%08x", arm9_size, arm9_addr, arm9_entry);
    rt_ret_push(cpu, 0);
    if (getenv("EGG_SELFTEST")) rt_selftest(cpu);
    if (getenv("EGG_WATCH_WRITE")) rt_watch_word = (uint32_t)strtoul(getenv("EGG_WATCH_WRITE"), NULL, 16) & ~3u;
    RT_CALL_ADDR(arm9_entry, 0);
    rt_fatal(cpu, "ARM9 entry function returned");
}
