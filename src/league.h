#pragma once
#include <stdbool.h>
#include <stdint.h>

/* League Play (FACEOFF.EXE main menu choice 0x81 -> 0dfe:498e) and everything it leads to:
 * the league menu, season structure, the schedule and playoffs, simulated games, the
 * scoreboard / tournament history / standings screens, GM functions, league reset, the
 * end of a league match, and the league files.
 *
 * Like the match code, the league works on g_ds at the original DS offsets:
 *   DS:091a..0a07  GTSTAT.BIN (0xee bytes, dirty flag DS:0a0a): season state
 *   DS:ae0a        GTEAMS.BIN (20 x 0x41, dirty flag DS:0e1c, loaded league DS:0e1d)
 *   DS:8fd2/918d   the 2-slot roster cache (GPLAYERS.BIN records of 0x1bb bytes)
 * Files (all in the data folder, rewritten in place like the original):
 *   GTEAMS.BIN    the current league's teams (records, standings, names, lines)
 *   GPLAYERS.BIN  41 rosters: 20 teams, 20 minor teams (team + 20), 1 more
 *   GTSTAT.BIN    season state: structure, stage, schedule / playoff tree, scoreboard
 *   GTEAMS.AKK / GPLAYERS.AKK  the original league ("Reset League"); when missing the
 *                 game loads the packed GTEAMS.PAK / GPLAYERS.PAK instead (0dfe:85e4)
 *   OPLAYERS.BIN / OTSTAT.BIN  used when DS:934f != 0, which the game never sets (dead code)
 * (GTSTAT.PAK is not a league file: it holds the manual quiz questions.)
 *
 * Non-blocking like ui.h: the caller (game.c state G_LEAGUE) feeds keys and ticks and
 * draws league_draw() over the menu backdrop. */

typedef enum {
  LEAGUE_RUNNING,
  LEAGUE_TO_MENU,    /* left the league (main menu, state 3); files saved */
  LEAGUE_TO_MATCH,   /* "Play scheduled game": start a league match (state 1, DS:add8 = 1) */
} LeagueResult;

/* Enter the league menu (0dfe:096a -> 0a0a -> 498e). after_match: coming back from a league
 * match (DS:a8d6 = 1, g_ds still holds the match's league state); otherwise g_ds is
 * re-initialised from the EXE and the league files are read. data_dir ends with a separator. */
void league_enter(const char *data_dir, bool after_match);
LeagueResult league_key(int bios_key);
LeagueResult league_tick(void);      /* per 60 Hz tick */
void league_draw(void);              /* after the menu backdrop (0dfe:0af8) */

/* start_match support. league_game_pending() is true after LEAGUE_TO_MATCH until the match
 * starts. start_match calls league_ds_save() before its ds_init() and league_ds_restore()
 * after it has loaded GPARMS/GTEAMS: that puts the league state (GTSTAT, GTEAMS, teams and
 * human sides DS:08f4/08f5/08f8/08f9, DS:add8 = 1, the roster cache) back into g_ds. */
bool league_game_pending(void);
void league_ds_save(void);
void league_ds_restore(void);

/* True when the match that just ended was a league match (DS:add8 = 1/2). */
bool league_match_was_league(void);
/* End of a completed league match, after the box score (state_match 0267..02ce):
 * 0000:733a games played, overtime flags, 0dfe:5614 scoreboard, 0dfe:3fb8 result /
 * schedule / playoffs (may queue the playoff-round and championship screens), saves
 * GTSTAT and the rosters (d1ee, d148). Then the caller enters the league with
 * league_enter(dir, true). */
void league_match_end(void);

/* --- roster cache (0000:ce6a family), for match_sim.c --------------------------------- */
/* 0000:d0fc: write a dirty cached roster back to GPLAYERS.BIN (also recomputes the team
 * rating 0dfe:126a). match_sim.c's ce6a must call it on the slot it is about to reuse,
 * before reading the new roster (where its "d0fc(r): TODO" is). */
void f_0000_d0fc(unsigned roster);
/* 0000:ce6a cf00..cf79 minus 126a: the league updates applied to a roster each time
 * ce6a returns it: 0000:d214 (minor team games), 0000:cf82 (GTEAMS +0x2b flags: new
 * season stats reset, aging, CPU lines), 0000:d344 (simulated games' player stats).
 * match_sim.c's ce6a must call it after its 126a (where its "TODO league" is), for every
 * team >= 0, with the returned roster. */
void league_roster_update(int8_t team, unsigned roster);
/* 0000:d148: write both cached rosters back if dirty. */
void f_0000_d148(void);
