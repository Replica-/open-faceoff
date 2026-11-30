#pragma once
#include <stdint.h>

/* The game's 8x8 font (FACEOFF.EXE DS:2ae4, glyphs from ' '), drawn like the
 * original putchar (0dfe:bcf8): foreground colour, optional background. */

#define FONT_TRANSPARENT (-1)

void font_set_color(int fg, int bg);           /* bg = FONT_TRANSPARENT for none */
void font_draw_char(int x, int y, char c);     /* framebuffer coords, top-left */
void font_draw_text(int x, int y, const char *s, int len); /* len < 0: to NUL; stops at '\n' */
int  font_line_width(const char *s);           /* pixels up to '\n' or NUL */
/* Clip text to rows [y0, y1). Default: whole screen. */
void font_set_clip_rows(int y0, int y1);
