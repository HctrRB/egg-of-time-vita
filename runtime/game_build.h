/* PlayStation Vita ROM loader, verifier, and startup/resume choice UI (game_build.c). */
#pragma once

#include <stdint.h>

/* Loads and verifies the Chrono Trigger DS ROM from ux0:data/eggoftime/ and links static game code; 0 on failure. */
int game_build_prepare(const char *rom_arg);

/* Full-screen choice dialog controllable with PS Vita buttons or front touchscreen.
 * Returns the chosen index (0..n-1), cancel on B (if >= 0), or -1 on quit. */
int game_build_choose(const char *const *text, int count, const char *const *choices, int n, int cancel);
