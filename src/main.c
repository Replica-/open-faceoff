#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "midi_out.h"
#include "music.h"
#include "video.h"

static char s_data_dir[1024];

/* The original files live in a folder holding FACEOFF.EXE: --data DIR, the
 * current directory, or a game/ folder next to (or above) the executable. */
static bool find_data_dir(const char *forced) {
  const char *base = SDL_GetBasePath();
  char cand[6][1024];
  int n = 0;
  if (forced) SDL_snprintf(cand[n++], sizeof cand[0], "%s/", forced);
  SDL_snprintf(cand[n++], sizeof cand[0], "./");
  SDL_snprintf(cand[n++], sizeof cand[0], "game/");
  if (base) {
    SDL_snprintf(cand[n++], sizeof cand[0], "%sgame/", base);
    SDL_snprintf(cand[n++], sizeof cand[0], "%s../../game/", base); /* build/<type>/faceoff.exe */
  }
  for (int i = 0; i < n; i++) {
    char probe[1100];
    SDL_snprintf(probe, sizeof probe, "%sFACEOFF.EXE", cand[i]);
    if (SDL_GetPathInfo(probe, NULL)) {
      SDL_strlcpy(s_data_dir, cand[i], sizeof s_data_dir);
      return true;
    }
    if (forced) break;
  }
  return false;
}

static void data_path(char *out, size_t size, const char *name) { SDL_snprintf(out, size, "%s%s", s_data_dir, name); }

/* Jukebox until the game's own music cues are reimplemented. */
static const char *k_tracks[] = {
  "FACEOFF.MUS", "ANTHEM.MUS", "CHARGE1.MUS", "CHARGE4.MUS", "MARCH1.MUS",
  "MARCH2.MUS", "FGT_INTR.MUS", "FGT_WIN.MUS", "FGT_LOST.MUS",
};
#define NUM_TRACKS ((int)(sizeof k_tracks / sizeof k_tracks[0]))

static void play_track(int i) {
  char path[1100];
  data_path(path, sizeof path, k_tracks[i]);
  if (music_play(path, false)) SDL_Log("music: %s", k_tracks[i]);
}

static void usage(void) {
  SDL_Log("usage: faceoff [options]\n"
          "  --data DIR        folder with the original game files\n"
          "  --music opl       built-in OPL3 FM synth (default)\n"
          "  --music midi      a MIDI output device (Windows)\n"
          "  --music none      no music\n"
          "  --midi-device N   which MIDI device (see --list-midi); default is the system default\n"
          "  --mt32            the MIDI device is an MT-32 or Munt: send the game's MT-32 SysEx as-is\n"
          "  --opl-bank N      libADLMIDI instrument bank (default 0)\n"
          "  --list-midi       list MIDI output devices and exit\n"
          "  --render-wav SONG OUT.wav   render a song through the OPL synth and exit");
}

int main(int argc, char **argv) {
  MusicConfig mcfg = { .backend = MUSIC_OPL, .adl_bank = 0, .midi_device = -1 };
  const char *data_arg = NULL;

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--data") && next) data_arg = argv[++i];
    else if (!strcmp(a, "--music") && next) {
      i++;
      if (!strcmp(next, "opl")) mcfg.backend = MUSIC_OPL;
      else if (!strcmp(next, "midi")) mcfg.backend = MUSIC_DEVICE;
      else if (!strcmp(next, "none")) mcfg.backend = MUSIC_NONE;
      else { usage(); return 2; }
    }
    else if (!strcmp(a, "--midi-device") && next) { mcfg.midi_device = atoi(argv[++i]); mcfg.backend = MUSIC_DEVICE; }
    else if (!strcmp(a, "--mt32")) { mcfg.mt32 = true; mcfg.backend = MUSIC_DEVICE; }
    else if (!strcmp(a, "--opl-bank") && next) mcfg.adl_bank = atoi(argv[++i]);
    else if (!strcmp(a, "--render-wav") && i + 2 < argc) {
      bool ok = music_render_wav(argv[i + 1], argv[i + 2], mcfg.adl_bank);
      SDL_Log("%s %s -> %s", ok ? "rendered" : "FAILED", argv[i + 1], argv[i + 2]);
      return ok ? 0 : 1;
    }
    else if (!strcmp(a, "--list-midi")) {
#ifdef _WIN32
      midiout_list_winmm();
#else
      SDL_Log("MIDI devices are only supported on Windows so far");
#endif
      return 0;
    }
    else { usage(); return 2; }
  }

  if (!find_data_dir(data_arg)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Face Off!",
                             "Can't find the original game files (FACEOFF.EXE).\n"
                             "Put them in a 'game' folder or pass --data DIR.", NULL);
    return 1;
  }

  if (!vid_init("Face Off!")) return 1;
  vid_set_widescreen(true);
  game_init();

  if (!music_init(&mcfg)) SDL_Log("music: disabled");
  int track = 0;
  play_track(track);

  const double tick_seconds = 1.0 / GAME_TICK_HZ;
  const double freq = (double)SDL_GetPerformanceFrequency();
  Uint64 last = SDL_GetPerformanceCounter();
  double accum = 0.0;
  bool running = true;

  while (running) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_EVENT_QUIT) running = false;
      if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
        switch (ev.key.key) {
        case SDLK_ESCAPE: running = false; break;
        case SDLK_F11: vid_toggle_fullscreen(); break;
        case SDLK_F2: vid_set_widescreen(!vid_is_widescreen()); break;
        case SDLK_M: track = (track + 1) % NUM_TRACKS; play_track(track); break;
        case SDLK_N: music_stop(); break;
        default: break;
        }
      }
    }

    Uint64 now = SDL_GetPerformanceCounter();
    accum += (double)(now - last) / freq;
    last = now;
    if (accum > 0.25) accum = 0.25; /* don't spiral after a stall */

    while (accum >= tick_seconds) {
      game_tick();
      accum -= tick_seconds;
    }

    game_render(accum / tick_seconds);
    vid_present();
  }

  music_shutdown();
  vid_shutdown();
  return 0;
}
