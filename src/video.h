#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The original game draws into a 320x200 8-bit (MCGA/VGA mode 13h) screen.
 * We keep an 8-bit indexed framebuffer, but its width can grow past 320 for
 * widescreen. Height stays 200; extra width is split evenly left/right, so
 * original-space x coordinates map to fb x + VID_ORIGIN_X(). */

#define VID_BASE_W 320
#define VID_H      200
#define VID_MAX_W  480 /* room for 21:9 */

typedef struct {
  int      width;           /* current framebuffer width (320 = original 4:3) */
  uint8_t  pixels[VID_H * VID_MAX_W];
  uint32_t palette[256];    /* 0x00RRGGBB */
} Framebuffer;

extern Framebuffer g_fb;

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
void vid_set_vga_color(int index, int r6, int g6, int b6); /* 6-bit DAC values like the original */
