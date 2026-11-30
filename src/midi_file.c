#include "midi_file.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

typedef struct { MidiEvent e; uint32_t order; } Sortable;

static int cmp_events(const void *a, const void *b) {
  const Sortable *x = a, *y = b;
  if (x->e.tick != y->e.tick) return x->e.tick < y->e.tick ? -1 : 1;
  return x->order < y->order ? -1 : x->order > y->order; /* keep file order for equal ticks */
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool vlq(const uint8_t **p, const uint8_t *end, uint32_t *out) {
  uint32_t v = 0;
  for (int i = 0; i < 4; i++) {
    if (*p >= end) return false;
    uint8_t b = *(*p)++;
    v = v << 7 | (b & 0x7F);
    if (!(b & 0x80)) { *out = v; return true; }
  }
  return false;
}

bool midifile_load(MidiFile *mf, const char *path) {
  size_t size = 0;
  void *buf = SDL_LoadFile(path, &size);
  if (!buf) { SDL_Log("midi: can't read %s: %s", path, SDL_GetError()); memset(mf, 0, sizeof *mf); return false; }
  return midifile_load_mem(mf, buf, size, path);
}

bool midifile_load_mem(MidiFile *mf, void *buf, size_t size, const char *path) {
  memset(mf, 0, sizeof *mf);
  mf->buf = buf;

  const uint8_t *p = mf->buf, *end = mf->buf + size;
  if (size < 14 || memcmp(p, "MThd", 4) || be32(p + 4) < 6) goto bad;
  int ntracks = p[10] << 8 | p[11];
  mf->division = p[12] << 8 | p[13];
  if (mf->division & 0x8000) { SDL_Log("midi: %s uses SMPTE time, unsupported", path); goto fail; }
  p += 8 + be32(p + 4);

  size_t cap = size; /* every event takes at least one byte, so this is enough */
  Sortable *tmp = malloc(cap * sizeof *tmp);
  int n = 0;
  if (!tmp) goto fail;

  for (int t = 0; t < ntracks && p + 8 <= end; t++) {
    uint32_t tlen = be32(p + 4);
    const uint8_t *q = p + 8, *tend = q + tlen;
    if (memcmp(p, "MTrk", 4) || tend > end) break;
    uint32_t tick = 0;
    uint8_t running = 0;
    while (q < tend) {
      uint32_t delta;
      if (!vlq(&q, tend, &delta) || q >= tend) break;
      tick += delta;
      MidiEvent e = { .tick = tick };
      uint8_t b = *q;
      if (b & 0x80) { q++; e.status = b; }
      else if (running) e.status = running;
      else break;

      if (e.status == 0xFF) {
        if (q >= tend) break;
        e.d1 = *q++;
        if (!vlq(&q, tend, &e.len) || q + e.len > tend) break;
        e.data = q; q += e.len;
        if (e.d1 == 0x2F) { tmp[n++] = (Sortable){ e, (uint32_t)n }; break; }
      } else if (e.status == 0xF0 || e.status == 0xF7) {
        if (!vlq(&q, tend, &e.len) || q + e.len > tend) break;
        e.data = q; q += e.len;
      } else if (e.status >= 0x80 && e.status < 0xF0) {
        running = e.status;
        int nd = (e.status & 0xF0) == 0xC0 || (e.status & 0xF0) == 0xD0 ? 1 : 2;
        if (q + nd > tend) break;
        e.d1 = q[0];
        e.d2 = nd == 2 ? q[1] : 0;
        q += nd;
      } else {
        break; /* system common/realtime don't belong in a file */
      }
      tmp[n++] = (Sortable){ e, (uint32_t)n };
    }
    p = tend;
  }

  qsort(tmp, (size_t)n, sizeof *tmp, cmp_events);
  mf->ev = malloc((size_t)(n ? n : 1) * sizeof *mf->ev);
  if (!mf->ev) { free(tmp); goto fail; }
  for (int i = 0; i < n; i++) mf->ev[i] = tmp[i].e;
  mf->count = n;
  free(tmp);
  return true;

bad:
  SDL_Log("midi: %s is not a MIDI file", path);
fail:
  midifile_free(mf);
  return false;
}

void midifile_free(MidiFile *mf) {
  SDL_free(mf->buf);
  free(mf->ev);
  memset(mf, 0, sizeof *mf);
}
