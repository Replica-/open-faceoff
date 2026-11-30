#pragma once
#include <stdint.h>

/* Port extra: per-team jersey colours. The original has two uniform sets (its own colours
 * 0x10..0x15, and a green remap to 0x1c..0x21 via DS:994c). Here every team gets its own
 * colour ramp in palette slots the game never uses (0xc0..0xc5 team 0, 0xc8..0xcd team 1),
 * and a remap LUT per team sends the jersey colours 0x10..0x15 there. */

#include <stdbool.h>

extern bool g_opt_team_colors;  /* default true; --original-colors turns it off */

#define TEAM_COLOR_FIRST 0x10   /* jersey colours in the sprites */
#define TEAM_COLOR_COUNT 6

/* Write both teams' ramps into g_fb.palette (call after the rink palette is applied)
 * and fill the remap tables. If the colours clash, team 1 wears its alternate. */
void team_colors_apply(int team0, int team1, uint8_t lut0[256], uint8_t lut1[256]);
