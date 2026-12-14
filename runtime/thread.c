/* NitroSDK threads as host coroutines.
 *
 * The SDK switches threads by saving/restoring the whole register file (OS_SaveContext/OS_LoadContext,
 * and the IRQ-exit switch in ITCM). Recompiled code keeps its state in C stack frames, so each game
 * thread runs on its own coroutine with its own CPU struct, and those three routines are replaced
 * (tools/recomp/overrides.txt) by coroutine switches. A thread is found by the OSContext address it was
 * suspended under; a context nobody is suspended under is a new thread, started from the registers the
 * SDK wrote into it (OS_CreateThread).
 *
 * Save states describe each thread by its registers and the address it continues at (thread_resume_point);
 * a loaded thread starts a fresh coroutine that re-enters the generated code there. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define MINICORO_IMPL
#define MCO_NO_DEBUG
#ifdef EGG_VITA
#define MCO_NO_MULTITHREAD
#endif
#include "steam_text.h"
#include "third_party/minicoro.h"

#include "dispatch.h"
#include "rt.h"
#include "vita_prof.h"

/* Game addresses. */
#define CP_SAVE_CONTEXT 0x02010d18u     /* divider/sqrt state, called by the original routines */
#define CP_RESTORE_CONTEXT 0x02010d58u
#define IRQ_THREAD_QUEUE 0x027e0060u    /* threads waiting for an IRQ (OS_WaitIrq) */
#define THREAD_INFO GAME_ADDR(0x02067b00u, 0x02067b20u)         /* OSThreadInfo: +0 reschedule flag, +4 current, +8 list, +0xC switch callback */
#define THREAD_STATE 0x64u              /* OSThread fields */
#define THREAD_LINK_PRIO 0x68u

#ifdef EGG_VITA
#define DEFAULT_VITA_CORO_STACK_KB 384u
#define VITA_CORO_ARENA_BYTES (6u * 1024u * 1024u)
#define VITA_CORO_CANARY_BYTES 64u
#define VITA_CORO_CANARY_WORDS (VITA_CORO_CANARY_BYTES / sizeof(uint32_t))
#define VITA_CORO_CANARY_MAGIC 0xDEADC0DEu
static size_t vita_coro_stack_size(void) {
    static size_t cached;
    if (!cached) {
        const char *v = getenv("EGG_VITA_CORO_STACK_KB");
        unsigned kb = v && *v ? (unsigned)atoi(v) : DEFAULT_VITA_CORO_STACK_KB;
        if (kb < 64u) kb = 64u;
        if (kb > 2048u) kb = 2048u;
        cached = (size_t)kb * 1024u;
        rt_log("vita coro stack budget: %lu KiB per coroutine", (unsigned long)(cached / 1024u));
    }
    return cached;
}
#define THREAD_STACK_SIZE (vita_coro_stack_size())

typedef struct VitaCoroArena {
    uint8_t *base;
    size_t slot_size;
    int slot_count;
    uint32_t used_mask;
} VitaCoroArena;
static VitaCoroArena vita_arena;

static void vita_coro_fill_canaries(uint8_t *slot_base, size_t slot_size) {
    uint32_t *head = (uint32_t *)(void *)slot_base;
    uint32_t *tail = (uint32_t *)(void *)(slot_base + slot_size - VITA_CORO_CANARY_BYTES);
    for (size_t i = 0; i < VITA_CORO_CANARY_WORDS; i++) {
        head[i] = VITA_CORO_CANARY_MAGIC;
        tail[i] = VITA_CORO_CANARY_MAGIC;
    }
}

static void vita_coro_check_slot_canaries(int slot, const char *where) {
    if (slot < 0 || slot >= vita_arena.slot_count || !vita_arena.base) return;
    const uint8_t *slot_base = vita_arena.base + (size_t)slot * vita_arena.slot_size;
    const uint32_t *head = (const uint32_t *)(const void *)slot_base;
    const uint32_t *tail = (const uint32_t *)(const void *)(slot_base + vita_arena.slot_size - VITA_CORO_CANARY_BYTES);
    for (size_t i = 0; i < VITA_CORO_CANARY_WORDS; i++) {
        if (head[i] != VITA_CORO_CANARY_MAGIC || tail[i] != VITA_CORO_CANARY_MAGIC) {
            rt_fatal(rt_cur_cpu, "coroutine stack canary corrupted (slot=%d where=%s idx=%lu head=0x%08x tail=0x%08x)",
                     slot, where, (unsigned long)i, head[i], tail[i]);
        }
    }
}

static void *vita_coro_alloc(size_t size, void *ud) {
    VitaCoroArena *a = (VitaCoroArena *)ud;
    if (!a || !a->base || size + 2u * VITA_CORO_CANARY_BYTES > a->slot_size) return NULL;
    for (int i = 0; i < a->slot_count && i < 32; i++) {
        uint32_t bit = 1u << i;
        if (!(a->used_mask & bit)) {
            a->used_mask |= bit;
            uint8_t *slot_base = a->base + (size_t)i * a->slot_size;
            vita_coro_fill_canaries(slot_base, a->slot_size);
            return slot_base + VITA_CORO_CANARY_BYTES;
        }
    }
    return NULL;
}

static void vita_coro_dealloc(void *ptr, size_t size, void *ud) {
    VitaCoroArena *a = (VitaCoroArena *)ud;
    (void)size;
    if (!a || !a->base || !ptr) return;
    ptrdiff_t off = (uint8_t *)ptr - VITA_CORO_CANARY_BYTES - a->base;
    if (off >= 0 && (size_t)off < (size_t)a->slot_count * a->slot_size) {
        int slot = (int)((size_t)off / a->slot_size);
        vita_coro_check_slot_canaries(slot, "dealloc");
        a->used_mask &= ~(1u << slot);
    }
}
#else
#define THREAD_STACK_SIZE (8u << 20)
#endif
#define MAX_THREADS 64
#define HOST_RETURN 0xFFFF0000u         /* return address for runtime -> game calls */
#define RESUME_BASE 0xFFFF0004u         /* bottom of a thread resumed from a save state */

typedef struct RtThread {
    mco_coro *co;
    CPU cpu;
    uint32_t ctx;   /* OSContext this thread is suspended under; 0 while running */
    int dead;       /* switched away without saving its context (exited) */
    int boot;       /* runs boot_fn instead of a context's entry point */
    uint32_t start_pc, start_lr;
    /* While switched away: in OS_LoadContext (continues at susp_lr) or in the IRQ-exit switch. */
    uint32_t susp_lr;
    int susp_irq;
    uint32_t resume_pc; /* loaded from a save state: re-enter here (0 = start normally) */
    int started;        /* its coroutine has run */
} RtThread;

CPU *rt_cur_cpu;
static RtThread *threads[MAX_THREADS];
static RtThread *cur, *next;
static void (*boot_fn)(CPU *cpu);
static int restart; /* RESTART_STATE: rebuild every thread from the loaded state; RESTART_BOOT: power on again */
enum { RESTART_STATE = 1, RESTART_BOOT };

uint32_t rt_call_game(CPU *cpu, uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2) {
    uint32_t lr = R[14];
    R[0] = a0;
    R[1] = a1;
    R[2] = a2;
    RT_CALL_ADDR(addr, HOST_RETURN);
    R[14] = lr;
    return R[0];
}

static void thread_body(RtThread *t) {
    CPU *cpu = &t->cpu;
    rt_ret_push(cpu, HOST_RETURN);
    RT_CALL_ADDR(t->start_pc, t->start_lr);
    /* The entry function returned to its lr (OS_ExitThread). */
    RT_CALL_ADDR(t->start_lr, HOST_RETURN);
    rt_fatal(cpu, "game thread returned from its exit routine 0x%08x", t->start_lr);
}

/* A thread loaded from a save state. Returns past the re-entered function reach its emulated callers through
 * rt_dispatch, which re-enters each one at its return address. */
static void resumed_body(RtThread *t) {
    CPU *cpu = &t->cpu;
    rt_ret_push(cpu, RESUME_BASE);
    if (!rt_dispatch(cpu, t->resume_pc)) rt_fatal(cpu, "save state: no code at 0x%08x", t->resume_pc);
    rt_fatal(cpu, "game thread resumed at 0x%08x returned to the runtime", t->resume_pc);
}

static void coro_entry(mco_coro *co) {
    RtThread *t = mco_get_user_data(co);
    t->started = 1;
    if (t->resume_pc) resumed_body(t);
    else if (t->boot) boot_fn(&t->cpu);
    else thread_body(t);
}

static int live_coros, peak_coros;
static size_t total_coro_bytes;

static int stack_diag_enabled(void) {
#ifdef EGG_VITA
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("EGG_VITA_STACK_DIAG");
        on = v && atoi(v) != 0;
    }
    return on;
#else
    return 0;
#endif
}

static size_t measure_coro_hwm(const mco_coro *co) {
    if (!co || !co->stack_base || co->stack_size <= 64u) return 0;
    const uint8_t *base = (const uint8_t *)co->stack_base;
    size_t n = co->stack_size - 64u;
    size_t unused = 0;
    while (unused < n && base[unused] == 0xA5u) unused++;
    return co->stack_size - unused;
}

static RtThread *thread_new(void) {
    int slot = 0;
    while (slot < MAX_THREADS && threads[slot]) slot++;
    if (slot == MAX_THREADS) rt_fatal(rt_cur_cpu, "too many game threads");
    RtThread *t = calloc(1, sizeof *t);
    size_t stack_sz = THREAD_STACK_SIZE;
    mco_desc desc = mco_desc_init(coro_entry, stack_sz);
    desc.user_data = t;
#ifdef EGG_VITA
    desc.alloc_cb = vita_coro_alloc;
    desc.dealloc_cb = vita_coro_dealloc;
    desc.allocator_data = &vita_arena;
#endif
    if (!t || mco_create(&t->co, &desc) != MCO_SUCCESS) {
        vita_prof_pool_fail(VITA_POOL_CORO_STACKS, (uint64_t)stack_sz);
        free(t);
        rt_fatal(rt_cur_cpu, "cannot create coroutine (%lu KiB, live=%d)", (unsigned long)(stack_sz / 1024u), live_coros);
    }
    if (stack_diag_enabled() && t->co->stack_base && t->co->stack_size > 64u) {
        memset(t->co->stack_base, 0xA5, t->co->stack_size - 64u);
    }
    threads[slot] = t;
    live_coros++;
    if (live_coros > peak_coros) peak_coros = live_coros;
    total_coro_bytes += t->co->stack_size;
    vita_prof_pool_set(VITA_POOL_CORO_STACKS, (uint64_t)total_coro_bytes);
#ifdef EGG_VITA
    rt_log("vita coro new: live=%d peak=%d stack=%lu KiB total=%lu KiB",
           live_coros, peak_coros, (unsigned long)(t->co->stack_size / 1024u), (unsigned long)(total_coro_bytes / 1024u));
#endif
    return t;
}

static void thread_free(RtThread *t) {
    for (int i = 0; i < MAX_THREADS; i++) {
        if (threads[i] == t) threads[i] = NULL;
    }
    if (t->co) {
        if (stack_diag_enabled()) {
            size_t used = measure_coro_hwm(t->co);
            rt_log("vita coro free: hwm=%lu / %lu B (live=%d)",
                   (unsigned long)used, (unsigned long)t->co->stack_size, live_coros - 1);
        }
        if (total_coro_bytes >= t->co->stack_size) total_coro_bytes -= t->co->stack_size;
        else total_coro_bytes = 0;
        live_coros--;
        vita_prof_pool_set(VITA_POOL_CORO_STACKS, (uint64_t)total_coro_bytes);
        mco_destroy(t->co);
    }
    free(t);
}

/* Thread suspended under ctx, or a new one started from the registers stored in ctx. */
static RtThread *thread_for_ctx(CPU *from, uint32_t ctx) {
    for (int i = 0; i < MAX_THREADS; i++) {
        RtThread *t = threads[i];
        if (t && t != cur && !t->dead && t->ctx == ctx) return t;
    }
    RtThread *t = thread_new();
    CPU *c = &t->cpu;
    *c = *from; /* inherit banked registers (IRQ/SVC stacks) */
    c->ret_depth = 0;
    /* What OS_LoadContext does: SVC sp from the context, then the thread's mode, user-bank registers,
     * and a return to pc - 4. */
    uint32_t cpsr = rt_r32(ctx);
    rt_switch_mode(c, 0x13);
    c->cpsr_ctl = (c->cpsr_ctl & ~0x1Fu) | 0x13u;
    c->r[13] = rt_r32(ctx + 0x44);
    rt_switch_mode(c, cpsr & 0x1F);
    c->cpsr_ctl = cpsr & 0xFF;
    c->n = cpsr >> 31; c->z = (cpsr >> 30) & 1; c->c = (cpsr >> 29) & 1; c->v = (cpsr >> 28) & 1; c->q = (cpsr >> 27) & 1;
    for (int i = 0; i < 15; i++) c->r[i] = rt_r32(ctx + 4 + 4 * i);
    t->start_pc = (rt_r32(ctx + 0x40) - 4) | ((cpsr >> 5) & 1);
    t->start_lr = c->r[14];
    return t;
}

static void check_coro_canaries_for(const RtThread *t, const char *where) {
#ifdef EGG_VITA
    if (!t || !t->co || !vita_arena.base) return;
    ptrdiff_t off = (const uint8_t *)t->co - VITA_CORO_CANARY_BYTES - vita_arena.base;
    if (off >= 0 && (size_t)off < (size_t)vita_arena.slot_count * vita_arena.slot_size) {
        vita_coro_check_slot_canaries((int)((size_t)off / vita_arena.slot_size), where);
    }
#else
    (void)t; (void)where;
#endif
}

static void switch_to(RtThread *t) {
    check_coro_canaries_for(cur, "switch_out");
    next = t;
    mco_yield(cur->co);
    check_coro_canaries_for(cur, "switch_in");
}

/* ---- save states ---- */

typedef struct ThreadState {
    uint32_t used, running, ctx, pc;
    uint8_t cpu[offsetof(CPU, ret_stack)]; /* registers; the host call chain is not saved */
} ThreadState;
static ThreadState tstate[MAX_THREADS];

/* A thread's registers and the address it continues at, without its host call chain. */
static int thread_resume_point(const RtThread *t, CPU *cpu, uint32_t *pc) {
    memcpy(cpu, &t->cpu, offsetof(CPU, ret_stack));
    if (t->resume_pc && !t->started) {
        *pc = t->resume_pc; /* loaded from a state and not run since */
    } else if (t == cur) {
        if (cpu->irq_depth) return 0;
        *pc = cpu->poll_pc; /* the poll that is saving */
    } else if (!t->susp_irq) {
        if (cpu->irq_depth) return 0;
        *pc = t->susp_lr; /* return from OS_LoadContext */
    } else {
        /* Switched away at the end of an interrupt: finish the BIOS IRQ return here. */
        if (cpu->irq_depth != 1) return 0;
        const RtIrqFrame *f = &cpu->irq_frame[0];
        R[13] = f->irq_sp;
        for (int i = 0; i < 4; i++) R[i] = f->r[i];
        R[12] = f->r12;
        rt_exception_return(cpu, 0);
        cpu->irq_depth = 0;
        *pc = f->pc;
    }
    cpu->resume_pc = cpu->poll_pc = 0;
    return *pc != 0;
}

int rt_threads_can_save(void) {
    static CPU tmp;
    uint32_t pc;
    for (int i = 0; i < MAX_THREADS; i++) {
        if (threads[i] && !threads[i]->dead && !thread_resume_point(threads[i], &tmp, &pc)) return 0;
    }
    return 1;
}

void threads_state(RtStateIO *s) {
    if (rt_state_saving(s)) {
        static CPU tmp;
        memset(tstate, 0, sizeof tstate);
        for (int i = 0; i < MAX_THREADS; i++) {
            RtThread *t = threads[i];
            if (!t || t->dead) continue;
            ThreadState *ts = &tstate[i];
            ts->used = 1;
            ts->running = t == cur;
            ts->ctx = t->ctx;
            thread_resume_point(t, &tmp, &ts->pc);
            memcpy(ts->cpu, &tmp, sizeof ts->cpu);
        }
    }
    RT_STATE(s, tstate);
}

_Noreturn void rt_threads_restart(int power_on) {
    restart = power_on ? RESTART_BOOT : RESTART_STATE;
    next = NULL;
    mco_yield(cur->co);
    rt_fatal(NULL, "dropped game thread was resumed");
}

static void threads_drop(void) {
    for (int i = 0; i < MAX_THREADS; i++) {
        if (threads[i]) thread_free(threads[i]);
    }
    cur = NULL;
}

/* A reboot: memory as at power-on and a new boot thread (rt_boot sets the hardware up again). */
static RtThread *threads_power_on(void) {
    threads_drop();
    st_power_on(); /* the game's text files in the language now chosen, read again as it boots */
    memory_power_on();
    cpu_power_on();
    RtThread *t = thread_new();
    t->boot = 1;
    return t;
}

/* Replaces every thread with the ones in the loaded state; returns the one that was running. */
static RtThread *threads_from_state(void) {
    threads_drop();
    rt_state_apply_requested();
    RtThread *run = NULL;
    for (int i = 0; i < MAX_THREADS; i++) {
        if (!tstate[i].used) continue;
        RtThread *t = thread_new();
        memset(&t->cpu, 0, sizeof t->cpu);
        memcpy(&t->cpu, tstate[i].cpu, sizeof tstate[i].cpu);
        t->ctx = tstate[i].ctx;
        t->resume_pc = tstate[i].pc;
        if (tstate[i].running) run = t;
    }
    if (!run) rt_fatal(NULL, "save state has no running thread");
    return run;
}

void rt_threads_run(void (*boot)(CPU *cpu)) {
#ifdef EGG_VITA
    /* Keep all coroutine stacks inside arm9's OS thread stack [base, top] so Vita SceThreadmgr bounds check (0x10006) passes. */
    _Alignas(16) uint8_t arena_buf[VITA_CORO_ARENA_BYTES];
    size_t slot_sz = (vita_coro_stack_size() + 16384u + 2u * VITA_CORO_CANARY_BYTES + 15u) & ~15u;
    vita_arena.base = arena_buf;
    vita_arena.slot_size = slot_sz;
    vita_arena.slot_count = (int)(sizeof(arena_buf) / slot_sz);
    if (vita_arena.slot_count > 32) vita_arena.slot_count = 32;
    vita_arena.used_mask = 0;
    rt_log("vita coro arena: %lu KiB in %d slots (%lu KiB/slot)",
           (unsigned long)(sizeof(arena_buf) / 1024u), vita_arena.slot_count, (unsigned long)(slot_sz / 1024u));
#endif
    boot_fn = boot;
    next = thread_new(); /* the boot thread, which becomes the SDK's main thread */
    next->boot = 1;
    while (next) {
        RtThread *prev = cur;
        cur = next;
        next = NULL;
        rt_cur_cpu = &cur->cpu;
        if (prev && prev->dead) thread_free(prev);
        check_coro_canaries_for(cur, "pre_resume");
        mco_resume(cur->co);
        check_coro_canaries_for(cur, "post_resume");
        if (restart) {
            next = restart == RESTART_BOOT ? threads_power_on() : threads_from_state();
            restart = 0;
            continue;
        }
        if (mco_status(cur->co) == MCO_DEAD) break;
        if (!next) rt_fatal(&cur->cpu, "game thread suspended with nothing to run");
    }
}

void rt_threads_log(void) {
    for (int i = 0; i < MAX_THREADS; i++) {
        RtThread *t = threads[i];
        if (!t) continue;
        CPU *c = &t->cpu;
        char buf[200];
        int n = 0;
        for (uint32_t k = c->ret_depth; k > 0 && c->ret_depth - k < 10 && n < (int)sizeof buf - 12; k--) {
            n += snprintf(buf + n, sizeof buf - (size_t)n, " %08x", c->ret_stack[k - 1]);
        }
        rt_log("thread %d%s ctx %08x cpsr %08x:%s", i, t == cur ? " (running)" : "", t->ctx, rt_get_cpsr(c),
               n ? buf : " -");
    }
}

/* ---- overridden SDK routines ---- */

void rt_os_save_context(CPU *cpu) {
    uint32_t ctx = R[0];
    rt_call_game(cpu, CP_SAVE_CONTEXT, ctx + 0x48, 0, 0);
    /* Keep the SDK-visible context plausible (stack checks read sp from it). */
    rt_w32(ctx, rt_get_cpsr(cpu));
    rt_w32(ctx + 4, 1);
    for (int i = 1; i < 15; i++) rt_w32(ctx + 4 + 4 * i, R[i]);
    cur->ctx = ctx;
    R[0] = 0;
}

void rt_os_load_context(CPU *cpu) {
    uint32_t ctx = R[0];
    rt_call_game(cpu, CP_RESTORE_CONTEXT, ctx + 0x48, 0, 0);
    RtThread *self = cur, *t = thread_for_ctx(cpu, ctx);
    if (!self->ctx) self->dead = 1;
    self->susp_lr = R[14];
    self->susp_irq = 0;
    switch_to(t);
    self->ctx = 0;
    /* Resumed: the caller (OS_RescheduleThread) returns as if OS_SaveContext had returned 1. */
}

void rt_os_irq_thread_switch(CPU *cpu) {
    /* Wake the threads waiting for an interrupt. */
    uint32_t q = rt_r32(IRQ_THREAD_QUEUE);
    if (q) {
        while (q) {
            rt_w32(q + THREAD_STATE, 1);
            rt_w32(q + 0x78, 0);
            rt_w32(q + 0x7C, 0);
            uint32_t nx = rt_r32(q + 0x80);
            rt_w32(q + 0x80, 0);
            q = nx;
        }
        rt_w32(IRQ_THREAD_QUEUE, 0);
        rt_w32(IRQ_THREAD_QUEUE + 4, 0);
        rt_w16(THREAD_INFO, 1);
    }
    if (rt_r16(THREAD_INFO)) {
        rt_w16(THREAD_INFO, 0);
        uint32_t t = rt_r32(THREAD_INFO + 8);
        while (t && rt_r16(t + THREAD_STATE) != 1) t = rt_r32(t + THREAD_LINK_PRIO);
        uint32_t old = rt_r32(THREAD_INFO + 4);
        if (t && t != old) {
            uint32_t cb = rt_r32(THREAD_INFO + 0xC);
            if (cb) rt_call_game(cpu, cb, old, t, 0);
            rt_w32(THREAD_INFO + 4, t);
            rt_call_game(cpu, CP_SAVE_CONTEXT, old + 0x48, 0, 0);
            rt_call_game(cpu, CP_RESTORE_CONTEXT, t + 0x48, 0, 0);
            RtThread *self = cur, *target = thread_for_ctx(cpu, t); /* OSContext is at offset 0 of OSThread */
            self->ctx = old;
            self->susp_irq = 1;
            switch_to(target);
            self->ctx = 0;
        }
    }
    R[13] += 4; /* pop {pc}: the lr OS_IrqHandler pushed; returning ends the IRQ */
}
