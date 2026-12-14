/* Host verification test for Vita port modules:
 *   - vita_fit & vita_unproject (screen_fit.c)
 *   - card_write_atomic & card_load_with_backup (card.c)
 *   - VitaHist percentile buckets (vita_prof.c) */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "../runtime/rt.h"
#include "../runtime/screen_fit.h"
#include "../runtime/vita_prof.h"

/* Minimal stubs required by runtime/card.c */
RtRom rt_rom;
uint8_t rt_io[RT_IO_SIZE];
CPU *rt_cur_cpu;
uint32_t rt_watch_word = ~0u;
uint32_t rt_dtcm_base = 0;
uint8_t rt_itcm[RT_ITCM_SIZE];
uint8_t rt_dtcm[RT_DTCM_SIZE];
uint8_t rt_main_ram[RT_MAIN_RAM_SIZE];

uint32_t rt_r32_slow(uint32_t a) { (void)a; return 0; }
uint32_t rt_r16_slow(uint32_t a) { (void)a; return 0; }
uint32_t rt_r8_slow(uint32_t a) { (void)a; return 0; }
void rt_w32_slow(uint32_t a, uint32_t v) { (void)a; (void)v; }
void rt_w16_slow(uint32_t a, uint32_t v) { (void)a; (void)v; }
void rt_w8_slow(uint32_t a, uint32_t v) { (void)a; (void)v; }
void rt_watch_hit(uint32_t a, uint32_t v, int size) { (void)a; (void)v; (void)size; }
void rt_state_bytes(RtStateIO *s, const char *tag, void *p, size_t n) { (void)s; (void)tag; (void)p; (void)n; }
int rt_state_loading(const RtStateIO *s) { (void)s; return 0; }
int rt_state_saving(const RtStateIO *s) { (void)s; return 0; }

void rt_log(const char *fmt, ...) { (void)fmt; }
_Noreturn void rt_fatal(CPU *cpu, const char *fmt, ...) { (void)cpu; (void)fmt; abort(); }
void dma_trigger(int start_mode) { (void)start_mode; }
void irq_raise(uint32_t bits) { (void)bits; }
void resume_id_of(const unsigned char *data, size_t size, char *out, size_t n) {
    (void)data; (void)size;
    snprintf(out, n, "test");
}
void resume_sav_written(void) {}

static int fails;
#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            fails++;                                                                                                   \
            printf("FAIL %s:%d: ", __func__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static int nearf(float a, float b) { return SDL_fabsf(a - b) < 0.01f; }

static void test_vita_fit(void) {
    SDL_FRect r16 = vita_fit(16.0f / 9.0f);
    CHECK(nearf(r16.x, 0.0f) && nearf(r16.y, 2.0f) && nearf(r16.w, 960.0f) && nearf(r16.h, 540.0f),
          "16:9 got %.2f,%.2f %.2fx%.2f", r16.x, r16.y, r16.w, r16.h);

    SDL_FRect r43 = vita_fit(4.0f / 3.0f);
    CHECK(nearf(r43.x, 120.0f) && nearf(r43.y, 2.0f) && nearf(r43.w, 720.0f) && nearf(r43.h, 540.0f),
          "4:3 got %.2f,%.2f %.2fx%.2f", r43.x, r43.y, r43.w, r43.h);

    SDL_FRect r_stack = vita_fit(256.0f / 384.0f);
    CHECK(nearf(r_stack.x, 300.0f) && nearf(r_stack.y, 2.0f) && nearf(r_stack.w, 360.0f) && nearf(r_stack.h, 540.0f),
          "stacked got %.2f,%.2f %.2fx%.2f", r_stack.x, r_stack.y, r_stack.w, r_stack.h);

    SDL_FRect r_side = vita_fit(512.0f / 192.0f);
    CHECK(nearf(r_side.x, 0.0f) && nearf(r_side.y, 92.0f) && nearf(r_side.w, 960.0f) && nearf(r_side.h, 360.0f),
          "side got %.2f,%.2f %.2fx%.2f", r_side.x, r_side.y, r_side.w, r_side.h);
}

static void test_vita_unproject(void) {
    SDL_FRect dst16 = vita_fit(16.0f / 9.0f);
    SDL_FRect src16 = {0.0f, 0.0f, 340.0f, 192.0f};
    float sx = -1.0f, sy = -1.0f;

    /* 2 px top/bottom black bands must reject */
    CHECK(!vita_unproject(dst16, src16, 480.0f, 1.5f, &sx, &sy), "top band should reject");
    CHECK(!vita_unproject(dst16, src16, 480.0f, 542.0f, &sx, &sy), "bottom band should reject");

    /* 4 corners and center */
    CHECK(vita_unproject(dst16, src16, 0.0f, 2.0f, &sx, &sy) && nearf(sx, 0.0f) && nearf(sy, 0.0f),
          "top-left got %.2f,%.2f", sx, sy);
    CHECK(vita_unproject(dst16, src16, 959.99f, 2.0f, &sx, &sy) && sx > 339.9f && nearf(sy, 0.0f),
          "top-right got %.2f,%.2f", sx, sy);
    CHECK(vita_unproject(dst16, src16, 0.0f, 541.99f, &sx, &sy) && nearf(sx, 0.0f) && sy > 191.9f,
          "bottom-left got %.2f,%.2f", sx, sy);
    CHECK(vita_unproject(dst16, src16, 959.99f, 541.99f, &sx, &sy) && sx > 339.9f && sy > 191.9f,
          "bottom-right got %.2f,%.2f", sx, sy);
    CHECK(vita_unproject(dst16, src16, 480.0f, 272.0f, &sx, &sy) && nearf(sx, 170.0f) && nearf(sy, 96.0f),
          "center got %.2f,%.2f", sx, sy);

    /* 4:3 side pillars must reject */
    SDL_FRect dst43 = vita_fit(4.0f / 3.0f);
    SDL_FRect src43 = {0.0f, 0.0f, 256.0f, 192.0f};
    CHECK(!vita_unproject(dst43, src43, 119.5f, 272.0f, &sx, &sy), "left pillar should reject");
    CHECK(!vita_unproject(dst43, src43, 840.0f, 272.0f, &sx, &sy), "right pillar should reject");
    CHECK(vita_unproject(dst43, src43, 480.0f, 272.0f, &sx, &sy) && nearf(sx, 128.0f) && nearf(sy, 96.0f),
          "4:3 center got %.2f,%.2f", sx, sy);
}

static void test_atomic_save_and_backup(void) {
    char *pref = SDL_GetPrefPath("EggOfTime", "vita_port_test");
    if (!pref) {
        CHECK(0, "SDL_GetPrefPath failed");
        return;
    }
    char sav[512], bak[512], tmp[512];
    snprintf(sav, sizeof sav, "%sCT.sav", pref);
    snprintf(bak, sizeof bak, "%sCT.sav.bak", pref);
    snprintf(tmp, sizeof tmp, "%sCT.sav.tmp", pref);
    SDL_RemovePath(sav);
    SDL_RemovePath(bak);
    SDL_RemovePath(tmp);

    uint8_t v1[64], v2[64], readback[64];
    memset(v1, 0x11, sizeof v1);
    memset(v2, 0x22, sizeof v2);

    CHECK(card_write_atomic(sav, v1, sizeof v1), "first atomic write failed");
    CHECK(card_write_atomic(sav, v2, sizeof v2), "second atomic write failed");

    size_t got = 0;
    int used_bak = 0;
    memset(readback, 0, sizeof readback);
    CHECK(card_load_with_backup(sav, readback, sizeof readback, &got, &used_bak) &&
              got == sizeof v2 && used_bak == 0 && memcmp(readback, v2, sizeof v2) == 0,
          "primary readback mismatch (got=%zu bak=%d)", got, used_bak);

    /* Simulate missing primary .sav -> must recover v1 from .bak */
    SDL_RemovePath(sav);
    memset(readback, 0, sizeof readback);
    CHECK(card_load_with_backup(sav, readback, sizeof readback, &got, &used_bak) &&
              got == sizeof v1 && used_bak == 1 && memcmp(readback, v1, sizeof v1) == 0,
          "backup recovery mismatch (got=%zu bak=%d)", got, used_bak);

    SDL_RemovePath(sav);
    SDL_RemovePath(bak);
    SDL_RemovePath(tmp);
    SDL_free(pref);
}

static void test_vita_hist(void) {
    VitaHist h;
    vita_hist_reset(&h);
    for (int i = 0; i < 95; i++) vita_hist_record(&h, 16500, 16667);
    for (int i = 0; i < 4; i++) vita_hist_record(&h, 20000, 16667);
    vita_hist_record(&h, 30000, 16667);

    uint32_t p50 = vita_hist_percentile(&h, 50);
    uint32_t p95 = vita_hist_percentile(&h, 95);
    uint32_t p99 = vita_hist_percentile(&h, 99);
    CHECK(p50 == 17000, "p50 expected 17000, got %u", p50);
    CHECK(p95 == 17000, "p95 expected 17000, got %u", p95);
    CHECK(p99 == 20500, "p99 expected 20500, got %u", p99);
    CHECK(h.within_1_5x == 99, "within_1_5x expected 99, got %u", h.within_1_5x);
}

int main(void) {
    test_vita_fit();
    test_vita_unproject();
    test_atomic_save_and_backup();
    test_vita_hist();
    if (!fails) printf("vita_port_test PASS\n");
    return fails ? 1 : 0;
}
