/* PlayStation Vita single-threaded strip runner and monotonic clock (strips.h). */
#include <SDL3/SDL.h>
#include <psp2/kernel/processmgr.h>

#include "strips.h"

void strips_init(void) {}
void strips_shutdown(void) {}

void strips_run(int pool, StripFn fn, void *ctx, int x0, int x1) {
    (void)pool;
    if (x1 > x0) fn(ctx, 0, 0, x0, x1);
}

int strips_side(void (*fn)(void *ctx), void *ctx) {
    (void)fn;
    (void)ctx;
    return 0;
}

void strips_side_wait(void) {}
int strips_sleeping(void) { return 0; }
int strips_threads(void) { return 1; }
int strips_worker(void) { return 0; }

Uint64 strips_ticks_ns(void) {
    static Uint64 last;
    Uint64 t = sceKernelGetProcessTimeWide() * 1000ULL;
    if (t > last) last = t;
    return last;
}
