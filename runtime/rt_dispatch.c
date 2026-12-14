#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#endif

#include <string.h>
#include "dispatch.h"
#include "elf_load.h"
#include "rt.h"
#include "vita_prof.h"

const RtGame *rt_game;

#define DISPATCH_CACHE_SIZE 8192u
#define DISPATCH_CACHE_MASK (DISPATCH_CACHE_SIZE - 1u)
#define OVERLAY_CACHE_MAX 128

typedef struct DispatchSlot {
    uint32_t addr;       /* even address (no Thumb bit), 0 = empty */
    uint32_t epoch;      /* invalidated O(1) on overlay/reset/state load */
    uint32_t sig_off;    /* offset from addr for second 32-bit quick check */
    uint64_t quick_sig;  /* 2 x 32-bit words from rt_main_ram if RT_IS_MAIN */
    uint8_t is_main;     /* 1 if quick_sig valid */
    uint8_t is_whole;    /* 1 if requires mod->any(cpu, addr) */
    RtFunc fn;
    const RtModule *mod;
} DispatchSlot;

static DispatchSlot dispatch_cache[DISPATCH_CACHE_SIZE];
static uint32_t dispatch_epoch = 1;
static const RtModule *ov_mod_cache[OVERLAY_CACHE_MAX];
static int ov_mod_cached;

typedef struct CodeRange {
    uint32_t lo;
    uint32_t hi;
} CodeRange;

enum { CODE_RANGE_CAP = 64 };
static CodeRange code_ranges[CODE_RANGE_CAP];
static int code_range_n;
static const RtGame *code_range_for;
static uint32_t code_min_addr, code_max_addr;

static uint32_t norm_code_addr(uint32_t a) {
    if ((a >> 24) == 0x02u) return 0x02000000u | (a & (RT_MAIN_RAM_SIZE - 1u));
    return a;
}

static void ensure_code_ranges(void) {
    if (code_range_for == rt_game) return;
    code_range_for = rt_game;
    code_range_n = 0;
    code_min_addr = 0xFFFFFFFFu;
    code_max_addr = 0u;
    if (!rt_game || !rt_game->module_count) return;
    for (unsigned i = 0; i < rt_game->module_count; i++) {
        const RtModule *m = &rt_game->modules[i];
        if (m->end <= m->base) continue;
        uint32_t lo = norm_code_addr(m->base);
        uint32_t hi = lo + (m->end - m->base);
        if (lo < code_min_addr) code_min_addr = lo;
        if (hi > code_max_addr) code_max_addr = hi;
        int merged = 0;
        for (int j = 0; j < code_range_n; j++) {
            if (lo <= code_ranges[j].hi && hi >= code_ranges[j].lo) {
                if (lo < code_ranges[j].lo) code_ranges[j].lo = lo;
                if (hi > code_ranges[j].hi) code_ranges[j].hi = hi;
                merged = 1;
                break;
            }
        }
        if (!merged && code_range_n < CODE_RANGE_CAP) {
            code_ranges[code_range_n++] = (CodeRange){lo, hi};
        }
    }
    /* Collapse any intervals that became adjacent/overlapping after growing. */
    for (int i = 0; i < code_range_n; i++) {
        for (int j = i + 1; j < code_range_n; ) {
            if (code_ranges[j].lo <= code_ranges[i].hi && code_ranges[j].hi >= code_ranges[i].lo) {
                if (code_ranges[j].lo < code_ranges[i].lo) code_ranges[i].lo = code_ranges[j].lo;
                if (code_ranges[j].hi > code_ranges[i].hi) code_ranges[i].hi = code_ranges[j].hi;
                code_ranges[j] = code_ranges[--code_range_n];
            } else {
                j++;
            }
        }
    }
}

void rt_dispatch_invalidate(void) {
    if (++dispatch_epoch == 0) {
        memset(dispatch_cache, 0, sizeof dispatch_cache);
        dispatch_epoch = 1;
    }
}

void rt_dispatch_invalidate_range(uint32_t dst, uint32_t bytes) {
    if (bytes == 0u) return;
    if (!rt_game) {
        rt_dispatch_invalidate();
        return;
    }
    uint32_t region = dst >> 24;
    if (region >= 0x04u) return; /* I/O, palette, VRAM, OAM never hold executable ARM9 code */
    ensure_code_ranges();
    if (code_range_n == 0) return;
    uint32_t lo = norm_code_addr(dst);
    uint64_t end64 = (uint64_t)lo + (uint64_t)bytes;
    uint32_t hi = end64 > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)end64;
    if (hi <= code_min_addr || lo >= code_max_addr) return;
    for (int i = 0; i < code_range_n; i++) {
        if (lo < code_ranges[i].hi && hi > code_ranges[i].lo) {
            rt_dispatch_invalidate();
            return;
        }
    }
}

static inline int code_quick_sig(uint32_t addr, uint32_t sig_off, uint64_t *out) {
    if (RT_IS_MAIN(addr)) {
        uint32_t off0 = addr & (RT_MAIN_RAM_SIZE - 1u);
        uint32_t off1 = (addr + sig_off) & (RT_MAIN_RAM_SIZE - 1u);
        if (off0 > RT_MAIN_RAM_SIZE - 4u || off1 > RT_MAIN_RAM_SIZE - 4u) return 0;
        uint32_t w0, w1;
        memcpy(&w0, &rt_main_ram[off0], 4);
        memcpy(&w1, &rt_main_ram[off1], 4);
        *out = (uint64_t)w0 | ((uint64_t)w1 << 32);
        return 1;
    }
    if ((addr >> 24) <= 0x01u) {
        uint32_t off0 = addr & (RT_ITCM_SIZE - 1u);
        uint32_t off1 = (addr + sig_off) & (RT_ITCM_SIZE - 1u);
        if (off0 > RT_ITCM_SIZE - 4u || off1 > RT_ITCM_SIZE - 4u) return 0;
        uint32_t w0, w1;
        memcpy(&w0, &rt_itcm[off0], 4);
        memcpy(&w1, &rt_itcm[off1], 4);
        *out = (uint64_t)w0 | ((uint64_t)w1 << 32);
        return 2;
    }
    return 0;
}

#ifdef __ANDROID__
/* The phone builds the library with TinyCC, and Android's loader refuses it (elf_load.h): ours loads it, with the
 * runtime's symbols from libmain.so (this library) and the C library's from the process. */
static void *runtime_symbol(const char *name) {
    static void *self;
    if (!self) self = dlopen("libmain.so", RTLD_NOW | RTLD_NOLOAD);
    void *p = self ? dlsym(self, name) : NULL;
    return p ? p : dlsym(RTLD_DEFAULT, name);
}
#endif

static int validate_game(const RtGame *g, const char **error) {
    if (!g || g->api_version != RT_API_VERSION) {
        *error = g ? "the game library was built for another version of the runtime" : "not a game library";
        return 0;
    }
    if (strcmp(g->game_code, rt_rom.code) != 0) {
        *error = "the game library was built from another version of the game than this ROM";
        return 0;
    }
    return 1;
}

#ifdef EGG_VITA
extern const RtGame egg_game;

int rt_game_load(const char *path, const char **error) {
    (void)path;
    if (!validate_game(&egg_game, error)) return 0;
    rt_game = &egg_game;
    return 1;
}
#else
int rt_game_load(const char *path, const char **error) {
#ifdef __ANDROID__
    static char why[512];
    ElfLib *lib = elf_load(path, runtime_symbol, why, sizeof why);
    if (!lib) {
        *error = why;
        return 0;
    }
    const RtGame *g = (const RtGame *)elf_symbol(lib, RT_GAME_SYMBOL);
#define UNLOAD(lib) (void)(lib) /* kept: a failed load ends the program */
#else
    SDL_SharedObject *lib = SDL_LoadObject(path);
    if (!lib) {
        *error = SDL_GetError();
        return 0;
    }
    const RtGame *g = (const RtGame *)(void *)SDL_LoadFunction(lib, RT_GAME_SYMBOL);
#define UNLOAD(lib) SDL_UnloadObject(lib)
#endif
    if (!validate_game(g, error)) {
        UNLOAD(lib);
        return 0;
    }
#undef UNLOAD
    rt_game = g; /* stays loaded */
    return 1;
}
#endif

void rt_call_wrapped(CPU *cpu, const char *module, uint32_t addr) {
    for (unsigned i = 0; i < rt_game->wrapped_count; i++) {
        const RtWrapped *w = &rt_game->wrapped[i];
        if (w->addr == addr && !strcmp(w->module, module)) {
            w->fn(cpu);
            return;
        }
    }
    rt_fatal(cpu, "no recompiled original for %s 0x%08x", module, addr);
}

static int code_matches(uint32_t addr, const RtFuncEntry *e) {
    uint32_t h = 0x811C9DC5u;
    if (e->sig_len > 0 && RT_IS_MAIN(addr) && RT_IS_MAIN(addr + e->sig_len - 1u)) {
        uint32_t off = addr & (RT_MAIN_RAM_SIZE - 1u);
        if (off + e->sig_len <= RT_MAIN_RAM_SIZE) {
            const uint8_t *p = &rt_main_ram[off];
            for (uint32_t i = 0; i < e->sig_len; i++) h = (h ^ p[i]) * 0x01000193u;
            return h == e->sig;
        }
    }
    for (uint32_t i = 0; i < e->sig_len; i++) h = (h ^ rt_r8(addr + i)) * 0x01000193u;
    return h == e->sig;
}

/* Index of the last entry with addr <= target, or -1. */
static int find_at_or_before(const RtModule *m, uint32_t addr) {
    unsigned lo = 0, hi = m->count;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (m->funcs[mid].addr <= addr) lo = mid + 1;
        else hi = mid;
    }
    return (int)lo - 1;
}

int rt_overlay_resident(int id) {
    if (!ov_mod_cached && rt_game) {
        for (unsigned i = 0; i < rt_game->module_count; i++) {
            const RtModule *m = &rt_game->modules[i];
            if (m->overlay_id >= 0 && m->overlay_id < OVERLAY_CACHE_MAX) {
                ov_mod_cache[m->overlay_id] = m;
            }
        }
        ov_mod_cached = 1;
    }
    if (id >= 0 && id < OVERLAY_CACHE_MAX) {
        const RtModule *m = ov_mod_cache[id];
        return m && m->count && code_matches(m->funcs[0].addr, &m->funcs[0]);
    }
    for (unsigned i = 0; i < rt_game->module_count; i++) {
        const RtModule *m = &rt_game->modules[i];
        if (m->overlay_id == id) return m->count && code_matches(m->funcs[0].addr, &m->funcs[0]);
    }
    return 0;
}

/* Resolves an even target address using the direct-mapped cache + quick_sig validation, falling back to module scan. */
static int resolve_target(uint32_t addr, const RtModule **out_mod, RtFunc *out_fn, int *out_whole,
                          const RtFuncEntry **out_inside) {
    uint32_t idx = ((addr >> 1) ^ (addr >> 14)) & DISPATCH_CACHE_MASK;
    DispatchSlot *slot = &dispatch_cache[idx];
    if (slot->addr == addr && slot->epoch == dispatch_epoch) {
        uint64_t qsig = 0;
        if (!slot->is_main || (code_quick_sig(addr, slot->sig_off, &qsig) && qsig == slot->quick_sig)) {
            vita_prof_record_dispatch(1);
            *out_mod = slot->mod;
            *out_fn = slot->fn;
            *out_whole = slot->is_whole;
            *out_inside = NULL;
            return 1;
        }
    }
    vita_prof_record_dispatch(0);

    const RtFuncEntry *inside = NULL;
    for (unsigned i = 0; i < rt_game->module_count; i++) {
        const RtModule *m = &rt_game->modules[i];
        if (addr < m->base || addr >= m->end) continue;
        int k = find_at_or_before(m, addr);
        if (k < 0) continue;
        const RtFuncEntry *e = &m->funcs[k];
        /* Overlays share address ranges: only the one whose code is in RAM matches. */
        if (m->overlay_id >= 0 && !code_matches(e->addr, e)) continue;
        if (e->addr == addr || m->any) {
            uint32_t sig_off = (e->addr == addr && e->sig_len >= 8u) ? (e->sig_len - 4u) : 0u;
            uint64_t qsig = 0;
            uint8_t is_main = (uint8_t)code_quick_sig(addr, sig_off, &qsig);
            slot->addr = addr;
            slot->epoch = dispatch_epoch;
            slot->sig_off = sig_off;
            slot->quick_sig = qsig;
            slot->is_main = is_main;
            slot->is_whole = (uint8_t)(m->any != NULL);
            slot->mod = m;
            slot->fn = (e->addr == addr && !m->any) ? e->fn : NULL;
            *out_mod = slot->mod;
            *out_fn = slot->fn;
            *out_whole = slot->is_whole;
            *out_inside = NULL;
            return 1;
        }
        if (!inside) inside = e;
    }
    if (inside) {
        *out_mod = NULL;
        *out_fn = NULL;
        *out_whole = 0;
        *out_inside = inside;
        return 1;
    }
    return 0;
}

int rt_dispatch(CPU *cpu, uint32_t addr) {
    addr &= ~1u;
    const RtModule *mod = NULL;
    RtFunc fn = NULL;
    int is_whole = 0;
    const RtFuncEntry *inside = NULL;
    if (!resolve_target(addr, &mod, &fn, &is_whole, &inside)) return 0;
    if (is_whole && mod && mod->any) {
        mod->any(cpu, addr);
        return 1;
    }
    if (fn) {
        fn(cpu);
        return 1;
    }
    if (inside) {
        /* Inside a function (a thread resumed from a save state returning to its callers): re-enter there. */
        cpu->resume_pc = addr;
        inside->fn(cpu);
        return 1;
    }
    return 0;
}

void rt_call_unwindable(CPU *cpu, uint32_t ret, void (*fn)(CPU *), void (*any)(CPU *, uint32_t), uint32_t target) {
    jmp_buf jb;
    R[14] = ret;
    rt_ret_push(cpu, ret);
    cpu->unwind[cpu->ret_depth - 1] = &jb;
    if (!setjmp(jb)) {
        if (fn) fn(cpu);
        else if (any) any(cpu, target);
        else rt_call_addr(cpu, target);
    }
    cpu->unwind[cpu->ret_depth - 1] = NULL;
    rt_ret_pop(cpu); /* after a longjmp here, rt_return_mismatch has cut ret_depth back to this call */
}

void rt_resume_failed(CPU *cpu, uint32_t target) {
    rt_fatal(cpu, "cannot re-enter code at 0x%08x (not a resume point of its function)", target);
}

/* Out of line, so that only these calls have a jmp_buf in their frame. */
static __attribute__((noinline)) void call_unwindable_here(CPU *cpu, const RtModule *mod, uint32_t target) {
    jmp_buf jb;
    cpu->unwind[cpu->ret_depth - 1] = &jb;
    if (!setjmp(jb)) mod->any(cpu, target & ~1u);
    cpu->unwind[cpu->ret_depth - 1] = NULL; /* after a longjmp here, rt_return_mismatch has cut ret_depth back to this call */
}

void rt_call_addr(CPU *cpu, uint32_t target) {
    uint32_t addr = target & ~1u;
    const RtModule *mod = NULL;
    RtFunc fn = NULL;
    int is_whole = 0;
    const RtFuncEntry *inside = NULL;
    if (!resolve_target(addr, &mod, &fn, &is_whole, &inside)) {
        rt_fatal(cpu, "call to unknown code address 0x%08x", target);
    }
    /* Hand-written code (whole modules) may return several frames up at once, as far as its caller: the Mobiclip
     * decoder's bit reader returns with `mov pc, r6`, a jump within the module that leaves its C frame, and the
     * decoder's last return then skips those frames. The call into that code needs an unwind point too. */
    if (is_whole && mod && mod->any) {
        if (cpu->ret_depth && !cpu->unwind[cpu->ret_depth - 1]) {
            call_unwindable_here(cpu, mod, target);
        } else {
            mod->any(cpu, addr);
        }
        return;
    }
    if (fn) {
        fn(cpu);
        return;
    }
    if (inside) {
        cpu->resume_pc = addr;
        inside->fn(cpu);
        return;
    }
    rt_fatal(cpu, "call to unknown code address 0x%08x", target);
}

void rt_jump(CPU *cpu, uint32_t target) {
    if (cpu->ret_depth && ((target ^ cpu->ret_stack[cpu->ret_depth - 1]) & ~1u) == 0) {
        return; /* e.g. `pop {r3}; bx r3`: a return to the caller */
    }
    if (!rt_dispatch(cpu, target)) rt_fatal(cpu, "jump to unknown code address 0x%08x", target);
}

void rt_return_mismatch(CPU *cpu, uint32_t target) {
    for (uint32_t i = cpu->ret_depth - 1; i-- > 0;) {
        if (((target ^ cpu->ret_stack[i]) & ~1u) == 0) {
            if (!cpu->unwind[i]) {
                rt_fatal(cpu, "return to 0x%08x unwinds %u C frames from a call site without an unwind point",
                         target, cpu->ret_depth - 1 - i);
            }
            cpu->ret_depth = i + 1;
            longjmp(*(jmp_buf *)cpu->unwind[i], 1);
        }
    }
    if (!rt_dispatch(cpu, target)) rt_fatal(cpu, "return to unknown code address 0x%08x", target);
}

void rt_ret_overflow(CPU *cpu) {
    rt_fatal(cpu, "call depth exceeds %d", RT_RET_STACK);
}

void rt_bad_alloc(CPU *cpu) {
    rt_fatal(cpu, "game ran out of heap memory: operator new(%u) failed (called from 0x%08x)", R[6],
             cpu->ret_depth > 1 ? cpu->ret_stack[cpu->ret_depth - 2] : 0);
}
