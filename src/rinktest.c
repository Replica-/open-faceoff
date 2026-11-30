/* Test scene on the real assets: the 848-pixel MAINRINK playfield with a
 * camera that follows the puck, plus an animated skater. It exercises asset
 * loading, sprite drawing, widescreen (more rink is visible) and interpolated
 * rendering until real game logic replaces it. */
#include "rinktest.h"

#include <SDL3/SDL.h>
#include <math.h>

#include "assets.h"
#include "video.h"

static Picture    s_rink;
static SpriteBank s_players;

typedef struct { double x, y, vx, vy; } Body;
static Body s_puck[2], s_skater[2]; /* [0] previous tick, [1] current */
static int  s_tick;

/* Rough ice limits in rink-picture coordinates. */
#define ICE_X0 40
#define ICE_X1 808
#define ICE_Y0 40
#define ICE_Y1 190

/* Banks hold east-facing frames only; west is drawn mirrored. */
static const char *k_skate_east[] = { "wea0", "wea1", "wea2", "wea3", "wea4", "wea5" };

bool rinktest_init(const char *data_dir) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%sMAINRINK.PMC", data_dir);
  if (!pic_load(&s_rink, path)) return false;
  SDL_snprintf(path, sizeof path, "%sPLAYERS.PMS", data_dir);
  if (!bank_load(&s_players, path)) return false;
  pic_apply_palette(&s_rink);
  SDL_Log("assets: MAINRINK %dx%d, PLAYERS %d sprites", s_rink.w, s_rink.h, s_players.count);

  s_puck[1] = (Body){ 424, 120, 9.0, 3.5 };
  s_skater[1] = (Body){ 300, 150, 6.0, 0 };
  s_puck[0] = s_puck[1];
  s_skater[0] = s_skater[1];
  return true;
}

void rinktest_shutdown(void) {
  pic_free(&s_rink);
  bank_free(&s_players);
}

void rinktest_tick(void) {
  s_tick++;
  s_puck[0] = s_puck[1];
  s_skater[0] = s_skater[1];

  Body *p = &s_puck[1];
  p->x += p->vx;
  p->y += p->vy;
  if (p->x < ICE_X0 || p->x > ICE_X1) { p->vx = -p->vx; p->x += 2 * p->vx; }
  if (p->y < ICE_Y0 || p->y > ICE_Y1) { p->vy = -p->vy; p->y += 2 * p->vy; }

  /* Skater chases the puck with limited acceleration, so he turns and stays near the camera. */
  Body *s = &s_skater[1];
  double dx = p->x - s->x, dy = p->y - s->y, d = sqrt(dx * dx + dy * dy);
  if (d > 1) { s->vx += 1.2 * dx / d; s->vy += 1.2 * dy / d; }
  double v = sqrt(s->vx * s->vx + s->vy * s->vy);
  if (v > 7.5) { s->vx *= 7.5 / v; s->vy *= 7.5 / v; }
  s->x += s->vx;
  s->y += s->vy;
}

static double lerp(double a, double b, double t) { return a + (b - a) * t; }

void rinktest_render(double alpha) {
  double px = lerp(s_puck[0].x, s_puck[1].x, alpha), py = lerp(s_puck[0].y, s_puck[1].y, alpha);
  double sx = lerp(s_skater[0].x, s_skater[1].x, alpha), sy = lerp(s_skater[0].y, s_skater[1].y, alpha);

  /* Camera follows the puck; the visible width is the framebuffer width. */
  int view = g_fb.width;
  int cam = (int)lround(px) - view / 2;
  if (cam < 0) cam = 0;
  if (cam > s_rink.w - view) cam = s_rink.w - view;

  vid_clear(0);
  pic_blit(&s_rink, cam, 0, view);

  const Sprite *sk = bank_find(&s_players, k_skate_east[(s_tick / 2) % 6]);
  const Sprite *puck = bank_find(&s_players, "puck");
  bool west = s_skater[1].vx < 0;
  int skx = (int)lround(sx) - cam, sky = (int)lround(sy);
  int pkx = (int)lround(px) - cam, pky = (int)lround(py);

  /* Painter's order by y. */
  if (sky < pky) { sprite_draw_ex(sk, skx, sky, west); sprite_draw(puck, pkx, pky); }
  else           { sprite_draw(puck, pkx, pky); sprite_draw_ex(sk, skx, sky, west); }
}
