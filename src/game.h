#pragma once
#include <stdbool.h>

/* Top level, mirroring the original main loop (FACEOFF.EXE 0000:c45e), which
 * dispatches on a state word at DS:baac: 0 title, 1 match, 2 quit prompt, 3 menu.
 *
 * Time: the original reprograms the PIT to 1193182/8192 Hz and counts a game tick
 * every 65536/27000 interrupts (ISR 0000:c5e1, counter DS:5b06), i.e. 60.0 Hz. */

#define GAME_TICK_HZ (1193182.0 / 8192.0 * 27000.0 / 65536.0) /* 60.0075 */

bool game_init(const char *data_dir); /* data_dir ends with a path separator */
void game_shutdown(void);
void game_key(int key);            /* a key press as a BIOS keyboard word (scancode << 8 | ASCII), see ui.h */
void game_key_event(int sdl_scancode, bool down); /* every key down/up (held keys for the match) */
void game_tick(void);             /* advance one fixed simulation step */
void game_render(double alpha);    /* alpha in [0,1): fraction of the way to the next tick */
bool game_wants_exit(void);
const char *game_state_name(void); /* for logs and tests */
