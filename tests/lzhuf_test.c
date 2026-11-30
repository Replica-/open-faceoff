/* Checks the C LZHUF decoder:
 *  - GPLAYERS.PAK / GTEAMS.PAK decode to the shipped .BIN files byte-exact;
 *  - every other packed file matches tools/unpack.py output in build/unpacked/ (if present).
 * usage: lzhuf_test GAME_DIR [UNPACKED_DIR] */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lzhuf.h"

#include <SDL3/SDL.h>

static int check(const char *packed, const char *want_path) {
  size_t got_n = 0, want_n = 0;
  uint8_t *got = lzhuf_load_file(packed, &got_n);
  uint8_t *want = file_read_all(want_path, &want_n);
  int ok = got && want && got_n == want_n && !memcmp(got, want, got_n);
  printf("%-4s %s -> %s (%zu / %zu bytes)\n", ok ? "OK" : "FAIL", packed, want_path, got_n, want_n);
  SDL_free(got);
  SDL_free(want);
  return ok;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: lzhuf_test GAME_DIR [UNPACKED_DIR]\n"); return 2; }
  char a[1024], b[1024];
  int fails = 0, n = 0;
  const char *pairs[][2] = { { "GPLAYERS.PAK", "GPLAYERS.BIN" }, { "GTEAMS.PAK", "GTEAMS.BIN" } };
  for (int i = 0; i < 2; i++) {
    snprintf(a, sizeof a, "%s/%s", argv[1], pairs[i][0]);
    snprintf(b, sizeof b, "%s/%s", argv[1], pairs[i][1]);
    fails += !check(a, b);
    n++;
  }
  if (argc > 2) {
    DIR *d = opendir(argv[2]);
    struct dirent *e;
    while (d && (e = readdir(d))) {
      if (e->d_name[0] == '.') continue;
      snprintf(a, sizeof a, "%s/%s", argv[1], e->d_name);
      snprintf(b, sizeof b, "%s/%s", argv[2], e->d_name);
      fails += !check(a, b);
      n++;
    }
    if (d) closedir(d);
  }
  printf("%d/%d passed\n", n - fails, n);
  return fails ? 1 : 0;
}
