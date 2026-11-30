/* Port of the title sequence, FACEOFF.EXE 0dfe:0008 and its four stages:
 *   0dfe:01dc  PRESENT picture, shown for 54 BIOS ticks
 *   0dfe:029a  FACE picture
 *   0dfe:03c2  logo: 6 slices fly in, hold 120 ticks, slide up to y=16, then 36 BIOS ticks
 *   0dfe:0676  credits (DS:0e72) roll up 1 px per 3 ticks inside rows 80..170
 * Waits poll 0dfe:0126: a key or joystick button skips, Esc goes to the quit prompt.
 *
 * Coordinates: the original draws into a 456-wide back buffer and shows columns
 * 136..455, so buffer x maps to screen x - 136. The port draws straight into the
 * framebuffer at VID_ORIGIN_X() + screen x, so widescreen shows the letters arriving.
 * Timing: game ticks run at 60 Hz (DS:5b06); the BIOS clock (0040:006c) gets one
 * tick per 8 timer interrupts (18.2 Hz), i.e. 65536/(27000*8) BIOS ticks per game tick. */
#include "intro.h"

#include <SDL3/SDL.h>
#include <math.h>

#include "assets.h"
#include "exe.h"
#include "font.h"
#include "video.h"

#define BUF_X0 136           /* back-buffer column shown at screen x 0 */
#define LOGO_X 170           /* letter target (buffer coords) */
#define LOGO_Y 72
#define LOGO_UP_Y 16
#define LOGO_HOLD 120        /* ticks */
#define LOGO_PREWAIT 23      /* caac(0x17) */
#define CREDITS_TOP 80       /* c2f4(0x50, 0xaa) */
#define CREDITS_BOTTOM 170
#define CREDITS_X 160        /* bc46(0x128) - 136 */
#define CREDITS_COLOR 5      /* bc67(5, -1) on MCGA */
#define CREDITS_DS 0x0e72
#define LOGO_X_DS 0x0e42
#define LOGO_Y_DS 0x0e4e
#define LOGO_DX_DS 0x0e5a
#define LOGO_DY_DS 0x0e66

typedef enum { ST_PRESENT, ST_FACE_WAIT, ST_LOGO, ST_CREDITS, ST_DONE } Stage;

static Picture    s_present, s_face;
static SpriteBank s_text;
static const Sprite *s_letter[6];
static Stage      s_stage;
static unsigned   s_ticks;          /* game ticks since start */
static unsigned   s_stage_tick;
static unsigned   s_deadline;       /* BIOS ticks */
static bool       s_skip, s_quit;

/* logo */
static int s_lx[6], s_ly[6], s_px[6], s_py[6]; /* current and previous tick */
static int s_ldx[6], s_ldy[6];
static int s_phase, s_hold;
static bool s_logo_done;

/* credits */
static const char *s_text_ptr;
static int s_scroll, s_frac;

/* One game tick = 65536/27000 timer interrupts; one BIOS tick = 8 interrupts. */
static unsigned bios_now(void) { return (unsigned)(((uint64_t)s_ticks * 65536u) / (27000u * 8u)); }

bool intro_start(const char *data_dir) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%sPRESENT.PMC", data_dir);
  if (!pic_load(&s_present, path)) return false;
  SDL_snprintf(path, sizeof path, "%sFACE.PMC", data_dir);
  if (!pic_load(&s_face, path)) return false;
  SDL_snprintf(path, sizeof path, "%sTEXT.PMS", data_dir);
  if (!bank_load(&s_text, path)) return false;
  static const char *names[6] = { "fac0", "fac1", "fac2", "off0", "off1", "off2" };
  for (int i = 0; i < 6; i++) {
    s_letter[i] = bank_find(&s_text, names[i]);
    s_lx[i] = s_px[i] = exe_ds_i16(LOGO_X_DS + 2 * i);
    s_ly[i] = s_py[i] = exe_ds_i16(LOGO_Y_DS + 2 * i);
    s_ldx[i] = exe_ds_i16(LOGO_DX_DS + 2 * i);
    s_ldy[i] = exe_ds_i16(LOGO_DY_DS + 2 * i);
  }
  s_stage = ST_PRESENT;
  s_ticks = s_stage_tick = 0;
  s_skip = s_quit = false;
  s_deadline = bios_now() + 0x36;
  pic_apply_palette(&s_present);
  return true;
}

void intro_stop(void) {
  pic_free(&s_present);
  pic_free(&s_face);
  bank_free(&s_text);
}

void intro_key(int ascii) {
  s_skip = true;
  if (ascii == 27) s_quit = true;
}

/* 0dfe:0126: true while the deadline hasn't passed and nothing was pressed. */
static bool still_waiting(void) { return !s_skip && bios_now() < s_deadline; }

static void enter(Stage st) {
  s_stage = st;
  s_stage_tick = s_ticks;
}

static void logo_step(void) {
  for (int i = 0; i < 6; i++) { s_px[i] = s_lx[i]; s_py[i] = s_ly[i]; }
  if (s_phase == 0) {               /* fly in, clamping at the target */
    bool all = true;
    s_hold = LOGO_HOLD;
    for (int i = 0; i < 6; i++) {
      if (s_lx[i] == LOGO_X && s_ly[i] == LOGO_Y) continue;
      all = false;
      s_lx[i] += s_ldx[i];
      if (s_ldx[i] < 0 ? s_lx[i] < LOGO_X : s_lx[i] > LOGO_X) s_lx[i] = LOGO_X;
      s_ly[i] += s_ldy[i];
      if (s_ldy[i] < 0 ? s_ly[i] < LOGO_Y : s_ly[i] > LOGO_Y) s_ly[i] = LOGO_Y;
    }
    if (all) s_phase = 1;
  } else if (s_phase == 1) {        /* hold */
    if (s_hold-- <= 0) s_phase = 2;
  } else {                          /* slide up */
    bool all = true;
    for (int i = 0; i < 6; i++) {
      if (s_ly[i] > LOGO_UP_Y) { s_ly[i]--; all = false; }
    }
    s_logo_done = all;
  }
}

static const char *next_line(const char *s) {
  while (*s && *s != '\n') s++;
  return *s ? s + 1 : s;
}

IntroResult intro_tick(void) {
  s_ticks++;
  if (s_skip) s_stage = ST_DONE;

  switch (s_stage) {
  case ST_PRESENT:
    if (!still_waiting()) { enter(ST_FACE_WAIT); pic_apply_palette(&s_face); }
    break;
  case ST_FACE_WAIT:
    if (s_ticks - s_stage_tick >= LOGO_PREWAIT) { enter(ST_LOGO); s_phase = 0; s_logo_done = false; }
    break;
  case ST_LOGO:
    logo_step();
    if (!s_logo_done) s_deadline = bios_now() + 0x24;
    if (!still_waiting()) {
      enter(ST_CREDITS);
      s_text_ptr = exe_ds_str(CREDITS_DS);
      s_scroll = s_frac = 0;
      s_deadline = bios_now() + 0x24;
    }
    break;
  case ST_CREDITS:
    if (++s_frac >= 3) { s_frac -= 3; s_scroll++; }
    if (s_scroll >= 8) {
      s_text_ptr = next_line(s_text_ptr);
      s_scroll -= 8;
      if (s_scroll > 7) s_scroll = 7;
    }
    if (*s_text_ptr) s_deadline = bios_now() + 0x24;
    if (!still_waiting()) s_stage = ST_DONE;
    break;
  case ST_DONE:
    break;
  }

  if (s_stage != ST_DONE) return INTRO_RUNNING;
  if (s_quit) return INTRO_TO_QUIT;
  return s_skip ? INTRO_TO_MENU : INTRO_TO_DEMO;
}

static void draw_logo(double alpha) {
  const int ox = VID_ORIGIN_X() - BUF_X0;
  for (int i = 0; i < 6; i++) {
    int x = (int)lround(s_px[i] + (s_lx[i] - s_px[i]) * alpha);
    int y = (int)lround(s_py[i] + (s_ly[i] - s_py[i]) * alpha);
    sprite_draw(s_letter[i], ox + x, y);
  }
}

void intro_render(double alpha) {
  const int ox = VID_ORIGIN_X();
  vid_clear(0);
  switch (s_stage) {
  case ST_PRESENT:
    pic_blit(&s_present, 0, ox, s_present.w);
    break;
  case ST_FACE_WAIT:
    pic_blit(&s_face, 0, ox, s_face.w);
    break;
  case ST_LOGO:
    pic_blit(&s_face, 0, ox, s_face.w);
    draw_logo(alpha);
    break;
  case ST_CREDITS:
  case ST_DONE: {
    pic_blit(&s_face, 0, ox, s_face.w);
    draw_logo(1.0);
    if (!s_text_ptr) break;
    font_set_color(CREDITS_COLOR, FONT_TRANSPARENT);
    font_set_clip_rows(CREDITS_TOP, CREDITS_BOTTOM);
    int y = CREDITS_TOP - s_scroll;
    for (const char *s = s_text_ptr; *s && y < CREDITS_BOTTOM; s = next_line(s), y += 8)
      font_draw_text(ox + CREDITS_X - font_line_width(s) / 2, y, s, -1);
    font_set_clip_rows(0, VID_H);
    break;
  }
  }
}
