/* PlayStation Vita viewport fit and inverse touch unprojection (screen_fit.h). */
#include "screen_fit.h"

#include <SDL3/SDL_stdinc.h>

SDL_FRect vita_fit(float aspect) {
    const float width = 960.0f, height = 540.0f;
    if (aspect <= 0.0f) aspect = 16.0f / 9.0f;
    float w = SDL_min(width, height * aspect);
    float h = w / aspect;
    return (SDL_FRect){(960.0f - w) * 0.5f, (544.0f - h) * 0.5f, w, h};
}

bool vita_unproject(SDL_FRect dst, SDL_FRect src, float x, float y, float *source_x, float *source_y) {
    if (dst.w <= 0 || dst.h <= 0 || x < dst.x || y < dst.y ||
        x >= dst.x + dst.w || y >= dst.y + dst.h) return false;
    *source_x = src.x + (x - dst.x) * src.w / dst.w;
    *source_y = src.y + (y - dst.y) * src.h / dst.h;
    return true;
}
