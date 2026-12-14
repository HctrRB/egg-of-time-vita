/* Native HLE NitroSDK MI_* and LZ77 decompression routines (verified against extract-eu YQUP).
 * Fast-paths contiguous host RAM spans and 16 KiB VRAM pages with exact rt_r/rt_w fallbacks. */
#include <stdint.h>
#include <string.h>

#include "dispatch.h"
#include "rt.h"
#include "video.h"

/* Host-pointer span resolver for plain RAM and 16 KiB VRAM pages (never returns I/O 0x04xxxxxx). */
static uint8_t *hle_span_ptr(uint32_t addr, uint32_t want_bytes, uint32_t *avail_out) {
    uint32_t dtcm_off = addr - rt_dtcm_base;
    if (dtcm_off < RT_DTCM_SIZE) {
        uint32_t rem = RT_DTCM_SIZE - dtcm_off;
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_dtcm[dtcm_off];
    }
    switch (addr >> 24) {
    case 0x00:
    case 0x01: {
        uint32_t off = addr & (RT_ITCM_SIZE - 1u);
        uint32_t rem = RT_ITCM_SIZE - off;
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_itcm[off];
    }
    case 0x02: {
        uint32_t off = addr & (RT_MAIN_RAM_SIZE - 1u);
        uint32_t rem = RT_MAIN_RAM_SIZE - off;
        /* Stop strictly before the DTCM window if it lies inside this Main RAM mirror. */
        if (addr < rt_dtcm_base && rt_dtcm_base - addr < rem) {
            rem = rt_dtcm_base - addr;
        }
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_main_ram[off];
    }
    case 0x03: {
        uint32_t off = addr & (RT_SHARED_WRAM_SIZE - 1u);
        uint32_t rem = RT_SHARED_WRAM_SIZE - off;
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_shared_wram[off];
    }
    case 0x05: {
        uint32_t off = addr & (RT_PALETTE_SIZE - 1u);
        uint32_t rem = RT_PALETTE_SIZE - off;
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_palette[off];
    }
    case 0x06: {
        uint8_t *p = video_vram_ptr(addr);
        if (!p) {
            *avail_out = 0;
            return NULL;
        }
        uint32_t rem = 0x4000u - (addr & 0x3FFFu);
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return p;
    }
    case 0x07: {
        uint32_t off = addr & (RT_OAM_SIZE - 1u);
        uint32_t rem = RT_OAM_SIZE - off;
        *avail_out = want_bytes < rem ? want_bytes : rem;
        return &rt_oam[off];
    }
    default:
        *avail_out = 0;
        return NULL;
    }
}

static int ptrs_overlap_forward(const uint8_t *src, const uint8_t *dst, uint32_t len) {
    return dst > src && (size_t)(dst - src) < (size_t)len;
}

static void w16_rmw_byte(uint32_t addr, uint8_t val) {
    uint32_t aligned = addr & ~1u;
    uint16_t cur = (uint16_t)rt_r16(aligned);
    uint16_t next = (addr & 1u) ? (uint16_t)((cur & 0x00FFu) | ((uint16_t)val << 8))
                                : (uint16_t)((cur & 0xFF00u) | val);
    rt_w16(aligned, next);
}

/* main 0x02009794: MIi_CpuClear16(r0=u16 data, r1=dst, r2=size) */
void hle_mi_cpu_clear16(CPU *cpu) {
    const uint16_t val = (uint16_t)R[0];
    uint32_t dst = R[1] & ~1u;
    int32_t rem = (int32_t)R[2];
    if (rem <= 0) return;

    const uint32_t orig_dst = dst;
    uint32_t bytes = ((uint32_t)rem + 1u) & ~1u;
    const uint32_t orig_bytes = bytes;
    while (bytes > 0) {
        uint32_t avail = 0;
        uint8_t *dp = hle_span_ptr(dst, bytes, &avail);
        if (!dp || avail < 2u) {
            rt_w16(dst, val);
            dst += 2u;
            bytes -= 2u;
            continue;
        }
        uint32_t chunk = avail & ~1u;
        if ((val & 0xFFu) == (val >> 8)) {
            memset(dp, val & 0xFFu, chunk);
        } else {
            for (uint32_t i = 0; i < chunk; i += 2u) {
                memcpy(dp + i, &val, 2u);
            }
        }
        memory_mark_vram_ptr(dp, chunk);
        memory_mark_pal_oam_ptr(dp);
        dst += chunk;
        bytes -= chunk;
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

/* main 0x020097ac: MIi_CpuCopy16(r0=src, r1=dst, r2=size) */
void hle_mi_cpu_copy16(CPU *cpu) {
    uint32_t src = R[0] & ~1u;
    uint32_t dst = R[1] & ~1u;
    int32_t rem = (int32_t)R[2];
    if (rem <= 0) return;

    const uint32_t orig_dst = dst;
    uint32_t bytes = ((uint32_t)rem + 1u) & ~1u;
    const uint32_t orig_bytes = bytes;
    while (bytes > 0) {
        uint32_t sa = 0, da = 0;
        uint8_t *sp = hle_span_ptr(src, bytes, &sa);
        uint8_t *dp = hle_span_ptr(dst, bytes, &da);
        uint32_t avail = sa < da ? sa : da;
        uint32_t chunk = avail & ~1u;
        if (!sp || !dp || chunk < 2u || ptrs_overlap_forward(sp, dp, chunk)) {
            rt_w16(dst, rt_r16(src));
            src += 2u;
            dst += 2u;
            bytes -= 2u;
            continue;
        }
        memcpy(dp, sp, chunk);
        memory_mark_vram_ptr(dp, chunk);
        memory_mark_pal_oam_ptr(dp);
        src += chunk;
        dst += chunk;
        bytes -= chunk;
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

/* main 0x020097c8: MIi_CpuClear32(r0=u32 data, r1=dst, r2=size)
 * main 0x020097f4: MIi_CpuClearFast(r0=u32 data, r1=dst, r2=size) */
void hle_mi_cpu_clear32(CPU *cpu) {
    const uint32_t val = R[0];
    uint32_t dst = R[1] & ~3u;
    int32_t rem = (int32_t)R[2];
    if (rem <= 0) return;

    const uint32_t orig_dst = dst;
    uint32_t bytes = ((uint32_t)rem + 3u) & ~3u;
    const uint32_t orig_bytes = bytes;
    while (bytes > 0) {
        uint32_t avail = 0;
        uint8_t *dp = hle_span_ptr(dst, bytes, &avail);
        uint32_t chunk = avail & ~3u;
        if (!dp || chunk < 4u) {
            rt_w32(dst, val);
            dst += 4u;
            bytes -= 4u;
            continue;
        }
        uint8_t b0 = (uint8_t)val;
        if (val == (uint32_t)b0 * 0x01010101u) {
            memset(dp, b0, chunk);
        } else {
            for (uint32_t i = 0; i < chunk; i += 4u) {
                memcpy(dp + i, &val, 4u);
            }
        }
        memory_mark_vram_ptr(dp, chunk);
        memory_mark_pal_oam_ptr(dp);
        dst += chunk;
        bytes -= chunk;
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

/* main 0x020097dc: MIi_CpuCopy32(r0=src, r1=dst, r2=size)
 * main 0x02009840: MIi_CpuCopyFast(r0=src, r1=dst, r2=size) */
void hle_mi_cpu_copy32(CPU *cpu) {
    uint32_t src = R[0] & ~3u;
    uint32_t dst = R[1] & ~3u;
    int32_t rem = (int32_t)R[2];
    if (rem <= 0) return;

    const uint32_t orig_dst = dst;
    uint32_t bytes = ((uint32_t)rem + 3u) & ~3u;
    const uint32_t orig_bytes = bytes;
    while (bytes > 0) {
        uint32_t sa = 0, da = 0;
        uint8_t *sp = hle_span_ptr(src, bytes, &sa);
        uint8_t *dp = hle_span_ptr(dst, bytes, &da);
        uint32_t avail = sa < da ? sa : da;
        uint32_t chunk = avail & ~3u;
        if (!sp || !dp || chunk < 4u || ptrs_overlap_forward(sp, dp, chunk)) {
            rt_w32(dst, rt_r32(src));
            src += 4u;
            dst += 4u;
            bytes -= 4u;
            continue;
        }
        memcpy(dp, sp, chunk);
        memory_mark_vram_ptr(dp, chunk);
        memory_mark_pal_oam_ptr(dp);
        src += chunk;
        dst += chunk;
        bytes -= chunk;
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

/* main 0x02009894: MI_CpuFill8(r0=dst, r1=u8 data, r2=size) -- NOTE: dst is R[0]! */
void hle_mi_cpu_fill8(CPU *cpu) {
    uint32_t dst = R[0];
    const uint8_t val = (uint8_t)R[1];
    uint32_t bytes = R[2];
    if (bytes == 0) return;
    const uint32_t orig_dst = dst;
    const uint32_t orig_bytes = bytes;

    const uint16_t val16 = (uint16_t)val | ((uint16_t)val << 8);
    const uint32_t val32 = (uint32_t)val * 0x01010101u;
    while (bytes > 0) {
        uint32_t avail = 0;
        uint8_t *dp = hle_span_ptr(dst, bytes, &avail);
        if (dp && avail > 0) {
            memset(dp, val, avail);
            memory_mark_vram_ptr(dp, avail);
            memory_mark_pal_oam_ptr(dp);
            dst += avail;
            bytes -= avail;
            continue;
        }
        if ((dst & 1u) != 0u) {
            w16_rmw_byte(dst, val);
            dst += 1u;
            bytes -= 1u;
        } else if (bytes >= 4u && (dst & 2u) == 0u) {
            rt_w32(dst, val32);
            dst += 4u;
            bytes -= 4u;
        } else if (bytes >= 2u) {
            rt_w16(dst, val16);
            dst += 2u;
            bytes -= 2u;
        } else {
            w16_rmw_byte(dst, val);
            dst += 1u;
            bytes -= 1u;
        }
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

/* main 0x02009928: MI_CpuCopy8(r0=src, r1=dst, r2=size) */
void hle_mi_cpu_copy8(CPU *cpu) {
    uint32_t src = R[0];
    uint32_t dst = R[1];
    uint32_t bytes = R[2];
    if (bytes == 0) return;
    const uint32_t orig_dst = dst;
    const uint32_t orig_bytes = bytes;

    while (bytes > 0) {
        uint32_t sa = 0, da = 0;
        uint8_t *sp = hle_span_ptr(src, bytes, &sa);
        uint8_t *dp = hle_span_ptr(dst, bytes, &da);
        uint32_t chunk = sa < da ? sa : da;
        if (sp && dp && chunk > 0 && !ptrs_overlap_forward(sp, dp, chunk)) {
            memcpy(dp, sp, chunk);
            memory_mark_vram_ptr(dp, chunk);
            memory_mark_pal_oam_ptr(dp);
            src += chunk;
            dst += chunk;
            bytes -= chunk;
            continue;
        }
        if ((dst & 1u) != 0u || bytes == 1u) {
            w16_rmw_byte(dst, (uint8_t)rt_r8(src));
            src += 1u;
            dst += 1u;
            bytes -= 1u;
        } else {
            uint16_t lo = (uint16_t)rt_r8(src);
            uint16_t hi = (uint16_t)rt_r8(src + 1u);
            rt_w16(dst, (uint16_t)(lo | (hi << 8)));
            src += 2u;
            dst += 2u;
            bytes -= 2u;
        }
    }
    rt_dispatch_invalidate_range(orig_dst, orig_bytes);
}

static void decode_lz_token(uint32_t *src_addr, const uint8_t **sp, int ex_fmt, uint32_t *len_out, uint32_t *disp_out) {
    uint8_t b0 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
    if (!ex_fmt) {
        uint8_t b1 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        *len_out = (uint32_t)(b0 >> 4) + 3u;
        *disp_out = (((uint32_t)(b0 & 0xFu) << 8) | b1) + 1u;
        return;
    }
    if ((b0 & 0xE0u) != 0u) {
        uint8_t b1 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        *len_out = (uint32_t)(b0 >> 4) + 1u;
        *disp_out = (((uint32_t)(b0 & 0xFu) << 8) | b1) + 1u;
    } else if ((b0 & 0x10u) == 0u) {
        uint8_t b1 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        uint8_t b2 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        *len_out = (((uint32_t)(b0 & 0xFu) << 4) | (uint32_t)(b1 >> 4)) + 0x11u;
        *disp_out = (((uint32_t)(b1 & 0xFu) << 8) | b2) + 1u;
    } else {
        uint8_t b1 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        uint8_t b2 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        uint8_t b3 = *sp ? *(*sp)++ : (uint8_t)rt_r8((*src_addr)++);
        *len_out = (((uint32_t)(b0 & 0xFu) << 12) | ((uint32_t)b1 << 4) | (uint32_t)(b2 >> 4)) + 0x111u;
        *disp_out = (((uint32_t)(b2 & 0xFu) << 8) | b3) + 1u;
    }
}

/* main 0x02009a60: MI_UncompressLZ8(r0=src, r1=dst) */
void hle_mi_uncompress_lz8(CPU *cpu) {
    uint32_t src = R[0];
    uint32_t dst_base = R[1];
    uint32_t hdr = rt_r32(src);
    src += 4u;
    int32_t rem = (int32_t)(hdr >> 8);
    if (rem <= 0) return;
    int ex_fmt = (hdr & 0xFu) != 0u;

    uint32_t total = (uint32_t)rem;
    uint32_t da = 0, sa = 0;
    uint8_t *dp = hle_span_ptr(dst_base, total + 0x111u, &da);
    uint32_t want_src = total + (total >> 3) + 32u;
    const uint8_t *sp_base = hle_span_ptr(src, want_src, &sa);
    if (dp && da >= total + 0x111u && (dst_base >> 24) < 0x05u) {
        const uint8_t *sp = (sp_base && sa >= want_src) ? sp_base : NULL;
        uint32_t pos = 0;
        while (rem > 0) {
            uint8_t flags = sp ? *sp++ : (uint8_t)rt_r8(src++);
            for (int i = 0; i < 8 && rem > 0; i++, flags <<= 1) {
                if (flags & 0x80u) {
                    uint32_t len = 0, disp = 0;
                    decode_lz_token(&src, &sp, ex_fmt, &len, &disp);
                    rem -= (int32_t)len;
                    if (disp <= pos && pos + len <= da) {
                        for (uint32_t k = 0; k < len; k++) {
                            dp[pos] = dp[pos - disp];
                            pos++;
                        }
                    } else {
                        for (uint32_t k = 0; k < len; k++) {
                            uint8_t b = (uint8_t)rt_r8(dst_base + pos - disp);
                            rt_w8(dst_base + pos, b);
                            pos++;
                        }
                    }
                } else {
                    dp[pos++] = sp ? *sp++ : (uint8_t)rt_r8(src++);
                    rem--;
                }
            }
        }
        rt_dispatch_invalidate_range(dst_base, pos);
        return;
    }

    uint32_t pos = 0;
    while (rem > 0) {
        uint8_t flags = (uint8_t)rt_r8(src++);
        for (int i = 0; i < 8 && rem > 0; i++, flags <<= 1) {
            if (flags & 0x80u) {
                uint32_t len = 0, disp = 0;
                const uint8_t *null_sp = NULL;
                decode_lz_token(&src, &null_sp, ex_fmt, &len, &disp);
                rem -= (int32_t)len;
                for (uint32_t k = 0; k < len; k++) {
                    uint8_t b = (uint8_t)rt_r8(dst_base + pos - disp);
                    rt_w8(dst_base + pos, b);
                    pos++;
                }
            } else {
                rt_w8(dst_base + pos, rt_r8(src++));
                pos++;
                rem--;
            }
        }
    }
    rt_dispatch_invalidate_range(dst_base, pos);
}

/* main 0x02009b40: MI_UncompressLZ16(r0=src, r1=dst) */
void hle_mi_uncompress_lz16(CPU *cpu) {
    uint32_t src = R[0];
    uint32_t dst_base = R[1];
    uint32_t hdr = rt_r32(src);
    src += 4u;
    int32_t rem = (int32_t)(hdr >> 8);
    if (rem <= 0) return;
    int ex_fmt = (hdr & 0xFu) != 0u;

    uint32_t pos = 0;
    uint16_t pend = 0;
    uint32_t shift = 0;
    uint32_t total = (uint32_t)rem;
    uint32_t da = 0, sa = 0;
    uint8_t *dp = ((dst_base & 1u) == 0u) ? hle_span_ptr(dst_base, total + 0x111u, &da) : NULL;
    uint32_t want_src = total + (total >> 3) + 32u;
    const uint8_t *sp_base = hle_span_ptr(src, want_src, &sa);
    if (dp && da >= total + 0x111u && sp_base && sa >= want_src &&
        (dp + da <= sp_base || sp_base + sa <= dp)) {
        const uint8_t *sp = sp_base;
        while (rem > 0) {
            uint8_t flags = *sp++;
            for (int i = 0; i < 8 && rem > 0; i++, flags <<= 1) {
                if (flags & 0x80u) {
                    uint32_t len = 0, disp = 0;
                    decode_lz_token(&src, &sp, ex_fmt, &len, &disp);
                    rem -= (int32_t)len;
                    if (disp <= pos && pos + len <= da) {
                        for (uint32_t k = 0; k < len; k++) {
                            uint32_t src_off = pos - disp;
                            uint8_t b = (shift != 0u && src_off == pos - 1u) ? (uint8_t)pend : dp[src_off];
                            if (shift == 0u) {
                                pend = b;
                                shift = 8u;
                            } else {
                                uint16_t hw = (uint16_t)(pend | ((uint16_t)b << 8));
                                memcpy(dp + pos - 1u, &hw, 2);
                                shift = 0u;
                            }
                            pos++;
                        }
                    } else {
                        for (uint32_t k = 0; k < len; k++) {
                            uint32_t src_off = pos - disp;
                            uint8_t b = (shift != 0u && src_off == pos - 1u)
                                            ? (uint8_t)pend
                                            : (uint8_t)rt_r8(dst_base + src_off);
                            if (shift == 0u) {
                                pend = b;
                                shift = 8u;
                            } else {
                                rt_w16(dst_base + pos - 1u, (uint16_t)(pend | ((uint16_t)b << 8)));
                                shift = 0u;
                            }
                            pos++;
                        }
                    }
                } else {
                    uint8_t b = *sp++;
                    if (shift == 0u) {
                        pend = b;
                        shift = 8u;
                    } else {
                        uint16_t hw = (uint16_t)(pend | ((uint16_t)b << 8));
                        memcpy(dp + pos - 1u, &hw, 2);
                        shift = 0u;
                    }
                    pos++;
                    rem--;
                }
            }
        }
        memory_mark_vram_ptr(dp, pos);
        memory_mark_pal_oam_ptr(dp);
        rt_dispatch_invalidate_range(dst_base, pos);
        return;
    }

    while (rem > 0) {
        uint8_t flags = (uint8_t)rt_r8(src++);
        for (int i = 0; i < 8 && rem > 0; i++, flags <<= 1) {
            if (flags & 0x80u) {
                uint32_t len = 0, disp = 0;
                const uint8_t *null_sp = NULL;
                decode_lz_token(&src, &null_sp, ex_fmt, &len, &disp);
                rem -= (int32_t)len;
                for (uint32_t k = 0; k < len; k++) {
                    uint32_t src_off = pos - disp;
                    uint8_t b = (shift != 0u && src_off == pos - 1u)
                                    ? (uint8_t)pend
                                    : (uint8_t)rt_r8(dst_base + src_off);
                    if (shift == 0u) {
                        pend = b;
                        shift = 8u;
                    } else {
                        rt_w16(dst_base + pos - 1u, (uint16_t)(pend | ((uint16_t)b << 8)));
                        shift = 0u;
                    }
                    pos++;
                }
            } else {
                uint8_t b = (uint8_t)rt_r8(src++);
                if (shift == 0u) {
                    pend = b;
                    shift = 8u;
                } else {
                    rt_w16(dst_base + pos - 1u, (uint16_t)(pend | ((uint16_t)b << 8)));
                    shift = 0u;
                }
                pos++;
                rem--;
            }
        }
    }
    rt_dispatch_invalidate_range(dst_base, pos);
}
