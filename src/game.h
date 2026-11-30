#pragma once
#include <stdbool.h>

/* Simulation runs at a fixed rate (the original game's tick, once it is
 * recovered from FACEOFF.EXE). Rendering runs as fast as the display allows
 * and interpolates between the last two simulation states with `alpha`. */

#define GAME_TICK_HZ 18.2065 /* PLACEHOLDER: default PIT rate; replace with the game's real tick */

bool game_init(const char *data_dir); /* data_dir ends with a path separator */
void game_shutdown(void);
void game_tick(void);              /* advance one fixed simulation step */
void game_render(double alpha);    /* alpha in [0,1): fraction of the way to the next tick */
