#include "font.h"

#include "exe.h"
#include "video.h"

#define FONT_DS 0x2ae4

static int s_fg = 15, s_bg = FONT_TRANSPARENT;
static int s_clip0 = 0, s_clip1 = VID_H;

void font_set_color(int fg, int bg) { s_fg = fg; s_bg = bg; }
void font_set_clip_rows(int y0, int y1) { s_clip0 = y0 < 0 ? 0 : y0; s_clip1 = y1 > VID_H ? VID_H : y1; }

void font_draw_char(int x, int y, char c) {
  unsigned ch = (unsigned char)c;
  if (ch < 32) return;
  const uint8_t *g = exe_ds(FONT_DS + (ch - 32) * 8);
  for (int r = 0; r < 8; r++) {
    int yy = y + r;
    if (yy < s_clip0 || yy >= s_clip1) continue;
    for (int b = 0; b < 8; b++) {
      int xx = x + b;
      if ((unsigned)xx >= (unsigned)g_fb.width) continue;
      if (g[r] & (0x80 >> b)) g_fb.pixels[yy * g_fb.width + xx] = (uint8_t)s_fg;
      else if (s_bg != FONT_TRANSPARENT) g_fb.pixels[yy * g_fb.width + xx] = (uint8_t)s_bg;
    }
  }
}

void font_draw_text(int x, int y, const char *s, int len) {
  for (int i = 0; s[i] && s[i] != '\n' && (len < 0 || i < len); i++) font_draw_char(x + i * 8, y, s[i]);
}

int font_line_width(const char *s) {
  int n = 0;
  while (s[n] && s[n] != '\n') n++;
  return n * 8;
}
