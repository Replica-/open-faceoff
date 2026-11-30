#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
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
  "HOCKEY.PMU", "COACH.PMU", "ROUND.PMU", "FIGHT.PMU", "VICTORY.PMU",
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
          "  --music adlib     built-in OPL3 synth with the game's own AdLib instruments (default)\n"
          "  --music opl       built-in OPL3 synth with a General MIDI bank\n"
          "  --music midi      a MIDI output device (Windows)\n"
          "  --music none      no music\n"
          "  --midi-device N   which MIDI device (see --list-midi); default is the system default\n"
          "  --mt32            the MIDI device is an MT-32 or Munt: send the game's MT-32 SysEx as-is\n"
          "  --opl-bank N      libADLMIDI instrument bank (default 0)\n"
          "  --list-midi       list MIDI output devices and exit\n"
          "  --render-wav SONG OUT.wav   render a song through the OPL synth and exit\n"
          "                    (put --music opl before it for the General MIDI bank)\n"
          "  --headless        no window, no audio: run a fixed number of frames and exit\n"
          "  --frames N        headless: frames to run (default 120)\n"
          "  --fps N           headless: simulated display rate (default 60)\n"
          "  --size WxH        headless: pretend display size for widescreen (default 1920x1080)\n"
          "  --narrow          4:3 only (no widescreen)\n"
          "  --screenshot P.bmp  headless: save the last frame\n"
          "  --shot-every K    headless: also save every K-th frame as P_0000.bmp ...");
}

typedef struct {
  bool headless, narrow;
  int frames, fps, out_w, out_h, shot_every;
  const char *screenshot;
} RunConfig;

static void save_numbered(const char *path, int frame) {
  char buf[1200];
  const char *dot = strrchr(path, '.');
  int stem = dot ? (int)(dot - path) : (int)strlen(path);
  SDL_snprintf(buf, sizeof buf, "%.*s_%04d.bmp", stem, path, frame);
  vid_save_bmp(buf);
}

/* Deterministic run: the clock advances exactly 1/fps per frame. */
static int run_headless(const RunConfig *rc) {
  const double tick_seconds = 1.0 / GAME_TICK_HZ, frame_seconds = 1.0 / rc->fps;
  double accum = 0.0;
  int ticks = 0;
  for (int f = 0; f < rc->frames; f++) {
    accum += frame_seconds;
    while (accum >= tick_seconds) { game_tick(); ticks++; accum -= tick_seconds; }
    game_render(accum / tick_seconds);
    if (rc->screenshot && rc->shot_every > 0 && f % rc->shot_every == 0) save_numbered(rc->screenshot, f);
    if (f + 1 < rc->frames) vid_present(); /* applies widescreen width for the next frame */
  }
  SDL_Log("headless: %d frames at %d fps, %d ticks, framebuffer %dx%d, checksum %08x",
          rc->frames, rc->fps, ticks, g_fb.width, VID_H, vid_checksum());
  if (rc->screenshot) {
    if (!vid_save_bmp(rc->screenshot)) return 1;
    SDL_Log("headless: saved %s", rc->screenshot);
  }
  return 0;
}

int main(int argc, char **argv) {
  MusicConfig mcfg = { .backend = MUSIC_ADLIB, .adl_bank = 0, .midi_device = -1 };
  const char *data_arg = NULL;
  RunConfig rc = { .frames = 120, .fps = 60, .out_w = 1920, .out_h = 1080 };

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--data") && next) data_arg = argv[++i];
    else if (!strcmp(a, "--headless")) rc.headless = true;
    else if (!strcmp(a, "--narrow")) rc.narrow = true;
    else if (!strcmp(a, "--frames") && next) rc.frames = atoi(argv[++i]);
    else if (!strcmp(a, "--fps") && next) rc.fps = atoi(argv[++i]) > 0 ? atoi(argv[i]) : 60;
    else if (!strcmp(a, "--size") && next) { i++; if (sscanf(next, "%dx%d", &rc.out_w, &rc.out_h) != 2) { usage(); return 2; } }
    else if (!strcmp(a, "--screenshot") && next) rc.screenshot = argv[++i];
    else if (!strcmp(a, "--shot-every") && next) rc.shot_every = atoi(argv[++i]);
    else if (!strcmp(a, "--music") && next) {
      i++;
      if (!strcmp(next, "adlib")) mcfg.backend = MUSIC_ADLIB;
      else if (!strcmp(next, "opl")) mcfg.backend = MUSIC_OPL;
      else if (!strcmp(next, "midi")) mcfg.backend = MUSIC_DEVICE;
      else if (!strcmp(next, "none")) mcfg.backend = MUSIC_NONE;
      else { usage(); return 2; }
    }
    else if (!strcmp(a, "--midi-device") && next) { mcfg.midi_device = atoi(argv[++i]); mcfg.backend = MUSIC_DEVICE; }
    else if (!strcmp(a, "--mt32")) { mcfg.mt32 = true; mcfg.backend = MUSIC_DEVICE; }
    else if (!strcmp(a, "--opl-bank") && next) mcfg.adl_bank = atoi(argv[++i]);
    else if (!strcmp(a, "--render-wav") && i + 2 < argc) {
      bool ok = music_render_wav(argv[i + 1], argv[i + 2], &mcfg);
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
    if (rc.headless) { SDL_Log("can't find the original game files (FACEOFF.EXE); pass --data DIR"); return 1; }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Face Off!",
                             "Can't find the original game files (FACEOFF.EXE).\n"
                             "Put them in a 'game' folder or pass --data DIR.", NULL);
    return 1;
  }

  if (rc.headless) {
    vid_init_headless(rc.out_w, rc.out_h);
    vid_set_widescreen(!rc.narrow);
    if (!game_init(s_data_dir)) return 1;
    int rcode = run_headless(&rc);
    game_shutdown();
    vid_shutdown();
    return rcode;
  }

  if (!vid_init("Face Off!")) return 1;
  vid_set_widescreen(!rc.narrow);
  if (!game_init(s_data_dir)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Face Off!", "Can't load the game's graphics (MAINRINK.PMC / PLAYERS.PMS).", NULL);
    return 1;
  }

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
  game_shutdown();
  vid_shutdown();
  return 0;
}
