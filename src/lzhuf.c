#include "lzhuf.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Same algorithm as tools/unpack.py (the reference, verified byte-exact). */

#define N 4096
#define F 60
#define THRESHOLD 2
#define N_CHAR (256 - THRESHOLD + F) /* 314 */
#define T (N_CHAR * 2 - 1)           /* 627 */
#define R (T - 1)

typedef struct {
  const uint8_t *data;
  size_t size, pos;
  unsigned buf; /* 16-bit, MSB first */
  int n;
  uint16_t freq[T + 1];
  int prnt[T + N_CHAR];
  int son[T];
} Lzh;

static uint8_t s_d_code[256], s_d_len[256];

static void make_tables(void) {
  static const struct { int count, per, len; } groups[] = {
    { 32, 32, 3 }, { 48, 16, 4 }, { 64, 8, 5 }, { 48, 4, 6 }, { 48, 2, 7 }, { 16, 1, 8 },
  };
  int i = 0, code = 0;
  for (size_t g = 0; g < sizeof groups / sizeof groups[0]; g++) {
    for (int k = 0; k < groups[g].count; k++, i++) {
      s_d_code[i] = (uint8_t)(code + k / groups[g].per);
      s_d_len[i] = (uint8_t)groups[g].len;
    }
    code += groups[g].count / groups[g].per;
  }
}

static void fill(Lzh *z) {
  while (z->n <= 8) {
    unsigned b = z->pos < z->size ? z->data[z->pos] : 0;
    z->pos++;
    z->buf |= b << (8 - z->n);
    z->n += 8;
  }
}

static int get_bit(Lzh *z) {
  fill(z);
  int v = (z->buf >> 15) & 1;
  z->buf = (z->buf << 1) & 0xFFFF;
  z->n--;
  return v;
}

static int get_byte(Lzh *z) {
  fill(z);
  int v = (int)(z->buf >> 8);
  z->buf = (z->buf << 8) & 0xFFFF;
  z->n -= 8;
  return v;
}

static void start_huff(Lzh *z) {
  for (int i = 0; i < N_CHAR; i++) {
    z->freq[i] = 1;
    z->son[i] = i + T;
    z->prnt[i + T] = i;
  }
  for (int i = 0, j = N_CHAR; j <= R; i += 2, j++) {
    z->freq[j] = (uint16_t)(z->freq[i] + z->freq[i + 1]);
    z->son[j] = i;
    z->prnt[i] = z->prnt[i + 1] = j;
  }
  z->freq[T] = 0xFFFF;
  z->prnt[R] = 0;
}

/* No MAX_FREQ / reconst: the game lets 16-bit frequencies wrap. */
static void update(Lzh *z, int c) {
  c = z->prnt[c + T];
  do {
    uint16_t k = ++z->freq[c];
    int l = c + 1;
    if (k > z->freq[l]) {
      while (k > z->freq[++l]) {}
      l--;
      z->freq[c] = z->freq[l];
      z->freq[l] = k;
      int i = z->son[c];
      z->prnt[i] = l;
      if (i < T) z->prnt[i + 1] = l;
      int j = z->son[l];
      z->son[l] = i;
      z->prnt[j] = c;
      if (j < T) z->prnt[j + 1] = c;
      z->son[c] = j;
      c = l;
    }
  } while ((c = z->prnt[c]) != 0);
}

uint8_t *lzhuf_unpack(const uint8_t *in, size_t in_size, size_t *out_size) {
  if (in_size < 4) return NULL;
  size_t size = (size_t)in[0] | (size_t)in[1] << 8 | (size_t)in[2] << 16 | (size_t)in[3] << 24;
  if (size > (1u << 24)) return NULL;
  if (!s_d_len[0]) make_tables();

  Lzh *z = SDL_calloc(1, sizeof *z);
  uint8_t *out = SDL_malloc(size ? size : 1);
  if (!z || !out) { SDL_free(z); SDL_free(out); return NULL; }
  z->data = in; z->size = in_size; z->pos = 4;
  start_huff(z);

  uint8_t ring[N];
  memset(ring, ' ', sizeof ring);
  int r = N - F;
  size_t count = 0;
  while (count < size) {
    int c = z->son[R];
    while (c < T) c = z->son[c + get_bit(z)];
    c -= T;
    update(z, c);
    if (c < 256) {
      out[count++] = (uint8_t)c;
      ring[r] = (uint8_t)c;
      r = (r + 1) & (N - 1);
    } else {
      int i = get_byte(z);
      int hi = s_d_code[i] << 6;
      for (int j = s_d_len[i] - 2; j > 0; j--) i = (i << 1) + get_bit(z);
      int pos = hi | (i & 0x3F);
      int src = (r - pos - 1) & (N - 1);
      int len = c - 255 + THRESHOLD;
      for (int k = 0; k < len && count < size; k++) {
        uint8_t b = ring[(src + k) & (N - 1)];
        out[count++] = b;
        ring[r] = b;
        r = (r + 1) & (N - 1);
      }
    }
  }
  SDL_free(z);
  *out_size = size;
  return out;
}

uint8_t *file_read_all(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *buf = n > 0 ? SDL_malloc((size_t)n) : NULL;
  if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { SDL_free(buf); buf = NULL; }
  fclose(f);
  if (buf) *size = (size_t)n;
  return buf;
}

uint8_t *lzhuf_load_file(const char *path, size_t *out_size) {
  size_t n;
  uint8_t *raw = file_read_all(path, &n);
  if (!raw) return NULL;
  uint8_t *out = lzhuf_unpack(raw, n, out_size);
  SDL_free(raw);
  return out;
}
