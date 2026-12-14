/* PlayStation Vita viewport geometry (screen_fit.c): fits aspect ratios inside 960x544
 * (reserving 2 px top/bottom for exact 16:9 -> 960x540 at (0, 2)) and unprojects touch coordinates. */
#ifndef EGG_SCREEN_FIT_H
#define EGG_SCREEN_FIT_H

#include <stdbool.h>
#include <SDL3/SDL_rect.h>

SDL_FRect vita_fit(float aspect);
bool vita_unproject(SDL_FRect dst, SDL_FRect src, float x, float y, float *source_x, float *source_y);

#endif
