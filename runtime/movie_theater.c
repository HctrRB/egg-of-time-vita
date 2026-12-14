/* Native Nintendo DS cutscene wrappers and Extras Theater skip support (movie.h). */
#include <SDL3/SDL.h>

#include "dispatch.h"
#include "movie.h"
#include "rt.h"
#include "single_screen.h"

#define SKIPPED_FLAG GAME_ADDR(0x0207b3d0u, 0x0207b3f0u) /* set by the game's per-frame callbacks when the player skips */

static SDL_AtomicInt game_playing;
static uint32_t scene_keys_prev;
static int scene_touch_prev;

int movie_running(void) { return SDL_GetAtomicInt(&game_playing); }
void movie_reset(void) { SDL_SetAtomicInt(&game_playing, 0); }
void movie_theater_start(void) { scene_keys_prev = rt_keys, scene_touch_prev = rt_touch_down; }

RT_API void rt_movie_play(CPU *cpu);
void rt_movie_play(CPU *cpu) {
    SDL_SetAtomicInt(&game_playing, 1);
    rt_call_wrapped(cpu, "ov017", 0x02198d20u);
    SDL_SetAtomicInt(&game_playing, 0);
}

RT_API void rt_movie_play_scene(CPU *cpu);
void rt_movie_play_scene(CPU *cpu) {
    movie_theater_start();
    SDL_SetAtomicInt(&game_playing, 1);
    rt_call_wrapped(cpu, "ov017", 0x02198da0u);
    SDL_SetAtomicInt(&game_playing, 0);
}

/* ov017 0x0219a8a8, each frame of a movie played in Extras Theater. */
RT_API void rt_movie_theater_frame(CPU *cpu);
void rt_movie_theater_frame(CPU *cpu) {
    rt_call_wrapped(cpu, "ov017", 0x0219a8a8u);
    uint32_t skip = ss_movie_skip_keys(), keys = rt_keys, pressed = keys & ~scene_keys_prev;
    int touched = rt_touch_down && !scene_touch_prev;
    scene_keys_prev = keys, scene_touch_prev = rt_touch_down;
    if (R[0] || !skip || !(touched || (pressed & (skip | KEY_START)))) return;
    rt_w8(SKIPPED_FLAG, 1);
    R[0] = 1;
}
