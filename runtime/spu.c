/* Sound hardware: 16 channels (PCM8/PCM16/IMA-ADPCM, PSG square, noise) mixed in software.
 *
 * Mixing runs on the game thread, in step with the SND driver frames, and reads sample data straight from
 * emulated memory. Output is float stereo at SPU_RATE, queued to an SDL3 audio stream; PCM channels use
 * linear interpolation (the hardware uses none). EGG_MUTE=1 skips the audio device, EGG_WAV=<file> records
 * the output. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#ifdef EGG_VITA
#include <stdatomic.h>
#include <psp2/audioout.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#endif

#include "sound.h"
#include "vita_prof.h"

#define LATENCY_MIN 0.04 /* seconds queued when output (re)starts, and the most allowed before dropping */
#define LATENCY_MAX 0.15

SpuChannel spu_ch[SPU_CHANNELS];
float spu_master = 1.0f;
SpuMod spu_mod[SPU_CHANNELS];

#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
enum {
    VITA_AUDIO_FRAMES = 512u,         /* 10.67 ms per hardware DMA submission at 48 kHz */
    SPU_PCM_RING_FRAMES = 8192u,      /* 170.7 ms stereo ring buffer (32 KiB, power of two) */
    SPU_PCM_RING_MASK = SPU_PCM_RING_FRAMES - 1u,
    SPU_PCM_PREFILL_FRAMES = 2048u,   /* 42.7 ms initial/recovery cushion (~PC LATENCY_MIN) */
    SPU_PCM_MAX_FRAMES = 6144u        /* 128 ms cap so latency never drifts */
};
static int spu_audio_port = -1;
static atomic_int spu_paused;
static int16_t spu_dma_buf[2][VITA_AUDIO_FRAMES * 2u] __attribute__((aligned(64)));
static int spu_dma_idx;
static int16_t *spu_pcm_ring;
static uint32_t spu_pcm_rpos, spu_pcm_wpos, spu_pcm_avail;
static int spu_pcm_need_prefill = 1;
static SceKernelLwMutexWork spu_pcm_mtx;
static SceUID spu_pcm_evf = -1;
static SceUID spu_out_thread = -1;
static int spu_out_running;
static uint32_t spu_retrigger_mask;
static uint32_t spu_epoch;
static void spu_worker_start(void);
#else
static SDL_AudioStream *stream;
#endif
static FILE *wav;
static uint32_t wav_bytes;
static double frac_frames;

static const int16_t adpcm_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
    4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767,
};
static const int8_t adpcm_index_step[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static void wav_header(void) {
    uint8_t h[44] = "RIFF....WAVEfmt ";
    uint32_t v[] = {16, 1 | 2u << 16, SPU_RATE, SPU_RATE * 4, 4 | 16u << 16};
    memcpy(h + 16, v, sizeof v);
    memcpy(h + 36, "data", 4);
    uint32_t riff = 36 + wav_bytes;
    memcpy(h + 4, &riff, 4);
    memcpy(h + 40, &wav_bytes, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav);
    fseek(wav, 0, SEEK_END);
}

#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
static void spu_worker_start(void);
#endif

void spu_open_output(void) {
    const char *path = getenv("EGG_WAV");
    if (path && (wav = fopen(path, "wb")) != NULL) wav_header();
    if (getenv("EGG_MUTE")) return;
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
    int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, (int)VITA_AUDIO_FRAMES, SPU_RATE,
                                   SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) {
        rt_log("audio: sceAudioOutOpenPort failed: 0x%08x", (unsigned)port);
        return;
    }
    int vols[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
    int vrc = sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vols);
    if (vrc < 0) rt_log("audio: sceAudioOutSetVolume failed: 0x%08x", (unsigned)vrc);
    spu_audio_port = port;
    spu_dma_idx = 0;
    spu_pcm_rpos = spu_pcm_wpos = spu_pcm_avail = 0;
    spu_pcm_need_prefill = 1;
    atomic_store_explicit(&spu_paused, 0, memory_order_relaxed);
    memset(spu_dma_buf, 0, sizeof spu_dma_buf);
    spu_worker_start();
    vita_prof_mark_boot("audio_open");
#else
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        rt_log("audio: %s", SDL_GetError());
        return;
    }
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, SPU_RATE};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!stream) {
        rt_log("audio: %s", SDL_GetError());
        return;
    }
    SDL_ResumeAudioStreamDevice(stream);
    vita_prof_mark_boot("audio_open");
#endif
}

void spu_set_paused(int paused) {
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
    atomic_store_explicit(&spu_paused, paused ? 1 : 0, memory_order_relaxed);
#else
    if (!stream) return;
    if (paused) SDL_PauseAudioStreamDevice(stream);
    else SDL_ResumeAudioStreamDevice(stream);
#endif
}

void spu_reset(void) {
    memset(spu_ch, 0, sizeof spu_ch);
    memset(spu_mod, 0, sizeof spu_mod);
    spu_master = 1.0f;
    frac_frames = 0;
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
    spu_epoch++;
    spu_retrigger_mask = 0;
#endif
}

static uint32_t adpcm_loop_nibble(const SpuChannel *c) { return c->loop_start > 4 ? (c->loop_start - 4) * 2 : 0; }

void spu_start(int ch) {
    SpuChannel *c = &spu_ch[ch];
    c->active = 1;
    c->pos = 0;
    c->lfsr = 0x7FFF;
    if (c->format == SPU_ADPCM && !spu_mod[ch].id) {
        c->adpcm_val = c->adpcm_prev = (int16_t)rt_r16(c->addr);
        c->adpcm_index = rt_r8(c->addr + 2) % 89;
        c->adpcm_n = 0;
        c->loop_val = c->adpcm_val;
        c->loop_index = c->adpcm_index;
    }
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
    spu_retrigger_mask |= (1u << ch);
#endif
}

/* Samples in one pass of the data, and where the loop restarts. */
static void sample_span(const SpuChannel *c, uint32_t *end, uint32_t *loop) {
    uint32_t bytes = c->loop_start + c->loop_len;
    switch (c->format) {
    case SPU_PCM8: *end = bytes; *loop = c->loop_start; break;
    case SPU_PCM16: *end = bytes / 2; *loop = c->loop_start / 2; break;
    default: *end = bytes > 4 ? (bytes - 4) * 2 : 0; *loop = adpcm_loop_nibble(c); break;
    }
}

#if !defined(EGG_VITA) || defined(SPU_CAPTURE)
static int pcm_sample(const SpuChannel *c, uint32_t i) {
    return c->format == SPU_PCM8 ? (int8_t)rt_r8(c->addr + i) * 256 : (int16_t)rt_r16(c->addr + i * 2);
}
#endif

/* Direct pointer to sample data in Main RAM when the entire span is contiguous inside RT_IS_MAIN. */
static inline const uint8_t *spu_main_ptr(uint32_t addr, uint32_t bytes) {
#ifdef SPU_CAPTURE
    (void)addr;
    (void)bytes;
    return NULL;
#else
    if (!bytes || !RT_IS_MAIN(addr) || !RT_IS_MAIN(addr + bytes - 1u)) return NULL;
    uint32_t off = addr & (RT_MAIN_RAM_SIZE - 1u);
    if (off + bytes > RT_MAIN_RAM_SIZE) return NULL;
    return &rt_main_ram[off];
#endif
}

/* Decodes nibbles until adpcm_val is sample i (adpcm_prev is sample i - 1). */
static void adpcm_seek(SpuChannel *c, uint32_t i, uint32_t end, const uint8_t *direct) {
    uint32_t loop = adpcm_loop_nibble(c);
    while (c->adpcm_n <= i && c->adpcm_n < end) {
        if (c->adpcm_n == loop) {
            c->loop_val = c->adpcm_val;
            c->loop_index = c->adpcm_index;
        }
        uint8_t b = direct ? direct[4u + (c->adpcm_n >> 1)] : (uint8_t)rt_r8(c->addr + 4u + (c->adpcm_n >> 1));
        int nib = c->adpcm_n & 1 ? b >> 4 : b & 0xF;
        int step = adpcm_step[c->adpcm_index];
        int diff = step >> 3;
        if (nib & 1) diff += step >> 2;
        if (nib & 2) diff += step >> 1;
        if (nib & 4) diff += step;
        c->adpcm_prev = c->adpcm_val;
        c->adpcm_val = nib & 8 ? SDL_max(c->adpcm_val - diff, -0x7FFF) : SDL_min(c->adpcm_val + diff, 0x7FFF);
        c->adpcm_index = SDL_clamp(c->adpcm_index + adpcm_index_step[nib & 7], 0, 88);
        c->adpcm_n++;
    }
}

#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
static void mix_pcm_s16(SpuChannel *c, int32_t *out, uint32_t frames, int32_t gl_q15, int32_t gr_q15, double step) {
    uint32_t end, loop;
    sample_span(c, &end, &loop);
    if (end == 0) {
        c->active = 0;
        return;
    }
    if (gl_q15 == 0 && gr_q15 == 0) {
        c->pos += step * (double)frames;
        if (c->pos >= (double)end) {
            if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                c->active = 0;
                return;
            }
            c->pos = (double)loop + SDL_fmod(c->pos - (double)end, (double)(end - loop));
            if (c->format == SPU_ADPCM) {
                c->adpcm_n = loop;
                c->adpcm_val = c->adpcm_prev = c->loop_val;
                c->adpcm_index = c->loop_index;
            }
        }
        return;
    }
    uint32_t bytes = c->loop_start + c->loop_len;
    const uint8_t *direct = spu_main_ptr(c->addr, bytes);
    const int8_t *p8 = (const int8_t *)direct;

    /* 32-bit Q12 fixed-point fast-path for ARMv7 (covers up to 1,048,575 samples = 100% of DS sounds). */
    if (end < 0x100000u && step >= 0.0 && step < 4096.0) {
        uint32_t pos12 = (uint32_t)(c->pos * 4096.0);
        uint32_t step12 = (uint32_t)(step * 4096.0 + 0.5);
        uint32_t end12 = end << 12;
        uint32_t loop12 = loop << 12;
        uint32_t span12 = (end - loop) << 12;
        if (c->format == SPU_ADPCM) {
            if (direct) {
                const uint8_t *ad_data = direct + 4u;
                uint32_t ad_n = c->adpcm_n;
                int32_t ad_val = c->adpcm_val;
                int32_t ad_prev = c->adpcm_prev;
                int32_t ad_idx = c->adpcm_index;
                int32_t lp_val = c->loop_val;
                int32_t lp_idx = c->loop_index;
                uint32_t last_i = ~0u;
                int32_t cur_s0 = ad_val, cur_ds = 0;
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    if (i != last_i) {
                        uint32_t target = i + 1u < end ? i + 1u : i;
                        while (ad_n <= target && ad_n < end) {
                            if (ad_n == loop) {
                                lp_val = ad_val;
                                lp_idx = ad_idx;
                            }
                            uint8_t b = ad_data[ad_n >> 1];
                            int nib = (ad_n & 1u) ? (b >> 4) : (b & 0xFu);
                            int step_v = adpcm_step[ad_idx];
                            int diff = step_v >> 3;
                            if (nib & 1) diff += step_v >> 2;
                            if (nib & 2) diff += step_v >> 1;
                            if (nib & 4) diff += step_v;
                            ad_prev = ad_val;
                            ad_val = (nib & 8) ? (ad_val - diff < -0x7FFF ? -0x7FFF : ad_val - diff)
                                               : (ad_val + diff > 0x7FFF ? 0x7FFF : ad_val + diff);
                            ad_idx += adpcm_index_step[nib & 7];
                            if (ad_idx < 0) ad_idx = 0;
                            else if (ad_idx > 88) ad_idx = 88;
                            ad_n++;
                        }
                        int32_t s1 = ad_val;
                        cur_s0 = i + 1u < end ? ad_prev : s1;
                        cur_ds = s1 - cur_s0;
                        last_i = i;
                    }
                    int32_t s = cur_s0 + ((cur_ds * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (__builtin_expect(pos12 >= end12, 0)) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->adpcm_n = ad_n;
                            c->adpcm_val = (int16_t)ad_val;
                            c->adpcm_prev = (int16_t)ad_prev;
                            c->adpcm_index = (int8_t)ad_idx;
                            c->loop_val = (int16_t)lp_val;
                            c->loop_index = (int8_t)lp_idx;
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                        if (pos12 < loop12) pos12 = loop12;
                        ad_n = loop;
                        ad_val = ad_prev = lp_val;
                        ad_idx = lp_idx;
                        last_i = ~0u;
                    }
                }
                c->adpcm_n = ad_n;
                c->adpcm_val = (int16_t)ad_val;
                c->adpcm_prev = (int16_t)ad_prev;
                c->adpcm_index = (int8_t)ad_idx;
                c->loop_val = (int16_t)lp_val;
                c->loop_index = (int8_t)lp_idx;
            } else {
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    adpcm_seek(c, i + 1u < end ? i + 1u : i, end, NULL);
                    int32_t s1 = c->adpcm_val;
                    int32_t s0 = i + 1u < end ? c->adpcm_prev : s1;
                    int32_t s = s0 + (((s1 - s0) * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (pos12 >= end12) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                        if (pos12 < loop12) pos12 = loop12;
                        c->adpcm_n = loop;
                        c->adpcm_val = c->adpcm_prev = c->loop_val;
                        c->adpcm_index = c->loop_index;
                    }
                }
            }
        } else if (c->format == SPU_PCM8) {
            if (p8) {
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    int32_t s0 = (int32_t)p8[i] << 8;
                    int32_t s1 = i + 1u < end ? ((int32_t)p8[i + 1u] << 8)
                                              : (c->repeat != SPU_LOOP_ONESHOT ? ((int32_t)p8[loop] << 8) : s0);
                    int32_t s = s0 + (((s1 - s0) * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (__builtin_expect(pos12 >= end12, 0)) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                    }
                }
            } else {
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    int32_t s0 = (int8_t)rt_r8(c->addr + i) * 256;
                    int32_t s1 = i + 1u < end ? (int8_t)rt_r8(c->addr + i + 1u) * 256
                                              : (c->repeat != SPU_LOOP_ONESHOT ? (int8_t)rt_r8(c->addr + loop) * 256 : s0);
                    int32_t s = s0 + (((s1 - s0) * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (pos12 >= end12) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                    }
                }
            }
        } else {
            if (direct) {
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    int16_t v0, v1;
                    memcpy(&v0, direct + (size_t)i * 2u, 2);
                    int32_t s0 = v0, s1;
                    if (i + 1u < end) {
                        memcpy(&v1, direct + (size_t)(i + 1u) * 2u, 2);
                        s1 = v1;
                    } else if (c->repeat != SPU_LOOP_ONESHOT) {
                        memcpy(&v1, direct + (size_t)loop * 2u, 2);
                        s1 = v1;
                    } else {
                        s1 = s0;
                    }
                    int32_t s = s0 + (((s1 - s0) * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (__builtin_expect(pos12 >= end12, 0)) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                    }
                }
            } else {
                for (uint32_t f = 0; f < frames; f++) {
                    uint32_t i = pos12 >> 12;
                    int32_t frac12 = (int32_t)(pos12 & 0xFFFu);
                    int32_t s0 = (int16_t)rt_r16(c->addr + i * 2u);
                    int32_t s1 = i + 1u < end ? (int16_t)rt_r16(c->addr + (i + 1u) * 2u)
                                              : c->repeat != SPU_LOOP_ONESHOT ? (int16_t)rt_r16(c->addr + loop * 2u) : s0;
                    int32_t s = s0 + (((s1 - s0) * frac12) >> 12);
                    out[f * 2] += (s * gl_q15) >> 15;
                    out[f * 2 + 1] += (s * gr_q15) >> 15;
                    pos12 += step12;
                    if (pos12 >= end12) {
                        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                            c->pos = (double)pos12 * (1.0 / 4096.0);
                            c->active = 0;
                            return;
                        }
                        while (pos12 >= end12) pos12 -= span12;
                    }
                }
            }
        }
        c->pos = (double)pos12 * (1.0 / 4096.0);
        return;
    }

    uint64_t pos_fp = (uint64_t)(c->pos * 4294967296.0);
    uint64_t step_fp = (uint64_t)(step * 4294967296.0);
    uint64_t end_fp = (uint64_t)end << 32;
    uint64_t loop_fp = (uint64_t)loop << 32;
    uint64_t span_fp = (uint64_t)(end - loop) << 32;

    if (c->format == SPU_ADPCM) {
        for (uint32_t f = 0; f < frames; f++) {
            uint32_t i = (uint32_t)(pos_fp >> 32);
            int32_t frac15 = (int32_t)((pos_fp >> 17) & 0x7FFFu);
            adpcm_seek(c, i + 1 < end ? i + 1 : i, end, direct);
            int32_t s1 = c->adpcm_val;
            int32_t s0 = i + 1 < end ? c->adpcm_prev : s1;
            int32_t s = s0 + (((s1 - s0) * frac15) >> 15);
            out[f * 2] += (s * gl_q15) >> 15;
            out[f * 2 + 1] += (s * gr_q15) >> 15;
            pos_fp += step_fp;
            if (pos_fp >= end_fp) {
                if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                    c->pos = (double)pos_fp * (1.0 / 4294967296.0);
                    c->active = 0;
                    return;
                }
                while (pos_fp >= end_fp) pos_fp -= span_fp;
                if (pos_fp < loop_fp) pos_fp = loop_fp;
                c->adpcm_n = loop;
                c->adpcm_val = c->adpcm_prev = c->loop_val;
                c->adpcm_index = c->loop_index;
            }
        }
    } else if (c->format == SPU_PCM8) {
        for (uint32_t f = 0; f < frames; f++) {
            uint32_t i = (uint32_t)(pos_fp >> 32);
            int32_t frac15 = (int32_t)((pos_fp >> 17) & 0x7FFFu);
            int32_t s0 = p8 ? (int32_t)p8[i] << 8 : (int8_t)rt_r8(c->addr + i) * 256;
            int32_t s1;
            if (i + 1 < end) s1 = p8 ? (int32_t)p8[i + 1] << 8 : (int8_t)rt_r8(c->addr + i + 1) * 256;
            else if (c->repeat != SPU_LOOP_ONESHOT) s1 = p8 ? (int32_t)p8[loop] << 8 : (int8_t)rt_r8(c->addr + loop) * 256;
            else s1 = s0;
            int32_t s = s0 + (((s1 - s0) * frac15) >> 15);
            out[f * 2] += (s * gl_q15) >> 15;
            out[f * 2 + 1] += (s * gr_q15) >> 15;
            pos_fp += step_fp;
            if (pos_fp >= end_fp) {
                if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                    c->pos = (double)pos_fp * (1.0 / 4294967296.0);
                    c->active = 0;
                    return;
                }
                while (pos_fp >= end_fp) pos_fp -= span_fp;
            }
        }
    } else {
        for (uint32_t f = 0; f < frames; f++) {
            uint32_t i = (uint32_t)(pos_fp >> 32);
            int32_t frac15 = (int32_t)((pos_fp >> 17) & 0x7FFFu);
            int32_t s0, s1;
            if (direct) {
                int16_t v0, v1;
                memcpy(&v0, direct + (size_t)i * 2u, 2);
                s0 = v0;
                if (i + 1 < end) {
                    memcpy(&v1, direct + (size_t)(i + 1u) * 2u, 2);
                    s1 = v1;
                } else if (c->repeat != SPU_LOOP_ONESHOT) {
                    memcpy(&v1, direct + (size_t)loop * 2u, 2);
                    s1 = v1;
                } else {
                    s1 = s0;
                }
            } else {
                s0 = (int16_t)rt_r16(c->addr + i * 2u);
                s1 = i + 1 < end ? (int16_t)rt_r16(c->addr + (i + 1u) * 2u)
                                 : c->repeat != SPU_LOOP_ONESHOT ? (int16_t)rt_r16(c->addr + loop * 2u) : s0;
            }
            int32_t s = s0 + (((s1 - s0) * frac15) >> 15);
            out[f * 2] += (s * gl_q15) >> 15;
            out[f * 2 + 1] += (s * gr_q15) >> 15;
            pos_fp += step_fp;
            if (pos_fp >= end_fp) {
                if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                    c->pos = (double)pos_fp * (1.0 / 4294967296.0);
                    c->active = 0;
                    return;
                }
                while (pos_fp >= end_fp) pos_fp -= span_fp;
            }
        }
    }
    c->pos = (double)pos_fp * (1.0 / 4294967296.0);
}

static void mix_psg_s16(SpuChannel *c, int ch, int32_t *out, uint32_t frames, int32_t gl_q15, int32_t gr_q15, double step) {
    uint32_t phase = (uint32_t)c->pos & 7u;
    uint64_t sub_fp = (uint64_t)((c->pos - (uint32_t)c->pos) * 4294967296.0);
    uint64_t step_fp = (uint64_t)(step * 4294967296.0);
    int noise = ch >= 14;
    for (uint32_t f = 0; f < frames; f++) {
        int32_t s = 0;
        if (noise) s = (c->lfsr & 1u) ? -32767 : 32767;
        else if (ch >= 8) s = (c->duty < 7 && phase <= (uint32_t)c->duty) ? 32767 : -32767;
        out[f * 2] += (s * gl_q15) >> 15;
        out[f * 2 + 1] += (s * gr_q15) >> 15;
        sub_fp += step_fp;
        if (sub_fp >= (1ULL << 32)) {
            uint32_t adv = (uint32_t)(sub_fp >> 32);
            sub_fp &= 0xFFFFFFFFULL;
            if (noise) {
                while (adv--) c->lfsr = (c->lfsr & 1u) ? (c->lfsr >> 1) ^ 0x6000u : (c->lfsr >> 1);
            } else {
                phase = (phase + adv) & 7u;
            }
        }
    }
    c->pos = (double)phase + (double)sub_fp * (1.0 / 4294967296.0);
}

enum { SPU_PCM_EVF_DATA = 1u << 0, SPU_PCM_EVF_QUIT = 1u << 1 };

static void pcm_ring_write_locked(const int16_t *src, uint32_t frames) {
    uint32_t pos = spu_pcm_wpos;
    uint32_t first = SPU_PCM_RING_FRAMES - pos;
    if (first > frames) first = frames;
    if (src) {
        memcpy(&spu_pcm_ring[pos * 2u], src, (size_t)first * 2u * sizeof(int16_t));
        if (frames > first) {
            memcpy(&spu_pcm_ring[0], src + first * 2u, (size_t)(frames - first) * 2u * sizeof(int16_t));
        }
    } else {
        memset(&spu_pcm_ring[pos * 2u], 0, (size_t)first * 2u * sizeof(int16_t));
        if (frames > first) {
            memset(&spu_pcm_ring[0], 0, (size_t)(frames - first) * 2u * sizeof(int16_t));
        }
    }
    spu_pcm_wpos = (pos + frames) & SPU_PCM_RING_MASK;
    spu_pcm_avail += frames;
}

static void pcm_ring_read_locked(int16_t *dst, uint32_t frames) {
    uint32_t pos = spu_pcm_rpos;
    uint32_t first = SPU_PCM_RING_FRAMES - pos;
    if (first > frames) first = frames;
    memcpy(dst, &spu_pcm_ring[pos * 2u], (size_t)first * 2u * sizeof(int16_t));
    if (frames > first) {
        memcpy(dst + first * 2u, &spu_pcm_ring[0], (size_t)(frames - first) * 2u * sizeof(int16_t));
    }
    spu_pcm_rpos = (pos + frames) & SPU_PCM_RING_MASK;
    spu_pcm_avail -= frames;
}

static int spu_audio_out_main(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    int16_t last_l = 0, last_r = 0;
    for (;;) {
        if (atomic_load_explicit(&spu_paused, memory_order_relaxed)) {
            SceUInt t = 10000u;
            unsigned int pat = 0;
            int rc = sceKernelWaitEventFlag(spu_pcm_evf, SPU_PCM_EVF_QUIT,
                                            SCE_EVENT_WAITOR | SCE_EVENT_WAITCLEAR_PAT, &pat, &t);
            if (rc >= 0 && (pat & SPU_PCM_EVF_QUIT)) break;
            continue;
        }
        int16_t *dst = spu_dma_buf[spu_dma_idx];
        int underrun = 0;
        int stop = 0;
        sceKernelLockLwMutex(&spu_pcm_mtx, 1, NULL);
        if (spu_pcm_avail >= VITA_AUDIO_FRAMES) {
            pcm_ring_read_locked(dst, VITA_AUDIO_FRAMES);
            last_l = dst[(VITA_AUDIO_FRAMES - 1u) * 2u];
            last_r = dst[(VITA_AUDIO_FRAMES - 1u) * 2u + 1u];
        } else {
            uint32_t have = spu_pcm_avail;
            if (have > 0u) {
                pcm_ring_read_locked(dst, have);
                last_l = dst[(have - 1u) * 2u];
                last_r = dst[(have - 1u) * 2u + 1u];
            }
            /* Smoothly ramp to zero on underrun (no DC pop) and re-arm the prefill cushion. */
            uint32_t rem = VITA_AUDIO_FRAMES - have;
            uint32_t ramp = rem < 64u ? rem : 64u;
            for (uint32_t f = 0; f < ramp; f++) {
                int32_t g = (int32_t)(ramp - 1u - f);
                dst[(have + f) * 2u] = (int16_t)(((int32_t)last_l * g) / (int32_t)ramp);
                dst[(have + f) * 2u + 1u] = (int16_t)(((int32_t)last_r * g) / (int32_t)ramp);
            }
            if (rem > ramp) {
                memset(&dst[(have + ramp) * 2u], 0, (size_t)(rem - ramp) * 2u * sizeof(int16_t));
            }
            last_l = last_r = 0;
            spu_pcm_need_prefill = 1;
            underrun = 1;
        }
        sceKernelUnlockLwMutex(&spu_pcm_mtx, 1);

        unsigned int pat = 0;
        if (sceKernelPollEventFlag(spu_pcm_evf, SPU_PCM_EVF_QUIT, SCE_EVENT_WAITOR, &pat) >= 0 &&
            (pat & SPU_PCM_EVF_QUIT)) {
            stop = 1;
        }
        if (stop) break;

        if (spu_audio_port >= 0) {
            int rc = sceAudioOutOutput(spu_audio_port, dst);
            if (__builtin_expect(vita_prof_active, 0)) {
                vita_prof_record_audio(underrun, rc < 0 ? 1 : 0);
            }
        } else {
            sceKernelDelayThread(10000);
        }
        spu_dma_idx ^= 1;
    }
    return 0;
}

static void output_s16(const int16_t *buf, uint32_t frames) {
    if (spu_out_running) {
        int dropped = 0;
        sceKernelLockLwMutex(&spu_pcm_mtx, 1, NULL);
        if (spu_pcm_need_prefill && spu_pcm_avail == 0u) {
            pcm_ring_write_locked(NULL, SPU_PCM_PREFILL_FRAMES);
            spu_pcm_need_prefill = 0;
        }
        if (spu_pcm_avail + frames <= SPU_PCM_MAX_FRAMES) {
            pcm_ring_write_locked(buf, frames);
        } else {
            dropped = 1;
        }
        sceKernelUnlockLwMutex(&spu_pcm_mtx, 1);
        if (dropped && __builtin_expect(vita_prof_active, 0)) {
            vita_prof_record_audio(0, 1);
        }
    }
    if (wav) {
        fwrite(buf, 2, (size_t)frames * 2u, wav);
        wav_bytes += frames * 4u;
        wav_header();
    }
}
#endif

#if !defined(EGG_VITA) || defined(SPU_CAPTURE)
/* A sample mod in place of the channel's data (sound_mod.c): 16-bit mono at its own rate, `step` scaled to it. */
static void mix_mod(SpuChannel *c, const SpuMod *m, float *out, uint32_t frames, float gl, float gr, double step) {
    uint32_t end;
    int32_t loop;
    const int16_t *d = sound_mod_data(m->id - 1, &end, &loop);
    if (!d || end == 0) {
        c->active = 0;
        return;
    }
    step *= m->rate;
    for (uint32_t f = 0; f < frames; f++) {
        uint32_t i = (uint32_t)c->pos;
        float frac = (float)(c->pos - i);
        int s0 = d[i], s1 = i + 1 < end ? d[i + 1] : loop >= 0 ? d[loop] : s0;
        float s = (s0 + (s1 - s0) * frac) * (1.0f / 32768.0f);
        out[f * 2] += s * gl;
        out[f * 2 + 1] += s * gr;
        c->pos += step;
        if (c->pos >= end) {
            if (loop < 0 || (uint32_t)loop >= end) {
                c->active = 0;
                return;
            }
            c->pos = loop + SDL_fmod(c->pos - end, (double)(end - (uint32_t)loop));
        }
    }
}

static void mix_pcm(SpuChannel *c, float *out, uint32_t frames, float gl, float gr, double step) {
    uint32_t end, loop;
    const SpuMod *m = &spu_mod[c - spu_ch];
    if (m->id) {
        mix_mod(c, m, out, frames, gl, gr, step);
        return;
    }
    sample_span(c, &end, &loop);
    if (end == 0) {
        c->active = 0;
        return;
    }
    const uint8_t *direct = spu_main_ptr(c->addr, c->loop_start + c->loop_len);
    for (uint32_t f = 0; f < frames; f++) {
        uint32_t i = (uint32_t)c->pos;
        float frac = (float)(c->pos - i);
        int s0, s1;
        if (c->format == SPU_ADPCM) {
            adpcm_seek(c, i + 1 < end ? i + 1 : i, end, direct);
            s1 = c->adpcm_val;
            s0 = i + 1 < end ? c->adpcm_prev : s1;
        } else if (direct) {
            if (c->format == SPU_PCM8) {
                s0 = ((const int8_t *)direct)[i] * 256;
                s1 = i + 1 < end ? ((const int8_t *)direct)[i + 1] * 256
                                 : c->repeat != SPU_LOOP_ONESHOT ? ((const int8_t *)direct)[loop] * 256 : s0;
            } else {
                int16_t v0, v1;
                memcpy(&v0, direct + (size_t)i * 2u, 2);
                s0 = v0;
                if (i + 1 < end) { memcpy(&v1, direct + (size_t)(i + 1u) * 2u, 2); s1 = v1; }
                else if (c->repeat != SPU_LOOP_ONESHOT) { memcpy(&v1, direct + (size_t)loop * 2u, 2); s1 = v1; }
                else s1 = s0;
            }
        } else {
            s0 = pcm_sample(c, i);
            s1 = i + 1 < end ? pcm_sample(c, i + 1) : c->repeat != SPU_LOOP_ONESHOT ? pcm_sample(c, loop) : s0;
        }
        float s = (s0 + (s1 - s0) * frac) * (1.0f / 32768.0f);
        out[f * 2] += s * gl;
        out[f * 2 + 1] += s * gr;
        c->pos += step;
        if (c->pos >= end) {
            if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
                c->active = 0;
                return;
            }
            c->pos = loop + SDL_fmod(c->pos - end, (double)(end - loop));
            if (c->format == SPU_ADPCM) {
                c->adpcm_n = loop;
                c->adpcm_val = c->adpcm_prev = c->loop_val;
                c->adpcm_index = c->loop_index;
            }
        }
    }
}

/* Square wave (channels 8-13) or noise (14-15), stepped at the timer rate; c->pos is the step phase. */
static void mix_psg(SpuChannel *c, int ch, float *out, uint32_t frames, float gl, float gr, double step) {
    uint32_t phase = (uint32_t)c->pos & 7;
    double sub = c->pos - (uint32_t)c->pos;
    int noise = ch >= 14;
    float s = 0;
    for (uint32_t f = 0; f < frames; f++) {
        if (noise) s = c->lfsr & 1 ? -1.0f : 1.0f;
        else if (ch >= 8) s = c->duty < 7 && phase <= (uint32_t)c->duty ? 1.0f : -1.0f;
        out[f * 2] += s * gl;
        out[f * 2 + 1] += s * gr;
        sub += step;
        while (sub >= 1.0) {
            sub -= 1.0;
            phase = (phase + 1) & 7;
            if (noise) c->lfsr = c->lfsr & 1 ? (c->lfsr >> 1) ^ 0x6000 : c->lfsr >> 1;
        }
    }
    c->pos = phase + sub;
}

static void output(const float *buf, uint32_t frames) {
#ifdef SPU_CAPTURE /* the audio dump's own copy of the mixer (sound_dump.c) */
    SPU_CAPTURE(buf, frames);
    return;
#endif
    int bytes = (int)(frames * 2 * sizeof(float));
    if (stream) {
        int queued = SDL_GetAudioStreamQueued(stream);
        int silence = 0, dropped = 0;
        if (queued == 0) { /* (re)start: queue some silence so host scheduling jitter does not underrun */
            static float silence_buf[SPU_RATE / 25 * 2]; /* LATENCY_MIN */
            SDL_PutAudioStreamData(stream, silence_buf, sizeof silence_buf);
            silence = 1;
        }
        if (queued < (int)(SPU_RATE * LATENCY_MAX) * 2 * (int)sizeof(float)) {
            SDL_PutAudioStreamData(stream, buf, bytes);
        } else {
            dropped = 1;
        }
        vita_prof_record_audio(silence, dropped);
    }
    if (wav) {
        int16_t pcm[2048];
        for (uint32_t i = 0; i < frames * 2; i += 2048) {
            uint32_t n = SDL_min(2048u, frames * 2 - i);
            for (uint32_t k = 0; k < n; k++) pcm[k] = (int16_t)(buf[i + k] * 32767.0f);
            fwrite(pcm, 2, n, wav);
            wav_bytes += n * 2;
        }
        wav_header();
    }
}
#endif

#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
enum { SPU_JOB_CAP = 32, SPU_EVF_WORK = 1u << 0, SPU_EVF_QUIT = 1u << 1, SPU_EVF_IDLE = 1u << 2 };

typedef struct SpuJob {
    SpuChannel ch[SPU_CHANNELS];
    float master;
    uint32_t frames;
    int speed;
    uint16_t normal;
    uint16_t muted;
    uint16_t retrigger_mask;
    uint32_t epoch;
} SpuJob;

static SpuJob *spu_ring;
static int spu_ring_head, spu_ring_tail, spu_ring_count, spu_worker_busy;
static SceKernelLwMutexWork spu_mtx;
static SceUID spu_evf = -1, spu_thread = -1;
static int spu_worker_running;

static void spu_advance_core0(SpuChannel *c, uint32_t frames, double step) {
    if (!c->active) return;
    if (c->format == SPU_PSG) {
        double p = (c->pos - (uint32_t)c->pos) + step * (double)frames;
        uint32_t adv = (uint32_t)p;
        c->pos = (double)(((uint32_t)c->pos + adv) & 7u) + (p - (double)adv);
        return;
    }
    uint32_t end, loop;
    sample_span(c, &end, &loop);
    if (end == 0) {
        c->active = 0;
        return;
    }
    c->pos += step * (double)frames;
    if (c->pos >= (double)end) {
        if (c->repeat == SPU_LOOP_ONESHOT || end == loop) {
            c->active = 0;
            return;
        }
        c->pos = (double)loop + SDL_fmod(c->pos - (double)end, (double)(end - loop));
    }
}

static void spu_render_sync_job(SpuChannel chans[SPU_CHANNELS], float master, uint32_t frames,
                                int speed, uint16_t normal, uint16_t muted) {
    uint64_t spu_t0 = __builtin_expect(vita_prof_active, 0) ? sceKernelGetProcessTimeWide() : 0u;
    static int32_t mix_buf[SPU_RATE / 10 * 2];
    static int16_t out_s16[SPU_RATE / 10 * 2];
    memset(mix_buf, 0, frames * 2u * sizeof(int32_t));
    for (int ch = 0; ch < SPU_CHANNELS; ch++) {
        SpuChannel *c = &chans[ch];
        if (!c->active) continue;
        uint32_t timer = SDL_clamp(c->timer, 0x10u, 0xFFFFu);
        double step = SPU_CLOCK / timer / SPU_RATE * ((normal >> ch & 1) ? 1 : speed);
        float vol = (muted >> ch & 1) ? 0.0f : c->volume;
        int32_t gl_q15 = (int32_t)(vol * (float)(127 - c->pan) * (32768.0f / 127.0f));
        int32_t gr_q15 = (int32_t)(vol * (float)c->pan * (32768.0f / 127.0f));
        if (c->format == SPU_PSG) mix_psg_s16(c, ch, mix_buf, frames, gl_q15, gr_q15, step);
        else mix_pcm_s16(c, mix_buf, frames, gl_q15, gr_q15, step);
    }
    int32_t master_q15 = (int32_t)(master * 32768.0f);
    uint32_t total = frames * 2u;
    uint32_t i = 0;
#ifdef __ARM_NEON
    for (; i + 8u <= total; i += 8u) {
        int32x4_t m0 = vld1q_s32(&mix_buf[i]);
        int32x4_t m1 = vld1q_s32(&mix_buf[i + 4u]);
        int64x2_t p00 = vmull_n_s32(vget_low_s32(m0), master_q15);
        int64x2_t p01 = vmull_n_s32(vget_high_s32(m0), master_q15);
        int64x2_t p10 = vmull_n_s32(vget_low_s32(m1), master_q15);
        int64x2_t p11 = vmull_n_s32(vget_high_s32(m1), master_q15);
        int32x4_t s0 = vcombine_s32(vqshrn_n_s64(p00, 15), vqshrn_n_s64(p01, 15));
        int32x4_t s1 = vcombine_s32(vqshrn_n_s64(p10, 15), vqshrn_n_s64(p11, 15));
        vst1q_s16(&out_s16[i], vcombine_s16(vqmovn_s32(s0), vqmovn_s32(s1)));
    }
#endif
    for (; i < total; i++) {
        int32_t v = (int32_t)(((int64_t)mix_buf[i] * master_q15) >> 15);
        if (v > 32767) v = 32767;
        else if (v < -32768) v = -32768;
        out_s16[i] = (int16_t)v;
    }
    if (spu_t0) vita_prof_record_spu(sceKernelGetProcessTimeWide() - spu_t0);
    output_s16(out_s16, frames);
}

static int spu_worker_main(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    static SpuChannel w_ch[SPU_CHANNELS];
    static uint32_t w_epoch = ~0u;
    for (;;) {
        SpuJob job;
        int have = 0;
        sceKernelLockLwMutex(&spu_mtx, 1, NULL);
        if (spu_ring_count > 0) {
            job = spu_ring[spu_ring_head];
            spu_ring_head = (spu_ring_head + 1) % SPU_JOB_CAP;
            spu_ring_count--;
            spu_worker_busy = 1;
            have = 1;
        } else {
            spu_worker_busy = 0;
            sceKernelSetEventFlag(spu_evf, SPU_EVF_IDLE);
        }
        sceKernelUnlockLwMutex(&spu_mtx, 1);

        if (!have) {
            unsigned int pat = 0;
            int rc = sceKernelWaitEventFlag(spu_evf, SPU_EVF_WORK | SPU_EVF_QUIT,
                                            SCE_EVENT_WAITOR | SCE_EVENT_WAITCLEAR_PAT, &pat, NULL);
            if (rc < 0 || (pat & SPU_EVF_QUIT)) break;
            continue;
        }

        if (job.epoch != w_epoch) {
            memcpy(w_ch, job.ch, sizeof w_ch);
            w_epoch = job.epoch;
        } else {
            for (int c = 0; c < SPU_CHANNELS; c++) {
                if (((job.retrigger_mask >> c) & 1u) || !w_ch[c].active ||
                    w_ch[c].addr != job.ch[c].addr || w_ch[c].format != job.ch[c].format) {
                    w_ch[c] = job.ch[c];
                } else if (!job.ch[c].active) {
                    w_ch[c].active = 0;
                } else {
                    w_ch[c].repeat = job.ch[c].repeat;
                    w_ch[c].loop_start = job.ch[c].loop_start;
                    w_ch[c].loop_len = job.ch[c].loop_len;
                    w_ch[c].timer = job.ch[c].timer;
                    w_ch[c].volume = job.ch[c].volume;
                    w_ch[c].pan = job.ch[c].pan;
                    w_ch[c].duty = job.ch[c].duty;
                }
            }
        }
        spu_render_sync_job(w_ch, job.master, job.frames, job.speed, job.normal, job.muted);
    }
    return 0;
}

void spu_sync_wave_vita(void) {
    if (!spu_worker_running) return;
    sceKernelLockLwMutex(&spu_mtx, 1, NULL);
    int idle = (spu_ring_count == 0 && !spu_worker_busy);
    sceKernelUnlockLwMutex(&spu_mtx, 1);
    if (idle) return;
    /* egg_spu never blocks on sceAudioOutOutput, so draining queued mix jobs completes in < 0.5 ms. */
    SceUInt timeout = 50000u;
    unsigned int pat = 0;
    (void)sceKernelWaitEventFlag(spu_evf, SPU_EVF_IDLE, SCE_EVENT_WAITAND, &pat, &timeout);
}

static void spu_worker_start(void) {
    if (spu_worker_running) return;
    if (!spu_pcm_ring) {
        spu_pcm_ring = (int16_t *)SDL_aligned_alloc(64, SPU_PCM_RING_FRAMES * 2u * sizeof(int16_t));
        if (!spu_pcm_ring) { rt_log("vita: spu_pcm_ring alloc failed"); return; }
        memset(spu_pcm_ring, 0, SPU_PCM_RING_FRAMES * 2u * sizeof(int16_t));
    }
    if (!spu_ring) {
        spu_ring = (SpuJob *)calloc(SPU_JOB_CAP, sizeof *spu_ring);
        if (!spu_ring) { rt_log("vita: spu_ring alloc failed"); return; }
    }
    int rc = sceKernelCreateLwMutex(&spu_pcm_mtx, "egg_pcm_mtx", 0, 0, NULL);
    if (rc < 0) { rt_log("vita: pcm lwmutex failed (0x%08x)", (unsigned)rc); return; }
    spu_pcm_evf = sceKernelCreateEventFlag("egg_pcm_evf", 0, 0, NULL);
    if (spu_pcm_evf < 0) {
        rt_log("vita: pcm evf failed (0x%08x)", (unsigned)spu_pcm_evf);
        sceKernelDeleteLwMutex(&spu_pcm_mtx);
        return;
    }
    /* Dedicated non-mixing audio output feeder on Core 1 (prio 64): blocks in sceAudioOutOutput. */
    spu_out_thread = sceKernelCreateThread("egg_audio_out", spu_audio_out_main, 64, 16 * 1024, 0, 0x20000, NULL);
    if (spu_out_thread < 0 || sceKernelStartThread(spu_out_thread, 0, NULL) < 0) {
        rt_log("vita: audio out thread start failed");
        if (spu_out_thread >= 0) { sceKernelDeleteThread(spu_out_thread); spu_out_thread = -1; }
        sceKernelDeleteEventFlag(spu_pcm_evf);
        sceKernelDeleteLwMutex(&spu_pcm_mtx);
        spu_pcm_evf = -1;
        return;
    }
    spu_out_running = 1;

    rc = sceKernelCreateLwMutex(&spu_mtx, "egg_spu_mtx", 0, 0, NULL);
    if (rc < 0) { rt_log("vita: spu lwmutex failed (0x%08x)", (unsigned)rc); return; }
    spu_evf = sceKernelCreateEventFlag("egg_spu_evf", SCE_EVENT_WAITMULTIPLE, (int)SPU_EVF_IDLE, NULL);
    if (spu_evf < 0) {
        rt_log("vita: spu evf failed (0x%08x)", (unsigned)spu_evf);
        sceKernelDeleteLwMutex(&spu_mtx);
        return;
    }
    spu_ring_head = spu_ring_tail = spu_ring_count = spu_worker_busy = 0;
    /* Run SPU mixer on Core 1 (0x20000) above PPU w0 (prio 74), completely decoupled from audio DMA blocks. */
    spu_thread = sceKernelCreateThread("egg_spu", spu_worker_main, 68, 32 * 1024, 0, 0x20000, NULL);
    if (spu_thread < 0) {
        rt_log("vita: spu thread failed (0x%08x)", (unsigned)spu_thread);
        sceKernelDeleteEventFlag(spu_evf);
        sceKernelDeleteLwMutex(&spu_mtx);
        spu_evf = -1;
        return;
    }
    rc = sceKernelStartThread(spu_thread, 0, NULL);
    if (rc < 0) {
        rt_log("vita: spu start failed (0x%08x)", (unsigned)rc);
        sceKernelDeleteThread(spu_thread);
        sceKernelDeleteEventFlag(spu_evf);
        sceKernelDeleteLwMutex(&spu_mtx);
        spu_thread = spu_evf = -1;
        return;
    }
    spu_worker_running = 1;
}

void spu_shutdown(void) {
    if (spu_worker_running) {
        sceKernelSetEventFlag(spu_evf, SPU_EVF_QUIT);
        sceKernelWaitThreadEnd(spu_thread, NULL, NULL);
        sceKernelDeleteThread(spu_thread);
        sceKernelDeleteEventFlag(spu_evf);
        sceKernelDeleteLwMutex(&spu_mtx);
        spu_thread = spu_evf = -1;
        spu_worker_running = 0;
    }
    if (spu_out_running) {
        sceKernelSetEventFlag(spu_pcm_evf, SPU_PCM_EVF_QUIT);
        sceKernelWaitThreadEnd(spu_out_thread, NULL, NULL);
        sceKernelDeleteThread(spu_out_thread);
        sceKernelDeleteEventFlag(spu_pcm_evf);
        sceKernelDeleteLwMutex(&spu_pcm_mtx);
        spu_out_thread = spu_pcm_evf = -1;
        spu_out_running = 0;
    }
    if (spu_audio_port >= 0) {
        sceAudioOutReleasePort(spu_audio_port);
        spu_audio_port = -1;
    }
    if (spu_ring) {
        free(spu_ring);
        spu_ring = NULL;
    }
    if (spu_pcm_ring) {
        SDL_aligned_free(spu_pcm_ring);
        spu_pcm_ring = NULL;
    }
    if (wav) {
        fclose(wav);
        wav = NULL;
    }
}
#elif !defined(SPU_CAPTURE)
void spu_shutdown(void) {
    if (stream) {
        SDL_DestroyAudioStream(stream);
        stream = NULL;
    }
    if (wav) {
        fclose(wav);
        wav = NULL;
    }
}
#endif

void spu_render(double seconds, int speed, uint16_t normal, uint16_t muted, int music_speed) {
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
    (void)music_speed;
    frac_frames += seconds * SPU_RATE;
    uint32_t frames = (uint32_t)frac_frames;
    if (frames > SPU_RATE / 10) frames = SPU_RATE / 10;
    frac_frames -= (uint32_t)frac_frames;
    if (frames == 0) return;

    if (spu_worker_running) {
        sceKernelLockLwMutex(&spu_mtx, 1, NULL);
        if (spu_ring_count < SPU_JOB_CAP) {
            unsigned int dummy_pat = 0;
            (void)sceKernelPollEventFlag(spu_evf, SPU_EVF_IDLE,
                                         SCE_EVENT_WAITAND | SCE_EVENT_WAITCLEAR_PAT, &dummy_pat);
            SpuJob *dst = &spu_ring[spu_ring_tail];
            memcpy(dst->ch, spu_ch, sizeof dst->ch);
            dst->master = spu_master;
            dst->frames = frames;
            dst->speed = speed;
            dst->normal = normal;
            dst->muted = muted;
            dst->retrigger_mask = (uint16_t)spu_retrigger_mask;
            spu_retrigger_mask = 0;
            dst->epoch = spu_epoch;
            spu_ring_tail = (spu_ring_tail + 1) % SPU_JOB_CAP;
            spu_ring_count++;
        }
        sceKernelUnlockLwMutex(&spu_mtx, 1);

        for (int ch = 0; ch < SPU_CHANNELS; ch++) {
            SpuChannel *c = &spu_ch[ch];
            if (!c->active) continue;
            uint32_t timer = SDL_clamp(c->timer, 0x10u, 0xFFFFu);
            double step = SPU_CLOCK / timer / SPU_RATE * ((normal >> ch & 1) ? 1 : speed);
            spu_advance_core0(c, frames, step);
        }

        sceKernelSetEventFlag(spu_evf, SPU_EVF_WORK);
        return;
    }

    spu_render_sync_job(spu_ch, spu_master, frames, speed, normal, muted);
#else
    static float buf[SPU_RATE / 10 * 2];
    frac_frames += seconds * SPU_RATE;
    uint32_t frames = (uint32_t)frac_frames;
    if (frames > SPU_RATE / 10) frames = SPU_RATE / 10; /* host stall: drop the rest */
    frac_frames -= (uint32_t)frac_frames;
    if (frames == 0) return;
    memset(buf, 0, frames * 2 * sizeof(float));
    for (int ch = 0; ch < SPU_CHANNELS; ch++) {
        SpuChannel *c = &spu_ch[ch];
        if (!c->active) continue;
        uint32_t timer = SDL_clamp(c->timer, 0x10u, 0xFFFFu);
        double step = SPU_CLOCK / timer / SPU_RATE * (normal >> ch & 1 ? 1 : speed);
        float vol = muted >> ch & 1 ? 0 : c->volume; /* muted: still played, so it ends on time */
        float gl = vol * (127 - c->pan) / 127.0f, gr = vol * c->pan / 127.0f;
        if (c->format == SPU_PSG) mix_psg(c, ch, buf, frames, gl, gr, step);
        else mix_pcm(c, buf, frames, gl, gr, step);
    }
    music_mix(buf, frames, music_speed, speed, muted != 0);
    for (uint32_t i = 0; i < frames * 2; i++) buf[i] = SDL_clamp(buf[i] * spu_master, -1.0f, 1.0f);
    output(buf, frames);
#endif
}

void spu_state(RtStateIO *s) {
    RT_STATE(s, spu_ch);
    RT_STATE(s, spu_master);
    RT_STATE(s, frac_frames);
    if (rt_state_loading(s)) {
        memset(spu_mod, 0, sizeof spu_mod);
#if defined(EGG_VITA) && !defined(SPU_CAPTURE)
        spu_epoch++;
        spu_retrigger_mask = 0;
#endif
    }
}
