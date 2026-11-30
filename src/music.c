#include "music.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <string.h>

#include "lzhuf.h"
#include "midi_file.h"
#include "midi_out.h"

/* .MUS is plain MIDI; .PMU is LZHUF-packed MIDI. */
static bool load_song(MidiFile *mf, const char *path) {
  size_t len = SDL_strlen(path);
  if (len >= 4 && !SDL_strcasecmp(path + len - 4, ".PMU")) {
    size_t n = 0;
    uint8_t *buf = lzhuf_load_file(path, &n);
    if (!buf) { SDL_Log("music: can't unpack %s", path); SDL_zerop(mf); return false; }
    return midifile_load_mem(mf, buf, n, path);
  }
  return midifile_load(mf, path);
}

/* MT-32 preset timbre (group A = 0..63, group B = 64..127) -> nearest General MIDI program. */
static const uint8_t k_mt32_to_gm[128] = {
  0,   1,   0,   2,   4,   4,   5,   3,   16,  17,  18,  16,  16,  19,  20,  21,
  6,   6,   6,   7,   7,   7,   8,   112, 62,  62,  63,  63,  38,  38,  39,  39,
  88,  95,  52,  98,  97,  99,  14,  54,  102, 96,  53,  102, 81,  100, 14,  80,
  48,  48,  49,  45,  41,  40,  42,  42,  43,  46,  45,  24,  25,  28,  27,  104,
  32,  32,  34,  33,  36,  37,  35,  35,  73,  73,  72,  72,  74,  75,  64,  65,
  66,  67,  71,  71,  68,  69,  70,  22,  56,  59,  57,  57,  60,  60,  58,  61,
  61,  11,  11,  98,  14,  9,   14,  13,  12,  107, 107, 77,  78,  78,  76,  76,
  47,  117, 127, 118, 118, 116, 115, 119, 115, 112, 55,  124, 123, 0,   14,  117,
};

typedef struct {
  MidiFile file;
  int      pos;
  double   tick;
  uint32_t tempo; /* microseconds per quarter note */
  bool     loop, playing;
} Sequencer;

static MidiOut       s_out;
static bool          s_have_out;
static Sequencer     s_seq;
static SDL_Mutex    *s_lock;
static SDL_AudioStream *s_stream;
static SDL_Thread   *s_thread;
static SDL_AtomicInt s_thread_run;

/* ---- output with MT-32 handling ---- */

static void send_short(uint8_t st, uint8_t d1, uint8_t d2) { s_out.short_msg(s_out.ud, st, d1, d2); }

static void all_notes_off(void) {
  for (uint8_t ch = 0; ch < 16; ch++) {
    send_short(0xB0 | ch, 64, 0);  /* sustain off */
    send_short(0xB0 | ch, 123, 0); /* all notes off */
    send_short(0xB0 | ch, 120, 0); /* all sound off */
  }
}

/* MT-32 patch temporary area: 03 00 00 + part * 0x10, parts 1-8 listen on MIDI channels 2-9. */
static struct { uint8_t group, timbre; } s_part[8];

static void translate_roland(const uint8_t *body, size_t n) {
  /* body: 41 dev 16 12 a1 a2 a3 data... checksum */
  if (n < 9 || body[0] != 0x41 || body[2] != 0x16 || body[3] != 0x12) return;
  uint32_t addr = (uint32_t)body[4] << 14 | body[5] << 7 | body[6];
  const uint8_t *data = body + 7;
  size_t len = n - 8;
  const uint32_t base = 0x03u << 14;
  for (size_t i = 0; i < len; i++) {
    uint32_t a = addr + (uint32_t)i;
    if (a < base || a >= base + 8 * 0x10) continue;
    int part = (int)(a - base) / 0x10, field = (int)(a - base) % 0x10;
    uint8_t ch = (uint8_t)(part + 1);
    switch (field) {
    case 0: s_part[part].group = data[i]; break;
    case 1:
      s_part[part].timbre = data[i];
      if (s_part[part].group < 2) { /* preset banks only; memory/rhythm timbres have no GM match */
        uint8_t gm = k_mt32_to_gm[(s_part[part].group * 64 + data[i]) & 127];
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "mt32 part %d timbre %c-%02d -> GM program %d on channel %d",
                     part + 1, 'A' + s_part[part].group, data[i], gm, ch + 1);
        send_short(0xC0 | ch, gm, 0);
      }
      break;
    case 8: send_short(0xB0 | ch, 7, (uint8_t)(data[i] > 100 ? 127 : data[i] * 127 / 100)); break;
    }
  }
}

static void send_sysex(const MidiEvent *e) {
  uint8_t msg[512];
  if (e->status != 0xF0 || e->len + 1 > sizeof msg) return;
  const uint8_t *body = e->data;
  size_t n = e->len && body[e->len - 1] == 0xF7 ? e->len - 1 : e->len;
  if (n < 1 || body[0] != 0x41) return; /* non-Roland messages are for the game's own drivers */
  if (s_out.takes_mt32_sysex) {
    msg[0] = 0xF0;
    memcpy(msg + 1, body, n);
    msg[n + 1] = 0xF7;
    s_out.sysex(s_out.ud, msg, n + 2);
  } else {
    translate_roland(body, n);
  }
}

/* ---- sequencer (caller holds s_lock) ---- */

static void seq_rewind(void) {
  s_seq.pos = 0;
  s_seq.tick = 0;
  s_seq.tempo = 500000;
}

static double seq_seconds_to_next(void) {
  if (!s_seq.playing) return INFINITY;
  if (s_seq.pos >= s_seq.file.count) return 0;
  double ticks = s_seq.file.ev[s_seq.pos].tick - s_seq.tick;
  return ticks > 0 ? ticks * s_seq.tempo / (s_seq.file.division * 1e6) : 0;
}

static void seq_advance(double seconds) {
  if (s_seq.playing) s_seq.tick += seconds * s_seq.file.division * 1e6 / s_seq.tempo;
}

static void seq_dispatch(void) {
  while (s_seq.playing && s_seq.pos < s_seq.file.count && s_seq.file.ev[s_seq.pos].tick <= s_seq.tick + 1e-6) {
    const MidiEvent *e = &s_seq.file.ev[s_seq.pos++];
    if (e->status == 0xFF) {
      if (e->d1 == 0x51 && e->len == 3) s_seq.tempo = (uint32_t)e->data[0] << 16 | e->data[1] << 8 | e->data[2];
    } else if (e->status == 0xF0 || e->status == 0xF7) {
      send_sysex(e);
    } else {
      send_short(e->status, e->d1, e->d2);
    }
  }
  if (s_seq.playing && s_seq.pos >= s_seq.file.count) {
    all_notes_off();
    /* A zero-length song can't loop: it would replay forever without time passing. */
    bool can_loop = s_seq.file.count > 0 && s_seq.file.ev[s_seq.file.count - 1].tick > 0;
    if (s_seq.loop && can_loop) seq_rewind();
    else s_seq.playing = false;
  }
}

/* Wall-clock run (external MIDI port): play everything due in the next `seconds`. */
static void seq_run_time(double seconds) {
  while (seconds > 0) {
    double t = seq_seconds_to_next();
    if (t > seconds) { seq_advance(seconds); return; }
    seq_advance(t);
    seconds -= t;
    seq_dispatch();
  }
}

/* Sample-exact run (software synth): render `frames` stereo frames into `out`,
 * dispatching each event at the sample it falls on. */
static void seq_run_frames(int16_t *out, int frames) {
  const double rate = s_out.sample_rate;
  while (frames > 0) {
    double t = seq_seconds_to_next();
    int n = isinf(t) ? frames : (int)ceil(t * rate - 1e-9);
    if (n > frames) n = frames;
    if (n > 0) {
      s_out.generate(s_out.ud, out, n);
      seq_advance(n / rate);
      out += n * 2;
      frames -= n;
    }
    seq_dispatch();
  }
}

/* ---- clock 1: software synth, driven by the audio device ---- */

static void SDLCALL audio_cb(void *ud, SDL_AudioStream *stream, int additional, int total) {
  int16_t buf[2 * 1024];
  int frames_wanted = additional / 4;
  while (frames_wanted > 0) {
    int chunk = frames_wanted > 1024 ? 1024 : frames_wanted;
    SDL_LockMutex(s_lock);
    seq_run_frames(buf, chunk);
    SDL_UnlockMutex(s_lock);
    SDL_PutAudioStreamData(stream, buf, chunk * 4);
    frames_wanted -= chunk;
  }
}

/* ---- clock 2: external MIDI port, driven by a timer thread ---- */

static int SDLCALL timer_thread(void *ud) {
  Uint64 last = SDL_GetTicksNS();
  while (SDL_GetAtomicInt(&s_thread_run)) {
    SDL_DelayPrecise(1000000); /* 1 ms */
    Uint64 now = SDL_GetTicksNS();
    SDL_LockMutex(s_lock);
    seq_run_time((double)(now - last) / 1e9);
    SDL_UnlockMutex(s_lock);
    last = now;
  }
  return 0;
}

/* ---- public API ---- */

bool music_init(const MusicConfig *cfg) {
  if (cfg->backend == MUSIC_NONE) return true;
  s_lock = SDL_CreateMutex();

  if (cfg->backend == MUSIC_DEVICE) {
#ifdef _WIN32
    s_have_out = midiout_open_winmm(&s_out, cfg->midi_device, cfg->mt32);
#else
    SDL_Log("music: MIDI devices are only supported on Windows so far; using the OPL synth");
#endif
  }
  if (!s_have_out) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { SDL_Log("music: no audio: %s", SDL_GetError()); return false; }
    s_have_out = midiout_open_adlmidi(&s_out, cfg->adl_bank, 48000);
    if (!s_have_out) return false;
  }

  if (s_out.generate) {
    SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, s_out.sample_rate };
    s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_cb, NULL);
    if (!s_stream) { SDL_Log("music: can't open audio: %s", SDL_GetError()); return false; }
    SDL_ResumeAudioStreamDevice(s_stream);
  } else {
    SDL_SetAtomicInt(&s_thread_run, 1);
    s_thread = SDL_CreateThread(timer_thread, "midi", NULL);
  }
  return true;
}

void music_shutdown(void) {
  if (!s_have_out) return;
  if (s_stream) SDL_DestroyAudioStream(s_stream);
  if (s_thread) { SDL_SetAtomicInt(&s_thread_run, 0); SDL_WaitThread(s_thread, NULL); }
  all_notes_off();
  s_out.close(s_out.ud);
  midifile_free(&s_seq.file);
  SDL_DestroyMutex(s_lock);
  s_have_out = false;
  s_stream = NULL;
  s_thread = NULL;
}

bool music_play(const char *path, bool loop) {
  if (!s_have_out) return false;
  MidiFile mf;
  if (!load_song(&mf, path)) return false;
  SDL_LockMutex(s_lock);
  all_notes_off();
  midifile_free(&s_seq.file);
  s_seq.file = mf;
  s_seq.loop = loop;
  s_seq.playing = true;
  seq_rewind();
  SDL_UnlockMutex(s_lock);
  return true;
}

void music_stop(void) {
  if (!s_have_out) return;
  SDL_LockMutex(s_lock);
  s_seq.playing = false;
  all_notes_off();
  SDL_UnlockMutex(s_lock);
}

bool music_render_wav(const char *song, const char *wav_path, int adl_bank) {
  if (s_have_out) return false;
  MidiFile mf;
  if (!load_song(&mf, song)) return false;
  if (!midiout_open_adlmidi(&s_out, adl_bank, 48000)) { midifile_free(&mf); return false; }
  s_have_out = true;
  s_seq = (Sequencer){ .file = mf, .playing = true };
  seq_rewind();

  SDL_IOStream *io = SDL_IOFromFile(wav_path, "wb");
  bool ok = io != NULL;
  if (ok) {
    uint8_t hdr[44] = "RIFF....WAVEfmt ";
    SDL_WriteIO(io, hdr, sizeof hdr); /* placeholder, rewritten at the end */
    int16_t buf[2 * 1024];
    uint32_t frames = 0, tail = 48000; /* keep one second after the end for release tails */
    while (s_seq.playing || tail > 0) {
      bool was_playing = s_seq.playing;
      seq_run_frames(buf, 1024);
      if (!was_playing) tail = tail > 1024 ? tail - 1024 : 0;
      SDL_WriteIO(io, buf, sizeof buf);
      frames += 1024;
      if (frames > 48000u * 600) break; /* 10 minute cap */
    }
    uint32_t data = frames * 4;
    SDL_SeekIO(io, 0, SDL_IO_SEEK_SET);
    SDL_WriteIO(io, "RIFF", 4); SDL_WriteU32LE(io, 36 + data);
    SDL_WriteIO(io, "WAVEfmt ", 8); SDL_WriteU32LE(io, 16);
    SDL_WriteU16LE(io, 1); SDL_WriteU16LE(io, 2); SDL_WriteU32LE(io, 48000);
    SDL_WriteU32LE(io, 48000 * 4); SDL_WriteU16LE(io, 4); SDL_WriteU16LE(io, 16);
    SDL_WriteIO(io, "data", 4); SDL_WriteU32LE(io, data);
    ok = SDL_CloseIO(io);
  }
  s_out.close(s_out.ud);
  midifile_free(&s_seq.file);
  s_have_out = false;
  return ok;
}

bool music_is_playing(void) {
  if (!s_have_out) return false;
  SDL_LockMutex(s_lock);
  bool p = s_seq.playing;
  SDL_UnlockMutex(s_lock);
  return p;
}
