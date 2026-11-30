/* Placeholder game: a test rink with a bouncing puck.
 * It exists to exercise the frame pipeline (widescreen framebuffer,
 * fixed tick + interpolated rendering) until real game code replaces it. */
#include "game.h"
#include "video.h"

enum { C_BLACK, C_ICE, C_BOARD, C_RED, C_BLUE, C_PUCK, C_CROWD };

typedef struct { double x, y, vx, vy; } Puck;
static Puck s_prev, s_cur;

void game_init(void) {
  vid_set_vga_color(C_BLACK, 0, 0, 0);
  vid_set_vga_color(C_ICE, 56, 60, 63);
  vid_set_vga_color(C_BOARD, 50, 40, 20);
  vid_set_vga_color(C_RED, 50, 5, 5);
  vid_set_vga_color(C_BLUE, 5, 10, 50);
  vid_set_vga_color(C_PUCK, 4, 4, 4);
  vid_set_vga_color(C_CROWD, 14, 12, 18);
  s_cur = (Puck){ 160, 100, 6.0, 4.0 };
  s_prev = s_cur;
}

/* Rink in original 320x200 space. */
#define RINK_X0 16
#define RINK_Y0 24
#define RINK_X1 304
#define RINK_Y1 184

void game_tick(void) {
  s_prev = s_cur;
  s_cur.x += s_cur.vx;
  s_cur.y += s_cur.vy;
  if (s_cur.x < RINK_X0 + 2 || s_cur.x > RINK_X1 - 6) s_cur.vx = -s_cur.vx;
  if (s_cur.y < RINK_Y0 + 2 || s_cur.y > RINK_Y1 - 6) s_cur.vy = -s_cur.vy;
}

void game_render(double alpha) {
  const int ox = VID_ORIGIN_X();
  vid_clear(C_CROWD); /* widescreen margins show "crowd" */
  vid_fill_rect(ox + RINK_X0 - 3, RINK_Y0 - 3, RINK_X1 - RINK_X0 + 6, RINK_Y1 - RINK_Y0 + 6, C_BOARD);
  vid_fill_rect(ox + RINK_X0, RINK_Y0, RINK_X1 - RINK_X0, RINK_Y1 - RINK_Y0, C_ICE);
  vid_fill_rect(ox + 159, RINK_Y0, 2, RINK_Y1 - RINK_Y0, C_RED);
  vid_fill_rect(ox + 110, RINK_Y0, 3, RINK_Y1 - RINK_Y0, C_BLUE);
  vid_fill_rect(ox + 207, RINK_Y0, 3, RINK_Y1 - RINK_Y0, C_BLUE);

  double x = s_prev.x + (s_cur.x - s_prev.x) * alpha;
  double y = s_prev.y + (s_cur.y - s_prev.y) * alpha;
  vid_fill_rect(ox + (int)x, (int)y, 4, 3, C_PUCK);
}
