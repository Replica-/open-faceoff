/* The shot cam: the close-up view of a slap shot on goal (view mode DS:53f9 = 1).
 * See match.h for the conventions and docs/match.md sections 3-5.
 *
 *   0000:bc8f  shotcam_start    slap shot wound up (bp = shooter): goal, camera angle, goalie
 *   0000:be05  shotcam_goalie   the defending goalie DS:58ea and who controls him (DS:53f6)
 *   0000:c259  shot_blocked     CF: an opponent in the shooting lane
 *   0000:be85  shotcam_puck     puck flight (called by b112 instead of the rink physics)
 *   0000:c05b  goalie_save      CF: the puck hits the goalie's pose box (DS:0b3d)
 *   0000:c2b9  rebound          0000:c016 put the puck on a plane
 *   0000:c0de  shotcam_goalie_control (0418 phase 4): controller or CPU (DS:53f6 == 4)
 *   0000:c2f5  shotcam_end      back to the rink: puck placed by the goal, goal (b985) or rebound
 *   0000:4ffa  shotcam_draw     SHOTCAM bank: puck (50d8), goalie (520a -> 9318), shooter (503a)
 *   0000:60a6  load_shotcam     SHOTCAM0/1 pictures, SHOTCAM bank -> DS:93b2 from DS:01c2
 *
 * Shot cam coordinates (sim block, snapshot +0x288): 53e2 goalie x (0x780..0xc80), 53e4/53e6
 * shooter x / y, 53e8 puck x, 53ea puck depth (0xce0 at the shooter .. 0x458 goal line),
 * 53ec puck height, 53ee/53f0/53f2 puck velocity, 53f4 goalie pose, 53f5 goalie pose set,
 * 53f6 goalie controller (4 = CPU, 0xff = none). Screen = coordinate / 16.
 * Other: 5ab6 camera angle 0..5 (background SHOTCAM0, SHOTCAM1 or SHOTCAM1 mirrored),
 * 5ab7 defending team, 5abc goal x, 5abe shot distance, 5ac0 shot angle, 5ac2 CPU goalie
 * reaction delay, 5ac3 bounce, 5ac4 puck in the net, 5ac5 goal, 5ac6 done (5ad1 ticks left,
 * counted down by 02e6 -> c2f5), 5aba skater whose controller the goalie borrowed. */
#include "match.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "assets.h"
#include "team_colors.h"
#include "video.h"

#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

static int16_t s16(int v) { return (int16_t)v; }
static int16_t abs16(int16_t v) { return (int16_t)(v < 0 ? -v : v); }

/* --- stubs ------------------------------------------------------------------ */
#include "sfx.h"
static void f_0000_c427(void) { sfx_play(SFX_PUCK); } /* 0dfe:bb80(DS:0cec): stick on puck */
static void f_0000_c453(void) { sfx_play(SFX_HORN); } /* 0dfe:bb80(DS:0d4a): goal horn */

/* --- math helpers (copies of 0dfe:af2e / af4b / af92 / afa9) ------------------- */
static int16_t f_0dfe_af2e(uint8_t a) {
  uint8_t al = a & 0x7f;
  if (a & 0x40) al = (uint8_t)(0x80 - al);
  al = (uint8_t)(RB(0x2832 + al) >> 1);
  if (a & 0x80) al = (uint8_t)-al;
  return (int8_t)al;
}
static int16_t f_0dfe_af2c(uint8_t a) { return f_0dfe_af2e((uint8_t)(a + 0x40)); }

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

static uint16_t f_0dfe_af92(int16_t x, int16_t y) {
  int16_t a = abs16(y), b = abs16(x);
  if (a < b) { int16_t t = a; a = b; b = t; }
  return (uint16_t)((uint16_t)a + ((uint16_t)b >> 1));
}

static void f_0dfe_afa9(uint8_t ang, uint8_t spd, int16_t *ax, int16_t *bx) {
  *bx = (int16_t)((int16_t)((int8_t)f_0dfe_af2e(ang) * (int8_t)spd) >> 3);
  *ax = (int16_t)((int16_t)((int8_t)f_0dfe_af2c(ang) * (int8_t)spd) >> 3);
}

/* 0000:c04b ax*bx / cx (cx 0 -> 1) */
static int16_t f_0000_c04b(int16_t ax, int16_t bx, int16_t cx) {
  int32_t p = (int32_t)ax * bx;
  if (cx == 0) cx = 1;
  return (int16_t)(p / cx);
}

/* --- controllers (copies of 0dfe:afce / b217) -------------------------------- */
static void f_0dfe_afce(unsigned n) {
  unsigned si = RW(0x2974 + 2 * n);
  WW(0x5fd4, si);
  memmove(&g_ds[0x5fc2], &g_ds[si], 16);
}
static void f_0dfe_b217(void) {
  unsigned bx = RW(0x5fd4);
  WW(0x5fc8, 0);
  WW(0x5fca, 0);
  WW(bx + 6, 0);
  WW(bx + 8, 0);
}

/* 0000:a082 goalie bp on the arc in front of his net (copy of match_players.c) */
static void f_0000_a082(unsigned bp) {
  int16_t ax, bx;
  f_0dfe_afa9(RB(bp + 0x01), (uint8_t)(RB(bp + 0x16) + 0x40), &ax, &bx);
  ax >>= 2;
  bx >>= 2;
  ax = (int16_t)(ax - 0xb40);
  if (RB(bp + 0x1d) != 0) ax = (int16_t)(ax + 0x1680);
  WW(bp + 0x02, (uint16_t)ax);
  WW(bp + 0x04, (uint16_t)bx);
  WW(bp + 0x06, 0);
  WW(bp + 0x08, 0);
}

/* --- assets (0000:60a6; loaded when the shot cam is on, DS:08f3) -------------- */

typedef struct { const Sprite *spr; bool mirrored; } Frame;

#define NUM_SHOTCAM_FRAMES 25
static Picture    s_pic[2];       /* SHOTCAM0 (DS:ad18), SHOTCAM1 (DS:ad22) */
static bool       s_have_pic1;
static SpriteBank s_bank;         /* DS:baf6 */
static Frame      s_frames[NUM_SHOTCAM_FRAMES]; /* DS:93b2 */
static int        s_num_frames;
static bool       s_loaded, s_load_failed;

/* 0dfe:a260 (as in match_render.c) */
static int frame_table(const SpriteBank *bank, unsigned names, Frame *out, int cap) {
  int mode = 0, n = 0;
  for (unsigned si = names; RB(si) != 0;) {
    uint8_t c = RB(si);
    if (c == ' ') { si++; continue; }
    if (c == '\r') { mode = 1; si++; continue; }
    if (c == '\n') { mode = 0; si++; continue; }
    if (c == 0x06) { mode = 2; si++; continue; }
    char name[5];
    for (int k = 0; k < 4; k++) name[k] = (char)RB(si + k);
    name[4] = 0;
    const Sprite *s = bank_find(bank, name);
    if (n < cap) { out[n].spr = s; out[n].mirrored = s && mode == 1; }
    n++;
    si += 4;
  }
  return n < cap ? n : cap;
}

static bool load_assets(void) {
  if (s_loaded) return true;
  if (s_load_failed) return false;
  char path[1100];
  const char *dir = match_sim_data_dir();
  SDL_snprintf(path, sizeof path, "%sSHOTCAM0.PMC", dir);
  if (!pic_load(&s_pic[0], path)) { s_load_failed = true; return false; }
  SDL_snprintf(path, sizeof path, "%sSHOTCAM1.PMC", dir);
  s_have_pic1 = pic_load(&s_pic[1], path);
  SDL_snprintf(path, sizeof path, "%sSHOTCAM.PMS", dir);
  if (!bank_load(&s_bank, path)) {
    pic_free(&s_pic[0]);
    if (s_have_pic1) pic_free(&s_pic[1]);
    s_load_failed = true;
    return false;
  }
  s_num_frames = frame_table(&s_bank, 0x01c2, s_frames, NUM_SHOTCAM_FRAMES);
  if (s_num_frames != NUM_SHOTCAM_FRAMES)
    SDL_Log("match_shotcam: %d frames (expected %d)", s_num_frames, NUM_SHOTCAM_FRAMES);
  s_loaded = true;
  return true;
}

/* --- 0000:bc8f shotcam_start -------------------------------------------------- */

/* 0000:c259 CF: an opponent of bp (not in his net) closer than the shot distance,
 * and within 0x64 of the shooter or within 0x0c of the shot angle. */
static bool f_0000_c259(unsigned bp) {
  unsigned di = RB(bp + 0x1d) == 0 ? 0x5511 : 0x53fd;
  for (unsigned cx = 6; cx; cx--, di += PLAYER_SIZE) {
    if (RB(di) == 0 || (RB(di + 0x15) & 0x20)) continue;
    int16_t dx = s16(RSW(di + 2) - RSW(bp + 2)), dy = s16(RSW(di + 4) - RSW(bp + 4));
    uint16_t d = f_0dfe_af92(dx, dy);
    if (d > RW(0x5abe)) continue;
    if (d < 0x64) return true;
    int8_t a = (int8_t)(uint8_t)(f_0dfe_af4b(dx, dy) - RB(0x5ac0));
    uint8_t ad = (uint8_t)(a < 0 ? -a : a);
    if (ad < 0x0c) return true;
  }
  return false;
}

/* 0000:be05 the defending goalie DS:58ea and his controller DS:53f6. With DS:08f3 == 2 a
 * human skater of his team (not the shooter) lends him his controller (DS:5aba). */
static void f_0000_be05(unsigned bp) {
  WW(0x5aba, 0);
  WW(0x58ea, 0);
  WB(0x5ad2, 0);
  WB(0x5ac1, 0);
  uint8_t al = 0xff;
  unsigned bx = RB(0x5ab7) ? RW(0x0a18) : RW(0x0a0c);
  if (RSB(bx) > 0 && (RB(bx + 0x15) & 0x20) && !(RB(bx + 0x15) & 0x80) && !(RB(bx + 0x27) & 0x18)) {
    WW(0x58ea, bx);
    al = 4;
    if (RB(0x08f3) == 2) {
      for (unsigned cx = 5; cx; cx--) {
        bx += PLAYER_SIZE;
        if (RSB(bx) <= 0 || (RB(bx + 0x27) & 0x18) || RB(bx + 0x17) >= 4 || bx == bp) continue;
        WW(0x5aba, bx);
        al = RB(bx + 0x17);
        WB(bx + 0x17, 4);
        WB(RW(0x58ea) + 0x17, al);
        break;
      }
    }
  }
  WB(0x53f6, al);
}

void f_0000_bc8f(unsigned bp) {
  WW(0x58e8, bp);
  WB(0x5ac4, 0);
  WB(0x5ac5, 0);
  WB(0x5ac6, 0);
  WB(0x5ac3, 0);
  WB(0x53f5, 0);
  int16_t gx = 0xa90;
  uint8_t cl = RB(bp + 0x1d) ^ 1u;
  if (cl == 0) gx = -0xa90;
  WB(0x5ab7, cl);
  WW(0x5abc, gx);
  uint8_t al = f_0dfe_af4b(s16(gx - RSW(0x53d6)), s16(-RSW(0x53d8)));
  WB(0x5ac0, al);
  unsigned bx = 0;
  while (al > RB(0x0b22 + bx)) bx++;
  al = RB(0x0b2b + bx);
  if (al & 0x80) return;                 /* no camera for this angle */
  if (RB(0x08f3) != 0 && !load_assets()) return; /* (the original would have them loaded) */
  if (!s_have_pic1) al = al >= 3 ? 3 : 0;  /* DS:ad24 == 0: SHOTCAM1 missing */
  WB(0x5ab6, al);
  if (RB(0x08f3) == 0) return;
  uint16_t d = f_0dfe_af92(s16(RSW(0x5abc) - RSW(0x53d6)), RSW(0x53d8));
  if (d < 0x280 || d > 0x7d0) return;
  WW(0x5abe, d);
  if (f_0000_c259(bp)) return;
  f_0000_be05(bp);

  int16_t v = s16(RW(0x5abe) - 0x280);
  if (v < 0) v = 0;
  uint16_t y = (uint16_t)(((uint16_t)v >> 1) + 0xa30);
  if (y > 0xcd0) y = 0xcd0;
  WW(0x53e6, y);

  al = f_0dfe_af4b(s16(RSW(0x5abc) - RSW(0x53d6)), s16(-RSW(0x53d8)));
  al = (uint8_t)(al - RB(0x0b34 + RB(0x5ab6)));
  int8_t bh = (int8_t)(uint8_t)((uint16_t)(RW(0x5abe) << 2) >> 8);
  uint16_t x = (uint16_t)(int16_t)((int16_t)(int8_t)f_0dfe_af2e(al) * bh + 0xa00);
  if (x < 0x260) x = 0x260;
  if (x > 0xea0) x = 0xea0;
  WW(0x53e4, x);

  unsigned g = RW(0x58ea);               /* (0 without a goalie: reads DS:0001/001d, as the original) */
  uint8_t f = RB(g + 1);
  if (RB(g + 0x1d) != 0) f = (uint8_t)(f + 0x80);
  int16_t gxp = (int16_t)(((int16_t)(int8_t)f << 3) + 0xa00);
  int16_t r = (int16_t)(((int16_t)(int8_t)(uint8_t)msc_rand() << 3) + gxp);
  if (r < 0x780) r = 0x780;
  if (r > 0xc80) r = 0xc80;
  WW(0x53e2, r);

  WB(0x5ac2, RB(0x0b3a + (uint8_t)(RB(0x08ef) + 1)));
  WW(0x53e8, RW(0x53e4) + 0x320);
  WW(0x53ea, RW(0x53e6));
  WB(0x53f4, 0);
  WW(0x53ec, 0);
  WW(0x53ee, 0);
  WW(0x53f0, 0);
  WW(0x53f2, 0);
  WB(0x53f9, 1);
  WB(0x53f8, 1);
  WB(0x53fb, 1);
  WB(0x53fa, 1);
}

/* --- puck flight ------------------------------------------------------------- */

/* 0000:c2b9 the puck is stopped / rebounds: done in 5 ticks, x speed halved + noise,
 * depth speed reversed / 4 (at least 1). */
static void f_0000_c2b9(void) {
  WB(0x5ac6, 1);
  WB(0x5ad1, 5);
  uint16_t r = (uint16_t)msc_rand();
  r = (uint16_t)((r << 8) | (r >> 8));   /* xchg ah, al */
  WW(0x53ee, (int16_t)(RSW(0x53ee) >> 1) + (int16_t)((int16_t)r >> 7));
  int16_t ax = (int16_t)(s16(-RSW(0x53f0)) >> 2);
  if (ax <= 0) ax = 1;
  WW(0x53f0, ax);
}

/* 0000:c016 put the puck on the depth plane ax (interpolated from the last tick) */
static void f_0000_c016(int16_t ax) {
  WW(0x53ea, ax);
  int16_t bx = s16(ax - RSW(0x5ac9));
  int16_t cx = RSW(0x53f0);
  WW(0x53e8, f_0000_c04b(RSW(0x53ee), bx, cx) + RSW(0x5ac7));
  WW(0x53ec, f_0000_c04b(RSW(0x53f2), bx, cx) + RSW(0x5acb));
  if (RSW(0x53f2) > 0) WW(0x53f2, 0);
}

/* 0000:c05b CF: the goalie stops the puck at (5acd, 5acf). Pose boxes DS:0b3d[53f4]:
 * { x0, y1, x1, y0 (relative to the goalie x), byte 0 = he catches it }. */
static bool f_0000_c05b(void) {
  if (RSB(0x53f6) < 0 || RB(0x5ac6) != 0) return false;
  unsigned bx = RW(0x0b3d + 2u * RB(0x53f4));
  for (;; bx += 0x0a) {
    if (RW(bx) == 0) return false;
    int16_t ax = s16(RSW(0x5acd) - RSW(0x53e2));
    if (ax < RSW(bx) || ax > RSW(bx + 4)) continue;
    if (RSW(0x5acf) > RSW(bx + 2) || RSW(0x5acf) < RSW(bx + 6)) continue;
    break;
  }
  WW(0x53ea, 0x4c0);
  f_0000_c2b9();
  WB(0x53f5, 2);
  unsigned bp = RW(0x58ea);
  WW(0x58e6, bp);
  WB(0x5959, 0x0a);
  WB(0x5ad2, 1);
  f_0000_c427();
  if (RB(bx + 8) == 0) {                 /* caught */
    WB(0x5ab8, 1);
    f_0000_b562(bp);
    WB(0x5ad2, 0);
  }
  return true;
}

/* 0000:be85 shotcam_puck */
void f_0000_be85(void) {
  WW(0x5ac7, RW(0x53e8));
  WW(0x5ac9, RW(0x53ea));
  WW(0x5acb, RW(0x53ec));
  WW(0x53e8, RSW(0x53e8) + RSW(0x53ee));
  if (RSW(0x53e8) < 0 || RSW(0x53e8) > 0x1400) { f_0000_c2f5(); return; }
  WW(0x53ea, RSW(0x53ea) + RSW(0x53f0));
  if (RSW(0x53ea) > 0xce0) { f_0000_c2f5(); return; }
  if ((int32_t)RSW(0x53ec) + RSW(0x53f2) < 0) {  /* add; jge: the true sum */
    WW(0x53f2, 0);
    WW(0x53ec, 0);
  } else {
    WW(0x53ec, RSW(0x53ec) + RSW(0x53f2));
  }
  if (RB(0x5ac4) != 0) {                 /* in the net: falls */
    if (RB(0x5ac3) != 0) WB(0x5ac3, RB(0x5ac3) - 1);
    else WW(0x53f2, RSW(0x53f2) - 0x32);
  }
  if (RSW(0x53ea) <= 0x4c0 && RSW(0x5ac9) > 0x4c0) { /* the goalie's plane */
    int16_t bx = s16(0x4c0 - RSW(0x5ac9)), cx = RSW(0x53f0);
    WW(0x5acd, f_0000_c04b(RSW(0x53ee), bx, cx) + RSW(0x5ac7));
    WW(0x5acf, f_0000_c04b(RSW(0x53f2), bx, cx) + RSW(0x5acb));
    if (f_0000_c05b()) return;
  }
  if (RSW(0x53ea) <= 0x458 && RSW(0x5ac9) > 0x458) { /* the goal line */
    int16_t bx = s16(0x458 - RSW(0x5ac9)), cx = RSW(0x53f0);
    WW(0x5acd, f_0000_c04b(RSW(0x53ee), bx, cx) + RSW(0x5ac7));
    WW(0x5acf, f_0000_c04b(RSW(0x53f2), bx, cx) + RSW(0x5acb));
    int16_t ax = RSW(0x5acd);
    if (ax < 0xc68 && ax > 0x7bc && RSW(0x5acf) < 0x250) {
      if (RB(DS_PHASE) == 4) {           /* GOAL */
        WB(0x5ac5, 1);
        f_0000_c453();
        ds_w32(0x934a, 0);
        WB(DS_PHASE, 5);
      }
      WB(0x5ac4, 1);
      WB(0x5995, 1);
      WB(0x5ac6, 1);
      WB(0x5ad1, 0x23);
    }
  }
  if (RB(0x5ac4) != 0 && RSW(0x53ea) < 0x428) { /* the back of the net */
    f_0000_c016(0x428);
    WW(0x53ee, 0);
    WW(0x53f0, 0);
    WW(0x53f2, 0);
    WB(0x5ac3, 3);
  }
  if ((RB(0x5ac4) == 0 || RSW(0x53ea) < 0x428) && RSW(0x53ea) <= 0x340) { /* the boards */
    f_0000_c016(0x340);
    f_0000_c427();
    f_0000_c2b9();
  }
  if (RB(0x5ac4) != 0) {
    if (RSW(0x53ec) > 0x250) WW(0x53ec, 0x250);
    if (RSW(0x53e8) > 0xc68) WW(0x53e8, 0xc68);
    if (RSW(0x53e8) < 0x7bc) WW(0x53e8, 0x7bc);
  }
}

/* 0000:c2f5 shotcam_end: back to the rink view; the puck goes by the goal line (or into the
 * net), then the goal is scored (b985) or the puck rebounds. The goalie gets action 0x0d
 * (0x0e while he deflected it). */
void f_0000_c2f5(void) {
  f_0000_bc5d();
  if (RB(DS_PUCK_OWNER) == 0xff) {
    int16_t bx = (int16_t)(s16(RSW(0x53e8) - 0xa00) >> 3);
    int16_t ax = (int16_t)0xf518;
    WB(0x5995, 1);
    if (RB(0x5ac4) == 0) {
      WB(0x5995, 0);
      ax = s16(((int16_t)(s16(RSW(0x53ea) - 0x458)) >> 1) + (int16_t)0xf570);
    }
    if (RB(0x5ab7) != 0) { ax = (int16_t)-ax; bx = (int16_t)-bx; }
    WW(0x53d6, ax);
    WW(0x53d8, bx);
    WW(0x53de, (int16_t)(RSW(0x53ec) >> 2));
    WB(0x5994, 0xff);
    WW(0x58f0, 0);
    WB(0xbab0, 0xff);
    WB(0x595a, 1);
    WB(0x5a14, 1);
    WB(0x0abe, 0xa0);
    WW(0x53da, 0);
    WW(0x53dc, 0);
    WW(0x53e0, 0);
    if (RW(0x53de) != 0) WW(0x53e0, -0x28);
    if (RB(0x5ac5) == 0) {
      uint8_t al = f_0dfe_af4b(RSW(0x53ee), RSW(0x53f0));
      al = (uint8_t)-(uint8_t)(al - 0x40);
      al = (uint8_t)(al + RB(0x0b34 + RB(0x5ab6)) + 0x80);
      int16_t vx, vy;
      f_0dfe_afa9(al, (uint8_t)(RW(0x53f0) >> 4), &vx, &vy);
      WW(0x53da, vx);
      WW(0x53dc, vy);
    } else {
      match_sim_goal(RB(0x5ab7));        /* b985 */
    }
  }
  unsigned bp = RW(0x58ea);
  if (bp) {
    WB(bp + 0x16, 0);
    WB(bp + 0x1a, 0);
    WB(bp + 0x14, 0);
    WB(bp, RB(0x5ad2) ? 0x0e : 0x0d);
    WB(bp + 0x18, 0x0d);
    f_0000_a082(bp);
  }
}

/* --- 0000:c0de the goalie in the shot cam (0418, phase 4) ------------------------- */
void f_0000_c0de(void) {
  uint8_t al = RB(0x53f6);
  if (al & 0x80) return;
  if (RB(0x5ac6) != 0) return;
  if (al != 4) {                         /* controller: x by the stick, pose DS:0c7d[dir] */
    f_0dfe_afce(al);
    int16_t ax = (int16_t)(((int16_t)(RB(0x5fc6) << 8)) >> 2);
    ax = s16(ax + RSW(0x53e2));
    if (ax < 0x780) ax = 0x780;
    if (ax > 0xc80) ax = 0xc80;
    WW(0x53e2, ax);
    uint8_t p = RB(0x0c7d + RB(0x5fc4));
    if (!(p & 0x80)) WB(0x53f4, p);
    f_0dfe_b217();
    return;
  }
  /* CPU: predict where the puck crosses the goal line */
  int16_t bx = RSW(0x53f0);
  if (bx == 0) {
    int16_t ax = 0xa00;
    if (RB(0x5ac2) != 0) { WB(0x5ac2, RB(0x5ac2) - 1); ax = RSW(0x53e2); }
    WW(0x5ad4, ax);
  } else {
    int16_t ax = s16(RSW(0x53ea) - 0x458);
    if (ax > 0) {
      bx = (int16_t)-bx;
      int16_t cx = bx ? (int16_t)((int32_t)(uint16_t)ax / bx) : 0; /* idiv dx:ax (dx = 0) */
      WW(0x5ad4, s16((int16_t)(cx * RSW(0x53ee)) + RSW(0x53e8)));
      int16_t r = (int16_t)(int8_t)(uint8_t)msc_rand();
      if (RB(0x08ef) != 1) r = (int16_t)(r << 1);
      if (RB(0x9416 + (RB(0x5ab7) ? 6u : 0u)) != 0) r = (int16_t)(r << 1);
      WW(0x5ad4, RSW(0x5ad4) + r);
      WW(0x5ad6, s16((int16_t)(cx * RSW(0x53f2)) + RSW(0x53ec)));
    }
  }
  unsigned g = RW(0x58ea);
  int16_t step = (int16_t)((RB(g + 0x1d) ? RB(0xa96c) : RB(0xa966)) >> 3);
  step = (int16_t)(step + 0x46 + (int16_t)((uint8_t)(RB(0x08ef) + 1) * 4));
  int16_t d = s16(RSW(0x5ad4) - RSW(0x53e2));
  int16_t mv;
  if (d > step) mv = step;
  else if (d < -step) mv = (int16_t)-step;
  else mv = 0;                           /* (sic: within one step he stays) */
  mv = s16(mv + RSW(0x53e2));
  if (mv > 0xbe0) mv = 0xbe0;
  if (mv < 0x820) mv = 0x820;
  WW(0x53e2, mv);
  unsigned bl = 0;
  if (RSW(0x5ad6) < 0xfa) {
    bl += 3;
    if (RSW(0x5ad6) < 0xa0) bl += 3;
  }
  if (RSW(0x5ad4) > 0x8c0) {
    bl++;
    if (RSW(0x5ad4) >= 0xb40) bl++;
  }
  WB(0x53f4, RB(0x0c86 + bl));
}

/* --- 0000:4ffa shotcam_draw ------------------------------------------------------- */

static int s_clip_y0, s_clip_y1 = VID_H; /* 0dfe:c2f4 set_clip_rows */
static uint32_t s_team_pal[256];         /* port extra: jersey palette set by f_0000_2512 */
static bool s_team_pal_on;

/* 0dfe:c617 / c62a on the 320x200 screen (see match_fight.c) */
static void screen_frame(int idx, int x, int y) {
  if (idx < 0 || idx >= s_num_frames || !s_frames[idx].spr) return;
  const Frame *f = &s_frames[idx];
  const Sprite *s = f->spr;
  int hot = f->mirrored ? s->w - s->hot_x : s->hot_x;
  int rx = x - hot;
  if (rx < 0) rx = 0;
  rx &= ~1;
  const uint8_t *remap = (RW(0x6030) == 0x994c && (s->flags & 0x8000)) ? &g_ds[0x994c] : NULL;
  int ox = VID_ORIGIN_X();
  /* port extra: the team's own jersey palette where the original would remap */
  if (s_team_pal_on && (s->flags & 0x8000)) sprite_set_palette(s_team_pal);
  sprite_blit(s, ox + rx, y - s->hot_y, f->mirrored, remap, ox, s_clip_y0, ox + VID_BASE_W, s_clip_y1);
  sprite_set_palette(NULL);
}

/* 0000:2512 team_color_remap (MCGA), as in match_render.c (here DS:5681 == 1). Port extra:
 * with team colours on, the team's jersey palette (team_colors.c) instead of the remap. */
static void f_0000_2512(unsigned rec) {
  WB(0xbad8, 0);
  WW(0x6030, 0);
  s_team_pal_on = false;
  if (RSB(rec + 0x17) < 4) WB(0xbad8, 1);
  uint8_t team = RB(rec + 0x1d);
  if (team >= 2) return;
  if (g_opt_team_colors) {
    team_colors_palette(team, TEAM_COLOR_FIRST, s_team_pal);
    /* SHOTCAM.PMS draws the two darkest jersey shades as 0x16/0x17 (same values as
     * 0x10/0x11 in the rink palette); the original's remap misses them */
    s_team_pal[0x16] = s_team_pal[TEAM_COLOR_FIRST];
    s_team_pal[0x17] = s_team_pal[TEAM_COLOR_FIRST + 1];
    s_team_pal_on = true;
    return;
  }
  if (RB(0x08fa + team) == 2) return;
  WW(0x6030, 0x994c);
  if (RB(0x5681) == 2) {
    for (unsigned c = 0x16; c < 0x1c; c++) {
      uint8_t dl = RB(0x8a + c);
      WB(0x994c + c, dl);
      WB(0x994c + dl, c);
    }
  } else {
    for (unsigned c = 0x10; c < 0x16; c++) WB(0x994c + c, c + 0x0c);
  }
}

/* 0000:503a the shooter (snapshot record DS:5954): wind-up / shot frames DS:0158[] */
static void f_0000_503a(void) {
  unsigned bx = RW(0x5954);
  int f = RB(bx + 0x14);
  if (RB(bx) == 0x0b && f >= 8) f = 7;
  if (RB(bx) == 0x0c) f += 8;
  else if (RB(bx) != 0x0b) f = 0x0e;
  if (f > 0x0e) f = 0x0e;
  int idx = RB(0x0158 + (unsigned)f);
  f_0000_2512(bx);
  screen_frame(idx, RSW(0x566c) / 16, RSW(0x566e) / 16);
  WW(0x6030, 0);
  s_team_pal_on = false;
}

/* 0000:50d8 the puck (not while the goalie holds it): net bulge, shadow, puck by depth */
static void f_0000_50d8(void) {
  if (RB(0x567f) != 0xff && RSB(0x567e) >= 0 && RW(0x5950) == RW(0x5952)) return;
  int16_t d = s16(RSW(0x5672) - RSW(0x5674));
  if (RB(0x5995) != 0) {
    if (d < 0x208) d = 0x208;
    s_clip_y0 = 0x20; s_clip_y1 = 0xc8;
  }
  int16_t px = (int16_t)(RSW(0x5670) / 16);
  if (RB(0x5ac3) != 0) screen_frame(13, px, d / 16);          /* DS:93e6 neth */
  int sz = RSW(0x5672) > 0xa00 ? 2 : RSW(0x5672) > 0x640 ? 1 : 0;
  if (RSW(0x5674) > 0x20) screen_frame(10 + sz, px, RSW(0x5672) / 16); /* DS:93da psh0..2 */
  screen_frame(7 + sz, px, d / 16);                            /* DS:93ce puk0..2 */
  s_clip_y0 = 0; s_clip_y1 = 0xc8;
}

/* 0000:520a -> 9318 the goalie: parts (frame, dx, dy) from DS:07c1[53f5][53f4] at
 * x = 53e2 / 16 + dx, y = 0x4c + dy; the team colours only on the body (frames 0x0e..0x12). */
static void f_0000_520a(void) {
  if (RSB(0x567e) < 0) return;
  f_0000_2512(RW(0x5952));
  unsigned di = RW(0x6030);
  bool team_pal = s_team_pal_on;
  unsigned si = RW(RW(0x07c1 + 2u * RB(0x567d)) + 2u * RB(0x567c));
  int x0 = RW(0x566a) >> 4;
  for (int guard = 0; guard < 32; guard++, si += 6) {
    unsigned idx = RW(si);
    if (idx == 0) break;
    bool body = idx >= 0x0e && idx < 0x13;
    WW(0x6030, body ? di : 0);
    s_team_pal_on = body && team_pal;
    screen_frame((int)idx, (int16_t)(RSW(si + 2) + x0), (int16_t)(RSW(si + 4) + 0x4c));
  }
  WW(0x6030, 0);
  s_team_pal_on = false;
}

/* 0dfe:b4a7: the picture mirrored left-right */
static void blit_mirrored(const Picture *pic, int dst_x) {
  int h = pic->h < VID_H ? pic->h : VID_H;
  for (int x = 0; x < pic->w; x++) {
    int fx = dst_x + x;
    if (fx < 0 || fx >= g_fb.width) continue;
    int sx = pic->w - 1 - x;
    for (int y = 0; y < h; y++) fb_set(y * g_fb.width + fx, pic->pixels[y * pic->w + sx]);
  }
}

static void lerp_word(const uint8_t *prev, unsigned ds_off, double alpha, int jump) {
  int16_t cur = RSW(ds_off);
  unsigned o = ds_off - DS_SNAPSHOT;
  int16_t old = (int16_t)(prev[o] | prev[o + 1] << 8);
  if (abs(cur - old) > jump) return;
  WW(ds_off, (int16_t)lround(old + (cur - old) * alpha));
}

void match_shotcam_draw(const uint8_t *prev, double alpha) {
  if (!load_assets()) return;
  /* 06c2 view 1: the background by the camera angle (on a full redraw; here every frame) */
  vid_clear(0);
  int ox = VID_ORIGIN_X();
  switch (RB(0x5ab6)) {
  case 0: case 3: pic_blit(&s_pic[0], 0, ox, s_pic[0].w); break;
  case 1: case 4: if (s_have_pic1) blit_mirrored(&s_pic[1], ox); break;
  case 2: case 5: if (s_have_pic1) pic_blit(&s_pic[1], 0, ox, s_pic[1].w); break;
  default: break;
  }
  /* interpolate the puck and the goalie between sim ticks (restored below) */
  static const unsigned words[] = { 0x566a, 0x5670, 0x5672, 0x5674 };
  int16_t save[4];
  for (int i = 0; i < 4; i++) save[i] = RSW(words[i]);
  if (prev && RB(0x5681) == prev[0x5681 - DS_SNAPSHOT])
    for (int i = 0; i < 4; i++) lerp_word(prev, words[i], alpha, i == 0 ? 0x200 : 0x800);
  /* 0000:5020: puck and goalie by depth, then the shooter */
  s_clip_y0 = 0; s_clip_y1 = 0xc8;
  if (RSW(0x5672) < 0x4c0) { f_0000_50d8(); f_0000_520a(); }
  else { f_0000_520a(); f_0000_50d8(); }
  f_0000_503a();
  for (int i = 0; i < 4; i++) WW(words[i], save[i]);
}
