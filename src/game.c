#include "game.h"

#include <SDL3/SDL.h>

#include "assets.h"
#include "exe.h"
#include "font.h"
#include "intro.h"
#include "music.h"
#include "rinktest.h"
#include "ui.h"
#include "video.h"

typedef enum { G_TITLE, G_DEMO, G_QUIT_PROMPT, G_MENU, G_EXIT } GState;

static char   s_dir[1024];
static GState s_state, s_after_prompt;
static int    s_demo_ticks;
static bool   s_demo_loaded;

/* Main menu (0dfe:08e8 / 0dfe:096a). */
#define MAIN_MENU_DS   0x0ff0
#define STR_SELECT     0x3e78   /* "Select:" */
#define STR_QUIT       0x3c7c   /* "Quit to DOS? (Y/N)" */
static Picture  s_rink;
static SpriteBank s_misc;
static const Sprite *s_banner;  /* MISC "ghl ": the GHL banner drawn at (0,0) by 0dfe:0af8 */
static bool     s_menu_assets;
static Menu     s_menu;
static unsigned s_menu_ticks, s_menu_deadline; /* BIOS ticks (DS:5ca8) */
static bool     s_after_demo;   /* DS:5cc1 */
static const char *s_notice;    /* "not ported yet" box over the menu */

#define DEMO_SECONDS 30   /* stand-in demo length until the real match exists */

static unsigned bios_ticks(unsigned game_ticks) { return (unsigned)(((uint64_t)game_ticks * 65536u) / (27000u * 8u)); }

/* The game asks for NAME.MUS; some songs only ship packed as NAME.PMU. */
static void play_song(const char *mus, bool loop) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%s%s", s_dir, mus);
  if (SDL_GetPathInfo(path, NULL) && music_play(path, loop)) return;
  size_t n = SDL_strlen(path);
  if (n > 4) { SDL_strlcpy(path + n - 4, ".PMU", 5); music_play(path, loop); }
}

static bool load_menu_assets(void) {
  if (s_menu_assets) return true;
  char path[1100];
  SDL_snprintf(path, sizeof path, "%sMAINRINK.PMC", s_dir);
  if (!pic_load(&s_rink, path)) return false;
  SDL_snprintf(path, sizeof path, "%sMISC.PMS", s_dir);
  if (bank_load(&s_misc, path)) s_banner = bank_find(&s_misc, "ghl ");
  s_menu_assets = true;
  return true;
}

static void menu_reset_timeout(void) {
  /* 0dfe:0992: 0x90 BIOS ticks (~8 s) right after the demo, else 0x1554 (5 min). */
  s_menu_deadline = bios_ticks(s_menu_ticks) + (s_after_demo ? 0x90 : 0x1554);
}

static void enter(GState st) {
  if (s_state == G_TITLE && st != G_TITLE) intro_stop();
  GState from = s_state;
  s_state = st;
  switch (st) {
  case G_TITLE:
    if (!intro_start(s_dir)) { s_state = G_MENU; break; }
    play_song("HOCKEY.MUS", true); /* 0dfe:0040: 85e4("HOCKEY.MUS") + cc22(song, loop=1) */
    break;
  case G_DEMO:
    s_demo_ticks = 0;
    if (!s_demo_loaded) s_demo_loaded = rinktest_init(s_dir);
    if (!s_demo_loaded) enter(G_MENU);
    break;
  case G_MENU:
    if (!load_menu_assets()) { SDL_Log("menu: can't load MAINRINK/MISC"); s_state = G_EXIT; break; }
    if (from != G_QUIT_PROMPT) menu_open(&s_menu, MAIN_MENU_DS);
    s_after_demo = from == G_DEMO;
    s_menu_ticks = 0;
    s_notice = NULL;
    menu_reset_timeout();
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
  if (s_menu_assets) { pic_free(&s_rink); bank_free(&s_misc); }
  s_demo_loaded = s_menu_assets = false;
  exe_free();
}

bool game_wants_exit(void) { return s_state == G_EXIT; }

const char *game_state_name(void) {
  static const char *n[] = { "title", "demo", "quit-prompt", "menu", "exit" };
  return n[s_state];
}

static void menu_result(int r) {
  switch (r) {
  case UI_TIMEOUT: enter(G_TITLE); break;                          /* 0dfe:09ee */
  case UI_ESC: s_after_prompt = G_MENU; enter(G_QUIT_PROMPT); break; /* 0dfe:09f8 */
  case 0x80: s_notice = "Exhibition Game\n\nnot ported yet"; break;   /* 0dfe:0a1e */
  case 0x81: s_notice = "League Play\n\nnot ported yet"; break;       /* 0dfe:498e */
  case 0x82: case UI_CTRL_ENTER: s_notice = "Adjust Joystick\n\nnot ported yet"; break; /* 0dfe:7a20 */
  default: break;
  }
}

void game_key(int key) {
  int ascii = key & 0xff;
  switch (s_state) {
  case G_TITLE: intro_key(ascii == 0 ? 0x100 : ascii); break;
  case G_DEMO: enter(G_MENU); break; /* any key leaves the demo (as on the title) */
  case G_QUIT_PROMPT:
    if (ascii == 'y' || ascii == 'Y') s_state = G_EXIT;
    else if (ascii) enter(s_after_prompt);
    break;
  case G_MENU:
    s_after_demo = false;        /* 0dfe:9024: a key clears DS:5cc1 */
    menu_reset_timeout();
    if (s_notice) { s_notice = NULL; break; }
    menu_result(menu_key(&s_menu, key));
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
    if (++s_demo_ticks > (int)(DEMO_SECONDS * GAME_TICK_HZ)) enter(G_MENU);
    break;
  case G_MENU:
    s_menu_ticks++;
    if (bios_ticks(s_menu_ticks) >= s_menu_deadline) menu_result(UI_TIMEOUT);
    break;
  default: break;
  }
}

/* Message box in the game's window style, until the original dialog (0dfe:a6dc) is ported. */
static void message_box(const char *text) {
  int lines = 0, w = 0;
  for (const char *s = text; *s; ) {
    int lw = font_line_width(s);
    if (lw > w) w = lw;
    lines++;
    while (*s && *s != '\n') s++;
    if (*s) s++;
  }
  int bw = w + 24, bh = lines * 8 + 16;
  int bx = 160 - bw / 2, by = 100 - bh / 2;
  ui_window(bx, by, bw, bh, 1, 3, true);
  font_set_color(3, 1);
  int y = by + 8;
  for (const char *s = text; *s; y += 8) {
    font_draw_text(VID_ORIGIN_X() + 160 - font_line_width(s) / 2, y, s, -1);
    while (*s && *s != '\n') s++;
    if (*s) s++;
  }
}

/* 0dfe:0af8: the left end of MAINRINK as backdrop, the GHL banner on top. In widescreen
 * the rink continues to the right instead of black bars. */
static void draw_menu_backdrop(void) {
  pic_apply_palette(&s_rink);
  vid_clear(0);
  pic_blit(&s_rink, 0, 0, g_fb.width);
  if (s_banner) sprite_draw(s_banner, VID_ORIGIN_X() + s_banner->hot_x, s_banner->hot_y);
}

void game_render(double alpha) {
  switch (s_state) {
  case G_TITLE: intro_render(alpha); break;
  case G_DEMO: rinktest_render(alpha); break;
  case G_MENU:
    draw_menu_backdrop();
    menu_draw(&s_menu, exe_ds_str(STR_SELECT));
    if (s_notice) message_box(s_notice);
    break;
  case G_QUIT_PROMPT:
    draw_menu_backdrop();
    message_box(exe_ds_str(STR_QUIT));
    break;
  case G_EXIT: break;
  }
}
