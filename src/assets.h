#pragma once
#include <stdbool.h>
#include <stdint.h>

/* MCGA picture (.PMC) and sprite bank (.PMS) loaders. Formats: docs/formats.md. */

typedef struct {
  int      w, h;
  uint8_t *pixels;        /* w*h, row-major */
  uint8_t  palette[768];  /* 6-bit VGA DAC values */
} Picture;

typedef struct {
  char           name[5];
  int            w, h, hot_x, hot_y;
  uint16_t       unk8, flags;   /* flags & 0x8000: skip/count RLE rows; else raw, colour 0 transparent */
  const uint8_t *data;
} Sprite;

typedef struct {
  int      count;
  Sprite  *sprites;
  uint8_t *blob;          /* unpacked file; sprites point into it */
} SpriteBank;

bool pic_load(Picture *pic, const char *path);
void pic_free(Picture *pic);
void pic_apply_palette(const Picture *pic);

/* Copy picture columns [src_x, src_x + w) to framebuffer column dst_x (clipped). */
void pic_blit(const Picture *pic, int src_x, int dst_x, int w);

bool bank_load(SpriteBank *bank, const char *path);
void bank_free(SpriteBank *bank);
const Sprite *bank_find(const SpriteBank *bank, const char *name);

/* Draw with the hotspot at framebuffer (x, y). Clipped to the framebuffer. */
void sprite_draw(const Sprite *s, int x, int y);
/* flip_x mirrors around the hotspot (the banks only hold east-facing frames). */
void sprite_draw_ex(const Sprite *s, int x, int y, bool flip_x);
