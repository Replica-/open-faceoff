#include "game.h"

#include <SDL3/SDL.h>

#include "assets.h"
#include "exe.h"
#include "font.h"
#include "intro.h"
#include "joystick.h"
#include "music.h"
#include <string.h>

#include "league.h"
#include "lzhuf.h"
#include "match.h"
#include "sfx.h"
#include "teamsel.h"
#include "ui.h"
#include "video.h"

typedef enum { G_TITLE, G_DEMO, G_QUIT_PROMPT, G_MENU, G_TEAMSEL, G_MATCH, G_LEAGUE, G_EXIT } GState;
static bool s_league_match;       /* the match was started from League Play (DS:add8 = 1) */
static bool s_league_after_match; /* entering G_LEAGUE after a league match (DS:a8d6 = 1) */
static bool s_teams_loaded, s_match_loaded;

static char   s_dir[1024];
static GState s_state, s_after_prompt;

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

/* State 1 setup (0000:0000): fresh DS from the EXE, then the files the game reads at
 * startup (GPARMS.BIN at DS:08ee, GTEAMS.BIN at DS:ae0a), then the match's own setup. */
static bool load_into_ds(const char *name, unsigned off, size_t n) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%s%s", s_dir, name);
  size_t got = 0;
  uint8_t *d = file_read_all(path, &got);
  if (!d) return false;
  memcpy(&g_ds[off], d, got < n ? got : n);
  SDL_free(d);
  return true;
}

/* Pre-game coach menu (state_match 005d, match_frame_pregame): it runs on a set-up match
 * with the sim held; "Play Hockey" sets the match up again with the settings it changed
 * (GPARMS DS:08ee.., GTEAMS DS:ae0a..: lines, plays), since the original only then runs the
 * rest of the setup (6e52, 0a5c, 5b74, 7276). */
static bool    s_pregame, s_keep;
static uint8_t s_keep_parms[42], s_keep_teams[20 * 0x41];
static uint8_t s_pre_parms[42];   /* DS:08ee.. before match_sim_setup (its 6e52 sets 08f4..) */

static bool start_match(bool demo) {
  if (s_league_match) league_ds_save();  /* the league's DS (GTSTAT, GTEAMS, rosters) survives ds_init */
  ds_init();
  match_sim_rosters_forget(); /* c792 -> 0000:d15e (ds_init zeroed DS:aa8e: "slots hold team 0") */
  load_into_ds("GPARMS.BIN", 0x08ee, ds_u16(0x0916)); /* 0000:ca64: DS:0916 (40) bytes; 0916 is the size */
  if (!load_into_ds("GTEAMS.BIN", 0xae0a, 20 * 0x41)) return false;
  if (s_league_match) league_ds_restore(); /* teams DS:08f4..08f9 and DS:add8 = 1 from 0dfe:523a */
  if (s_keep) {
    memcpy(&g_ds[0x08ee], s_keep_parms, sizeof s_keep_parms);
    memcpy(&g_ds[0xae0a], s_keep_teams, sizeof s_keep_teams);
  }
  /* The loader builds its frame tables from DS strings and sets DS flags, so it runs
   * after ds_init, once per match. */
  if (s_match_loaded) match_render_free();
  s_match_loaded = match_render_load(s_dir);
  if (!s_match_loaded) return false;
  ds_w8(DS_DEMO, demo ? 1 : 0);
  if (!demo && !s_league_match) {       /* 0dfe:0a1e results */
    ds_w8(0x08f8, (unsigned)teamsel_team(0));
    ds_w8(0x08f9, (unsigned)teamsel_team(1));
    ds_w8(0x08f4, 0);
    ds_w8(0x08f5, 0);
  }
  match_sim_set_data_dir(s_dir);
  memcpy(s_pre_parms, &g_ds[0x08ee], sizeof s_pre_parms);
  music_stop();          /* before the setup: its first faceoff starts the anthem (0000:7276) */
  match_sim_setup();
  match_begin();
  return true;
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
  case G_DEMO:   /* the attract demo is a match with DS:5cc1 = 1 */
  case G_MATCH:
    if (st == G_DEMO) s_league_match = false;
    s_pregame = false;
    if (!start_match(st == G_DEMO)) { SDL_Log("match: can't start"); s_state = G_MENU; s_notice = "Can't start the match"; }
    else if (st == G_MATCH && ds_u8(0xbd36) == 0) {
      /* the menu runs before 6e52 there: its settings as they were, but 6cbc's colours and
       * rosters (DS:08fa..08ff) */
      uint8_t keep[6];
      memcpy(keep, &g_ds[0x08fa], sizeof keep);
      memcpy(&g_ds[0x08ee], s_pre_parms, sizeof s_pre_parms);
      memcpy(&g_ds[0x08fa], keep, sizeof keep);
      s_pregame = true;
      match_frame_pregame();
    }
    break;
  case G_MENU:
    if (!load_menu_assets()) { SDL_Log("menu: can't load MAINRINK/MISC"); s_state = G_EXIT; break; }
    if (from != G_QUIT_PROMPT) menu_open(&s_menu, MAIN_MENU_DS);
    s_after_demo = from == G_DEMO;
    s_menu_ticks = 0;
    s_notice = NULL;
    menu_reset_timeout();
    break;
  case G_TEAMSEL:
    s_teams_loaded = teams_load(s_dir);  /* reload: league games change GTEAMS.BIN */
    if (!s_teams_loaded) { s_state = G_MENU; s_notice = "Can't read GTEAMS.BIN"; break; }
    teamsel_start();
    s_menu_ticks = 0;
    menu_reset_timeout();
    break;
  case G_LEAGUE:  /* 0dfe:498e (via 096a: DS:a8d6 after a league match) */
    if (!load_menu_assets()) { SDL_Log("menu: can't load MAINRINK/MISC"); s_state = G_EXIT; break; }
    league_enter(s_dir, s_league_after_match);
    s_league_after_match = false;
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
  if (s_match_loaded) match_render_free();
  if (s_menu_assets) { pic_free(&s_rink); bank_free(&s_misc); }
  s_match_loaded = s_menu_assets = false;
  exe_free();
}

bool game_wants_exit(void) { return s_state == G_EXIT; }

const char *game_state_name(void) {
  static const char *n[] = { "title", "demo", "quit-prompt", "menu", "teamsel", "match", "league", "exit" };
  return n[s_state];
}

static void menu_result(int r) {
  switch (r) {
  case UI_TIMEOUT: enter(G_TITLE); break;                          /* 0dfe:09ee */
  case UI_ESC: s_after_prompt = G_MENU; enter(G_QUIT_PROMPT); break; /* 0dfe:09f8 */
  case 0x80: enter(G_TEAMSEL); break;                              /* 0dfe:0a1e */
  case 0x81: enter(G_LEAGUE); break;                               /* 0dfe:0a0a -> 498e */
  case 0x82: case UI_CTRL_ENTER: joystick_adjust_start(); break;  /* 0dfe:7a20 (joystick.c) */
  default: break;
  }
}

static void league_result(LeagueResult r) {
  if (r == LEAGUE_TO_MENU) enter(G_MENU);
  else if (r == LEAGUE_TO_MATCH) { s_league_match = true; enter(G_MATCH); } /* 523a: state 1 */
}

static bool s_swallow_key; /* the BIOS word of a Ctrl+letter was already sent */

void game_key_event(int sdl_scancode, bool down) {
  if (s_state == G_MATCH) match_sdl_key(sdl_scancode, down);
  /* Ctrl+S in every state: the keyboard ISR's key hook 0dfe:bc22 (installed by baca at
   * start-up) toggles the sound flag DS:6012 and swallows the key (7166: never buffered). */
  if (down && sdl_scancode == SDL_SCANCODE_S && (SDL_GetModState() & SDL_KMOD_CTRL)) {
    ds_w8(0x6012, sfx_toggle_mute() ? 1 : 0);
    s_swallow_key = true;            /* key_to_bios sends the plain 's' next */
    return;
  }
  if ((s_state == G_MATCH || s_state == G_DEMO) && down) {
    /* BIOS words main.c's key_to_bios doesn't make: F1/F2 (0x3b00/0x3c00) and Ctrl+letter
     * (ASCII 1..26, e.g. Ctrl+P 0x10, Ctrl+Q 0x11) for the frame loop's keyboard 528e. */
    if (sdl_scancode == SDL_SCANCODE_F1) match_frame_key(0x3b00);
    else if (sdl_scancode == SDL_SCANCODE_F2) match_frame_key(0x3c00);
    else if (SDL_GetModState() & SDL_KMOD_CTRL) {
      SDL_Keycode k = SDL_GetKeyFromScancode((SDL_Scancode)sdl_scancode, SDL_KMOD_NONE, false);
      if (k >= 'a' && k <= 'z') {
        match_frame_key((sdl_scancode << 8) | (int)(k - 'a' + 1));
        s_swallow_key = true; /* key_to_bios sends the plain letter next */
      }
    }
  }
}

void game_key(int key) {
  int ascii = key & 0xff;
  if (s_swallow_key) { s_swallow_key = false; return; }
  switch (s_state) {
  case G_TITLE: intro_key(ascii == 0 ? 0x100 : ascii); break;
  case G_DEMO:   /* any key ends the demo (528e); game_tick then goes to the menu */
  case G_MATCH:  /* the frame loop's keyboard 528e; play keys go through game_key_event */
    match_frame_key(key);
    break;
  case G_QUIT_PROMPT:
    if (ascii == 'y' || ascii == 'Y') s_state = G_EXIT;
    else if (ascii) enter(s_after_prompt);
    break;
  case G_MENU:
    s_after_demo = false;        /* 0dfe:9024: a key clears DS:5cc1 */
    menu_reset_timeout();
    if (joystick_adjust_active()) { joystick_adjust_key(key); break; } /* Adjust Joystick 7a20 */
    if (s_notice) { s_notice = NULL; break; }
    menu_result(menu_key(&s_menu, key));
    break;
  case G_TEAMSEL:
    menu_reset_timeout();
    switch (teamsel_key(key)) {
    case TEAMSEL_RUNNING: break;
    case TEAMSEL_CANCEL: case TEAMSEL_TIMEOUT: enter(G_MENU); break;
    case TEAMSEL_DONE:
      SDL_Log("teamsel: %s vs. %s", team_name(teamsel_team(0)), team_name(teamsel_team(1)));
      s_league_match = false;
      enter(G_MATCH);
      break;
    }
    break;
  case G_LEAGUE: league_result(league_key(key)); break;
  default: break;
  }
}

/* Joysticks in the menus: input_get's poll 8f7a reads them (913a) as well as the keys,
 * so a pad's code goes in as the BIOS key with the same code. The title skips on a held
 * button (0126); the match's frame loop reads the controllers itself (528e, demo) and
 * gets pad keys only while a prompt / menu is open. Port: the poll also runs (result
 * dropped) where the original doesn't call 913a, so a button still held from the title
 * or the match doesn't select in the next menu. */
static void game_joystick(void) {
  if (s_state == G_EXIT) return;
  bool menu = s_state != G_TITLE && s_state != G_DEMO && (s_state != G_MATCH || match_frame_busy());
  int key = ui_joy_key(joystick_adjust_active() ? 0x10 : 0); /* 7bd6: input_get(0x10) */
  if (s_state == G_TITLE && joystick_any_button()) game_key(KEY_ENTER);
  else if (menu && key) game_key(key);
}

void game_tick(void) {
  game_joystick();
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
  case G_MATCH:
  {
    match_tick();  /* keeps running under the prompts / menus, like the original's ISR */
    /* frame loop: period break -> coach menu, match end (summary, demo, abort) */
    MatchFrameResult r = match_frame_tick();
    const char *song;
    bool loop;
    if (match_frame_song(&song, &loop)) {
      if (song) play_song(song, loop);
      else music_stop();
    }
    if (r == MF_PREGAME_PLAY) {           /* "Play Hockey": set up again with the new settings */
      memcpy(s_keep_parms, &g_ds[0x08ee], sizeof s_keep_parms);
      memcpy(s_keep_teams, &g_ds[0xae0a], sizeof s_keep_teams);
      s_keep = true;
      bool ok = start_match(false);
      s_keep = false;
      s_pregame = false;
      if (!ok) { SDL_Log("match: can't start"); enter(G_MENU); s_notice = "Can't start the match"; }
      else ds_w8(0xad96, 0);              /* the pre-game menu showed Game Options already */
    }
    else if (r == MF_TO_MENU && s_league_match && league_match_was_league()) {
      league_match_end();                 /* state_match 0267..02ce, then DS:a8d6 -> 498e */
      s_league_match = false;
      s_league_after_match = true;
      enter(G_LEAGUE);
    }
    else if (r == MF_TO_MENU) { s_league_match = false; enter(G_MENU); }
    else if (r == MF_TO_TITLE) enter(G_TITLE);
    else if (r == MF_TO_QUIT_PROMPT) { s_league_match = false; s_after_prompt = G_MENU; enter(G_QUIT_PROMPT); } /* state 2 */
    break;
  }
  case G_LEAGUE: league_result(league_tick()); break;
  case G_MENU:
    s_menu_ticks++;
    if (joystick_adjust_active()) { joystick_adjust_tick(); menu_reset_timeout(); break; } /* 7a20's own input_get */
    if (bios_ticks(s_menu_ticks) >= s_menu_deadline) menu_result(UI_TIMEOUT);
    break;
  case G_TEAMSEL:
    s_menu_ticks++;
    if (bios_ticks(s_menu_ticks) >= s_menu_deadline) enter(G_MENU); /* 1174 returns 1 -> 0a1e gives up */
    break;
  default: break;
  }
}

/* Dialogs use the game's prompt box centred on screen (0dfe:a6dc -> a6f6 -> a760). */
static void message_box(const char *text) { ui_prompt(160, 100, text); }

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
  case G_DEMO: case G_MATCH:
    if (s_pregame) draw_menu_backdrop();  /* no rink yet: the menus open over the menu screen */
    else match_draw(alpha);
    match_frame_draw();
    break;
  case G_MENU:
    draw_menu_backdrop();
    menu_draw(&s_menu, exe_ds_str(STR_SELECT));
    if (s_notice) message_box(s_notice);
    joystick_adjust_draw();      /* Adjust Joystick's prompt over the menu (7bd6) */
    break;
  case G_QUIT_PROMPT:
    draw_menu_backdrop();
    if (s_after_prompt == G_MENU) menu_draw(&s_menu, exe_ds_str(STR_SELECT));
    message_box(exe_ds_str(STR_QUIT));
    break;
  case G_TEAMSEL:
    draw_menu_backdrop();
    teamsel_draw();
    break;
  case G_LEAGUE:
    draw_menu_backdrop();
    league_draw();
    break;
  case G_EXIT: break;
  }
}
