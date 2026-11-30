#include "video.h"

#include <SDL3/SDL.h>
#include <string.h>

Framebuffer g_fb;

static SDL_Window   *s_window;
static SDL_Renderer *s_renderer;
static SDL_Texture  *s_texture;
static int           s_tex_width;
static bool          s_widescreen;
static uint32_t      s_rgb[VID_H * VID_MAX_W];

/* 320x200 was shown on a 4:3 monitor, so each pixel is 1.2x taller than wide. */
#define PIXEL_ASPECT 1.2f

static int widescreen_width(void) {
  int w = 0, h = 0;
  SDL_GetRenderOutputSize(s_renderer, &w, &h);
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

void vid_shutdown(void) {
  if (s_texture) SDL_DestroyTexture(s_texture);
  if (s_renderer) SDL_DestroyRenderer(s_renderer);
  if (s_window) SDL_DestroyWindow(s_window);
  SDL_Quit();
}

void vid_set_widescreen(bool on) { s_widescreen = on; }
bool vid_is_widescreen(void) { return s_widescreen; }

void vid_toggle_fullscreen(void) {
  bool fs = (SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN) != 0;
  SDL_SetWindowFullscreen(s_window, !fs);
}

void vid_present(void) {
  /* Framebuffer width follows the window shape when widescreen is on.
   * It is applied here, so the next frame draws at the new width. */
  int want = s_widescreen ? widescreen_width() : VID_BASE_W;

  const int w = g_fb.width;
  for (int i = 0; i < w * VID_H; i++) s_rgb[i] = g_fb.palette[g_fb.pixels[i]];

  if (ensure_texture(w)) {
    SDL_UpdateTexture(s_texture, NULL, s_rgb, w * (int)sizeof(uint32_t));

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

void vid_clear(uint8_t color) { memset(g_fb.pixels, color, (size_t)g_fb.width * VID_H); }

void vid_fill_rect(int x, int y, int w, int h, uint8_t color) {
  int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
  int x1 = x + w > g_fb.width ? g_fb.width : x + w;
  int y1 = y + h > VID_H ? VID_H : y + h;
  for (int yy = y0; yy < y1; yy++)
    if (x1 > x0) memset(&g_fb.pixels[yy * g_fb.width + x0], color, (size_t)(x1 - x0));
}

void vid_set_vga_color(int index, int r6, int g6, int b6) {
  /* 6-bit DAC -> 8-bit, same expansion DOSBox uses. */
  uint32_t r = (uint32_t)(r6 << 2 | r6 >> 4), g = (uint32_t)(g6 << 2 | g6 >> 4), b = (uint32_t)(b6 << 2 | b6 >> 4);
  g_fb.palette[index & 255] = r << 16 | g << 8 | b;
}
