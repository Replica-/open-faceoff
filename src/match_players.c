/* Player simulation of the match: players_update 0000:98e4 with the action
 * handlers of DS:262e, turning, movement, board collision, checks, goalie
 * movement and saves, player-player collisions; human control 0000:a6c2/a6d9;
 * controllers 0dfe:b0d2 with the keyboard mapping 0dfe:aff0/b01f.
 *
 * Everything works on g_ds at the original DS offsets (see match.h). A player
 * "pointer" is the 16-bit DS offset of its record (DS:53fd + i*0x2e). The
 * original passes values in registers; the helpers here take them as
 * arguments and return what the callers use (CF becomes a bool).
 *
 * Functions of other subsystems (puck ownership, shots, penalties, sound,
 * fights, line changes) are local stubs marked TODO with their address. */
#include "match.h"

#define R8(o)     ds_u8(o)
#define S8(o)     ds_s8(o)
#define R16(o)    ds_u16(o)
#define S16(o)    ds_s16(o)
#define W8(o, v)  ds_w8((o), (v))
#define W16(o, v) ds_w16((o), (v))

/* player record fields */
#define P_ACT    0x00
#define P_FACE   0x01
#define P_X      0x02
#define P_Y      0x04
#define P_VX     0x06
#define P_VY     0x08
#define P_FRAME  0x14
#define P_FLAGS  0x15
#define P_SPEED  0x16
#define P_CTRL   0x17
#define P_QUEUE  0x18
#define P_HEAD   0x19
#define P_TURN   0x1a
#define P_AIM    0x1b
#define P_AIMDIR 0x1c
#define P_TEAM   0x1d
#define P_INDEX  0x1e
#define P_SLOT   0x22
#define P_MAXSPD 0x24
#define P_STR    0x26
#define P_FLAGS2 0x27
#define P_HIT    0x2c
#define P_SPDCAP 0x2d

#define DS_CARRIER  0x58e6
#define DS_RECEIVER 0x58f0
#define DS_VIEW     0x53f9
#define DS_CTL      0x5fc2   /* controller_read copy (16 bytes) */
#define DS_CTL_PTR  0x5fd4
#define DS_KEYDOWN  0xa8d8

static uint8_t rand8(void) { return (uint8_t)msc_rand(); } /* 0dfe:babc, al of rand() */
static uint8_t phase(void) { return R8(DS_PHASE); }

/* --- stubs for other subsystems ------------------------------------------ */

/* 0000:b562 take the puck, b61a / bb00 shots, b8e3 penalty_called, bc5d shot cam off:
 * match_sim.c (match.h). 0000:bc8f (shot cam start) is in match_shotcam.c. */

/* 0000:b752 player bp loses the puck if he carries it: no carrier, loose puck, the
 * skater's actions that need the puck (DS:25d1[action] != 0) back to 3. */
static void f_0000_b752(unsigned bp) {
  if (R8(0x53f7) == 0xff || bp != R16(DS_CARRIER)) return;
  if (!(R8(bp + 0x15) & 0x20)) {
    uint8_t a = R8(bp);
    if (a == 0xff || R8(0x25d1 + a) != 0) W8(bp, 3);
    a = R8(bp + 0x18);
    if (a == 0xff || R8(0x25d1 + a) != 0) W8(bp + 0x18, 3);
  }
  W8(0x53f7, 0xff);
  W16(DS_CARRIER, 0);
  W8(0x595a, 1);
  W8(0x5994, 0xff);
  W16(DS_RECEIVER, 0);
  W8(0xbab0, 0xff);
  W8(0x5a14, 1);
  W8(0x5a15, 0);
  f_0000_bc5d();
}

/* 0000:b8ac skaters on the ice (record in use, not flagged +0x27 bit 2): al = team 0, ah = team 1 */
static uint16_t f_0000_b8ac(void) {
  uint8_t al = 0, ah = 0;
  unsigned si = DS_PLAYERS;
  for (unsigned cx = 12; cx; cx--, si += PLAYER_SIZE) {
    if (cx == 6) { uint8_t t = al; al = ah; ah = t; }
    if (R8(si) != 0 && !(R8(si + 0x27) & 4)) ah++;
  }
  return (uint16_t)(al | ah << 8);
}

/* 0000:b828 bp picks up the puck in live play: icing (DS:5989 == 2: the puck crossed the
 * goal line from team DS:598a's half; called unless that team is short-handed), then an
 * offside pass (the pass DS:58fa from DS:58f4 at x DS:58f6 crossed the red line to the
 * other half, beyond the passer's blue line). Clears the icing state. */
static void f_0000_b828(unsigned bp) {
  if (phase() != 4 || R8(0x08f0) != 0) return;
  if (R8(0x5989) == 2 && R8(bp + 0x1d) == R8(0x598a) && !(R8(bp + 0x15) & 0x20)) {
    uint16_t ax = f_0000_b8ac();
    if (R8(0x598a) != 1) ax = (uint16_t)(ax >> 8 | ax << 8);
    if ((int8_t)(ax & 0xff) >= (int8_t)(ax >> 8)) { f_0000_b8e3(7, 0, 0); goto done; }
  }
  if (R16(0x58fa) != 0 && ((R16(0x53d6) ^ R16(0x58f6)) & 0x8000)) {
    unsigned di = R16(0x58f4);
    if (R8(di + 0x1d) == R8(bp + 0x1d)) {
      int16_t bx = (int16_t)R16(0x58f6);
      if (R8(di + 0x1d) == 0 ? bx < -0x386 : bx > 0x386) f_0000_b8e3(9, 0, 0);
    }
  }
done:
  W8(0x5989, 0);
}
/* 0000:c427 / c432 / c43d: sound effects (0dfe:bb80 with DS:0cec / 0d17 / 0d2b, sfx.c). */
#include "sfx.h"
static void f_0000_c427(void) { sfx_play(SFX_PUCK); }   /* stick on puck */
static void f_0000_c432(void) { sfx_play(SFX_CHECK); }  /* player knocked down / falls */
static void f_0000_c43d(void) { sfx_play(SFX_PICKUP); } /* puck picked up */
/* 0000:8bae (start a fight between DS:5922 and DS:5924) is in match_fight.c (match.h). */
static void f_0000_5530(unsigned team) { match_frame_next_line(team); } /* 0000:5530 next_line: match_frame.c */
/* 0000:19e6(player): the human switched skaters: the HUD panel shows "Select:" him
 * (DS:a958[team], panel state DS:a97e[team] = 2, for DS:9a51 = 20 frames; match_hud.c). */
static void f_0000_19e6(unsigned bx) {
  unsigned team = R8(bx + 0x1d);
  W8(0x9a51, 0x14);
  W16(0xa958 + 2 * team, bx);
  W8(0xa97e + team, 2);
}

/* --- math helpers (0dfe:af2c..afa9) ---------------------------------------- */

/* 0dfe:af2e: sine, 256 steps per turn, table DS:2832 (quarter wave), result about +-63 */
static int16_t f_0dfe_af2e(uint8_t a) {
  uint8_t al = a & 0x7f;
  if (a & 0x40) al = (uint8_t)(0x80 - al);
  al = R8(0x2832 + al) >> 1;
  if (a & 0x80) al = (uint8_t)-al;
  return (int8_t)al;
}

/* 0dfe:af2c: cosine */
static int16_t f_0dfe_af2c(uint8_t a) { return f_0dfe_af2e((uint8_t)(a + 0x40)); }

/* 0dfe:af4b: atan2(y = bx, x = ax) -> angle (al), table DS:2873 (16x16).
 * Returns the whole ax (ah is what is left of the scaled x, normally 0). */
static uint16_t f_0dfe_af4b(uint16_t ax, uint16_t bx) {
  uint8_t cl = 0;
  if ((int16_t)ax < 0) { cl = 1; ax = (uint16_t)-ax; }
  if ((int16_t)bx < 0) { cl ^= 3; bx = (uint16_t)-bx; }
  while ((int16_t)ax > 0xf || (int16_t)bx > 0xf) { ax >>= 1; bx >>= 1; }
  uint8_t al = R8(0x2873 + (uint16_t)((bx << 4) + ax));
  if (cl) {
    if (cl & 1) al = (uint8_t)-al;
    if (cl != 3) al = (uint8_t)(al + 0x80);
  }
  return (uint16_t)((ax & 0xff00) | al);
}

/* 0dfe:af92: distance estimate max(|a|,|b|) + min(|a|,|b|)/2 */
static uint16_t f_0dfe_af92(uint16_t ax, uint16_t bx) {
  uint16_t a = (int16_t)ax < 0 ? (uint16_t)-ax : ax;
  uint16_t b = (int16_t)bx < 0 ? (uint16_t)-bx : bx;
  if ((int16_t)a < (int16_t)b) { uint16_t t = a; a = b; b = t; }
  return (uint16_t)(a + (b >> 1));
}

/* 0dfe:afa9: velocity from angle al and speed bl (a signed byte for imul):
 * vx = cos*speed >> 3, vy = sin*speed >> 3 */
static void f_0dfe_afa9(uint8_t angle, uint8_t speed, int16_t *vx, int16_t *vy) {
  int8_t cl = (int8_t)speed;
  *vy = (int16_t)((int8_t)f_0dfe_af2e(angle) * cl) >> 3;
  *vx = (int16_t)((int8_t)f_0dfe_af2c(angle) * cl) >> 3;
}

/* 0000:c04b: ax * bx / cx (cx 0 -> 1), 32-bit product, 16-bit quotient */
static int16_t f_0000_c04b(int16_t ax, int16_t bx, int16_t cx) {
  if (cx == 0) cx = 1;
  return (int16_t)(((int32_t)ax * bx) / cx); /* the original's idiv would fault on overflow */
}

/* --- small player helpers --------------------------------------------------- */

/* 0000:9ebe: new action ah: clear "backwards" (flag 4) unless DS:2653[ah] == 0 */
static void f_0000_9ebe(unsigned bp, uint8_t ah) {
  if (ah != 0xff && R8(0x2653 + ah) == 0) return;
  W8(bp + P_FLAGS, R8(bp + P_FLAGS) & 0xfb);
}

/* 0000:9f00: reference point of a player: x,y, or (ch & 0x80) the stick blade
 * one step ahead of the facing (behind when skating backwards). */
static void f_0000_9f00(unsigned bp, uint8_t ch, int16_t *px, int16_t *py) {
  int16_t x = S16(bp + P_X), y = S16(bp + P_Y);
  if (ch & 0x80) {
    uint8_t a = R8(bp + P_FACE);
    if (R8(bp + P_FLAGS) & 4) a ^= 0x80;
    x = (int16_t)(x + f_0dfe_af2c(a));
    y = (int16_t)(y + f_0dfe_af2e(a));
  }
  *px = x;
  *py = y;
}

/* 0000:9ed2: does the point (ax,bx) lie within dx of player di's point (9f00
 * with the caller's ch)? Returns true on a hit (the original returns CF = miss). */
static bool f_0000_9ed2(unsigned di, uint8_t ch, int16_t ax, int16_t bx, int16_t dx) {
  int16_t x, y;
  W16(0x5a26, (uint16_t)ax);
  W16(0x5a28, (uint16_t)bx);
  f_0000_9f00(di, ch, &x, &y);
  int16_t d = (int16_t)(x - ax);
  if (d < 0) d = (int16_t)-d;
  if (d > dx) return false;
  d = (int16_t)(y - bx);
  if (d < 0) d = (int16_t)-d;
  if (d > dx) return false;
  return true;
}

/* 0000:9ff1: knock player di down (action 5) */
static void f_0000_9ff1(unsigned di) {
  if (R8(di) == 5) return;
  W8(di + P_ACT, 5);
  W8(di + P_FRAME, 0);
  f_0000_b752(di);
  f_0000_c432();
}

/* 0000:a009: player di falls (action 7); ah is the caller's ah register, which
 * 9ebe uses as the "new action". Returns true if it ran. */
static bool f_0000_a009(unsigned di, uint8_t ah) {
  if (R8(di) == 7) return false;
  W8(di + P_ACT, 7);
  W8(di + P_FRAME, 0);
  f_0000_9ebe(di, ah);
  f_0000_b752(di);
  f_0000_c432();
  return true;
}

/* 0000:9a53: body check on the puck carrier di: if the checker's stick is in
 * reach (DS:2650[skill+1] + 4*max speed) of the carrier's stick, he takes the puck. */
static void f_0000_9a53(unsigned bp, unsigned di) {
  if (R8(DS_PUCK_OWNER) == 0xff) return;
  if (bp == R16(DS_CARRIER)) return;
  if (di != R16(DS_CARRIER)) return;
  int16_t ax, bx;
  f_0000_9f00(bp, 0x80, &ax, &bx);
  uint16_t dx = R8(0x2650 + (uint8_t)(R8(0x08ef) + 1));
  dx = (uint16_t)(dx + R8(bp + P_MAXSPD) * 4);
  if (!f_0000_9ed2(di, 0x80, ax, bx, (int16_t)dx)) return;
  f_0000_b752(di);
  f_0000_b562(bp);
}

/* --- action handlers (DS:262e) --------------------------------------------- */

/* 0000:9c79: actions 0..4: wrap the animation counter at 0x18 */
static void f_0000_9c79(unsigned bp, uint8_t frame) {
  if (frame >= 0x18) W8(bp + P_FRAME, 0);
}

/* 0000:9aab: common part of the checks: hit every player within si of the
 * checker's stick blade (ch = 0x80) or body (ch = 0). */
static void check_common(unsigned bp, uint8_t ch, uint16_t si) {
  int16_t ax, bx;
  W8(0x5a1c, R8(DS_PUCK_OWNER));
  f_0000_9f00(bp, ch, &ax, &bx);
  int16_t dx = (int16_t)si;
  ch = 0;
  W8(0x2615, 0);
  for (unsigned di = 0x5625; di >= DS_PLAYERS; di -= PLAYER_SIZE) {
    if (bp == di) continue;
    if (R8(di) == 0) continue;
    if (R8(di + P_FLAGS2) & 0x14) continue;
    if (S8(bp + P_CTRL) >= 4 && R8(bp + P_TEAM) == R8(di + P_TEAM)) continue;
    if (!f_0000_9ed2(di, ch, ax, bx, dx)) continue;
    if (R8(bp) != 9) {
      /* body check */
      unsigned h = R8(di + P_HIT) + 0x50u;
      W8(di + P_HIT, h);
      if (h < 0x100) { f_0000_9a53(bp, di); continue; }
    } else {
      /* hook: the original reuses ax/bx here, so the remaining players are
       * tested against these values (kept as in the original) */
      uint8_t al = (uint8_t)(R8(bp + P_STR) - R8(di + P_STR) + 0x10);
      ax = (int16_t)((uint8_t)(al << 3) + 0x78);
      bx = (int16_t)(R8(di + P_HIT) + ax);
      W8(di + P_HIT, (uint8_t)bx);
      if (((uint16_t)bx >> 8) == 0) continue;
    }
    /* 9b18: the hit player goes down */
    if (R8(di + P_FLAGS) & 0x20) { f_0000_b752(di); continue; } /* goalie: only loses the puck */
    W16(0x5922, di);
    W16(0x5924, bp);
    W16(0x5926, 0x1e);
    W8(0x2615, R8(0x2615) + 1);
    if (R8(bp) == 9) {
      uint8_t ah = (uint8_t)((uint16_t)ax >> 8);
      if (f_0000_a009(di, ah) && ah != 0xff) { /* 9ebe's xlat clobbers al and bx */
        ax = (int16_t)(((uint16_t)ax & 0xff00) | R8(0x2653 + ah));
        bx = 0x2653;
      }
      W8(bp + P_SPEED, R8(bp + P_SPEED) >> 1);
    } else {
      f_0000_9ff1(di);
    }
  }
  if (R8(0x2615) == 0) return;

  unsigned di = R16(0x5922);
  if (R8(0x08f0) != 2) {
    uint8_t al = 6;
    bool pen = false;
    if (R8(di + P_INDEX) == 0x0c) {
      pen = true; /* hit the referee */
    } else if (R8(bp + P_TEAM) != R8(di + P_TEAM)) {
      bool skip = false;
      if (R8(di + P_INDEX) == R8(0x5a1c) && R8(di + P_SPEED) == 0) {
        if (R8(di) == 3 || R8(di) == 1 || (R8(di + P_FLAGS2) & 0x40)) skip = true;
      }
      if (!skip) {
        W8(0x2616, R8(0x2616) + 1);
        al = R8(0x2617 + (R8(0x2616) & 0x0f));
        if (!(al & 0x80)) pen = true;
      }
    }
    if (pen) {
      al |= 0x40;
      if (phase() == 4) { f_0000_b8e3(al, bp, 0); return; }
    }
  }
  /* 9bbf: maybe start a fight (CPU victim, human checker of the other team) */
  if (R8(0x090f) == 0) return;
  di = R16(0x5922);
  if (R8(di + P_CTRL) != 4) return;
  unsigned si2 = R16(0x5924);
  if (R8(si2 + P_CTRL) >= 4) return;
  uint8_t t = R8(di + P_TEAM);
  if (t >= 2) return;
  if (t == R8(si2 + P_TEAM)) return;
  if (rand8() & 0x1f) return;
  f_0000_8bae();
}

/* 0000:9aa4: action 8 body check, on the first frame */
static void f_0000_9aa4(unsigned bp, uint8_t frame) {
  if (frame != 0) return;
  check_common(bp, 0x80, 0xa0);
}

/* 0000:9a9c: action 9 stick check (hook), every tick (frame held at 0) */
static void f_0000_9a9c(unsigned bp, uint8_t frame) {
  (void)frame;
  W8(bp + P_FRAME, 0);
  check_common(bp, 0, 0x80);
}

/* 0000:9bf3: action 0xb shot wind-up: power DS:5991 +1 per tick; at 7 slap shot */
static void f_0000_9bf3(unsigned bp, uint8_t frame) {
  if (R16(DS_CARRIER) != bp) {
    W8(bp + P_ACT, 1);
    W8(bp + P_QUEUE, 1);
    f_0000_bc5d();
    return;
  }
  if (frame == 0) W8(0x5991, 0);
  if (R8(0x5991) >= R8(0x5992)) return;
  W8(0x5991, R8(0x5991) + 1);
  if (R8(0x5991) != 7) return;
  W8(bp + P_FLAGS, R8(bp + P_FLAGS) & 0xf7);
  W8(bp + P_FACE, 0x40);
  W8(bp + P_HEAD, 0x40);
  W8(bp + P_SPEED, 0);
  f_0000_bc8f(bp);
}

/* 0000:9c35: action 0xc shoot: wrist shot at frame 1 (power < 7), slap at frame 3 */
static void f_0000_9c35(unsigned bp, uint8_t frame) {
  if (R16(DS_CARRIER) != bp) {
    W8(bp + P_ACT, 1);
  } else if (R8(0x5991) >= 7) {
    if (frame == 3) f_0000_bb00(bp);
  } else if (frame > 5) {
    W8(bp + P_ACT, 1);
  } else if (frame == 1) {
    (void)rand8(); f_0000_b61a(bp) /* the original passes a lob flag here, but b61a overwrites it */;
  }
  if (R8(bp + P_QUEUE) == 0x0c) W8(bp + P_QUEUE, 1);
}

/* 0000:9c83: action 0x10: launch the puck on the first frame */
static void f_0000_9c83(unsigned bp, uint8_t frame) {
  if (frame == 0) f_0000_b61a(bp);
}

/* --- goalie (flag 0x20) ---------------------------------------------------- */

/* 0000:a082: goalie position on the arc in front of his net: angle = facing,
 * radius = speed + 0x40 */
static void f_0000_a082(unsigned bp) {
  int16_t ax, bx;
  f_0dfe_afa9(R8(bp + P_FACE), (uint8_t)(R8(bp + P_SPEED) + 0x40), &ax, &bx);
  ax >>= 2;
  bx >>= 2;
  ax = (int16_t)(ax - 0xb40);
  if (R8(bp + P_TEAM) != 0) ax = (int16_t)(ax + 0x1680);
  W16(bp + P_X, (uint16_t)ax);
  W16(bp + P_Y, (uint16_t)bx);
  W16(bp + P_VX, 0);
  W16(bp + P_VY, 0);
}

/* 0000:a024: goalie movement: turn the arc angle toward +19 (max step
 * DS:2664[speed>>6]), move the radius +16 toward +1a (at most +24+1 per tick) */
static void f_0000_a024(unsigned bp) {
  if (S8(bp + P_ACT) < 0) W8(bp + P_ACT, 0x0d);
  uint8_t spd = R8(bp + P_SPEED);
  uint8_t bh = R8(0x2664 + ((uint8_t)((spd << 2) | (spd >> 6)) & 3));
  uint8_t al = (uint8_t)(R8(bp + P_HEAD) - R8(bp + P_FACE));
  if (al & 0x80) {
    bh = (uint8_t)-bh;
    if (al < bh) al = bh;
  } else if (al > bh) {
    al = bh;
  }
  W8(bp + P_FACE, R8(bp + P_FACE) + al);

  al = R8(bp + P_TURN);
  if (al > 0x38) al = 0x38;
  al = (uint8_t)(al - R8(bp + P_SPEED));
  int8_t old = S8(bp + P_MAXSPD);
  int8_t ah = (int8_t)(old + 1);
  if (!(old + 1 < 0)) { /* inc ah; jl */
    if ((int8_t)al > ah) al = (uint8_t)ah;
  } else {
    ah = (int8_t)-ah;
    if ((int8_t)al < ah) al = (uint8_t)ah;
  }
  W8(bp + P_SPEED, R8(bp + P_SPEED) + al);
  f_0000_a082(bp);
}

/* 0000:a688: skaters on the ice (no goalies) of bp's team (al) and the other (ah) */
static uint16_t f_0000_a688(unsigned bp) {
  uint8_t al = 0, ah = 0;
  unsigned bx = DS_PLAYERS;
  for (int i = 0; i < 12; i++, bx += PLAYER_SIZE) {
    if (R8(bx) == 0) continue;
    if (R8(bx + P_FLAGS2) & 0x14) continue;
    if (R8(bx + P_FLAGS) & 0x20) continue;
    if (R8(bx + P_TEAM) == 0) al++;
    else ah++;
  }
  if (R8(bp + P_TEAM) != 0) { uint8_t t = al; al = ah; ah = t; }
  return (uint16_t)(ah << 8 | al);
}

/* 0000:a235: goalie deflects the puck: v turned by 90 degrees, quartered */
static void f_0000_a235(void) {
  int16_t ax = S16(0x53da), bx = S16(0x53dc);
  if ((ax ^ bx) < 0) ax = (int16_t)-ax;
  else bx = (int16_t)-bx;
  W16(0x53da, (uint16_t)(bx >> 2));
  W16(0x53dc, (uint16_t)(ax >> 2));
}

/* 0000:a25a: goalie kicks the puck out in a random direction away from the net */
static void f_0000_a25a(void) {
  uint16_t bx = R16(0x5a2e) >> 6;
  uint8_t al = (uint8_t)((rand8() >> 1) - 0x40);
  if (S16(0x53da) >= 0) al = (uint8_t)(al + 0x80);
  int16_t vx, vy;
  f_0dfe_afa9(al, (uint8_t)bx, &vx, &vy);
  W16(0x53da, (uint16_t)vx);
  W16(0x53dc, (uint16_t)vy);
}

/* 0000:a0b3: goalie save attempt on a loose puck within reach */
static void f_0000_a0b3(unsigned bp) {
  if (phase() != 4) return;
  if (R8(DS_PUCK_OWNER) != 0xff) return;
  if (R8(0x5959) != 0 && R16(DS_CARRIER) == bp) return;
  int16_t cx = 0xa0, dx = 0xf8;
  if (R8(bp) == 0x0f) { cx = 0x100; dx = 0x63; }
  int16_t d = (int16_t)(S16(0x53d6) - S16(bp + P_X));
  if (d > cx || (int16_t)-d > cx) return;
  d = (int16_t)(S16(0x53d8) - S16(bp + P_Y));
  if (d > cx || (int16_t)-d > cx) return;
  if (S16(0x53de) > dx) return;

  f_0000_c427();
  if (R16(DS_RECEIVER) == bp) { f_0000_b562(bp); return; }
  W16(DS_RECEIVER, 0);
  W8(0x5a14, 1);
  W8(0xbab0, 0xff);
  W8(0x595a, 1);
  W16(DS_CARRIER, bp);
  W8(0x5959, 8);
  W16(0x5a2c, R8(0x262b + (uint8_t)(R8(0x08ef) + 1)));
  uint16_t sp = f_0dfe_af92(R16(0x53da), R16(0x53dc));
  W16(0x5a2e, sp);
  if (sp <= R16(0x5a2c)) { f_0000_b562(bp); return; } /* slow puck: caught */

  /* chance that the shot goes in */
  uint16_t ax = (uint16_t)(((uint8_t)(1 - R8(0x08ef))) << 8);
  ax = (uint16_t)(ax << 1);
  uint8_t bl = R8(R8(bp + P_TEAM) != 0 ? 0x08f7 : 0x08f6);
  if (bl != 0 && R8(0x08ef) != 0xff) {
    ax = (uint16_t)(ax + 0x12c);
    if (R8(0x08ef) != 0) ax = (uint16_t)(ax + 0x12c);
  }
  uint16_t n = f_0000_a688(bp);
  int8_t own = (int8_t)(n & 0xff), oth = (int8_t)(n >> 8);
  if (own != oth) {
    if (own < oth) ax = (uint16_t)(ax + 0x190);
    else ax = (uint16_t)(ax - 0x190);
  }
  ax = (uint16_t)(ax + (uint16_t)(0x992 - R16(0x5956)));
  ax = (uint16_t)(ax + (uint16_t)(R16(0x5a2e) << 2));
  unsigned slot = R8(bp + P_SLOT);
  if (R8(bp + P_TEAM) != 0) slot = (uint8_t)(slot + 6);
  ax = (uint16_t)(ax - R8(0xa966 + slot) * 4);
  uint8_t a = (uint8_t)(R8(0x5958) + 0x40);
  if (a & 0x80) a = (uint8_t)(a + 0x80);
  if ((int8_t)a >= 0x40) a = (uint8_t)(a - 0x40);
  else a = (uint8_t)(0x40 - a);
  ax = (uint16_t)(ax - a * 8);
  if ((int16_t)ax < 0xfa) ax = 0xfa;
  if ((int16_t)ax > 0xfa0) ax = 0xfa0;

  uint16_t r = (uint16_t)(((uint16_t)msc_rand() & 0x7fff) >> 2);
  if (r < ax) return; /* missed */
  if (S16(0x53de) >= 0x42) {
    if (rand8() < 0x3f) f_0000_a25a();
    else f_0000_a235();
  } else {
    if (rand8() < 0x4c) f_0000_b562(bp); /* caught */
    else f_0000_a25a();
  }
}

/* --- turning, movement, boards --------------------------------------------- */

/* 0000:9e82: increase the turn rate +1a by 5 up to the limit */
static void f_0000_9e82(unsigned bp) {
  uint8_t bl;
  if (phase() != 4) {
    bl = (R8(bp + P_FLAGS) & 4) ? 0x0c : 0x1c;
  } else if (S8(bp + P_CTRL) >= 4 && R16(0x594e) >= 0x168) {
    bl = 0x3c;
  } else {
    bl = (R8(bp + P_FLAGS) & 4) ? 0x0a : 0x12;
  }
  uint8_t r = (uint8_t)(R8(bp + P_TURN) + 5);
  W8(bp + P_TURN, r);
  if (r > bl) W8(bp + P_TURN, bl);
}

/* 0000:9c89 player_turn: decelerate when not striding, turn toward the target
 * heading +19, accelerate up to the speed cap when striding (flag 8) */
static void f_0000_9c89(unsigned bp) {
  uint8_t ah = 0;
  if (R8(bp) != 0xff) ah = R8(0x2604 + R8(bp));
  W8(0x5a31, ah);

  if (!(R8(bp + P_FLAGS) & 8)) {
    if (!(ah & 0x80)) W8(bp + P_ACT, 3);
    if (R8(bp + P_SPEED) == 0) {
      W8(bp + P_TURN, 2);
    } else {
      uint8_t act = R8(bp);
      if (!(act >= 5 && act <= 7 && !(R8(bp + P_FRAME) & 1))) {
        uint8_t s = (uint8_t)(R8(bp + P_SPEED) - 1);
        W8(bp + P_SPEED, s);
        if (s == 0) {
          if (R8(bp + P_FLAGS) & 4) { /* stopped while skating backwards: turn around */
            W8(bp + P_FACE, R8(bp + P_FACE) + 0x80);
            W8(bp + P_HEAD, R8(bp + P_FACE));
            W8(bp + P_FLAGS, R8(bp + P_FLAGS) & 0xfb);
          }
          W8(bp + P_TURN, 2);
        }
      }
    }
    if (R8(bp) != 3) return;
  }

  /* 9ce9 */
  uint8_t al = (uint8_t)(R8(bp + P_FACE) - R8(bp + P_HEAD));
  if (al == 0) {
    W8(bp + P_TURN, 2);
  } else {
    bool snap = false; /* 9d43 */
    if (R8(bp + P_SPEED) == 0) {
      snap = true;
    } else {
      bool big;
      if (al & 0x80) big = !(R8(bp + P_FLAGS) & 2) && al < 0xa0;
      else big = !(R8(bp + P_FLAGS) & 2) && al > 0x60;
      if (big) {
        /* 9d2c: sharp turn, slow down */
        if (R8(0x5a31) == 0) {
          W8(bp + P_ACT, 2);
          W8(bp + P_FRAME, R8(bp + P_FRAME) + 1);
        }
        int8_t old = S8(bp + P_SPEED);
        W8(bp + P_SPEED, (uint8_t)(old - 1));
        if (old > 1) return; /* dec; jg */
        W8(bp + P_SPEED, 0);
        snap = true;
      } else if (al & 0x80) {
        f_0000_9e82(bp);
        int r = (int8_t)al + (int8_t)R8(bp + P_TURN);
        al = r <= 0 ? (uint8_t)r : 0;
      } else {
        f_0000_9e82(bp);
        int r = (int8_t)al - (int8_t)R8(bp + P_TURN);
        al = r >= 0 ? (uint8_t)r : 0;
      }
    }
    if (snap) {
      f_0000_9ebe(bp, 0xff);
      al = R8(bp + P_HEAD);
    } else {
      al = (uint8_t)(al + R8(bp + P_HEAD));
    }
    W8(bp + P_FACE, al);
  }

  /* 9d53 */
  if (!(R8(bp + P_FLAGS) & 8)) return;
  if (R8(0x5a31) == 0) {
    W8(bp + P_ACT, 1);
    W8(bp + P_FRAME, R8(bp + P_FRAME) + 1);
  }
  al = (uint8_t)(R8(bp + P_SPEED) + 1);
  ah = R8(bp + P_MAXSPD);
  if (R8(bp + P_SPDCAP) > ah) W8(bp + P_SPDCAP, ah);
  if (R8(DS_PUCK_OWNER) != 0xff && bp == R16(DS_CARRIER)) {
    ah--;
    if (ah < 2) ah = 2;
  }
  if (al > ah) al = ah;
  if (al > R8(bp + P_SPDCAP)) al = R8(bp + P_SPDCAP);
  W8(bp + P_SPEED, al);
}

/* 0000:a549: crossing of the line y = dy between the old (5a22/5a24) and new
 * (5a1e/5a20) position: a hit if it is at the net, |x| in [0xa90, 0xb10]. */
static bool f_0000_a549(int16_t dy, int16_t *ox, int16_t *oy, uint8_t *ocl) {
  int16_t x0 = S16(0x5a22), y0 = S16(0x5a24);
  int16_t bx = (int16_t)(y0 - dy);
  int16_t cx = (int16_t)(S16(0x5a20) - y0);
  int16_t ax = (int16_t)(S16(0x5a1e) - x0);
  ax = (int16_t)(f_0000_c04b(ax, bx, cx) + x0);
  int16_t a = ax < 0 ? (int16_t)-ax : ax;
  if (a < 0xa90 || a > 0xb10) return false;
  *ox = ax;
  *oy = dy;
  *ocl = 0x82;
  return true;
}

/* 0000:a3e7: rink boards and nets. In: new position (the old one in DS:5a22/5a24).
 * Returns true (CF) with the corrected position and a code in *cl:
 * 1 end boards, 2 side boards, (quadrant<<2)|3 corner, 0x81 back/front of a net,
 * 0x82 side of a net. */
static bool f_0000_a3e7(int16_t *pax, int16_t *pbx, uint8_t *pcl) {
  int16_t ax = *pax, bx = *pbx;
  W16(0x5a1e, (uint16_t)ax);
  W16(0x5a20, (uint16_t)bx);
  uint8_t cl = 0;
  if (ax < 0) { ax = (int16_t)-ax; cl++; }
  if (bx < 0) { bx = (int16_t)-bx; cl ^= 3; }

  if ((ax > 0xaa0 || bx > 0x3e0) && ax > 0x980 && bx > 0x2c0) {
    int16_t dx = (int16_t)(ax + bx - 0xc40);
    if (dx > 0x240) {
      /* 45 degree corner */
      dx = (int16_t)(dx - 0x240);
      dx = (int16_t)((dx >> 1) + (dx & 1)); /* sar; adc 0 */
      ax = S16(0x5a1e);
      bx = S16(0x5a20);
      if (cl == 0 || cl == 3) ax = (int16_t)(ax - dx);
      else ax = (int16_t)(ax + dx);
      if (cl >= 2) bx = (int16_t)(bx + dx);
      else bx = (int16_t)(bx - dx);
      *pax = ax; *pbx = bx; *pcl = (uint8_t)((cl << 2) | 3);
      return true;
    }
  }
  /* a45b */
  if (ax > 0xbc0) {
    bx = S16(0x5a20);
    ax = 0xbc0;
    if (cl != 0 && cl != 3) ax = (int16_t)-ax;
    *pax = ax; *pbx = bx; *pcl = 1;
    return true;
  }
  if (bx > 0x500) {
    ax = S16(0x5a1e);
    bx = 0x500;
    if (cl >= 2) bx = (int16_t)-bx;
    *pax = ax; *pbx = bx; *pcl = 2;
    return true;
  }
  int16_t x1 = S16(0x5a1e), y1 = S16(0x5a20), x0 = S16(0x5a22), y0 = S16(0x5a24);
  if (ax < 0xb10) {
    /* back of the net: crossing |x| = 0xb10 inward */
    int16_t a0 = x0 < 0 ? (int16_t)-x0 : x0;
    int16_t d = (int16_t)(a0 - 0xb10);
    if (d >= 0) {
      int16_t b = d;
      if (x1 >= 0) b = (int16_t)-b;
      int16_t y = (int16_t)(f_0000_c04b((int16_t)(y1 - y0), b, (int16_t)(x1 - x0)) + y0);
      if (y < 0x92 && y > -0x7e) {
        *pax = (int16_t)(b + x0); *pbx = y; *pcl = 0x81;
        return true;
      }
    }
  }
  /* a4d1: goal mouth: crossing |x| = 0xa90 outward */
  {
    int16_t a1 = x1 < 0 ? (int16_t)-x1 : x1;
    if (a1 > 0xa90) {
      int16_t a0 = x0 < 0 ? (int16_t)-x0 : x0;
      int16_t d = (int16_t)(a0 - 0xa90);
      if (d <= 0) {
        int16_t b = d;
        if (x1 < 0) b = (int16_t)-b; /* as in the original (opposite sign to the 0xb10 case) */
        int16_t y = (int16_t)(f_0000_c04b((int16_t)(y1 - y0), b, (int16_t)(x1 - x0)) + y0);
        if (y < 0x92 && y > -0x7e) {
          *pax = (int16_t)(b + x0); *pbx = y; *pcl = 0x81;
          return true;
        }
      }
    }
  }
  /* a51c: sides of the nets */
  if (y0 <= -0x7e && y1 > -0x7e && f_0000_a549(-0x7e, pax, pbx, pcl)) return true;
  if (y0 >= 0x92 && y1 < 0x92 && f_0000_a549(0x92, pax, pbx, pcl)) return true;
  return false;
}

/* 0000:9d9f player_move: v from facing and speed, move, collide with the
 * boards. Returns true (CF) when a skater at full speed runs into the boards
 * head-on (the caller makes him fall); *ah_out = the ah register then. */
static bool f_0000_9d9f(unsigned bp, uint8_t *ah_out) {
  int16_t ax = S16(bp + P_X), bx = S16(bp + P_Y);
  uint8_t cl = 0;
  W16(0x5a22, (uint16_t)ax);
  W16(0x5a24, (uint16_t)bx);
  if (R8(bp + P_SPEED) == 0) {
    W16(bp + P_VX, 0);
    W16(bp + P_VY, 0);
    if (f_0000_a3e7(&ax, &bx, &cl)) {
      W16(bp + P_X, (uint16_t)ax);
      W16(bp + P_Y, (uint16_t)bx);
    }
    return false;
  }
  int16_t vx, vy;
  f_0dfe_afa9(R8(bp + P_FACE), R8(bp + P_SPEED), &vx, &vy);
  W16(bp + P_VX, (uint16_t)vx);
  W16(bp + P_X, (uint16_t)(S16(bp + P_X) + vx));
  W16(bp + P_VY, (uint16_t)vy);
  W16(bp + P_Y, (uint16_t)(S16(bp + P_Y) + vy));
  ax = S16(bp + P_X);
  bx = S16(bp + P_Y);
  if (!f_0000_a3e7(&ax, &bx, &cl)) return false;
  if (cl & 0x80) {
    /* the nets only stop skaters (not the referee or goalies), in live play */
    if (R8(bp + P_INDEX) == 0x0c || (R8(bp + P_FLAGS) & 0x20) || phase() != 4) return false;
  }
  W16(bp + P_X, (uint16_t)ax);
  W16(bp + P_Y, (uint16_t)bx);
  if (phase() == 4 && R8(bp + P_SPEED) == R8(bp + P_MAXSPD)) {
    uint8_t ch = 0x21;
    bool test = true;
    if (R8(bp) != 9) {
      if (R8(bp + P_CTRL) >= 4) test = false;
      ch = 2;
    }
    if (test && (cl == 1 || cl == 2)) {
      int16_t d = (int16_t)(S16(0x5a22) - S16(bp + P_X));
      uint8_t al = R8(bp + P_FACE);
      if (cl == 2) {
        d = (int16_t)(S16(0x5a24) - S16(bp + P_Y));
        al = (uint8_t)(al - 0x40);
      }
      uint8_t sg = (al & 0x80) ? 0xff : 0; /* cbw; xor al,ah; sub al,ah */
      al = (uint8_t)((al ^ sg) - sg);
      if (al >= 0x40) al = (uint8_t)(0x80 - al);
      if (al <= ch) {
        if (R8(bp) == 9) { *ah_out = sg; return true; }
        uint16_t a = (uint16_t)(d < 0 ? -d : d);
        if (a >= 8) { *ah_out = (uint8_t)(a >> 8); return true; }
      }
    }
  }
  /* 9e77 */
  if (R8(bp + P_SPEED) != 0) W8(bp + P_SPEED, R8(bp + P_SPEED) - 1);
  return false;
}

/* --- puck pickup ----------------------------------------------------------- */

/* 0000:b4cd: a loose puck within reach (DS:5928, half while a pass is on the
 * way, 0x70 for its receiver) is picked up */
static void f_0000_b4cd(unsigned bp) {
  if (R8(DS_PUCK_OWNER) != 0xff) return;
  if (R8(DS_VIEW) != 0) return;
  if (R8(bp + P_SLOT) == 0x0c) {
    if (phase() != 5) return;
  } else if (phase() != 4) {
    return;
  }
  uint16_t bx = R16(0x5928);
  uint16_t rcv = R16(DS_RECEIVER);
  if (rcv != 0) {
    bx >>= 1;
    if (rcv == bp) bx = 0x70;
  }
  int16_t d = (int16_t)(S16(bp + P_X) - S16(0x53d6));
  if (d < 0) d = (int16_t)-d;
  if (d > (int16_t)bx) return;
  d = (int16_t)(S16(bp + P_Y) - S16(0x53d8));
  if (d < 0) d = (int16_t)-d;
  if (d > (int16_t)bx) return;
  if (R8(0x5959) != 0 && bp == R16(DS_CARRIER)) return;
  if (R16(DS_RECEIVER) != 0 && R16(DS_RECEIVER) != bp) W8(0x5a14, 1);
  W16(0x58fa, R16(DS_RECEIVER));
  f_0000_b562(bp);
  f_0000_b828(bp);
  f_0000_bc5d();
  f_0000_c43d();
}

/* --- player-player collisions ---------------------------------------------- */

/* 0000:a307: push bp and di apart (offsets DS:2668/2678 by direction + noise) */
static void f_0000_a307(unsigned bp, unsigned di) {
  uint16_t ang = f_0dfe_af4b((uint16_t)(S16(di + P_X) - S16(bp + P_X)),
                             (uint16_t)(S16(di + P_Y) - S16(bp + P_Y)));
  uint8_t al = (uint8_t)(ang + 0x10);
  al = (uint8_t)((al << 3) | (al >> 5));
  al = (uint8_t)((al & 7) << 1);
  unsigned bx = (ang & 0xff00) | al;
  int16_t cx = (int16_t)((int8_t)rand8() >> 4);
  int16_t ax = (int16_t)((int16_t)(S16(bp + P_X) + S16(di + P_X)) >> 1);
  int16_t dx = ax;
  cx = (int16_t)(cx + S16(bx + 0x2668));
  W16(bp + P_X, (uint16_t)(ax + cx));
  W16(di + P_X, (uint16_t)(dx - cx));
  cx = (int16_t)((int8_t)rand8() >> 4);
  ax = (int16_t)((int16_t)(S16(bp + P_Y) + S16(di + P_Y)) >> 1);
  dx = ax;
  cx = (int16_t)(cx + S16(bx + 0x2678));
  W16(bp + P_Y, (uint16_t)(ax + cx));
  W16(di + P_Y, (uint16_t)(dx - cx));
}

/* 0000:a37b: two players run into each other: both take the direction of the
 * summed velocities with speed |v|/16 (max 4), then are pushed apart */
static void f_0000_a37b(unsigned bp, unsigned di) {
  uint16_t ax = (uint16_t)(R16(bp + P_VX) + R16(di + P_VX));
  uint16_t bx = (uint16_t)(R16(bp + P_VY) + R16(di + P_VY));
  uint8_t al = (uint8_t)f_0dfe_af4b(ax, bx);
  if (!(R8(bp + P_FLAGS) & 0x20)) {
    W8(bp + P_FACE, al);
    W8(bp + P_TURN, 0);
    if (R8(bp + P_SPEED) == 0) W8(bp + P_HEAD, al);
  }
  if (!(R8(di + P_FLAGS) & 0x20)) {
    W8(di + P_FACE, al);
    W8(di + P_TURN, 0);
    if (R8(di + P_SPEED) == 0) W8(di + P_HEAD, al);
  }
  al = (uint8_t)(f_0dfe_af92(ax, bx) >> 4);
  if (al > 4) al = 4;
  if (!(R8(bp + P_FLAGS) & 0x20)) W8(bp + P_SPEED, al);
  if (!(R8(di + P_FLAGS) & 0x20)) W8(di + P_SPEED, al);
  f_0000_a307(bp, di);
}

/* 0000:a289: collisions between the 12 skaters/goalies (live play) */
static void f_0000_a289(void) {
  unsigned bp = DS_PLAYERS;
  W8(0x5a1d, 0);
  do {
    if (R8(bp) != 0 && !(R8(bp + P_FLAGS2) & 0x18)) {
      unsigned cx = (uint8_t)(0x0d - R8(0x5a1d));
      int16_t ax = (int16_t)(S16(bp + P_X) - 0x40);
      unsigned di = bp;
      do {
        di += PLAYER_SIZE; /* runs one record past the referee, as the original */
        if (S8(di) <= 0) continue;
        if (R8(di + P_FLAGS2) & 0x18) continue;
        int16_t dx = (int16_t)(S16(di + P_X) - ax);
        if (dx < 0 || dx > 0x80) continue;
        int16_t bx = (int16_t)(S16(di + P_Y) - S16(bp + P_Y));
        if (bx > 0x40 || bx < -0x40) continue;
        dx = (int16_t)(dx - 0x40);
        if (dx > 0x26 || dx < -0x26 || bx > 0x26 || bx < -0x26) f_0000_a307(bp, di);
        else f_0000_a37b(bp, di);
      } while (--cx);
    }
    bp += PLAYER_SIZE;
    W8(0x5a1d, R8(0x5a1d) + 1);
  } while ((int8_t)R8(0x5a1d) < 0x0c);
}

/* --- players_update -------------------------------------------------------- */

/* the call through DS:262e[action] (actions >= 0x80 use entry 0) */
static void run_handler(unsigned bp) {
  uint8_t bl = R8(bp);
  if (bl & 0x80) bl = 0;
  uint8_t frame = R8(bp + P_FRAME);
  switch (R16(0x262e + bl * 2)) {
  case 0x9c79: f_0000_9c79(bp, frame); break; /* 0..4 */
  case 0x9c82: break;                      /* 5..7 falls, 0xa, 0xd..0xf: nothing */
  case 0x9aa4: f_0000_9aa4(bp, frame); break; /* 8 */
  case 0x9a9c: f_0000_9a9c(bp, frame); break; /* 9 */
  case 0x9bf3: f_0000_9bf3(bp, frame); break; /* 0xb */
  case 0x9c35: f_0000_9c35(bp, frame); break; /* 0xc */
  case 0x9c83: f_0000_9c83(bp, frame); break; /* 0x10 */
  case 0xa0b0: f_0000_a0b3(bp); break;     /* 0x11: a0b0 runs two junk instructions into a0b3 */
  default: break;                          /* TODO: actions 0x12..0x7f index data past the table */
  }
}

/* 0000:98e4 players_update */
void f_0000_98e4(void) {
  unsigned bp = DS_PLAYERS;
  W8(0x5a1d, 0);
  do {
    bool off_ice = false;
    if (R8(bp) == 0) {
      W8(bp + P_FLAGS, 0);
      W8(bp + P_FLAGS2, 0);
      W8(bp + P_CTRL, 0xff);
      off_ice = true;
    } else if ((R8(bp + P_FLAGS2) & 0x14) == 0x14) {
      off_ice = true;
    }
    if (off_ice) {
      /* 9901: parked at the bench */
      W8(bp + P_FACE, 0xc0);
      W16(bp + P_X, R8(bp + P_TEAM) == 0 ? (uint16_t)-0xe0 : 0xe0);
      W16(bp + P_Y, 0x510);
      goto next;
    }
    if ((R8(bp + P_FLAGS2) & 0x18) == 0x18) {
      int8_t old = S8(bp + P_FRAME);
      W8(bp + P_FRAME, (uint8_t)(old - 1));
      if (old > 1) goto next; /* dec; jg */
      W8(bp + P_FLAGS2, R8(bp + P_FLAGS2) & 0xe7);
    }

    {
      /* end of the animation (DS:25c0 lengths) -> take the queued action */
      uint8_t act = R8(bp), q = R8(bp + P_QUEUE);
      bool take = false;
      if (act == 0xff) take = true;
      else if (act == 0x0b && (q == 0x0c || q == 1 || q == 3)) take = true;
      else {
        uint8_t len = R8(0x25c0 + act);
        if (len == 0) take = true;
        else {
          W8(bp + P_FRAME, R8(bp + P_FRAME) + 1);
          if (len == R8(bp + P_FRAME)) take = true;
        }
      }
      if (take) {
        act = R8(bp);
        q = R8(bp + P_QUEUE);
        bool set = true;
        if (act == 0x0b) {
          if (q == 1 || q == 3) f_0000_bc5d();
          else if (q != 0x0c) { W8(bp + P_FRAME, R8(bp + P_FRAME) - 1); set = false; } /* hold the wind-up */
        } else if (q == 4) {
          W8(bp + P_FLAGS, R8(bp + P_FLAGS) ^ 4); /* double tap: skate backwards / forwards */
          W8(bp + P_TURN, 2);
          set = false;
        }
        if (set) {
          W8(bp + P_ACT, q);
          if (q != 0xff && R8(0x25c0 + q) != 0) {
            W8(bp + P_FRAME, 0);
            f_0000_9ebe(bp, q);
          }
        }
      }
    }

    run_handler(bp);

    {
      uint8_t h = R8(bp + P_HIT);
      W8(bp + P_HIT, h < 0x10 ? 0 : (uint8_t)(h - 0x10));
    }
    if (R8(bp) != 0xff) W8(bp + P_FLAGS, R8(bp + P_FLAGS) & R8(0x25f3 + R8(bp)));
    if (R8(bp + P_FLAGS2) & 0x10) goto next;
    if ((R8(bp + P_FLAGS) & 0x20) && !(R8(bp + P_FLAGS) & 0x80)) {
      f_0000_a024(bp); /* goalie */
      f_0000_a0b3(bp);
      goto next;
    }
    f_0000_9c89(bp);
    {
      uint8_t ah = 0;
      if (f_0000_9d9f(bp, &ah)) f_0000_a009(bp, ah);
    }
    f_0000_b4cd(bp);
  next:
    bp += PLAYER_SIZE;
    W8(0x5a1d, R8(0x5a1d) + 1);
  } while (R8(0x5a1d) != NUM_PLAYERS);

  if (R8(DS_PUCK_OWNER) != 0xff) {
    unsigned bx = R16(DS_CARRIER);
    W8(0x595b + (R8(bx + P_TEAM) ^ 1), 0); /* the other team can't call for a pass */
  } else {
    W16(0x595b, 0);
  }
  if (phase() == 4 && R8(DS_VIEW) != 1) f_0000_a289();
}

/* --- controllers (0dfe:afce..b22d) ----------------------------------------- */

/* 0dfe:afce controller_read(n): copy controller n (DS:2974[n]) to DS:5fc2 */
static void f_0dfe_afce(unsigned n) {
  unsigned si = R16(0x2974 + n * 2);
  W16(DS_CTL_PTR, si);
  for (unsigned i = 0; i < 16; i++) W8(DS_CTL + i, R8(si + i));
}

/* 0dfe:b1e4 ctl_clear_press, b1f5 ctl_clear_release, b206 ctl_clear_dtap, b217 ctl_clear_events */
static void f_0dfe_b1e4(void) { W8(R16(DS_CTL_PTR) + 6, 0); W8(0x5fc8, 0); }
static void f_0dfe_b1f5(void) { W8(R16(DS_CTL_PTR) + 7, 0); W8(0x5fc9, 0); }
static void f_0dfe_b206(void) { W8(R16(DS_CTL_PTR) + 8, 0); W8(0x5fca, 0); }
static void f_0dfe_b217(void) {
  unsigned bx = R16(DS_CTL_PTR);
  W16(0x5fc8, 0);
  W16(0x5fca, 0);
  W16(bx + 6, 0);
  W16(bx + 8, 0);
}

/* 0dfe:b046: any key of the 0-terminated scancode list si down? */
static uint8_t f_0dfe_b046(unsigned si) {
  for (;;) {
    uint8_t sc = R8(si++);
    if (sc == 0) return 0;
    uint8_t al = R8(DS_KEYDOWN + sc);
    if (al) return al;
  }
}

/* 0dfe:b054: direction from 8 keys (si: UL U UR L R DL D DR). st = 9-byte state:
 * [0] press counter, [1..8] press order of each key; the most recently pressed
 * key wins. Writes controller +2 dir code (DS:18f5), +3 angle (DS:18fd), +4, +5. */
static void f_0dfe_b054(unsigned si, unsigned st, unsigned ctl) {
  unsigned di = st;
  W8(0x5fea, R8(di));
  di++;
  uint8_t dl = 0, dh = 0, ah = 0;
  for (uint8_t cx = 8; cx; cx--, di++) {
    if (R8(DS_KEYDOWN + R8(si++)) == 0) {
      W8(di, 0);
      continue;
    }
    ah++;
    uint8_t al = R8(di);
    if (al == 0) {
      al = (uint8_t)(R8(0x5fea) + 1);
      W8(di, al);
    }
    if (al > dh) { dh = al; dl = cx; }
  }
  if (!(ah > dh)) ah = dh;
  W8(st, ah);
  uint8_t al = ah;
  unsigned bx = 0;
  if (al) {
    bx = (uint8_t)(8 - dl);
    al = R8(0x18f5 + bx);
  }
  W8(ctl + 2, al);
  bx = al;
  W8(ctl + 3, R8(0x18fd + bx));
  W8(ctl + 4, R8(0x1906 + bx));
  W8(ctl + 5, R8(0x190f + bx));
}

/* 0dfe:b01f: keyboard buttons A/B of Kb1 (DS:8e76) and Kb2 (DS:8e8b) */
static void f_0dfe_b01f(void) {
  W8(0x8e76, f_0dfe_b046(0x18d8)); /* Ins, keypad 5, Enter, F11 */
  W8(0x8e77, f_0dfe_b046(0x18dd)); /* Backspace */
  W8(0x8e8b, f_0dfe_b046(0x18e7)); /* S, Space, LShift */
  W8(0x8e8c, f_0dfe_b046(0x18eb)); /* Tab */
}

/* 0dfe:aff0: keyboard directions and buttons */
static void f_0dfe_aff0(void) {
  f_0dfe_b054(0x18d0, 0x5fd8, 0x8e76);                         /* Kb1: keypad */
  if (R8(0x8e76 + 2) == 0) f_0dfe_b054(0x18ed, 0x5fd8, 0x8e76); /* Kb1 alternate keys */
  f_0dfe_b054(0x18df, 0x5fe1, 0x8e8b);                         /* Kb2: QWE A D ZXC */
  f_0dfe_b01f();
}

static uint8_t sat_inc(unsigned off) { /* inc; jne; dec */
  uint8_t v = R8(off);
  if (v != 0xff) v++;
  W8(off, v);
  return v;
}

/* --- joysticks (1c26:0008..013b) -------------------------------------------------------
 * The game port is emulated by joystick.c: SDL axes become RC timing counts and the
 * buttons the bits of port 0x201. From there the original's code runs unchanged: the
 * counts are compared with the calibration thresholds (level -3..+3 at +4 x / +5 y), and
 * 00d4 turns the levels into the direction code +2 and angle +3 from the EXE's tables. */
#include "joystick.h"

/* 1c26:010d joystick_buttons: port 0x201 bits 4..7 (0 = pressed) -> Joy1 +0/+1, Joy2 +0/+1 */
static void f_1c26_010d(void) {
  W16(0x8e4c, 0);
  W16(0x8e61, 0);
  uint8_t al = joystick_port_201();
  if (!(al & 0x10)) W8(0x8e4c, 1);
  if (!(al & 0x20)) W8(0x8e4d, 1);
  if (!(al & 0x40)) W8(0x8e61, 1);
  if (!(al & 0x80)) W8(0x8e62, 1);
}

/* 1c26:00d4(di = controller): levels +4/+5 -> dir code +2 (DS:307e/3085/308c, a 3x3 grid:
 * level -1..+1 is the middle) and angle +3 (DS:3095, 7 x 8 by y, x: all 7 levels). */
static void f_1c26_00d4(unsigned di) {
  int x = S8(di + 4), y = S8(di + 5);
  W8(di + 2, R8(0x308c + R8(0x307e + x + 3) + R8(0x3085 + y + 3)));
  W8(di + 3, R8(0x3095 + (y + 3) * 8 + 3 + x));
}

/* 1c26:0008 read_joysticks: time the 4 axes (port 0x201 bits 0..3; at most 0xfa0)
 * into DS:8e14, compare each with its 6 thresholds (DS:8e1c, 12 bytes per axis), then
 * 00d4 for both joysticks and the buttons 010d. */
static void f_1c26_0008(void) {
  const uint16_t *thr = joystick_thresholds(); /* the calibration outlives the per-match DS */
  for (unsigned i = 0; i < 4 * 6; i++) W16(0x8e1c + i * 2, thr[i]);
  for (unsigned i = 0; i < 4; i++) {
    unsigned v = joystick_axis_count((int)i);
    W16(0x8e14 + i * 2, v > 0xfa0 ? 0xfa0 : v);
  }
  unsigned di = 0x8e50;                            /* Joy1 +4 */
  for (unsigned i = 0; i < 4; i++) {
    unsigned ax = R16(0x8e14 + i * 2), bx = 0x8e1c + i * 12;
    int ch = 0;
    while (ch < 6 && ax >= R16(bx + ch * 2)) ch++;
    W8(di++, (unsigned)(ch - 3));
    if (i == 1) di = 0x8e65;                       /* Joy2 +4 */
  }
  f_1c26_00d4(0x8e4c);
  f_1c26_00d4(0x8e61);
  f_1c26_010d();
  /* Port: DS:939e / 93a1 "joystick 1 / 2 present" come from the detection 0dfe:7934 at
   * startup and in Adjust Joystick; ds_init resets them per match, so they are refreshed
   * here from SDL's device list (the demo's "button ends it" 528e reads them). */
  W8(0x939e, joystick_present(0));
  W8(0x93a1, joystick_present(1));
}

/* 0dfe:b0d2 controllers_update (60 Hz). Directions are read every 4th tick
 * (joysticks 1c26:0008, keyboard aff0), buttons every tick (1c26:010d, b01f). */
void f_0dfe_b0d2(void) {
  bool axes = true;
  if (R8(0x5fd7) != 0) {
    W8(0x5feb, R8(0x5feb) + 1);
    if (S8(0x5feb) < 4) axes = false;
  }
  if (axes) {
    W8(0x5feb, 0);
    f_1c26_0008();
    f_0dfe_aff0();
  } else {
    f_1c26_010d();
    f_0dfe_b01f();
  }
  unsigned bx = 0x8e4c;
  for (int n = 0; n < 4; n++, bx += 0x15) {
    if (R8(0x5feb) == 0) {
      /* +13 no direction, +11 ticks since released, +a/+b latched dir/angle */
      bool latch = false;
      if (R8(bx + 2) == 0) {
        if (R8(bx + 0x13) != 0) {
          if (sat_inc(bx + 0x11) >= 3) latch = true;
        } else {
          W8(bx + 0x13, 1);
          W8(bx + 0x11, 1);
        }
      } else if (R8(bx + 0x13) == 0) {
        latch = true;
      } else {
        W8(bx + 0x13, 0);
        if (R8(bx + 0x0a) == R8(bx + 2) && R8(bx + 0x11) < 3) W8(bx + 8, 1); /* double tap */
        latch = true;
      }
      if (latch) {
        W8(bx + 0x0a, R8(bx + 2));
        W8(bx + 0x0b, R8(bx + 3));
      }
    }
    /* button A: +12 previous, +f hold ticks, +10 ticks since release, +14 click */
    uint8_t al = R8(bx);
    bool same = al == R8(bx + 0x12);
    W8(bx + 0x12, al);
    if (al != 0) {
      if (!same) { /* pressed */
        W8(bx + 6, 1);
        W8(bx + 0x0f, 1);
        W8(bx + 0x0c, R8(bx + 2));
        W8(bx + 0x0d, R8(bx + 3));
      } else if (sat_inc(bx + 0x0f) == 0x0a) {
        W8(bx + 0x14, 0);
      }
    } else if (!same) { /* released */
      W8(bx + 7, 1);
      W8(bx + 0x10, 1);
      if (R8(bx + 0x0f) > 0x0a) {
        W8(bx + 0x10, 0xff);
        W8(bx + 0x14, 0);
      } else if (R8(bx + 0x14) == 0) {
        W8(bx + 0x14, 1);
      } else {
        W8(bx + 9, 1); /* double click */
      }
    } else if (sat_inc(bx + 0x10) == 0x0a) {
      W8(bx + 0x10, 0xff);
      W8(bx + 0x14, 0);
    }
  }
  W8(0x5fd7, 1);
}

/* Keyboard matrix DS:a8d8, as key_event 0dfe:7084 keeps it:
 * a8d8[scancode & 0x7f] = !(scancode & 0x80).
 * `scancode` is a PC XT set-1 make code (0x01..0x7f); `down` gives the state.
 * The keyboard ISR 0dfe:dcc9 has no E0 handling: an extended key arrives as
 * E0 (which only clears a8d8[0x60]) followed by its base code, so the grey
 * keys count as their keypad twins. Callers pass the base code without the E0
 * prefix: Up 0x48, Down 0x50, Left 0x4b, Right 0x4d, Home 0x47, End 0x4f,
 * PgUp 0x49, PgDn 0x51, Ins 0x52, keypad Enter 0x1c, right Ctrl 0x1d. */
void match_key_state(int scancode, bool down) {
  W8(DS_KEYDOWN + ((unsigned)scancode & 0x7f), down ? 1 : 0);
}

/* --- human control --------------------------------------------------------- */

/* 0000:a8d6(from, to): move the side's control from player index `from` to `to` */
static void f_0000_a8d6(uint8_t from, uint8_t to) {
  unsigned bx = 0x0904;
  int cx;
  for (cx = 4; cx; cx--, bx++)
    if (R8(bx) == from) break;
  if (!cx) return;
  W8(bx, to);
  unsigned di = bx - 0x0904;
  unsigned p = R16(0x0a0c + from * 2), q = R16(0x0a0c + to * 2);
  uint8_t c = R8(p + P_CTRL);
  W8(q + P_CTRL, c);
  W8(0x0900 + di, c);
  W8(p + P_CTRL, 4);
}

/* 0000:a920: phase 1: switch to the next CPU skater of the team */
static void f_0000_a920(unsigned bp) {
  unsigned bx = bp;
  for (;;) {
    if (R8(bx + P_SLOT) == 5) bx -= 0x114;
    bx += PLAYER_SIZE;
    if (bx == bp) return;
    if (R8(bx) == 0) continue;
    if (R8(bx + P_FLAGS) & 0x20) continue;
    if (R8(bx + P_FLAGS2) & 0x0c) continue;
    if (R8(bx + P_CTRL) < 4) continue;
    if (R8(bx + P_SLOT) == 0) continue;
    f_0000_a8d6(R8(bp + P_INDEX), R8(bx + P_INDEX));
    f_0000_19e6(bx);
    return;
  }
}

/* 0000:a6d9 human_control_player */
static void f_0000_a6d9(unsigned bp) {
  uint8_t al = R8(bp + P_CTRL);
  if (R8(DS_VIEW) == 1 && (bp == R16(0x5aba) || al == R8(0x53f6))) return;
  if (R8(bp + P_FLAGS2) & 0x10) return;
  if (al >= 4) return;
  f_0dfe_afce(al);

  uint8_t ph = phase();
  if (R8(DS_VIEW) == 0 && (ph == 4 || ph == 1 || ph == 5)) {
    unsigned team = R8(bp + P_TEAM);
    if (R8(0x598e + team) == 0 && R8(0x5fc3) != 0) f_0000_5530(team); /* B: line change */
  }
  ph = phase();
  if (ph != 4) {
    if (ph != 1) return;
    /* phase 1: a direction press switches skater */
    if (R8(0x5fd0) == 0) {
      if (R8(0x5fc4) == 0) return;
      W8(R16(DS_CTL_PTR) + 0x0e, 1);
      f_0000_a920(bp);
    } else if (R8(0x5fc4) == 0) {
      W8(R16(DS_CTL_PTR) + 0x0e, 0);
    }
    return;
  }

  al = R8(bp);
  uint8_t cl = R8(0x5fc2); /* A down */
  if (bp == R16(0x5922) && R16(0x5926) != 0 && R8(0x5fcb) != 0) {
    unsigned di = R16(0x5924);
    if (di != 0) {
      al = R8(di + P_TEAM); /* (al stays this below, as in the original) */
      if (al != R8(bp + P_TEAM)) {
        W8(0x5993, 0);
        if (R8(0x090f) != 0) {
          f_0000_8bae(); /* double click by the hit player: fight */
          f_0dfe_b217();
          return;
        }
      }
    }
  }
  W8(bp + P_QUEUE, 0xff);

  if (R8(DS_PUCK_OWNER) != 0xff && bp == R16(DS_CARRIER)) {
    /* carrying the puck */
    if (R8(0x5fc8) != 0) { /* A pressed */
      f_0dfe_b1e4();
      if (al == 0x0b || al == 0x0c) {
        f_0000_bc5d();
        al = 1;
        W8(bp + P_ACT, al);
        goto set_queue;
      }
      W8(bp + P_QUEUE, 0x0b); /* wind up */
      W8(0x5991, 0);
      W8(0x5992, 0xff);
      return;
    }
    if (R8(0x5fc9) != 0) { /* A released */
      f_0dfe_b1f5();
      if (al == 0x0b) {
        W8(bp + P_QUEUE, 0x0c); /* shoot, aimed by the direction held */
        uint8_t d = R8(0x5fc4);
        W8(bp + P_AIMDIR, d);
        d = d == 0 ? R8(bp + P_FACE) : R8(0x5fc5);
        W8(bp + P_AIM, (uint8_t)((d >> 1) | 0x80));
        return;
      }
    }
    if (cl != 0) return;
    goto dtap;
  }

  /* a835: without the puck */
  if (R8(0x5a15) != 0 && R8(0x5fc2) != 0) goto call_pass;
  if (R8(0x5fc8) != 0) goto dtap;
  if (R8(0x5fc9) != 0) {
    if (R8(0x5fd1) > 0x12) goto dtap;
    if (R8(DS_PUCK_OWNER) != 0xff) {
      unsigned c = R16(DS_CARRIER);
      if (R8(c + P_TEAM) == R8(bp + P_TEAM) && R8(c + P_CTRL) >= 4) goto call_pass;
    }
    al = 8; /* quick A: body check */
    goto set_queue;
  }
  if (cl == 0) goto dtap;
  if (al == 9) goto set_queue;     /* keep hooking */
  if (R8(0x5fd1) < 0x12) return;
  al = 9;                          /* A held: stick check */
  goto set_queue;

call_pass:
  W8(0x595b + R8(bp + P_TEAM), R8(bp + P_INDEX) | 0x80);
dtap:
  if (R8(0x5fca) == 0) goto steer;
  f_0dfe_b206();
  al = 4;
set_queue:
  W8(bp + P_QUEUE, al);
steer:
  if ((R8(DS_VIEW) == 1 && bp == R16(DS_CARRIER)) || R8(0x5fcc) == 0) {
    W8(bp + P_FLAGS, R8(bp + P_FLAGS) & 0xf5); /* no direction: glide */
  } else {
    W8(bp + P_HEAD, R8(0x5fcd));
    W8(bp + P_FLAGS, (R8(bp + P_FLAGS) | 8) & 0xfd);
    W8(bp + P_SPDCAP, R8(bp + P_MAXSPD));
  }
  f_0dfe_b217();
}

/* 0000:a6c2 human_control(n): player DS:0a0c[n] */
static void f_0000_a6c2(unsigned n) {
  f_0000_a6d9(R16(0x0a0c + n * 2));
}

/* Human part of 0000:0418: a6c2(DS:0904[side]) for each side whose control
 * type DS:0900[side] is not the computer. */
void f_0000_0418_human(void) {
  for (unsigned si = 0; si < 2; si++)
    if (S8(0x0900 + si) < 4) f_0000_a6c2(R8(0x0904 + si));
}
