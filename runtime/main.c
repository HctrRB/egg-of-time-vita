/* PlayStation Vita host entry point: SceGxm presentation, native touch/controller input,
 * and ARM9 game thread management. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/touch.h>

#include "auto_battle.h"
#include "battle_list.h"
#include "battle_ui.h"
#include "controls.h"
#include "display.h"
#include "game_build.h"
#include "game_list.h"
#include "movie.h"
#include "resume.h"
#include "rt.h"
#include "single_screen.h"
#include "sound.h"
#include "steam_text.h"
#include "system_menu.h"
#include "touch_menu.h"
#include "ui_text.h"
#include "video.h"
#include "vita_gxm.h"
#include "vita_prof.h"

unsigned int sceUserMainThreadStackSize = 2 * 1024 * 1024;
unsigned int _newlib_heap_size_user = 96 * 1024 * 1024;

static SDL_AtomicInt game_finished;
static SDL_AtomicInt game_fatal;
static SDL_AtomicInt vita_resumed;
static SceUID main_thid = -1;

static _Noreturn void vita_exit_clean(int code) {
    rt_stop_game(1000);
    card_flush_now();
    spu_shutdown();
    video_shutdown_vita();
    vita_gxm_shutdown();
    rt_rom_close();
    vita_prof_flush();
    SDL_Quit();
    sceKernelExitProcess(code);
    for (;;) {}
}

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_INFO, fmt, ap);
    va_end(ap);
}

static char install_dir[1024], data_dir[1024];

static void find_dirs(void) {
    snprintf(install_dir, sizeof install_dir, "app0:/");
    snprintf(data_dir, sizeof data_dir, "ux0:data/eggoftime/");
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/eggoftime", 0777);
    SDL_CreateDirectory(data_dir);
    char path[1100];
    snprintf(path, sizeof path, "%segg_env.txt", data_dir);
    char *text = SDL_LoadFile(path, NULL);
    for (char *line = text, *next; line && *line; line = next) {
        next = line + strcspn(line, "\r\n");
        if (*next) *next++ = 0;
        while (*next == '\r' || *next == '\n') next++;
        char *eq = strchr(line, '=');
        if (eq && line[0] != '#') {
            *eq = 0;
            SDL_setenv_unsafe(line, eq + 1, 1);
            SDL_SetEnvironmentVariable(SDL_GetEnvironment(), line, eq + 1, true);
        }
    }
    SDL_free(text);
}

const char *rt_install_dir(void) {
    if (!install_dir[0]) find_dirs();
    return install_dir;
}

const char *rt_data_dir(void) {
    if (!install_dir[0]) find_dirs();
    return data_dir;
}

static FILE *log_file;
static SDL_LogOutputFunction default_log_output;
static void *default_log_userdata;

static void SDLCALL log_output(void *userdata, int category, SDL_LogPriority priority, const char *message) {
    (void)userdata;
    default_log_output(default_log_userdata, category, priority, message);
    static const char *const prefix[SDL_LOG_PRIORITY_COUNT] = {
        [SDL_LOG_PRIORITY_TRACE] = "TRACE: ", [SDL_LOG_PRIORITY_VERBOSE] = "VERBOSE: ", [SDL_LOG_PRIORITY_DEBUG] = "DEBUG: ",
        [SDL_LOG_PRIORITY_WARN] = "WARN: ", [SDL_LOG_PRIORITY_ERROR] = "ERROR: ", [SDL_LOG_PRIORITY_CRITICAL] = "CRITICAL: ",
    };
    char line[512];
    snprintf(line, sizeof line, "%s%s\n",
             priority > 0 && priority < SDL_LOG_PRIORITY_COUNT && prefix[priority] ? prefix[priority] : "", message);
    vita_prof_log_async(line, priority >= SDL_LOG_PRIORITY_ERROR);
}

static void open_log(void) {
    char path[1100];
    snprintf(path, sizeof path, "%seggoftime.log", rt_data_dir());
    log_file = fopen(path, "w");
    if (log_file) {
        vita_prof_set_app_log(log_file);
        if (!default_log_output) SDL_GetLogOutputFunction(&default_log_output, &default_log_userdata);
        SDL_SetLogOutputFunction(log_output, NULL);
    } else {
        rt_log("cannot write %s", path);
    }
    rt_log("data folder: %s", rt_data_dir());
}

_Noreturn void rt_fatal(CPU *cpu, const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "fatal: %s", msg);
    if (cpu) {
        for (int i = 0; i < 16; i += 4) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "  r%-2d=%08x r%-2d=%08x r%-2d=%08x r%-2d=%08x", i, cpu->r[i],
                         i + 1, cpu->r[i + 1], i + 2, cpu->r[i + 2], i + 3, cpu->r[i + 3]);
        }
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "  call depth %u, innermost return 0x%08x", cpu->ret_depth,
                     cpu->ret_depth ? cpu->ret_stack[cpu->ret_depth - 1] : 0);
        for (uint32_t i = 0; i < cpu->ret_depth; i++) {
            if (i == 12 && cpu->ret_depth > 24) i = cpu->ret_depth - 12;
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "  return %4u: 0x%08x", i, cpu->ret_stack[i]);
        }
    }
    const char *dump = getenv("EGG_DUMP_RAM");
    if (dump) {
        char path[1024];
        FILE *f = fopen(dump, "wb");
        if (f) { fwrite(rt_main_ram, 1, RT_MAIN_RAM_SIZE, f); fclose(f); }
        snprintf(path, sizeof path, "%s.itcm", dump);
        f = fopen(path, "wb");
        if (f) { fwrite(rt_itcm, 1, RT_ITCM_SIZE, f); fclose(f); }
    }
    fflush(stderr);
    vita_prof_flush();
    movie_reset();
    SDL_SetAtomicInt(&game_fatal, 1);
    SDL_SetAtomicInt(&game_finished, 1);
    if (main_thid <= 0 || sceKernelGetThreadId() == main_thid) {
        sceKernelExitProcess(1);
    } else {
        for (int i = 0; i < 30; i++) sceKernelDelayThread(50000);
        sceKernelExitProcess(1);
    }
    for (;;) sceKernelDelayThread(100000);
}

static int SDLCALL game_thread(void *arg) {
    (void)arg;
    int rc = sceKernelChangeThreadCpuAffinityMask(SCE_KERNEL_THREAD_ID_SELF, 0x10000);
    if (rc < 0) rt_log("vita: arm9 affinity failed (0x%08x)", (unsigned)rc);
    rc = sceKernelChangeThreadPriority(SCE_KERNEL_THREAD_ID_SELF, 72);
    if (rc < 0) rt_log("vita: arm9 priority failed (0x%08x)", (unsigned)rc);
    rt_threads_run(rt_boot);
    SDL_SetAtomicInt(&game_finished, 1);
    return 0;
}

static bool SDLCALL app_events(void *data, SDL_Event *e) {
    (void)data;
    if (e->type == SDL_EVENT_WILL_ENTER_BACKGROUND && !SDL_GetAtomicInt(&game_finished)) {
        resume_on_leave();
        rt_hold_game(1);
        spu_set_paused(1);
        vita_prof_flush();
        rt_log("background: game held");
    } else if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) {
        SDL_SetAtomicInt(&vita_resumed, 1);
        spu_set_paused(0);
        rt_hold_game(0);
        rt_log("foreground: game goes on");
    }
    return true;
}

int main(int argc, char **argv) {
    main_thid = sceKernelGetThreadId();
    open_log();
    {
        int rc = sceKernelChangeThreadCpuAffinityMask(SCE_KERNEL_THREAD_ID_SELF, 0x40000);
        if (rc < 0) rt_log("vita: main affinity failed (0x%08x)", (unsigned)rc);
        rc = sceKernelChangeThreadPriority(SCE_KERNEL_THREAD_ID_SELF, 68);
        if (rc < 0) rt_log("vita: main priority failed (0x%08x)", (unsigned)rc);
    }
    vita_prof_init(rt_data_dir());
    vita_prof_init_clocks();
    vita_prof_log_memory("boot_start");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_VITA_ENABLE_BACK_TOUCH, "0");

    if (!SDL_Init(SDL_INIT_EVENTS)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init: %s", SDL_GetError());
        vita_exit_clean(1);
    }
    SceTouchPanelInfo touch_panel;
    memset(&touch_panel, 0, sizeof touch_panel);
    int vita_touch_ready = (sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START) >= 0 &&
                            sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT, &touch_panel) >= 0);
    if (!vita_touch_ready) rt_log("vita: front touch init failed");

    vita_prof_mark_boot("sdl_init");
    if (!display_init()) vita_exit_clean(1);
    vita_prof_mark_boot("display_init");
    vita_prof_log_memory("post_display");

    {
        const char *diag = SDL_getenv("EGG_VITA_DIAG");
        if (diag && strcmp(diag, "1") == 0) display_run_vita_diag();
    }

    controls_init();
    if (!game_build_prepare(argc > 1 ? argv[1] : NULL)) vita_exit_clean(1);
    st_init();
    spu_open_output();
    vita_prof_log_memory("post_audio");

    resume_init();
    if (!getenv("EGG_LOAD_STATE") && !resume_offer()) vita_exit_clean(1);

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, (void *)game_thread);
    SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "arm9");
    const char *arm9_env = SDL_getenv("EGG_VITA_ARM9_STACK_KB");
    int arm9_kb = arm9_env && *arm9_env ? SDL_atoi(arm9_env) : 8192;
    arm9_kb = SDL_clamp(arm9_kb, 256, 32768);
    Sint64 arm9_stack_bytes = (Sint64)arm9_kb * 1024;
    SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, arm9_stack_bytes);
    vita_prof_pool_set(VITA_POOL_ARM9_STACK, (uint64_t)arm9_stack_bytes);
    rt_log("vita arm9 stack budget: %d KiB", arm9_kb);

    SDL_Thread *t = SDL_CreateThreadWithProperties(props);
    SDL_DestroyProperties(props);
    if (!t) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateThread: %s", SDL_GetError());
        vita_exit_clean(1);
    }
    SDL_DetachThread(t);
    vita_prof_log_memory("post_arm9");
    SDL_AddEventWatch(app_events, NULL);

    const char *shots = getenv("EGG_SHOTS");
    Uint64 shot_every = getenv("EGG_SHOT_MS") ? (Uint64)atoi(getenv("EGG_SHOT_MS")) : 3000;
    Uint64 shot_at = SDL_GetTicks() + (getenv("EGG_SHOT_FROM") ? (Uint64)atoi(getenv("EGG_SHOT_FROM")) : shot_every);
    int shot_n = 0;
    if (getenv("EGG_STATE_SAVE_TO")) snprintf(rt_state_save_path, sizeof rt_state_save_path, "%s", getenv("EGG_STATE_SAVE_TO"));
    if (getenv("EGG_LOAD_STATE")) {
        snprintf(rt_state_load_path, sizeof rt_state_load_path, "%s", getenv("EGG_LOAD_STATE"));
        rt_state_request = RT_STATE_LOAD;
    }

    uint64_t shown_serial = 0;
    int running = 1;
    int log_fps = getenv("EGG_LOG_FPS") != NULL, presented = 0;
    Uint64 fps_at = SDL_GetTicks() + 1000, game_frames = rt_frame_count, drawn_from = 0;
    enum { EXIT_HOLD_MS = 3000, EXIT_MESSAGE_MS = 500 };
    Uint64 exit_since = 0;
    int save_held = 0, load_held = 0;
    enum { TAP_MS = 60, SKIP_HINT_MS = 2500, SKIP_TOUCH_MS = 100 };
    Uint64 tap_until = 0, skip_hint_until = 0, skip_touch_until = 0;
    enum { SECOND_FRAMES = 20, SECOND_TRIES = 6, HOLD_FRAMES = 10 };
    int bui_pressed = 0, bui_tap = 0, bui_tapped = 0, bui_wait = 0, bui_tries = 0, bui_bx = 0, bui_by = 0, bui_state = 0;
    int bui_once = 0, bui_cmd = -1, bui_cmd_wait = 0, bui_a_tries = 0;
    Uint64 bui_a_from = 0, bui_a_until = 0, bui_a_ms = 0;
    int bui_entry = -1, bui_on_list = 0;
    int bui_tx = 0, bui_ty = 0;
    uint64_t bui_release = 0, bui_touch_from = 0;
    Uint64 bui_touch_until = 0;
    float tap_wx = 0, tap_wy = 0;
    int vita_touch_down = 0;
    SDL_FingerID vita_touch_id = 0;
    float vita_tx = 0, vita_ty = 0;
    int first_frame_marked = 0;
    display_invalidate_all();

    while (running && !SDL_GetAtomicInt(&game_finished)) {
        if (SDL_CompareAndSwapAtomicInt(&vita_resumed, 1, 0)) {
            display_invalidate_all();
            vita_prof_log_memory("resume");
        }
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = 0;
        }

        controls_poll_vita();
        if (controls_held(CTL_EXIT_GAME)) {
            if (!exit_since) exit_since = SDL_GetTicks();
            Uint64 held = SDL_GetTicks() - exit_since;
            if (held >= EXIT_MESSAGE_MS) display_message(ui_text("Exiting..."), 100);
            if (held >= EXIT_HOLD_MS) running = 0;
        } else {
            exit_since = 0;
        }

        resume_tick();

        int save_now = controls_held(CTL_SAVE_STATE), load_now = controls_held(CTL_LOAD_STATE);
        if (!sysmenu_is_open()) {
            if (save_now && !save_held) rt_state_request = RT_STATE_SAVE;
            if (load_now && !load_held) {
                rt_state_load_path[0] = 0;
                rt_state_request = RT_STATE_LOAD;
            }
        }
        save_held = save_now;
        load_held = load_now;

        if (vita_touch_ready) {
            SceTouchData tdata = {0};
            if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &tdata, 1) > 0) {
                int found = 0;
                float span_x = (float)(touch_panel.maxAaX - touch_panel.minAaX);
                float span_y = (float)(touch_panel.maxAaY - touch_panel.minAaY);
                if (span_x <= 0.0f) span_x = 1920.0f;
                if (span_y <= 0.0f) span_y = 1088.0f;
                for (uint32_t i = 0; i < tdata.reportNum && i < SCE_TOUCH_MAX_REPORT; i++) {
                    float vx = SDL_clamp(((float)(tdata.report[i].x - touch_panel.minAaX) / span_x) * (float)VITA_SCREEN_W,
                                         0.0f, (float)VITA_SCREEN_W);
                    float vy = SDL_clamp(((float)(tdata.report[i].y - touch_panel.minAaY) / span_y) * (float)VITA_SCREEN_H,
                                         0.0f, (float)VITA_SCREEN_H);
                    if (!vita_touch_down) {
                        vita_prof_record_first_input();
                        vita_touch_down = 1;
                        vita_touch_id = (SDL_FingerID)tdata.report[i].id;
                        vita_tx = vx, vita_ty = vy;
                        Uint64 now_t = SDL_GetTicks();
                        if (!movie_running() || sysmenu_is_open()) {
                            tap_until = now_t + TAP_MS, tap_wx = vx, tap_wy = vy;
                        } else if (now_t < skip_hint_until) {
                            skip_touch_until = now_t + SKIP_TOUCH_MS, skip_hint_until = 0;
                            display_hint("", 0);
                        } else {
                            skip_hint_until = now_t + SKIP_HINT_MS;
                            display_hint(ui_text("Tap again to skip"), SKIP_HINT_MS);
                        }
                        found = 1;
                        break;
                    } else if ((SDL_FingerID)tdata.report[i].id == vita_touch_id) {
                        vita_tx = vx, vita_ty = vy;
                        found = 1;
                        break;
                    }
                }
                if (!found) vita_touch_down = 0;
            }
        }

        float mx = 0.0f, my = 0.0f;
        int in_movie = movie_running();
        if (!in_movie && skip_hint_until) {
            if (SDL_GetTicks() < skip_hint_until) display_hint("", 0);
            skip_hint_until = 0;
        }
        const int allow_touch = !in_movie || sysmenu_is_open();
        int down = allow_touch && SDL_GetTicks() < tap_until;
        if (down) mx = tap_wx, my = tap_wy;
        if (allow_touch && vita_touch_down) {
            down = 1;
            mx = vita_tx, my = vita_ty;
        }

        int tx_ = 0, ty_ = 0, touching = 0, tap_select = 0, tap_got = SS_TAP_NONE;
        static int finger_main_y;
        int battle_ui = display_battle_ui_shown() && !sysmenu_is_open(), bui_action = BUI_HIT_NONE;
        Uint64 now_ms = SDL_GetTicks();
        int menu_touch = sysmenu_is_open(), mlx = 0;
        float mly = 0;
        tmenu_finger(down && (!menu_touch || display_menu_point(mx, my, &mlx, &mly)), mlx, mly, now_ms);

        if (battle_ui && down) {
            int lit, bx, by;
            float row;
            int act = display_battle_tap(mx, my, &bx, &by, &lit, &row);
            if (!bui_pressed) {
                bui_tap = act == BUI_HIT_TOUCH || act == BUI_HIT_ENTRY || act == BUI_HIT_SWITCH;
                bui_tapped = bui_wait = bui_tries = 0, bui_touch_until = 0;
                bui_once = act == BUI_HIT_SWITCH;
                bui_cmd = act == BUI_HIT_COMMAND ? bx : -1;
                if (act == BUI_HIT_AUTO) auto_battle_toggle();
                if (act == BUI_HIT_COMMAND) bui_tap = 1, bui_state = display_battle_state();
                bui_on_list = act == BUI_HIT_ENTRY, bui_entry = bui_on_list ? bx : -1;
                if (act == BUI_HIT_TOUCH || act == BUI_HIT_SWITCH) bui_bx = bx, bui_by = by, bui_state = display_battle_state();
                if (act == BUI_HIT_TOUCH && bui_state == BUI_TARGETS && !lit) bui_once = 1;
            }
            if (battle_list_finger(1, bui_on_list, row, now_ms)) bui_tap = 0;
            else if (act == BUI_HIT_RUN || act == BUI_HIT_BACK) bui_action = act;
        } else if (battle_ui) {
            battle_list_finger(0, 0, 0, now_ms);
            if (bui_pressed && bui_tap && bui_entry >= 0) {
                battle_list_pick(bui_entry);
                bui_tap = 0;
            } else if (bui_pressed && bui_tap && bui_cmd >= 0) {
                battle_list_command(bui_cmd);
                bui_cmd_wait = 1, bui_a_tries = 0, bui_tap = 0;
            } else if (bui_pressed && bui_tap) {
                bui_tx = bui_bx, bui_ty = bui_by, bui_touch_until = now_ms + TAP_MS, bui_touch_from = shown_serial;
                bui_tap = 0, bui_tapped = 1;
            } else if (bui_tapped && now_ms >= bui_touch_until && shown_serial >= bui_touch_from + HOLD_FRAMES) {
                bui_wait = !bui_once, bui_release = shown_serial, bui_tapped = 0;
            } else if (bui_wait && shown_serial >= bui_release + SECOND_FRAMES) {
                if (display_battle_state() == bui_state && display_battle_lit_at(bui_bx, bui_by) && bui_tries++ < SECOND_TRIES)
                    bui_tx = bui_bx, bui_ty = bui_by, bui_touch_until = now_ms + TAP_MS, bui_touch_from = shown_serial, bui_tapped = 1;
                bui_wait = 0;
            }
        }
        if (battle_ui && bui_cmd_wait && battle_list_command_written())
            bui_cmd_wait = 0, bui_a_from = shown_serial, bui_a_until = now_ms + TAP_MS, bui_a_ms = 1;
        else if (battle_ui && bui_a_ms && now_ms >= bui_a_until && shown_serial >= bui_a_from + HOLD_FRAMES + SECOND_FRAMES) {
            if (display_battle_state() == bui_state && bui_a_tries++ < SECOND_TRIES)
                bui_a_from = shown_serial, bui_a_until = now_ms + TAP_MS;
            else bui_a_ms = 0;
        }
        if (!battle_ui) bui_cmd_wait = 0, bui_a_ms = 0;
        int lbx, lby;
        if (battle_ui && battle_list_touch(&lbx, &lby)) {
            bui_bx = bui_tx = lbx, bui_by = bui_ty = lby, bui_state = display_battle_state(), bui_tries = bui_wait = 0;
            bui_touch_until = now_ms + TAP_MS, bui_touch_from = shown_serial, bui_tapped = 1;
        }
        if (battle_ui && bui_touch_until && (now_ms < bui_touch_until || shown_serial < bui_touch_from + HOLD_FRAMES))
            touching = 1, tx_ = bui_tx, ty_ = bui_ty;
        bui_pressed = battle_ui && down;
        if (!battle_ui) bui_tap = bui_tapped = bui_wait = 0, bui_touch_until = 0;

        if (menu_touch) {
            /* handled by touch_menu.c */
        } else if (!battle_ui && down && display_touch(mx, my, &tx_, &ty_)) {
            touching = 1;
        } else if (!battle_ui && down && ss_main_alone() && !sysmenu_is_open() && display_screen_point(mx, my, 0, &tx_, &ty_)) {
            finger_main_y = ty_;
            tap_got = video_main_tap(tx_, ty_, &tx_, &ty_);
            touching = tap_got == SS_TAP_TOUCH, tap_select = tap_got == SS_TAP_MENU;
        }

        enum { DRAG_STEP = 14, PULSE_MS = 70, PULSE_GAP_MS = 650 };
        static int drag_on, drag_y, drag_pending;
        static Uint64 pulse_until, pulse_next;
        static uint32_t pulse_key;
        uint32_t tap_keys = tap_got == SS_TAP_KEYS ? (uint32_t)(uint16_t)tx_ : 0;
        if (tap_got != SS_TAP_DRAG) drag_on = 0;
        else if (!drag_on) drag_on = 1, drag_y = ty_;
        else {
            for (; ty_ - drag_y >= DRAG_STEP; drag_y += DRAG_STEP) drag_pending++;
            for (; drag_y - ty_ >= DRAG_STEP; drag_y -= DRAG_STEP) drag_pending--;
        }
        if (drag_pending && now_ms >= pulse_next) {
            pulse_key = drag_pending > 0 ? KEY_DOWN : KEY_UP;
            drag_pending += drag_pending > 0 ? -1 : 1;
            pulse_until = now_ms + PULSE_MS, pulse_next = now_ms + PULSE_GAP_MS;
        }
        if (now_ms < pulse_until) tap_keys |= pulse_key;

        enum { LIST_PULSE_MS = 170 };
        static int list_on, list_moved, list_bx, list_by, list_my, list_tx, list_ty, list_cur_seen = -1;
        static float list_off;
        static BuiScroll list_scroll;
        static Uint64 list_until;
        GlPlace lp = {0};
        int l_ready = gl_place(&lp), l_count = lp.count, l_top = lp.top, l_cur = lp.cur;
        float l_max = (float)SDL_max(l_count * GL_PITCH - lp.view, 0);
        if (!l_ready) {
            list_scroll = (BuiScroll){0}, list_cur_seen = -1;
        } else if (l_cur != list_cur_seen) {
            float a = (float)(l_cur * GL_PITCH), b = a + GL_PITCH;
            if (list_cur_seen < 0 || SDL_abs(l_cur - list_cur_seen) > 1) list_off = (float)(l_top * GL_PITCH);
            if (a < list_off) list_off = a;
            else if (b > list_off + lp.view) list_off = b - lp.view;
            list_cur_seen = l_cur;
        }
        if (tap_got == SS_TAP_LIST && !list_on) list_on = 1, list_moved = 0, list_bx = tx_, list_by = ty_, list_my = finger_main_y;
        if (list_on) {
            tap_got = SS_TAP_NONE, touching = 0, tap_select = 0;
            list_moved |= SDL_abs(finger_main_y - list_my) >= BUI_DRAG_START;
            if (l_ready) battle_ui_scroll(&list_scroll, &list_off, l_max, down, (float)finger_main_y, now_ms);
            if (!down) {
                int i = (list_my - lp.my0 + (int)list_off) / GL_PITCH;
                if (list_moved) {
                    /* drag */
                } else if (!l_ready) {
                    list_tx = list_bx, list_ty = list_by, list_until = now_ms + LIST_PULSE_MS;
                } else if (i == l_cur) {
                    list_tx = lp.touch_x, list_until = now_ms + LIST_PULSE_MS;
                    list_ty = lp.first_y + (l_cur - l_top) * GL_PITCH + GL_PITCH / 2;
                } else if (i >= 0 && i < l_count) {
                    gl_pick(i);
                }
                list_on = 0;
            }
        } else if (l_ready) {
            battle_ui_scroll(&list_scroll, &list_off, l_max, 0, 0, now_ms);
        }
        if (l_ready) list_off = SDL_clamp(list_off, 0.0f, l_max), gl_set_offset(list_off);
        if (gl_touch(&list_tx, &list_ty)) list_until = now_ms + LIST_PULSE_MS;
        if (now_ms < list_until) touching = 1, tx_ = list_tx, ty_ = list_ty;
        if (in_movie && SDL_GetTicks() < skip_touch_until) touching = 1, tx_ = SCREEN_W / 2, ty_ = SCREEN_H / 2;
        if (touching) rt_touch_x = tx_, rt_touch_y = ty_;
        rt_touch_down = touching;

        uint32_t bui_keys = bui_action == BUI_HIT_RUN ? (KEY_L | KEY_R) : bui_action == BUI_HIT_BACK ? KEY_B : 0;
        if (bui_a_ms && (now_ms < bui_a_until || shown_serial < bui_a_from + HOLD_FRAMES)) bui_keys |= KEY_A;
        if (down && ss_battle_results() && !sysmenu_is_open()) bui_keys |= KEY_A;
        uint32_t in_keys = controls_read() | (tap_select ? KEY_SELECT : 0) | tap_keys | bui_keys;
        static uint32_t menu_keys_prev;
        static int was_capturing;
        int capturing = controls_capturing();
        if (menu_touch && !capturing && !was_capturing && (in_keys & ~menu_keys_prev & (KEY_L | KEY_R)))
            tmenu_section_step(in_keys & KEY_L ? -1 : 1);
        menu_keys_prev = in_keys, was_capturing = capturing;
        rt_keys = sysmenu_input(in_keys);

        int ff = controls_held(CTL_FAST_FORWARD) || auto_battle_frame();
        rt_set_speed(ff ? 2 : 1);

        int cam_dx, cam_dy, cam_cut;
        uint64_t frame_t, serial = video_frame_serial(&cam_dx, &cam_dy, &cam_cut, &frame_t);
        int new_frame = serial != shown_serial;
        if (new_frame) {
            shown_serial = serial;
            if (!first_frame_marked) {
                first_frame_marked = 1;
                vita_prof_mark_boot("first_frame");
                vita_prof_log_memory("first_frame");
            }
        }
        int sys_open = sysmenu_is_open();
        static uint32_t last_sysmenu_gen;
        static int was_sys_open;
        static Uint64 tmenu_anim_until;
        int sys_dirty = 0;
        if (sys_open) {
            uint32_t g = sysmenu_visual_gen();
            if (!was_sys_open || g != last_sysmenu_gen || down) {
                sys_dirty = 1;
                last_sysmenu_gen = g;
                tmenu_anim_until = now_ms + 600u;
            } else if (now_ms < tmenu_anim_until) {
                sys_dirty = 1;
            }
            new_frame = sys_dirty;
        } else if (was_sys_open) {
            new_frame = 1;
        }
        was_sys_open = sys_open;

        char save_err[256];
        if (card_poll_save_error(save_err, sizeof save_err)) display_message(save_err, 4000);
        if (rt_ct_poll_extras_blocked()) {
            display_message(ui_text("Extras is temporarily disabled on PS Vita."), 3500);
            new_frame = 1;
        }
        display_set_frame_gen(shown_serial);
        if (__builtin_expect(vita_prof_active, 0)) {
            vita_prof_set_scene(sys_open ? "menu" : ss_vita_scene());
            vita_prof_tick(sceKernelGetProcessTimeWide());
        }
        int skip_present = !new_frame && !sys_dirty && !display_overlay_active() && !movie_running();
        if (shots && *shots) {
            Uint64 shot_now = SDL_GetTicks();
            if (shot_now >= shot_at) {
                shot_at = SDL_max(shot_at + shot_every, shot_now);
                char shot_path[256];
                snprintf(shot_path, sizeof shot_path, "%s/window_%04d.bmp", shots, ++shot_n);
                display_capture(shot_path);
                skip_present = 0;
            }
        }
        if (!skip_present) {
            VitaFrameView vita_view;
            video_acquire_frame_vita(&vita_view);
            display_frame_vita(&vita_view, new_frame);
            video_release_frame_vita();
            presented++;
        } else {
            video_wait_frame_vita(shown_serial, 16000u);
        }

        if (log_fps && SDL_GetTicks() >= fps_at) {
            rt_log("fps: window %d, drawn %llu, game %llu", presented, (unsigned long long)(shown_serial - drawn_from),
                   (unsigned long long)(rt_frame_count - game_frames));
            drawn_from = shown_serial, presented = 0, game_frames = rt_frame_count, fps_at += 1000;
        }
    }

    if (!SDL_GetAtomicInt(&game_finished)) resume_on_leave();
    rt_state_wait_written(3000);
    int stopped = SDL_GetAtomicInt(&game_finished) || rt_stop_game(1000);
    card_flush_now();
    spu_shutdown();
    video_shutdown_vita();
    vita_gxm_shutdown();
    rt_rom_close();
    vita_prof_flush();
    if (stopped) SDL_Quit();
    sceKernelExitProcess(SDL_GetAtomicInt(&game_fatal) ? 1 : 0);
    return 0;
}
