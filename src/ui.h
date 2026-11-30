#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The game's window and menu system (FACEOFF.EXE 0dfe:8a04 window_create,
 * 0dfe:7d70 menu_draw, 0dfe:7fce menu_run, 0dfe:8ee8 input). Coordinates are
 * original 320x200 screen space; the caller adds nothing, ui adds VID_ORIGIN_X(). */

/* Keys are BIOS keyboard words: scancode << 8 | ASCII, as INT 16h returns them. */
#define KEY_ENTER  0x1c0d
#define KEY_ESC    0x011b
#define KEY_BKSP   0x0e08
#define KEY_UP     0x4800
#define KEY_DOWN   0x5000
#define KEY_LEFT   0x4b00
#define KEY_RIGHT  0x4d00
#define KEY_DEL    0x5300

/* Menu input codes returned by ui_key_code (0dfe:900e). */
enum {
  UI_NONE = 0, UI_TIMEOUT = 1, UI_ESC = 2, UI_SELECT = 3, UI_SPACE = 4, UI_LEFT = 5, UI_RIGHT = 6,
  UI_UP = 7, UI_DOWN = 8, UI_BKSP = 9, UI_DEL = 10, UI_CTRL_ENTER = 11,
};
int ui_key_code(int key, int flags); /* flags: 1 = space is a character, 8 = upper-case letters */
/* The joystick part of input_poll 0dfe:8f7a (input_joystick 913a, joystick.c): a pad's
 * button or direction as the BIOS key with the same menu code (Enter, Esc, Space,
 * arrows), or 0. flags as input_get (2: A = Space, 4: no joystick, 0x10: B = Enter).
 * Call once per 60 Hz tick while a menu waits for input. */
int ui_joy_key(int flags);

/* A framed box: fill colour, 1-px frame inset 3 px in `border`, optional drop shadow. */
void ui_window(int x, int y, int w, int h, int fill, int border, bool shadow);

/* 0dfe:a760: a box centred on (cx, cy) sized to fit `text` (lines split by '\n'),
 * fill 3, frame 1, shadow, text in colour 0 centred line by line. */
void ui_prompt(int cx, int cy, const char *text);

/* Menu definition read from the EXE's DS: u8 count, u8 current, u16 x, y, window, then
 * count x { u16 value, u16 text } from +8. */
typedef struct {
  unsigned def;          /* DS offset */
  int      count, x, y, w, h;
  int      value[16];
  const char *text[16];
  int      current;      /* index */
} Menu;

void menu_open(Menu *m, unsigned def_ds);
/* Feed one key. Returns 0 while the menu stays open, else the original's result:
 * 0x80 + value on select, UI_TIMEOUT, UI_ESC, UI_CTRL_ENTER, or a character. */
int  menu_key(Menu *m, int key);
void menu_draw(const Menu *m, const char *title);
