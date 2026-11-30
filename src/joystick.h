#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Joysticks / gamepads (SDL3) as the original sees its two PC game-port joysticks.
 *
 * The original (docs/match.md section 4) reads the game port 0x201: buttons
 * (1c26:010d, bits 4..7 = Joy1 A, Joy1 B, Joy2 A, Joy2 B, 0 = pressed) and the
 * four axes as RC timing counts (1c26:0008: Joy1 x, y, Joy2 x, y; small = left/up).
 * The counts are compared with 6 thresholds per axis (DS:8e1c, made by the
 * calibration 0dfe:7ca8) giving a level -3..+3, and the levels give the direction
 * code and angle (1c26:00d4).
 *
 * Here pad n (0 = Joy1, 1 = Joy2) is the n-th connected SDL gamepad (or plain
 * joystick without a gamepad mapping). This file emulates the game port: an SDL
 * axis value -32768..32767 becomes a linear timing count JOY_CNT_MIN..JOY_CNT_MAX
 * around JOY_CNT_MID. The ported code (match_players.c's 1c26:0008, the menu poll
 * below) then runs the original comparisons on those counts unchanged.
 *
 * Pad mapping: directions = D-pad, or the left stick (the calibration's thresholds
 * make the dead zone: a direction needs level +-2, i.e. half deflection; the angle
 * uses all 7 levels). Button A (shoot / check / select) = South (A / Cross) or the
 * right trigger. Button B (line change / back) = East (B / Circle).
 * A plain joystick: axes 0/1 or hat 0, buttons 0 (A) and 1 (B). */

#define JOY_PADS 2

/* direction bits for joystick_inject / JoyPad.dirs */
enum { JOY_UP = 1, JOY_DOWN = 2, JOY_LEFT = 4, JOY_RIGHT = 8 };

/* Emulated RC timing counts. MAX = 2*MID + 0xa0 is what the default calibration
 * (0dfe:7c82) assumes for a centred stick, so the default and a full Adjust
 * Joystick give the same thresholds. */
#define JOY_CNT_MIN 0x50
#define JOY_CNT_MID 0x200
#define JOY_CNT_MAX (2 * JOY_CNT_MID + 0xa0)

typedef struct {
  bool present;
  int  x, y;      /* -32768..32767 (D-pad = full deflection) */
  int  dirs;      /* JOY_* bits, 8-way, half deflection or more */
  bool a, b;
} JoyPad;

void joystick_init(void);                 /* also reads FACEOFF_JOY (see joystick_headless_frame) */
void joystick_shutdown(void);
union SDL_Event;
void joystick_event(const union SDL_Event *ev); /* gamepad / joystick added / removed */

JoyPad joystick_pad(int pad);
bool   joystick_present(int pad);         /* stands in for 7934's detection (DS:939e / 93a1) */
bool   joystick_any_button(void);         /* 0dfe:0126: a button of a present pad is down */

/* Headless tests: force a pad's state (it counts as connected). dirs < 0 stops injecting. */
void joystick_inject(int pad, int dirs, bool a, bool b);
/* Headless runs: FACEOFF_JOY="FROM:TO:PAD:SPEC;..." holds SPEC (up/down/left/right/a/b
 * joined by '+', or none) on pad PAD (0/1) from frame FROM to TO (exclusive). A pad
 * named there is connected for the whole run. Call once per frame. */
void joystick_headless_frame(int frame);

/* --- game port emulation (for match_players.c's 1c26:0008 / 010d) ------------------ */
uint16_t joystick_axis_count(int axis);   /* axis 0..3: Joy1 x, y, Joy2 x, y */
uint8_t  joystick_port_201(void);         /* bits 4..7 buttons, 0 = pressed */
/* The calibration DS:8e1c (4 axes x 6 words). Kept here because the port's DS is
 * reset for every match; 1c26:0008 copies it into DS:8e1c. */
const uint16_t *joystick_thresholds(void);

/* --- menus ---------------------------------------------------------------------- */
/* The joystick part of input_poll 0dfe:8f7a: input_joystick 0dfe:913a for Joy1, then
 * Joy2 if Joy1 gave nothing. Returns a menu code (ui.h UI_*) or 0. Flags as input_get:
 * 2 = A gives Space instead of Enter, 4 = no joystick, 0x10 = B gives Enter instead
 * of Esc. Call once per 60 Hz tick (it keeps the BIOS clock for the key repeat). */
int joystick_menu_code(int flags);

/* --- Adjust Joystick 0dfe:7a20 (main menu 0x82) -------------------------------------- */
/* Non-blocking: while active, feed it the menu's keys, tick it, draw it over the menu. */
void joystick_adjust_start(void);
bool joystick_adjust_active(void);
void joystick_adjust_key(int bios_key);   /* keyboard and (via ui_joy_key) joystick */
void joystick_adjust_tick(void);          /* 60 Hz: the prompt's idle timeout */
void joystick_adjust_draw(void);
