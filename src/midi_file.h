#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Standard MIDI File (format 0 or 1), flattened into one time-ordered event list. */

typedef struct {
  uint32_t       tick;   /* absolute time in ticks */
  uint8_t        status; /* 0x80..0xEF channel msg, 0xF0/0xF7 sysex, 0xFF meta */
  uint8_t        d1, d2; /* channel message data; for meta, d1 = meta type */
  uint32_t       len;    /* sysex / meta payload length */
  const uint8_t *data;   /* sysex payload (after the F0 and length) or meta payload */
} MidiEvent;

typedef struct {
  uint8_t   *buf;
  MidiEvent *ev;
  int        count;
  int        division; /* ticks per quarter note */
} MidiFile;

bool midifile_load(MidiFile *mf, const char *path);
/* Takes ownership of `buf`, which must come from SDL_malloc (e.g. a decompressed .PMU). */
bool midifile_load_mem(MidiFile *mf, void *buf, size_t size, const char *name);
void midifile_free(MidiFile *mf);
