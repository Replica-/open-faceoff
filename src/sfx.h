#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Sound effects (0dfe:bb80 and its 60 Hz sequencer 0dfe:bb49/bbd6, see docs/match.md §sound).
 * The original plays them on the PC speaker (PIT channel 2) whatever the music driver is;
 * the port synthesizes that square wave with its own SDL audio stream. */

typedef enum {
  SFX_WHISTLE,   /* DS:0c90, 0000:c40c: referee's whistle */
  SFX_PUCK,      /* DS:0cec, 0000:c427: stick on puck */
  SFX_FALL,      /* DS:0cf7, 0000:c448: fighter goes down */
  SFX_CHECK,     /* DS:0d17, 0000:c432: player knocked down / falls */
  SFX_PICKUP,    /* DS:0d2b, 0000:c43d: puck picked up (lowest priority) */
  SFX_SLAPSHOT,  /* DS:0d33, 0000:c41c: slap shot */
  SFX_HORN,      /* DS:0d4a, 0000:c453: goal horn */
  SFX_COUNT
} SfxId;

extern bool g_opt_sfx; /* --sfx none clears it (default true) */

/* 0dfe:bb80: start an effect if its priority allows (silent without an audio device:
 * opens one lazily, but only once the video subsystem is up, so headless runs stay silent). */
void sfx_play(SfxId id);
/* bb80 with bx = a DS sound table offset (0x0c90, 0x0cec, ...); unknown offsets are ignored. */
void sfx_play_ds(uint16_t ds_table);
/* 0dfe:bb25: stop the current effect. */
void sfx_stop(void);
/* 0dfe:bc22 (Ctrl+S, DS:6012): toggle the speaker on/off; returns true if now muted. */
bool sfx_toggle_mute(void);

/* Offline: render one effect (plus a little silence) to a 16-bit mono WAV, for testing. */
bool sfx_render_wav(SfxId id, const char *wav_path);
