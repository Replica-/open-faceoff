#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The original game draws into a 320x200 8-bit (MCGA/VGA mode 13h) screen.
 * The port's framebuffer is true colour: every pixel has a 24-bit colour (rgb),
 * fixed when it is drawn, plus the palette index it was drawn with (pixels), which
 * the game's own logic still uses (e.g. the window shadow maps colours 0..7 to 8..15).
 * Its width can grow past 320 for widescreen. Height stays 200; extra width is split
 * evenly left/right, so original-space x coordinates map to fb x + VID_ORIGIN_X(). */

#define VID_BASE_W 320
#define VID_H      200
#define VID_MAX_W  480 /* room for 21:9 */

typedef struct {
  int      width;           /* current framebuffer width (320 = original 4:3) */
  uint8_t  pixels[VID_H * VID_MAX_W];  /* palette index of each pixel */
  uint32_t rgb[VID_H * VID_MAX_W];     /* its colour, 0x00RRGGBB */
  uint32_t palette[256];    /* current palette, 0x00RRGGBB: resolves indexed draws */
} Framebuffer;

extern Framebuffer g_fb;

/* True-colour overrides: while set, drawing palette index c produces this exact colour
 * instead of palette[c] (e.g. a team's colour for its HUD panel). */
extern uint32_t g_color_override[256];
extern uint8_t  g_color_override_on[256];
void vid_override_color(uint8_t index, uint32_t rgb);
void vid_override_off(uint8_t index);
void vid_clear_overrides(void);

/* Write pixel i (y * width + x) with a palette colour, or with an exact colour
 * (true-colour draws keep an index for the game's logic). */
static inline void fb_set(int i, uint8_t c) {
  g_fb.pixels[i] = c;
  g_fb.rgb[i] = g_color_override_on[c] ? g_color_override[c] : g_fb.palette[c];
}
static inline void fb_set_rgb(int i, uint8_t c, uint32_t rgb) { g_fb.pixels[i] = c; g_fb.rgb[i] = rgb; }

#define VID_ORIGIN_X() ((g_fb.width - VID_BASE_W) / 2)

bool vid_init(const char *title);
/* No window: frames stay in g_fb. out_w/out_h is the pretend display size that
 * decides the widescreen framebuffer width (e.g. 1920x1080 -> 426 wide). */
bool vid_init_headless(int out_w, int out_h);
bool vid_is_headless(void);
bool vid_save_bmp(const char *path);  /* current framebuffer, native size */
uint32_t vid_checksum(void);          /* hash of the current frame */
void vid_shutdown(void);
void vid_set_widescreen(bool on);
bool vid_is_widescreen(void);
void vid_toggle_fullscreen(void);
void vid_present(void);

/* Drawing helpers in framebuffer coordinates. */
void vid_clear(uint8_t color);
void vid_fill_rect(int x, int y, int w, int h, uint8_t color);
void vid_fill_rect_rgb(int x, int y, int w, int h, uint8_t index, uint32_t rgb);
void vid_set_vga_color(int index, int r6, int g6, int b6); /* 6-bit DAC values like the original */
