/* Vita performance, memory-pool, and milestone telemetry. */
#include "vita_prof.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

void vita_hist_reset(VitaHist *h) {
    memset(h, 0, sizeof *h);
}

void vita_hist_record(VitaHist *h, uint32_t us, uint32_t period_us) {
    uint32_t idx = us / VITA_HIST_STEP_US;
    if (idx >= VITA_HIST_BINS) idx = VITA_HIST_BINS - 1;
    h->bins[idx]++;
    h->total++;
    h->sum_us += us;
    if (us > h->max_us) h->max_us = us;
    if (period_us > 0 && (uint64_t)us * 2 <= (uint64_t)period_us * 3) {
        h->within_1_5x++;
    }
}

uint32_t vita_hist_percentile(const VitaHist *h, int pct) {
    if (!h->total || pct <= 0) return 0;
    if (pct >= 100) return h->max_us;
    uint64_t target = ((uint64_t)h->total * (uint64_t)pct + 99u) / 100u;
    uint64_t acc = 0;
    for (uint32_t i = 0; i < VITA_HIST_BINS; i++) {
        acc += h->bins[i];
        if (acc >= target) {
            if (i == VITA_HIST_BINS - 1) return h->max_us;
            return (i + 1) * VITA_HIST_STEP_US;
        }
    }
    return h->max_us;
}

#ifdef EGG_VITA

#include <malloc.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

#include "rt.h"

#define VITA_REFRESH_US 16667u
#define VITA_CORE2_MASK 0x40000
#define VITA_LOG_RING_SIZE 32768u
#define VITA_LOG_RING_MASK (VITA_LOG_RING_SIZE - 1u)
#define VITA_TICK_INTERVAL_US 5000000ULL

static const char *const pool_names[VITA_POOL_COUNT] = {
    "rom", "arm9_stack", "coro_stacks", "audio", "textures", "state_tmp", "backup"
};

static const char *const plane_names[VITA_PLANE_COUNT] = {
    "top", "bottom", "main", "party", "still", "ui", "bui", "minimap"
};

typedef struct LogRing {
    char buf[VITA_LOG_RING_SIZE];
    atomic_uint head;
    atomic_uint tail;
    atomic_flag lock;
} LogRing;

static LogRing app_ring = {.lock = ATOMIC_FLAG_INIT};
static LogRing perf_ring = {.lock = ATOMIC_FLAG_INIT};

int vita_prof_active;

static struct {
    int enabled;
    char log_path[1024];
    uint64_t start_us;
    uint64_t last_tick_us;
    int input_marked;
    char scene[64];

    FILE *app_fp;
    FILE *perf_fp;
    SceUID writer_thid;
    SceUID writer_sem;
    atomic_int writer_running;
    atomic_int writer_stop;
    atomic_uint flush_req;
    atomic_uint flush_done;

    atomic_uint_fast64_t pool_cur[VITA_POOL_COUNT];
    atomic_uint_fast64_t pool_peak[VITA_POOL_COUNT];
    atomic_uint_fast64_t pool_fail_max[VITA_POOL_COUNT];

    /* Main-thread window & scene accumulators */
    VitaHist hist;
    VitaHist cpu_hist;
    VitaHist ds_hist;
    uint32_t win_frames;
    uint32_t win_produced;
    uint32_t scene_frames;
    uint32_t scene_produced;
    uint32_t target_switches;
    uint64_t present_us_sum;
    uint64_t upload_us_sum;
    uint64_t plane_uploads[VITA_PLANE_COUNT];
    uint64_t plane_bytes[VITA_PLANE_COUNT];

    /* 5s tick window atomics */
    atomic_uint_fast64_t win_arm9_cpu_us;
    atomic_uint_fast32_t win_arm9_cpu_cnt;
    atomic_uint_fast64_t win_ds_render_us;
    atomic_uint_fast32_t win_ds_render_frames;
    atomic_uint_fast64_t win_ds_start_us;
    atomic_uint_fast64_t win_ds_bg_us;
    atomic_uint_fast64_t win_ds_obj_us;
    atomic_uint_fast64_t win_ds_mix_us;
    atomic_uint_fast64_t win_ss_compose_us;
    atomic_uint_fast32_t win_ss_compose_cnt;
    atomic_uint_fast64_t win_spu_mix_us;
    atomic_uint_fast32_t win_spu_cnt;
    atomic_uint_fast64_t win_upload_us;
    atomic_uint_fast64_t win_present_us;
    atomic_uint_fast64_t win_upload_bytes;
    atomic_uint_fast32_t win_frames_emulated;
    atomic_uint_fast32_t win_frames_skipped;
    atomic_uint_fast32_t win_frames_presented;
    atomic_uint_fast32_t win_target_switches;
    atomic_uint_fast64_t win_dispatch_hits;
    atomic_uint_fast64_t win_dispatch_misses;

    /* Cross-thread atomics */
    atomic_uint_fast64_t ds_render_us;
    atomic_uint_fast32_t ds_render_frames;
    atomic_uint_fast64_t lock_wait_us;
    atomic_uint ppu_wait_max[2]; /* slot, pipeline idle */
    atomic_uint_fast32_t audio_silence;
    atomic_uint_fast32_t audio_drops;
    atomic_uint_fast32_t dropped_samples;
} prof;

static void ring_lock(LogRing *r) {
    while (atomic_flag_test_and_set_explicit(&r->lock, memory_order_acquire)) {
    }
}

static void ring_unlock(LogRing *r) {
    atomic_flag_clear_explicit(&r->lock, memory_order_release);
}

static void ring_push(LogRing *r, const char *data, size_t len) {
    if (!data || len == 0) return;
    ring_lock(r);
    uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t used = head - tail;
    uint32_t avail = (VITA_LOG_RING_SIZE - 1u) - used;
    if (len > avail) {
        atomic_fetch_add_explicit(&prof.dropped_samples, 1, memory_order_relaxed);
        ring_unlock(r);
        return;
    }
    uint32_t pos = head & VITA_LOG_RING_MASK;
    uint32_t first = VITA_LOG_RING_SIZE - pos;
    if (first > len) first = (uint32_t)len;
    memcpy(r->buf + pos, data, first);
    if (len > first) memcpy(r->buf, data + first, len - first);
    atomic_store_explicit(&r->head, head + (uint32_t)len, memory_order_release);
    ring_unlock(r);
}

static size_t ring_drain(LogRing *r, FILE *fp) {
    uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t avail = head - tail;
    if (!avail) return 0;
    if (fp) {
        uint32_t pos = tail & VITA_LOG_RING_MASK;
        uint32_t first = VITA_LOG_RING_SIZE - pos;
        if (first > avail) first = avail;
        fwrite(r->buf + pos, 1, first, fp);
        if (avail > first) fwrite(r->buf, 1, avail - first, fp);
    }
    atomic_store_explicit(&r->tail, tail + avail, memory_order_release);
    return avail;
}

static int writer_thread_main(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    for (;;) {
        SceUInt timeout = 500000u; /* 500 ms */
        if (prof.writer_sem >= 0) {
            sceKernelWaitSema(prof.writer_sem, 1, &timeout);
        } else {
            sceKernelDelayThread(timeout);
        }
        uint32_t req = atomic_load_explicit(&prof.flush_req, memory_order_acquire);
        size_t app_w = ring_drain(&app_ring, prof.app_fp);
        size_t perf_w = ring_drain(&perf_ring, prof.perf_fp);
        if (app_w > 0 && prof.app_fp) fflush(prof.app_fp);
        if (perf_w > 0 && prof.perf_fp) fflush(prof.perf_fp);
        if (req != atomic_load_explicit(&prof.flush_done, memory_order_relaxed)) {
            if (prof.app_fp) fflush(prof.app_fp);
            if (prof.perf_fp) fflush(prof.perf_fp);
            atomic_store_explicit(&prof.flush_done, req, memory_order_release);
        }
        if (atomic_load_explicit(&prof.writer_stop, memory_order_acquire)) break;
    }
    atomic_store_explicit(&prof.writer_running, 0, memory_order_release);
    return 0;
}

static void update_peak(int pool, uint64_t cur) {
    uint64_t prev = atomic_load_explicit(&prof.pool_peak[pool], memory_order_relaxed);
    while (cur > prev &&
           !atomic_compare_exchange_weak_explicit(&prof.pool_peak[pool], &prev, cur,
                                                  memory_order_relaxed, memory_order_relaxed)) {
    }
}

void vita_prof_set_app_log(FILE *f) {
    prof.app_fp = f;
}

void vita_prof_log_async(const char *line, int sync_flush) {
    if (!line || !line[0]) return;
    size_t len = strlen(line);
    ring_push(&app_ring, line, len);
    if (atomic_load_explicit(&prof.writer_running, memory_order_acquire)) {
        if (sync_flush && prof.writer_sem >= 0) sceKernelSignalSema(prof.writer_sem, 1);
    } else if (prof.app_fp) {
        ring_drain(&app_ring, prof.app_fp);
        if (sync_flush) fflush(prof.app_fp);
    }
}

void vita_prof_init(const char *data_dir) {
    FILE *saved_app = prof.app_fp;
    memset(&prof, 0, sizeof prof);
    prof.app_fp = saved_app;
    prof.writer_thid = -1;
    prof.writer_sem = -1;
    prof.start_us = sceKernelGetProcessTimeWide();
    prof.last_tick_us = prof.start_us;
    const char *env = SDL_getenv("EGG_VITA_PROFILE");
    prof.enabled = (env && SDL_atoi(env) != 0);
    vita_prof_active = prof.enabled;
    snprintf(prof.scene, sizeof prof.scene, "%s", "boot");
    if (data_dir && data_dir[0]) {
        snprintf(prof.log_path, sizeof prof.log_path, "%seggoftime_perf.log", data_dir);
        if (prof.enabled) {
            prof.perf_fp = fopen(prof.log_path, "w");
            if (prof.perf_fp) {
                fprintf(prof.perf_fp, "# Egg of Time Vita performance log\n");
                fflush(prof.perf_fp);
            }
        }
    }
    if (!prof.enabled) return;
    SceUID sem = sceKernelCreateSema("vita_log_sem", 0, 0, 1, NULL);
    if (sem >= 0) prof.writer_sem = sem;
    SceUID th = sceKernelCreateThread("vita_log_writer", writer_thread_main, 0x10000108, 0x4000, 0, VITA_CORE2_MASK, NULL);
    if (th < 0) th = sceKernelCreateThread("vita_log_writer", writer_thread_main, 0x10000108, 0x4000, 0, 0, NULL);
    if (th >= 0) {
        prof.writer_thid = th;
        atomic_store_explicit(&prof.writer_running, 1, memory_order_release);
        int rc = sceKernelStartThread(th, 0, NULL);
        if (rc < 0) {
            atomic_store_explicit(&prof.writer_running, 0, memory_order_release);
            sceKernelDeleteThread(th);
            prof.writer_thid = -1;
        }
    }
}

void vita_prof_init_clocks(void) {
    int req_arm = 444, req_bus = 222, req_gpu = 222, req_xbar = 166;
    scePowerSetArmClockFrequency(req_arm);
    scePowerSetBusClockFrequency(req_bus);
    scePowerSetGpuClockFrequency(req_gpu);
    scePowerSetGpuXbarClockFrequency(req_xbar);
    int arm = scePowerGetArmClockFrequency();
    int bus = scePowerGetBusClockFrequency();
    int gpu = scePowerGetGpuClockFrequency();
    int xbar = scePowerGetGpuXbarClockFrequency();
    rt_log("vita clocks: req %d/%d/%d/%d MHz, obs %d/%d/%d/%d MHz",
           req_arm, req_bus, req_gpu, req_xbar, arm, bus, gpu, xbar);
}

void vita_prof_log_memory(const char *phase) {
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    int rc = sceKernelGetFreeMemorySize(&info);
    if (rc < 0) {
        rt_log("vita mem [%s]: sceKernelGetFreeMemorySize failed (0x%08x)", phase, (unsigned)rc);
        return;
    }
    rt_log("vita mem [%s]: free user=%.2f MiB (%d B), cdram=%.2f MiB (%d B), phycont=%.2f MiB (%d B)",
           phase,
           (double)info.size_user / (1024.0 * 1024.0), info.size_user,
           (double)info.size_cdram / (1024.0 * 1024.0), info.size_cdram,
           (double)info.size_phycont / (1024.0 * 1024.0), info.size_phycont);
}

void vita_prof_mark_boot(const char *milestone) {
    uint64_t elapsed_ms = (sceKernelGetProcessTimeWide() - prof.start_us) / 1000u;
    rt_log("vita boot [%s]: +%llu ms", milestone, (unsigned long long)elapsed_ms);
}

void vita_prof_pool_set(int pool, uint64_t bytes) {
    if (pool < 0 || pool >= VITA_POOL_COUNT) return;
    atomic_store_explicit(&prof.pool_cur[pool], bytes, memory_order_relaxed);
    update_peak(pool, bytes);
}

void vita_prof_pool_add(int pool, int64_t delta) {
    if (pool < 0 || pool >= VITA_POOL_COUNT) return;
    uint64_t cur;
    if (delta >= 0) {
        cur = atomic_fetch_add_explicit(&prof.pool_cur[pool], (uint64_t)delta, memory_order_relaxed) + (uint64_t)delta;
        update_peak(pool, cur);
    } else {
        uint64_t sub = (uint64_t)(-delta);
        uint64_t prev = atomic_load_explicit(&prof.pool_cur[pool], memory_order_relaxed);
        while (prev >= sub &&
               !atomic_compare_exchange_weak_explicit(&prof.pool_cur[pool], &prev, prev - sub,
                                                      memory_order_relaxed, memory_order_relaxed)) {
        }
    }
}

void vita_prof_pool_fail(int pool, uint64_t requested_bytes) {
    if (pool < 0 || pool >= VITA_POOL_COUNT) return;
    uint64_t prev = atomic_load_explicit(&prof.pool_fail_max[pool], memory_order_relaxed);
    while (requested_bytes > prev &&
           !atomic_compare_exchange_weak_explicit(&prof.pool_fail_max[pool], &prev, requested_bytes,
                                                  memory_order_relaxed, memory_order_relaxed)) {
    }
}

static void dump_summary(const char *reason) {
    if (!prof.enabled || !prof.perf_fp) return;
    char line[512];
    uint32_t p50 = vita_hist_percentile(&prof.hist, 50);
    uint32_t p95 = vita_hist_percentile(&prof.hist, 95);
    uint32_t p99 = vita_hist_percentile(&prof.hist, 99);
    double pct_ok = prof.hist.total ? (100.0 * (double)prof.hist.within_1_5x / (double)prof.hist.total) : 0.0;
    uint64_t ds_us = atomic_exchange_explicit(&prof.ds_render_us, 0, memory_order_relaxed);
    uint32_t ds_n = atomic_exchange_explicit(&prof.ds_render_frames, 0, memory_order_relaxed);
    uint64_t lock_us = atomic_exchange_explicit(&prof.lock_wait_us, 0, memory_order_relaxed);
    uint32_t sil = atomic_load_explicit(&prof.audio_silence, memory_order_relaxed);
    uint32_t drp = atomic_load_explicit(&prof.audio_drops, memory_order_relaxed);
    uint32_t tel_drop = atomic_load_explicit(&prof.dropped_samples, memory_order_relaxed);

    int n = snprintf(line, sizeof line,
                     "[scene=%s reason=%s] frames=%u produced=%u p50=%uus p95=%uus p99=%uus max=%uus <=1.5T=%.2f%% "
                     "avg_present=%lluus avg_upload=%lluus targets=%u ds_avg=%lluus lock_total=%lluus "
                     "audio_silence=%u audio_drops=%u dropped_tel=%u\n",
                     prof.scene, reason,
                     prof.scene_frames, prof.scene_produced,
                     p50, p95, p99, prof.hist.max_us, pct_ok,
                     prof.scene_frames ? (unsigned long long)(prof.present_us_sum / prof.scene_frames) : 0ull,
                     prof.scene_frames ? (unsigned long long)(prof.upload_us_sum / prof.scene_frames) : 0ull,
                     prof.target_switches,
                     ds_n ? (unsigned long long)(ds_us / ds_n) : 0ull,
                     (unsigned long long)lock_us,
                     sil, drp, tel_drop);
    if (n > 0) ring_push(&perf_ring, line, (size_t)(n < (int)sizeof line ? n : (int)sizeof line - 1));

    int pos = snprintf(line, sizeof line, "  uploads:");
    for (int i = 0; i < VITA_PLANE_COUNT && pos > 0 && pos < (int)sizeof line - 32; i++) {
        if (prof.plane_uploads[i]) {
            pos += snprintf(line + pos, sizeof line - (size_t)pos, " %s=%llu(%lluKB)", plane_names[i],
                            (unsigned long long)prof.plane_uploads[i],
                            (unsigned long long)(prof.plane_bytes[i] / 1024u));
        }
    }
    if (pos > 0 && pos < (int)sizeof line - 2) {
        line[pos++] = '\n';
        ring_push(&perf_ring, line, (size_t)pos);
    }

    pos = snprintf(line, sizeof line, "  pools:");
    for (int i = 0; i < VITA_POOL_COUNT && pos > 0 && pos < (int)sizeof line - 48; i++) {
        uint64_t cur = atomic_load_explicit(&prof.pool_cur[i], memory_order_relaxed);
        uint64_t peak = atomic_load_explicit(&prof.pool_peak[i], memory_order_relaxed);
        uint64_t fail_max = atomic_load_explicit(&prof.pool_fail_max[i], memory_order_relaxed);
        if (cur || peak || fail_max) {
            pos += snprintf(line + pos, sizeof line - (size_t)pos, " %s=%llu/%lluKB(fail=%llu)", pool_names[i],
                            (unsigned long long)(cur / 1024u), (unsigned long long)(peak / 1024u),
                            (unsigned long long)fail_max);
        }
    }
    if (pos > 0 && pos < (int)sizeof line - 2) {
        line[pos++] = '\n';
        ring_push(&perf_ring, line, (size_t)pos);
    }
}

void vita_prof_record_frame(int produced, uint64_t present_interval_us, uint64_t present_us,
                            uint64_t upload_us, uint32_t target_switches) {
    if (!prof.enabled) return;
    if (present_interval_us > 0) {
        vita_hist_record(&prof.hist, (uint32_t)(present_interval_us > UINT32_MAX ? UINT32_MAX : present_interval_us),
                         VITA_REFRESH_US);
    }
    prof.win_frames++;
    prof.scene_frames++;
    if (produced) {
        prof.win_produced++;
        prof.scene_produced++;
    }
    prof.present_us_sum += present_us;
    prof.upload_us_sum += upload_us;
    prof.target_switches += target_switches;

    atomic_fetch_add_explicit(&prof.win_frames_presented, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_present_us, present_us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_upload_us, upload_us, memory_order_relaxed);
    if (target_switches) atomic_fetch_add_explicit(&prof.win_target_switches, target_switches, memory_order_relaxed);

    if (prof.win_frames >= 60) {
        prof.win_frames = 0;
        prof.win_produced = 0;
    }
}

void vita_prof_record_upload(int plane, uint64_t bytes) {
    if (!prof.enabled || plane < 0 || plane >= VITA_PLANE_COUNT) return;
    prof.plane_uploads[plane]++;
    prof.plane_bytes[plane] += bytes;
    atomic_fetch_add_explicit(&prof.win_upload_bytes, bytes, memory_order_relaxed);
}

void vita_prof_record_ds_render(uint64_t us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.ds_render_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.ds_render_frames, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ds_render_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ds_render_frames, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_frames_emulated, 1, memory_order_relaxed);
}

void vita_prof_record_ppu_wait(int pipe, uint64_t us) {
    atomic_uint *peak = &prof.ppu_wait_max[pipe != 0];
    unsigned prev = atomic_load_explicit(peak, memory_order_relaxed);
    while (us > prev && !atomic_compare_exchange_weak_explicit(
               peak, &prev, (unsigned)us, memory_order_relaxed, memory_order_relaxed)) {}
}

void vita_prof_record_lock_wait(uint64_t us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.lock_wait_us, us, memory_order_relaxed);
}

void vita_prof_record_audio(int silence_inserted, int queue_dropped) {
    if (!prof.enabled) return;
    if (silence_inserted) atomic_fetch_add_explicit(&prof.audio_silence, 1, memory_order_relaxed);
    if (queue_dropped) atomic_fetch_add_explicit(&prof.audio_drops, 1, memory_order_relaxed);
}

void vita_prof_record_first_input(void) {
    if (!prof.input_marked) {
        prof.input_marked = 1;
        vita_prof_mark_boot("first_input");
    }
}

void vita_prof_record_cpu(uint64_t us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.win_arm9_cpu_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_arm9_cpu_cnt, 1, memory_order_relaxed);
}

void vita_prof_record_ss_compose(uint64_t us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.win_ss_compose_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ss_compose_cnt, 1, memory_order_relaxed);
}

void vita_prof_record_spu(uint64_t us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.win_spu_mix_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_spu_cnt, 1, memory_order_relaxed);
}

void vita_prof_record_ds_parts(uint64_t start_us, uint64_t bg_us, uint64_t obj_us, uint64_t mix_us) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.win_ds_start_us, start_us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ds_bg_us, bg_us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ds_obj_us, obj_us, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_ds_mix_us, mix_us, memory_order_relaxed);
}

void vita_prof_record_dispatch(int hit) {
    if (!prof.enabled) return;
    if (hit) atomic_fetch_add_explicit(&prof.win_dispatch_hits, 1, memory_order_relaxed);
    else atomic_fetch_add_explicit(&prof.win_dispatch_misses, 1, memory_order_relaxed);
}

void vita_prof_record_skip(void) {
    if (!prof.enabled) return;
    atomic_fetch_add_explicit(&prof.win_frames_skipped, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&prof.win_frames_emulated, 1, memory_order_relaxed);
}

void vita_prof_tick(uint64_t now_us) {
    if (!prof.enabled || !prof.perf_fp) return;
    if (now_us < prof.last_tick_us || now_us - prof.last_tick_us < VITA_TICK_INTERVAL_US) return;
    uint64_t dt_us = now_us - prof.last_tick_us;
    prof.last_tick_us = now_us;
    if (dt_us == 0) return;

    uint32_t emul_f = atomic_exchange_explicit(&prof.win_frames_emulated, 0, memory_order_relaxed);
    uint32_t skip_f = atomic_exchange_explicit(&prof.win_frames_skipped, 0, memory_order_relaxed);
    uint32_t pres_f = atomic_exchange_explicit(&prof.win_frames_presented, 0, memory_order_relaxed);

    uint64_t cpu_us = atomic_exchange_explicit(&prof.win_arm9_cpu_us, 0, memory_order_relaxed);
    uint32_t cpu_n = atomic_exchange_explicit(&prof.win_arm9_cpu_cnt, 0, memory_order_relaxed);
    uint64_t ds_us = atomic_exchange_explicit(&prof.win_ds_render_us, 0, memory_order_relaxed);
    uint32_t ds_n = atomic_exchange_explicit(&prof.win_ds_render_frames, 0, memory_order_relaxed);
    uint64_t ds_start = atomic_exchange_explicit(&prof.win_ds_start_us, 0, memory_order_relaxed);
    uint64_t ds_bg = atomic_exchange_explicit(&prof.win_ds_bg_us, 0, memory_order_relaxed);
    uint64_t ds_obj = atomic_exchange_explicit(&prof.win_ds_obj_us, 0, memory_order_relaxed);
    uint64_t ds_mix = atomic_exchange_explicit(&prof.win_ds_mix_us, 0, memory_order_relaxed);
    uint64_t ss_us = atomic_exchange_explicit(&prof.win_ss_compose_us, 0, memory_order_relaxed);
    uint32_t ss_n = atomic_exchange_explicit(&prof.win_ss_compose_cnt, 0, memory_order_relaxed);
    uint64_t spu_us = atomic_exchange_explicit(&prof.win_spu_mix_us, 0, memory_order_relaxed);
    uint32_t spu_n = atomic_exchange_explicit(&prof.win_spu_cnt, 0, memory_order_relaxed);
    uint64_t up_us = atomic_exchange_explicit(&prof.win_upload_us, 0, memory_order_relaxed);
    uint64_t pres_us = atomic_exchange_explicit(&prof.win_present_us, 0, memory_order_relaxed);
    uint64_t up_bytes = atomic_exchange_explicit(&prof.win_upload_bytes, 0, memory_order_relaxed);
    uint32_t tsw = atomic_exchange_explicit(&prof.win_target_switches, 0, memory_order_relaxed);
    uint64_t lock_us = atomic_exchange_explicit(&prof.lock_wait_us, 0, memory_order_relaxed);
    uint64_t dhits = atomic_exchange_explicit(&prof.win_dispatch_hits, 0, memory_order_relaxed);
    uint64_t dmiss = atomic_exchange_explicit(&prof.win_dispatch_misses, 0, memory_order_relaxed);
    uint32_t sil = atomic_exchange_explicit(&prof.audio_silence, 0, memory_order_relaxed);
    uint32_t drp = atomic_exchange_explicit(&prof.audio_drops, 0, memory_order_relaxed);

    double dt_s = (double)dt_us / 1000000.0;
    double emul_fps = (double)emul_f / dt_s;
    double pres_fps = (double)pres_f / dt_s;
    double skip_fps = (double)skip_f / dt_s;
    double speed_x = emul_fps / 60.0;
    double d_pct = (dhits + dmiss) ? (100.0 * (double)dhits / (double)(dhits + dmiss)) : 100.0;
    double up_kb_s = ((double)up_bytes / 1024.0) / dt_s;

    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    int mrc = sceKernelGetFreeMemorySize(&info);
    double u_mb = mrc >= 0 ? (double)info.size_user / (1024.0 * 1024.0) : -1.0;
    double c_mb = mrc >= 0 ? (double)info.size_cdram / (1024.0 * 1024.0) : -1.0;
    double p_mb = mrc >= 0 ? (double)info.size_phycont / (1024.0 * 1024.0) : -1.0;
    struct mallinfo mi = mallinfo();
    double heap_mb = (double)(uint32_t)mi.uordblks / (1024.0 * 1024.0);

    uint32_t pres_p95 = vita_hist_percentile(&prof.hist, 95);
    uint64_t denom_emul = emul_f ? emul_f : 1u;
    uint64_t denom_pres = pres_f ? pres_f : 1u;
    uint64_t denom_ds = ds_n ? ds_n : 1u;
    (void)cpu_n;
    (void)ss_n;
    (void)spu_n;

    char line[512];
    int n = snprintf(line, sizeof line,
                     "tick scene=%s emul_fps=%.2f present_fps=%.2f skip_fps=%.2f speed_x=%.3f "
                     "arm9_us=%llu ds_us=%llu(s=%llu,bg=%llu,obj=%llu,mix=%llu) ss_us=%llu spu_us=%llu "
                     "up_us=%llu pres_us=%llu pres_p95=%u lock_us=%llu slot_max_us=%u pipe_max_us=%u disp_hit=%.2f%% up_kbs=%.1f "
                     "tsw=%u sil=%u drp=%u free_user=%.1fM cdram=%.1fM phy=%.1fM heap=%.1fM\n",
                     prof.scene, emul_fps, pres_fps, skip_fps, speed_x,
                     (unsigned long long)(cpu_us / denom_emul),
                     (unsigned long long)(ds_us / denom_ds),
                     (unsigned long long)(ds_start / denom_ds),
                     (unsigned long long)(ds_bg / denom_ds),
                     (unsigned long long)(ds_obj / denom_ds),
                     (unsigned long long)(ds_mix / denom_ds),
                     (unsigned long long)(ss_us / denom_ds),
                     (unsigned long long)(spu_us / denom_emul),
                     (unsigned long long)(up_us / denom_pres),
                     (unsigned long long)(pres_us / denom_pres),
                     pres_p95,
                     (unsigned long long)(lock_us / denom_pres),
                     atomic_exchange_explicit(&prof.ppu_wait_max[0], 0, memory_order_relaxed),
                     atomic_exchange_explicit(&prof.ppu_wait_max[1], 0, memory_order_relaxed),
                     d_pct, up_kb_s, tsw, sil, drp, u_mb, c_mb, p_mb, heap_mb);
    if (n > 0) {
        ring_push(&perf_ring, line, (size_t)(n < (int)sizeof line ? n : (int)sizeof line - 1));
    }
}

static void reset_scene_counters(void) {
    vita_hist_reset(&prof.hist);
    prof.win_frames = 0;
    prof.win_produced = 0;
    prof.scene_frames = 0;
    prof.scene_produced = 0;
    prof.target_switches = 0;
    prof.present_us_sum = 0;
    prof.upload_us_sum = 0;
    memset(prof.plane_uploads, 0, sizeof prof.plane_uploads);
    memset(prof.plane_bytes, 0, sizeof prof.plane_bytes);
}

void vita_prof_set_scene(const char *scene_name) {
    if (!scene_name || strcmp(prof.scene, scene_name) == 0) return;
    if (prof.scene_frames > 0) {
        dump_summary("scene_exit");
    }
    snprintf(prof.scene, sizeof prof.scene, "%s", scene_name);
    reset_scene_counters();
    vita_prof_log_memory(prof.scene);
}

void vita_prof_flush(void) {
    if (prof.scene_frames > 0) {
        dump_summary("flush");
        reset_scene_counters();
    }
    vita_prof_log_memory("exit");
    if (atomic_load_explicit(&prof.writer_running, memory_order_acquire)) {
        uint32_t req = atomic_fetch_add_explicit(&prof.flush_req, 1, memory_order_acq_rel) + 1u;
        if (prof.writer_sem >= 0) sceKernelSignalSema(prof.writer_sem, 1);
        for (int i = 0; i < 100; i++) {
            if (atomic_load_explicit(&prof.flush_done, memory_order_acquire) == req) break;
            sceKernelDelayThread(5000);
        }
    } else {
        ring_drain(&app_ring, prof.app_fp);
        ring_drain(&perf_ring, prof.perf_fp);
        if (prof.app_fp) fflush(prof.app_fp);
        if (prof.perf_fp) fflush(prof.perf_fp);
    }
}

#endif
