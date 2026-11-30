/* Render a sound effect to a WAV: sfx_wav ID OUT.wav [GAME_DIR] (ID = SfxId, 0..6),
 * or sfx_wav all DIR [GAME_DIR]. The tables are read from GAME_DIR/FACEOFF.EXE (default game). */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsmem.h"
#include "exe.h"
#include "sfx.h"

static const char *k_names[SFX_COUNT] = { "whistle", "puck", "fall", "check", "pickup", "slapshot", "horn" };

int main(int argc, char **argv) {
  if (argc != 3 && argc != 4) { fprintf(stderr, "usage: sfx_wav ID OUT.wav [GAME_DIR] | sfx_wav all DIR [GAME_DIR]\n"); return 2; }
  char exe[1024];
  snprintf(exe, sizeof exe, "%s/FACEOFF.EXE", argc == 4 ? argv[3] : "game");
  if (!exe_load(exe)) { fprintf(stderr, "can't load %s\n", exe); return 1; }
  ds_init();
  if (!strcmp(argv[1], "all")) {
    for (int i = 0; i < SFX_COUNT; i++) {
      char path[1024];
      snprintf(path, sizeof path, "%s/sfx_%d_%s.wav", argv[2], i, k_names[i]);
      if (!sfx_render_wav((SfxId)i, path)) { fprintf(stderr, "failed: %s\n", path); return 1; }
      printf("%s\n", path);
    }
    return 0;
  }
  int id = atoi(argv[1]);
  if (id < 0 || id >= SFX_COUNT) { fprintf(stderr, "ID 0..%d\n", SFX_COUNT - 1); return 2; }
  return sfx_render_wav((SfxId)id, argv[2]) ? 0 : 1;
}
