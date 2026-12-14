/* PlayStation Vita ROM loader, verifier, and startup/resume choice screens (game_build.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>

#include "controls.h"
#include "dispatch.h"
#include "display.h"
#include "game_build.h"
#include "rt.h"
#include "ui_font.h"
#include "ui_panel.h"
#include "video.h"
#include "vita_prof.h"

/* Verified unmodified Chrono Trigger DS European ROM SHA-1 (YQUP). */
static const char ROM_SHA1_EU[] = "a6c69d789a6f2e31b27fba950423bea3c2f30a37";

static void data_path(char *out, size_t n, const char *rel) {
    if ((size_t)snprintf(out, n, "%s%s", rt_data_dir(), rel) >= n) out[0] = 0;
}

/* ---- streaming SHA-1 (optional full verification via EGG_VERIFY_ROM_SHA1=1) ---- */

static uint32_t rol(uint32_t v, int s) { return v << s | v >> (32 - s); }

static void sha1_block(uint32_t h[5], const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999u;
        else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1u;
        else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDCu;
        else f = b ^ c ^ d, k = 0xCA62C1D6u;
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d, d = c, c = rol(b, 30), b = a, a = t;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

static void sha1_stream_rom(size_t total, char out[41]) {
    static uint8_t chunk_buf[65536];
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    size_t pos = 0, tail_len = 0;
    uint8_t tail_block[64];
    while (pos < total) {
        size_t want = total - pos;
        if (want > sizeof chunk_buf) want = sizeof chunk_buf;
        if (!rt_rom_read((uint32_t)pos, chunk_buf, want)) break;
        size_t idx = 0;
        if (tail_len > 0) {
            size_t fill = 64u - tail_len;
            if (fill > want) fill = want;
            memcpy(tail_block + tail_len, chunk_buf, fill);
            tail_len += fill, idx += fill;
            if (tail_len == 64u) sha1_block(h, tail_block), tail_len = 0;
        }
        while (idx + 64u <= want) sha1_block(h, chunk_buf + idx), idx += 64u;
        if (idx < want) {
            tail_len = want - idx;
            memcpy(tail_block, chunk_buf + idx, tail_len);
        }
        pos += want;
    }
    uint8_t pad[128] = {0};
    memcpy(pad, tail_block, tail_len);
    pad[tail_len] = 0x80;
    size_t pad_len = tail_len < 56 ? 64 : 128;
    for (int i = 0; i < 8; i++) pad[pad_len - 1 - i] = (uint8_t)((uint64_t)total * 8 >> (8 * i));
    for (size_t i = 0; i < pad_len; i += 64) sha1_block(h, pad + i);
    for (int i = 0; i < 5; i++) snprintf(out + 8 * i, 9, "%08x", h[i]);
}

/* ---- startup & choice screens ---- */

static uint32_t screen[SCREEN_W * SCREEN_H], blank[SCREEN_W * SCREEN_H];
static int tapped, tap_x, tap_y;
static Uint64 tap_since = ~(Uint64)0;

static void show(const char *const *lines, int count) {
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) screen[i] = blank[i] = 0xFF000000u;
    int y = (SCREEN_H - count * (UI_FONT_H + 6)) / 2;
    for (int i = 0; i < count; i++, y += UI_FONT_H + 6) {
        uint32_t color = i == 0 ? 0xFF40D0FFu : 0xFFFFFFFFu;
        ui_draw_text(screen, lines[i], (SCREEN_W - ui_text_width(lines[i])) / 2, y, color);
    }
    const uint32_t *const screens[3] = {screen, blank, screen};
    display_frame_rgb32(screens, NULL, SCREEN_W, SCREEN_H, 1);
}

static void vita_pump_input(int *key) {
    static int touch_inited, touch_ready, touch_was_down;
    static SceTouchPanelInfo panel;
    static uint32_t prev_buttons = ~0u;

    if (!touch_inited) {
        touch_inited = 1;
        memset(&panel, 0, sizeof panel);
        touch_ready = (sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT, &panel) >= 0);
    }
    if (touch_ready) {
        SceTouchData tdata = {0};
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &tdata, 1) > 0) {
            int down = tdata.reportNum > 0;
            if (down && !touch_was_down) {
                float span_x = (float)(panel.maxAaX - panel.minAaX);
                float span_y = (float)(panel.maxAaY - panel.minAaY);
                if (span_x <= 0.0f) span_x = 1920.0f;
                if (span_y <= 0.0f) span_y = 1088.0f;
                float vx = SDL_clamp(((float)(tdata.report[0].x - panel.minAaX) / span_x) * 960.0f, 0.0f, 960.0f);
                float vy = SDL_clamp(((float)(tdata.report[0].y - panel.minAaY) / span_y) * 544.0f, 0.0f, 544.0f);
                if (SDL_GetTicksNS() >= tap_since && display_screen_point(vx, vy, 0, &tap_x, &tap_y)) tapped = 1;
                if (key) *key = 1;
            }
            touch_was_down = down;
        }
    }
    if (key) {
        SceCtrlData cdata;
        if (sceCtrlPeekBufferPositive(0, &cdata, 1) >= 0) {
            uint32_t newly = cdata.buttons & ~prev_buttons;
            prev_buttons = cdata.buttons;
            if (newly) *key = 1;
        }
    }
}

static int pump(int *key) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) return 0;
    }
    vita_pump_input(key);
    return 1;
}

static int wait_key(const char *const *lines, int count) {
    for (;;) {
        int key = 0;
        if (!pump(&key)) return 0;
        if (key) return 1;
        show(lines, count);
        SDL_Delay(16);
    }
}

static int wrap(const char *text, char lines[][160], int max, int width) {
    int count = 0;
    while (*text && count < max) {
        char *line = lines[count++];
        line[0] = 0;
        for (;;) {
            const char *space = strchr(text, ' ');
            size_t word = space ? (size_t)(space - text) : strlen(text), have = strlen(line);
            char trial[320];
            size_t sep = have ? 1u : 0u;
            size_t copy = word < sizeof(trial) - 1u - have - sep ? word : sizeof(trial) - 1u - have - sep;
            memcpy(trial, line, have);
            if (sep) trial[have] = ' ';
            memcpy(trial + have + sep, text, copy);
            trial[have + sep + copy] = 0;
            size_t tlen = have + sep + copy;
            if (have && (ui_text_width(trial) > width || tlen >= 160u)) break;
            size_t lcopy = tlen < 160u ? tlen : 159u;
            memcpy(line, trial, lcopy);
            line[lcopy] = 0;
            text += word;
            if (*text == ' ') text++;
            if (!*text) break;
        }
    }
    return count;
}

enum { TAP_DELAY_MS = 300, BUTTON_W = 200, BUTTON_H = 24, BUTTON_GAP = 4, BUTTON_MARGIN = 8, TEXT_PITCH = UI_FONT_H + 4 };

static UiRect button_rect(int i, int n) {
    int y0 = SCREEN_H - BUTTON_MARGIN - n * BUTTON_H - (n - 1) * BUTTON_GAP;
    return (UiRect){(SCREEN_W - BUTTON_W) / 2, y0 + i * (BUTTON_H + BUTTON_GAP), BUTTON_W, BUTTON_H};
}

static void show_choices(const char *const *lines, int count, const char *const *choices, int n, int at) {
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) screen[i] = blank[i] = 0xFF000000u;
    int top = button_rect(0, n).y;
    int y = (top - count * TEXT_PITCH) / 2;
    for (int i = 0; i < count; i++, y += TEXT_PITCH) {
        uint32_t color = i == 0 ? 0xFF40D0FFu : 0xFFFFFFFFu;
        ui_draw_text(screen, lines[i], (SCREEN_W - ui_text_width(lines[i])) / 2, y, color);
    }
    for (int i = 0; i < n; i++) {
        UiRect b = button_rect(i, n);
        ui_panel(screen, b, i == at ? &UI_BUTTON_LIT : &UI_BUTTON);
        if (i == at) ui_frame(screen, b, UI_TEAL);
        ui_draw_text(screen, choices[i], b.x + (b.w - ui_text_width(choices[i])) / 2, b.y + (b.h - UI_FONT_H) / 2,
                     i == at ? UI_YELLOW : UI_WHITE);
    }
    const uint32_t *const screens[3] = {screen, blank, screen};
    display_frame_rgb32(screens, NULL, SCREEN_W, SCREEN_H, 1);
}

static int button_at(int x, int y, int n) {
    for (int i = 0; i < n; i++) {
        UiRect b = button_rect(i, n);
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

int game_build_choose(const char *const *text, int count, const char *const *choices, int n, int cancel) {
    if (n > 4) n = 4;
    char lines[16][160];
    const char *shown[16];
    int k = 0, max = SDL_min(16, (button_rect(0, n).y - 4) / TEXT_PITCH);
    for (int i = 0; i < count && k < max; i++) {
        int got = wrap(text[i], &lines[k], max - k, SCREEN_W - 24);
        for (int j = 0; j < got; j++) shown[k + j] = lines[k + j];
        k += got;
    }
    uint32_t held = ~0u;
    int at = 0, chosen = -2;
    tapped = 0;
    tap_since = SDL_GetTicksNS() + TAP_DELAY_MS * SDL_NS_PER_MS;
    while (chosen == -2) {
        if (!pump(NULL)) break;
        controls_poll_vita();
        uint32_t keys = controls_read(), pressed = keys & ~held;
        held = keys;
        if (tapped) {
            tapped = 0;
            int hit = button_at(tap_x, tap_y, n);
            if (hit >= 0) at = chosen = hit;
        }
        if (chosen != -2) break;
        if (pressed & KEY_UP) at = (at + n - 1) % n;
        if (pressed & KEY_DOWN) at = (at + 1) % n;
        if ((pressed & (KEY_A | KEY_START)) || (cancel < 0 && (pressed & KEY_B))) chosen = at;
        else if ((pressed & KEY_B) && cancel >= 0) chosen = cancel;
        show_choices(shown, k, choices, n, at);
        SDL_Delay(16);
    }
    tap_since = ~(Uint64)0;
    return chosen;
}

int game_build_prepare(const char *rom_arg) {
    char rom_path[1024] = "";
    SDL_CreateDirectory(rt_data_dir());

    if (rom_arg && *rom_arg) {
        snprintf(rom_path, sizeof rom_path, "%s", rom_arg);
    } else {
        static const char *const candidates[] = {"CT.nds", "ct.nds", "rom/CT.nds", "rom/ct.nds"};
        for (size_t i = 0; i < SDL_arraysize(candidates); i++) {
            char cand[1024];
            data_path(cand, sizeof cand, candidates[i]);
            SDL_IOStream *probe = SDL_IOFromFile(cand, "rb");
            if (probe) {
                SDL_CloseIO(probe);
                snprintf(rom_path, sizeof rom_path, "%s", cand);
                break;
            }
        }
    }

    if (!rom_path[0]) {
        rt_log("vita rom: not found in %s", rt_data_dir());
        const char *lines[] = {
            "Chrono Trigger DS ROM not found",
            "",
            "Place your European dump (YQUP) at:",
            "ux0:data/eggoftime/CT.nds",
            "(or ux0:data/eggoftime/rom/CT.nds)",
            "Press any button to exit."
        };
        wait_key(lines, 6);
        return 0;
    }

    const char *loading_lines[] = {"Egg of Time", "", "Loading ROM (16 MiB cache)...", rom_path};
    pump(NULL);
    show(loading_lines, 4);

    if (!rt_load_rom(rom_path)) {
        const char *err = rt_rom_last_error();
        rt_log("vita rom: failed loading %s (%s)", rom_path, err);
        char path_line[160], err_line[160];
        snprintf(path_line, sizeof path_line, "File: %.140s", rom_path);
        snprintf(err_line, sizeof err_line, "Reason: %.140s", err);
        const char *lines[] = {
            "Failed to load Chrono Trigger DS ROM",
            "",
            path_line,
            err_line,
            "",
            "Press any button to exit."
        };
        wait_key(lines, 6);
        return 0;
    }
    vita_prof_mark_boot("rom_load");
    vita_prof_log_memory("post_rom");

    const char *verify_env = SDL_getenv("EGG_VERIFY_ROM_SHA1");
    int full_sha1 = verify_env && SDL_atoi(verify_env) != 0;
    int rom_ok = 0;
    char rom_sha[41] = "", got_sha[96] = "", exp_sha[96] = "", got_code[64] = "";

    if (full_sha1) {
        const char *verify_lines[] = {"Egg of Time", "", "Verifying ROM (SHA-1)...", rom_path};
        pump(NULL);
        show(verify_lines, 4);
        sha1_stream_rom(rt_rom.size, rom_sha);
        rom_ok = strcmp(rom_sha, ROM_SHA1_EU) == 0 && strcmp(rt_rom.code, "YQUP") == 0;
        snprintf(got_sha, sizeof got_sha, "Got SHA-1: %s", rom_sha);
        snprintf(exp_sha, sizeof exp_sha, "Expected:  %s", ROM_SHA1_EU);
    } else {
        uint16_t crc = 0xFFFFu;
        for (size_t i = 0; i < 0x15Eu; i++) {
            crc ^= rt_rom.hdr[i];
            for (int b = 0; b < 8; b++) crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0xA001u) : (uint16_t)(crc >> 1);
        }
        uint16_t hdr_crc = (uint16_t)rt_rom.hdr[0x15E] | ((uint16_t)rt_rom.hdr[0x15F] << 8);
        rom_ok = rt_rom.size == 134217728u && strcmp(rt_rom.code, "YQUP") == 0 && crc == hdr_crc;
        snprintf(got_sha, sizeof got_sha, "Size: %lu B, CRC16: %04X (hdr %04X)",
                 (unsigned long)rt_rom.size, crc, hdr_crc);
        snprintf(exp_sha, sizeof exp_sha, "Expected: 134217728 B, YQUP, matching CRC");
        if (rom_ok) rt_log("vita rom: fast-verified (YQUP, 128 MiB, crc16=%04X)", crc);
    }
    vita_prof_mark_boot("rom_verify");

    if (!rom_ok) {
        snprintf(got_code, sizeof got_code, "Game code: %s (expected YQUP)", rt_rom.code);
        rt_log("vita rom mismatch: %s, %s", got_code, got_sha);
        const char *lines[] = {
            "Unsupported Chrono Trigger DS ROM",
            "",
            got_code,
            got_sha,
            exp_sha,
            "Press any button to exit."
        };
        wait_key(lines, 6);
        return 0;
    }

    const char *error = NULL;
    if (!rt_game_load(NULL, &error)) {
        rt_log("vita link error: %s", error ? error : "unknown");
        const char *lines[] = {
            "Cannot link game code",
            "",
            error ? error : "Unknown error",
            "",
            "Press any button to exit."
        };
        wait_key(lines, 5);
        return 0;
    }
    vita_prof_mark_boot("static_link");
    vita_prof_log_memory("post_link");
    return 1;
}
