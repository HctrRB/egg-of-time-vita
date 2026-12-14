/* Cartridge bus, KEY2 data mode as seen by the ARM9 (encryption is transparent here).
 * Transfers complete instantly: data is staged when ROMCTRL starts and drained through 0x04100010
 * by the CPU or by a DMA channel in "DS cartridge slot" mode. */
#include <stdio.h>
#include <stdlib.h>

#include "resume.h"
#include "resume_files.h"
#include "rt.h"
#include "vita_prof.h"

#define ROMCTRL 0x1A4u
#define CHIP_ID 0x00007FC2u /* must match the value boot.c stores at 0x027FF800 */

static uint8_t buf[0x4000];
static uint32_t len, pos;

void card_reset(void) { len = pos = 0; }

/* A card-mode DMA channel fetches each time a word becomes ready; keep triggering while it consumes data. */
void card_pump_dma(void) {
    for (uint32_t before = ~0u; pos < len && pos != before;) {
        before = pos;
        dma_trigger(DMA_START_CARD);
    }
}

static void finish(void) {
    io_set32(ROMCTRL, io_get32(ROMCTRL) & ~((1u << 31) | (1u << 23)));
    if (io_get16(0x1A0) & (1u << 14)) irq_raise(IRQ_CARD_DONE);
}

void card_romctrl_written(void) {
    uint32_t ctl = io_get32(ROMCTRL);
    uint32_t bs = (ctl >> 24) & 7;
    len = bs == 0 ? 0 : bs == 7 ? 4 : 0x100u << bs;
    pos = 0;
    uint8_t cmd[8];
    memcpy(cmd, &rt_io[0x1A8], 8);

    switch (cmd[0]) {
    case 0xB7: { /* read data */
        uint32_t addr = (uint32_t)cmd[1] << 24 | (uint32_t)cmd[2] << 16 | (uint32_t)cmd[3] << 8 | cmd[4];
        if (addr < 0x8000u) addr = 0x8000u + (addr & 0x1FFu); /* secure area is not readable in this mode */
#ifdef EGG_VITA
        uint32_t page_base = addr & ~0xFFFu;
        if (page_base < rt_rom.size) {
            uint32_t avail = 0;
            const uint8_t *page = rt_rom_pin_64k(page_base, &avail);
            if (!page) {
                memset(buf, 0xFF, len);
                break;
            }
            uint32_t page_len = avail < 0x1000u ? avail : 0x1000u;
            uint32_t pos_in = addr & 0xFFFu;
            uint32_t done = 0;
            while (done < len) {
                uint32_t rem = len - done;
                if (pos_in < page_len) {
                    uint32_t chunk = page_len - pos_in;
                    if (chunk > rem) chunk = rem;
                    memcpy(buf + done, page + pos_in, chunk);
                    done += chunk;
                    pos_in = (pos_in + chunk) & 0xFFFu;
                } else {
                    uint32_t chunk = 0x1000u - pos_in;
                    if (chunk > rem) chunk = rem;
                    memset(buf + done, 0xFF, chunk);
                    done += chunk;
                    pos_in = (pos_in + chunk) & 0xFFFu;
                }
            }
            rt_rom_unpin();
        } else if (rt_rom.more && page_base + 0x1000u > rt_rom.more_at &&
                   page_base < rt_rom.more_at + rt_rom.more_size) {
            uint32_t pos_in = addr & 0xFFFu;
            uint32_t done = 0;
            while (done < len) {
                uint32_t a = page_base | pos_in;
                uint32_t rem = len - done;
                uint32_t to_wrap = 0x1000u - pos_in;
                uint32_t span = rem < to_wrap ? rem : to_wrap;
                if (a >= rt_rom.more_at && a < rt_rom.more_at + rt_rom.more_size) {
                    uint32_t moff = a - rt_rom.more_at;
                    uint32_t mrem = rt_rom.more_size - moff;
                    uint32_t chunk = span < mrem ? span : mrem;
                    memcpy(buf + done, rt_rom.more + moff, chunk);
                    done += chunk;
                    pos_in = (pos_in + chunk) & 0xFFFu;
                } else {
                    uint32_t chunk = span;
                    if (a < rt_rom.more_at && rt_rom.more_at - a < chunk) {
                        chunk = rt_rom.more_at - a;
                    }
                    memset(buf + done, 0xFF, chunk);
                    done += chunk;
                    pos_in = (pos_in + chunk) & 0xFFFu;
                }
            }
        } else {
            memset(buf, 0xFF, len);
        }
#else
        for (uint32_t i = 0; i < len; i++) {
            /* Reads wrap within a 4 KB page. */
            uint32_t a = (addr & ~0xFFFu) | ((addr + i) & 0xFFFu);
            buf[i] = a < rt_rom.size ? rt_rom.data[a] : rt_rom.more && a - rt_rom.more_at < rt_rom.more_size ? rt_rom.more[a - rt_rom.more_at] : 0xFF;
        }
#endif
        break;
    }
    case 0xB8: /* chip ID */
        for (uint32_t i = 0; i < len; i += 4) memcpy(&buf[i], &(uint32_t){CHIP_ID}, 4);
        break;
    default:
        rt_log("card: unhandled command %02x %02x%02x%02x%02x %02x%02x%02x", cmd[0], cmd[1], cmd[2], cmd[3], cmd[4],
               cmd[5], cmd[6], cmd[7]);
        memset(buf, 0xFF, len);
        break;
    }

    if (len == 0) {
        finish();
        return;
    }
    io_set32(ROMCTRL, ctl | (1u << 23));
    card_pump_dma();
}

/* ---- backup memory (save chip) ----
 * CARDiCommandArg (shared with the ARM7): +0 result, +4 backup type, +8 id, +0xC src, +0x10 dst, +0x14 len.
 * Backup type: bits 0-7 device (1 EEPROM, 2 FLASH, 3 FRAM), bits 8-15 log2(size). */
enum { REQ_IDENTIFY = 2, REQ_READ = 6, REQ_WRITE = 7, REQ_PROGRAM = 8, REQ_VERIFY = 9 };
enum { RESULT_SUCCESS = 0, RESULT_FAILURE = 1, RESULT_INVALID_PARAM = 2 };

static uint8_t *backup;
static uint32_t backup_size;
static char disk_id[64] = "none"; /* the .sav as the game last read or wrote it (resume_files.c's id) */
static SDL_AtomicInt save_err_flag;
static char save_err_msg[256];
#ifdef EGG_VITA
/* Coalesce multi-page SPI save bursts (Chrono Trigger issues ~28 consecutive REQ_WRITE/REQ_PROGRAM
 * calls per in-game save) into one atomic 64 KiB .sav write + one background CT.resume write. */
static int backup_dirty;
static Uint64 backup_last_write_ms;
#endif

int card_poll_save_error(char *out, size_t n) {
    if (!SDL_CompareAndSwapAtomicInt(&save_err_flag, 1, 0)) return 0;
    snprintf(out, n, "%s", save_err_msg);
    return 1;
}

int card_write_atomic(const char *path, const uint8_t *data, size_t size) {
    char tmp[1100], bak[1100];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp ||
        (size_t)snprintf(bak, sizeof bak, "%s.bak", path) >= sizeof bak) {
        return 0;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    size_t wrote = fwrite(data, 1, size, f);
    if (fflush(f) != 0) wrote = 0;
    if (fclose(f) != 0 || wrote != size) {
        SDL_RemovePath(tmp);
        return 0;
    }
    /* Verify written byte count before replacing the live save. */
    SDL_PathInfo tmp_info;
    if (!SDL_GetPathInfo(tmp, &tmp_info) || tmp_info.size != (Uint64)size) {
        SDL_RemovePath(tmp);
        return 0;
    }
    SDL_PathInfo cur_info;
    int had_cur = SDL_GetPathInfo(path, &cur_info) && cur_info.type == SDL_PATHTYPE_FILE;
    if (had_cur) {
        SDL_RemovePath(bak);
        if (!SDL_RenamePath(path, bak)) {
            SDL_RemovePath(tmp);
            return 0;
        }
    }
    if (!SDL_RenamePath(tmp, path)) {
        if (had_cur) SDL_RenamePath(bak, path);
        SDL_RemovePath(tmp);
        return 0;
    }
    return 1;
}

int card_load_with_backup(const char *path, uint8_t *dst, size_t size, size_t *got_out, int *used_bak) {
    *got_out = 0;
    if (used_bak) *used_bak = 0;
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t got = fread(dst, 1, size, f);
        fclose(f);
        if (got > 0) {
            *got_out = got;
            return 1;
        }
    }
    char bak[1100];
    if ((size_t)snprintf(bak, sizeof bak, "%s.bak", path) < sizeof bak) {
        FILE *fb = fopen(bak, "rb");
        if (fb) {
            size_t got = fread(dst, 1, size, fb);
            fclose(fb);
            if (got > 0) {
                *got_out = got;
                if (used_bak) *used_bak = 1;
                return 1;
            }
        }
    }
    return 0;
}

static void backup_open(uint32_t size) {
    backup = malloc(size);
    if (!backup) {
        vita_prof_pool_fail(VITA_POOL_BACKUP, size);
        rt_fatal(rt_cur_cpu, "out of memory for backup");
    }
    vita_prof_pool_set(VITA_POOL_BACKUP, size);
    backup_size = size;
    memset(backup, 0xFF, size); /* erased chip */
    size_t got = 0;
    int used_bak = 0;
    if (card_load_with_backup(rt_rom.save_path, backup, size, &got, &used_bak)) {
        rt_log("card: loaded %lu bytes of save data from %s%s", (unsigned long)got, rt_rom.save_path, used_bak ? " (recovered .bak)" : "");
        resume_id_of(backup, got, disk_id, sizeof disk_id);
    }
}

static void backup_flush(void) {
    if (!backup || !backup_size) return;
    if (!card_write_atomic(rt_rom.save_path, backup, backup_size)) {
        rt_log("card: cannot write %s safely", rt_rom.save_path);
        snprintf(save_err_msg, sizeof save_err_msg, "Save write failed!");
        SDL_SetAtomicInt(&save_err_flag, 1);
        return;
    }
    resume_id_of(backup, backup_size, disk_id, sizeof disk_id);
    resume_sav_written(); /* the resume state goes with the .sav as it is now */
}

void card_flush_now(void) {
#ifdef EGG_VITA
    if (backup_dirty) {
        backup_dirty = 0;
        backup_flush();
    }
#endif
}

void card_tick(void) {
#ifdef EGG_VITA
    if (backup_dirty && (SDL_GetTicks() - backup_last_write_ms) >= 350u) {
        backup_dirty = 0;
        backup_flush();
    }
#endif
}

uint32_t card_backup_request(uint32_t req, uint32_t cmd) {
    uint32_t type = rt_r32(cmd + 4);
    uint32_t src = rt_r32(cmd + 0xC), dst = rt_r32(cmd + 0x10), len = rt_r32(cmd + 0x14);
    uint32_t size = 1u << ((type >> 8) & 0xFF);
    if (req == REQ_IDENTIFY) return RESULT_SUCCESS;
    if (req < REQ_READ || req > REQ_VERIFY) {
        rt_log("card: backup request %u not emulated", req);
        return RESULT_SUCCESS;
    }
    if (!backup) backup_open(size);
    uint32_t off = req == REQ_READ ? src : dst;
    if (len > backup_size || off > backup_size - len) return RESULT_INVALID_PARAM;
    switch (req) {
    case REQ_READ:
        for (uint32_t i = 0; i < len; i++) rt_w8(dst + i, backup[off + i]);
        return RESULT_SUCCESS;
    case REQ_WRITE:
    case REQ_PROGRAM:
        for (uint32_t i = 0; i < len; i++) backup[off + i] = (uint8_t)rt_r8(src + i);
#ifdef EGG_VITA
        backup_dirty = 1;
        backup_last_write_ms = SDL_GetTicks();
#else
        backup_flush();
#endif
        return RESULT_SUCCESS;
    default: /* REQ_VERIFY */
        for (uint32_t i = 0; i < len; i++) {
            if (backup[off + i] != rt_r8(src + i)) return RESULT_FAILURE;
        }
        return RESULT_SUCCESS;
    }
}

uint32_t card_read_data(void) {
    if (pos >= len) return 0xFFFFFFFFu;
    uint32_t v;
    memcpy(&v, &buf[pos], 4);
    pos += 4;
    if (pos >= len) finish();
    return v;
}

/* The backup chip's contents are part of the state; the .sav file changes only when the game writes again. */
/* Game thread: the .sav as the game last read or wrote it ("none": never), as resume_files.c gives a .sav's id. The
 * resume state's .sav-id is this, taken with its snapshot: a .sav changed behind the game's back (imported while it
 * runs) then never matches, while a save state the player loaded (an older card image, the .sav untouched) does. */
void card_backup_id(char *out, size_t n) { snprintf(out, n, "%s", disk_id); }

void card_state(RtStateIO *s) {
    static uint8_t image[0x10000];
    uint32_t size = backup ? backup_size : 0;
    if (size > sizeof image) rt_fatal(NULL, "state: backup chip larger than %u bytes", (unsigned)sizeof image);
    if (rt_state_saving(s) && size) memcpy(image, backup, size);
    RT_STATE(s, buf);
    RT_STATE(s, len);
    RT_STATE(s, pos);
    RT_STATE(s, size);
    RT_STATE(s, image);
    if (rt_state_loading(s) && size) {
        if (!backup) backup_open(size);
        if (size <= sizeof image && size == backup_size) memcpy(backup, image, size);
    }
}
