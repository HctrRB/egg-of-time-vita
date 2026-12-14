/* PS Vita native controller mapping (controls.h): maps physical buttons and right analog stick directions
 * using SceCtrlData (SCE_CTRL_MODE_ANALOG). Persists mappings in ux0:data/eggoftime/controls.ini. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <psp2/ctrl.h>

#include "controls.h"
#include "rt.h"

#define STICK_LO 64
#define STICK_HI 192
#define CAPTURE_MS 5000

static const struct { const char *name, *ini; uint32_t ds; } actions[CTL_COUNT] = {
    [CTL_A] = {"A", "a", KEY_A},
    [CTL_B] = {"B", "b", KEY_B},
    [CTL_X] = {"X", "x", KEY_X},
    [CTL_Y] = {"Y", "y", KEY_Y},
    [CTL_L] = {"L", "l", KEY_L},
    [CTL_R] = {"R", "r", KEY_R},
    [CTL_START] = {"START", "start", KEY_START},
    [CTL_SELECT] = {"SELECT", "select", KEY_SELECT},
    [CTL_UP] = {"Up", "up", KEY_UP},
    [CTL_DOWN] = {"Down", "down", KEY_DOWN},
    [CTL_LEFT] = {"Left", "left", KEY_LEFT},
    [CTL_RIGHT] = {"Right", "right", KEY_RIGHT},
    [CTL_FAST_FORWARD] = {"Fast forward", "fastforward", 0},
    [CTL_SAVE_STATE] = {"Save state", "savestate", 0},
    [CTL_LOAD_STATE] = {"Load state", "loadstate", 0},
    [CTL_EXIT_GAME] = {"Exit game", "exitgame", 0},
};

/* Canonical controls.ini names plus legacy SDL gamepad names for seamless migration. */
static const struct { const char *ini, *legacy; } pad_names[CTL_PAD_COUNT] = {
    [CTL_PAD_CROSS] = {"cross", "south"},
    [CTL_PAD_CIRCLE] = {"circle", "east"},
    [CTL_PAD_SQUARE] = {"square", "west"},
    [CTL_PAD_TRIANGLE] = {"triangle", "north"},
    [CTL_PAD_L] = {"l", "leftshoulder"},
    [CTL_PAD_R] = {"r", "rightshoulder"},
    [CTL_PAD_START] = {"start", "start"},
    [CTL_PAD_SELECT] = {"select", "back"},
    [CTL_PAD_DPAD_UP] = {"dpadup", "dpup"},
    [CTL_PAD_DPAD_DOWN] = {"dpaddown", "dpdown"},
    [CTL_PAD_DPAD_LEFT] = {"dpadleft", "dpleft"},
    [CTL_PAD_DPAD_RIGHT] = {"dpadright", "dpright"},
    [CTL_PAD_RS_UP] = {"rstickup", NULL},
    [CTL_PAD_RS_DOWN] = {"rstickdown", NULL},
    [CTL_PAD_RS_LEFT] = {"rstickleft", NULL},
    [CTL_PAD_RS_RIGHT] = {"rstickright", NULL},
};

static const int defaults[CTL_COUNT] = {
    [CTL_A] = CTL_PAD_CIRCLE,
    [CTL_B] = CTL_PAD_CROSS,
    [CTL_X] = CTL_PAD_TRIANGLE,
    [CTL_Y] = CTL_PAD_SQUARE,
    [CTL_L] = CTL_PAD_L,
    [CTL_R] = CTL_PAD_R,
    [CTL_START] = CTL_PAD_START,
    [CTL_SELECT] = CTL_PAD_SELECT,
    [CTL_UP] = CTL_PAD_DPAD_UP,
    [CTL_DOWN] = CTL_PAD_DPAD_DOWN,
    [CTL_LEFT] = CTL_PAD_DPAD_LEFT,
    [CTL_RIGHT] = CTL_PAD_DPAD_RIGHT,
    [CTL_FAST_FORWARD] = CTL_PAD_NONE,
    [CTL_SAVE_STATE] = CTL_PAD_NONE,
    [CTL_LOAD_STATE] = CTL_PAD_NONE,
    [CTL_EXIT_GAME] = CTL_PAD_SELECT,
};

static int binds[CTL_COUNT];
static int capture_action = -1, capture_conflict = -1;
static uint32_t capture_prev_mask;
static Uint64 capture_until;
static char ini_path[1024];

static SceCtrlData vita_pad;
static uint32_t vita_held_mask;

/* ---- controls.ini ---- */

static const char *pad_ini_name(int pad) {
    if (pad >= 0 && pad < CTL_PAD_COUNT) return pad_names[pad].ini;
    return "none";
}

static int pad_from_ini(const char *val) {
    if (!strcmp(val, "none")) return CTL_PAD_NONE;
    for (int i = 0; i < CTL_PAD_COUNT; i++) {
        if (!strcmp(val, pad_names[i].ini)) return i;
        if (pad_names[i].legacy && !strcmp(val, pad_names[i].legacy)) return i;
    }
    /* Compatibility aliases for older SDL naming conventions. */
    if (!strcmp(val, "a")) return CTL_PAD_CROSS;
    if (!strcmp(val, "b")) return CTL_PAD_CIRCLE;
    if (!strcmp(val, "x")) return CTL_PAD_SQUARE;
    if (!strcmp(val, "y")) return CTL_PAD_TRIANGLE;
    return -2; /* unrecognized */
}

static void save(void) {
    FILE *f = fopen(ini_path, "w");
    if (!f) return;
    fprintf(f, "# Egg of Time PS Vita controls (System Settings > Controls)\n");
    for (int i = 0; i < CTL_COUNT; i++) fprintf(f, "pad.%s = %s\n", actions[i].ini, pad_ini_name(binds[i]));
    fclose(f);
}

static void load(void) {
    FILE *f = fopen(ini_path, "r");
    if (!f) return;
    char line[160], dev[4], act[16], val[64];
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, " %3[a-z].%15[a-z] = %63[^\r\n]", dev, act, val) != 3) continue;
        if (strcmp(dev, "pad") != 0) continue;
        for (size_t n = strlen(val); n && val[n - 1] == ' '; n--) val[n - 1] = 0;
        for (int i = 0; i < CTL_COUNT; i++) {
            if (strcmp(act, actions[i].ini) != 0) continue;
            int parsed = pad_from_ini(val);
            if (parsed >= CTL_PAD_NONE) binds[i] = parsed;
        }
    }
    fclose(f);
}

/* ---- polling & capture ---- */

static uint32_t sample_vita_mask(const SceCtrlData *p) {
    uint32_t btn = p->buttons;
    uint32_t m = 0;
    if (btn & SCE_CTRL_CROSS) m |= 1u << CTL_PAD_CROSS;
    if (btn & SCE_CTRL_CIRCLE) m |= 1u << CTL_PAD_CIRCLE;
    if (btn & SCE_CTRL_SQUARE) m |= 1u << CTL_PAD_SQUARE;
    if (btn & SCE_CTRL_TRIANGLE) m |= 1u << CTL_PAD_TRIANGLE;
    if (btn & (SCE_CTRL_LTRIGGER | SCE_CTRL_L1)) m |= 1u << CTL_PAD_L;
    if (btn & (SCE_CTRL_RTRIGGER | SCE_CTRL_R1)) m |= 1u << CTL_PAD_R;
    if (btn & SCE_CTRL_START) m |= 1u << CTL_PAD_START;
    if (btn & SCE_CTRL_SELECT) m |= 1u << CTL_PAD_SELECT;
    if (btn & SCE_CTRL_UP) m |= 1u << CTL_PAD_DPAD_UP;
    if (btn & SCE_CTRL_DOWN) m |= 1u << CTL_PAD_DPAD_DOWN;
    if (btn & SCE_CTRL_LEFT) m |= 1u << CTL_PAD_DPAD_LEFT;
    if (btn & SCE_CTRL_RIGHT) m |= 1u << CTL_PAD_DPAD_RIGHT;
    if (p->ry < STICK_LO) m |= 1u << CTL_PAD_RS_UP;
    if (p->ry > STICK_HI) m |= 1u << CTL_PAD_RS_DOWN;
    if (p->rx < STICK_LO) m |= 1u << CTL_PAD_RS_LEFT;
    if (p->rx > STICK_HI) m |= 1u << CTL_PAD_RS_RIGHT;
    return m;
}

static int is_optional_slot(int a) {
    return a == CTL_FAST_FORWARD || a == CTL_SAVE_STATE || a == CTL_LOAD_STATE;
}

static int bind_pad(int a, int b) {
    for (int i = 0; i < CTL_COUNT; i++) {
        if (i == a || i == CTL_EXIT_GAME || a == CTL_EXIT_GAME || binds[i] != b) continue;
        if (!is_optional_slot(i) && is_optional_slot(a) && binds[a] == CTL_PAD_NONE) {
            capture_conflict = i;
            return 0;
        }
        binds[i] = is_optional_slot(i) ? CTL_PAD_NONE : binds[a];
    }
    binds[a] = b;
    return 1;
}

static int pick_captured_input(uint32_t newly) {
    /* Digital buttons take precedence if pressed together with stick drift. */
    for (int i = 0; i < CTL_PAD_RS_UP; i++) {
        if (newly & (1u << i)) return i;
    }
    /* Right analog stick: pick dominant axis when deflected diagonally. */
    uint32_t rs_mask = newly & ((1u << CTL_PAD_RS_UP) | (1u << CTL_PAD_RS_DOWN) |
                                (1u << CTL_PAD_RS_LEFT) | (1u << CTL_PAD_RS_RIGHT));
    if (!rs_mask) return CTL_PAD_NONE;
    int dx = abs((int)vita_pad.rx - 128);
    int dy = abs((int)vita_pad.ry - 128);
    if (dx >= dy) {
        if (rs_mask & (1u << CTL_PAD_RS_LEFT)) return CTL_PAD_RS_LEFT;
        if (rs_mask & (1u << CTL_PAD_RS_RIGHT)) return CTL_PAD_RS_RIGHT;
    }
    if (rs_mask & (1u << CTL_PAD_RS_UP)) return CTL_PAD_RS_UP;
    if (rs_mask & (1u << CTL_PAD_RS_DOWN)) return CTL_PAD_RS_DOWN;
    if (rs_mask & (1u << CTL_PAD_RS_LEFT)) return CTL_PAD_RS_LEFT;
    if (rs_mask & (1u << CTL_PAD_RS_RIGHT)) return CTL_PAD_RS_RIGHT;
    return CTL_PAD_NONE;
}

void controls_poll_vita(void) {
    int rc = sceCtrlPeekBufferPositive(0, &vita_pad, 1);
    if (rc < 0) {
        memset(&vita_pad, 0, sizeof vita_pad);
        vita_pad.lx = 128;
        vita_pad.ly = 128;
        vita_pad.rx = 128;
        vita_pad.ry = 128;
    }
    vita_held_mask = sample_vita_mask(&vita_pad);
    if (capture_action >= 0) {
        if (SDL_GetTicks() >= capture_until) {
            capture_action = -1;
            return;
        }
        uint32_t newly = vita_held_mask & ~capture_prev_mask;
        capture_prev_mask = vita_held_mask;
        int picked = pick_captured_input(newly);
        if (picked != CTL_PAD_NONE && bind_pad(capture_action, picked)) {
            capture_action = -1;
            capture_conflict = -1;
            save();
        }
    }
}

void controls_init(void) {
    snprintf(ini_path, sizeof ini_path, "%scontrols.ini", rt_data_dir());
    memcpy(binds, defaults, sizeof binds);
    load();
    int rc = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    if (rc < 0) rt_log("vita ctrl: sceCtrlSetSamplingMode failed (0x%08x)", (unsigned)rc);
    controls_poll_vita();
}

void controls_reset(void) {
    memcpy(binds, defaults, sizeof binds);
    save();
}

int controls_held(int action) {
    int b = binds[action];
    if (b < 0 || b >= CTL_PAD_COUNT) return 0;
    return (vita_held_mask & (1u << b)) != 0;
}

uint32_t controls_read(void) {
    uint32_t keys = 0;
    for (int i = 0; i < CTL_COUNT; i++) {
        if (actions[i].ds && controls_held(i)) keys |= actions[i].ds;
    }
    if (vita_pad.lx < STICK_LO) keys |= KEY_LEFT;
    if (vita_pad.lx > STICK_HI) keys |= KEY_RIGHT;
    if (vita_pad.ly < STICK_LO) keys |= KEY_UP;
    if (vita_pad.ly > STICK_HI) keys |= KEY_DOWN;
    if ((keys & (KEY_LEFT | KEY_RIGHT)) == (KEY_LEFT | KEY_RIGHT)) keys &= ~(KEY_LEFT | KEY_RIGHT);
    if ((keys & (KEY_UP | KEY_DOWN)) == (KEY_UP | KEY_DOWN)) keys &= ~(KEY_UP | KEY_DOWN);
    return keys;
}

/* ---- labels ---- */

const char *controls_name(int action) { return actions[action].name; }

const char *controls_pad_label(int action) {
    static char buf[16];
    if (binds[action] == CTL_PAD_NONE) return "-";
    snprintf(buf, sizeof buf, "{PAD:%d}", binds[action]);
    return buf;
}

int controls_pad_input(int action) { return binds[action]; }

int controls_pad_default(int action) { return defaults[action]; }

/* ---- rebinding ---- */

void controls_capture_start(int action) {
    capture_action = action;
    capture_conflict = -1;
    capture_prev_mask = vita_held_mask;
    capture_until = SDL_GetTicks() + CAPTURE_MS;
}

void controls_capture_cancel(void) { capture_action = -1; }

int controls_capturing(void) {
    if (capture_action >= 0 && SDL_GetTicks() >= capture_until) capture_action = -1;
    return capture_action >= 0;
}

const char *controls_capture_conflict(void) { return capture_conflict >= 0 ? actions[capture_conflict].name : NULL; }
