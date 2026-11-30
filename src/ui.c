#include "ui.h"

#include <string.h>

#include "exe.h"
#include "font.h"
#include "joystick.h"
#include "video.h"

int ui_key_code(int key, int flags) {
  int ascii = key & 0x7f, scan = (key >> 8) & 0xff;
  if (ascii) {
    if (ascii == 13) return UI_SELECT;
    if (ascii == 8) return UI_BKSP;
    if (ascii == 10) return UI_CTRL_ENTER;
    if (ascii == 27) return UI_ESC;
    if (ascii == ' ') return (flags & 1) ? ' ' : UI_SPACE;
    if (ascii > ' ' || ascii == 0x11) {
      if ((flags & 8) && ascii >= 'a' && ascii <= 'z') return ascii - 32;
      return ascii;
    }
    return UI_NONE;
  }
  switch (scan) {
  case 0x48: case 0x29: return UI_UP;
  case 0x50: case 0x4a: return UI_DOWN;
  case 0x4b: case 0x2b: return UI_LEFT;
  case 0x4d: case 0x4e: return UI_RIGHT;
  case 0x53: return UI_DEL;
  case 0x57: return UI_SELECT; /* F11 */
  default: return UI_NONE;
  }
}

int ui_joy_key(int flags) {
  switch (joystick_menu_code(flags)) {
  case UI_ESC: return KEY_ESC;
  case UI_SELECT: return KEY_ENTER;
  case UI_SPACE: return ' ';
  case UI_LEFT: return KEY_LEFT;
  case UI_RIGHT: return KEY_RIGHT;
  case UI_UP: return KEY_UP;
  case UI_DOWN: return KEY_DOWN;
  default: return 0;
  }
}

static void hline(int x0, int x1, int y, int c) {
  if (x1 < x0) { int t = x0; x0 = x1; x1 = t; }
  vid_fill_rect(VID_ORIGIN_X() + x0, y, x1 - x0 + 1, 1, (uint8_t)c);
}

static void rect_outline(int x0, int y0, int x1, int y1, int c) {
  hline(x0, x1, y0, c);
  hline(x0, x1, y1, c);
  vid_fill_rect(VID_ORIGIN_X() + x0, y0, 1, y1 - y0 + 1, (uint8_t)c);
  vid_fill_rect(VID_ORIGIN_X() + x1, y0, 1, y1 - y0 + 1, (uint8_t)c);
}

/* 0dfe:9c32 (MCGA): colours 0..7 become their shaded versions 8..15. */
static void shade(int x0, int y0, int x1, int y1) {
  for (int y = y0; y <= y1; y++) {
    if ((unsigned)y >= VID_H) continue;
    for (int x = x0; x <= x1; x++) {
      int fx = VID_ORIGIN_X() + x;
      if ((unsigned)fx >= (unsigned)g_fb.width) continue;
      int i = y * g_fb.width + fx;
      if (g_fb.pixels[i] < 8) fb_set(i, (uint8_t)(g_fb.pixels[i] + 8));
    }
  }
}

void ui_window(int x, int y, int w, int h, int fill, int border, bool shadow) {
  vid_fill_rect(VID_ORIGIN_X() + x, y, w, h, (uint8_t)fill);          /* 8b2a */
  rect_outline(x + 3, y + 3, x + w - 4, y + h - 4, border);           /* 8b78 */
  if (shadow) {                                                        /* 8bd0 */
    shade(x + w, y + 6, x + w + 7, y + h - 1);
    shade(x + 8, y + h, x + w + 7, y + h + 5);
  }
}

void ui_prompt(int cx, int cy, const char *text) {
  int newlines = 0, maxlen = 0, len = 0;
  for (const char *s = text; *s; s++) {
    if (*s == '\n') { newlines++; len = 0; }
    else if (*s != '\r' && ++len > maxlen) maxlen = len;
  }
  int h = newlines * 8 + 20, w = maxlen * 8 + 24;
  int x = cx - w / 2, y = cy - h / 2;
  if (x + w > 320) x -= x + w - 320;     /* clamp to the clip window (DS:603a..6040) */
  if (y + h > VID_H) y -= y + h - VID_H;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  cx = x + w / 2;
  cy = y + h / 2;
  ui_window(x, y, w, h, 3, 1, true);    /* 8a04(x, y, w, h, 3, 1, 1) */
  font_set_color(0, FONT_TRANSPARENT);  /* bc67(0, -1) */
  int ty = cy - newlines * 8 / 2 - 4;
  for (const char *s = text; *s; ty += 8) {
    font_draw_text(VID_ORIGIN_X() + cx - font_line_width(s) / 2, ty, s, -1); /* bcae: centred */
    while (*s && *s != '\n') s++;
    if (*s) s++;
  }
}

void menu_open(Menu *m, unsigned def) {
  memset(m, 0, sizeof *m);
  m->def = def;
  const uint8_t *d = exe_ds(def);
  m->count = d[0] > 16 ? 16 : d[0];
  m->x = exe_ds_i16(def + 2);
  m->y = exe_ds_i16(def + 4);
  int maxlen = 0;
  for (int i = 0; i < m->count; i++) {
    m->value[i] = exe_ds_u16(def + 8 + i * 4);
    m->text[i] = exe_ds_str(exe_ds_u16(def + 10 + i * 4));
    int len = (int)strlen(m->text[i]);
    if (len > maxlen) maxlen = len;
  }
  m->w = maxlen * 8 + 16;   /* 0dfe:7dd8 */
  m->h = m->count * 16 + 8;
  m->current = 0;           /* current 0xff -> first item (7fce) */
}

int menu_key(Menu *m, int key) {
  switch (ui_key_code(key, 1)) {
  case UI_NONE: return 0;
  case UI_ESC: return UI_ESC;
  case UI_SELECT: return 0x80 + m->value[m->current];
  case UI_UP: m->current = m->current > 0 ? m->current - 1 : m->count - 1; return 0;
  case UI_DOWN: m->current = m->current + 1 < m->count ? m->current + 1 : 0; return 0;
  case UI_CTRL_ENTER: return UI_CTRL_ENTER;
  case UI_LEFT: case UI_RIGHT: case UI_SPACE: case UI_BKSP: case UI_DEL: return 0;
  default: {
    int c = ui_key_code(key, 1);
    return c >= 0x20 || c == 0x11 ? c : 0;
  }
  }
}

void menu_draw(const Menu *m, const char *title) {
  const int ox = VID_ORIGIN_X();
  ui_window(m->x, m->y, m->w, m->h, 1, 3, true);  /* 8a04(x, y, w, h, 1, 3, 1) */
  for (int i = 0; i < m->count; i++) {
    if (i > 0) hline(m->x + 3, m->x + m->w - 4, m->y + i * 16 + 3, 3); /* a8dc in colour 3 */
    if (i == m->current) font_set_color(0, 3);   /* highlighted: 7f0c bc67(0, 3) */
    else font_set_color(3, 1);                   /* normal: bc67(3, 1) */
    font_draw_text(ox + m->x + 8, m->y + i * 16 + 8, m->text[i], -1);  /* 7f78 */
  }
  if (title) {                                   /* bcae("Select:") at window top-centre (8d08(-2, 0)) */
    font_set_color(3, 1);
    int cx = m->x + m->w / 2 - (int)strlen(title) * 4;
    font_draw_text(ox + (cx < 0 ? 0 : cx), m->y, title, -1);
  }
}
