/* Vita performance, memory-pool, and milestone telemetry (vita_prof.c).
 * Pre-allocated fixed buffers; zero heap allocation or disk I/O inside the frame loop. */
#pragma once

#include <stdint.h>
#include <stddef.h>

enum {
    VITA_PLANE_TOP = 0,
    VITA_PLANE_BOTTOM = 1,
    VITA_PLANE_MAIN = 2,
    VITA_PLANE_PARTY = 3,
    VITA_PLANE_STILL = 4,
    VITA_PLANE_UI = 5,
    VITA_PLANE_BUI = 6,
    VITA_PLANE_MINIMAP = 7,
    VITA_PLANE_COUNT = 8
};

enum {
    VITA_POOL_ROM = 0,
    VITA_POOL_ARM9_STACK = 1,
    VITA_POOL_CORO_STACKS = 2,
    VITA_POOL_AUDIO = 3,
    VITA_POOL_TEXTURES = 4,
    VITA_POOL_STATE_TMP = 5,
    VITA_POOL_BACKUP = 6,
    VITA_POOL_COUNT = 7
};

/* Fixed-bucket latency histogram (0..32 ms in 500 us bins + overflow). */
#define VITA_HIST_BINS 65
#define VITA_HIST_STEP_US 500u

typedef struct VitaHist {
    uint32_t bins[VITA_HIST_BINS];
    uint32_t total;
    uint32_t within_1_5x;
    uint64_t sum_us;
    uint32_t max_us;
} VitaHist;

void vita_hist_reset(VitaHist *h);
void vita_hist_record(VitaHist *h, uint32_t us, uint32_t period_us);
uint32_t vita_hist_percentile(const VitaHist *h, int pct);

#ifdef EGG_VITA

#include <stdio.h>

extern int vita_prof_active;

void vita_prof_init(const char *data_dir);
void vita_prof_init_clocks(void);
void vita_prof_log_memory(const char *phase);
void vita_prof_mark_boot(const char *milestone);

void vita_prof_pool_set(int pool, uint64_t bytes);
void vita_prof_pool_add(int pool, int64_t delta);
void vita_prof_pool_fail(int pool, uint64_t requested_bytes);

void vita_prof_record_frame(int produced, uint64_t present_interval_us, uint64_t present_us,
                            uint64_t upload_us, uint32_t target_switches);
void vita_prof_record_upload(int plane, uint64_t bytes);
void vita_prof_record_ds_render(uint64_t us);
void vita_prof_record_lock_wait(uint64_t us);
void vita_prof_record_ppu_wait(int pipe, uint64_t us);
void vita_prof_record_audio(int silence_inserted, int queue_dropped);
void vita_prof_record_first_input(void);

void vita_prof_record_cpu(uint64_t us);
void vita_prof_record_ss_compose(uint64_t us);
void vita_prof_record_spu(uint64_t us);
void vita_prof_record_ds_parts(uint64_t start_us, uint64_t bg_us, uint64_t obj_us, uint64_t mix_us);
void vita_prof_record_dispatch(int hit);
void vita_prof_record_skip(void);
void vita_prof_tick(uint64_t now_us);

void vita_prof_set_app_log(FILE *f);
void vita_prof_log_async(const char *line, int sync_flush);

void vita_prof_set_scene(const char *scene_name);
void vita_prof_flush(void);

#else

enum { vita_prof_active = 0 };

static inline void vita_prof_init(const char *data_dir) { (void)data_dir; }
static inline void vita_prof_init_clocks(void) {}
static inline void vita_prof_log_memory(const char *phase) { (void)phase; }
static inline void vita_prof_mark_boot(const char *milestone) { (void)milestone; }
static inline void vita_prof_pool_set(int pool, uint64_t bytes) { (void)pool; (void)bytes; }
static inline void vita_prof_pool_add(int pool, int64_t delta) { (void)pool; (void)delta; }
static inline void vita_prof_pool_fail(int pool, uint64_t requested_bytes) { (void)pool; (void)requested_bytes; }
static inline void vita_prof_record_frame(int produced, uint64_t present_interval_us, uint64_t present_us,
                                          uint64_t upload_us, uint32_t target_switches) {
    (void)produced; (void)present_interval_us; (void)present_us; (void)upload_us; (void)target_switches;
}
static inline void vita_prof_record_upload(int plane, uint64_t bytes) { (void)plane; (void)bytes; }
static inline void vita_prof_record_ds_render(uint64_t us) { (void)us; }
static inline void vita_prof_record_lock_wait(uint64_t us) { (void)us; }
static inline void vita_prof_record_ppu_wait(int pipe, uint64_t us) { (void)pipe; (void)us; }
static inline void vita_prof_record_audio(int silence_inserted, int queue_dropped) {
    (void)silence_inserted; (void)queue_dropped;
}
static inline void vita_prof_record_first_input(void) {}
static inline void vita_prof_record_cpu(uint64_t us) { (void)us; }
static inline void vita_prof_record_ss_compose(uint64_t us) { (void)us; }
static inline void vita_prof_record_spu(uint64_t us) { (void)us; }
static inline void vita_prof_record_ds_parts(uint64_t start_us, uint64_t bg_us, uint64_t obj_us, uint64_t mix_us) {
    (void)start_us; (void)bg_us; (void)obj_us; (void)mix_us;
}
static inline void vita_prof_record_dispatch(int hit) { (void)hit; }
static inline void vita_prof_record_skip(void) {}
static inline void vita_prof_tick(uint64_t now_us) { (void)now_us; }
static inline void vita_prof_log_async(const char *line, int sync_flush) { (void)line; (void)sync_flush; }
static inline void vita_prof_set_scene(const char *scene_name) { (void)scene_name; }
static inline void vita_prof_flush(void) {}

#endif
