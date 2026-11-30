#include "assets.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#include "lzhuf.h"
#include "video.h"

static unsigned u16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static unsigned u24(const uint8_t *p) { return u16(p) | (unsigned)p[2] << 16; }
static unsigned u32(const uint8_t *p) { return u24(p) | (unsigned)p[3] << 24; }

bool pic_load(Picture *pic, const char *path) {
  memset(pic, 0, sizeof *pic);
  size_t n = 0;
  uint8_t *d = lzhuf_load_file(path, &n);
  if (!d) { SDL_Log("pic_load: can't read %s", path); return false; }
  bool ok = false;
  if (n < 6 || d[0] != 0 || d[1] != 0x13 || d[2] != 0) { SDL_Log("pic_load: %s is not an MCGA picture", path); goto done; }
  unsigned plen = u24(d + 3);
  size_t p = 6 + plen;
  if (plen > 768 || p + 8 > n || d[p] != 2) { SDL_Log("pic_load: %s: unsupported layout", path); goto done; }
  memcpy(pic->palette, d + 6, plen);
  pic->w = (int)u16(d + p + 4);
  pic->h = (int)u16(d + p + 6);
  const uint8_t *table = d + p + 8;
  const uint8_t *end = d + n;
  pic->pixels = SDL_calloc((size_t)pic->w * pic->h, 1);
  if (!pic->pixels) goto done;

  /* Each column: PackBits, top to bottom. */
  for (int x = 0; x < pic->w; x++) {
    const uint8_t *s = table + u16(table + 2 * x);
    int y = 0;
    while (y < pic->h && s < end) {
      unsigned c = *s++;
      if (c < 0x80) {
        for (unsigned k = 0; k <= c && y < pic->h && s < end; k++) pic->pixels[y++ * pic->w + x] = *s++;
      } else {
        uint8_t v = s < end ? *s++ : 0;
        for (unsigned k = 0; k < 257 - c && y < pic->h; k++) pic->pixels[y++ * pic->w + x] = v;
      }
    }
  }
  ok = true;
done:
  SDL_free(d);
  if (!ok) pic_free(pic);
  return ok;
}

void pic_free(Picture *pic) {
  SDL_free(pic->pixels);
  memset(pic, 0, sizeof *pic);
}

void pic_apply_palette(const Picture *pic) {
  for (int i = 0; i < 256; i++) vid_set_vga_color(i, pic->palette[i * 3], pic->palette[i * 3 + 1], pic->palette[i * 3 + 2]);
}

void pic_blit(const Picture *pic, int src_x, int dst_x, int w) {
  if (src_x < 0) { dst_x -= src_x; w += src_x; src_x = 0; }
  if (dst_x < 0) { src_x -= dst_x; w += dst_x; dst_x = 0; }
  if (src_x + w > pic->w) w = pic->w - src_x;
  if (dst_x + w > g_fb.width) w = g_fb.width - dst_x;
  if (w <= 0) return;
  int h = pic->h < VID_H ? pic->h : VID_H;
  for (int y = 0; y < h; y++)
    memcpy(&g_fb.pixels[y * g_fb.width + dst_x], &pic->pixels[y * pic->w + src_x], (size_t)w);
}

bool bank_load(SpriteBank *bank, const char *path) {
  memset(bank, 0, sizeof *bank);
  size_t n = 0;
  uint8_t *d = lzhuf_load_file(path, &n);
  if (!d) { SDL_Log("bank_load: can't read %s", path); return false; }
  if (n < 8 || d[0] != 1 || d[1] != 0x13) { SDL_Log("bank_load: %s is not an MCGA sprite bank", path); SDL_free(d); return false; }
  int count = (int)u16(d + 2);
  size_t base = 8 + (size_t)count * 8;
  if (base + u32(d + 4) != n) { SDL_Log("bank_load: %s: bad size", path); SDL_free(d); return false; }
  bank->sprites = SDL_calloc((size_t)count, sizeof(Sprite));
  bank->blob = d;
  for (int i = 0; i < count; i++) {
    const uint8_t *e = d + 8 + i * 8;
    size_t off = base + u32(e + 4);
    if (off + 14 > n) continue;
    const uint8_t *h = d + off;
    Sprite *s = &bank->sprites[bank->count++];
    memcpy(s->name, e, 4);
    s->w = (int)u16(h); s->h = (int)u16(h + 2);
    s->hot_x = (int16_t)u16(h + 4); s->hot_y = (int16_t)u16(h + 6); /* signed: logo slices use negative hotspots */
    s->unk8 = (uint16_t)u16(h + 8); s->flags = (uint16_t)u16(h + 10);
    s->data = h + 14;
  }
  return true;
}

void bank_free(SpriteBank *bank) {
  SDL_free(bank->sprites);
  SDL_free(bank->blob);
  memset(bank, 0, sizeof *bank);
}

const Sprite *bank_find(const SpriteBank *bank, const char *name) {
  for (int i = 0; i < bank->count; i++)
    if (!strncmp(bank->sprites[i].name, name, 4)) return &bank->sprites[i];
  return NULL;
}

static void put(int x, int y, uint8_t c) {
  if ((unsigned)x < (unsigned)g_fb.width && (unsigned)y < VID_H) g_fb.pixels[y * g_fb.width + x] = c;
}

void sprite_draw(const Sprite *s, int x, int y) { sprite_draw_ex(s, x, y, false); }

void sprite_draw_ex(const Sprite *s, int x, int y, bool flip_x) {
  if (!s) return;
  int y0 = y - s->hot_y;
  /* Sprite column cx goes to x - hot_x + cx, or mirrored about the hotspot: x + hot_x - cx. */
  int base = flip_x ? x + s->hot_x : x - s->hot_x;
  int dx = flip_x ? -1 : 1;
  const uint8_t *p = s->data;
  if (s->flags & 0x8000) {
    for (int row = 0; row < s->h; row++) {
      int cx = 0;
      for (;;) {
        cx += *p++;
        if (cx >= s->w) break;
        int cnt = *p++;
        for (int k = 0; k < cnt; k++, cx++) put(base + dx * cx, y0 + row, *p++);
      }
    }
  } else {
    for (int row = 0; row < s->h; row++)
      for (int cx = 0; cx < s->w; cx++, p++)
        if (*p) put(base + dx * cx, y0 + row, *p);
  }
}
