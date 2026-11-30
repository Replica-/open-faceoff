#include "exe.h"

#include <SDL3/SDL.h>
#include <string.h>

#include "lzhuf.h"

/* Same algorithm as tools/unexepack.py. */

static uint8_t *s_image;
static size_t   s_size;

static unsigned rd16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }

static bool unexepack(const uint8_t *d, size_t n) {
  if (n < 0x20 || d[0] != 'M' || d[1] != 'Z') return false;
  unsigned last = rd16(d + 2), pages = rd16(d + 4), hdr_par = rd16(d + 8), cs = rd16(d + 0x16);
  size_t size = (size_t)pages * 512 - (last ? 512 - last : 0);
  size_t hdr = (size_t)hdr_par * 16;
  if (size > n || hdr >= size) return false;
  const uint8_t *img = d + hdr;
  size_t img_n = size - hdr;
  size_t h = (size_t)cs * 16;
  if (h + 18 > img_n) return false;

  unsigned dest_len, skip_len;
  if (img[h + 16] == 'R' && img[h + 17] == 'B') { dest_len = rd16(img + h + 12); skip_len = rd16(img + h + 14); }
  else if (img[h + 14] == 'R' && img[h + 15] == 'B') { dest_len = rd16(img + h + 12); skip_len = 1; }
  else return false;

  size_t packed_n = h - (size_t)(skip_len - 1) * 16;
  size_t out_n = (size_t)dest_len * 16;
  if (packed_n > out_n || packed_n > img_n) return false;
  uint8_t *out = SDL_calloc(1, out_n);
  if (!out) return false;
  memcpy(out, img, packed_n);

  size_t i = packed_n, j = out_n;
  for (int k = 0; k < 16 && i > 0 && img[i - 1] == 0xFF; k++) i--;
  for (;;) {
    if (i < 3) goto bad;
    unsigned cmd = img[i - 1], len = img[i - 3] | img[i - 2] << 8;
    i -= 3;
    if (len > j) goto bad;
    if ((cmd & 0xFE) == 0xB0) {
      if (i < 1) goto bad;
      memset(out + j - len, img[--i], len);
    } else if ((cmd & 0xFE) == 0xB2) {
      if (len > i) goto bad;
      memmove(out + j - len, img + i - len, len);
      i -= len;
    } else goto bad;
    j -= len;
    if (cmd & 1) break;
  }
  memcpy(out, img, i); /* untouched prefix */
  s_image = out;
  s_size = out_n;
  return true;
bad:
  SDL_free(out);
  return false;
}

bool exe_load(const char *path) {
  size_t n = 0;
  uint8_t *d = file_read_all(path, &n);
  if (!d) { SDL_Log("exe_load: can't read %s", path); return false; }
  bool ok = unexepack(d, n);
  SDL_free(d);
  if (!ok) SDL_Log("exe_load: %s is not the expected EXEPACKed FACEOFF.EXE", path);
  /* Initialised DGROUP data ends near DS:8ee0; beyond the image is BSS, read as zero. */
  return ok;
}

void exe_free(void) {
  SDL_free(s_image);
  s_image = NULL;
  s_size = 0;
}

const uint8_t *exe_image(size_t *size) {
  if (size) *size = s_size;
  return s_image;
}

static const uint8_t k_zero[2];

const uint8_t *exe_ds(unsigned off) {
  size_t p = (size_t)EXE_DS_SEG * 16 + off;
  return s_image && p + 1 < s_size ? s_image + p : k_zero;
}

int16_t exe_ds_i16(unsigned off) { return (int16_t)rd16(exe_ds(off)); }
uint16_t exe_ds_u16(unsigned off) { return (uint16_t)rd16(exe_ds(off)); }
const char *exe_ds_str(unsigned off) { return (const char *)exe_ds(off); }
