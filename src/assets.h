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
/* flip_x mirrors like the game's pre-mirrored copies (0dfe:a3e8): hot_x becomes w - hot_x,
 * i.e. source column c lands at x + hot_x - 1 - c (the banks only hold east-facing frames). */
void sprite_draw_ex(const Sprite *s, int x, int y, bool flip_x);
/* Draw with the top-left corner at framebuffer (left, top), clipped to [clip_x0, clip_x1) x
 * [clip_y0, clip_y1) and the framebuffer. flip_x: source column c goes to left + w - 1 - c.
 * remap (256 bytes, may be NULL) translates every drawn colour (the game's DS:6030 LUT). */
/* True colour: resolve the palette sprite pixels with `pal` (256 colours) instead of the
 * current palette, e.g. a team's jersey colours. NULL restores the current palette. */
void sprite_set_palette(const uint32_t *pal);
void sprite_blit(const Sprite *s, int left, int top, bool flip_x, const uint8_t *remap,
                 int clip_x0, int clip_y0, int clip_x1, int clip_y1);
/* Copy the picture rectangle at (src_x, src_y), w x h, to framebuffer (dst_x, dst_y), clipped. */
void pic_blit_rect(const Picture *pic, int src_x, int src_y, int dst_x, int dst_y, int w, int h);
