#pragma once
#include <stdbool.h>

/* Music player for the game's .MUS files (Standard MIDI written for a Roland MT-32). */

typedef enum {
  MUSIC_NONE,
  MUSIC_ADLIB,  /* OPL3 synth playing the game's own AdLib instruments (default) */
  MUSIC_OPL,    /* OPL3 synth with a General MIDI bank (MT-32 patches translated) */
  MUSIC_DEVICE, /* external MIDI device */
} MusicBackend;

typedef struct {
  MusicBackend backend;
  int          adl_bank;    /* libADLMIDI bank: all of MUSIC_OPL, and fallback for MUSIC_ADLIB */
  int          midi_device; /* winmm device for MUSIC_DEVICE, -1 = default */
  bool         mt32;        /* MUSIC_DEVICE is an MT-32 (or Munt): send its SysEx untranslated */
} MusicConfig;

bool music_init(const MusicConfig *cfg);
void music_shutdown(void);
bool music_play(const char *path, bool loop);
void music_stop(void);
bool music_is_playing(void);

/* Offline: render a song through the OPL synth into a 16-bit stereo WAV (for testing).
 * Uses the game's AdLib instruments unless cfg->backend is MUSIC_OPL. */
bool music_render_wav(const char *song, const char *wav_path, const MusicConfig *cfg);
