#include "video.h"

#include <SDL3/SDL.h>
#include <string.h>

Framebuffer g_fb;

static SDL_Window   *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture  *s_texture;
static int           s_tex_width;
static bool          s_widescreen;
static bool          s_headless;
static int           s_out_w = 1920, s_out_h = 1080; /* headless "display" size */

/* 320x200 was shown on a 4:3 monitor, so each pixel is 1.2x taller than wide. */
#define PIXEL_ASPECT 1.2f

static int widescreen_width(void) {
  int w = s_out_w, h = s_out_h;
  if (!s_headless) SDL_GetRenderOutputSize(s_renderer, &w, &h);
  if (h <= 0) return VID_BASE_W;
  /* Width (in original pixels) that fills the window at 200 lines. */
  int fbw = (int)((float)w / (float)h * VID_H * PIXEL_ASPECT + 0.5f);
  fbw &= ~1; /* keep the side margins equal */
  if (fbw < VID_BASE_W) fbw = VID_BASE_W;
  if (fbw > VID_MAX_W) fbw = VID_MAX_W;
  return fbw;
}

static bool ensure_texture(int width) {
  if (s_texture && s_tex_width == width) return true;
  if (s_texture) SDL_DestroyTexture(s_texture);
  s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_XRGB8888,
                                SDL_TEXTUREACCESS_STREAMING, width, VID_H);
  if (!s_texture) {
    SDL_Log("SDL_CreateTexture: %s", SDL_GetError());
    return false;
  }
  SDL_SetTextureScaleMode(s_texture, SDL_SCALEMODE_NEAREST);
  s_tex_width = width;
  return true;
}

bool vid_init(const char *title) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    SDL_Log("SDL_Init: %s", SDL_GetError());
    return false;
  }
  if (!SDL_CreateWindowAndRenderer(title, 1280, 960, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                   &s_window, &s_renderer)) {
    SDL_Log("SDL_CreateWindowAndRenderer: %s", SDL_GetError());
    return false;
  }
  SDL_SetRenderVSync(s_renderer, 1);
  g_fb.width = VID_BASE_W;
  return ensure_texture(g_fb.width);
}

bool vid_init_headless(int out_w, int out_h) {
  s_headless = true;
  if (out_w > 0 && out_h > 0) { s_out_w = out_w; s_out_h = out_h; }
  g_fb.width = VID_BASE_W;
  return true;
}

bool vid_is_headless(void) { return s_headless; }

void vid_shutdown(void) {
  if (s_texture) SDL_DestroyTexture(s_texture);
  if (s_renderer) SDL_DestroyRenderer(s_renderer);
  if (s_window) SDL_DestroyWindow(s_window);
  SDL_Quit();
}

void vid_set_widescreen(bool on) { s_widescreen = on; }
bool vid_is_widescreen(void) { return s_widescreen; }

void vid_toggle_fullscreen(void) {
  if (s_headless) return;
  bool fs = (SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN) != 0;
  SDL_SetWindowFullscreen(s_window, !fs);
}

void vid_present(void) {
  /* Framebuffer width follows the window shape when widescreen is on.
   * It is applied here, so the next frame draws at the new width. */
  int want = s_widescreen ? widescreen_width() : VID_BASE_W;
  if (s_headless) { g_fb.width = want; return; }

  const int w = g_fb.width;

  if (ensure_texture(w)) {
    SDL_UpdateTexture(s_texture, NULL, g_fb.rgb, w * (int)sizeof(uint32_t));

    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(s_renderer, &ow, &oh);
    float src_aspect = (float)w / ((float)VID_H * PIXEL_ASPECT);
    float dw = (float)ow, dh = (float)ow / src_aspect;
    if (dh > oh) { dh = (float)oh; dw = dh * src_aspect; }
    SDL_FRect dst = { (ow - dw) * 0.5f, (oh - dh) * 0.5f, dw, dh };

    SDL_SetRenderDrawColor(s_renderer, 0, 0, 0, 255);
    SDL_RenderClear(s_renderer);
    SDL_RenderTexture(s_renderer, s_texture, NULL, &dst);
    SDL_RenderPresent(s_renderer);
  }

  g_fb.width = want;
}

void vid_clear(uint8_t color) {
  const int n = g_fb.width * VID_H;
  const uint32_t c = g_color_override_on[color] ? g_color_override[color] : g_fb.palette[color];
  memset(g_fb.pixels, color, (size_t)n);
  for (int i = 0; i < n; i++) g_fb.rgb[i] = c;
}

void vid_fill_rect_rgb(int x, int y, int w, int h, uint8_t index, uint32_t rgb) {
  int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
  int x1 = x + w > g_fb.width ? g_fb.width : x + w;
  int y1 = y + h > VID_H ? VID_H : y + h;
  for (int yy = y0; yy < y1; yy++)
    for (int xx = x0; xx < x1; xx++) fb_set_rgb(yy * g_fb.width + xx, index, rgb);
}

uint32_t g_color_override[256];
uint8_t  g_color_override_on[256];

void vid_override_color(uint8_t index, uint32_t rgb) { g_color_override[index] = rgb; g_color_override_on[index] = 1; }
void vid_override_off(uint8_t index) { g_color_override_on[index] = 0; }
void vid_clear_overrides(void) { memset(g_color_override_on, 0, sizeof g_color_override_on); }

void vid_fill_rect(int x, int y, int w, int h, uint8_t color) {
  vid_fill_rect_rgb(x, y, w, h, color, g_color_override_on[color] ? g_color_override[color] : g_fb.palette[color]);
}

uint32_t vid_checksum(void) {
  /* FNV-1a over the visible frame's colours, for headless regression checks. */
  uint32_t h = 2166136261u;
  for (int i = 0; i < g_fb.width * VID_H; i++) {
    uint32_t c = g_fb.rgb[i];
    h = (h ^ (c & 0xff)) * 16777619u;
    h = (h ^ ((c >> 8) & 0xff)) * 16777619u;
    h = (h ^ ((c >> 16) & 0xff)) * 16777619u;
  }
  return h;
}

bool vid_save_bmp(const char *path) {
  /* 24-bit BMP of the framebuffer at its native size (square pixels). */
  const int w = g_fb.width, h = VID_H, stride = (w * 3 + 3) & ~3;
  const uint32_t data = (uint32_t)(stride * h), file = 54 + data;
  uint8_t hdr[54] = { 'B', 'M' };
  #define PUT32(o, v) do { hdr[o] = (uint8_t)(v); hdr[o+1] = (uint8_t)((v) >> 8); hdr[o+2] = (uint8_t)((v) >> 16); hdr[o+3] = (uint8_t)((v) >> 24); } while (0)
  PUT32(2, file); PUT32(10, 54u); PUT32(14, 40u); PUT32(18, (uint32_t)w); PUT32(22, (uint32_t)h);
  hdr[26] = 1; hdr[28] = 24; PUT32(34, data);
  #undef PUT32
  SDL_IOStream *io = SDL_IOFromFile(path, "wb");
  if (!io) { SDL_Log("vid_save_bmp: %s", SDL_GetError()); return false; }
  bool ok = SDL_WriteIO(io, hdr, sizeof hdr) == sizeof hdr;
  uint8_t row[VID_MAX_W * 3 + 4] = { 0 };
  for (int y = h - 1; y >= 0 && ok; y--) {
    for (int x = 0; x < w; x++) {
      uint32_t c = g_fb.rgb[y * w + x];
      row[x * 3] = (uint8_t)c; row[x * 3 + 1] = (uint8_t)(c >> 8); row[x * 3 + 2] = (uint8_t)(c >> 16);
    }
    ok = SDL_WriteIO(io, row, (size_t)stride) == (size_t)stride;
  }
  SDL_CloseIO(io);
  return ok;
}

void vid_set_vga_color(int index, int r6, int g6, int b6) {
  /* 6-bit DAC -> 8-bit, same expansion DOSBox uses. */
  uint32_t r = (uint32_t)(r6 << 2 | r6 >> 4), g = (uint32_t)(g6 << 2 | g6 >> 4), b = (uint32_t)(b6 << 2 | b6 >> 4);
  g_fb.palette[index & 255] = r << 16 | g << 8 | b;
}
