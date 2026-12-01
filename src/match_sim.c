/* Match setup, sim tick, phase machine, clock, faceoff, puck and referee.
 * See match.h for the conventions and docs/match.md for the data model.
 *
 * Everything here works on g_ds at the original DS offsets. Register-based
 * helpers of the original (bp = player record, al/ah/cl in, CF out) become C
 * functions taking/returning those values.
 *
 * Team AI (0000:25da, 3364, 3830) is in match_ai.c, goalie pulling (598c) in
 * match_frame.c, sound effects in sfx.c. Fights (8bae, a968, a9e5, 627c) are in match_fight.c, the shot cam (bc8f, c0de,
 * be85, c2f5) in match_shotcam.c. */
#include "match.h"
#include "league.h"

#include <stdio.h>
#include <string.h>

/* Extra entry points of this file (not in match.h yet). */

static void f_0000_0a5c(void);

/* --- DS access shorthands ------------------------------------------------- */
#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

#define PHASE()  RB(DS_PHASE)
#define PX()     RSW(0x53d6)
#define PY()     RSW(0x53d8)

static int16_t s16(int v) { return (int16_t)v; }
static int16_t abs16(int16_t v) { return (int16_t)(v < 0 ? -v : v); } /* cdq/xor/sub: abs(-32768) stays -32768 */

/* BIOS tick count 0040:006c, derived from the 60 Hz tick DS:5b06 (game-flow.md):
 * one BIOS tick per 8 timer interrupts, 65536/27000 interrupts per game tick. */
static uint32_t bios_now(void) { return (uint32_t)(((uint64_t)ds_u32(DS_TICKS) * 65536u) / (27000u * 8u)); }

/* --- stubs (other subsystems) -------------------------------------------- */
#include "sfx.h"
static void sound_fx(unsigned id) { sfx_play_ds((uint16_t)id); } /* 0dfe:bb80(bx = DS sound table): sfx.c */
static void f_0000_c40c(void) { sound_fx(0x0c90); WB(0x5a17, 1); } /* whistle sound */
static void f_0000_c427(void) { sound_fx(0x0cec); }               /* stick on puck */
static void f_0000_c453(void) { sound_fx(0x0d4a); }               /* goal horn */
static void f_0000_c41c(void) { sound_fx(0x0d33); }               /* slap shot */

/* 0000:cc22(song, force): with force, stop the current song first; then play the song unless
 * one is still playing. These cues are short organ stings, so the port plays them once (a
 * looped cue would keep the later, unforced ones from ever starting). The game asks for
 * NAME.MUS; some songs only ship packed as NAME.PMU. */
#include "music.h"
#include <SDL3/SDL.h>
static void music_cc22(const char *mus, bool force) {
  if (force) music_stop();
  else if (music_is_playing()) return;
  char path[1100];
  SDL_snprintf(path, sizeof path, "%s%s", match_sim_data_dir(), mus);
  if (SDL_GetPathInfo(path, NULL) && music_play(path, false)) return;
  size_t n = SDL_strlen(path);
  if (n > 4) { SDL_strlcpy(path + n - 4, ".PMU", 5); music_play(path, false); }
}
/* DS:adda: the four organ tunes cc22 picks from with rand() & 3 (DS:03ee names) */
static const char *const k_organ[4] = { "MARCH1.MUS", "CHARGE1.MUS", "CHARGE4.MUS", "MARCH2.MUS" };

/* Fights (a968, a9e5: match_fight.c) and the shot cam (c0de, be85, c2f5: match_shotcam.c)
 * are in match.h. Glue to the static helpers of this file they use: */
static void f_0000_83aa(void);
static void f_0000_86e0(void);
static void f_0000_31be(unsigned p);
static void f_0000_b985(unsigned side);
void match_sim_stoppage(void) { f_0000_83aa(); }
void match_sim_faceoff_spot(void) { f_0000_86e0(); }
void match_sim_keep_in_rink(unsigned p) { f_0000_31be(p); }
void match_sim_goal(unsigned side) { f_0000_b985(side); }
static void f_0000_598c(unsigned team) { match_frame_pull_goalie(team); } /* ported in match_frame.c */
static unsigned f_0000_5abe(unsigned team) {     /* TODO extra attacker for a pulled goalie */
  return RB(RW(0x590c + 2 * team) + 0x12 + RB(0x5910 + team) * 6);
}

/* Team AI: 0000:25da / 3364 / 3830 are in match_ai.c (see match.h). Glue for
 * match_ai.c to the static helpers of this file (defined further down). */
static void f_0000_73da(unsigned p);
static void f_0000_58f4(unsigned team);
static char s_data_dir[1024];
void match_sim_ai_73da(unsigned p) { f_0000_73da(p); }
void match_sim_ai_58f4(unsigned team) { f_0000_58f4(team); }
void match_sim_ai_598c(unsigned team) { f_0000_598c(team); }
const char *match_sim_data_dir(void) { return s_data_dir; }

/* --- math helpers (0dfe:af..) --------------------------------------------- */
/* 0dfe:af2e sin (256 per turn, table DS:2832, result -63..63); af2c = cos. */
static int16_t f_0dfe_af2e(uint8_t a) {
  uint8_t al = a & 0x7f;
  if (a & 0x40) al = (uint8_t)(0x80 - al);
  al = (uint8_t)(RB(0x2832 + al) >> 1);
  if (a & 0x80) al = (uint8_t)-al;
  return (int8_t)al;
}
static int16_t f_0dfe_af2c(uint8_t a) { return f_0dfe_af2e((uint8_t)(a + 0x40)); }

/* 0dfe:af4b angle of (x, y), table DS:2873[y*16 + x] after scaling to 0..15. */
static uint8_t f_0dfe_af4b(int16_t x, int16_t y) {
  unsigned cl = 0;
  uint16_t ax = (uint16_t)x, bx = (uint16_t)y;
  if (x < 0) { cl++; ax = (uint16_t)-ax; }
  if (y < 0) { cl ^= 3; bx = (uint16_t)-bx; }
  while ((int16_t)ax > 15 || (int16_t)bx > 15) { ax >>= 1; bx >>= 1; }
  uint8_t al = RB(0x2873 + (uint16_t)((bx << 4) + ax));
  if (cl) {
    if (cl & 1) al = (uint8_t)-al;
    if (cl != 3) al = (uint8_t)(al + 0x80);
  }
  return al;
}
/* 0dfe:af02: the far-call wrapper (x, y on the stack). */
static uint8_t f_0dfe_af02(int x, int y) { return f_0dfe_af4b(s16(x), s16(y)); }

/* 0dfe:af92 distance estimate: max + min/2. */
static uint16_t f_0dfe_af92(int16_t x, int16_t y) {
  int16_t a = abs16(y), b = abs16(x);
  if (a < b) { int16_t t = a; a = b; b = t; }
  return (uint16_t)((uint16_t)a + ((uint16_t)b >> 1));
}

/* 0dfe:afa9 velocity from angle al and speed bl: returns ax = cos part, bx = sin part. */
static void f_0dfe_afa9(uint8_t ang, uint8_t spd, int16_t *ax, int16_t *bx) {
  *bx = (int16_t)((int16_t)((int8_t)f_0dfe_af2e(ang) * (int8_t)spd) >> 3);
  *ax = (int16_t)((int16_t)((int8_t)f_0dfe_af2c(ang) * (int8_t)spd) >> 3);
}

/* 0000:c04b: ax*bx / cx (cx 0 -> 1). */
static int16_t f_0000_c04b(int16_t ax, int16_t bx, int16_t cx) {
  int32_t p = (int32_t)ax * bx;
  if (cx == 0) cx = 1;
  return (int16_t)(p / cx);
}

/* 0000:3328 distance estimate, also stored in DS:a640. */
static uint16_t f_0000_3328(int a, int b) {
  int16_t x = abs16(s16(a)), y = abs16(s16(b));
  int16_t r = x > y ? (int16_t)(x + y / 2) : (int16_t)(y + x / 2);
  WW(0xa640, r);
  return (uint16_t)r;
}

/* 0000:6c9e clamp(v, lo, hi) (signed words). */
static int16_t f_0000_6c9e(int16_t v, int16_t lo, int16_t hi) {
  if (v < lo) v = lo;
  if (v > hi) v = hi;
  return v;
}
/* 0000:5676 clamp(lo, hi, v) with byte bounds, returns the low byte. */
static uint8_t f_0000_5676(unsigned lo, unsigned hi, int v) {
  int16_t x = s16(v);
  if (x < (int16_t)(lo & 0xff)) x = (int16_t)(lo & 0xff);
  if (x > (int16_t)(hi & 0xff)) x = (int16_t)(hi & 0xff);
  return (uint8_t)x;
}

/* strcat into DS (1c26 string code inlined by the compiler). */
static void ds_strcat(unsigned dst, const char *src) {
  unsigned d = dst;
  while (RB(d)) d++;
  do { WB(d++, (uint8_t)*src); } while (*src++);
}
static void ds_strcat_ds(unsigned dst, unsigned src) { ds_strcat(dst, (const char *)&g_ds[src]); }

/* --- controllers (0dfe:afce / b217) ---------------------------------------- */
/* 0dfe:afce controller_read(n): copy 16 bytes of controller n to DS:5fc2, ptr DS:5fd4. */
static void f_0dfe_afce(unsigned n) {
  unsigned si = RW(0x2974 + 2 * n);
  WW(0x5fd4, si);
  memmove(&g_ds[0x5fc2], &g_ds[si], 16);
}
/* 0dfe:b217 clear the A/dir events of the controller last read. */
static void f_0dfe_b217(void) {
  unsigned bx = RW(0x5fd4);
  WW(0x5fc8, 0);
  WW(0x5fca, 0);
  WW(bx + 6, 0);
  WW(bx + 8, 0);
}

/* --- on-ice text (0000:0d3a / 0d64; drawn by 0e2e in the renderer) ---------- */
/* 0000:0d3a rink_messages_clear */
static void f_0000_0d3a(void) {
  WW(0xbaaa, 0);
  for (unsigned s = 0xab3c, n = 8; n; n--, s += 0x36) WB(s + 0x0c, 0);
}
/* 0000:0d64 add message (x, y, text, colour, bg, duration in 60 Hz ticks).
 * Slot (8 x 0x36 at DS:ab3c): +0 next, +2 x, +4 y, +6 expiry tick (dword),
 * +a colour, +b bg, +c used, +d length, +e text. Linked from DS:baaa. */
static void f_0000_0d64(int x, int y, const char *text, unsigned color, unsigned bg, unsigned dur) {
  if (RB(0x53f9) != 0) return;
  unsigned slot = 0xab3c;
  int i;
  for (i = 0; i < 8; i++, slot += 0x36)
    if (RB(slot + 0x0c) == 0) break;
  if (i >= 8) return;
  size_t len = strlen(text);
  if (len > 0x36 - 0x0f) len = 0x36 - 0x0f;
  memcpy(&g_ds[slot + 0x0e], text, len);
  WB(slot + 0x0e + len, 0);
  WB(slot + 0x0d, len);
  WW(slot + 2, x);
  WW(slot + 4, y);
  ds_w32(slot + 6, ds_u32(DS_TICKS) + (uint16_t)dur);
  WB(slot + 0x0a, color);
  WB(slot + 0x0b, bg);
  WB(slot + 0x0c, 1);
  WW(slot, 0);
  unsigned si = 0xbaaa;
  while (RW(si) != 0) si = RW(si);
  WW(si, slot);
}

/* --- rosters (GPLAYERS.BIN) ------------------------------------------------- */
/* Roster record (0x1bb bytes): +0 player count, +1 team, +2 dirty, then 20
 * players x 0x16 from +3 (+2 word, +5 word of rating nibbles, +7, +8 number,
 * +9 index, +b name). Two cached slots at DS:8fd2 / 918d; DS:aa8e[slot] = the
 * league (DS:934f) the slot was loaded for, DS:9640 = slot used last. */
#define ROSTER_SIZE 0x1bb
#define ROSTER_SLOTS 0x8fd2

static char s_data_dir[1024];

void match_sim_set_data_dir(const char *dir) {
  snprintf(s_data_dir, sizeof s_data_dir, "%s", dir ? dir : "");
}

/* 0000:d0bc: read roster `team` from GPLAYERS.BIN (OPLAYERS.BIN when DS:934f != 0, d19e). */
static void f_0000_d0bc(unsigned slot, int team) {
  char path[1100];
  snprintf(path, sizeof path, "%s%s", s_data_dir, RB(0x934f) ? "OPLAYERS.BIN" : "GPLAYERS.BIN");
  FILE *f = fopen(path, "rb");
  if (f) {
    if (fseek(f, (long)team * ROSTER_SIZE, SEEK_SET) != 0 ||
        fread(&g_ds[slot], 1, ROSTER_SIZE, f) != ROSTER_SIZE)
      memset(&g_ds[slot], 0, ROSTER_SIZE);
    fclose(f);
  } else {
    memset(&g_ds[slot], 0, ROSTER_SIZE);
  }
  WB(slot + 1, team);
  WB(slot + 2, 0);
}

/* 0000:d15e forget the cached rosters (init c792 and state_match's exit 02d8). Without it
 * DS:aa8e is 0 = league 0 and both empty slots claim team 0, so ce6a would hand team 0
 * (Vancouver) an empty roster: no players' names or numbers ("GOAL: #0:"). */
void match_sim_rosters_forget(void) {
  WB(0xaa8e, 0xff);
  WB(0xaa8f, 0xff);
  WB(ROSTER_SLOTS + 2, 0);
  WB(ROSTER_SLOTS + ROSTER_SIZE + 2, 0);
  WW(0x9640, 0);
}

/* 0dfe:1544 player rating: roster, player idx, a = penalise players already in
 * a line, c = subtract fatigue, e = position code (DS:10e2[slot]) or < 0. */
static uint8_t f_0dfe_1544(unsigned roster, unsigned idx, int a, int c, int8_t e) {
  uint8_t team = RB(roster + 1);
  if (team >= 0x14) team = (uint8_t)(team - 0x14);
  unsigned s = roster + (uint16_t)(0x16 * (uint8_t)idx) + 3;
  uint16_t w = RW(s + 5);
  int16_t v = (int16_t)(((w >> 4) & 0xf) * 6 + 0x9f);
  if ((RB(s + 5) & 0xf) < 4) {
    if ((w & 0x0f00) < 0x0300) v -= 0xf;
    if ((w & 0x0f00) > 0x0a00) v -= 0xf;
    if ((w & 0xf000) < 0x2000) v -= 0x16;
    if ((w & 0xf000) > 0xa000) v -= 0x16;
  } else {
    if ((w & 0x0f00) < 0x0500) v -= 0xf;
    if ((w & 0x0f00) > 0x0c00) v -= 0xf;
    if ((w & 0xf000) < 0x7000) v -= 0x16;
    if ((w & 0xf000) > 0xd000) v -= 0x16;
  }
  if (RB(s + 7) < 5) v -= 8;
  if (RB(s + 7) > 0xb) v -= 0xf;
  if (a && (RB(s + 5) & 0xf)) {
    unsigned si = 0xae1c + 0x41u * team;
    for (int k = 0; k < 0x12; k++)
      if (RB(si + k) == (uint8_t)idx) v -= 0x78;
  }
  if (c) {
    unsigned f = 0x595f + (uint8_t)idx;
    if (team == RB(0x08f9)) f += 0x14;
    v = (int16_t)(v - RB(f) / 3 + 0x14);
  }
  if (e >= 0) {
    int cls = (int8_t)RB(0x10e2 + (w & 0xf));
    v = (int16_t)(v + RSW(0x10e8 + e * 6 + cls * 2));
  }
  if (v < 0) v = 0;
  if (v > 0xff) v = 0xff;
  return (uint8_t)v;
}

/* 0dfe:126a team rating -> GTEAMS record +0x2a (DS:ae34). */
static void f_0dfe_126a(unsigned roster) {
  uint8_t team = RB(roster + 1);
  if (team >= 0x14) return;
  int16_t sum = 0;
  int8_t cnt[3] = { 0, 0, 0 };
  unsigned n = RB(roster);
  for (unsigned i = 0; i < n; i++) {
    sum = (int16_t)(sum + f_0dfe_1544(roster, i, 0, 0, -1));
    cnt[(int8_t)RB(0x10e2 + (RW(roster + 8 + 0x16 * i) & 0xf))]++;
  }
  sum = n ? (int16_t)(sum / (int)n) : 0;
  if (cnt[0] < 1) sum -= 0x80;
  if (cnt[1] < 8) sum = (int16_t)(sum - (8 - cnt[1]) * 0x1e);
  if (cnt[2] < 5) sum = (int16_t)(sum - (5 - cnt[2]) * 0x14);
  if (sum < 0) sum = 0;
  unsigned r = 0xae34 + 0x41u * team;
  if (RB(r) != (uint8_t)sum) { WB(r, sum); WB(0x0e1c, 1); }
}

/* 0dfe:16d6 pick the 3 lines of a CPU team (GTEAMS record +0x12, 3 x 6). */
static void f_0dfe_16d6(unsigned roster) {
  uint8_t team = RB(roster + 1);
  if (team >= 0x14) return;
  uint8_t n = RB(roster);
  unsigned t = 0xae0a + 0x41u * team;
  memset(&g_ds[t + 0x12], 0xff, 18);
  for (int l = 0; l < 3; l++) {
    for (int slot = 0; slot < 6; slot++) {
      int best = -1;
      uint8_t bi = 0;
      for (unsigned i = 0; i < n; i++) {
        int r = f_0dfe_1544(roster, i, 1, 0, (int8_t)RB(0x10e2 + slot));
        if (r > best) { best = r; bi = (uint8_t)i; }
      }
      WB(t + 0x12 + 6 * l + slot, bi);
      WB(0x0e1c, 1);
    }
  }
}

/* 0000:ce6a roster for a team (cached in 2 slots), returns its DS offset.
 * Not ported: the write-back of a dirty slot (d0fc, league saves) and the league
 * updates d214 (teams >= 20), cf82 (GTEAMS +0x2b flags) and d344 (+0x0c/+0x0d). */
static unsigned f_0000_ce6a(int8_t team) {
  unsigned r = 0;
  if (team >= 0) {
    unsigned dx = 0, cx = RW(0x9640);
    for (unsigned si = 0; si < 2; si++)
      if (RB(0xaa8e + si) == RB(0x934f) && RB(ROSTER_SLOTS + 1 + si * ROSTER_SIZE) == (uint8_t)team) {
        dx = ROSTER_SLOTS + si * ROSTER_SIZE;
        cx = si;
      }
    WW(0x9640, cx);
    r = dx;
    if (!dx) {
      WW(0x9640, cx < 1);
      r = ROSTER_SLOTS + RW(0x9640) * ROSTER_SIZE;
      f_0000_d0fc(r);                    /* write back a dirty (league) roster (league.c) */
      WB(0xaa8e + RW(0x9640), RB(0x934f));
      f_0000_d0bc(r, team);
    }
  }
  if (r) {
    if ((uint8_t)team < 0x14) f_0dfe_126a(r);
    league_roster_update(team, r);       /* d214 / cf82 / d344 (league.c) */
  }
  return r;
}

/* 0000:837e stats record of a player: roster(team) + 0x16 * player+23 + 3. */
static unsigned f_0000_837e(unsigned p) {
  unsigned base = RB(p + 0x1d) ? RW(0x08fe) : RW(0x08fc);
  return (uint16_t)(base + 0x16 * RB(p + 0x23) + 3);
}

/* --- player ratings, line changes ----------------------------------------- */
/* 0000:73da player ratings from the stats record: +24 max speed, +26, +25. */
static void f_0000_73da(unsigned p) {
  if (RB(p + 0x22) == 0x0c) {
    WB(p + 0x24, 3);
    WB(p + 0x26, 0xf);
    WB(p + 0x25, 0xf);
    WB(p + 0x2d, RB(p + 0x24));
    return;
  }
  unsigned t = RB(p + 0x1d), pos = RB(p + 0x22);
  unsigned s = f_0000_837e(p);
  unsigned si = t * 6 + pos;
  WB(0x9416 + si, RB(0x10e2 + (RW(s + 5) & 0xf)) == RB(0x10e2 + pos) ? 0 : 1);
  WB(0xa966 + si, f_0dfe_1544(RW(0x08fc + 2 * t), RB(s + 9), 0, 1, (int8_t)RB(0x10e2 + pos)));
  unsigned fb = (t ? 0x14u : 0u) + RB(s + 9);
  uint8_t fat = RB(0x595f + fb);
  WB(0xba60 + fb, 1);
  uint16_t w = RW(s + 5);
  int n1 = (w >> 4) & 0xf, n2 = RB(s + 6) & 0xf, n3 = (w >> 12) & 0xf;
  uint8_t b16 = (uint8_t)(RB(s + 7) + 0x11);
  int f3 = fat >> 3;
  int v = -((b16 >> 1) + f3 + n2 + n3 - n1) + 0x42;
  v = s16(v);
  int av = v < 0 ? -((-v) >> 3) : v >> 3;
  WB(p + 0x24, f_0000_5676(2, 5, av));
  v = n2 - f3 + n1 + n3 + 5;
  v -= b16 > 0x1e ? b16 - 0x1e : -(b16 - 0x1e);
  WB(p + 0x26, f_0000_5676(0, 15, s16(v) / 2));
  v = (b16 >> 2) - f3 + n1 + 10;
  v -= n3 > 8 ? n3 - 8 : -(n3 - 8);
  v -= n2 > 8 ? n2 - 8 : -(n2 - 8);
  if (RB(0x10e2 + (RW(s + 5) & 0xf)) != 1) v -= 10;
  WB(p + 0x25, f_0000_5676(0, 15, s16(v) / 2));
  WB(p + 0x2d, RB(p + 0x24));
}

/* 0000:73a4: recompute one player's ratings per call, round robin (DS:53bc). */
static void f_0000_73a4(void) {
  WW(0x53bc, RSW(0x53bc) + 1);
  if (RSW(0x53bc) >= 0xd) WW(0x53bc, 0);
  unsigned p = (uint16_t)(0x2e * RSW(0x53bc) + DS_PLAYERS);
  if (RB(p) != 0) f_0000_73da(p);
}

/* 0000:5576 line change for `team` to line DS:5910[team]. */
static void f_0000_5576(unsigned team) {
  WB(0x598e + team, 8);
  unsigned lp = RW(0x590c + 2 * team) + RSB(0x5910 + team) * 6 + 0x12;
  if (PHASE() == 6) return;
  unsigned p = team ? 0x5511 : DS_PLAYERS;
  for (int k = 0; k < 6; k++, p += PLAYER_SIZE) {
    unsigned al = (k == 0 && RB(0x591e + team)) ? f_0000_5abe(team) : RB(lp + k);
    WB(p + 0x29, al);
    if (RB(p + 0x15) & 0x20) WB(p + 0x23, al);
    if (RB(p + 0x23) == RB(p + 0x29)) f_0000_73da(p);
  }
  if (RB(0x53f8) == 5) {
    char buf[8];
    snprintf(buf, sizeof buf, "%d", RSB(0x5910 + team) + 1); /* DS:31d0 "%d" */
    f_0000_0d64(team ? 0x130 : 8, 0xb8, buf, RB(0x08fa + team), 0, 0x50);
  }
}

/* 0000:58f4 CPU line change at a faceoff: pick the least tired line (DS:ba52). */
static void f_0000_58f4(unsigned team) {
  if (RB(0xacec) == 0) return;
  if (RSB(0x08f4 + team) >= 0) return;
  unsigned di = RB(0x5910 + team), b = team * 3;
  int cx = RB(0xba52 + b + di) - 0x14;
  for (unsigned si = 0; si < 3; si++)
    if ((int)RB(0xba52 + b + si) < cx) { di = si; cx = RB(0xba52 + b + si); }
  if (di != RB(0x5910 + team)) {
    WB(0x5910 + team, di);
    f_0000_5576(team);
  }
}

/* 0000:7602: CPU sides with the goalie pulled toggle it back at a faceoff. */
static void f_0000_7602(void) {
  for (unsigned si = 0; si < 2; si++)
    if (RSB(0x08f4 + si) < 0 && RB(0x591e + si)) f_0000_598c(si);
}

/* 0000:70c6 fatigue (every 20 sim ticks, DS:5987): DS:595f[team*20 + roster idx]. */
static void f_0000_70c6(void) {
  WB(0x5987, 0x13);
  if (PHASE() == 6) return;
  uint8_t fl[0x28], onice[6], cnt[2] = { 0, 0 };
  memset(fl, 0, sizeof fl);
  memset(onice, 0, sizeof onice);
  unsigned si = DS_PLAYERS, tm = 0, base = 0, dx = 0;
  for (unsigned cx = 0; cx < 12; cx++, dx++, si += PLAYER_SIZE) {
    if (cx == 6) { base = 0x14; dx = 0; tm = 1; }
    if (RB(si) == 0 || RB(si + 0x15) & 0x20 || RB(si + 0x27) & 0x10) continue;
    onice[dx] = 1;
    cnt[tm]++;
    if (PHASE() == 4) {
      unsigned di = RB(si + 0x23) + base;
      if (RB(0x595f + di) < 0x8c && RB(si + 0x16) != 0) {
        WB(0x595f + di, RB(0x595f + di) + (RB(0xad3a + tm) ? 3 : 2));
        if (di < sizeof fl) fl[di] = 1;
      }
    }
  }
  WB(0xad3a, cnt[1] > cnt[0]);
  WB(0xad3b, cnt[0] > cnt[1]);
  for (unsigned i = 0; i < 0x28; i++)
    if (!fl[i] && RB(0x595f + i)) WB(0x595f + i, RB(0x595f + i) - 1);
  for (unsigned t = 0; t < 2; t++) {
    unsigned s = RW(0x590c + 2 * t) + 0x12;
    for (unsigned l = 0; l < 3; l++) {
      unsigned sum = 0, n = 0;
      for (unsigned c = 0; c < 6; c++, s++)
        if (onice[c]) { sum += RB(0x595f + t * 0x14 + RB(s)); n++; }
      if (!n) n = 1;
      WB(0xba52 + t * 3 + l, sum / n);
    }
  }
  WB(0xacec, 1);
}

/* 0000:72f0 once a minute: goalie minutes (stats +2) for players 0 and 6. */
static void f_0000_72f0(void) {
  for (unsigned p = DS_PLAYERS, k = 0; k < 2; k++, p += 0x114) {
    if (RB(p) == 0) continue;
    unsigned s = f_0000_837e(p);
    if ((RB(s + 5) & 0xf) == 0) WW(s + 2, RW(s + 2) + 1);
  }
}

/* 0000:8438 penalty over for player i. */
static void f_0000_8438(unsigned i) {
  WW(0x592c + 2 * i, 0);
  unsigned p = player_rec((int)i);
  if (RB(p + 0x27) & 4) {
    WB(p, 3);
    WB(p + 0x18, 3);
    WB(p + 0x19, 0xc0);
    if (RB(0x53f8) == 5 && RB(0x9a52) == 0)
      f_0000_0d64(i >= 6 ? 0xd8 : 8, 0x18, "Penalty Over" /* DS:3c1e */, i >= 6 ? RB(0x08fb) : RB(0x08fa), 0, 0x5a);
    WB(0x9a52, 0);
  }
  WB(p + 0x27, RB(p + 0x27) & 0xeb);
  WB(p + 0x15, RB(p + 0x15) & 0xfe);
  f_0000_73da(p);
}

/* 0000:8404 each clock second: penalty timers. */
static void f_0000_8404(void) {
  for (unsigned i = 0; i < 12; i++) {
    unsigned a = 0x592c + 2 * i;
    if (RW(a) != 0) {
      WW(a, RW(a) - 1);
      if (RW(a) == 0) f_0000_8438(i);
    }
  }
}

/* 0000:84d0 clear all penalties. */
static void f_0000_84d0(void) {
  for (unsigned i = 0; i < 12; i++)
    if (RW(0x592c + 2 * i) != 0) f_0000_8438(i);
}

/* --- player init ------------------------------------------------------------ */
/* 0000:6fd0 init player i (0..12) from the current line. */
static void f_0000_6fd0(unsigned i) {
  unsigned slot = i, team = 0;
  if (i >= 6) { slot -= 6; team = 1; }
  unsigned p = player_rec((int)i);
  WB(p + 0x17, 4);
  WB(p + 0x1d, team);
  WB(p + 0x22, slot);
  WB(p + 0x15, 0);
  WB(p + 0x27, 0x18);
  WB(p + 0x1e, i);
  unsigned di = RB(0x5910 + team) * 6 + RW(0x590c + 2 * team);
  WB(p + 0x23, RB((uint16_t)(slot + di + 0x12)));
  WB(p + 0x29, RB(p + 0x23));
  WB(p, 0);
  WB(p + 0x18, 0xff);
  WB(p + 0x01, 0xc0);
  WW(p + 0x02, team ? 0x2d0 : -0x2d0);
  WW(p + 0x04, 0x500);
  WB(p + 0x14, slot << 3);
  WW(p + 0x06, 0);
  WW(p + 0x08, 0);
  WB(p + 0x16, 0);
  WB(p + 0x2d, RB(p + 0x24));
  WB(p + 0x20, 0);
  WB(p + 0x1f, 6);
  if (i != 12) {
    if (RB(0x08f2) == 4) {           /* 4 a side: slots 0, 1, 2, 4 */
      if (slot > 4 || slot == 3) return;
    } else if (slot >= RB(0x08f2)) {
      return;
    }
  }
  WB(p, 3);
}

/* 0000:984b swap the two sides (between periods, or for the keyboard layout). */
static void swap_words(unsigned a, unsigned n) {
  for (; n; n--, a += 4) { unsigned t = RW(a); WW(a, RW(a + 2)); WW(a + 2, t); }
}
static void swap_bytes(unsigned a, unsigned n) {
  for (; n; n--, a += 2) { unsigned t = RB(a); WB(a, RB(a + 1)); WB(a + 1, t); }
}
static void swap_blocks(unsigned a, unsigned n) {
  for (unsigned i = 0; i < n; i++) { unsigned t = RB(a + i); WB(a + i, RB(a + n + i)); WB(a + n + i, t); }
}
static void f_0000_984b(void) {
  swap_words(0x08fc, 1);
  swap_bytes(0x08f4, 4);
  swap_words(0x58fc, 5);
  swap_bytes(0x5910, 9);
  swap_blocks(DS_PLAYERS, 0x114);
  swap_blocks(0x592c, 0x0c);
  swap_blocks(0x595f, 0x14);
  swap_blocks(0x599c, 0x14);
  swap_blocks(0x59c4, 0x14);
  swap_blocks(0x59ec, 0x14);
  for (unsigned di = 0x0904; di < 0x0908; di++) {
    int al = (uint8_t)(RB(di) + 6);
    if ((int8_t)al >= 0x0c) al -= 0x0c;
    WB(di, al);
  }
}

/* 0000:5868 re-init players whose roster index no longer matches their line. */
static void f_0000_5868(void) {
  unsigned si = DS_PLAYERS, di = 0x590c, t = 0;
  int slot = 0;
  for (unsigned k = 0; k < 12; k++, si += PLAYER_SIZE, slot++) {
    if (k == 6) { di += 2; t++; slot -= 6; }
    unsigned lp = RW(di) + RB(0x5910 + t) * 6 + 0x12;
    if (RB((uint16_t)(lp + slot)) != RB(si + 0x23) && RB(si) != 0 && !(RB(si + 0x27) & 4))
      f_0000_6fd0(k);
  }
}

/* 0000:6e52 human sides and players. */
static void f_0000_6e52(void) {
  WB(0x5914, 0);
  WB(0x5915, 1);
  WB(0x5916, 0);
  WB(0x5917, 0);
  WB(0x08f6, 0);
  WB(0x08f7, 0);
  if (!RB(DS_DEMO)) {
    if ((RSB(0x08f4) < 0 || RSB(0x08f5) < 0) && RB(0x0900) < 4 && RB(0x0901) < 4)
      WB(0x0912, 1);                      /* both controllers on one side */
    unsigned cx = RSB(0x08f4) < 0 ? 7 : 1;
    uint8_t dl = RB(0x0912);
    for (unsigned si = 0; si < 2; si++) {
      unsigned di = cx >= 6 ? 1 : 0;
      if (RB(0x0900 + si) < 4) {
        WB(0x08f6 + di, 1);
        WB(0x0904 + si, cx);
      }
      cx += dl ? 1 : 6;
    }
    for (unsigned si = 0; si < 2; si++) {
      if (RB(0x08f6 + si)) continue;
      if (RB(0xadd8) == 0) WB(0x08f4 + si, 0xff);
      else if (RSB(0x08f4 + si) >= 0) WB(0x5916 + si, 1);
    }
    /* keyboard layouts: first controller type of DS:04a6 (Kb1, Kb2, Joy1, Joy2)
     * in use decides; layout DS:04ac[k] for that side, the other one the other. */
    for (unsigned k = 0; RSB(0x04a6 + k) >= 0; k++) {
      unsigned si;
      for (si = 0; si < 2; si++)
        if (RB(0x04a6 + k) == RB(0x0900 + si)) break;
      if (si == 2) continue;
      unsigned di = RB(0x0904 + si) < 6 ? 0 : 1;
      uint8_t al = RB(0x04ac + k);
      WB(0x5914 + di, al);
      WB(0x5914 + (di == 0), al == 0);
      if (RB(0x5914)) f_0000_984b();
      break;
    }
  }
  for (unsigned i = 0; i < 13; i++) f_0000_6fd0(i);
  for (unsigned si = 0; si < 2; si++) {
    if (RSB(0x08f4 + si) < 0) {
      f_0dfe_16d6(RW(0x08fc + 2 * si));
      WB(0x5914 + si, 0xff);
    }
  }
}

/* 0000:6cbc team/roster setup. The caller has copied GTEAMS.BIN to DS:ae0a
 * (cdec(DS:934f) is not needed). */
static void f_0000_6cbc(void) {
  WW(0x08fc, f_0000_ce6a(RSB(0x08f8)));
  WW(0x590c, 0xae0a + 0x41 * RB(0x08f8));
  WB(0x08fa, 2);
  WW(0x08fe, f_0000_ce6a(RSB(0x08f9)));
  WW(0x590e, 0xae0a + 0x41 * RB(0x08f9));
  WB(0x08fb, 5);                         /* 7 on CGA (DS:5cb0 == 4) */
  WW(0xad32, 0x3f8);
  WB(0x5998, 0);
  WB(0x599b, 0);
  WB(DS_PHASE, 1);
  WB(0x591f, 0); WB(0x591e, 0); WB(0x5a17, 0); WB(0x5911, 0);
  WB(0x5910, 0); WB(0x5913, 0); WB(0x5912, 0);
  for (unsigned t = 0; t < 2; t++) {
    memset(&g_ds[0x599c + t * 0x14], 0, 0x14);
    memset(&g_ds[0x59c4 + t * 0x14], 0, 0x14);
    memset(&g_ds[0x59ec + t * 0x14], 0, 0x14);
    for (unsigned k = 0; k < 3; k++) WB(0x5918 + t + 2 * k, 0);
  }
  WW(0x5946, 0);
  WW(0x5944, 0);
  WB(0x9355, 1);
  WB(0x598b, 0xff);
  f_0000_0a5c();
  f_0000_84d0();
  memset(&g_ds[0x595f], 0, 0x28);
  memset(&g_ds[0xba60], 0, 0x28);
  WB(0xacec, 0);
  WB(0x5987, 0);
  f_0000_70c6();
  WB(0x5921, 1); WB(0x5920, 1);
  WB(0x5988, 0);
  WB(0x53fb, 1); WB(0x53fa, 1); WB(0x53fc, 1);
  /* ad32 += dd40(...) - 0x3f8: a copy-protection checksum. 0x446e is the value
   * that makes 97ec's "ax + ad32 + 0xbb92" a no-op, i.e. the check passed. */
  WW(0xad32, 0x446e);
  if (RB(DS_DEMO)) {
    /* DS:04a4 lives for the whole run in the original; the port reloads DS for every
     * match (ds_init), so the count is kept here and copied in and out. */
    static int s_demo_count = -1;
    if (s_demo_count < 0) s_demo_count = RB(0x04a4);
    WB(0x04a4, (unsigned)s_demo_count);
    WB(0x04a4, RB(0x04a4) + 1);
    if (RSB(0x04a4) >= 3) {             /* every 3rd demo starts with a fight */
      WB(0x04a4, 0);
      WB(0x5993, 0);
      WW(0x5922, 0x542b);
      WW(0x5924, 0x553f);
      WB(DS_PHASE, 7);
    }
    s_demo_count = RB(0x04a4);
  }
}

/* --- clock ----------------------------------------------------------------- */
/* 0000:0a5c period_clock_init */
static void f_0000_0a5c(void) {
  WW(0xbab4, 0x3b);
  WB(0xa8ae, 0x3c);
  if (RB(DS_DEMO)) WW(0x8fb6, 0x3c);
  else WW(0x8fb6, 0x3c * RB(0x08f1));
  if (RSB(0x9355) > 3) {                 /* overtime */
    if (RB(0xadd8) == 1 && RB(0x091e) != 2) WW(0x8fb6, RSW(0x8fb6) / 4);
    if (RSW(0x8fb6) < 0x78) WW(0x8fb6, 0x78);
  }
  WB(0x9a78, 0);
  WB(0x939f, 1);
  WB(0x5999, 0);
}

static void f_0000_b97a(unsigned msg);

/* 0000:8916 period_end_check: sets DS:9a78 |= 0x40 (game over) and the winner DS:5996. */
static void f_0000_8916(void) {
  int lim = RB(0x9a78) ? 3 : 4;
  if (lim > RSB(0x9355)) return;
  if (RB(0x5912) != RB(0x5913)) WB(0x9a78, 0x40);
  if (lim + 1 <= RSB(0x9355) && RB(0xadd8) == 1 && RB(0x091e) == 1) WB(0x9a78, 0x40);
  if (!(RB(0x9a78) & 0x40)) return;
  f_0000_b97a(0x0e);                     /* END OF GAME */
  if (RB(0x5912) > RB(0x5913)) { WB(0x5996, 0); return; }
  if (RB(0x5913) > RB(0x5912)) WB(0x5996, 1);
}

/* 0000:0abe period_clock_tick: elapsed 60 Hz ticks since the last call (<= 100). */
static void f_0000_0abe(void) {
  uint32_t now = ds_u32(DS_TICKS);
  uint32_t el = now - ds_u32(0x53ac);
  ds_w32(0x53ac, now);
  if (el > 0x64) el = 0;
  if (PHASE() != 4 && PHASE() != 3) return;
  WW(0xbab4, RW(0xbab4) - el);
  while (RSW(0xbab4) < 0) {
    WW(0x8fb6, RW(0x8fb6) - 1);
    WW(0xbab4, RW(0xbab4) + 0x3c);
    f_0000_8404();
    WB(0xa8ae, RB(0xa8ae) - 1);
    if (RSB(0xa8ae) <= 0) { WB(0xa8ae, 0x3c); f_0000_72f0(); }
  }
  if (RSW(0x8fb6) <= 0) {
    WB(0x9a78, 0x80);
    f_0000_8916();
    if (!(RB(0x9a78) & 0x40)) f_0000_b97a(0x0d); /* END OF PERIOD */
  }
}

/* --- faceoff ----------------------------------------------------------------- */
/* 0000:c22a give the goalie back to its controller after the shot cam. */
static void f_0000_c22a(void) {
  if (RW(0x5aba) == 0 || RW(0x58ea) == 0) return;
  unsigned bx = RW(0x5aba);
  WB(bx + 0x17, RB(0x53f6));
  WW(0x5aba, 0);
  WB(bx + 0x15, RB(bx + 0x15) & 0xfe);
  WB(RW(0x58ea) + 0x17, 4);
}

/* 0000:bc5d shot cam off. */
void f_0000_bc5d(void) {
  if (RB(0x53f9) != 1) return;
  WB(0x53f9, 0);
  WB(0x53fb, 1);
  WB(0x53f8, RB(0x090e) ? 5 : 0);
  WB(0x53fa, 1);
  WB(0x53fc, 1);
  f_0000_c22a();
}

/* 0000:31be keep an AI target inside the rink (corners cut at 45 degrees). */
static void f_0000_31be(unsigned p) {
  int16_t a = abs16(RSW(p + 0x0c)), b = abs16(RSW(p + 0x0e));
  if (a > 0xba0) a = 0xba0;
  if (b > 0x4e0) b = 0x4e0;
  if (a > 0x960 && b > 0x2a0) {
    int16_t cx = a, dx = b;
    do { cx -= 0x20; dx -= 0x20; } while ((int16_t)((cx - 0x960) + (dx - 0x2a0)) > 0x240);
    a = cx;
    b = dx;
  }
  WW(p + 0x0c, RSW(p + 0x0c) >= 0 ? a : -a);
  WW(p + 0x0e, RSW(p + 0x0e) >= 0 ? b : -b);
}

/* 0000:6a2a faceoff position of player i (spots DS:0480..04a3 by DS:9a80[team]). */
static void f_0000_6a2a(unsigned i) {
  unsigned slot = i, team = 0;
  if (i >= 6) {
    slot -= 6;
    team = 1;
    if (i == 12) { team = 2; slot = 12; }
  }
  unsigned p = player_rec((int)i);
  WB(p + 0x1d, team);
  WB(p + 0x22, slot);
  WB(p + 0x1e, i);
  WB(p + 0x17, 4);
  if (!RB(DS_DEMO)) {
    for (unsigned si = 0; si < 2; si++)
      if (RB(0x0900 + si) < 4 && RB(0x0904 + si) == i) { WB(p + 0x17, RB(0x0900 + si)); break; }
  }
  if (RB(p) != 0 && !(RB(p + 0x27) & 4)) {
    WB(p + 0x15, (RB(p + 0x15) | 1) & 0xdf);
    WB(p + 0x1f, 6);
    WB(p + 0x18, 3);
    WB(p, 3);
    if (slot == 0 && RB(0x591e + team) == 0) {        /* goalie in the net */
      WB(p + 0x15, RB(p + 0x15) | 0x20);
      WB(p + 0x18, 0x0d);
      WB(p, 0x0d);
      WB(p + 0x20, 0);
      WB(p + 0x1f, 0);
      WW(p + 0x0c, 0xa50);
      if (RB(0x934e) == 0) WW(p + 0x0c, -0xa50);
      WW(p + 0x0e, 0);
    } else {
      if (i == 12) {                                   /* referee */
        WW(p + 0x0c, 0);
        WW(p + 0x0e, 0x80);
      } else {
        unsigned si = 0x5908 + 2 * team;
        if (RW(si) != 0) si = 0xab1e + 2 * team;       /* 1st / 2nd faceoff man */
        if (RW(si) == 0) WW(si, p);
        int16_t ox, oy;
        unsigned k = (unsigned)(int)RSB(0x9a80 + team);
        int16_t fx = RSW(0x5944);
        if (abs16(fx) > 0x640) {
          if ((fx < 0 && team != 0) || (fx > 0 && team == 0)) {   /* attacking end */
            ox = (int16_t)(RSB(0x048c + k) << 4);
            oy = (int16_t)(RSB(0x0492 + k) << 4);
          } else {                                               /* defending end */
            ox = (int16_t)(RSB(0x0498 + k) << 4);
            oy = (int16_t)(RSB(0x049e + k) << 4);
          }
        } else {                                                 /* neutral zone */
          ox = (int16_t)(RSB(0x0480 + k) << 4);
          oy = (int16_t)(RSB(0x0486 + k) << 4);
        }
        WB(0x9a80 + team, RB(0x9a80 + team) + 1);
        if (team == 0) ox = (int16_t)-ox;
        if (RSW(0x5946) < 0) oy = (int16_t)-oy;
        WW(p + 0x0c, ox);
        WW(p + 0x0e, oy);
      }
      WW(p + 0x0c, f_0000_6c9e(s16(RSW(p + 0x0c) + RSW(0x5944)), -0xa00, 0xa00));
      WW(p + 0x0e, f_0000_6c9e(s16(RSW(p + 0x0e) + RSW(0x5946)), -0x470, 0x470));
      f_0000_31be(p);
    }
    WB(p + 0x2d, RB(p + 0x24));
  }
  WB(p + 0x21, f_0dfe_af02(RSW(0x5944) - RSW(p + 0x0c), RSW(0x5946) - RSW(p + 0x0e)));
  WW(0xab22 + 2 * i, RW(p + 0x0c));
  WW(0xacee + 2 * i, RW(p + 0x0e));
  WB(0xab10 + i, RB(p + 0x21));
  f_0000_73da(p);
}

/* 0000:68e6 puck to the faceoff spot DS:5944/5946, all players to their spots. */
static void f_0000_68e6(void) {
  WB(DS_PUCK_OWNER, 0xff);
  WW(0x58e6, 0);
  WB(0x5995, 0);
  WW(0x53d6, RW(0x5944));
  WW(0x53d8, RW(0x5946));
  WW(0x53de, 0);
  WW(0x53e0, 0); WW(0x53dc, 0); WW(0x53da, 0); WW(0x592a, 0); WW(0x58f0, 0);
  WB(0x5a14, 1);
  WB(0xbab0, 0xff);
  WB(DS_PHASE, 1);
  WW(0x590a, 0); WW(0x5908, 0); WW(0xab20, 0); WW(0xab1e, 0);
  WB(0x9a81, 0); WB(0x9a80, 0);
  if (RB(0x598b) != 0x0a) { WB(0x598d, 0); WB(0x598c, 0); }
  WB(0x598b, 0xff);
  for (unsigned k = 0; k < 13; k++) f_0000_6a2a(RB(0x0472 + k));
  int16_t off = 0x80;
  for (unsigned t = 0; t < 2; t++, off = (int16_t)-off) {
    unsigned a = 0x5908 + 2 * t, b = 0xab1e + 2 * t;
    if (RB(0x598c + t) != 0 && RW(b) != 0) {  /* 3 violations: the 2nd man takes it */
      unsigned old = RW(a), si = RW(b);
      WW(old + 0x0c, RW(si + 0x0c));
      WW(old + 0x0e, RW(si + 0x0e));
      WB(old + 0x21, RB(si + 0x21));
      WW(a, si);
      f_0000_31be(si);
    }
    if (RW(a) != 0) {
      unsigned p = RW(a);
      WW(p + 0x0c, RSW(0x5944) - off);
      WW(p + 0x0e, RW(0x5946));
      WB(p + 0x21, f_0dfe_af02(off, 0));
      f_0000_31be(p);
    }
  }
}

/* 0000:7276 faceoff_setup */
static void f_0000_7276(void) {
  WB(DS_PHASE, 1);
  f_0000_bc5d();
  WB(0x53f8, 0);
  WB(0x53fa, 1);
  WB(0x53f9, 0);
  WB(0x53fb, 1);
  f_0000_68e6();
  /* music: cc22(DS:9350, 1) = ANTHEM.MUS before the first faceoff of the game (DS:939f set
   * and period 1), else cc22(DS:adda[rand() & 3], 1): one of the 4 organ tunes. */
  if (RB(0x939f) && RB(0x9355) == 1) music_cc22("ANTHEM.MUS", true);
  else music_cc22(k_organ[msc_rand() & 3], true);
  f_0000_7602();
  f_0000_58f4(0);
  f_0000_58f4(1);
  WB(0x939f, 0);
}

/* 0000:97ec number of fake drops before the real one, DS:53c9. */
static void f_0000_97ec(void) {
  unsigned ax;
  do ax = (unsigned)msc_rand() & 3; while (ax == 3);
  if (!RB(DS_DEMO)) {
    ax = (uint16_t)(ax + RW(0xad32) + 0xbb92);
    ax = (ax & 0xff) | (ax >> 8);
  }
  WB(0x53c9, ax);
}

/* 0000:937c faceoff_start: phase 2 (referee holds the puck up). */
static void f_0000_937c(void) {
  WB(0x53f8, 3);
  WB(0x53fa, 1);
  WB(DS_PHASE, 2);
  WB(0x5988, 0);
  WB(0x53c4, 0); WB(0x53c5, 0); WB(0x53c6, 0);
  WB(0x53c7, 8);
  WB(0x53c8, 0); WB(0x53d2, 0);
  WW(0x53ca, 0); WW(0x53ce, 0); WW(0x53d0, 0);
  WB(0x53d3, 0); WB(0x53d4, 0);
  WB(0x53cc, 0x10);
  f_0000_97ec();
}


/* 0000:95bb faceoff won by `p`: live play. */
static void f_0000_95bb(unsigned p) {
  WB(0x53f8, RB(0x090e) ? 5 : 0);
  WB(0x53fa, 1);
  WB(DS_PHASE, 4);
  WB(0x595d, 8);
  WW(0x58fc, RW(0x5908));
  WW(0x58fe, RW(0x590a));
  WW(0x5900, 0); WW(0x5902, 0); WW(0x5904, 0); WW(0x5906, 0);
  WB(0x5989, 0);
  WW(0x598e, 0);
  f_0000_b562(p);
  WB(0x5a15, 4);
  if (RB(0x5fc4)) {                      /* direction held: pass/shoot that way */
    WB(p + 0x1b, (RB(0x5fc5) >> 1) | 0x80);
    f_0000_b61a(p);
  }
}

/* 0000:977f CPU faceoff man: random "button" unless already pressed long enough. */
static void f_0000_977f(unsigned team) {
  uint8_t al = 0;
  if (RSB(0x53ca + team) < 4 && !(RB(0x53cd) && RSB(0x53ca + team) >= 1))
    al = (uint8_t)(msc_rand() & 3);
  WB(0x5fc2, al);
  WB(0x5fc4, 0);
}

/* 0000:93be faceoff (phases 2-3): fake drops, the drop, the button duel. */
static void f_0000_93be(void) {
  if (RB(0x53c4) != 0) {                 /* dropped: the duel gets faster */
    WB(0x53d4, RB(0x53d4) + 1);
    if (RB(0x53d4) >= 4) {
      WB(0x53d4, 0);
      if (RB(0x53d3) < 3) WB(0x53d3, RB(0x53d3) + 1);
    }
  }
  bool anim = false;
  if (RB(0x53c4) == 0) {
    if (RB(0x53c6) != 0) {
      anim = true;
    } else if (RB(0x53d2) == 0) {
      if (RB(0x53c7) != 0) {
        WB(0x53c7, RB(0x53c7) - 1);
      } else {
        WB(0x53c7, (msc_rand() & 7) + 3);
        WB(0x53c8, 1);
        anim = true;
      }
    }
  }
  if (anim) {                            /* 9413: puck goes down (53c8 = 1) or back up */
    WB(0x53c6, RB(0x53c6) + RB(0x53c8));
    if (RSB(0x53c6) >= 1) {
      if (RB(0x53c9) != 0) {             /* a fake: back up */
        WB(0x53c8, -RSB(0x53c8));
        WB(0x53c9, RB(0x53c9) - 1);
      } else {
        WB(DS_PHASE, 3);
        if (RB(0x53c5) == 0) {
          music_cc22("FACEOFF.MUS", false);  /* cc22(DS:ad12, 0) */
          WB(0x53c5, 1);
        }
        if (RSB(0x53c6) >= 4) {
          WB(0x53c4, 1);
          if (RB(0x5999) == 0) WB(0x5999, 1);
        }
      }
    }
  }
  WW(0x53de, RW(0x08c6 + (uint8_t)(RB(0x53c6) << 1))); /* puck height while dropping */

  unsigned bp = 0;
  for (unsigned bl = 0; bl < 2; bl++) {
    WB(0x5fc2, 0);
    WB(0x5fc4, 0);
    WB(0x53d5, 0);
    if (RB(0x53d2) == 0) {
      bp = RW(0x5908 + 2 * bl);
      if (bp != 0 && RB(bp) != 0) {
        unsigned c = RB(bp + 0x17);
        if (c >= 4) {
          f_0000_977f(bl);
        } else {
          f_0dfe_afce(c);
          WB(0x53d5, 1);
        }
      }
    }
    int ah = RSB(0x53ca + bl);
    if (RB(0x5fc2) != 0) {               /* A down */
      ah = (int8_t)(ah + 1);
      if (ah >= 4) {
        bool exact = ah == 4;
        ah = 4;
        if (exact && RB(0x53c4) != 0) {  /* pressed after the drop */
          f_0000_c427();
          int8_t al = (int8_t)((RB(bp + 0x26) >> 2) + 5 - RB(0x53ca + (bl ^ 1)));
          if (bl == 0) al = (int8_t)-al;
          al = (int8_t)(al << RB(0x53d3));
          int exact_sum = RSB(0x53cc) + al;
          WB(0x53cc, RB(0x53cc) + (uint8_t)al);
          if (exact_sum < 0 || RSB(0x53cc) > 0x20) {
            f_0000_95bb(bp);
            goto out;
          }
        }
      }
    } else {
      ah--;
      if (ah < 0) ah = 0;
    }
    WB(0x53ca + bl, ah);
    if (RB(0x53d2) == 0) {
      WB(0x53cd, 0);
      if (RB(0x08f0) != 2 && RB(0x08f2) == 6 && RB(0x53c5) == 0) {
        WB(0x53cd, 1);                   /* pressing before the drop: violation */
        int8_t a2 = (int8_t)(ah - 2);
        if (a2 <= 0) {
          WB(0x53ce + bl, RB(0x53ce + bl) - 1);
          if (RSB(0x53ce + bl) < 0) WB(0x53ce + bl, 0);
        } else {
          WB(0x53ce + bl, RB(0x53ce + bl) + (uint8_t)a2);
          if (RSB(0x53ce + bl) >= 6) {
            WB(0x53d0 + bl, RB(0x53d0 + bl) + 1);
            if (RSB(0x53d0 + bl) >= 3) {             /* 3 STICK FOULS */
              WB(0x598c + bl, RB(0x598c + bl) ^ 1);
              f_0000_b8e3(0x0a, 0, 0);
              goto out;
            }
            WB(0x53d2, 0x0f);
            WB(0x53c8, 0xff);
            WW(0x53ce, 0);
            f_0000_97ec();
            f_0000_c40c();
            WB(0x5a17, 0);
            goto out;
          }
        }
      }
    }
    if (RB(0x53d5)) f_0dfe_b217();
  }
out:
  if (RB(0x53d2) != 0) WB(0x53d2, RB(0x53d2) - 1);
}

/* --- whistle, messages, penalties ------------------------------------------- */
/* 0000:82ba message n: DS:a64a = n, strcat(DS:a980, DS:04b0[n]). */
static void f_0000_82ba(unsigned msg) {
  WB(0xa64a, msg);
  ds_strcat_ds(0xa980, RW(0x04b0 + 2 * (unsigned)(int)(int8_t)msg));
}

/* 0000:82fa append "<team glyph>#<number>: <name>\n" of player p to DS:a980. */
static void f_0000_82fa(unsigned p) {
  if (!p) return;
  unsigned s = f_0000_837e(p);
  char buf[0x66];
  snprintf(buf, sizeof buf, "%c#%d: %s\n", RB(p + 0x1d) + 1, RB(s + 8), (const char *)&g_ds[s + 0x0b]);
  ds_strcat(0xa980, buf);
}

/* 0000:83aa stoppage: everybody back to position (AI order 2). */
static void f_0000_83aa(void) {
  WW(0x58f0, 0);
  WB(0x5a14, 1);
  WB(0xbab0, 0xff);
  unsigned si = DS_PLAYERS;
  for (unsigned n = 13; n; n--, si += PLAYER_SIZE) {
    if (RB(si + 0x15) & 0x60 || RB(si + 0x27) & 0x0c) continue;
    if (RB(si + 0x24) > 3) WB(si + 0x24, 3);
    WB(si + 0x15, RB(si + 0x15) | 1);
    WB(si + 0x1f, 2);
    WB(si + 0x20, 2);
    f_0000_3830(si);
  }
}

/* 0000:86e0 spot of the next faceoff -> DS:5944/5946. */
static void f_0000_86e0(void) {
  int16_t ox = PX(), oy = PY();
  if (RB(0x598b) == 7) ox = RB(0x598a) ? -0x834 : 0x834;          /* icing */
  WW(0x5944, abs16(PX()));
  WW(0x5946, abs16(PY()));
  if (RB(0x598b) == 8) { WW(0x5944, 0x2f0); WW(0x5946, 0x290); }  /* offside */
  if (RB(0x598b) == 9) {                                           /* offside pass */
    ox = RSW(0x58f6);
    oy = RSW(0x58f8);
    WW(0x5944, abs16(RSW(0x58f6)));
    WW(0x5946, abs16(RSW(0x58f8)));
  }
  f_0000_3328(0xa90 - RSW(0x5944), 0x14 - RSW(0x5946));
  if (RSW(0x5944) > 0x834 || RB(0x598b) == 7 || RW(0xa640) < 0x76c) {
    WW(0x5944, 0x834);
    WW(0x5946, 0x2a1);
  }
  if (oy > 0) {
    if (RSW(0x5946) > 0x2a1) WW(0x5946, 0x2a1);
    if (RSW(0x5944) > 0x81c) WW(0x5944, 0x81c);
  } else {
    WW(0x5946, -RSW(0x5946));
    if (RSW(0x5944) > 0x834) WW(0x5944, 0x834);
    if (RSW(0x5946) < -0x28f) WW(0x5946, -0x28f);
  }
  if (ox < 0) WW(0x5944, -RSW(0x5944));
}

/* 0000:80fc stop play: phase 5 for 90 (180 after a goal) BIOS ticks. */
static void f_0000_80fc(void) {
  f_0000_bc5d();
  if (RB(0x5a17) == 0) f_0000_c40c();
  WB(0x5996, 0xff);
  f_0000_86e0();
  if (PHASE() == 9) f_0000_7276();
  uint32_t t = bios_now() + 0x5a;
  if (RB(0xa64a) == 0) t += 0x5a;
  ds_w32(0x934a, t);
  WB(DS_PHASE, 5);
  WB(DS_PUCK_OWNER, 0xff);
  WW(0x58e6, 0);
  if (RB(0x598b) != 0x0a) f_0000_83aa();
  WB(0x53f8, 2);
  WB(0x53fa, 1);
  WB(0x5a17, 0);
}

/* 0000:b962 / b97a referee_whistle(msg): message text to DS:a980, stop play. */
static void f_0000_b962(unsigned msg) {
  WB(0xa980, 0);
  f_0000_82ba(msg);
  f_0000_80fc();
}
static void f_0000_b97a(unsigned msg) { f_0000_b962(msg); }

/* 0000:a8d6(from, to) (far) hand the controller of player index `from` (DS:0904[4]) to
 * player index `to`; `from` becomes CPU (4). Player records by index: DS:0a0c[]. */
static void f_0000_a8d6(unsigned from, unsigned to) {
  unsigned k = 0;
  while (k < 4 && RB(0x0904 + k) != (from & 0xff)) k++;
  if (k == 4) return;
  WB(0x0904 + k, to);
  unsigned pf = RW(0x0a0c + 2 * (from & 0xff)), pt = RW(0x0a0c + 2 * (to & 0xff));
  uint8_t al = RB(pf + 0x17);
  WB(pt + 0x17, al);
  WB(0x0900 + k, al);
  WB(pf + 0x17, 4);
}

/* 0000:8500 penalty_box(p, t): p (or, for a goalie, a CPU skater of his team) sits t clock
 * seconds. With two of the team already in the box, the shortest penalty ends and its time
 * is added. t is capped by the period length (> 12 min: 300, > 5: 150, else 75). A human
 * player hands his controller to a CPU skater first (a8d6); with nobody to take it the
 * penalty isn't served. Adds the penalty minutes to the player's stats and DS:59ec. */
static void f_0000_8500(unsigned p, unsigned t) {
  unsigned start = RB(p + 0x1d) ? 6 : 0, cnt = 0, bi = start;
  int16_t best = 0x7d00;
  for (unsigned i = start; i < start + 6; i++) {
    int16_t a = RSW(0x592c + 2 * i);
    if (a == 0) continue;
    cnt++;
    if (a < best) { bi = i; best = a; }
  }
  if (cnt >= 2) {
    WB(0x9a52, 1);
    f_0000_8438(bi);
    t = (t + (unsigned)best) & 0xffff;
  }
  int16_t max = RB(0x08f1) > 12 ? 0x12c : RB(0x08f1) > 5 ? 0x96 : 0x4b;
  if ((int16_t)t > max) t = (unsigned)max;
  unsigned team_slot1 = RB(p + 0x1d) ? 0x553f : 0x542b;  /* the team's records after the goalie */
  bool ok = true;
  if (RB(p + 0x22) == 0) {                       /* a goalie: a CPU skater serves it */
    ok = false;
    unsigned si = team_slot1;
    for (unsigned cx = 1; cx < 6; cx++, si += PLAYER_SIZE)
      if (RB(si) && !(RB(si + 0x27) & 0x0c) && RB(si + 0x17) == 4) { p = si; ok = true; break; }
  }
  if (RB(p + 0x17) < 4) {                        /* human: give the controller to a CPU skater */
    ok = false;
    unsigned si = team_slot1;
    for (unsigned di = 1; di < 6; di++, si += PLAYER_SIZE)
      if (RB(si) && !(RB(si + 0x27) & 0x0c) && RB(si + 0x17) == 4) {
        f_0000_a8d6(RB(p + 0x1e), RB(si + 0x1e));
        ok = true;
        break;
      }
  }
  if (!ok) return;
  WB(p + 0x15, RB(p + 0x15) | 1);
  WB(p + 0x27, RB(p + 0x27) | 4);
  WB(p + 0x1f, 6);
  WW(p + 0x0e, 0x500);
  WW(p + 0x0c, RB(p + 0x1d) ? 0x00e0 : 0xff20);
  WB(p + 0x21, 0x40);
  WW(0x592c + 2 * RB(p + 0x1e), t);
  unsigned s = f_0000_837e(p);
  if (s) WW(s, RW(s) + (unsigned)(((int16_t)t + 0x3b) / 0x3c));
  unsigned c = 0x59ec + RB(p + 0x23) + 0x14u * RB(p + 0x1d);
  WB(c, RB(c) + 1);
}

/* 0000:b90c penalty for a player (bp): his number on the scoreboard (82fa), then the
 * time: after a fight DS:594a, else by the infraction DS:598b (0x40 = penalty, 0x80 =
 * major: DS:0ac6, minor: DS:0ac0; 3 words by period length >= 12 / >= 6 / shorter). */
static void f_0000_b90c(unsigned p) {
  if (!p) return;
  f_0000_82fa(p);
  unsigned bx;
  if (PHASE() == 9) bx = RW(0x594a);
  else {
    if (!(RB(0x598b) & 0x40)) return;
    unsigned tbl = (RB(0x598b) & 0x80) ? 0x0ac6 : 0x0ac0;
    int8_t cl = RSB(0x08f1);
    if (cl < 12) tbl += 2;
    if (cl < 6) tbl += 2;
    bx = RW(tbl);
  }
  WW(0x5ab2, bx);
  f_0000_8500(p, RW(0x5ab2));
}

/* 0000:b8e3 penalty_called(code, bp, di): message (code & 0x3f) + 2, stop play. */
void f_0000_b8e3(unsigned code, unsigned bp, unsigned di) {
  WB(0xa980, 0);
  WB(0x598b, code);
  f_0000_82ba(((code & 0x3f) + 2) & 0xff);
  f_0000_b90c(bp);
  f_0000_b90c(di);
  f_0000_80fc();
}

/* --- puck ---------------------------------------------------------------------- */
/* 0000:b562 player p takes the puck. */
void f_0000_b562(unsigned p) {
  WB(DS_PUCK_OWNER, RB(p + 0x1e));
  WW(0x58e6, p);
  WB(0x5a18, 1);
  if (!(RB(p + 0x15) & 0x20)) {
    uint8_t a = RB(p);
    if (a == 0xff || RB(0x25e2 + a) != 0) WB(p, 3);
    a = RB(p + 0x18);
    if (a == 0xff || RB(0x25e2 + a) != 0) WB(p + 0x18, 3);
  }
  WW(0x53da, 0); WW(0x53dc, 0); WW(0x53e0, 0); WW(0x592a, 0); WW(0x53de, 0);
  WB(0x5995, 0);
  WW(0x58f0, 0);
  WB(0x5a14, 1);
  WB(0x5a15, 0);
  if (RB(0x5ab8) == 0) { f_0000_bc5d(); WB(0x5994, 0xff); }
  WB(0x5ab8, 0);
  unsigned t = RB(p + 0x1d);
  if (RB(0xbab0) != t) { WB(0x595a, 1); WB(0xbab0, t); }
  unsigned bx = (t & 1) * 2;
  unsigned ax = RW(0x5900 + bx);
  if (ax == p) ax = 0;
  WW(0x5904 + bx, ax);
  ax = RW(0x58fc + bx);
  if (ax == p) ax = 0;
  WW(0x5900 + bx, ax);
  WW(0x58fc + bx, p);
  WB(0x595e, 0x0c);
  WW(0x594e, 0);
  WW(0x594c, 0);
}

/* 0000:ba67 remember the shooting team for the icing check (DS:5989/598a). */
static void f_0000_ba67(unsigned p) {
  uint8_t al = RB(p + 0x1d) ^ 1;
  WB(0x598a, al);
  bool neg = PX() < 0;
  WB(0x5989, al == 0 ? !neg : neg);
}

/* 0000:b72a angle (returned, DS:5958) and distance (DS:5956) from p to the goal it attacks. */
static uint8_t f_0000_b72a(unsigned p) {
  int16_t ax = (int16_t)((RB(p + 0x1d) ? -0xa90 : 0xa90) - RSW(p + 2));
  int16_t bx = (int16_t)-RSW(p + 4);
  WW(0x5956, f_0dfe_af92(ax, bx));
  uint8_t al = f_0dfe_af4b(ax, bx);
  WB(0x5958, al);
  return al;
}

/* 0000:9f2c pass target: the teammate of p closest in angle to `ang` (within
 * 0x28). flags (ah): 1 skip goalies, 2 only CPU players, 4 prefer the goal.
 * Returns true (CF clear) with *al = angle, *ah = player index; false (CF set)
 * with *al = the goal angle or `ang`. */
static bool f_0000_9f2c(unsigned p, uint8_t ang, uint8_t flags, uint8_t *al, uint8_t *ah) {
  WB(0x5a30, flags);
  unsigned di = DS_PLAYERS + (RB(p + 0x1d) ? 0x114 : 0);
  unsigned end = di + 0x114;
  WW(0x5a2a, end);
  uint8_t ch = 0x7f, dh = 0, dl = 0;
  for (; di != end; di += PLAYER_SIZE) {
    if (di == p || RB(di) == 0 || RB(di + 0x27) & 0x0c) continue;
    if (flags & 1 && RB(di + 0x15) & 0x20) continue;
    if (flags & 2 && RB(di + 0x17) < 4) continue;
    uint8_t a = f_0dfe_af4b(s16(RSW(di + 2) - RSW(p + 2)), s16(RSW(di + 4) - RSW(p + 4)));
    uint8_t d = (uint8_t)(a - ang);
    if ((int8_t)d < 0) d = (uint8_t)-d;
    if (d > ch || d > 0x28) continue;
    dh = a;
    dl = RB(di + 0x1e);
    ch = d;
  }
  if (flags & 4) {
    int16_t gx = RB(p + 0x1d) ? -0xa90 : 0xa90;
    uint8_t a = f_0dfe_af4b(s16(gx - RSW(p + 2)), s16(0 - RSW(p + 4)));
    uint8_t d = (uint8_t)(a - ang);
    if ((int8_t)d < 0) d = (uint8_t)-d;
    if (d <= ch && ch <= 0x28) { *al = a; *ah = a; return false; }
  }
  *al = ang;
  if (ch > 0x28) return false;
  *al = dh;
  *ah = dl;
  return true;
}

/* 0000:b61a wrist shot / pass by p (the puck carrier), aim p+1b:
 * bit 7 set: angle (aim<<1), passed to the teammate in that direction if any,
 * else shot; bit 6: shoot at the goal; else pass to player index aim&15.
 * Note: the original's power argument (al) is overwritten before use; cl (the
 * lob flag) ends up as the low byte of the puck y (a bug kept as is). */
void f_0000_b61a(unsigned p) {
  if (RB(DS_PUCK_OWNER) != RB(p + 0x1e)) return;
  f_0000_bc5d();
  WW(0x58f6, RW(0x53d6));
  WW(0x58f8, RW(0x53d8));
  WW(0x58f4, p);
  int8_t cl = (int8_t)(RW(0x53d8) & 0xff);
  uint8_t ah = RB(p + 0x1b), al = 0;
  bool target = false;
  if (ah & 0x80) {
    uint8_t a2 = 0;
    if (!f_0000_9f2c(p, (uint8_t)(ah << 1), 4, &al, &a2)) {
      f_0000_b72a(p);                    /* sets 5956/5958; al keeps 9f2c's angle */
    } else {
      ah = a2;
      target = true;
    }
  } else {
    target = true;
  }
  if (target) {
    if (ah & 0x40) {
      al = f_0000_b72a(p);
    } else {
      unsigned di = RW(0x0a0c + 2 * (ah & 0xf));
      uint16_t d = f_0dfe_af92(s16(RSW(di + 2) - PX()), s16(RSW(di + 4) - PY()));
      if (d >= 0x780) d = 0x780;
      int16_t n = (int16_t)(d / 0x87);
      WW(0x58ec, (int16_t)(RSW(di + 6) * n) + RSW(di + 2));
      WW(0x58ee, (int16_t)(RSW(di + 8) * n) + RSW(di + 4));
      int16_t by = s16(RSW(0x58ee) - PY());
      int16_t bx = s16(RSW(0x58ec) - PX());
      WB(0x5a14, 0);
      WW(0x58f0, di);
      WW(0x58f2, 0xffff);
      al = f_0dfe_af4b(bx, by);
    }
  }
  if (RB(p + 0x15) & 0x20) {             /* goalie: not backwards */
    uint8_t bl = (uint8_t)(al + 0x40);
    if (RB(p + 0x1d) == 1) bl = (uint8_t)(bl + 0x80);
    if (bl & 0x80) return;
  }
  uint8_t spd = cl < 0 ? 7 : 9;
  WB(0x5aaf, spd);
  WB(0x5aae, al);
  int16_t vx, vy;
  f_0dfe_afa9(al, spd, &vx, &vy);
  WW(0x53da, vx);
  WW(0x53dc, vy);
  WB(DS_PUCK_OWNER, 0xff);
  WB(0x5a15, 0);
  WW(0x53e0, 0);
  WW(0x592a, 0);
  if (cl < 0) { WW(0x53e0, 0x30); WW(0x592a, -10); }
  WB(0x5959, 6);
  f_0000_ba67(p);
  f_0000_c427();
}

/* 0000:bb00 slap shot by p, power DS:5991, at the goal DS:5abc (set by bc8f,
 * with DS:5ab7 = the defending team). With the shot cam on (DS:53f9 == 1) it
 * sets up the shot cam flight (DS:53ee..53f2) instead of the puck velocity. */
void f_0000_bb00(unsigned p) {
  f_0000_c41c();
  WB(0x5994, RB(0x5ab7));
  WW(0x58f6, RW(0x53d6));
  WW(0x58f8, RW(0x53d8));
  WW(0x58f4, p);
  int16_t ax = s16(RSW(0x5abc) - PX()), by = (int16_t)-PY();
  WW(0x5956, f_0dfe_af92(ax, by));
  uint8_t ang = f_0dfe_af4b(ax, by);
  WB(0x5958, ang);
  WB(p + 0x19, ang);
  WB(p + 0x01, ang);
  unsigned bx = 0x0af6;
  uint8_t pw = RB(0x5991);
  for (unsigned cx = 7; cx; cx--, bx--)
    if (pw >= RB(bx)) break;
  uint8_t spd = RB(bx + 7);
  if (RB(0x53f9) != 1) {
    uint8_t code = RB(p + 0x1c);
    uint8_t cl = RB((RB(0x5ab7) ? 0x0ad5 : 0x0acc) + code);
    int8_t ch = (int8_t)RB(0x0ade + cl);
    int r = msc_rand();
    int8_t m = (int8_t)(uint8_t)((uint8_t)(-(int8_t)RB(p + 0x25) + 0xf) << 1);
    int16_t prod = (int16_t)((int8_t)(r & 0xff) * m);
    ch = (int8_t)(ch + (int8_t)(prod >> 8));
    int16_t vx, vy;
    f_0dfe_afa9((uint8_t)(ang + ch), spd, &vx, &vy);
    WW(0x53da, vx);
    WW(0x53dc, vy);
    WW(0x53e0, RB(0x0ae7 + cl));
    WW(0x592a, -3);
    WW(0x53de, 0x10);
  } else {
    WW(0x53f0, (int16_t)((int8_t)0xe8 * (int8_t)spd));
    if (RB(p + 0x17) >= 4 && RB(0x08ef) != 0xff && (msc_rand() & 1)) {
      unsigned r;
      do r = (unsigned)msc_rand() & 3; while (r == 3);
      if (RSW(0x53e2) < 0x938) WB(p + 0x1c, r + 2);
      else if (RSW(0x53e2) >= 0xac8) WB(p + 0x1c, r + 6);
    }
    unsigned k = 2u * RB(p + 0x1c);
    int16_t div = s16(0x458 - RSW(0x53ea));
    if (div == 0) div = 1;
    int32_t a = (int32_t)s16(RSW(0x0afe + k) + 0xa00 - RSW(0x53e8)) * RSW(0x53f0);
    WW(0x53ee, (int16_t)(a / div));
    a = (int32_t)s16(RSW(0x0b10 + k) + 0x130 - RSW(0x53ec)) * RSW(0x53f0);
    int16_t q = (int16_t)(a / div);
    WW(0x53f2, q < 0 ? 0 : q);
  }
  WB(DS_PUCK_OWNER, 0xff);
  WB(0x5a15, 0);
  WB(0x5959, 6);
  f_0000_ba67(p);
  WB(0x53f5, 1);
}

/* 0000:b7bf rotate velocity (ax, bx) by angle cl, keeping the speed (dist/16). */
static void f_0000_b7bf(int16_t *ax, int16_t *bx, uint8_t cl) {
  uint8_t ch = (uint8_t)(f_0dfe_af92(*ax, *bx) >> 4);
  uint8_t a = (uint8_t)(f_0dfe_af4b(*ax, *bx) + cl);
  f_0dfe_afa9(a, ch, ax, bx);
}

/* 0000:a549 crossing of the net side line y = dy: hit if |x| in [0xa90, 0xb10]. */
static bool f_0000_a549(int16_t dy, int16_t *ax, int16_t *bx, uint8_t *cl) {
  int16_t x = s16(f_0000_c04b(s16(RSW(0x5a1e) - RSW(0x5a22)), s16(RSW(0x5a24) - dy),
                              s16(RSW(0x5a20) - RSW(0x5a24))) + RSW(0x5a22));
  int16_t a = abs16(x);
  if (a < 0xa90 || a > 0xb10) return false;
  *ax = x;
  *bx = dy;
  *cl = 0x82;
  return true;
}

/* 0000:a3e7 boards and net collision of the point (x, y) moving from DS:5a22/5a24.
 * Returns true (CF) with the corrected position and cl: 1 end boards, 2 side
 * boards, (quadrant<<2)|3 corner, 0x81 net back/front, 0x82 net side. */
static bool f_0000_a3e7(int16_t x, int16_t y, int16_t *ox, int16_t *oy, uint8_t *ocl) {
  WW(0x5a1e, x);
  WW(0x5a20, y);
  unsigned cl = 0;
  int16_t ax = x, bx = y;
  if (ax < 0) { ax = (int16_t)-ax; cl++; }
  if (bx < 0) { bx = (int16_t)-bx; cl ^= 3; }
  if ((ax > 0xaa0 || bx > 0x3e0) && ax > 0x980 && bx > 0x2c0) {
    int16_t dx = s16(ax + bx - 0xc40);
    if (dx > 0x240) {                    /* corner */
      dx = s16(dx - 0x240);
      dx = (int16_t)((dx >> 1) + (dx & 1));
      int16_t nx = RSW(0x5a1e), ny = RSW(0x5a20);
      if (cl == 0 || cl == 3) nx = s16(nx - dx); else nx = s16(nx + dx);
      if (cl < 2) ny = s16(ny - dx); else ny = s16(ny + dx);
      *ox = nx; *oy = ny; *ocl = (uint8_t)((cl << 2) | 3);
      return true;
    }
  }
  if (ax > 0xbc0) {                      /* end boards */
    *oy = RSW(0x5a20);
    *ox = (cl != 0 && cl != 3) ? -0xbc0 : 0xbc0;
    *ocl = 1;
    return true;
  }
  if (bx > 0x500) {                      /* side boards */
    *ox = RSW(0x5a1e);
    *oy = cl >= 2 ? -0x500 : 0x500;
    *ocl = 2;
    return true;
  }
  if (ax < 0xb10) {                      /* came from behind the net */
    int16_t b = s16(abs16(RSW(0x5a22)) - 0xb10);
    if (b >= 0) {
      if (RSW(0x5a1e) >= 0) b = (int16_t)-b;
      int16_t yy = s16(f_0000_c04b(s16(RSW(0x5a20) - RSW(0x5a24)), b, s16(RSW(0x5a1e) - RSW(0x5a22))) + RSW(0x5a24));
      if (yy < 0x92 && yy > -0x7e) {
        *ox = s16(b + RSW(0x5a22)); *oy = yy; *ocl = 0x81;
        return true;
      }
    }
  }
  if (abs16(RSW(0x5a1e)) > 0xa90) {      /* crossed the goal line from the front */
    int16_t b = s16(abs16(RSW(0x5a22)) - 0xa90);
    if (b <= 0) {
      if (RSW(0x5a1e) < 0) b = (int16_t)-b;
      int16_t yy = s16(f_0000_c04b(s16(RSW(0x5a20) - RSW(0x5a24)), b, s16(RSW(0x5a1e) - RSW(0x5a22))) + RSW(0x5a24));
      if (yy < 0x92 && yy > -0x7e) {
        *ox = s16(b + RSW(0x5a22)); *oy = yy; *ocl = 0x81;
        return true;
      }
    }
  }
  if (RSW(0x5a24) <= -0x7e && RSW(0x5a20) > -0x7e && f_0000_a549(-0x7e, ox, oy, ocl)) return true;
  if (RSW(0x5a24) >= 0x92 && RSW(0x5a20) < 0x92 && f_0000_a549(0x92, ox, oy, ocl)) return true;
  return false;
}

/* 0000:b7e1 disallowed goal (player in the crease): the shooter DS:58f4 is not
 * from team `side` and shot from inside the crease. Returns true (CF) if called. */
static bool f_0000_b7e1(unsigned side) {
  unsigned bp = RW(0x58f4);
  if (RB(bp + 0x1d) == side) return false;
  if (((RW(0x58f6) >> 15) & 1) == side) return false;
  if ((uint16_t)abs16(RSW(0x58f6)) < 0x9f0) return false;
  int16_t y = RSW(0x58f8);
  if (y < -0x9e || y > 0xb2) return false;
  f_0000_b8e3(0x11, 0, 0);
  return true;
}

/* 0000:87f2 goal stats: scorer/assists of team `t` (DS:58fc/5900/5904), the
 * conceding goalie's goals against; plus an organ tune. */
static void f_0000_87f2(unsigned t) {
  music_cc22(k_organ[msc_rand() & 3], false);  /* cc22(DS:adda[rand&3], 0): organ tune */
  unsigned sc = RW(0x58fc + 2 * t);
  if (sc) {
    unsigned s = f_0000_837e(sc);
    if (RB(s + 5) & 0xf) WB(s + 2, RB(s + 2) + 1);
    WB(0x599c + 0x14 * t + RB(sc + 0x23), RB(0x599c + 0x14 * t + RB(sc + 0x23)) + 1);
  }
  unsigned a = 0x5900 + 2 * t;
  for (int n = 0; n < 2 && RW(a); n++, a += 4) {
    unsigned di = RW(a);
    unsigned s = f_0000_837e(di);
    if (RB(s + 5) & 0xf) WB(s + 3, RB(s + 3) + 1);
    WB(0x59c4 + 0x14 * t + RB(di + 0x23), RB(0x59c4 + 0x14 * t + RB(di + 0x23)) + 1);
  }
  unsigned g = player_rec(t ? 0 : 6);
  unsigned s = f_0000_837e(g);
  if ((RB(s + 5) & 0xf) == 0) WW(s, RW(s) + 1);
}

/* 0000:b985 goal_scored(side): al = 1 for the net at +x (team 0 scored). */
static void f_0000_b985(unsigned side) {
  WB(0x5ab4, side);
  unsigned al = 0, ah = 0;
  for (unsigned i = 0; i < 12; i++)
    if (RW(0x592c + 2 * i)) { if (i < 6) al++; else ah++; }
  if (al != ah) {
    unsigned bx = 0x592c;
    bool rel = true;
    if (al > ah) { if (RB(0x5ab4) == 1) rel = false; }   /* team 0 short: team 0 scored */
    else { bx += 0x0c; if (RB(0x5ab4) == 0) rel = false; }
    if (rel) {                           /* power-play goal: shortest penalty ends */
      unsigned best = 0xffff, dx = 0;
      for (unsigned k = 0; k < 6; k++, bx += 2)
        if (RW(bx) != 0 && RW(bx) < best) { best = RW(bx); dx = bx; }
      if (best != 0xffff) f_0000_8438((dx - 0x592c) / 2);
    }
  }
  /* copy-protection check (DS:a964, set by the manual quiz; 0x3cde = passed): */
  unsigned ax = RW(0xa964);
  ax = (ax & 0xff) | (((ax >> 8) + RB(0x5ab4)) & 0xff) << 8;
  ax = (ax + 0xc322) & 0xffff;
  ax = ((ax & 0xff) << 8) | (ax >> 8);
  if (ax > 1) ax = 0;
  WB(0x5ab4, ax);
  WB(0xa980, 0);
  f_0000_82ba(0);                        /* GOAL: */
  unsigned t = RB(0x5ab4) ^ 1;
  WB(0x5912 + t, RB(0x5912 + t) + 1);
  if (RSB(0x9355) <= 3) WB(0x5916 + t + 2 * RB(0x9355), RB(0x5916 + t + 2 * RB(0x9355)) + 1);
  f_0000_82fa(RW(0x58fc + 2 * t));
  f_0000_87f2(t);
  WB(0x5a17, 1);
  f_0000_80fc();
  WW(0x5944, 0);
  WW(0x5946, 0);
  WB(0x5996, RB(0x5ab4) ^ 1);
}

/* 0000:ba86 offside: the puck crossed a blue line (|x| = 0x386) into the zone
 * ahead of an attacker of the puck's team. */
static void f_0000_ba86(void) {
  if (RB(0x08f0) != 0 || PHASE() != 4) return;
  uint8_t al = PX() < 0 ? 1 : 0;
  if (RB(DS_PUCK_OWNER) != 0xff) {
    unsigned di = RW(0x58e6);
    if (di && al != RB(di + 0x1d)) return;
  }
  unsigned r = RW(0x58f0);
  if (r && al != RB(r + 0x1d)) return;
  unsigned di = DS_PLAYERS + (al ? 0x114 : 0);
  for (unsigned cx = 6; cx; cx--, di += PLAYER_SIZE) {
    if (di == RW(0x58e6)) continue;
    if (al == 0 ? RSW(di + 2) > 0x3b8 : RSW(di + 2) < -0x3b8) {
      f_0000_b8e3(8, 0, 0);
      return;
    }
  }
}

/* 0000:b112 puck_update */
void f_0000_b112(void) {
  if (RB(0x5a15)) WB(0x5a15, RB(0x5a15) - 1);
  WW(0x5aa6, RW(0x53d6)); WW(0x5a22, RW(0x53d6));
  WW(0x5aa8, RW(0x53d8)); WW(0x5a24, RW(0x53d8));
  WW(0x5aaa, RW(0x53de));
  if (RB(DS_PUCK_OWNER) != 0xff) {       /* carried: x, y, vx, vy of the carrier */
    memmove(&g_ds[0x53d6], &g_ds[RW(0x58e6) + 2], 8);
    goto blue_lines;
  }
  if (RB(0x5959)) WB(0x5959, RB(0x5959) - 1);
  if (RB(0x53f9) == 1) { f_0000_be85(); goto blue_lines; }
  unsigned si = RW(0x58f0);
  if (si) {                              /* pass: home on the receiver's lead point */
    uint16_t d = (uint16_t)(f_0dfe_af92(s16(RSW(si + 2) - PX()), s16(RSW(si + 4) - PY())) >> 4);
    uint8_t bl = RB(0x5aaf);
    if (!bl) bl = 1;
    int16_t n = (int16_t)((d / bl) & 0xff);
    int16_t ty = (int16_t)(RSW(si + 4) + (int16_t)(RSW(si + 8) * n));
    int16_t tx = (int16_t)((int16_t)(RSW(si + 6) * n) + RSW(si + 2));
    WW(0x58ec, tx);
    WW(0x58ee, ty);
    uint8_t ang = f_0dfe_af4b(s16(tx - PX()), s16(ty - PY()));
    uint8_t cur = RB(0x5aae);
    uint8_t diff = (uint8_t)(ang - cur);
    bool add = false;
    if ((int8_t)ang > (int8_t)cur) {
      if (diff <= 0x12) { if ((int8_t)diff > 8) diff = 8; add = true; }
    } else {
      if (diff >= 0xee) { if ((int8_t)diff < -8) diff = 0xf8; add = true; }
    }
    if (add) WB(0x5aae, cur + diff);
    int16_t vx, vy;
    f_0dfe_afa9(RB(0x5aae), RB(0x5aaf), &vx, &vy);
    WW(0x53da, vx);
    WW(0x53dc, vy);
  } else if (RW(0x53de) == 0) {          /* on the ice: friction DS:0abe/256 */
    int32_t f = RB(0x0abe);
    int16_t v = (int16_t)(((int32_t)RSW(0x53da) * f) >> 8);
    if (v == RSW(0x53da)) v = 0;
    WW(0x53da, v);
    v = (int16_t)(((int32_t)RSW(0x53dc) * f) >> 8);
    if (v == RSW(0x53dc)) v = 0;
    WW(0x53dc, v);
  }
  WB(0x0abe, 0xf8);
  if (PY() < -0x450 && RSW(0x53dc) >= 0 && RSW(0x53dc) <= 6) WW(0x53dc, 6);
  WW(0x53d6, PX() + RSW(0x53da));
  WW(0x53d8, PY() + RSW(0x53dc));
  if ((int32_t)RSW(0x53de) + RSW(0x53e0) < 0) {   /* landed */
    WW(0x53de, 0);
    WW(0x53e0, 0);
    WW(0x592a, 0);
  } else {
    WW(0x53de, RSW(0x53de) + RSW(0x53e0));
    WW(0x53e0, RSW(0x53e0) + RSW(0x592a)); /* gravity */
  }

  {
    int16_t ax = PX(), bx = RSW(0x5aa6);
    if (ax < 0) { ax = (int16_t)-ax; bx = (int16_t)-bx; }
    if (ax >= 0xa90 && bx < 0xa90) {     /* crossed a goal line: in the goal mouth? */
      int16_t gx = PX() >= 0 ? 0xa90 : -0xa90;
      int16_t dxl = s16(gx - RSW(0x5aa6));
      int16_t yy = s16(f_0000_c04b(RSW(0x53dc), dxl, RSW(0x53da)) + RSW(0x5aa8));
      WW(0x5aac, yy);
      if (yy <= 0x92 && yy >= -0x7e &&
          s16(f_0000_c04b(RSW(0x53e0), dxl, RSW(0x53da)) + RSW(0x5aaa)) <= 0xc6) {
        int16_t px2 = PX() >= 0 ? 0xae8 : -0xae8;   /* GOAL: puck into the net */
        WW(0x53d6, px2);
        int16_t d2 = s16(px2 - RSW(0x5aa6));
        int16_t ny = s16(f_0000_c04b(RSW(0x53dc), d2, RSW(0x53da)) + RSW(0x5aa8));
        if (ny > 0x92) ny = 0x92;
        if (ny <= -0x7e) ny = -0x7e;
        WW(0x53d8, ny);
        int16_t nz = s16(f_0000_c04b(RSW(0x53e0), d2, RSW(0x53da)) + RSW(0x5aaa));
        if (nz > 0xc6) nz = 0xc6;
        WW(0x53de, nz);
        WW(0x53da, 0); WW(0x53dc, 0); WW(0x53e0, 0); WW(0x58f0, 0);
        WB(0x5994, 0xff);
        WB(0xbab0, 0xff);
        WB(0x5a14, 1);
        WB(0x0abe, 0xa0);
        if (PHASE() == 4) {
          unsigned side = PX() < 0 ? 0 : 1;
          WB(0x5995, 1);
          if (!f_0000_b7e1(side)) {
            f_0000_c453();
            f_0000_b985(side);
          }
        }
        goto airborne;
      }
    }
  }

  {
    int16_t nx, ny;
    uint8_t cl;
    if (!f_0000_a3e7(PX(), PY(), &nx, &ny, &cl)) goto icing;
    f_0000_bc5d();
    if (cl & 0x80) {                     /* net */
      if (RSW(0x53de) >= 0xc6) goto icing;          /* over it */
      if (RB(0x5995) != 0) goto icing;
      int16_t dx = RSW(0x53da);
      if (nx <= 0) dx = (int16_t)-dx;
      if (dx > 0) goto icing;
    }
    WB(0x5994, 0xff);
    WW(0x58f0, 0);
    WB(0xbab0, 0xff);
    WB(0x5a14, 1);
    WB(0x595a, 1);
    WW(0x53d6, nx);
    WW(0x53d8, ny);
    WB(0x0abe, 0xa0);
    if (cl & 0x80) {
      WW(0x53da, 0); WW(0x53dc, 0); WW(0x53e0, 0);
      goto airborne;
    }
    unsigned bxi = PX() < 0 ? 2 : 0;
    uint8_t rot;
    if (cl == 1) {
      rot = RB(0x27d8 + bxi);
    } else {
      bxi = (PY() < 0 ? 2 : 0) + 1;
      if (cl == 2) {
        rot = RB(0x27d8 + bxi);
      } else {                           /* corner: by the angle along the curve */
        unsigned q = (cl >> 2) & 3;
        int16_t yy = s16(abs16(PY()) - 0x2c0);
        int16_t xx = s16(abs16(PX()) - 0x980);
        uint8_t a = (uint8_t)(f_0dfe_af4b(xx, yy) - 0x20);
        if (q & 1) a = (uint8_t)-a;
        rot = (uint8_t)(RB(0x27d8 + 4 + q) + a);
      }
    }
    rot = (uint8_t)-rot;                 /* rotate into the board frame, mirror, rotate back */
    int16_t vx = RSW(0x53da), vy = RSW(0x53dc);
    f_0000_b7bf(&vx, &vy, rot);
    vx = abs16(vx);
    rot = (uint8_t)-rot;
    f_0000_b7bf(&vx, &vy, rot);
    WW(0x53da, vx >> 1);
    WW(0x53dc, vy >> 1);
  }
airborne:
  if (RW(0x53de) != 0) WW(0x53e0, -0x28);
icing:
  if (RB(0x5989) == 1) {
    int16_t ax = PX();
    if (RB(0x598a) == 0) ax = (int16_t)-ax;
    if (ax > 0xa90) WB(0x5989, RB(0x5989) + 1);
  }
  WW(0x5928, RW(0x53de) != 0 ? 0x1c : 0x70);
blue_lines:
  {
    int16_t ax = abs16(PX());
    if ((uint16_t)ax <= 0x306) WB(0x5ab0, 0);
    if (ax > 0x386 && abs16(RSW(0x5aa6)) <= 0x386 && RB(0x5ab0) == 0) {
      f_0000_ba86();
      WB(0x5ab0, 1);
    }
  }
}

/* --- referee ------------------------------------------------------------------- */
/* 0000:899c referee_update (player 12 = DS:5625), cases by phase (table 0000:8b96). */
static void f_0000_899c(void) {
  const unsigned R = 0x5625;
  WW(0x9382, R);
  WB(0x934e, 2);
  WB(0x9428, 0x0c);
  WB(0xbd44, 0);
  unsigned cx = (RB(R + 0x27) & 0x10) == 0;
  if (!(RB(R) & cx)) return;
  switch (PHASE()) {
  case 2: case 3:
    WB(R, 3);
    break;
  case 4: case 8: {                      /* stand at one of the spots near the puck */
    WB(R + 0x1f, 6);
    WB(R + 0x15, RB(R + 0x15) | 1);
    unsigned k = 0;
    while (RSW(0x04da + 2 * k) < PX()) k++;
    bool first = true;
    uint16_t d1 = f_0000_3328(PX() - RSW(0x04e6 + 2 * k), PY() - RSW(0x04fe + 2 * k));
    if (d1 < 0x1e0) {
      uint16_t d2 = f_0000_3328(PX() - RSW(0x04f2 + 2 * k), PY() - RSW(0x04fe + 2 * k));
      if (d2 > d1) first = false;
    }
    WW(R + 0x0c, first ? RW(0x04e6 + 2 * k) : RW(0x04f2 + 2 * k));
    WW(R + 0x0e, RW(0x04fe + 2 * k));
    WB(R + 0x21, RB(0x050a + k));
    break;
  }
  case 5:
    if (RB(DS_PUCK_OWNER) == 0x0c) {     /* carry the puck to the next spot */
      WB(R + 0x1f, 6);
      WB(R + 0x15, RB(R + 0x15) | 1);
      WB(R + 0x21, 0xc0);
      WW(R + 0x0c, RW(0x5944));
      WW(R + 0x0e, RSW(0x5946) - 0x80);
    } else {
      WB(R + 0x1f, 3);
      WB(R + 0x15, RB(R + 0x15) | 1);
    }
    break;
  case 9: {                              /* after a fight: escort the loser DS:5924 off */
    unsigned L = RW(0x5924);
    int16_t gx = RB(L + 0x1d) ? 0xe0 : -0xe0;
    WB(R + 0x1f, 6);
    WB(R + 0x15, RB(R + 0x15) | 1);
    if (RB(0x5a1b)) {
      WB(R + 0x2d, 4);
      WB(R + 0x24, 4);
      WW(R + 0x0c, gx);
      WW(R + 0x0e, 0x500);
      if (f_0000_3328(RSW(R + 0x0c) - RSW(R + 2), 0x500 - RSW(R + 4)) < 0x140)
        WB(L + 0x15, RB(L + 0x15) & 0xbf);
      WW(L + 2, (int16_t)(RSW(R + 6) * 4 + RSW(R + 2)));
      WW(L + 4, (int16_t)(RSW(R + 8) * 4 + RSW(R + 4)));
    } else {
      WB(R + 0x21, f_0dfe_af02(gx - RSW(L + 2), 0x500 - RSW(L + 4)));
      WW(R + 0x0c, RW(L + 2));
      WW(R + 0x0e, RW(L + 4));
      if (f_0000_3328(RSW(R + 0x0c) - RSW(R + 2), RSW(R + 0x0e) - RSW(R + 4)) < 0x140)
        WB(0x5a1b, 1);
    }
    f_0000_31be(R);
    break;
  }
  default:
    break;
  }
  f_0000_3364();
}

/* --- phase machine and tick ----------------------------------------------------- */
/* 0000:0418 sim_phase_dispatch (jump table 0000:0660). */
static void f_0000_0418(void) {
  f_0000_0418_human();                   /* a6c2(DS:0904[side]) for sides with DS:0900[side] < 4 */
  if (RB(0x9a51) != 0) return;
  switch (PHASE()) {
  case 1:                                /* skate to the faceoff spots */
    WW(0xbaca, 0);
    WW(0x5926, 0);
    f_0000_bc5d();
    for (int i = 0; i < NUM_PLAYERS; i++)
      if (RB(player_rec(i) + 0x15) & 1) return;
    if (RB(0x598e) != 0 || RB(0x598f) != 0) return;
    f_0000_937c();
    break;
  case 2: case 3:                        /* faceoff */
    WB(0x939f, 0);
    f_0000_93be();
    WB(0x5a17, 0);
    break;
  case 4:                                /* live play */
    if (RB(0x53f9) == 1) f_0000_c0de();
    break;
  case 5: {                              /* whistle: wait DS:934a (BIOS ticks) */
    if (ds_u32(0x934a) == 0) ds_w32(0x934a, bios_now() + 0xb4);
    if (!(bios_now() > ds_u32(0x934a))) return;
    if (RB(0x9a78) == 0) {
      f_0000_8916();                     /* overtime goal ends the game */
      if (RB(0x9a78) != 0) return;
    }
    if (RB(0x9a78) != 0) {
      if (RB(0x9a78) & 0x40 || RB(DS_DEMO)) {
        WB(0x599b, 1);                   /* game over */
        WB(DS_MATCH_EXIT, 1);
      } else {                           /* next period: the frame loop runs match_sim_period_break() */
        WB(0x9355, RB(0x9355) + 1);
        WB(0x9a58, 1);
        f_0000_0a5c();
        WW(0x5946, 0);
        WW(0x5944, 0);
        WB(0x9354, 1);
      }
      WB(DS_SIM_ENABLED, 0);
      return;
    }
    f_0000_7276();
    break;
  }
  case 6: case 7:
    break;
  case 8: {                              /* fighters skate together */
    unsigned si = 0x5922;
    for (int c = 0; c < 2; c++, si += 2)
      if (RB(RW(si) + 0x15) & 1) { WW(0x994a, 0x0a); return; }
    if (RW(0x994a) != 0) { WW(0x994a, RW(0x994a) - 1); return; }
    f_0000_a968();
    break;
  }
  case 9:                                /* after the fight */
    if (RW(0x5948) != 0) {
      WW(0x5948, RW(0x5948) - 1);
      if (RSW(0x5948) <= 0) {
        unsigned bx = RW(0x5922);
        WB(bx + 0x24, 3);
        WB(bx + 0x15, RB(bx + 0x15) | 1);
        WB(bx + 0x1f, 2);
        WB(bx + 0x20, 2);
        f_0000_3830(bx);
      }
    }
    if (RW(0x5924) != 0 && RB(RW(0x5924) + 0x15) & 0x40) break;
    f_0000_b8e3(RB(0x08f0) == 2 ? 0x12 : (unsigned)(int)RSB(0x5a19), RW(0x5924), 0); /* b8d2 */
    break;
  default:
    WB(DS_PHASE, 4);
    WB(0x53f8, 0);
    WB(0x53fa, 1);
    WB(0x53fc, 1);
    break;
  }
}

/* 0000:02e6 match_sim_tick */
void f_0000_02e6(void) {
  if (PHASE() == 4 || PHASE() == 5 || PHASE() == 3) {
    uint8_t c = RB(0x5987);
    WB(0x5987, c - 1);
    if (c == 0) f_0000_70c6();
    if (RB(0x5987) == 0x0a) f_0000_73a4();
  }
  if (PHASE() == 7) {
    if (RB(0xad10) != 0) f_0000_a9e5();
    goto done;
  }
  if (PHASE() == 6) goto done;
  if (RB(0xaa84) != 0) {                 /* assets loaded */
    if (RB(0x595e)) WB(0x595e, RB(0x595e) - 1);
    if (RB(0x595d)) WB(0x595d, RB(0x595d) - 1);
    if (RW(0x5926)) WW(0x5926, RW(0x5926) - 1);
    for (unsigned t = 0; t < 2; t++)
      if (RB(0x598e + t)) WB(0x598e + t, RB(0x598e + t) - 1);
    WW(0x594e, RW(0x594e) + 1);
    /* delay of game: holding the puck in the own zone */
    int8_t o = RSB(DS_PUCK_OWNER);
    bool hold = false;
    if (o >= 0) hold = o < 6 ? PX() < -0x386 : PX() > 0x386;
    if (hold) WW(0x594c, RW(0x594c) + 1);
    else WW(0x594c, 0);
    if (RW(0x594c) > 0xb4) f_0000_b97a(0x12);
    f_0000_0abe();
    f_0000_0418();
    if (RB(0x9a51) == 0) {
      f_0000_25da(0);
      f_0000_25da(1);
      f_0000_899c();
      WB(0x5a18, 0);
      WB(0x595a, 0);
      f_0000_98e4();
      f_0000_b112();
      /* 0000:c3f3: shot cam countdown */
      if (RB(0x53f9) == 1 && RB(0x5ac6) != 0) {
        WB(0x5ad1, RB(0x5ad1) - 1);
        if (RB(0x5ad1) == 0) f_0000_c2f5();
      }
    }
    f_0000_0ece();
  }
  if (RB(0x9a51)) WB(0x9a51, RB(0x9a51) - 1);
done:
  WB(DS_SIM_READY, 1);
}

/* --- setup ----------------------------------------------------------------------- */
/* state_match 0000:0000..00c4 minus asset loading and the coach menu. The caller
 * fills DS:08f8/08f9 (teams), 08f4/08f5 (human sides), 0900/0901 (controllers),
 * copies GTEAMS.BIN to DS:ae0a and calls match_sim_set_data_dir() first. */
void match_sim_setup(void) {
  WB(DS_MATCH_EXIT, 0);
  WB(0xad96, 1);
  if (RB(DS_DEMO)) {
    WB(0x08f5, 0xff);
    WB(0x08f4, 0xff);
    WB(0x08f8, msc_rand() & 0xf);
    do WB(0x08f9, msc_rand() & 0xf); while (RB(0x08f9) == RB(0x08f8));
    WW(0xbaac, 1);
    WB(0x08f3, 1);
    WB(0x090f, 1);
    WB(0x08f2, 6);
    WB(0x08f0, 2);
  }
  /* The manual quiz (0dfe:0ca4 / 192e) sets DS:a964 from a checksum; the port
   * skips it, so put the value that makes b985's check a no-op. */
  WW(0xa964, 0x3cde);
  f_0000_6cbc();
  f_0000_0d3a();
  /* coach menu 0dfe:17d2 (not in the demo, nor when DS:bd36 is set): skipped */
  WB(0x5998, 1);
  f_0000_6e52();
  f_0000_0a5c();
  WB(0xaa84, 1);                         /* assets loaded (5b74 is the renderer's) */
  if (PHASE() != 7) {
    f_0000_7276();
  } else {                               /* demo fight (6e52); 627c runs from match_render() */
    WW(0x5922, 0x542b);
    WW(0x5924, 0x553f);
    f_0000_a968();
  }
  /* 0000:c77a set_sim_rate */
  WW(DS_SIM_STEP, RW(0x0e00 + 2 * RB(0x08ee)));
  WB(DS_SIM_READY, 0);
  WB(DS_SIM_ENABLED, 1);
  WB(0x9a58, 0);
}

/* The frame loop's period break (state_match 00fd..0159) minus the coach menu and
 * music: call when DS:9354 is set (the sim is then stopped, DS:0042 = 0). */
void match_sim_period_break(void) {
  WB(DS_PHASE, 6);
  /* 67c0 music off, coach menu 0dfe:17d2 (may set DS:baa0): skipped */
  if (RB(0x9a58)) { f_0000_984b(); WB(0x9a58, 0); }
  WB(0x939f, 0);
  memset(&g_ds[0x595f], 0, 0x28);
  WB(0xacec, 0);
  WB(0x5987, 0);
  f_0000_5868();
  WB(0x53fc, 1);
  f_0000_7276();
  f_0000_70c6();
  WB(0x9354, 0);
  WB(DS_SIM_ENABLED, 1);
}
