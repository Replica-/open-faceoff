#include "team_colors.h"

#include "video.h"

bool g_opt_team_colors = true;

typedef struct { uint8_t r, g, b; } Rgb;
typedef struct { Rgb home, away; } TeamColors;

/* GTEAMS.BIN order: West Div 1, West Div 2, East Div 1, East Div 2. */
static const TeamColors k_colors[20] = {
  { { 0xf0, 0xb8, 0x10 }, { 0x20, 0x20, 0x24 } }, /* Vancouver   gold / black */
  { { 0x1e, 0x4f, 0xc8 }, { 0xf0, 0x7a, 0x10 } }, /* Edmonton    blue / orange */
  { { 0xd0, 0x18, 0x18 }, { 0xf0, 0xc0, 0x30 } }, /* Calgary     red / gold */
  { { 0x1a, 0x3a, 0x9a }, { 0xe8, 0xe8, 0xe8 } }, /* Winnipeg    blue / white */
  { { 0x48, 0x48, 0x50 }, { 0xb0, 0xb0, 0xc0 } }, /* L.A.        black / silver */
  { { 0x20, 0x50, 0xd0 }, { 0xf0, 0xc8, 0x20 } }, /* St Louis    blue / gold */
  { { 0xc8, 0x10, 0x20 }, { 0x20, 0x20, 0x24 } }, /* Chicago     red / black */
  { { 0x10, 0x80, 0x40 }, { 0xf0, 0xc8, 0x30 } }, /* Minnesota   green / gold */
  { { 0xd8, 0x10, 0x10 }, { 0xe8, 0xe8, 0xe8 } }, /* Detroit     red / white */
  { { 0x10, 0x3c, 0xa8 }, { 0xe8, 0xe8, 0xe8 } }, /* Toronto     blue / white */
  { { 0xf0, 0x60, 0x10 }, { 0x20, 0x20, 0x24 } }, /* Philly      orange / black */
  { { 0x18, 0x28, 0x80 }, { 0xc8, 0x18, 0x28 } }, /* Washington  navy / red */
  { { 0x10, 0x48, 0xc0 }, { 0xc8, 0x18, 0x28 } }, /* New York    blue / red */
  { { 0xe8, 0xb0, 0x10 }, { 0x20, 0x20, 0x24 } }, /* Pittsburgh  gold / black */
  { { 0xc0, 0x10, 0x20 }, { 0x10, 0x70, 0x30 } }, /* New Jersey  red / green */
  { { 0x50, 0x90, 0xe8 }, { 0xe8, 0xe8, 0xe8 } }, /* Quebec      light blue / white */
  { { 0xb8, 0x10, 0x20 }, { 0x18, 0x30, 0x90 } }, /* Montreal    red / blue */
  { { 0x18, 0x40, 0xb0 }, { 0xf0, 0xc0, 0x20 } }, /* Buffalo     blue / gold */
  { { 0xf0, 0xc0, 0x10 }, { 0x20, 0x20, 0x24 } }, /* Boston      gold / black */
  { { 0x10, 0x78, 0x30 }, { 0x10, 0x30, 0x90 } }, /* Hartford    green / blue */
};

static int dist2(Rgb a, Rgb b) {
  int dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
  return dr * dr + dg * dg + db * db;
}

/* The original jersey ramp 0x10..0x15 goes 0x51..0xf3 in brightness. */
static const int k_ramp[TEAM_COLOR_COUNT] = { 0x51, 0x71, 0xa2, 0xc3, 0xd3, 0xf3 };

static void write_ramp(int first, Rgb c) {
  for (int k = 0; k < TEAM_COLOR_COUNT; k++) {
    int f = k_ramp[k];
    /* dark colours get a little lift so their folds stay visible */
    int r = (c.r * f) / 0xf3 + (0x18 * f) / 0xf3, g = (c.g * f) / 0xf3 + (0x18 * f) / 0xf3, b = (c.b * f) / 0xf3 + (0x18 * f) / 0xf3;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    g_fb.palette[first + k] = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
  }
}

static void build_lut(uint8_t lut[256], int first) {
  for (int i = 0; i < 256; i++) lut[i] = (uint8_t)i;
  for (int k = 0; k < TEAM_COLOR_COUNT; k++) lut[TEAM_COLOR_FIRST + k] = (uint8_t)(first + k);
}

void team_colors_apply(int team0, int team1, uint8_t lut0[256], uint8_t lut1[256]) {
  if (team0 < 0 || team0 >= 20) team0 = 0;
  if (team1 < 0 || team1 >= 20) team1 = 1;
  Rgb c0 = k_colors[team0].home, c1 = k_colors[team1].home;
  if (dist2(c0, c1) < 110 * 110) c1 = k_colors[team1].away;
  if (dist2(c0, c1) < 110 * 110) c1 = k_colors[team1].home; /* both clash: keep home */
  write_ramp(0xc0, c0);
  write_ramp(0xc8, c1);
  build_lut(lut0, 0xc0);
  build_lut(lut1, 0xc8);
}
