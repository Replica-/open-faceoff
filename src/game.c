#include "game.h"

#include <SDL3/SDL.h>

#include "assets.h"
#include "exe.h"
#include "font.h"
#include "intro.h"
#include "music.h"
#include "rinktest.h"
#include "video.h"

typedef enum { G_TITLE, G_DEMO, G_QUIT_PROMPT, G_MENU, G_EXIT } GState;

static char   s_dir[1024];
static GState s_state, s_after_prompt;
static int    s_demo_ticks;
static bool   s_demo_loaded;

#define DEMO_SECONDS 30   /* stand-in demo length until the real match exists */

/* The game asks for NAME.MUS; some songs only ship packed as NAME.PMU. */
static void play_song(const char *mus, bool loop) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%s%s", s_dir, mus);
  if (SDL_GetPathInfo(path, NULL) && music_play(path, loop)) return;
  size_t n = SDL_strlen(path);
  if (n > 4) { SDL_strlcpy(path + n - 4, ".PMU", 5); music_play(path, loop); }
}

static void enter(GState st) {
  if (s_state == G_TITLE && st != G_TITLE) intro_stop();
  s_state = st;
  switch (st) {
  case G_TITLE:
    if (!intro_start(s_dir)) { s_state = G_MENU; break; }
    play_song("HOCKEY.MUS", true); /* 0dfe:0040: 85e4("HOCKEY.MUS") + cc22(song, loop=1) */
    break;
  case G_DEMO:
    s_demo_ticks = 0;
    if (!s_demo_loaded) s_demo_loaded = rinktest_init(s_dir);
    if (!s_demo_loaded) s_state = G_MENU;
    break;
  default:
    break;
  }
}

bool game_init(const char *data_dir) {
  SDL_strlcpy(s_dir, data_dir, sizeof s_dir);
  char path[1100];
  SDL_snprintf(path, sizeof path, "%sFACEOFF.EXE", s_dir);
  if (!exe_load(path)) return false;
  s_state = G_EXIT; /* so enter() doesn't stop an intro that never started */
  enter(G_TITLE);
  return s_state != G_EXIT;
}

void game_shutdown(void) {
  if (s_state == G_TITLE) intro_stop();
  if (s_demo_loaded) rinktest_shutdown();
  s_demo_loaded = false;
  exe_free();
}

bool game_wants_exit(void) { return s_state == G_EXIT; }

const char *game_state_name(void) {
  static const char *n[] = { "title", "demo", "quit-prompt", "menu", "exit" };
  return n[s_state];
}

void game_key(int ascii) {
  switch (s_state) {
  case G_TITLE: intro_key(ascii); break;
  case G_DEMO: enter(G_MENU); break; /* any key leaves the demo (as on the title) */
  case G_QUIT_PROMPT:
    if (ascii == 'y' || ascii == 'Y') s_state = G_EXIT;
    else enter(s_after_prompt);
    break;
  case G_MENU:
    if (ascii == 27) { s_after_prompt = G_MENU; enter(G_QUIT_PROMPT); }
    break;
  default: break;
  }
}

void game_tick(void) {
  switch (s_state) {
  case G_TITLE:
    switch (intro_tick()) {
    case INTRO_RUNNING: break;
    case INTRO_TO_MENU: enter(G_MENU); break;
    case INTRO_TO_DEMO: enter(G_DEMO); break;
    case INTRO_TO_QUIT: s_after_prompt = G_MENU; enter(G_QUIT_PROMPT); break;
    }
    break;
  case G_DEMO:
    rinktest_tick();
    if (++s_demo_ticks > (int)(DEMO_SECONDS * GAME_TICK_HZ)) enter(G_TITLE);
    break;
  default: break;
  }
}

/* Simple centred message box in the game's font, until the original dialog
 * routine (0dfe:a6dc) is ported. */
static void message_box(const char *text) {
  int lines = 0, w = 0;
  for (const char *s = text; *s; ) {
    int lw = font_line_width(s);
    if (lw > w) w = lw;
    lines++;
    while (*s && *s != '\n') s++;
    if (*s) s++;
  }
  int bw = w + 16, bh = lines * 8 + 12;
  int bx = VID_ORIGIN_X() + 160 - bw / 2, by = 100 - bh / 2;
  vid_fill_rect(bx, by, bw, bh, 15);
  vid_fill_rect(bx + 1, by + 1, bw - 2, bh - 2, 0);
  font_set_color(15, FONT_TRANSPARENT);
  int y = by + 6;
  for (const char *s = text; *s; y += 8) {
    font_draw_text(VID_ORIGIN_X() + 160 - font_line_width(s) / 2, y, s, -1);
    while (*s && *s != '\n') s++;
    if (*s) s++;
  }
}

void game_render(double alpha) {
  switch (s_state) {
  case G_TITLE: intro_render(alpha); break;
  case G_DEMO: rinktest_render(alpha); break;
  case G_MENU:
    vid_clear(0);
    message_box("Main menu\n\n(not ported yet)\n\nEsc: quit");
    break;
  case G_QUIT_PROMPT:
    vid_clear(0);
    message_box(exe_ds_str(0x3c7c)); /* "Quit to DOS? (Y/N)" */
    break;
  case G_EXIT: break;
  }
}
