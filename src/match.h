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
void match_draw(void);           /* render with interpolation */
void match_sdl_key(int sdl_scancode, bool down); /* key matrix from SDL key events */
