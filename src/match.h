#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dsmem.h"

/* The match (original state 1). See docs/match.md for the layout of the
 * state and the call structure.
 *
 * Conventions for ported code:
 *  - An original function at SEG:OFF becomes f_SEG_OFF (e.g. f_0000_98e4), with
 *    a comment naming it as in tools/names.txt.
 *  - It reads and writes g_ds through ds_u8/ds_w16/... at the original DS offsets.
 *    A "pointer" to a player record etc. is its 16-bit DS offset.
 *  - Only the entry points below are shared between files. Anything else a file
 *    needs from elsewhere gets a local `static` stub marked TODO.
 *
 * Files:
 *  match_sim.c     setup, sim tick 0000:02e6, phase machine, clock, faceoff, puck, referee
 *  match_players.c player update/actions 0000:98e4.., human control, controllers
 *  match_render.c  frame tables, sprite frame choice, camera, rink + sprites, HUD
 *  match.c         glue: timer emulation, snapshot, interpolation, keys
 */

/* --- important DS offsets ---------------------------------------------- */
#define DS_PUCK          0x53d6  /* x, y, vx, vy, z, vz (words) */
#define DS_PUCK_OWNER    0x53f7
#define DS_PLAYERS       0x53fd  /* 13 x PLAYER_SIZE: team 0 = 0..5, team 1 = 6..11, referee = 12 */
#define PLAYER_SIZE      0x2e
#define NUM_PLAYERS      13
#define DS_PHASE         0x565c
#define DS_STATE         0x53d6  /* the block the renderer snapshots ... */
#define STATE_SIZE       0x288
#define DS_SNAPSHOT      0x565e  /* ... to here (DS_STATE + STATE_SIZE) */
#define DS_SIM_ENABLED   0x0042
#define DS_SIM_READY     0xa646  /* set by the sim tick, cleared by the frame loop */
#define DS_SIM_ACC       0x5b02  /* ISR accumulator ... */
#define DS_SIM_STEP      0x5b04  /* ... and step (DS:0e00[speed]) */
#define DS_TICKS         0x5b06  /* 60 Hz tick counter (dword) */
#define DS_MATCH_EXIT    0xbaa0
#define DS_DEMO          0x5cc1

static inline unsigned player_rec(int i) { return DS_PLAYERS + (unsigned)i * PLAYER_SIZE; }

/* --- match_sim.c ---------------------------------------------------------- */
void match_sim_setup(void);      /* state_match setup steps 5-7 (0000:0000..00c4) minus asset loading */
void f_0000_02e6(void);          /* match_sim_tick: one sim step (called from the timer emulation) */
void f_0000_b112(void);          /* puck update */
void match_sim_set_data_dir(const char *dir); /* with trailing slash; GPLAYERS.BIN is read from it */
void match_sim_period_break(void);            /* frame loop: DS:9354 set -> next period (no menu) */
void f_0000_b61a(unsigned p);    /* wrist shot / pass by player record p */
void f_0000_bb00(unsigned p);    /* slap shot (needs DS:5ab7/5abc from bc8f) */
void f_0000_b562(unsigned p);    /* player p takes the puck */
void f_0000_bc5d(void);          /* shot cam off */
void f_0000_b8e3(unsigned code, unsigned bp, unsigned di); /* penalty called on bp (and di) */

/* --- match_players.c ------------------------------------------------------ */
void f_0000_98e4(void);          /* update all 13 players */
void f_0000_0418_human(void);    /* human control part of 0000:0418: a6c2 per human side */
void f_0dfe_b0d2(void);          /* controllers_update, 60 Hz */
void match_key_state(int scancode, bool down); /* keyboard matrix DS:a8d8[scancode] (ISR 0dfe:7084) */

/* --- match_render.c ------------------------------------------------------- */
bool match_render_load(const char *data_dir); /* MAINRINK, PLAYERS bank, frame tables (0000:5b74/5c4c) */
void match_render_free(void);
void f_0000_0ece(void);          /* camera target (sim side) */
/* Draw a frame from the snapshot at DS_SNAPSHOT. `prev` is the previous snapshot
 * (STATE_SIZE bytes) for interpolation, alpha in [0,1). */
void match_render(const uint8_t *prev, double alpha);

/* --- match.c -------------------------------------------------------------- */
int  msc_rand(void);             /* 1c26:1d12, Microsoft C rand() */
void match_begin(void);          /* after match_sim_setup: reset the timer emulation, first snapshot */
void match_tick(void);           /* one 60 Hz game tick: emulated timer interrupts + snapshot */
bool match_over(void);           /* DS:baa0 */
void match_draw(double tick_alpha); /* render with interpolation; tick_alpha: 0..1 toward the next 60 Hz tick */
extern bool g_opt_interpolate;   /* --no-interp turns it off */
void match_sdl_key(int sdl_scancode, bool down); /* key matrix from SDL key events */
void match_dump(void);           /* log the sim state (debug / headless tests) */

/* --- match_ai.c ----------------------------------------------------------- */
void f_0000_25da(unsigned team); /* team_ai_update (called by the sim tick for team 0 and 1) */
void f_0000_3364(void);          /* player_ai_orders for the players at DS:9382 (1 if DS:934e >= 2) */
void f_0000_3830(unsigned p);    /* set up order 2 (drift back to position) for record p */
void f_0dfe_5b54(void);          /* load PLAYBOOK.BIN -> DS:b324 once (DS:baa8); 25da does it if needed */
/* defined in match_sim.c (glue to its static helpers, for match_ai.c) */
void match_sim_ai_73da(unsigned p);    /* player ratings */
void match_sim_ai_58f4(unsigned team); /* CPU line change */
void match_sim_ai_598c(unsigned team); /* pull/return the goalie */
const char *match_sim_data_dir(void);  /* as given to match_sim_set_data_dir */
void match_sim_rosters_forget(void);   /* 0000:d15e forget the cached rosters (DS:aa8e = 0xff) */

/* --- match_fight.c -------------------------------------------------------- */
void f_0000_8bae(void);          /* fight_begin: DS:5922 vs DS:5924, phase 8 (skate together) */
void f_0000_a968(void);          /* fight_start: phase 7, view 2 (from 0418 phase 8 / setup) */
void f_0000_a9e5(void);          /* fight sim tick (phase 7, once DS:ad10 is set) */
/* The frame loop's fight part (state_match 0160..017e), called by match_render() before it
 * draws: runs the fight intro 627c (snapshot phase 7, DS:ad10 == 0; returns true while its
 * screen is up, drawn) and the return to the rink after the fight (5b74 -> 676c). */
bool match_fight_frame(void);
void match_fight_draw(void);     /* view 2: FIGHT picture + 0000:afce */
/* Helpers defined in match_sim.c (its fight / shot cam block) for match_fight.c / match_shotcam.c */
void match_sim_stoppage(void);             /* 0000:83aa everybody back to position */
void match_sim_faceoff_spot(void);         /* 0000:86e0 next faceoff spot -> DS:5944/5946 */
void match_sim_keep_in_rink(unsigned p);   /* 0000:31be AI target inside the rink */
void match_sim_goal(unsigned side);        /* 0000:b985 goal_scored(side) */
/* (and match_sim_data_dir(), declared above) */

/* --- match_shotcam.c ------------------------------------------------------ */
void f_0000_bc8f(unsigned bp);   /* slap shot wound up by bp: start the shot cam (sets DS:5ab7/5abc) */
void f_0000_be85(void);          /* shot cam puck flight (from b112) */
void f_0000_c0de(void);          /* shot cam goalie control (0418 phase 4) */
void f_0000_c2f5(void);          /* shot cam end (from be85 and the 02e6 countdown DS:5ad1) */
void match_shotcam_draw(const uint8_t *prev, double alpha); /* view 1 (06c2 0890 + 4ffa) */

/* --- match_hud.c ---------------------------------------------------------- */
/* HUD extras (docs/match.md section 3): team panels 0000:1066, the whistle text 8172, the
 * clock text 198a, on-ice text 0d64/0e2e. The HUD rows 0..0x35 are kept as a persistent
 * 320 x 0x36 strip; match_render's HUD dispatch (0678) uses these once per display frame. */
#include "assets.h"
bool match_hud_frame(void);              /* first: true if this frame shows a new snapshot */
bool match_hud_first(void);              /* first frame of the match (forced redraw) */
void match_hud_strip_show(void);         /* saved strip -> screen rows 0..0x35 */
void match_hud_strip_keep(int x0, int x1); /* saved strip columns [x0, x1) -> screen again */
void match_hud_strip_save(void);         /* screen rows 0..0x35 -> strip */
void match_hud_panels(const Sprite *ebar); /* 0000:1066 (once per new snapshot) */
void match_hud_whistle(void);            /* 0000:8172 HUD mode 2 (once per new snapshot) */
void match_hud_clock_text(void);         /* 0000:198a HUD mode 5 (once per new snapshot) */
/* 0000:0d64 on-ice text at (x, y) of the rink view, colour, bg, duration in 60 Hz ticks */
void match_hud_text(int x, int y, const char *text, unsigned color, unsigned bg, unsigned dur);
/* 0000:0e2e draw the on-ice texts; (ox, oy) = screen position of the view's (0, 0), rows [y0, y1) */
void match_hud_rink_text(int ox, int oy, int y0, int y1);

/* --- match_frame.c -------------------------------------------------------- */
/* The frame loop's keyboard 0000:528e (F1/F2, Ctrl+P pause, Ctrl+Q abort, Space coach menu,
 * per-side line/play/goalie keys), the coach menu 0dfe:17d2 with Coach 0000:56a0, the period
 * break and the match end (state_match 00f6..0159, 01b0..02e0). Prompts and menus are
 * non-blocking: the caller keeps calling match_tick() (the original's ISR keeps running;
 * the sim itself is held by DS:0042 = 0 or phase 6, as in the original) and draws
 * match_frame_draw() over match_draw(). */
typedef enum { MF_RUNNING, MF_TO_MENU, MF_TO_QUIT_PROMPT, MF_TO_TITLE, MF_PREGAME_PLAY } MatchFrameResult;
/* state_match 0000:005d..007d: the pre-game coach menu 0dfe:17d2 (not in the demo, nor when
 * DS:bd36 is set). Call after match_sim_setup(); it holds the sim (DS:0042 = 0) and shows the
 * menu with DS:5998 = 0. match_frame_tick() then returns MF_TO_MENU (result <= 2: back to
 * the main menu, state 3) or MF_PREGAME_PLAY ("Play Hockey"): the caller sets the match up
 * again keeping DS:08ee..0917 (GPARMS) and DS:ae0a.. (GTEAMS: lines, plays), as the
 * original only then runs 6e52/0a5c/5b74/7276 with the new settings. */
void match_frame_pregame(void);
void match_frame_key(int bios_key);      /* one key from the BIOS buffer (getkey) */
MatchFrameResult match_frame_tick(void); /* per 60 Hz tick, after match_tick() */
bool match_frame_busy(void);             /* a prompt or menu is open */
void match_frame_draw(void);             /* the open prompt / menu */
/* A music change requested by the frame code (name NULL = stop); true once per request. */
bool match_frame_song(const char **name, bool *loop);
void match_frame_next_line(unsigned team);  /* 0000:5530 next_line (also the B button) */
void match_frame_pull_goalie(unsigned team); /* 0000:598c pull / return the goalie */
/* Playbook 0dfe:5a8a (match_frame.c) for the coached team DS:baf4: show / edit the 16 plays of
 * PLAYBOOK.BIN (DS:b324), set the team's 4 play keys (GTEAMS +0x24, DS:0e1c), and write
 * PLAYBOOK.BIN back into match_sim_data_dir() if a play changed. Non-blocking like the frame
 * code's menus: playbook_open(), then feed keys / 60 Hz ticks and draw it over the screen
 * until playbook_active() is false. Callers: Coach 0000:56a0, League's Coach Functions 3d78. */
void playbook_open(void);
bool playbook_active(void);
void playbook_key(int bios_key);
void playbook_tick(void);
void playbook_draw(void);
/* 0dfe:2c70 the player card of the cursor row DS:ba5a[DS:9a7e] of roster DS:a642[DS:9a7e]
 * (team DS:9a70[..]), drawn beside that roster window. Also used by league.c. */
void f_0dfe_2c70_draw(void);
