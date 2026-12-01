#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Port extra: per-team colours. The original has two uniform sets (its own colours
 * 0x10..0x15, and a green remap to 0x1c..0x21 via DS:994c). With the true-colour
 * framebuffer every team instead gets exact jersey colours: a palette per team
 * (the current palette with the jersey shades 0x10..0x15 replaced), used to resolve
 * that team's sprites, and its colour for the scoreboards and panels. */

extern bool g_opt_team_colors;  /* default true; --original-colors turns it off */

#define TEAM_COLOR_FIRST 0x10   /* jersey colours in the sprites */
#define TEAM_COLOR_COUNT 6

/* Choose both sides' colours (team 1 wears its alternate if they clash) and build their
 * sprite palettes from the current g_fb.palette. Call after the palette is set. */
void team_colors_apply(int team0, int team1, uint32_t pal0[256], uint32_t pal1[256]);

/* The colour side 0/1 wears (after the clash rule), shade 0 (dark) .. 5 (light), as 0x00RRGGBB.
 * Valid after team_colors_apply, or after team_colors_choose. */
uint32_t team_side_color(int side, int shade);
void team_colors_choose(int team0, int team1);

/* Side 0/1's sprite palette for a close-up view: the current g_fb.palette with its jersey
 * ramp at `first`..`first`+5 (0x10 in the shot cam, 0x16 in the fight view) replaced by
 * that side's shades. Uses the sides chosen by team_colors_apply / team_colors_choose. */
void team_colors_palette(int side, int first, uint32_t pal[256]);

/* Black or white, whichever reads better on `bg`. */
uint32_t team_text_color(uint32_t bg);
