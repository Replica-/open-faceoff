#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "joystick.h"
#include "midi_out.h"
#include "match.h"
#include "music.h"
#include "sfx.h"
#include "team_colors.h"
#include "ui.h"
#include "video.h"

static char s_data_dir[1024];

static bool has_game_files(const char *dir) {  /* dir ends with a separator */
  char probe[1100];
  SDL_snprintf(probe, sizeof probe, "%sFACEOFF.EXE", dir);
  return SDL_GetPathInfo(probe, NULL);
}

/* The folder picked at the first start is remembered in the user's preferences folder. */
static void saved_dir_file(char *out, size_t n) {
  out[0] = 0;
  char *pref = SDL_GetPrefPath("open-faceoff", "faceoff");
  if (!pref) return;
  SDL_snprintf(out, n, "%sdatadir.txt", pref);
  SDL_free(pref);
}

static bool load_saved_dir(char *out, size_t n) {
  char file[1100];
  saved_dir_file(file, sizeof file);
  if (!file[0]) return false;
  size_t len = 0;
  char *s = (char *)SDL_LoadFile(file, &len);
  if (!s) return false;
  while (len && (s[len - 1] == '\n' || s[len - 1] == '\r')) s[--len] = 0;
  SDL_strlcpy(out, s, n);
  SDL_free(s);
  return out[0] != 0;
}

static void save_dir(const char *dir) {
  char file[1100];
  saved_dir_file(file, sizeof file);
  if (file[0] && !SDL_SaveFile(file, dir, SDL_strlen(dir))) SDL_Log("can't save %s: %s", file, SDL_GetError());
}

/* The original files live in a folder holding FACEOFF.EXE: --data DIR, the
 * current directory, a game/ folder next to (or above) the executable, or the folder
 * chosen at an earlier start. */
static bool find_data_dir(const char *forced) {
  const char *base = SDL_GetBasePath();
  char cand[7][1024];
  int n = 0;
  if (forced) SDL_snprintf(cand[n++], sizeof cand[0], "%s/", forced);
  SDL_snprintf(cand[n++], sizeof cand[0], "./");
  SDL_snprintf(cand[n++], sizeof cand[0], "game/");
  if (base) {
    SDL_snprintf(cand[n++], sizeof cand[0], "%sgame/", base);
    SDL_snprintf(cand[n++], sizeof cand[0], "%s../../game/", base); /* build/<type>/faceoff.exe */
  }
  if (!forced && load_saved_dir(cand[n], sizeof cand[0])) n++;
  for (int i = 0; i < n; i++) {
    if (has_game_files(cand[i])) {
      SDL_strlcpy(s_data_dir, cand[i], sizeof s_data_dir);
      return true;
    }
    if (forced) break;
  }
  return false;
}

/* No game files found: ask for the folder (SDL's native folder picker), check it and
 * remember it. Returns false when the player quits. */
typedef struct { bool done; char path[1024]; } FolderPick;

static void SDLCALL folder_picked(void *ud, const char *const *list, int filter) {
  FolderPick *fp = (FolderPick *)ud;
  (void)filter;
  fp->path[0] = 0;
  if (list && list[0]) SDL_strlcpy(fp->path, list[0], sizeof fp->path);
  fp->done = true;
}

static bool prompt_data_dir(void) {
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return false;
  const char *msg =
    "Face Off! needs the original game files from the 1989 DOS game\n"
    "(the folder with FACEOFF.EXE and its .PMC / .PMS / .MUS files).\n\n"
    "Choose that folder now? It will be remembered.";
  for (;;) {
    const SDL_MessageBoxButtonData buttons[] = {
      { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit" },
      { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose folder..." },
    };
    const SDL_MessageBoxData box = { SDL_MESSAGEBOX_INFORMATION, NULL, "Face Off! - game files", msg,
                                     2, buttons, NULL };
    int hit = 0;
    if (!SDL_ShowMessageBox(&box, &hit) || hit != 1) return false;
    FolderPick fp = { 0 };
    SDL_ShowOpenFolderDialog(folder_picked, &fp, NULL, NULL, false);
    while (!fp.done) {
      SDL_Event ev;
      while (SDL_PollEvent(&ev)) if (ev.type == SDL_EVENT_QUIT) return false;
      SDL_Delay(20);
    }
    if (!fp.path[0]) continue;                   /* cancelled: ask again */
    char dir[1100];
    size_t len = SDL_strlen(fp.path);
    bool sep = len && (fp.path[len - 1] == '/' || fp.path[len - 1] == '\\');
    SDL_snprintf(dir, sizeof dir, "%s%s", fp.path, sep ? "" : "/");
    if (has_game_files(dir)) {
      SDL_strlcpy(s_data_dir, dir, sizeof s_data_dir);
      save_dir(dir);
      return true;
    }
    msg = "That folder doesn't have FACEOFF.EXE.\n\n"
          "Choose the folder of the original DOS game (with FACEOFF.EXE).";
  }
}

/* SDL key -> the BIOS keyboard word (scancode << 8 | ASCII) the original reads
 * through INT 16h. 0 = not a game key. */
static int key_to_bios(SDL_Keycode k, SDL_Keymod mod) {
  switch (k) {
  case SDLK_ESCAPE: return KEY_ESC;
  case SDLK_RETURN: case SDLK_KP_ENTER: return (mod & SDL_KMOD_CTRL) ? 0x1c0a : KEY_ENTER;
  case SDLK_BACKSPACE: return KEY_BKSP;
  case SDLK_TAB: return 0x0f09;
  case SDLK_UP: return KEY_UP;
  case SDLK_DOWN: return KEY_DOWN;
  case SDLK_LEFT: return KEY_LEFT;
  case SDLK_RIGHT: return KEY_RIGHT;
  case SDLK_DELETE: return KEY_DEL;
  case SDLK_KP_MINUS: return 0x4a2d;
  case SDLK_KP_PLUS: return 0x4e2b;
  default: break;
  }
  if (k >= 32 && k < 127) {
    int c = (int)k;
    if ((mod & SDL_KMOD_SHIFT) && c >= 'a' && c <= 'z') c -= 32;
    return c;
  }
  return 0;
}

static int key_by_name(const char *s) {
  static const struct { const char *name; int key; } names[] = {
    { "esc", KEY_ESC }, { "enter", KEY_ENTER }, { "space", ' ' }, { "up", KEY_UP }, { "down", KEY_DOWN },
    { "left", KEY_LEFT }, { "right", KEY_RIGHT }, { "bksp", KEY_BKSP }, { "del", KEY_DEL },
  };
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    if (!strcmp(s, names[i].name)) return names[i].key;
  return (unsigned char)s[0];
}

static void usage(void) {
  SDL_Log("usage: faceoff [options]\n"
          "  --data DIR        folder with the original game files\n"
          "  --music adlib     built-in OPL3 synth with the game's own AdLib instruments (default)\n"
          "  --music opl       built-in OPL3 synth with a General MIDI bank\n"
          "  --music midi      a MIDI output device (Windows)\n"
          "  --music none      no music\n"
          "  --sfx none        no sound effects (PC speaker)\n"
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
          "  --narrow          4:3 only (no widescreen; F12 toggles)\n"
          "  --max-fps N       frame rate cap (default 60, 0 = unlimited)\n"
          "  --original-colors the original two uniform sets instead of per-team jerseys\n"
          "  --no-interp       show each game step as is (the original's ~9 fps pacing in play)\n"
          "  --screenshot P.bmp  headless: save the last frame\n"
          "  --shot-every K    headless: also save every K-th frame as P_0000.bmp ...\n"
          "  --press F:KEY     headless: press KEY at frame F (a character, or esc enter space up down\n"
          "                    left right bksp del); repeatable\n"
          "  --hold A:B:KEY    headless: hold KEY from frame A to B (up down left right ins enter space\n"
          "                    bksp tab lshift home end pgup pgdn, or a letter); repeatable");
}

#define MAX_PRESSES 512
typedef struct {
  bool headless, narrow, dump;
  int max_fps;
  int frames, fps, out_w, out_h, shot_every;
  const char *screenshot;
  int npress, press_frame[MAX_PRESSES], press_key[MAX_PRESSES];
  int nhold, hold_from[64], hold_to[64], hold_scancode[64];
} RunConfig;

/* --hold FROM:TO:KEY: key down at frame FROM, up at TO (held keys for the match). */
static bool parse_hold(RunConfig *rc, const char *s) {
  int from, to;
  char key[16];
  if (rc->nhold >= 64 || sscanf(s, "%d:%d:%15s", &from, &to, key) != 3) return false;
  static const struct { const char *name; SDL_Scancode sc; } names[] = {
    { "up", SDL_SCANCODE_UP }, { "down", SDL_SCANCODE_DOWN }, { "left", SDL_SCANCODE_LEFT },
    { "right", SDL_SCANCODE_RIGHT }, { "ins", SDL_SCANCODE_INSERT }, { "enter", SDL_SCANCODE_RETURN },
    { "space", SDL_SCANCODE_SPACE }, { "bksp", SDL_SCANCODE_BACKSPACE }, { "tab", SDL_SCANCODE_TAB },
    { "lshift", SDL_SCANCODE_LSHIFT }, { "home", SDL_SCANCODE_HOME }, { "end", SDL_SCANCODE_END },
    { "pgup", SDL_SCANCODE_PAGEUP }, { "pgdn", SDL_SCANCODE_PAGEDOWN },
    { "f1", SDL_SCANCODE_F1 }, { "f2", SDL_SCANCODE_F2 },
  };
  SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    if (!strcmp(key, names[i].name)) sc = names[i].sc;
  if (sc == SDL_SCANCODE_UNKNOWN && key[0] >= 'a' && key[0] <= 'z' && !key[1]) sc = (SDL_Scancode)(SDL_SCANCODE_A + key[0] - 'a');
  if (sc == SDL_SCANCODE_UNKNOWN) return false;
  rc->hold_from[rc->nhold] = from;
  rc->hold_to[rc->nhold] = to;
  rc->hold_scancode[rc->nhold++] = (int)sc;
  return true;
}

static bool parse_press(RunConfig *rc, const char *s) {
  int frame;
  char key[16];
  if (rc->npress >= MAX_PRESSES || sscanf(s, "%d:%15s", &frame, key) != 2) return false;
  rc->press_frame[rc->npress] = frame;
  rc->press_key[rc->npress++] = key_by_name(key);
  return true;
}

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
  for (int f = 0; f < rc->frames && !game_wants_exit(); f++) {
    joystick_headless_frame(f); /* FACEOFF_JOY pad script */
    for (int h = 0; h < rc->nhold; h++) {
      if (rc->hold_from[h] == f) game_key_event(rc->hold_scancode[h], true);
      if (rc->hold_to[h] == f) game_key_event(rc->hold_scancode[h], false);
    }
    for (int p = 0; p < rc->npress; p++)
      if (rc->press_frame[p] == f) { SDL_Log("headless: frame %d press %d (state %s)", f, rc->press_key[p], game_state_name()); game_key(rc->press_key[p]); }
    accum += frame_seconds;
    while (accum >= tick_seconds) { game_tick(); ticks++; accum -= tick_seconds; }
    game_render(accum / tick_seconds);
    if (rc->screenshot && rc->shot_every > 0 && f % rc->shot_every == 0) save_numbered(rc->screenshot, f);
    if (f + 1 < rc->frames) vid_present(); /* applies widescreen width for the next frame */
  }
  SDL_Log("headless: %d frames at %d fps, %d ticks, state %s, framebuffer %dx%d, checksum %08x",
          rc->frames, rc->fps, ticks, game_state_name(), g_fb.width, VID_H, vid_checksum());
  if (rc->dump) match_dump();
  if (rc->screenshot) {
    if (!vid_save_bmp(rc->screenshot)) return 1;
    SDL_Log("headless: saved %s", rc->screenshot);
  }
  return 0;
}

int main(int argc, char **argv) {
  MusicConfig mcfg = { .backend = MUSIC_ADLIB, .adl_bank = 0, .midi_device = -1 };
  const char *data_arg = NULL;
  RunConfig rc = { .frames = 120, .fps = 60, .out_w = 1920, .out_h = 1080, .max_fps = 60 };

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *next = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--data") && next) data_arg = argv[++i];
    else if (!strcmp(a, "--headless")) rc.headless = true;
    else if (!strcmp(a, "--narrow")) rc.narrow = true;
    else if (!strcmp(a, "--max-fps") && next) rc.max_fps = atoi(argv[++i]);
    else if (!strcmp(a, "--original-colors")) g_opt_team_colors = false;
    else if (!strcmp(a, "--no-interp")) g_opt_interpolate = false;
    else if (!strcmp(a, "--frames") && next) rc.frames = atoi(argv[++i]);
    else if (!strcmp(a, "--fps") && next) rc.fps = atoi(argv[++i]) > 0 ? atoi(argv[i]) : 60;
    else if (!strcmp(a, "--size") && next) { i++; if (sscanf(next, "%dx%d", &rc.out_w, &rc.out_h) != 2) { usage(); return 2; } }
    else if (!strcmp(a, "--screenshot") && next) rc.screenshot = argv[++i];
    else if (!strcmp(a, "--shot-every") && next) rc.shot_every = atoi(argv[++i]);
    else if (!strcmp(a, "--press") && next) { if (!parse_press(&rc, argv[++i])) { usage(); return 2; } }
    else if (!strcmp(a, "--dump-players")) rc.dump = true;
    else if (!strcmp(a, "--hold") && next) { if (!parse_hold(&rc, argv[++i])) { usage(); return 2; } }
    else if (!strcmp(a, "--music") && next) {
      i++;
      if (!strcmp(next, "adlib")) mcfg.backend = MUSIC_ADLIB;
      else if (!strcmp(next, "opl")) mcfg.backend = MUSIC_OPL;
      else if (!strcmp(next, "midi")) mcfg.backend = MUSIC_DEVICE;
      else if (!strcmp(next, "none")) mcfg.backend = MUSIC_NONE;
      else { usage(); return 2; }
    }
    else if (!strcmp(a, "--sfx") && next && !strcmp(next, "none")) { i++; g_opt_sfx = false; }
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
    if (!prompt_data_dir()) return 1;              /* asks for the folder and remembers it */
  }

  if (rc.headless) {
    vid_init_headless(rc.out_w, rc.out_h);
    vid_set_widescreen(!rc.narrow);
    joystick_init(); /* no SDL devices headless; FACEOFF_JOY can inject pads */
    if (!game_init(s_data_dir)) return 1;
    int rcode = run_headless(&rc);
    game_shutdown();
    vid_shutdown();
    return rcode;
  }

  if (!vid_init("Face Off!")) return 1;
  vid_set_widescreen(!rc.narrow);
  if (!music_init(&mcfg)) SDL_Log("music: disabled");
  /* Gamepads: connected ones arrive as ADDED events from the first SDL_PollEvent. */
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) SDL_Log("joystick: no gamepad support: %s", SDL_GetError());
  joystick_init();
  if (!game_init(s_data_dir)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Face Off!", "Can't load the original game (FACEOFF.EXE or its graphics).", NULL);
    music_shutdown();
    return 1;
  }

  const double tick_seconds = 1.0 / GAME_TICK_HZ;
  const double freq = (double)SDL_GetPerformanceFrequency();
  Uint64 last = SDL_GetPerformanceCounter();
  double accum = 0.0;
  bool running = true;

  while (running && !game_wants_exit()) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_EVENT_QUIT) running = false;
      joystick_event(&ev); /* gamepads / joysticks added or removed */
      if ((ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && !ev.key.repeat)
        game_key_event((int)ev.key.scancode, ev.type == SDL_EVENT_KEY_DOWN);
      if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
        /* Port keys avoid the original's: F1/F2 are match keys, F11 is a fire/select key. */
        if (ev.key.key == SDLK_RETURN && (ev.key.mod & SDL_KMOD_ALT)) { vid_toggle_fullscreen(); continue; }
        switch (ev.key.key) {
        case SDLK_F12: vid_set_widescreen(!vid_is_widescreen()); break;
        default: {
          int a = key_to_bios(ev.key.key, ev.key.mod);
          if (a) game_key(a);
          break;
        }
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

    /* Frame cap (--max-fps, default 60): the sim keeps its own rate; frames in between
     * are interpolated, so 60 is smooth without burning a high-refresh display's budget. */
    if (rc.max_fps > 0) {
      static Uint64 next_frame;
      Uint64 period = SDL_GetPerformanceFrequency() / (Uint64)rc.max_fps;
      Uint64 t = SDL_GetPerformanceCounter();
      if (next_frame == 0 || t > next_frame + period) next_frame = t;
      next_frame += period;
      if (next_frame > t) SDL_DelayPrecise((Uint64)((double)(next_frame - t) / freq * 1e9));
    }
  }

  music_shutdown();
  game_shutdown();
  joystick_shutdown();
  vid_shutdown();
  return 0;
}
