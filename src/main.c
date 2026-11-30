#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "game.h"
#include "video.h"

int main(int argc, char **argv) {
  if (!vid_init("Face Off!")) return 1;
  vid_set_widescreen(true);
  game_init();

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

  vid_shutdown();
  return 0;
}
