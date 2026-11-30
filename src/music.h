#pragma once
#include <stdbool.h>

/* Music player for the game's .MUS files (Standard MIDI written for a Roland MT-32). */

typedef enum { MUSIC_NONE, MUSIC_OPL, MUSIC_DEVICE } MusicBackend;

typedef struct {
  MusicBackend backend;
  int          adl_bank;    /* libADLMIDI bank for MUSIC_OPL */
  int          midi_device; /* winmm device for MUSIC_DEVICE, -1 = default */
  bool         mt32;        /* MUSIC_DEVICE is an MT-32 (or Munt): send its SysEx untranslated */
} MusicConfig;

bool music_init(const MusicConfig *cfg);
void music_shutdown(void);
bool music_play(const char *path, bool loop);
void music_stop(void);
bool music_is_playing(void);

/* Offline: render a song through the OPL synth into a 16-bit stereo WAV (for testing). */
bool music_render_wav(const char *song, const char *wav_path, int adl_bank);
