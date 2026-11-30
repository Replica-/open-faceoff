#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A MIDI destination. A software synth sets `generate` and `sample_rate`:
 * the music player then drives it from the audio callback with sample-exact
 * timing. A hardware/OS port leaves `generate` NULL and is driven from a
 * timer thread. */
typedef struct MidiOut {
  void *ud;
  bool  takes_mt32_sysex; /* true: forward Roland SysEx as-is; false: translate MT-32 patches to GM */
  int   sample_rate;
  void (*short_msg)(void *ud, uint8_t status, uint8_t d1, uint8_t d2);
  void (*sysex)(void *ud, const uint8_t *msg, size_t len); /* full message, F0 .. F7 */
  void (*generate)(void *ud, int16_t *stereo, int frames);
  void (*close)(void *ud);
} MidiOut;

bool midiout_open_adlmidi(MidiOut *out, int bank, int sample_rate);

#ifdef _WIN32
bool midiout_open_winmm(MidiOut *out, int device, bool mt32); /* device -1 = default (MIDI mapper) */
void midiout_list_winmm(void);
#endif
