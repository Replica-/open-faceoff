/* Sound effects: the PC-speaker sequencer of 0dfe:bb25..bc21.
 *
 * 0dfe:bb80 (bx = DS table): table = priority byte, then records {ticks, PIT divisor (word)},
 * ended by a 0 tick count. It starts the table if the priority is 0x7f, nothing plays
 * (DS:6013 == 0), or it is higher (signed) than the playing one (DS:6015), and installs
 * 0dfe:bbd6 as the per-tick handler (DS:600c) with the record pointer DS:600a and the
 * countdown DS:6017 = 1. The timer ISR calls 0dfe:bb49 every 60 Hz game tick; bbd6 counts
 * down and on 0 reads the next record: countdown = ticks, 0dfe:bbf9 programs PIT channel 2
 * (mode 3 square wave, 1193182 / divisor Hz) and enables the speaker (port 0x61 | 3) unless
 * the sound is off (DS:6012, Ctrl+S). A 0 record ends the effect: bb49 turns the speaker off
 * (0dfe:bb38; with the internal-speaker music driver, DS:9a62, it gives the speaker back to
 * the music instead) and clears DS:6013.
 *
 * The effects go to the speaker whatever music driver is chosen, so the port synthesizes
 * the square wave with its own SDL audio stream, sequenced at 60 Hz in sample time. */
#include "sfx.h"

#include <SDL3/SDL.h>
#include <string.h>

#include "dsmem.h"

bool g_opt_sfx = true;

#define RATE      48000
#define TICK_LEN  (RATE / 60)    /* samples per 60 Hz tick */
#define AMP       3500.0f        /* modest: ~11% of full scale */
#define PIT_HZ    1193182.0

typedef struct { uint8_t ticks; uint16_t div; } SfxNote;

/* The tables live in the game's DS (read from the user's EXE through g_ds, never copied
 * into the source): whistle 0c90, stick on puck 0cec, fighter down 0cf7, check/fall 0d17,
 * puck pickup 0d2b, slap shot 0d33, goal horn 0d4a. */
static const uint16_t k_table_ds[SFX_COUNT] = {
  [SFX_WHISTLE] = 0x0c90, [SFX_PUCK] = 0x0cec, [SFX_FALL] = 0x0cf7, [SFX_CHECK] = 0x0d17,
  [SFX_PICKUP] = 0x0d2b, [SFX_SLAPSHOT] = 0x0d33, [SFX_HORN] = 0x0d4a,
};

#define MAX_NOTES 128

/* Table at DS:off: priority byte, then {ticks, divisor word} records up to a 0 tick count. */
static int load_table(uint16_t off, SfxNote *notes, int8_t *prio) {
  *prio = ds_s8(off);
  unsigned p = off + 1u;
  int n = 0;
  while (n < MAX_NOTES && ds_u8(p) != 0) {
    notes[n].ticks = ds_u8(p);
    notes[n].div = ds_u16(p + 1);
    n++;
    p += 3;
  }
  return n;
}

/* Sequencer + speaker state (DS:600a..6017). */
typedef struct {
  SfxNote notes[MAX_NOTES]; /* the playing table (600a) */
  int     n;
  int     pos;
  int     wait;         /* 6017 */
  bool    active;       /* 6013 */
  int8_t  prio;         /* 6015 */
  bool    muted;        /* 6012 */
  bool    speaker;      /* 6014 */
  double  freq;         /* from 6010 */
  int     tick_left;    /* samples to the next 60 Hz tick */
  double  phase;
} Sfx;

static Sfx s_sfx = { .prio = -128, .tick_left = TICK_LEN };
static SDL_AudioStream *s_stream;
static bool s_tried;

static void seq_start(Sfx *s, uint16_t ds_table) {
  int8_t prio = ds_s8(ds_table);
  if (prio != 0x7f && s->active && prio <= s->prio) return;          /* bb80 / bbb1 */
  s->n = load_table(ds_table, s->notes, &prio);
  s->pos = 0; s->wait = 1;
  s->active = true; s->prio = prio;
}

static void seq_tick(Sfx *s) {                                       /* bb49 -> bbd6 */
  if (!s->active) return;
  if (--s->wait > 0) return;
  if (s->pos >= s->n) { s->speaker = false; s->active = false; return; } /* bb38 */
  const SfxNote *nt = &s->notes[s->pos++];
  s->wait = nt->ticks;
  s->freq = PIT_HZ / (nt->div ? nt->div : 65536);                    /* bbf9 */
  if (!s->muted) s->speaker = true;
}

/* Square wave, box-filtered over each sample (integral of +-1 over the sample period). */
static double sq_int(double x) { double r = x - SDL_floor(x); return r < 0.5 ? r : 1.0 - r; }

static void synth(Sfx *s, int16_t *out, int n) {
  for (int i = 0; i < n; i++) {
    if (--s->tick_left <= 0) { s->tick_left = TICK_LEN; seq_tick(s); }
    if (!s->speaker) { out[i] = 0; continue; }
    double dp = s->freq / RATE, p0 = s->phase, p1 = p0 + dp;
    double v = dp > 0.5 ? 0.0 : (sq_int(p1) - sq_int(p0)) / dp; /* > Nyquist: inaudible */
    s->phase = p1 - SDL_floor(p1);
    out[i] = (int16_t)(v * AMP);
  }
}

static void SDLCALL audio_cb(void *ud, SDL_AudioStream *stream, int additional, int total) {
  (void)ud; (void)total;
  int16_t buf[512];
  int frames = additional / 2;
  while (frames > 0) {
    int chunk = frames < (int)SDL_arraysize(buf) ? frames : (int)SDL_arraysize(buf);
    synth(&s_sfx, buf, chunk);
    SDL_PutAudioStreamData(stream, buf, chunk * 2);
    frames -= chunk;
  }
}

static bool ensure_stream(void) {
  if (s_stream) return true;
  if (s_tried || !g_opt_sfx || !SDL_WasInit(SDL_INIT_VIDEO)) return false; /* headless: silent */
  s_tried = true;
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { SDL_Log("sfx: no audio: %s", SDL_GetError()); return false; }
  SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, RATE };
  s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_cb, NULL);
  if (!s_stream) { SDL_Log("sfx: can't open audio: %s", SDL_GetError()); return false; }
  SDL_ResumeAudioStreamDevice(s_stream);
  return true;
}

void sfx_play_ds(uint16_t ds_table) {
  if (!ensure_stream()) return;
  SDL_LockAudioStream(s_stream);
  seq_start(&s_sfx, ds_table);
  SDL_UnlockAudioStream(s_stream);
}

void sfx_play(SfxId id) {
  if ((unsigned)id < SFX_COUNT) sfx_play_ds(k_table_ds[id]);
}

void sfx_stop(void) {                                                /* bb25 */
  if (!s_stream) return;
  SDL_LockAudioStream(s_stream);
  s_sfx.speaker = false; s_sfx.active = false; s_sfx.prio = -128;
  SDL_UnlockAudioStream(s_stream);
}

bool sfx_toggle_mute(void) {                                         /* bc22 */
  bool m;
  if (s_stream) SDL_LockAudioStream(s_stream);
  m = s_sfx.muted = !s_sfx.muted;
  if (m) { s_sfx.speaker = false; s_sfx.active = false; s_sfx.prio = -128; }
  if (s_stream) SDL_UnlockAudioStream(s_stream);
  return m;
}

bool sfx_render_wav(SfxId id, const char *wav_path) {
  if ((unsigned)id >= SFX_COUNT) return false;
  static Sfx s;
  memset(&s, 0, sizeof s);
  s.prio = -128;
  s.tick_left = TICK_LEN;
  seq_start(&s, k_table_ds[id]);
  int frames = 0;
  for (int i = 0; i < s.n; i++) frames += s.notes[i].ticks;
  frames = (frames + 2 + 15) * TICK_LEN;                             /* + 1/4 s of silence */
  int16_t *pcm = SDL_malloc((size_t)frames * 2);
  if (!pcm) return false;
  synth(&s, pcm, frames);
  SDL_IOStream *io = SDL_IOFromFile(wav_path, "wb");
  bool ok = io != NULL;
  if (io) {
    Uint32 data = (Uint32)frames * 2;
    SDL_WriteIO(io, "RIFF", 4); SDL_WriteU32LE(io, 36 + data);
    SDL_WriteIO(io, "WAVEfmt ", 8); SDL_WriteU32LE(io, 16);
    SDL_WriteU16LE(io, 1); SDL_WriteU16LE(io, 1); SDL_WriteU32LE(io, RATE);
    SDL_WriteU32LE(io, RATE * 2); SDL_WriteU16LE(io, 2); SDL_WriteU16LE(io, 16);
    SDL_WriteIO(io, "data", 4); SDL_WriteU32LE(io, data);
    ok = SDL_WriteIO(io, pcm, data) == data;
    ok = SDL_CloseIO(io) && ok;
  }
  SDL_free(pcm);
  return ok;
}
