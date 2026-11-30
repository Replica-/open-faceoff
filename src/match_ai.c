/* Team AI of the match: team_ai_update 0000:25da (per team), the goalie logic
 * 2ecc/2fc6, attack 2bbc / defence 27c0, the play selection 4260 and check
 * 44d6 (10 plays, DS:bd44), the play steps of the carrier 4c7e (table
 * 0000:4fdc) and of the other skaters 4858 (table 0000:4c60), the zone
 * positions 29a6/2b00, and the per-player orders player_ai_orders 0000:3364
 * (table 0000:365c, 12 cases on +0x20), including order 10, the scripted
 * playbook moves 774e (+0a = pointer into PLAYBOOK.BIN at DS:b324, set by
 * call_play 7632/7708).
 *
 * Everything works on g_ds at the original DS offsets (see match.h). A player
 * "pointer" is the 16-bit DS offset of its record. Locals of the original
 * that are read before being written are noted where it matters.
 *
 * State used here (team = DS:934e, being processed):
 *   9382 own team base (record of slot 0 = goalie), a8b6 opponents' base,
 *   9428 first player index of the team, 939a per-team block (+6 replan timer),
 *   8fc0/9348 puck x/y mirrored per team (team 0: negated), 9a61 zone of the
 *   puck (0 < -0x380 <= 1 < 0x380 <= 2, in mirrored x), 9a6c attack heading
 *   (0 / 0x80), ad20 = 9a6c + 0x80, bd44 current play (copied to 9a6a[team]),
 *   ba94 -> slot list (ad98/ada6: 6 skaters + goalie word), ba44[idx] slot
 *   of a player in that list, 9430/a636/bafa per slot: distance/angle to the
 *   puck and pass rating (7ae4), a8b8/a8d0/bd1e opponents' distance/angle/
 *   index (bd45 entries), ad40/aa8a pass/shot willingness (4644, by the CPU
 *   skill DS:08ef), add2 distance of the nearest opponent to the puck.
 *
 * Calls into match_sim.c (static there) go through match_sim_ai_* glue. */
#include "match.h"

#include <stdio.h>

/* --- DS access shorthands ------------------------------------------------- */
#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

#define PHASE()  RB(DS_PHASE)
#define TEAM()   RB(0x934e)
#define CARRIER() RW(0x58e6)

static int16_t s16(int v) { return (int16_t)v; }
static int16_t absw(int16_t v) { return (int16_t)(v < 0 ? -v : v); } /* cwd/xor/sub */
/* cbw; cwd; xor; sub on a byte difference, result al (0x80 stays 0x80) */
static uint8_t abs8(unsigned v) { int8_t s = (int8_t)v; return (uint8_t)(s < 0 ? -s : s); }
static void orb(unsigned o, unsigned m) { WB(o, RB(o) | m); }
static void andb(unsigned o, unsigned m) { WB(o, RB(o) & m); }

/* --- math helpers (copies of 0dfe:af..) ------------------------------------ */
/* 0dfe:af2e sine (256 per turn, table DS:2832); af12 is the far wrapper. */
static int16_t f_0dfe_af2e(uint8_t a) {
  uint8_t al = a & 0x7f;
  if (a & 0x40) al = (uint8_t)(0x80 - al);
  al = (uint8_t)(RB(0x2832 + al) >> 1);
  if (a & 0x80) al = (uint8_t)-al;
  return (int8_t)al;
}
/* 0dfe:af2c cosine; af1f is the far wrapper. */
static int16_t f_0dfe_af2c(uint8_t a) { return f_0dfe_af2e((uint8_t)(a + 0x40)); }

/* 0dfe:af4b angle of (x = ax, y = bx), table DS:2873. Only al is used here. */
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
/* 0dfe:af02 far wrapper of af4b (x, y on the stack). */
static uint8_t f_0dfe_af02(int x, int y) { return f_0dfe_af4b(s16(x), s16(y)); }

/* 0dfe:af92 distance estimate max + min/2 (ax, bx). */
static uint16_t f_0dfe_af92(int16_t ax, int16_t bx) {
  uint16_t a = (uint16_t)absw(ax), b = (uint16_t)absw(bx);
  if ((int16_t)a < (int16_t)b) { uint16_t t = a; a = b; b = t; }
  return (uint16_t)(a + (b >> 1));
}

/* 0000:3328 distance estimate, also stored in DS:a640 (copy of match_sim.c's). */
static uint16_t f_0000_3328(int a, int b) {
  int16_t x = absw(s16(a)), y = absw(s16(b));
  int16_t r = x > y ? (int16_t)(x + y / 2) : (int16_t)(y + x / 2);
  WW(0xa640, r);
  return (uint16_t)r;
}

/* 0000:31be keep an AI target inside the rink (copy of match_sim.c's). */
static void f_0000_31be(unsigned p) {
  int16_t a = absw(RSW(p + 0x0c)), b = absw(RSW(p + 0x0e));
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

/* idiv remainder (dx) of a non-negative rand() by cx; cx == 0 would be a
 * divide error in the original. */
static int16_t rand_mod(int16_t cx) {
  int r = msc_rand();
  return cx ? (int16_t)(r % cx) : 0;
}

/* --- PLAYBOOK.BIN (0dfe:5b54, called by match_load_assets 5b74) --------------- */
void f_0dfe_5b54(void) {
  if (RB(0xbaa8) != 0) return;
  char path[1100];
  snprintf(path, sizeof path, "%sPLAYBOOK.BIN", match_sim_data_dir());
  FILE *f = fopen(path, "rb");
  if (f) {
    size_t n = fread(&g_ds[0xb324], 1, 0x720, f);
    (void)n;
    fclose(f);
  }
  WB(0xbaa8, 1);
  WB(0xa979, 0);
}

/* --- forward declarations ------------------------------------------------- */
static void f_0000_3f1c(unsigned p);

/* --- scoring helpers (0000:79ae..7ede) --------------------------------------- */
/* 0000:794c nearest opponent skater to the puck: DS:add2 distance, 9a54 ptr. */
static void f_0000_794c(void) {
  WW(0xadd2, 0xffff);
  unsigned si = RW(0xa8b6);
  for (int n = 6; n; n--, si += 0x2e) {
    if (RB(si) == 0 || RB(si + 0x27) & 0x0c || RB(si + 0x15) & 0x20) continue;
    f_0000_3328(RSW(si + 2) - RSW(0x53d6), RSW(si + 4) - RSW(0x53d8));
    if (RW(0xa640) < RW(0xadd2)) {
      WW(0xadd2, RW(0xa640));
      WW(0x9a54, si);
    }
  }
}

/* 0000:79ae should the carrier pass now (to DS:bab6)? */
static bool f_0000_79ae(void) {
  if (msc_rand() < 0x666 && (RW(0xa63e) >> 3) < RW(0xad40) && RW(0x594e) > 0x0c) return true;
  int16_t v;
  if (RW(0xa63e) > 0x7fff) v = 0x7fff;
  else v = s16((RW(0xa63e) >> 3) + RW(0xad40) - 0x80);
  if (v < 0) v = 0;
  if (RW(0x594e) < 0x0c) v = s16(v + 0x32);
  return RW(0xadd2) < 0x190 && (uint16_t)v < RW(0xadd2);
}

/* 0000:7a2c should the carrier shoot (puck in the shooting area)? */
static bool f_0000_7a2c(void) {
  int16_t hi = s16(0xfc40), lo = s16(0xf620);
  if (RB(0x591e + RB(0xab1d)) != 0) { hi = 0; lo = s16(0xf600); }
  int16_t m = RSW(0x8fc0);
  if (!(hi > m && lo < m)) return false;
  return (uint16_t)(0x15e - RW(0xaa8a)) < (uint16_t)(RW(0xadd2) >> 1);
}

/* 0000:7a90 is an opponent within 0x600 of our goalie (team base record)? */
static bool f_0000_7a90(void) {
  unsigned si = RW(0xa8b6), g = RW(0x9382);
  for (int k = 0; k < 6; k++, si += 0x2e) {
    f_0000_3328(RSW(g + 2) - RSW(si + 2), RSW(g + 4) - RSW(si + 4));
    if (RW(0xa640) < 0x600) return true;
  }
  return false;
}

/* 0000:7ae4 once per team and tick: opponents' distance/angle to the puck
 * (a8b8/a8d0/bd1e, bd45 entries), our skaters' distance (9430), angle (a636)
 * and pass rating (bafa: distance + penalty for opponents in the lane). */
static void f_0000_7ae4(void) {
  if (RB(0x9a53) != 0) return;
  WB(0x9a50, 0);
  unsigned si = RW(0xa8b6);
  WB(0xbd45, 0);
  for (int n = 6; n; n--, si += 0x2e) {
    if (RB(si) == 0 || RB(si + 0x27) & 0x0c) continue;
    int16_t dx = s16(RSW(si + 2) - RSW(0x53d6)), dy = s16(RSW(si + 4) - RSW(0x53d8));
    unsigned di = RB(0xbd45);
    WB(0xbd1e + di, RB(si + 0x1e));
    WB(0xa8d0 + di, f_0dfe_af02(dx, dy));
    WW(0xa8b8 + 2 * RB(0xbd45), f_0000_3328(dx, dy));
    WB(0xbd45, RB(0xbd45) + 1);
  }
  unsigned p = RW(0x9382);
  for (unsigned k = 0; k < 6; k++, p += 0x2e) {
    unsigned out = 0xbafa + 2 * k;
    WW(out, 0xffff);
    if (p == CARRIER() || RB(p) == 0 || RB(p + 0x27) & 0x0c || RB(p + 0x15) & 0x20) continue;
    if (TEAM() != 0) { if (RSW(p + 2) < -0x386) WB(0x9a50, 1); }
    else if (RSW(p + 2) > 0x386) WB(0x9a50, 1);
    int16_t dx = s16(RSW(p + 2) - RSW(0x53d6)), dy = s16(RSW(p + 4) - RSW(0x53d8));
    uint8_t ang = f_0dfe_af02(dx, dy);
    WB(0xa636 + k, ang);
    uint16_t d = f_0000_3328(dx, dy);
    uint16_t di = d;
    WW(0x9430 + 2 * k, di);
    d = (uint16_t)(d + (d >> 2));
    for (unsigned e = 0; e < RB(0xbd45); e++) {
      if (d > RW(0xa8b8 + 2 * e)) {
        uint8_t a = abs8((uint8_t)(ang - RB(0xa8d0 + e)));
        if (a < 0x30) di = (uint16_t)(di + ((0x30 - a) << 8));
      }
    }
    WW(out, di);
  }
  WB(0x9a53, 1);
}

/* 0000:7cf4 best own skater by the rating `fn` (lower is better); its index
 * -> *out (left unchanged when none qualifies; the original stores an
 * uninitialised local then, and returns 0xffff). */
typedef uint16_t (*rate_fn)(unsigned p);
static uint16_t f_0000_7cf4(rate_fn fn, uint8_t *out) {
  f_0000_7ae4();
  uint16_t best = 0xffff;
  unsigned si = RW(0x9382);
  for (unsigned k = 0; k < 6; k++, si += 0x2e) {
    if (RW(0x9430 + 2 * k) > 0x820) continue;
    if (RB(0x08f0) == 0 && RSW(0x8fc0) > 0x386) {
      if (TEAM() != 0 && RSW(si + 2) < 0) continue;
      if (TEAM() == 0 && RSW(si + 2) > 0) continue;
    }
    if (RSW(0x8fc0) < -0x386 && absw(RSW(si + 2)) < 0x386) continue;
    uint16_t v = fn(si);
    if (v < best) {
      best = v;
      *out = RB(si + 0x1e);
    }
  }
  return best;
}

/* 0000:4016 carrier winds up a pass/shot at player `target` with power. */
static void f_0000_4016(unsigned target, unsigned power) {
  if ((uint8_t)power > 6) power = 6;
  unsigned c = CARRIER();
  uint8_t a = RB(c);
  if (a == 0x0b || a == 0x0c) return;
  WB(c + 0x1b, target);
  WB(c + 0x18, 0x0b);
  WB(0x5992, power);
}

/* 0000:7cb2 pass to the best skater by `fn` if good enough (DS:ad40). */
static bool f_0000_7cb2(rate_fn fn) {
  uint8_t b = 0xff;
  uint16_t r = f_0000_7cf4(fn, &b);
  if ((r >> 3) < RW(0xad40)) {
    f_0000_4016(b, 1);
    return true;
  }
  return false;
}

/* 0000:7ede shot chance from the player's spot (lower is better). The
 * opponent loop looks at the same record (the opposing goalie) 6 times. */
static uint16_t f_0000_7ede(unsigned p) {
  int16_t gx = RB(p + 0x1d) ? s16(0xf570) : 0xa90;
  int16_t x = RSW(p + 2), y = RSW(p + 4);
  if (absw(x) > 0x9b0) return 0x7fff;
  int16_t si = s16(gx - x), di = s16(-y);
  (void)f_0dfe_af02(si, di);
  uint16_t r = (uint16_t)(f_0000_3328(si, di) >> 4);
  if (RW(0xa640) < 0xf0 || RW(0xa640) > 0x820) return 0x7fff;
  unsigned o = RB(p + 0x1d) ? DS_PLAYERS : 0x5511;
  int16_t ox = s16(RSW(o + 2) - x), oy = s16(RSW(o + 4) - y);
  uint8_t oa = RB(o);
  for (int n = 6; n; n--) {
    if (oa == 0 || RB(o + 0x27) & 0x0c || RB(p + 0x15) & 0x20) continue;
    f_0000_3328(ox, oy);
    if (RW(0xa640) < 0x320) r = (uint16_t)(r + ((0x320 - RW(0xa640)) >> 4));
  }
  return r;
}

/* Pass ratings for 7cf4 (indexed by the slot +22). */
static uint16_t f_0000_7e66(unsigned p) {        /* safe pass (not backwards) */
  unsigned s = RB(p + 0x22);
  uint16_t v = RW(0xbafa + 2 * s);
  if (v > 0x4e20) v = 0x4e20;
  if (RB(p + 0x15) & 0x20) v = 0x4e20;
  int d = (int)RB(0xa636 + s) - (int)RB(0xad20);
  uint8_t a = (uint8_t)(d < 0 ? -d : d);
  if (a < 0x32) v = (uint16_t)(v * 3);
  if (RB(CARRIER() + 0x15) & 0x20 && a < 0x46) v = 0x4e20;
  return v;
}
static uint16_t f_0000_7e12(unsigned p) {        /* pass forward */
  unsigned s = RB(p + 0x22);
  uint16_t v = RW(0xbafa + 2 * s);
  if (abs8((uint8_t)(RB(0xa636 + s) - RB(0x9a6c))) > 0x3c) v = 0x7fff;
  return v;
}
static uint16_t f_0000_7d9e(unsigned p) {        /* drop pass (backwards) */
  unsigned s = RB(p + 0x22);
  uint16_t v = RW(0xbafa + 2 * s);
  if (abs8((uint8_t)(RB(0xa636 + s) - RB(0xad20))) > 0x32) v = 0x7fff;
  return v;
}
static uint16_t f_0000_7de0(unsigned p) {        /* pass to a defenceman/goalie slot <= 3 */
  uint16_t v = RW(0xbafa + 2 * RB(p + 0x22));
  if (RB(p + 0x22) > 3) v = 0x7fff;
  return v;
}
static uint16_t f_0000_7fd6(unsigned p) {        /* pass to a player in shooting position */
  uint16_t v = RW(0xbafa + 2 * RB(p + 0x22));
  if (RB(p + 0x15) & 0x20) v = 0x7fff;
  if (RB(p + 0x1d) != 0) { if (RSW(p + 2) > -0x386) v = 0x7fff; }
  else if (RSW(p + 2) < 0x386) v = 0x7fff;
  if (v < 0x7d00) {
    uint16_t d = f_0000_7ede(p);
    if (d > RW(0xaa8a)) v = 0x7fff;
    else v = (uint16_t)((uint16_t)((d << 3) + v) >> 1);
  }
  return v;
}

/* 0000:7e54 best safe pass target -> DS:bab6, rating -> DS:a63e. */
static void f_0000_7e54(void) {
  uint8_t b = RB(0xbab6);
  WW(0xa63e, f_0000_7cf4(f_0000_7e66, &b));
  WB(0xbab6, b);
}

/* 0000:8054 carrier dekes sideways when an opponent is near (DS:9398 timer). */
static bool f_0000_8054(void) {
  bool r = false;
  if (RB(0x5a18)) WB(0x9398, 0);
  unsigned c = CARRIER();
  if (RB(c + 0x22) == 0) return false;
  if (RB(0x9398)) WB(0x9398, RB(0x9398) - 1);
  if (RB(0x9398) == 0) {
    WB(0x9398, 6);
    if (RB(0x9a60)) WB(0x9a60, 0);
    else {
      WB(0x9a60, 0);
      if (RW(0xadd2) < 0x12c) {
        WB(0x9a60, 1);
        WB(0xa95c, RB(c + 0x19));
        if (msc_rand() & 1) WB(0xa95c, RB(0xa95c) + 0x3c);
        else WB(0xa95c, RB(0xa95c) - 0x3c);
      }
    }
  }
  if (RB(0x9a60) == 1) {
    c = CARRIER();
    WB(c + 0x19, RB(0xa95c));
    WB(c + 0x18, 1);
    WB(c + 0x2d, RB(c + 0x24));
    orb(c + 0x15, 0x0a);
    r = true;
  }
  return r;
}

/* 0000:a580 (far) steer around the nets: heading +19 away from the goal
 * area (tables DS:0a26/0a3e, behind the net DS:0a56/0a6e). 1 if it steered. */
static bool f_0000_a580(unsigned bp) {
  if (RB(bp + 0x15) & 0x20) return false;
  if (RB(bp + 0x22) == 0 && PHASE() != 4) return false;
  if (PHASE() == 1 || PHASE() == 8 || PHASE() == 9) return false;
  int16_t x = RSW(bp + 2), y = RSW(bp + 4);
  if (f_0dfe_af92(s16(absw(x) - 0xa90), y) >= 0x28a) return false;
  unsigned si;
  if (RB(bp + 0x27) & 0x20 && PHASE() == 4) si = x < 0 ? 0xa56 : 0xa6e;
  else si = x < 0 ? 0xa26 : 0xa3e;
  uint8_t di = f_0dfe_af4b(s16(RSW(si) - x), s16(RSW(si + 2) - y));
  si += 4;
  uint8_t dl;
  bool inside = false;
  if (x < RSW(si)) si += 4;
  else {
    si += 2;
    int16_t hi = RSW(si);
    si += 2;
    if (!(x > hi) && !(y < -0xf8) && !(y > 0x178)) inside = true;
  }
  if (inside) {
    dl = (uint8_t)((di & 0xc0) + 0xa0);
  } else {
    int8_t lo = 0, hi = 0;
    for (int k = 0; k < 4; k++, si += 4) {
      int8_t a = (int8_t)(f_0dfe_af4b(s16(RSW(si) - x), s16(RSW(si + 2) - y)) - di);
      if (a >= 0) { if (a > hi) hi = a; }
      else if (a <= lo) lo = a;
    }
    int8_t f = (int8_t)(RB(bp + 1) - di);
    if (f <= lo || f >= hi) return false;
    int8_t al = (int8_t)(f - lo), ah = (int8_t)-(int8_t)(f - hi);
    dl = (uint8_t)(al < ah ? lo : hi);
    dl = (uint8_t)(dl + di);
  }
  WB(bp + 0x19, dl);
  WB(bp + 0x1a, 0);
  return true;
}

/* --- goalies (0000:2df2..31bd) -------------------------------------------- */
/* 0000:2e02 goalie (team base record) heads for a point at the goal side of (x, y). */
static void f_0000_2e02(int x, int y) {
  int16_t ax = s16(TEAM() != 0 ? x - 0xb40 : x + 0xb40);
  uint8_t ang = f_0dfe_af02(ax, y);
  f_0000_3328(ax, y);
  int16_t v = s16((RW(0xa640) >> 2) - 0x40);
  if (v < 0) v = 0;
  unsigned g = RW(0x9382);
  WB(g + 0x1a, v);
  WB(g + 0x19, ang);
}
/* 0000:2df2 */
static void f_0000_2df2(void) { f_0000_2e02(RSW(0x53d6), RSW(0x53d8)); }

/* 0000:2e66 goalie faces the puck (clamped to +-0x20 around straight out). */
static void f_0000_2e66(void) {
  int8_t a;
  if (TEAM() != 0) a = (int8_t)(f_0dfe_af02(RSW(0x53d6) - 0xa90, RSW(0x53d8)) + 0x80);
  else a = (int8_t)f_0dfe_af02(RSW(0x53d6) + 0xa90, RSW(0x53d8));
  if (a > 0x20) a = 0x20;
  if (a < (int8_t)0xe0) a = (int8_t)0xe0;
  uint8_t b = (uint8_t)a;
  if (TEAM() != 0) b = (uint8_t)(b + 0x80);
  WB(RW(0x9382) + 0x19, b);
}

/* 0000:2ecc goalie of the team in possession. */
static void f_0000_2ecc(void) {
  unsigned g = RW(0x9382);
  if (RB(g + 0x15) & 0x80 || RB(g + 0x27) & 0x0c || !(RB(g + 0x15) & 0x20) || RB(g + 0x17) != 4) return;
  WB(g + 0x20, 0);
  WB(g + 0x1f, 0);
  WB(g + 0x18, 0x0d);
  if (CARRIER() == g && RB(0x53f7) == RB(g + 0x1e)) {       /* goalie holds the puck */
    if (msc_rand() < 0xb85) {
      unsigned k = (unsigned)msc_rand() & 7;
      g = RW(0x9382);
      WB(g + 0x1a, RB(0x118 + k));
      uint8_t a = RB(0x110 + k);
      if (TEAM() != 0) a = (uint8_t)(a + 0x80);
      WB(g + 0x19, a);
    }
    uint8_t b = RB(0x595b + TEAM());
    if (b != 0) {
      unsigned c = CARRIER();
      WB(c + 0x18, 0x10);
      WB(c + 0x1b, b & 0x7f);
      return;
    }
    if (RB(0x595e) != 0) return;
    WB(0x595e, 8);
    f_0000_7e54();
    if (RW(0xa63e) < 0x6a4) {
      unsigned c = CARRIER();
      WB(c + 0x18, 0x10);
      WB(c + 0x1b, RB(0xbab6));
    }
    return;
  }
  if (RB(0x53f7) == 0xff && RSW(0x8fc0) < 0xa90) {
    f_0000_2df2();
    return;
  }
  WB(RW(0x9382) + 0x1a, 0x14);
  f_0000_2e66();
}

/* 0000:2fc6 goalie of the defending team. */
static void f_0000_2fc6(void) {
  unsigned g = RW(0x9382);
  if (RB(g + 0x15) & 0x80 || RB(g + 0x27) & 0x0c || !(RB(g + 0x15) & 0x20) || RB(g + 0x17) != 4) return;
  int16_t gx = s16(TEAM() != 0 ? RSW(0x53d6) - 0xa90 : RSW(0x53d6) + 0xa90);
  f_0000_3328(gx, RSW(0x53d8));                   /* puck to own goal -> a640 */
  g = RW(0x9382);
  WB(g + 0x20, 0);
  WB(g + 0x1f, 0);
  WB(g + 0x18, 0x0d);
  if (PHASE() != 4) {
    if (PHASE() == 1 || PHASE() == 2 || PHASE() == 3) f_0000_2e66();
    return;
  }
  if (RB(0x53f7) != 0xff) {
    if (RSW(0x8fc0) > 0x386) {
      if (RSW(0x8fc0) >= 0xa90) WB(g + 0x1a, 0);
      else WB(g + 0x1a, RW(0xa640) >> 5);
    } else {
      WB(RW(0x9382) + 0x1a, 0x32);
    }
    f_0000_2e66();
    return;
  }
  if (!(RB(0x5994) == TEAM() || RW(0x9382) == RW(0x58f0))) {
    if (RSW(0x8fc0) < 0xa90) {
      if (RW(0xa640) < 0x1fe) goto stay;
      f_0000_2df2();
      /* continue with the save logic at 30a8 */
    } else {
      if ((RW(0x53da) == 0 && RW(0x53dc) == 0) || f_0000_7a90()) goto stay;
      f_0000_2df2();
      return;
    }
  } else {
    g = RW(0x9382);
    WB(g + 0x1a, RB(g + 0x16));
    f_0000_2e66();
  }
  /* 30a8: a puck coming at the goalie */
  if (CARRIER() == RW(0x9382) && RB(0x5959) != 0) return;
  {
    g = RW(0x9382);
    uint16_t d = f_0000_3328(RSW(0x53d6) - RSW(g + 2), RSW(0x53d8) - RSW(g + 4));
    f_0000_3328(RSW(0x53da), RSW(0x53dc));
    if (RW(0xa640) == 0) WW(0xa640, 1);
    if ((uint16_t)(d / RW(0xa640)) >= 3) return;
    g = RW(0x9382);
    if ((int8_t)abs8((uint8_t)(RB(g + 0x19) - RB(g + 1))) > 0x15) {
      WB(g + 0x18, 0x0f);
      return;
    }
    WB(g + 0x18, 0x0e);
    if (RB(g) == 0x0e) return;
    int16_t t = s16((RW(0xa640) << 4) - RW(0x5956));
    WB(0x5a16, 0);
    if (RW(0xa640) < 0x3c || t < 0x320) {
      WB(g + 0x18, RB(g));
      return;
    }
    if (t > 0x898 && msc_rand() < 0x2710) WB(0x5a16, 1);
  }
  return;
stay:
  WB(RW(0x9382) + 0x1a, 0);
  f_0000_2e66();
}

/* --- zone positions (0000:29a6 / 2b00) ----------------------------------- */
/* 0000:2b00 wander inside the zone box (only when the order is done). */
static void f_0000_2b00(unsigned p, int16_t xlo, int16_t xhi, int16_t ylo, int16_t yhi) {
  uint8_t sp = (uint8_t)(RB(p + 0x24) - 2);
  WB(p + 0x2d, sp < 2 ? 2 : sp);
  if (RB(p + 0x20) == 0) {
    unsigned mv = RB(p + 0x16);
    if (!(msc_rand() & 3)) mv = mv < 1;
    int16_t tx, ty;
    if (mv != 0) {
      tx = s16(rand_mod(s16(xhi - xlo)) + xlo);
      ty = s16(rand_mod(s16(yhi - ylo)) + ylo);
    } else {
      tx = RSW(p + 2);
      ty = RSW(p + 4);
    }
    WW(p + 0x0c, tx);
    WW(p + 0x0e, ty);
    f_0000_31be(p);
    WB(p + 0x1f, 6);
  }
  WB(p + 0x21, f_0dfe_af02(RSW(0x53d6) - RSW(p + 2), RSW(0x53d8) - RSW(p + 4)));
}

/* 0000:29a6 position box by slot and zone (DS:00c4.., 00ac..). */
static void f_0000_29a6(unsigned p) {
  unsigned b = 0xc4;
  if (RB(0xab1d) == TEAM()) b += 0x18;
  uint8_t s = RB(p + 0x1e);
  if (s > 6) s = (uint8_t)(s - 6);
  if (s >= 4) b += 0x0c;
  b += RB(0x9a61) * 4u;
  int16_t xa = RSW(b), xe = RSW(b + 2);
  if (TEAM() == 0) { int16_t t = s16(-xa); xa = s16(-xe); xe = t; }
  unsigned si = (unsigned)s << 2;
  int16_t yc = RSW(si + 0xac), y10 = RSW(si + 0xae);
  if (TEAM() == 0) { int16_t t = s16(-yc); yc = s16(-y10); y10 = t; }
  int16_t x = RSW(p + 2), y = RSW(p + 4);
  if (x < xa || x > xe || y < yc || y > y10) {
    int16_t cx = s16((xa + xe) / 2), cy = s16((yc + y10) / 2);
    f_0000_3328(cx - RSW(p + 2), cy - RSW(p + 4));
    if (RW(0xa640) >= 0xa0) {
      WB(p + 0x2d, RB(p + 0x24));
      WB(p + 0x1f, 6);
      WW(p + 0x0c, cx);
      WW(p + 0x0e, cy);
      WB(p + 0x21, f_0dfe_af02(RSW(0x53d6) - cx, RSW(0x53d8) - cy));
      return;
    }
  }
  f_0000_2b00(p, xa, xe, yc, y10);
}

/* --- plays (0000:4260..4ff8) --------------------------------------------- */
/* 0000:459e list the team's skaters (not the carrier) at DS:ba94, goalie at
 * +0c; ba44[index] = position in the list; clear the play steps +2a/+2b. */
static void f_0000_459e(void) {
  unsigned list = RW(0xba94);
  for (int k = 0; k < 7; k++) WW(list + 2 * k, 0);
  unsigned di = list, si = RW(0x9382);
  uint8_t cl = 0;
  for (int n = 6; n; n--, si += 0x2e) {
    WB(0xba44 + RB(si + 0x1e), 0);
    WB(si + 0x2b, 0);
    WB(si + 0x2a, 0);
    if (RB(si + 0x17) != 4 || RB(si + 0x27) & 0x0c || RB(si) == 0) continue;
    if (RB(si + 0x15) & 0x20) {
      WW(RW(0xba94) + 0x0c, si);
      WB(0xba44 + RB(si + 0x1e), 6);
    } else if (si != CARRIER()) {
      WW(di, si);
      WB(0xba44 + RB(si + 0x1e), cl);
      di += 2;
      cl++;
    }
  }
}

/* 0000:4644 pass/shot willingness by the CPU skill DS:08ef, the carrier,
 * the clock and the score: ad40 (pass), aa8a (shot) and their +-25% bands
 * a6a6/9a64, a8ce/9a76. */
static int16_t quarter(int16_t v) { return s16(v < 0 ? -(-v >> 2) : v >> 2); } /* cwd/abs/sar 2/neg */
static void f_0000_4644(void) {
  WW(0xad40, 0x80);
  WW(0xaa8a, 0x80);
  if (RB(0x08ef) == 0xff) { WW(0xad40, 0x64); WW(0xaa8a, 0x64); }
  else if (RB(0x08ef) == 1) { WW(0xad40, 0x8c); WW(0xaa8a, 0x8c); }
  if (CARRIER() != 0) {
    unsigned c = CARRIER();
    if (RB(0x10e2 + RB(c + 0x22)) == 2) WW(0xad40, 0xff);
    unsigned f = RB(c + 0x23) + (RB(c + 0x1d) ? 0x14u : 0u);
    if (RB(0x595f + f) > 0x78) WW(0xad40, 0xff);
  }
  if (RB(0x591e + RB(0xab1d)) != 0) WW(0xaa8a, 0xff);
  if (RSW(0x8fb6) < 0x0a) WW(0xaa8a, 0xff);
  unsigned t = TEAM();
  uint16_t diff = (uint16_t)(RB(0x5912 + t) - RB(0x5912 + (t < 1)));
  if (diff >= 3) {
    WW(0xad40, RSW(0xad40) + quarter(RSW(0xad40)));
    WW(0xaa8a, RSW(0xaa8a) - quarter(RSW(0xaa8a)));
  }
  if (RSW(0xad40) < 0) WW(0xad40, 0);
  if (RSW(0xad40) > 0xff) WW(0xad40, 0xff);
  if (RSW(0xaa8a) < 0) WW(0xaa8a, 0);
  if (RSW(0xaa8a) > 0xff) WW(0xaa8a, 0xff);
  int16_t q = quarter(RSW(0xad40)), v = s16(q + RSW(0xad40));
  if (v > 0xff) v = 0xff;
  WW(0xa6a6, v);
  v = s16(RSW(0xad40) - q);
  if (v < 0) v = 0;
  WW(0x9a64, v);
  q = quarter(RSW(0xaa8a));
  v = s16(q + RSW(0xaa8a));
  if (v > 0xff) v = 0xff;
  WW(0xa8ce, v);
  v = s16(RSW(0xaa8a) - q);
  if (v < 0) v = 0;
  WW(0x9a76, v);
}

/* 0000:47e4 1 if no opponent skater is within +-0x14 of the attack heading
 * from the carrier. */
static bool f_0000_47e4(void) {
  unsigned si = RW(0xa8b6);
  for (int k = 0; k < 6; k++, si += 0x2e) {
    if (RB(si) == 0 || RB(si + 0x15) & 0x20 || RB(si + 0x27) & 0x0c) continue;
    unsigned c = CARRIER();
    uint8_t a = f_0dfe_af02(RSW(si + 2) - RSW(c + 2), RSW(si + 4) - RSW(c + 4));
    if (abs8((uint8_t)(RB(0x9a6c) - a)) < 0x14) return false;
  }
  return true;
}

/* 0000:4260 choose a play -> DS:bd44 and 9a6a[team]. */
static void f_0000_4260(void) {
  f_0000_459e();
  WB(0xbd44, 0);
  if (TEAM() == RB(0xbab0)) {
    f_0000_4644();
    if (RB(0x53f7) != 0xff) {
      WW(0x9a4e, CARRIER());
      WB(0x5a14, 0);
    } else {
      WW(0x9a4e, 0);
    }
    WW(0xaab0, 0);
    if (RW(0x9a4e) == 0 || RSB(RW(0x9a4e) + 0x17) < 4) goto done;
    if (RSW(0x8fc0) > 0x960 && !(RB(CARRIER() + 0x15) & 0x20)) { WB(0xbd44, 1); goto done; }
    if (RSW(0x8fc0) > 0x386) { WB(0xbd44, 2); goto done; }
    unsigned si = TEAM();
    if (RSB(0x08f4 + si) < 0 && RB(0x9355) == 3 && RB(0x591e + si) == 0 && RSW(0x8fc0) < 0) {
      int16_t d = s16(RB(0x5912 + (si < 1)) - RB(0x5912 + si));
      if (d == 1 || d == 2) {
        bool pull = RB(0x08f1) < 5 ? RSW(0x8fb6) < 0x1e : RSW(0x8fb6) < 0x3c;
        if (pull) match_sim_ai_598c(TEAM());
      }
    }
    if (RB(0x9a61) != 1) goto done;
    if (RB(RW(0x9a4e) + 0x22) > 3) { WB(0xbd44, 8); goto done; }
    if (f_0000_47e4()) { WB(0xbd44, 7); goto done; }
    si = TEAM();
    if (RB(0x591e + si) == 0 && RSW(0x8fb6) >= 0x0a) match_sim_ai_58f4(si);
    if ((msc_rand() & 1) == 0) WB(0xa63c, 1);
    int v = (msc_rand() & 0x0f) + 3;
    if (v < 7) WB(0xbd44, v);
    goto done;
  }
  /* defending */
  if (RSW(0x8fc0) >= 0 || RB(0x53f7) == 0xff) goto done;
  WB(0xbd44, 9);
  WW(0x9392, 0);
  WW(0xbaf0, 0);
  {
    unsigned cnt = 0;
    uint8_t besta = 0;
    for (int si = 0x0a; si >= 0 && cnt < 2; si -= 2) {
      unsigned e = RW(RW(0xba94) + (unsigned)si);
      if (e == 0) continue;
      unsigned c = CARRIER();
      uint8_t a = abs8((uint8_t)(f_0dfe_af02(RSW(e + 2) - RSW(c + 2), RSW(e + 4) - RSW(c + 4)) - RB(0xad20)));
      if (RW(0x9392) != 0 && besta < a) a = 0x7f;
      if (a < 0x3c) {
        WW(0x9392, e);
        besta = a;
      }
      cnt++;
    }
    uint16_t bestd = 0x7fff;
    for (unsigned si = 0; si < 0x0c; si += 2) {
      unsigned e = RW(RW(0xba94) + si);
      if (e == 0 || e == RW(0x9392)) continue;
      unsigned c = CARRIER();
      f_0000_3328(RSW(e + 2) - RSW(c + 2), RSW(e + 4) - RSW(c + 4));
      if (bestd > RW(0xa640)) {
        WW(0xbaf0, e);
        bestd = RW(0xa640);
      }
    }
  }
done:
  WB(0x9a6a + TEAM(), RB(0xbd44));
}

/* 0000:44d6 is the current play still valid? Otherwise choose a new one. */
static void f_0000_44d6(void) {
  bool re = false;
  if (RSB(0xbd44) < 0 || RB(0x595a) != 0) re = true;
  else switch (RB(0xbd44)) {        /* jump table 0000:457c */
  case 1:
    re = !(RSW(0x8fc0) >= 0x370 && RW(0x9a4e) == CARRIER());
    break;
  case 2:
    re = RB(0x9a61) != 2;
    break;
  case 3: case 4: case 5: case 8:
    re = !(CARRIER() == RW(0x9a4e) && RB(0x9a61) == 1 && RB(0x5a14) == 0);
    break;
  case 6:
    if (RW(0xaab0) == 0) re = true;
    else if (RB(RW(0xaab0) + 0x2a) != 3) re = false;
    else re = RB(RW(0xaab0) + 0x2b) != 0;
    break;
  case 7:
    re = !(RB(0x9a61) == 1 && f_0000_47e4());
    break;
  case 9:
    re = !(RB(0x9a61) != 2 && RB(0x5a18) == 0 && RB(0x53f7) != 0xff);
    break;
  default:                          /* 0 and > 9 */
    re = true;
    break;
  }
  if (re) f_0000_4260();
}

/* 0000:4858 play step of a skater without the puck (table 0000:4c60).
 * Returns 1 if the play gave it an order. */
static bool f_0000_4858(unsigned p) {
  uint8_t ord = RB(0xba44 + RB(p + 0x1e));
  uint8_t st = RB(p + 0x2a);
  if (RB(p + 0x2b)) WB(p + 0x2b, RB(p + 0x2b) - 1);
  int16_t x = RSW(p + 2), y = RSW(p + 4);
  int16_t mx = TEAM() == 0 ? s16(-x) : x;        /* bp-a */
  bool res = false;
  uint8_t spd;
  int16_t cx;
  switch (RB(0xbd44)) {
  case 1:
    if (st == 0) {
      int16_t tx = RSW(0x138 + 2u * ord);
      WW(p + 0x0c, TEAM() != 0 ? tx : s16(-tx));
      WW(p + 0x0e, RW(0x142 + 2u * ord));
      f_0000_31be(p);
      WB(p + 0x1f, 6);
      WB(p + 0x21, RB(0x9a6c));
      if (f_0000_3328(RSW(p + 0x0c) - x, RSW(p + 0x0e) - y) < 0xa0) {
        st = 1;
        WB(p + 0x2a, 1);
      }
    }
    if (st == 1 && RB(CARRIER() + 0x2a) > 1) {
      st = 2;
      WB(p + 0x2a, 2);
    }
    if (st != 2) return true;
    WB(p + 0x1f, 7);
    WB(p + 0x21, RB(0x9a6c));
    goto follow;
  case 2:
    if (st == 0) {
      if (RB(0x53f7) != 0xff && !(RB(CARRIER() + 0x15) & 0x20)) {
        st = 1;
        WB(p + 0x2a, 1);
      } else if (RB(p + 0x22) == 5 || RW(RW(0xba94) + 2u * RB(p + 0x22) + 2) == 0) {
        WW(p + 0x0c, TEAM() != 0 ? 0x910 : s16(0xf6f0));
        WW(p + 0x0e, 0);
        WB(p + 0x1f, 6);
        WB(p + 0x21, y < 0 ? 0x40 : 0xc0);
        WB(p + 0x2d, RB(p + 0x24));
        res = true;
      }
    }
    if (st != 1 || !(mx > 0x1e0)) return res;
    WB(p + 0x1f, 7);
    WB(p + 0x21, RB(0x9a6c));
    goto follow;
  case 3: case 4:
    if (st == 0) {
      st = 1;
      WB(p + 0x2a, 1);
    }
    if (st != 1 || !(mx > -0x140) || RB(0xba44 + RB(p + 0x1e)) >= 2) return res;
    /* fall through to 4b02 */
  case 7:
    WB(p + 0x1f, 7);
    WB(p + 0x21, RB(0x9a6c));
    WB(p + 0x2d, RB(p + 0x24));
    return true;
  case 5:
    if (st != 2) return false;
    {
      unsigned c = CARRIER();
      int16_t tx = s16(TEAM() != 0 ? RSW(c + 2) - 0xf0 : RSW(c + 2) + 0xf0);
      WB(p + 0x21, f_0dfe_af02(tx - x, RSW(c + 4) - y));
      WB(p + 0x1f, 7);
    }
    return true;
  case 6:
    if (st != 3 || RW(0x9a4c) == 0) return false;
    WB(p + 0x1f, 0x0b);
    WB(p + 0x1b, RB(RW(0x9a4c) + 0x1e));
    return true;
  case 9:
    if (p == RW(0x9392)) {                       /* block the passing lane */
      cx = TEAM() != 0 ? 0x386 : s16(0xfc7a);
      cx = s16(cx + (RSW(0x53d6) - cx) / 2);
      WW(p + 0x0c, cx);
      WW(p + 0x0e, RW(0x53d8));
      f_0000_31be(p);
      int16_t dx = s16(RSW(p + 0x0c) - RSW(p + 2)), dy = s16(RSW(p + 0x0e) - RSW(p + 4));
      if (f_0000_3328(dx, dy) < 0x190) {
        unsigned c = CARRIER();
        WB(p + 0x21, RB(c + 1));
        uint8_t a = (uint8_t)(RB(c + 0x16) - 1);
        WB(p + 0x2d, a < 1 ? 1 : a);
      } else {
        WB(p + 0x2d, RB(p + 0x24));
        WB(p + 0x21, f_0dfe_af02(dx, dy));
      }
      WB(p + 0x1f, 7);
      if (abs8((uint8_t)(RB(p + 0x21) - RB(0xad20))) < 0x20) orb(p + 0x15, 4);
      else andb(p + 0x15, 0xfb);
      return true;
    }
    if (p == RW(0xbaf0)) {                       /* chase the carrier */
      WB(p + 0x1f, 3);
      return true;
    }
    return false;
  default:                                       /* 0, 8 and > 9 */
    return false;
  }
follow:                                          /* 4972: keep level with the carrier */
  if (CARRIER() == 0) return true;
  {
    int16_t cxp = RSW(CARRIER() + 2);
    if (TEAM() == 0) cxp = s16(-cxp);
    cxp = s16(cxp + RSW(0x14c + 2u * RB(p + 0x22)));
    spd = RB(p + 0x2d);
    if (s16(cxp + 0xa0) > mx) spd++;
    else if (s16(cxp - 0xa0) < mx) spd--;
    if ((int8_t)spd < 1) spd = 1;
    if (RB(p + 0x24) < spd) spd = RB(p + 0x24);
    WB(p + 0x2d, spd);
  }
  return true;
}

/* 0000:4c7e play step of the CPU carrier (table 0000:4fdc). Returns 1 if it
 * gave the carrier an order. */
static bool f_0000_4c7e(void) {
  unsigned c = CARRIER();
  uint8_t st = RB(c + 0x2a);
  if (RB(c + 0x2b)) WB(c + 0x2b, RB(c + 0x2b) - 1);
  int16_t y = RSW(c + 4), ay = absw(y);
  int16_t mx = RSW(c + 2);
  if (TEAM() == 0) mx = s16(-mx);
  WB(c + 0x2d, RB(c + 0x24));
  bool res = false;
  switch (RB(0xbd44)) {
  case 1:                                        /* carry it behind the net */
    if (st == 0) {
      if (mx > 0xaa0 && ay < 0xa0) {
        st = 1;
        WB(c + 0x2a, 1);
      } else {
        WW(c + 0x0c, TEAM() != 0 ? 0xb90 : s16(0xf470));
        WW(c + 0x0e, 0);
        WB(c + 0x1f, 6);
        WB(c + 0x21, y > 0 ? 0xc0 : 0x40);
      }
    }
    if (st == 1) {
      WB(c + 0x19, RB(0x9a6c));
      for (unsigned si = 0;;) {
        unsigned e = RW(RW(0xba94) + si);
        if (e != 0 && RB(e + 0x2a) != 1) break;
        st = 2;
        WB(c + 0x2a, 2);
        if (msc_rand() & 1) WB(c + 1, RB(c + 1) + 1);
        else WB(c + 1, RB(c + 1) - 1);
        si += 2;
        if (si >= 4) break;
      }
    }
    if (st == 2) WB(c + 0x1f, 4);
    return true;
  case 2:
    if (st == 0) {
      st = 1;
      WB(c + 0x2a, 1);
    }
    if (mx > 0x1e0) {
      WB(c + 0x1f, 7);
      WB(c + 0x21, RB(0x9a6c));
    }
    return true;
  case 7:
    WB(c + 0x1f, 7);
    WB(c + 0x21, RB(0x9a6c));
    return true;
  case 4:
    if (st == 0) WW(0xad40, RW(0xa6a6));
    return f_0000_7cb2(f_0000_7e12);
  case 3:
    if (st == 0) {
      st = 1;
      WB(c + 0x2a, 1);
    }
    return f_0000_7cb2(f_0000_7e12);
  case 5:                                        /* give-and-go */
    if (st == 0) {
      uint16_t cx = 0x7fff;
      unsigned dx = 0;
      unsigned list = RW(0xba94);
      for (unsigned di = 0; di < 2; di++) {
        unsigned e = RW(list + 2 * di);
        if (e != 0 && RW(0x9430 + 2u * RB(e + 0x22)) < cx) {
          cx = RW(0x9430 + 2u * RB(e + 0x22));
          dx = di;
        }
      }
      if (cx > 0xa0 && cx < 0x780) {
        unsigned m = RW(RW(0xba94) + 2 * dx);
        WW(0xaab0, m);
        WB(m + 0x2a, 2);
        WW(0xaaae, RSW(c + 4) - RSW(m + 4));
        WB(c + 0x1f, 7);
        WB(c + 0x21, RB(0x9a6c));
        uint16_t d = (uint16_t)(RB(0x9a6c) - RB(0xa636 + RB(m + 0x22)));
        if (d >= 0x80) WB(c + 0x21, RB(c + 0x21) + 0x20);
        else WB(c + 0x21, RB(c + 0x21) - 0x20);
      } else {
        WB(c + 0x1f, 7);
        WB(c + 0x21, RB(0x9a6c));
      }
      WB(c + 0x2a, 1);
      return true;
    }
    if (st == 1 && RW(0xaab0) != 0) {
      WB(c + 0x1f, 7);
      res = true;
      int16_t d = s16(RSW(c + 4) - RSW(RW(0xaab0) + 4));
      bool crossed = d < 0 ? RSW(0xaaae) >= 0 : RSW(0xaaae) < 0;
      if (crossed && f_0000_7cb2(f_0000_7d9e)) {
        uint16_t best = 0x7fff;
        WW(0x9a4c, 0);
        for (unsigned di = 0; di < RB(0xbd45); di++) {
          if (RW(0xa8b8 + 2 * di) < best) {
            best = RW(0xa8b8 + 2 * di);
            WW(0x9a4c, (uint16_t)(0x2e * RB(0xbd1e + di)) + RW(0xa8b6));
          }
        }
        if (best < 0x780) {
          st = 3;
          WB(c + 0x2a, 3);
          WB(c + 0x2b, 0x0a);
          WW(0xaab0, c);
          WB(0xbd44, 6);
          WB(0x9a6a + TEAM(), 6);
        }
      }
    }
    if (st == 2) {
      WB(c + 0x1f, 7);
      WB(c + 0x21, RB(0x9a6c));
      res = true;
    }
    if (mx > 0x280) {
      WB(c + 0x1f, 7);
      WB(c + 0x21, RB(0x9a6c));
    }
    return res;
  case 8:
    WW(0xad40, RW(0xa6a6));
    WB(c + 0x1f, 7);
    WB(c + 0x21, RB(0x9a6c));
    f_0000_7cb2(f_0000_7de0);
    return true;
  default:                                       /* 0, 6 and > 8 */
    return false;
  }
}

/* --- attack / defence (0000:27c0..2df1) ------------------------------------ */
/* 0000:2936 play step or zone position for the CPU skaters with order 1. */
static void f_0000_2936(void) {
  unsigned idx = 0, si = RW(0x9382);
  if (RB(0x591e + TEAM()) == 0) { idx = 1; si += 0x2e; }
  for (; idx < 6; idx++, si += 0x2e)
    if (RB(si + 0x17) == 4 && !(RB(si + 0x27) & 0x0c) && RB(si + 0x1f) == 1)
      if (!f_0000_4858(si)) f_0000_29a6(si);
}

/* 0000:2c28 the CPU carrier without a play order: pass, dump, shoot, skate. */
static void f_0000_2c28(void) {
  unsigned c = CARRIER();
  WB(c + 0x2d, RB(c + 0x24));
  if (RB(0x53f9) == 1) {
    WB(CARRIER() + 0x1f, 5);
    return;
  }
  if ((f_0000_79ae() || RB(0x5a15) != 0) && RW(0xa63e) < 0x2710) {
    c = CARRIER();
    WB(c + 0x1f, 8);
    WB(c + 0x21, RB(0xbab6));
    return;
  }
  if (RB(0xa63c) != 0) {                         /* dump it into a corner */
    int16_t tx = TEAM() != 0 ? s16(0xf440) : 0xbc0;
    int16_t ty = (msc_rand() & 1) ? 0x500 : s16(0xfb00);
    c = CARRIER();
    WB(c + 0x1f, 8);
    uint8_t a = f_0dfe_af02(tx - RSW(c + 2), ty - RSW(c + 4));
    WB(CARRIER() + 0x21, (a >> 1) | 0x80);
    return;
  }
  if (RSW(0x8fc0) > 0x380) {                      /* own end */
    c = CARRIER();
    if (RB(c + 0x22) >= 4 && RSW(0x8fc0) > 0x6e0 && (uint8_t)(RB(c + 1) - RB(0xad20) + 0x20) < 0x40)
      WB(c + 0x1f, 9);
    WB(c + 0x1f, 4);
    return;
  }
  if (RSW(0x8fc0) > -0x320) {                     /* neutral zone: skate up ice */
    c = CARRIER();
    WB(c + 0x1f, 7);
    WB(c + 0x21, RB(0x9a6c));
    WW(c + 0x0c, TEAM() != 0 ? s16(0xfab0) : 0x550);
    WW(c + 0x0e, RW(0x53d8));
    if (RB(c + 0x22) == 1) {
      WB(c + 0x1f, 6);
      WW(c + 0x0e, 0);
    } else if (RB(c + 0x22) == 2) {
      WB(c + 0x1f, 6);
      WW(c + 0x0e, TEAM() != 0 ? 0x400 : s16(0xfc00));
    } else if (RB(c + 0x22) == 3) {
      WB(c + 0x1f, 6);
      WW(c + 0x0e, TEAM() != 0 ? s16(0xfc00) : 0x400);
    }
    f_0000_31be(CARRIER());
    return;
  }
  {                                              /* attacking zone */
    bool passed = false;
    uint8_t b = 0xff;
    uint16_t r = f_0000_7cf4(f_0000_7fd6, &b);
    c = CARRIER();
    if (RB(c + 0x1e) != b && (r >> 3) < RW(0xad40)) {
      uint16_t d1 = f_0000_7ede(c);
      uint16_t d2 = f_0000_7ede(player_rec(b));
      if ((uint16_t)(d2 + 0xc8) < d1) {
        f_0000_4016(b, 1);
        passed = true;
      }
    }
    if (!passed) WB(CARRIER() + 0x1f, 5);
  }
}

/* 0000:2bbc attack (team in possession). */
static void f_0000_2bbc(void) {
  if (RB(0x53f7) != 0xff) {
    unsigned c = CARRIER();
    if (!(RB(c + 0x15) & 0x20) && RB(c + 0x17) == 4) {
      unsigned si = TEAM();
      uint8_t a = RB(c);
      if (RB(0x595b + si) != 0 && a != 0x0b && a != 0x0c) {   /* a human called for the pass */
        WB(c + 0x1f, 8);
        WB(c + 0x21, RB(0x595b + si) & 0x7f);
        WB(0x9a6a + si, 0);
      } else {
        f_0000_7e54();
        if (RB(CARRIER() + 0x20) != 0x0a && !f_0000_4c7e()) f_0000_2c28();
      }
    }
  }
  f_0000_2936();
}

/* 0000:27c0 defence: the two skaters nearest to where the puck is going chase it. */
static void f_0000_27c0(void) {
  int16_t px = s16((RW(0x53d6) + RW(0x53da)) << 2);
  int16_t py = s16((RW(0x53d8) + RW(0x53dc)) << 2);
  uint16_t best = 0xffff, second = 0xffff;
  unsigned bestp = 0, secp = 0;
  unsigned idx = 0, si = RW(0x9382);
  if (RB(0x591e + TEAM()) == 0) { idx = 1; si += 0x2e; }
  for (; idx < 6; idx++, si += 0x2e) {
    if (RB(si + 0x17) != 4 || RB(si + 0x27) & 0x0c) continue;
    uint16_t di;
    if (si == RW(0x58f0)) di = 0;
    else {
      uint16_t d = f_0000_3328(RSW(si + 2) - px, RSW(si + 4) - py);
      uint8_t q = RB(0xa6 + RB(si + 0x22));
      di = (uint16_t)(d / (q ? q : 1));
    }
    if (di < best) {
      second = best;
      secp = bestp;
      best = di;
      bestp = si;
    } else if (di < second) {
      second = di;
      secp = si;
    }
  }
  if (RB(0xbac6)) WB(0xbac6, RB(0xbac6) - 1);
  if (RB(0xbac6) == 0) {
    WB(0xbac6, 3);
    WB(0x9a79, RB(0x9a79) ? 0 : 1);
  }
  if (RB(0x53f7) == 0xff) { WB(0x9a79, 1); WB(0xbac6, 5); }
  if (RW(0x594e) > 0xf0) { WB(0x9a79, 1); WB(0xbac6, 5); }
  if (bestp != 0 && RB(0x9a79) != 0) {
    WB(bestp + 0x1f, 3);
    if (secp != 0) {
      int16_t v = s16(f_0000_3328(RSW(0x53da), RSW(0x53dc)));
      if (best > 0x1f4 || v < 0x28) WB(secp + 0x1f, 3);
    }
  }
  f_0000_2936();
}

/* 0000:275c reset the orders of the CPU skaters at a replan. */
static void f_0000_275c(void) {
  unsigned p = RW(0x9382);
  for (int n = 6; n; n--, p += 0x2e) {
    andb(p + 0x27, 0x9f);
    if (RB(p + 0x27) & 0x0c || RB(p + 0x15) & 0x80) continue;
    if (RB(0x595a)) WB(p + 0x20, 0);
    if (RB(p + 0x17) == 4 && !(RB(p + 0x27) & 0x0c)) {
      WB(p + 0x1f, RB(p + 0x20) == 0x0a ? 0 : 1);
      orb(p + 0x15, 1);
    }
  }
}

/* 0000:25da team_ai_update(team) */
void f_0000_25da(unsigned team) {
  if (RB(0xbaa8) == 0) f_0dfe_5b54();            /* normally done by match_load_assets 5b74 */
  WB(0x9a53, 0);
  WW(0xad2a, absw(RSW(0x53da)));
  WW(0xad38, absw(RSW(0x53dc)));
  if (RW(0xad2a) > RW(0xad38)) WW(0xadd4, (RW(0xad38) >> 1) + RW(0xad2a));
  else WW(0xadd4, (RW(0xad2a) >> 1) + RW(0xad38));
  WB(0xa63c, 0);
  WB(0x934e, team);
  if (team == 0) {
    WB(0x9428, 0);
    WW(0x9382, DS_PLAYERS);
    WW(0xa8b6, 0x5511);
    WW(0x939a, 0x9a86);
    WW(0x8fc0, -RSW(0x53d6));
    WW(0x9348, -RSW(0x53d8));
    WB(0x9a6c, 0);
    WB(0xbd44, RB(0x9a6a));
    WW(0xba94, 0xad98);
  } else {
    WB(0x9428, 6);
    WW(0x9382, 0x5511);
    WW(0xa8b6, DS_PLAYERS);
    WW(0x939a, 0xa62e);
    WW(0x8fc0, RW(0x53d6));
    WW(0x9348, RW(0x53d8));
    WB(0x9a6c, 0x80);
    WB(0xbd44, RB(0x9a6b));
    WW(0xba94, 0xada6);
  }
  WB(0xad20, RB(0x9a6c) + 0x80);
  if (RSW(0x8fc0) < -0x380) WB(0x9a61, 0);
  else if (RSW(0x8fc0) < 0x380) WB(0x9a61, 1);
  else WB(0x9a61, 2);
  {
    int8_t o = RSB(DS_PUCK_OWNER), f = RSB(0x9428);
    if (!(f > o) && !((int8_t)(f + 5) < o)) f_0000_794c();   /* we have the puck */
  }
  if (TEAM() == RB(0xbab0)) {
    WB(0xab1d, TEAM() < 1);
    f_0000_2ecc();
  } else {
    WB(0xab1d, TEAM());
    f_0000_2fc6();
  }
  if (PHASE() == 4) {
    unsigned t = TEAM();
    bool re = RB(0x595b + t) != 0 || RB(0x5a18) != 0 || RB(0x595a) != 0;
    if (!re) {
      unsigned bx = RW(0x939a);
      uint16_t ax = RW(bx + 6);
      WW(bx + 6, ax - 1);
      re = ax == 0;
    }
    if (re) {
      int cx = (msc_rand() & 7) - RSB(0x08ef) * 2 + 4;
      WW(RW(0x939a) + 6, cx);
      f_0000_275c();
      f_0000_44d6();
      if (TEAM() == RB(0xbab0)) f_0000_2bbc();
      else f_0000_27c0();
    }
  }
  f_0000_3364();
}

/* --- player orders (0000:3364, table 0000:365c) ---------------------------- */
/* 0000:3262 skate toward (tx, ty); distance -> DS:a640. */
static void f_0000_3262(unsigned p, int tx, int ty) {
  int16_t dx = s16(tx - RSW(p + 2)), dy = s16(ty - RSW(p + 4));
  uint8_t a = f_0dfe_af02(dx, dy);
  WB(p + 0x18, 1);
  WB(p + 0x19, a);
  orb(p + 0x15, 0x0a);
  andb(p + 0x15, 0xfb);
  f_0000_3328(dx, dy);
}

/* 0000:36bc stay onside (and out of the nets, a580). 1 if it steered. */
static bool f_0000_36bc(unsigned p) {
  bool res = false;
  andb(p + 0x15, 0xef);
  if (RB(0x08f0) == 0 && PHASE() == 4) {
    if (RB(0x9a61) != 0 && RB(p + 0x1e) != RB(0x53f7)) {
      int16_t m = TEAM() != 0 ? s16(-RSW(p + 2)) : RSW(p + 2);
      if (m > 0x386) {
        WB(p + 0x19, RB(0xad20));
        res = true;
      } else if (abs8((uint8_t)(RB(p + 0x19) - RB(0xad20))) >= 0x3c) {
        m = s16(f_0dfe_af2c(RB(p + 1)) * 2 + RSW(p + 2));
        if (TEAM() != 0) m = s16(-m);
        if (m > 0x386 && TEAM() == RB(0xbab0)) {
          andb(p + 0x15, 0xf7);
          orb(p + 0x15, 0x10);
          return true;
        }
      }
    } else if (RB(0x9a61) == 1 && RB(p + 0x1e) == RB(0x53f7) && RB(0x9a50) != 0) {
      int16_t m = s16(RSW(p + 6) * 4 + RSW(p + 2));
      if (TEAM() != 0) m = s16(-m);
      if (m > 0x296) {
        WB(p + 0x19, RB(0x9a6c) + 0x40);
        res = true;
      }
    }
  }
  if (f_0000_a580(p) || res) {
    res = true;
    WB(p + 0x18, 1);
    orb(p + 0x15, 0x18);
  }
  return res;
}

/* 0000:3830 order 2 set-up: drift around (toward the referee / DS:ad8e). */
void f_0000_3830(unsigned p) {
  WB(p + 0x18, 1);
  orb(p + 0x15, 8);
  andb(p + 0x15, 0xfb);
  WB(p + 0x28, (msc_rand() & 7) + 5);
  WB(p + 0x21, RB(p + 0x21) + (uint8_t)((msc_rand() & 0x7f) - 0x40));
  if (PHASE() == 8 || PHASE() == 9) {
    uint8_t a = f_0dfe_af02(RSW(0xad8e) - RSW(p + 2), RSW(0xadd6) - RSW(p + 4));
    int8_t d = (int8_t)(RB(p + 0x21) - a);
    if (d < -10) WB(p + 0x21, RB(p + 0x21) - 10);
    else if (d > 10) WB(p + 0x21, RB(p + 0x21) + 10);
  }
  {
    uint8_t a = f_0dfe_af02(RSW(0x5627) - RSW(p + 2), RSW(0x5629) - RSW(p + 4));
    int8_t d = (int8_t)(RB(p + 0x21) - a);
    if (d < -10) WB(p + 0x21, RB(p + 0x21) - 10);
    else if (d > 10) WB(p + 0x21, RB(p + 0x21) + 10);
  }
  if (absw(RSW(p + 4)) > 0x370) WB(p + 0x21, RSW(p + 4) > 0 ? 0xc0 : 0x40);
  if (absw(RSW(p + 2)) > 0x9e0) WB(p + 0x21, RSW(p + 2) > 0 ? 0x80 : 0);
}

/* 0000:37d6 order 2: skate on heading +21, re-randomised now and then. */
static void f_0000_37d6(unsigned p) {
  WB(p + 0x18, 1);
  WB(p + 0x19, RB(p + 0x21));
  orb(p + 0x15, 8);
  uint8_t sp = (uint8_t)(RB(p + 0x24) - 2);
  WB(p + 0x2d, sp < 2 ? 2 : sp);
  if (!(msc_rand() & 0x3f) || absw(RSW(p + 4)) > 0x320 || absw(RSW(p + 2)) > 0x9e0) f_0000_3830(p);
}

/* 0000:3926 order 6: go to the target +0c/+0e (around the nets), then face +21. */
static void f_0000_3926(unsigned p) {
  WW(0xa640, 0xffff);
  uint8_t q = (uint8_t)((uint8_t)(RB(p + 0x21) + 0x20) >> 6);
  uint8_t rf = (uint8_t)(RB(p + 1) - (uint8_t)(q << 6));
  int16_t c, d10, a, e, b4, b6;
  int16_t x = RSW(p + 2), y = RSW(p + 4), tx = RSW(p + 0x0c), ty = RSW(p + 0x0e);
  switch (q) {                                   /* rotate into quadrant 0 */
  case 0: c = x; d10 = y; a = tx; e = ty; b4 = 0x970; b6 = 0x320; break;
  case 1: c = y; d10 = s16(-x); a = ty; e = s16(-tx); b4 = 0x320; b6 = 0x970; break;
  case 2: c = s16(-x); d10 = s16(-y); a = s16(-tx); e = s16(-ty); b4 = 0x970; b6 = 0x320; break;
  default: c = s16(-y); d10 = x; a = s16(-ty); e = tx; b4 = 0x320; b6 = 0x970; break;
  }
  int16_t b16 = (rf < 0x40 || rf > 0xc0) ? s16(a + 0x20) : s16(a - 0x1c0);
  if (b16 < s16(-b4)) b16 = s16(-b4);
  WB(p + 0x18, 1);
  orb(p + 0x15, 0x0a);
  andb(p + 0x15, 0xfb);
  int16_t b14 = s16(e - d10), b8 = absw(b14);
  if (c > b16) {
    WB(p + 0x19, 0x80);
    if (b8 > 0x280) WB(p + 0x19, b14 < 0 ? 0xc0 : 0x40);
    else if (b8 < 0x180) {
      WB(p + 0x19, b14 >= 0 ? 0xc0 : 0x40);
      if (e > b6) WB(p + 0x19, 0xc0);
      if (s16(-b6) > e) WB(p + 0x19, 0x40);
    }
  } else if (b8 > 0xa0) {
    WB(p + 0x19, b14 >= 0 ? 0x40 : 0xc0);
  } else {
    int16_t b12 = s16(a - c);
    WB(p + 0x19, f_0dfe_af02(b12, b14));
    WW(0xa640, f_0000_3328(b12, b14));
    if (RW(0xa640) < 0x20) {                     /* arrived */
      WB(p + 0x18, 3);
      andb(p + 0x15, 0xf7);
      WB(p + 0x19, 0);
      if (RB(p + 0x16) == 0) {
        WB(p + 0x20, 0);
        WB(p + 1, RB(p + 0x21));
      }
    } else if (RW(0xa640) < 0x100 && RB(p + 0x16) > 1) {
      andb(p + 0x15, 0xf7);
      WB(p + 0x18, 3);
    }
  }
  WB(p + 0x19, RB(p + 0x19) + (uint8_t)(q << 6));
  if (PHASE() == 1) f_0000_a580(p);
}

/* 0000:3b3c order 3: chase the puck (or the pass target DS:58ec), check the carrier. */
static void f_0000_3b3c(unsigned p) {
  int16_t tx, ty;
  if (p == RW(0x58f0)) {
    uint16_t d = f_0000_3328(RSW(p + 2) - RSW(0x53d6), RSW(p + 4) - RSW(0x53d8));
    if (d > RW(0x58f2) || (int16_t)d < 0xa0) {
      tx = RSW(0x53d6);
      ty = RSW(0x53d8);
      WW(0x58f0, 0);
      WB(0x5a14, 1);
      WB(0xbab0, 0xff);
    } else {
      tx = RSW(0x58ec);
      ty = RSW(0x58ee);
    }
    WW(0x58f2, d);
  } else {
    tx = RSW(0x53d6);
    ty = RSW(0x53d8);
  }
  WB(p + 0x18, 1);
  WB(p + 0x2d, RB(p + 0x24));
  orb(p + 0x15, 8);
  orb(p + 0x27, 0x20);
  andb(p + 0x15, 0xfd);
  WW(p + 0x0c, tx);
  WW(p + 0x0e, ty);
  f_0000_31be(p);
  int16_t dx = s16(RSW(0x53d6) - RSW(p + 2));
  if (RB(p + 0x15) & 0x10) {
    f_0000_3262(p, tx, ty);
    return;
  }
  if (absw(dx) > 0xf0) {
    WB(p + 0x19, dx > 0 ? 0 : 0x80);
    andb(p + 0x15, 0xfb);
    return;
  }
  if (RB(p + 0x14) & 3) return;
  f_0000_3262(p, tx, ty);
  uint8_t a = f_0dfe_af02(RSW(p + 6) * 2 - RSW(p + 2) + tx, RSW(p + 8) * 2 - RSW(p + 4) + ty);
  a = (uint8_t)(a - RB(p + 0x19));
  if (a > 0x40 && a < 0xc0) {
    andb(p + 0x15, 0xf7);
    if (!(RB(p + 0x15) & 4)) WB(p + 0x18, 4);
  }
  if (RW(0xa640) >= 0xf0 || RB(0x53f7) == 0xff) return;
  uint8_t r;
  unsigned c = CARRIER();
  if ((RB(c + 0x16) == 0 && RB(c) == 3) || RW(0x594e) > 0xf0) {
    r = 0;
    orb(p + 0x27, 0x40);
  } else if (RB(0x08f0) == 2) r = (uint8_t)(msc_rand() & 7);
  else r = (uint8_t)(msc_rand() & 0x0f);
  if (absw(tx) > 0x960 && absw(ty) > 0x280) r = (uint8_t)(r - 3);
  if (r > 0x80) r = 0;
  if (r < 3) WB(p + 0x18, 9);
  else if (r < 6) WB(p + 0x18, 8);
}

/* 0000:3f1c shoot when facing the goal (wind-up power DS:5992). */
static void f_0000_3f1c(unsigned p) {
  if (RB(p + 0x1e) != RB(0x53f7)) return;
  uint8_t h = TEAM() != 0 ? 0x80 : 0;
  WB(p + 0x19, h);
  uint8_t d = (uint8_t)(h - RB(p + 1));
  if (d >= 0x80) d = (uint8_t)-d;
  if (d > 0x40) {
    WB(p + 0x18, 1);
    orb(p + 0x15, 0x0a);
    WB(p + 0x2d, RB(p + 0x24));
  } else {
    andb(p + 0x15, 0xf7);
    WB(p + 0x18, 0x0b);
    WB(p + 0x1b, 0x40);
    if (RB(p) != 0x0b) {
      WB(0x5992, msc_rand() & 0x0d);
      if (RW(0xadd2) > 0x4b0) WB(0x5992, RB(0x5992) + (msc_rand() & 3));
      if (RB(0x591e + RB(0xab1d)) != 0) WB(0x5992, 6);
      if (absw(RSW(p + 2)) > 0x910) WB(0x5992, 6);
    }
  }
  if (RB(p) == 0x0b && RB(0x5991) >= RB(0x5992)) {
    uint8_t k = (uint8_t)(msc_rand() / 0xe42);
    if (k > 8) k = 0;
    WB(p + 0x1c, k);
    WB(p + 0x18, 0x0c);
    WB(p + 0x1b, 0x40);
  }
  if (RB(p) == 0x0c) {
    WB(p + 0x18, 0xff);
    WB(p + 0x20, 0);
  }
}

/* 0000:3d32 order 5: carry the puck to a shooting spot and shoot. */
static void f_0000_3d32(unsigned p) {
  if (RB(p) == 0x0b && (RB(0x53f9) == 1 || RW(0xadd2) > 0x64)) {
    f_0000_3f1c(p);
    return;
  }
  WB(p + 0x19, RB(p + 1));
  WB(p + 0x18, 1);
  WB(p + 0x2d, RB(p + 0x24));
  orb(p + 0x15, 0x0a);
  andb(p + 0x15, 0xfb);
  if (absw(RSW(p + 2)) > 0xa90) {                /* behind the goal line */
    WB(p + 0x19, RB(0xad20));
    if (absw(RSW(p + 4)) >= 0x280) return;
    WB(p + 0x19, RB(p + 1) < 0x80 ? 0x40 : 0xc0);
    return;
  }
  int16_t gx = RB(p + 0x1d) ? s16(0xf570) : 0xa90;
  int16_t si = s16(gx - RSW(p + 2));
  f_0000_3328(si, RSW(p + 4));
  if (RW(0xa640) < 0x190) {
    uint8_t a = f_0dfe_af02(si, -RSW(p + 4));
    if (abs8((uint8_t)(RB(p + 1) - a)) < 0x40) WB(p + 0x19, RB(p + 1) < 0x80 ? 0x40 : 0xc0);
  } else if (RW(0xa640) > 0x780) {
    WB(p + 0x19, RB(0x9a6c));
  } else {
    bool pick = (RB(p + 0x15) & 0x10) != 0;
    int16_t m = RSW(p + 0x0c);
    if (RB(p + 0x1d)) m = s16(-m);
    if (m < 0x460 || m > 0x870 || absw(RSW(p + 0x0e)) > 0x410) pick = true;
    else if (f_0000_3328(RSW(p + 2) - RSW(p + 0x0c), RSW(p + 4) - RSW(p + 0x0e)) < 0xf0) pick = true;
    if (pick) {                                  /* new spot, at least 0x320 away */
      int16_t di;
      do {
        di = s16((msc_rand() & 0x3ff) + 0x460);
        if (RB(p + 0x1d)) di = s16(-di);
        WW(p + 0x0c, di);
        WW(p + 0x0e, (msc_rand() & 0x7ff) - 0x400);
      } while (f_0000_3328(RSW(p + 2) - di, RSW(p + 4) - RSW(p + 0x0e)) < 0x320);
      f_0000_31be(p);
      WB(p + 0x21, f_0dfe_af02(gx - RSW(p + 0x0c), -RSW(p + 0x0e)));
    }
    f_0000_3262(p, RSW(p + 0x0c), RSW(p + 0x0e));
  }
  if (f_0000_7a2c()) f_0000_3f1c(p);
}

/* 0000:404c order 11: check player +1b (aim at where it will be). */
static void f_0000_404c(unsigned p) {
  unsigned t = (uint16_t)(0x2e * RB(p + 0x1b) + DS_PLAYERS);
  int16_t tx = s16(RSW(t + 6) * 2 + RSW(t + 2));
  int16_t ty = s16(RSW(t + 8) * 2 + RSW(t + 4));
  f_0000_3262(p, tx, ty);
  if (RW(0xa640) < 0x80) {
    int v = RB(0x08f0) == 2 ? (msc_rand() & 7) : (msc_rand() & 0x0f);
    WB(p + 0x18, v < 4 ? 9 : 8);
  }
}

/* 0000:40ca the pass receiver DS:58f0 stops striding if the puck goes behind it. */
static void f_0000_40ca(void) {
  unsigned r = RW(0x58f0);
  uint8_t d = abs8((uint8_t)(RB(r + 1) - RB(0x5aae)));
  if (d <= 0x1d || d >= 0x63) return;
  uint8_t a1 = abs8((uint8_t)(f_0dfe_af02(RSW(r + 2) - RSW(0x53d6), RSW(r + 4) - RSW(0x53d8)) - RB(0x5aae)));
  r = RW(0x58f0);
  uint8_t a2 = abs8((uint8_t)(f_0dfe_af02(RSW(r + 6) * 4 + RSW(r + 2) - RSW(0x53d6),
                                          RSW(r + 8) * 4 + RSW(r + 4) - RSW(0x53d8)) - RB(0x5aae)));
  if (a2 > a1) andb(RW(0x58f0) + 0x15, 0xf7);
}

/* 0000:415c a line change arrives at the bench: the new player comes on. */
static void f_0000_415c(unsigned p) {
  WB(p + 0x18, 3);
  WB(p, 3);
  WB(p + 0x19, 0xc0);
  WB(p + 1, 0xc0);
  WW(p + 4, RSW(p + 4) + 0x50);
  WB(p + 0x19, 0xc0);
  WB(p + 0x23, RB(p + 0x29));
  andb(p + 0x27, 0xf7);
  match_sim_ai_73da(p);
  if (RB(p + 0x22) == 0) {
    if (RB(0x591e + RB(p + 0x1d)) == 0) {        /* goalie: back to the net */
      orb(p + 0x15, 0xa1);
      WB(p + 0x1f, 6);
      WB(p + 0x20, 6);
      WW(p + 0x0c, RB(p + 0x1d) ? 0xa90 : s16(0xf570));
      WW(p + 0x0e, 0);
      WB(p + 0x21, f_0dfe_af02(RSW(p + 0x0c) - RSW(p + 2), -RSW(p + 4)));
      return;
    }
    andb(p + 0x15, 0xdf);
    WB(p + 0x16, 0);
    WB(p + 0x1a, 0);
  }
  if (PHASE() == 1) {
    WB(p + 0x1f, 6);
    unsigned i = RB(p + 0x1e);
    WW(p + 0x0c, RW(0xab22 + 2 * i));
    WW(p + 0x0e, RW(0xacee + 2 * i));
    f_0000_31be(p);
    WB(p + 0x21, RB(0xab10 + RB(p + 0x1e)));
    orb(p + 0x15, 1);
  } else if (PHASE() == 5) {
    orb(p + 0x15, 1);
    WB(p + 0x1f, 2);
    WB(p + 0x20, 2);
    f_0000_3830(p);
  }
}

/* 0000:774e order 10: run the playbook script at +0a (target +10/+12, step
 * timer +28). Commands: 0x1d move in direction d*0x20 (10 ticks), 0x2n pass
 * to teammate n, 0x30 shoot, 0x40 action 4, anything else ends the script. */
static void f_0000_774e(unsigned p) {
  bool shoot = false;                            /* bp-6 (uninitialised if +0a == 0) */
  if (RW(p + 0x0a) == 0) {
    WB(p + 0x20, 0);
  } else {
    for (;;) {
      bool fresh = RB(p + 0x28) < 1;
      uint8_t b = RB(RW(p + 0x0a));
      uint8_t lo = b & 0x0f;
      switch (b & 0xf0) {
      case 0x10:
        if (fresh) {
          WB(p + 0x28, 0x0a);
          uint8_t a = (uint8_t)(lo << 5);
          if (RB(p + 0x1d) == 0) a = (uint8_t)(a + 0x80);
          WW(p + 0x10, RSW(p + 0x10) + f_0dfe_af2c(a) * 5);
          WW(p + 0x12, RSW(p + 0x12) + f_0dfe_af2e(a) * 5);
        }
        {
          int16_t dx = s16(RSW(p + 0x10) - RSW(p + 2)), dy = s16(RSW(p + 0x12) - RSW(p + 4));
          WB(p + 0x19, f_0dfe_af02(dx, dy));
          WB(p + 0x18, 1);
          orb(p + 0x15, 0x0a);
          WB(p + 0x2d, RB(p + 0x24));
          if (abs8((uint8_t)(RB(p + 1) - RB(p + 0x19))) < 0x19) {
            WW(0xa640, f_0000_3328(dx, dy) >> 4);
            uint8_t sp = RB(p + 0x16);
            if (sp == 0) sp = 1;
            uint16_t cx = (uint16_t)(int16_t)RSB(p + 0x28);
            if ((uint16_t)(RW(0xa640) / sp) < cx) andb(p + 0x15, 0xf7);
          }
        }
        break;
      case 0x20:
        if (RB(p + 0x1e) == RB(0x53f7)) f_0000_4016((uint8_t)(lo + RB(0x9428)), 1);
        WB(p + 0x28, 1);
        break;
      case 0x30:
        shoot = true;
        WB(p + 0x28, 1);
        break;
      case 0x40:
        WB(p + 0x18, 4);
        WB(p + 0x28, 1);
        break;
      default:                                   /* end of the script */
        if (RB(0x939f) != 0) WB(p + 0x1f, 6);
        WB(p + 0x20, 0);
        WW(p + 0x0a, 0);
        goto after;
      }
      /* 78b4 */
      WB(p + 0x28, RB(p + 0x28) - 1);
      if (RSB(p + 0x28) > 0) break;
      WW(p + 0x0a, RW(p + 0x0a) + 1);
      if (RSB(p + 0x28) >= 0) break;
      WB(p + 0x28, 0);
    }
  }
after:
  if (RB(p + 0x1e) != RB(0x53f7)) return;
  if (RB(p) == 0x0b && RW(0xadd2) > 0x96) {
    f_0000_3f1c(p);
    return;
  }
  if (!(RB(p + 0x27) & 2) && f_0000_79ae()) {
    f_0000_4016(RB(0xbab6), 1);
    return;
  }
  if (shoot || (!(RB(p + 0x27) & 1) && f_0000_7a2c())) f_0000_3f1c(p);
}

/* 0000:3364 player_ai_orders: the players from DS:9382 (6, or 1 for the
 * referee, DS:934e >= 2) carry out their order (+1f new / +20 current). */
void f_0000_3364(void) {
  int n = RB(0x934e) >= 2 ? 1 : 6;
  unsigned p = RW(0x9382);
  for (int k = 0; k < n; k++, p += 0x2e) {
    if (PHASE() != 8 && PHASE() != 9) {
      /* line change: the player due off skates to the bench */
      if (RB(p + 0x29) != RB(p + 0x23) && RB(p) != 0 && !(RB(p + 0x27) & 4) && p != CARRIER() &&
          !(RB(p + 0x27) & 8)) {
        WB(p + 0x24, 6);
        WB(p + 0x2d, 6);
        orb(p + 0x15, 9);
        orb(p + 0x27, 8);
        WB(p + 0x1f, 6);
        WW(p + 0x0e, 0x500);
        WW(p + 0x0c, RB(p + 0x1d) ? 0x2d0 : s16(0xfd30));
        WB(p + 0x21, 0x40);
        if (RB(p + 0x15) & 0x20) {
          orb(p + 0x15, 0x80);
          WB(p + 0x16, 0);
        }
      }
    }
    if (!(RB(p + 0x15) & 1)) {
      WB(p + 0x1f, 0);
      WB(p + 0x20, 0);
      continue;
    }
    if (RB(p + 0x27) & 0x10) continue;
    {
      uint8_t a = RB(p);
      if ((a == 0x0b || a == 0x0c || RB(p + 0x18) == 0x0b) && RB(0x5992) <= 6) {
        if (RB(p) != 0x0b) continue;
        if (RB(0x5992) > RB(0x5991)) continue;
        WB(p + 0x1c, 0);
        WB(p + 0x18, 0x0c);
        continue;
      }
    }
    if (RB(p + 0x1f) != 0 && RB(p + 0x20) != 0x0a) {
      WB(p + 0x20, RB(p + 0x1f));
      WB(p + 0x1f, 0);
    }
    uint8_t ord = RB(p + 0x20);
    if (!(RB(p + 0x15) & 0x20) && f_0000_36bc(p) && ord != 0x0a) continue;
    if (RB(p + 0x1e) == RB(0x53f7) && ord != 8 && ord != 0x0a && RB(0x53f9) != 1 && f_0000_8054()) continue;
    switch (ord) {                               /* jump table 0000:365c */
    case 1:                                      /* 35ea -> 400a: idle */
      WB(p + 0x20, 0);
      break;
    case 2:
      f_0000_37d6(p);
      break;
    case 3:
      f_0000_3b3c(p);
      break;
    case 4:                                      /* skate up ice */
      WB(p + 0x19, RB(0x9a6c));
      WB(p + 0x18, 1);
      orb(p + 0x15, 0x0a);
      andb(p + 0x15, 0xfb);
      if (absw(RSW(p + 2)) >= 0xa90 && absw(RSW(p + 4)) < 0x1e0)
        WB(p + 0x19, RB(p + 1) < 0x80 ? 0x40 : 0xc0);
      break;
    case 5:
      if (RB(p + 0x1e) == RB(0x53f7)) f_0000_3d32(p);
      else WB(p + 0x20, 0);
      break;
    case 6:
      f_0000_3926(p);
      break;
    case 7:                                      /* skate on heading +21 */
      if (RB(p + 0x21) < 0x40 || RB(p + 0x21) > 0xc0) {
        if (RSW(p + 2) > 0x8c0) WB(p + 0x20, 0);
      } else if (RSW(p + 2) < -0x8c0) WB(p + 0x20, 0);
      if (RB(p + 0x2d) < 2) WB(p + 0x2d, RB(p + 0x24));
      WB(p + 0x19, RB(p + 0x21));
      WB(p + 0x18, 1);
      orb(p + 0x15, 0x0a);
      andb(p + 0x15, 0xfb);
      break;
    case 8:                                      /* pass to player +21 */
      if (RB(p + 0x1e) == RB(0x53f7)) f_0000_4016(RB(p + 0x21), 1);
      WB(p + 0x20, 0);
      break;
    case 9:                                      /* around the own net */
      if (absw(RSW(p + 4)) < 0x140) {
        WB(p + 0x1f, 4);
        break;
      }
      WW(p + 0x0e, 0);
      WW(p + 0x0c, TEAM() != 0 ? s16(0xf4c0) : 0xb40);
      WB(p + 0x21, RSW(p + 4) > 0 ? 0xc0 : 0x40);
      f_0000_3926(p);
      break;
    case 10:
      f_0000_774e(p);
      break;
    case 11:
      f_0000_404c(p);
      break;
    default:                                     /* 0 and > 11: done */
      WB(p + 0x20, 0);
      WB(p + 0x1f, 0);
      if (RB(p + 0x15) & 0x80) {                 /* goalie leaving the net */
        f_0000_2e02(RSW(p + 2), RSW(p + 4));
        WB(p + 1, RB(p + 0x19));
        WB(p + 0x16, RB(p + 0x1a));
        WB(p + 0x18, 0x0d);
        WB(p, 0x0d);
      }
      andb(p + 0x15, 0x7e);
      if (RB(p + 0x27) & 4) orb(p + 0x27, 0x10);
      else if (RB(p + 0x27) & 8) f_0000_415c(p);
      break;
    }
    if (p == RW(0x58f0)) f_0000_40ca();
  }
}
