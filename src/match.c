/* Match glue: timer emulation, snapshots, keys. See match.h.
 *
 * Timing (docs/game-flow.md, docs/match.md): the original's timer interrupt runs at
 * 1193182/8192 Hz. Each interrupt
 *   1. adds 0x6975 to DS:5b0a; on carry: controllers update (0dfe:b0d2), DS:5b06++ (60 Hz);
 *   2. adds DS:5b04 (x2 in phase 1) to DS:5b02; on carry: one sim step (0000:02e6) if DS:0042.
 * The port's game tick (60.0075 Hz) equals the rate of carries in (1), so match_tick()
 * emulates interrupts until the next carry of (1): 2 or 3 interrupts per call, in the
 * original order. The foreground loop's snapshot (0000:980e) runs whenever a sim step
 * has set DS:a646. */
#include "match.h"

#include <SDL3/SDL.h>
#include <string.h>

/* 1c26:1d12: Microsoft C 5.1 rand(): seed = seed * 214013 + 2531011; return (seed >> 16) & 0x7fff. */
static uint32_t s_rand_seed = 1;

int msc_rand(void) {
  s_rand_seed = s_rand_seed * 214013u + 2531011u;
  return (int)((s_rand_seed >> 16) & 0x7fff);
}

#define DS_TICK_ACC 0x5b0a

static uint8_t s_prev[STATE_SIZE];   /* snapshot before the current one, for interpolation */
static bool    s_have_snapshot;

/* 0000:980e snapshot_state */
static void snapshot(void) {
  memcpy(s_prev, &g_ds[DS_SNAPSHOT], STATE_SIZE);
  memcpy(&g_ds[DS_SNAPSHOT], &g_ds[DS_STATE], STATE_SIZE);
  ds_w8(0x53fa, 0); ds_w8(0x53fb, 0); ds_w8(0x53fc, 0);
  ds_w16(0x5950, ds_u16(0x58e6) + STATE_SIZE);
  ds_w16(0x5952, ds_u16(0x58ea) + STATE_SIZE);
  ds_w16(0x5954, ds_u16(0x58e8) + STATE_SIZE);
  if (!s_have_snapshot) { memcpy(s_prev, &g_ds[DS_SNAPSHOT], STATE_SIZE); s_have_snapshot = true; }
}

void match_begin(void) {
  s_have_snapshot = false;
  ds_w16(DS_SIM_ACC, 0);
  ds_w8(DS_SIM_READY, 0);
  snapshot();
}

/* One emulated timer interrupt. Returns true if the 60 Hz tick carried. */
static bool interrupt(void) {
  bool tick = false;
  unsigned acc = ds_u16(DS_TICK_ACC) + 0x6975u;
  ds_w16(DS_TICK_ACC, acc);
  if (acc > 0xffff) {
    f_0dfe_b0d2();
    ds_w32(DS_TICKS, ds_u32(DS_TICKS) + 1);
    tick = true;
  }
  unsigned step = ds_u16(DS_SIM_STEP);
  if (ds_u8(DS_PHASE) == 1) step = (step << 1) & 0xffff; /* shl ax,1 (a carry skips the add: jb) */
  unsigned sacc = ds_u16(DS_SIM_ACC) + step;
  ds_w16(DS_SIM_ACC, sacc);
  if (sacc > 0xffff && ds_u8(DS_SIM_ENABLED)) {
    if (ds_u8(0x5997)) ds_w16(DS_SIM_ACC, 0xffff); /* busy: retry on the next interrupt */
    else f_0000_02e6();
  }
  return tick;
}

void match_tick(void) {
  for (int guard = 0; guard < 4 && !interrupt(); guard++) {}
  if (ds_u8(DS_SIM_READY)) {
    snapshot();
    ds_w8(DS_SIM_READY, 0);
    ds_w16(0xbaa4, ds_u16(0xbaa4) + 1); /* frame counter, as the original frame loop (0000:01ad) */
  }
}

bool match_over(void) { return ds_u16(DS_MATCH_EXIT) != 0; }

/* Progress from the current snapshot toward the next sim step, for interpolation, at the
 * displayed moment: tick_alpha (0..1) of the way from this 60 Hz tick to the next.
 *
 * DS:5b02 alone moves in whole timer interrupts (2 or 3 per tick), so it would make motion
 * step unevenly (e.g. 8, 12, 8, 12 units a frame). Instead, work out the accumulator at the
 * exact time: the interrupt that carried the tick came DS:5b0a/0x6975 of an interrupt
 * period after the tick's ideal time (when the 60 Hz accumulator crossed 65536), so take
 * that much step back off; then add the time since the tick (145.65 interrupts a second at
 * 60.0075 ticks a second). Below 0 means a step fired in that overshoot: the moment is
 * still in the previous pair, which is approximated by extrapolating the new pair back
 * (the renderer allows down to -0.5), so a frame is never held. */
static double sim_alpha(double tick_alpha) {
  double step = ds_u16(DS_SIM_STEP);
  if (ds_u8(DS_PHASE) == 1) step = (double)((ds_u16(DS_SIM_STEP) << 1) & 0xffff);
  double per_tick = 65536.0 / 0x6975;           /* interrupts per 60 Hz tick: 2.4275 */
  double overshoot = ds_u16(DS_TICK_ACC) / (double)0x6975;
  double acc = ds_u16(DS_SIM_ACC) + step * (tick_alpha * per_tick - overshoot);
  if (!ds_u8(DS_SIM_ENABLED)) acc = ds_u16(DS_SIM_ACC);
  /* Above 65536: the moment is past this pair, but the step comes only with the next
   * interrupt; extrapolated forward the same way (up to 1.5). */
  return acc / 65536.0;
}

/* --no-interp: show each sim step as it is (like the original, ~9 frames a second in play). */
bool g_opt_interpolate = true;

void match_draw(double tick_alpha) {
  match_render(s_prev, g_opt_interpolate ? sim_alpha(tick_alpha) : 1.0);
}

/* Debug: the sim state as text (headless --dump-players). */
void match_dump(void) {
  SDL_Log("phase %u  puck x %d y %d z %d owner %d  score %u-%u  clock %u",
          ds_u8(DS_PHASE), ds_s16(DS_PUCK), ds_s16(DS_PUCK + 2), ds_s16(DS_PUCK + 8),
          (int)ds_s8(DS_PUCK_OWNER), ds_u8(0x5912), ds_u8(0x5913), ds_u16(0x8fb6));
  for (int i = 0; i < NUM_PLAYERS; i++) {
    unsigned p = player_rec(i);
    SDL_Log("  %2d team %u ctrl %3d act %3u face %3u x %6d y %6d spd %3u flags %02x",
            i, ds_u8(p + 0x1d), (int)ds_s8(p + 0x17), ds_u8(p), ds_u8(p + 1),
            ds_s16(p + 2), ds_s16(p + 4), ds_u8(p + 0x16), ds_u8(p + 0x15));
  }
}

/* SDL scancode -> PC XT set-1 scancode (extended keys without the E0 prefix, which the
 * original keyboard ISR 0dfe:7084 ignores). 0 = no mapping. */
static int xt_scancode(SDL_Scancode s) {
  static const struct { SDL_Scancode sdl; uint8_t xt; } map[] = {
    { SDL_SCANCODE_ESCAPE, 0x01 }, { SDL_SCANCODE_1, 0x02 }, { SDL_SCANCODE_2, 0x03 }, { SDL_SCANCODE_3, 0x04 },
    { SDL_SCANCODE_4, 0x05 }, { SDL_SCANCODE_5, 0x06 }, { SDL_SCANCODE_6, 0x07 }, { SDL_SCANCODE_7, 0x08 },
    { SDL_SCANCODE_8, 0x09 }, { SDL_SCANCODE_9, 0x0a }, { SDL_SCANCODE_0, 0x0b }, { SDL_SCANCODE_MINUS, 0x0c },
    { SDL_SCANCODE_EQUALS, 0x0d }, { SDL_SCANCODE_BACKSPACE, 0x0e }, { SDL_SCANCODE_TAB, 0x0f },
    { SDL_SCANCODE_Q, 0x10 }, { SDL_SCANCODE_W, 0x11 }, { SDL_SCANCODE_E, 0x12 }, { SDL_SCANCODE_R, 0x13 },
    { SDL_SCANCODE_T, 0x14 }, { SDL_SCANCODE_Y, 0x15 }, { SDL_SCANCODE_U, 0x16 }, { SDL_SCANCODE_I, 0x17 },
    { SDL_SCANCODE_O, 0x18 }, { SDL_SCANCODE_P, 0x19 }, { SDL_SCANCODE_LEFTBRACKET, 0x1a },
    { SDL_SCANCODE_RIGHTBRACKET, 0x1b }, { SDL_SCANCODE_RETURN, 0x1c }, { SDL_SCANCODE_KP_ENTER, 0x1c },
    { SDL_SCANCODE_LCTRL, 0x1d }, { SDL_SCANCODE_RCTRL, 0x1d },
    { SDL_SCANCODE_A, 0x1e }, { SDL_SCANCODE_S, 0x1f }, { SDL_SCANCODE_D, 0x20 }, { SDL_SCANCODE_F, 0x21 },
    { SDL_SCANCODE_G, 0x22 }, { SDL_SCANCODE_H, 0x23 }, { SDL_SCANCODE_J, 0x24 }, { SDL_SCANCODE_K, 0x25 },
    { SDL_SCANCODE_L, 0x26 }, { SDL_SCANCODE_SEMICOLON, 0x27 }, { SDL_SCANCODE_APOSTROPHE, 0x28 },
    { SDL_SCANCODE_GRAVE, 0x29 }, { SDL_SCANCODE_LSHIFT, 0x2a }, { SDL_SCANCODE_BACKSLASH, 0x2b },
    { SDL_SCANCODE_Z, 0x2c }, { SDL_SCANCODE_X, 0x2d }, { SDL_SCANCODE_C, 0x2e }, { SDL_SCANCODE_V, 0x2f },
    { SDL_SCANCODE_B, 0x30 }, { SDL_SCANCODE_N, 0x31 }, { SDL_SCANCODE_M, 0x32 }, { SDL_SCANCODE_COMMA, 0x33 },
    { SDL_SCANCODE_PERIOD, 0x34 }, { SDL_SCANCODE_SLASH, 0x35 }, { SDL_SCANCODE_RSHIFT, 0x36 },
    { SDL_SCANCODE_KP_MULTIPLY, 0x37 }, { SDL_SCANCODE_LALT, 0x38 }, { SDL_SCANCODE_RALT, 0x38 },
    { SDL_SCANCODE_SPACE, 0x39 }, { SDL_SCANCODE_F1, 0x3b }, { SDL_SCANCODE_F2, 0x3c }, { SDL_SCANCODE_F3, 0x3d },
    { SDL_SCANCODE_F4, 0x3e }, { SDL_SCANCODE_F5, 0x3f }, { SDL_SCANCODE_F6, 0x40 }, { SDL_SCANCODE_F7, 0x41 },
    { SDL_SCANCODE_F8, 0x42 }, { SDL_SCANCODE_F9, 0x43 }, { SDL_SCANCODE_F10, 0x44 },
    { SDL_SCANCODE_HOME, 0x47 }, { SDL_SCANCODE_KP_7, 0x47 }, { SDL_SCANCODE_UP, 0x48 }, { SDL_SCANCODE_KP_8, 0x48 },
    { SDL_SCANCODE_PAGEUP, 0x49 }, { SDL_SCANCODE_KP_9, 0x49 }, { SDL_SCANCODE_KP_MINUS, 0x4a },
    { SDL_SCANCODE_LEFT, 0x4b }, { SDL_SCANCODE_KP_4, 0x4b }, { SDL_SCANCODE_KP_5, 0x4c },
    { SDL_SCANCODE_RIGHT, 0x4d }, { SDL_SCANCODE_KP_6, 0x4d }, { SDL_SCANCODE_KP_PLUS, 0x4e },
    { SDL_SCANCODE_END, 0x4f }, { SDL_SCANCODE_KP_1, 0x4f }, { SDL_SCANCODE_DOWN, 0x50 }, { SDL_SCANCODE_KP_2, 0x50 },
    { SDL_SCANCODE_PAGEDOWN, 0x51 }, { SDL_SCANCODE_KP_3, 0x51 }, { SDL_SCANCODE_INSERT, 0x52 },
    { SDL_SCANCODE_KP_0, 0x52 }, { SDL_SCANCODE_DELETE, 0x53 }, { SDL_SCANCODE_KP_PERIOD, 0x53 },
    { SDL_SCANCODE_F11, 0x57 }, { SDL_SCANCODE_F12, 0x58 },
  };
  for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
    if (map[i].sdl == s) return map[i].xt;
  return 0;
}

void match_sdl_key(int sdl_scancode, bool down) {
  int xt = xt_scancode((SDL_Scancode)sdl_scancode);
  if (xt) match_key_state(xt, down);
}
