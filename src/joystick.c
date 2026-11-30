/* Joysticks / gamepads: SDL3 devices, the game-port emulation, the menu poll
 * 0dfe:913a and Adjust Joystick 0dfe:7a20. See joystick.h. */
#include "joystick.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exe.h"
#include "ui.h"

/* --- devices ------------------------------------------------------------------------ */

typedef struct {
  SDL_JoystickID id;   /* 0 = free */
  SDL_Gamepad   *pad;
  SDL_Joystick  *joy;  /* a joystick without a gamepad mapping */
} Slot;
static Slot s_slot[JOY_PADS];

typedef struct { bool on; int dirs; bool a, b; } Inject;
static Inject s_inj[JOY_PADS];

static void slot_add(SDL_JoystickID id, bool gamepad) {
  int free_slot = -1;
  for (int i = 0; i < JOY_PADS; i++) {
    if (s_slot[i].id == id) return;
    if (s_slot[i].id == 0 && free_slot < 0) free_slot = i;
  }
  if (free_slot < 0) return; /* the original has two joysticks */
  Slot *s = &s_slot[free_slot];
  if (gamepad) s->pad = SDL_OpenGamepad(id);
  else s->joy = SDL_OpenJoystick(id);
  if (!s->pad && !s->joy) { SDL_Log("joystick: can't open %u: %s", (unsigned)id, SDL_GetError()); return; }
  s->id = id;
  SDL_Log("joystick %d: %s (%s)", free_slot + 1,
          gamepad ? SDL_GetGamepadName(s->pad) : SDL_GetJoystickName(s->joy), gamepad ? "gamepad" : "joystick");
}

static void slot_remove(SDL_JoystickID id) {
  for (int i = 0; i < JOY_PADS; i++) {
    Slot *s = &s_slot[i];
    if (s->id != id) continue;
    if (s->pad) SDL_CloseGamepad(s->pad);
    if (s->joy) SDL_CloseJoystick(s->joy);
    memset(s, 0, sizeof *s);
    SDL_Log("joystick %d: removed", i + 1);
  }
}

void joystick_event(const SDL_Event *ev) {
  switch (ev->type) {
  case SDL_EVENT_GAMEPAD_ADDED: slot_add(ev->gdevice.which, true); break;
  case SDL_EVENT_JOYSTICK_ADDED:   /* also sent for gamepads; those come as GAMEPAD_ADDED */
    if (!SDL_IsGamepad(ev->jdevice.which)) slot_add(ev->jdevice.which, false);
    break;
  case SDL_EVENT_GAMEPAD_REMOVED: slot_remove(ev->gdevice.which); break;
  case SDL_EVENT_JOYSTICK_REMOVED: slot_remove(ev->jdevice.which); break;
  default: break;
  }
}

/* --- headless script (FACEOFF_JOY) --------------------------------------------------- */

#define MAX_SCRIPT 64
static struct { int from, to, pad, dirs; bool a, b; } s_script[MAX_SCRIPT];
static int s_nscript;

static void parse_script(const char *s) {
  while (s && *s && s_nscript < MAX_SCRIPT) {
    int from, to, pad, n = 0;
    char spec[64];
    if (sscanf(s, "%d:%d:%d:%63[^;]%n", &from, &to, &pad, spec, &n) != 4 || pad < 0 || pad >= JOY_PADS) {
      SDL_Log("FACEOFF_JOY: can't parse '%s'", s);
      return;
    }
    int dirs = 0;
    bool a = false, b = false;
    for (char *t = strtok(spec, "+"); t; t = strtok(NULL, "+")) {
      if (!strcmp(t, "up")) dirs |= JOY_UP;
      else if (!strcmp(t, "down")) dirs |= JOY_DOWN;
      else if (!strcmp(t, "left")) dirs |= JOY_LEFT;
      else if (!strcmp(t, "right")) dirs |= JOY_RIGHT;
      else if (!strcmp(t, "a")) a = true;
      else if (!strcmp(t, "b")) b = true;
      else if (strcmp(t, "none")) SDL_Log("FACEOFF_JOY: unknown '%s'", t);
    }
    s_script[s_nscript].from = from;
    s_script[s_nscript].to = to;
    s_script[s_nscript].pad = pad;
    s_script[s_nscript].dirs = dirs;
    s_script[s_nscript].a = a;
    s_script[s_nscript++].b = b;
    s += n;
    if (*s == ';') s++;
  }
}

void joystick_headless_frame(int frame) {
  for (int p = 0; p < JOY_PADS; p++) {
    bool used = false, a = false, b = false;
    int dirs = 0;
    for (int i = 0; i < s_nscript; i++) {
      if (s_script[i].pad != p) continue;
      used = true;
      if (frame < s_script[i].from || frame >= s_script[i].to) continue;
      dirs |= s_script[i].dirs;
      a |= s_script[i].a;
      b |= s_script[i].b;
    }
    if (used) joystick_inject(p, dirs, a, b);
  }
}

static void f_0dfe_7c5a(void);

void joystick_init(void) {
  parse_script(getenv("FACEOFF_JOY"));
  f_0dfe_7c5a(); /* startup (0000:c792): default calibration */
}

void joystick_shutdown(void) {
  for (int i = 0; i < JOY_PADS; i++)
    if (s_slot[i].id) slot_remove(s_slot[i].id);
}

void joystick_inject(int pad, int dirs, bool a, bool b) {
  if (pad < 0 || pad >= JOY_PADS) return;
  s_inj[pad].on = dirs >= 0;
  s_inj[pad].dirs = dirs < 0 ? 0 : dirs;
  s_inj[pad].a = a;
  s_inj[pad].b = b;
}

/* --- pad state ------------------------------------------------------------------------ */

#define HALF 16384 /* the default calibration's level-2 thresholds (6/16 + ... -> 1/2 deflection) */

JoyPad joystick_pad(int n) {
  JoyPad p = { 0 };
  if (n < 0 || n >= JOY_PADS) return p;
  int dx = 0, dy = 0; /* digital directions: D-pad / hat / injected */
  if (s_inj[n].on) {
    p.present = true;
    int d = s_inj[n].dirs;
    dx = (d & JOY_RIGHT ? 1 : 0) - (d & JOY_LEFT ? 1 : 0);
    dy = (d & JOY_DOWN ? 1 : 0) - (d & JOY_UP ? 1 : 0);
    p.a = s_inj[n].a;
    p.b = s_inj[n].b;
  } else if (s_slot[n].pad) {
    SDL_Gamepad *g = s_slot[n].pad;
    p.present = true;
    p.x = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
    p.y = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
    dx = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) - SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    dy = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN) - SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP);
    p.a = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_SOUTH) ||
          SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > HALF;
    p.b = SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_EAST);
  } else if (s_slot[n].joy) {
    SDL_Joystick *j = s_slot[n].joy;
    p.present = true;
    if (SDL_GetNumJoystickAxes(j) >= 2) {
      p.x = SDL_GetJoystickAxis(j, 0);
      p.y = SDL_GetJoystickAxis(j, 1);
    }
    if (SDL_GetNumJoystickHats(j) >= 1) {
      Uint8 h = SDL_GetJoystickHat(j, 0);
      dx = (h & SDL_HAT_RIGHT ? 1 : 0) - (h & SDL_HAT_LEFT ? 1 : 0);
      dy = (h & SDL_HAT_DOWN ? 1 : 0) - (h & SDL_HAT_UP ? 1 : 0);
    }
    int nb = SDL_GetNumJoystickButtons(j);
    p.a = nb > 0 && SDL_GetJoystickButton(j, 0);
    p.b = nb > 1 && SDL_GetJoystickButton(j, 1);
  }
  if (dx) p.x = dx < 0 ? -32768 : 32767;
  if (dy) p.y = dy < 0 ? -32768 : 32767;
  if (p.y <= -HALF) p.dirs |= JOY_UP;
  if (p.y >= HALF) p.dirs |= JOY_DOWN;
  if (p.x <= -HALF) p.dirs |= JOY_LEFT;
  if (p.x >= HALF) p.dirs |= JOY_RIGHT;
  return p;
}

bool joystick_present(int pad) { return joystick_pad(pad).present; }

bool joystick_any_button(void) {
  for (int n = 0; n < JOY_PADS; n++) {
    JoyPad p = joystick_pad(n);
    if (p.present && (p.a || p.b)) return true;
  }
  return false;
}

/* --- game port emulation ---------------------------------------------------------------- */

/* The RC timing count of an axis: linear in SDL's value, JOY_CNT_MID at 0. An absent
 * joystick times out on the real port (1c26:0008 gives 0xfa0 = level +3, down-right);
 * here it reads centred, so picking "Joy" without one doesn't skate the player away. */
static uint16_t count_of(int v) {
  if (v < 0) return (uint16_t)(JOY_CNT_MID + (v * (JOY_CNT_MID - JOY_CNT_MIN)) / 32768);
  return (uint16_t)(JOY_CNT_MID + (v * (JOY_CNT_MAX - JOY_CNT_MID)) / 32767);
}

uint16_t joystick_axis_count(int axis) {
  if (axis < 0 || axis >= 2 * JOY_PADS) return JOY_CNT_MID;
  JoyPad p = joystick_pad(axis >> 1);
  if (!p.present) return JOY_CNT_MID;
  return count_of(axis & 1 ? p.y : p.x);
}

uint8_t joystick_port_201(void) {
  uint8_t v = 0xf0;
  for (int n = 0; n < JOY_PADS; n++) {
    JoyPad p = joystick_pad(n);
    if (p.a) v &= (uint8_t)~(0x10 << (n * 2));
    if (p.b) v &= (uint8_t)~(0x20 << (n * 2));
  }
  return v;
}

/* --- calibration (0dfe:7c5a / 7c82 / 7ca8) ---------------------------------------------- */

static uint16_t s_thr[4 * 6]; /* DS:8e1c */

const uint16_t *joystick_thresholds(void) { return s_thr; }

/* 0dfe:7ca8(axis, min, centre, max): 3 thresholds between min and centre at 6/16,
 * 8/16, 11/16 of the way, 3 between centre and max at 5/16, 8/16, 10/16 (DS:18b2). */
static void f_0dfe_7ca8(int axis, unsigned lo, unsigned mid, unsigned hi) {
  static const uint16_t frac[6] = { 6, 8, 11, 5, 8, 10 }; /* DS:18b2 */
  if (mid > 0xfa0) mid = 0xfa0;
  if (mid < 0x50) mid = 0x50;
  if (hi > 0xfa0) hi = 0xfa0;
  if (lo < 0x50) lo = 0x50;
  if (hi <= mid) hi = mid + 0x10;
  if (lo >= mid) lo = mid - 0x10;
  uint16_t below = (uint16_t)(mid - lo), above = (uint16_t)(hi - mid);
  for (int i = 0; i < 6; i++) {
    uint16_t m = (uint16_t)(frac[i] * (i < 3 ? below : above)); /* 16-bit mul, low word */
    s_thr[axis * 6 + i] = (uint16_t)((m >> 4) + (i < 3 ? lo : mid));
  }
}

/* 0dfe:7c82(axis): default calibration around the current reading: min 0x50,
 * max 2*centre + 0xa0. SDL's axes are already centred and normalised, so the port
 * takes the ideal centre rather than wherever the stick is at startup. */
static void f_0dfe_7c82(int axis) {
  unsigned c = JOY_CNT_MID;
  f_0dfe_7ca8(axis, 0x50, c, c * 2 + 0xa0);
}

/* 0dfe:7c5a: read the port (1c26:0008 / 010d) and calibrate all 4 axes by default. */
static void f_0dfe_7c5a(void) {
  for (int i = 0; i < 4; i++) f_0dfe_7c82(i);
}

/* --- menu poll (0dfe:8f7a joystick part, 0dfe:913a) ------------------------------------- */

static uint32_t s_ticks;  /* 60 Hz ticks seen by joystick_menu_code */
static uint32_t bios_now(void) { return (uint32_t)(((uint64_t)s_ticks * 65536u) / (27000u * 8u)); }

/* per joystick: 5c6e A before, 5c72 B before, 5c86 last code, 5c76 its BIOS time, 5c8a repeat delay */
static struct { bool a, b; int last; uint32_t stamp, delay; } s_menu[JOY_PADS];

static int s_adj_pad = -1; /* Adjust Joystick: only this pad answers (DS:939e / 93a1 forced) */

static bool menu_enabled(int n) {
  if (s_adj_pad >= 0) return n == s_adj_pad;
  return joystick_present(n);
}

/* What controller_read(n) gives for a joystick: buttons (010d) and the direction code
 * +2 of 1c26:0008 / 00d4 from the calibrated levels. */
static int axis_level(int axis) {
  uint16_t v = joystick_axis_count(axis);
  int ch = 0;
  while (ch < 6 && v >= s_thr[axis * 6 + ch]) ch++;
  return ch - 3;
}

static int dir_code(int n) {
  int x = axis_level(n * 2), y = axis_level(n * 2 + 1);
  return exe_ds(0x308c)[exe_ds(0x307e)[x + 3] + exe_ds(0x3085)[y + 3]]; /* 1c26:00d4 */
}

/* 0dfe:913a input_joystick(n, flags) */
static int f_0dfe_913a(int n, int flags) {
  JoyPad p = joystick_pad(n);
  int code = 0;
  if (!s_menu[n].a && p.a) code = flags & 2 ? UI_SPACE : UI_SELECT;  /* A pressed */
  s_menu[n].a = p.a;
  if (!s_menu[n].b && p.b) code = flags & 0x10 ? UI_SELECT : UI_ESC; /* B pressed */
  s_menu[n].b = p.b;
  switch (dir_code(n)) {      /* diagonals give nothing */
  case 1: code = UI_UP; break;
  case 3: code = UI_RIGHT; break;
  case 5: code = UI_DOWN; break;
  case 7: code = UI_LEFT; break;
  default: break;
  }
  uint32_t now = bios_now();
  if (code && code == s_menu[n].last) { /* held: repeat after 5 BIOS ticks, then every 2 */
    if (now - s_menu[n].stamp < s_menu[n].delay) return 0;
    s_menu[n].delay = 2;
  }
  if (code != s_menu[n].last) s_menu[n].delay = 5;
  s_menu[n].last = code;
  s_menu[n].stamp = now;
  return code;
}

int joystick_menu_code(int flags) {
  s_ticks++;
  if (flags & 4) return 0;
  int code = 0;
  if (menu_enabled(0)) code = f_0dfe_913a(0, flags);
  if (code == 0 && menu_enabled(1)) code = f_0dfe_913a(1, flags);
  return code;
}

/* --- Adjust Joystick 0dfe:7a20 -------------------------------------------------------------
 *
 * The original, for joystick 1 then 2 (only that joystick answers: DS:939e / 93a1):
 *   "Move joystick %d to the\nupper left corner" (DS:51f6)  -> min x, y
 *   "Move joystick %d to the\nlower right corner" (DS:5220) -> max x, y
 *   "Center joystick %d" (DS:524c)                          -> centre x, y
 * each with " and\nthen press Fire Button\n(press Esc to abort)" (DS:5260) in a prompt box
 * at (160, 100), waiting with input_get(0x10) (7bd6): code 3 (Enter, or either fire
 * button) records the current timing counts, Esc or the idle timeout aborts. Then
 * 7ca8(axis, min, centre, max) per axis. On abort the remaining axes get the default
 * calibration (7c82), and 7934 re-detects the joysticks.
 *
 * Port: an SDL axis is already normalised (-32768 at the upper left, 32767 at the lower
 * right, 0 centred), so there is nothing to measure. Each step completes on the button
 * press like the original, but records the count that position has by definition
 * (JOY_CNT_MIN / JOY_CNT_MAX / JOY_CNT_MID) instead of the stick's reading at that
 * moment, so a press with the stick not quite in the corner can't spoil the calibration.
 * The result equals the default calibration. 7934's detection is SDL's device list. */

static struct {
  bool active;
  int pad, step;               /* step 0 upper left, 1 lower right, 2 centre */
  unsigned lo[2], hi[2];
  uint32_t since;              /* 60 Hz ticks of the prompt (input_get's deadline 8f22) */
  char text[160];
} s_adj;

#define ADJ_TIMEOUT 0x1554     /* DS:5cac, BIOS ticks */

static void adj_prompt(void) {
  static const unsigned fmt[3] = { 0x51f6, 0x5220, 0x524c };
  snprintf(s_adj.text, sizeof s_adj.text, exe_ds_str(fmt[s_adj.step]), s_adj.pad + 1);
  strncat(s_adj.text, exe_ds_str(0x5260), sizeof s_adj.text - strlen(s_adj.text) - 1); /* 7bd6 */
  s_adj.since = s_ticks;
  s_adj_pad = s_adj.pad;
}

static void adj_finish(void) {
  for (int axis = s_adj.pad * 2; axis < 4; axis++) f_0dfe_7c82(axis); /* 7b9d */
  s_adj.active = false;
  s_adj_pad = -1;              /* 7934 + 7bb9..7bca: back to the detected joysticks */
}

void joystick_adjust_start(void) {
  f_0dfe_7c5a();               /* 7a2a */
  memset(&s_adj, 0, sizeof s_adj);
  s_adj.active = true;
  adj_prompt();
}

bool joystick_adjust_active(void) { return s_adj.active; }

void joystick_adjust_key(int key) {
  if (!s_adj.active) return;
  int code = ui_key_code(key, 0x10);
  if (code == UI_TIMEOUT || code == UI_ESC) { adj_finish(); return; } /* 7c34: abort */
  if (code != UI_SELECT) return;
  static const unsigned at[3] = { JOY_CNT_MIN, JOY_CNT_MAX, JOY_CNT_MID };
  unsigned v = at[s_adj.step];
  if (s_adj.step == 0) s_adj.lo[0] = s_adj.lo[1] = v;
  else if (s_adj.step == 1) s_adj.hi[0] = s_adj.hi[1] = v;
  else {
    for (int i = 0; i < 2; i++) f_0dfe_7ca8(s_adj.pad * 2 + i, s_adj.lo[i], v, s_adj.hi[i]); /* 7b42 */
    s_adj.pad++;
    s_adj.step = -1;
    if (s_adj.pad == JOY_PADS) { adj_finish(); return; }
  }
  s_adj.step++;
  adj_prompt();
}

void joystick_adjust_tick(void) {
  if (!s_adj.active) return;
  /* the menu poll counts the ticks; this only compares (input_poll 8f85: code 1) */
  if ((uint32_t)(((uint64_t)(s_ticks - s_adj.since) * 65536u) / (27000u * 8u)) >= ADJ_TIMEOUT) adj_finish();
}

void joystick_adjust_draw(void) {
  if (s_adj.active) ui_prompt(160, 100, s_adj.text); /* 7c18 prompt_box(160, 100, text) */
}
