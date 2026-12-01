/* Fights: start 0000:8bae, fight_start a968, the fight intro screen 627c, the fight
 * sim a9e5 -> aafa -> abbd (both fighters, human controller or CPU), the fight view
 * afce on the FIGHT picture, and the outcome (winner/loser music, phase 9; the
 * penalties are called by phase 9 of the sim tick, b8d2 -> b8e3).
 * See match.h for the conventions and docs/match.md sections 1, 3 and 5.
 *
 *   0000:8bae  fight_begin        phase 8: the fighters skate together (0418 phase 8 -> a968)
 *   0000:a968  fight_start        phase 7, view 2, fight state DS:5a47.. from DS:0a8e
 *   0000:a9e5  fight_tick         sim tick in phase 7 (only once DS:ad10 is set by 627c)
 *   0000:aafa / abbd              both fighters: input (af46 controller / af91 CPU), moves, hits
 *   0000:627c  fight_intro        "%s\nvs.\n%s" + taunt (DS:0418 -> DS:33ea..), FIGHT assets, music
 *   0000:afce  fight_draw         FIGHT bank sprites, sorted by depth DS:2740
 *
 * Fight state (DS:5a47, 0x16 bytes copied from DS:0a8e; [2] = per fighter 0/1, fighter 0 =
 * DS:5922, 1 = DS:5924): 5a47 x, 5a49 move, 5a4b move timer, 5a4d x & 0xfc last tick,
 * 5a4f next move, 5a51 step counter (walk animation), 5a53 health, 5a55 last keyboard move.
 * Per fighter constants: DS:0a86 drift, 0a88 timer step, 0a8a attack, 0a8c defence.
 * Move tables (by move): 268c duration, 269e input class, 26b0 may walk, 26c2 loops,
 * 26d4 active from, 26e6 CPU answer, 26f8 CPU walk; 270a frame lists; 272e x offset of fighter 1.
 * Other: 5a3c clinch, 5a3b clinch timer, 5a3d clinch owner, 5a3e someone is down, 5a3f the
 * fighter who went down, 5a40 countdown after that, 5a45 ending, 5a34 demo timer.
 * The sim copies x/move/timer/step to DS:5653.. (snapshot DS:58db..) and sets 565b
 * (snapshot 58e3) = "fight state valid" for the renderer.
 *
 * Port model of the frame loop's part (state_match 0160..017e): match_fight_frame() is called
 * by match_render(). The original 627c is a blocking load with the two boxes on a cleared
 * screen while the FIGHT files load; here the boxes stay up for INTRO_TICKS game ticks with the
 * sim stopped (DS:0042 = 0, as in 627c). After the fight (snapshot phase != 7 with DS:ad10 set)
 * it does what 5b74 -> 676c does on the way back to the rink: music off, DS:ad10 = 0, the
 * colour remap LUT DS:994c back to identity (67ea via 5c4c), DS:aa84 = 1.
 *
 * Deviation: a968's per-fighter strength setup a9cb reads [bp+0x24]/[bp+0x26] with bp = the
 * C frame pointer of its caller (0418 / state_match) -- stack garbage. The port uses the
 * fighter record (si, plainly intended): attack = (str + max speed) * 2 + 0x32, defence =
 * str * 2 + 0xa. */
#include "match.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "assets.h"
#include "music.h"
#include "team_colors.h"
#include "ui.h"
#include "video.h"

#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

#define INTRO_TICKS 120 /* how long the intro boxes stay up (the original: FIGHT load time) */

/* --- stubs ------------------------------------------------------------------ */
#include "sfx.h"
static void f_0000_c448(void) { sfx_play(SFX_FALL); } /* 0dfe:bb80(DS:0cf7): fighter goes down */

/* --- music (0000:cc22(song, flag), songs loaded by 66ae) ------------------------ */
/* flag != 0: stop the current song first; the port also loops it (as game.c does). The
 * game asks for NAME.MUS; FIGHT only ships packed as FIGHT.PMU. */
static void music_cc22(const char *mus, bool flag) {
  char path[1100];
  if (!flag && music_is_playing()) return;
  if (flag) music_stop();
  SDL_snprintf(path, sizeof path, "%s%s", match_sim_data_dir(), mus);
  if (SDL_GetPathInfo(path, NULL) && music_play(path, flag)) return;
  size_t n = SDL_strlen(path);
  if (n > 4) { SDL_strlcpy(path + n - 4, ".PMU", 5); music_play(path, flag); }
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

/* --- 0000:8bae fight_begin ---------------------------------------------------- */
void f_0000_8bae(void) {
  if (RW(0x5922) == 0 || RW(0x5924) == 0) return;
  music_cc22("FGT_INTR.MUS", true);      /* cc22(DS:ad1c, 1) */
  match_sim_faceoff_spot();              /* 86e0 */
  WB(DS_PHASE, 8);
  WB(DS_PUCK_OWNER, 0xff);
  WW(0x58e6, 0);
  match_sim_stoppage();                  /* 83aa */
  f_0000_bc5d();
  unsigned bx = RW(0x5922);
  WW(0xad8e, RW(bx + 2));
  WW(0xadd6, RW(bx + 4));
  /* (CGA/EGA swap the fighters here when DS:08fa[team] != 2; not on MCGA) */
  if (RSW(0xad8e) < -0x6e0) WW(0xad8e, -0x6e0);
  if (RSW(0xad8e) > 0x6e0) WW(0xad8e, 0x6e0);
  if (RSW(0xadd6) < -0x3c0) WW(0xadd6, -0x3c0);
  if (RSW(0xadd6) > 0x3c0) WW(0xadd6, 0x3c0);
  WB(DS_PHASE, 8);
  for (unsigned i = 0; i < 2; i++) {
    unsigned si = RW(0x5922 + 2 * i);
    WB(si + 0x24, 5);
    WB(si + 0x2d, 5);
    WB(si + 0x15, RB(si + 0x15) | 1);
    WB(si + 0x1f, 6);
    if (i == 0) {
      WB(si + 0x21, 0);
      WW(si + 0x0c, RSW(0xad8e) - 0x60);
    } else {
      WB(si + 0x21, 0x80);
      WW(si + 0x0c, RSW(0xad8e) + 0x60);
    }
    WW(si + 0x0e, RW(0xadd6));
    match_sim_keep_in_rink(si);          /* 31be */
  }
}

/* --- 0000:a968 fight_start ---------------------------------------------------- */
/* 0000:a9cb per-fighter attack DS:0a8a[bx] / defence DS:0a8c[bx] (see the top comment). */
static void f_0000_a9cb(unsigned bx, unsigned rec) {
  WB(0x0a8a + bx, (uint8_t)((RB(rec + 0x26) + RB(rec + 0x24)) << 1) + 0x32);
  WB(0x0a8c + bx, (uint8_t)(RB(rec + 0x26) << 1) + 0x0a);
}

void f_0000_a968(void) {
  f_0000_bc5d();
  WB(0x53f9, 2);
  WB(0x53f8, 4);
  WB(0x53fb, 1);
  WB(0x53fa, 1);
  WB(DS_PHASE, 7);
  WB(0x5a3c, 0);
  WB(0x5a3e, 0);
  WB(0x5a45, 0);
  WB(0x5a43, 0);
  WB(0x565b, 0);
  WB(0x58e3, 0);                         /* (the snapshot copy of 565b) */
  WW(0x5a34, 0xf0);
  memmove(&g_ds[0x5a47], &g_ds[0x0a8e], 0x16);
  f_0000_a9cb(0, RW(0x5922));
  f_0000_a9cb(1, RW(0x5924));
}

/* --- fight sim helpers (bp = fighter index DS:5a36, other = DS:5a38) ------------- */
static unsigned s_bp; /* bp in abbd and its helpers: the fighter index 0/1 */

/* 0000:adb3 set move al of fighter bp: timer = DS:268c[al], looping moves repeat */
static void f_0000_adb3(unsigned bp, uint8_t al) {
  WB(0x5a49 + bp, al);
  WB(0x5a4b + bp, RB(0x268c + al));
  if (RB(0x26c2 + al) != 0) WB(0x5a4f + bp, al);
}

/* 0000:ae68 bl -> the other fighter's move, al -> own move (0xff = unchanged) */
static void f_0000_ae68(uint8_t al, uint8_t bl) {
  if (bl != 0xff) f_0000_adb3(RW(0x5a38) & 1, bl);
  if (al != 0xff) f_0000_adb3(s_bp, al);
}

/* 0000:ae98 CF clear if fighter bp's move is in its active window this tick:
 * 0 <= timer - DS:26d4[move] < DS:0a88[bp] (signed bytes). */
static bool f_0000_ae98(unsigned bp, uint8_t *bl) {
  *bl = RB(0x5a49 + bp);
  int8_t t = RSB(0x5a4b + bp), a = RSB(0x26d4 + *bl);
  if (t < a) return true;                /* jl -> stc */
  int8_t d = (int8_t)(uint8_t)(t - a);
  return !(d < RSB(0x0a88 + bp));
}

/* 0000:ae82 the other fighter's move if active, else 0xff */
static uint8_t f_0000_ae82(void) {
  unsigned o = RW(0x5a38) & 1;
  uint8_t bl;
  if (f_0000_ae98(o, &bl)) return 0xff;
  return RB(0x5a49 + o);
}

/* 0000:aeb1 ZF: both fighters at the same x */
static bool f_0000_aeb1(void) { return RB(0x5a47) == RB(0x5a48); }

/* 0000:ab98 break the clinch: both fighters back to move 1 */
static void f_0000_ab98(void) {
  if (RB(0x5a3c) == 0) return;
  WB(0x5a3c, 0);
  for (int bx = 1; bx >= 0; bx--) {
    WB(0x5a4f + bx, 1);
    WB(0x5a49 + bx, 1);
    WB(0x5a4b + bx, 0);
  }
}

/* 0000:ade9 damage al to fighter bx; at 0 he goes down: the fight is decided. */
static void f_0000_ade9(unsigned bx, uint8_t al) {
  uint8_t h = RB(0x5a53 + bx);
  WB(0x5a53 + bx, h - al);
  if (h > al) return;                    /* ja: still standing */
  WB(0x5a53 + bx, 0);
  if (RB(0x5a3e) != 0) return;
  WB(0x5a46, RB(0x5a3c));
  WB(0x5a3f, bx);
  f_0000_ab98();
  f_0000_ae68(0xff, 9);
  WB(0x5a3e, 1);
  WB(0x5a40, 0x41);
  WB(0x5a45, 1);
  WW(0x5a34, 0xf0);
  f_0000_c448();
  unsigned w = (RB(0x5a3f) ^ 1u) & 1u;   /* the winner */
  if (RB(RW(0x5922 + 2 * w) + 0x17) < 4) music_cc22("FGT_WIN.MUS", true);  /* DS:9424 */
  else music_cc22("FGT_LOST.MUS", true);                                     /* DS:bd40 */
}

/* 0000:adcf fighter bp hits the other: (attack - defence) / 4 + 0x14 */
static void f_0000_adcf(void) {
  unsigned bx = RW(0x5a38) & 1;
  uint8_t a = RB(0x0a8a + s_bp), d = RB(0x0a8c + bx);
  uint8_t al = a >= d ? (uint8_t)(a - d) : 0;
  al = (uint8_t)((al >> 2) + 0x14);
  f_0000_ade9(bx, al);
}

/* 0000:aeb9 human input -> new move (0xff = none) */
static uint8_t f_0000_aeb9(void) {
  unsigned bp = s_bp;
  if (RB(0x5a3e) != 0) {                 /* someone is down */
    if (RB(0x5a43) == 0) return 1;
    if (!f_0000_aeb1()) return 1;
    if (RSB(0x5a49 + bp) >= 0x0e) return 0x0e;
    if (RB(0x5fc2) == 0) return 1;
    return 0x0e;
  }
  if (RB(0x5fc2) != 0 && RSB(0x5fd1) >= 0x0a) { /* A held: toward the other = grab */
    int8_t al = RSB(0x5fc6);
    if (bp) al = (int8_t)-al;
    if (al > 0) return 4;
  }
  if (RB(0x5fc8) != 0) return RSB(0x5fc7) < 0 ? 2 : 3; /* A pressed: up = 2, else 3 */
  uint8_t bl = RB(0x5fc4);
  if (RB(0x0abd) == 0) return RB(0x0aa2 + bl);
  if (bp) bl = RB(0x0ab4 + bl);          /* keyboard: one move per key press */
  uint8_t al = RB(0x0aab + bl);
  if (RB(0x5a55 + bp) != al) { WB(0x5a55 + bp, al); return al; }
  return 0xff;
}

/* 0000:af46 read fighter rec's controller: 0 = human (controller copy at DS:5fc2),
 * 1 = CPU (controller fields cleared). DS:0abd = keyboard controller. */
static uint8_t f_0000_af46(unsigned rec) {
  WB(0x0abd, 0);
  uint8_t al = 0;
  if (rec != 0 && RB(rec) != 0) {
    al = RB(rec + 0x17);
    if (al < 4) {
      if (al >= 2) WB(0x0abd, 1);
      f_0dfe_afce(al);
      return 0;
    }
    al = 1;
  }
  WB(0x5fc2, 0);
  WB(0x5fc4, 0);
  WB(0x5fc6, 0);
  WB(0x5fcb, 0);
  WB(0x5fc8, 0);
  WB(0x5fc9, 0);
  return al;
}

/* 0000:af91 CPU fighter: 1 in 4 ticks answer the other's move (DS:26e6), walk DS:26f8.
 * (The original tests ZF of `sub bh,bh` before the rand, so the rand always happens.) */
static void f_0000_af91(void) {
  unsigned bp = RW(0x5a36) & 1;
  WB(0x5a42, 0xff);
  unsigned bx = RB(0x5a49 + bp);
  if ((msc_rand() & 3) == 0) {
    unsigned o = RW(0x5a38) & 1;
    bx = RB(0x26e6 + RB(0x5a49 + o));
    WB(0x5a42, bx);
  }
  uint8_t al = RB(0x26f8 + bx);
  if (bp != 0) al = (uint8_t)-al;
  WB(0x5fc6, al);
}

/* 0000:abbd one fighter (al) */
static void f_0000_abbd(unsigned who) {
  WW(0x5a36, who & 1);
  WW(0x5a38, (who & 1) ^ 1);
  unsigned rec = RW(0x5922 + 2 * (who & 1));
  WB(0x5a41, f_0000_af46(rec));
  if (RB(0x5a41)) f_0000_af91();
  unsigned bp = s_bp = RW(0x5a36) & 1;
  uint8_t al = RB(0x269e + RB(0x5a49 + bp));
  if (!(al & 0x80)) {
    bool set = false;
    if (RB(0x5a41) == 0) {
      if (al == 1 || al == 2) {          /* ac0f / ac39 */
        bool go = false;
        if (RB(0x0abd) != 0) {
          uint8_t bl = RB(0x5fc4);
          if (bp) bl = RB(0x0ab4 + bl);
          if (bl == 2 || bl == 4) go = true;
        }
        if (!go && RB(0x5fc8) != 0) go = true;
        if (go) { al = al == 1 ? 7 : 0x10; set = true; }
      } else {
        al = f_0000_aeb9();
        set = !(al & 0x80);
      }
    } else {
      al = RB(0x5a42);
      set = !(al & 0x80);
    }
    if (set) f_0000_adb3(bp, al);
  }

  /* ac66 */
  WB(0x5a32, 1);
  uint8_t bl;
  if (!f_0000_ae98(bp, &bl)) {
    switch (bl) {
    case 2:
      if (!f_0000_aeb1()) break;
      if (f_0000_ae82() != 0) { f_0000_ae68(0xff, 5); f_0000_adcf(); }
      else f_0000_ae68(0xff, 0x0a);
      break;
    case 3:
      if (!f_0000_aeb1()) break;
      if (f_0000_ae82() == 1) f_0000_ae68(0xff, 0x0b);
      else { f_0000_ae68(0xff, 6); f_0000_adcf(); }
      break;
    case 4:
      if (!f_0000_aeb1()) {
        if (RB(0x5fc2) != 0) WB(0x5a32, 0); /* keep reaching while A is held */
        break;
      }
      if (f_0000_ae82() == 0) { f_0000_ae68(0xff, 0x0a); break; }
      WB(0x5a3b, 0x3c);                  /* clinch */
      WB(0x5a3d, bp);
      WB(0x5a3c, RB(0x5a3c) + 1);
      f_0000_ae68(0x0d, 0x0c);
      break;
    case 7:
      f_0000_ae68(0xff, 8);
      f_0000_adcf();
      break;
    case 9:
      WB(0x5a32, 0);
      WB(0x5a45, 1);
      WB(0x5a43, 1);
      break;
    case 0x0e:
      WB(0x5a4f + bp, 0x0f);
      f_0000_ae68(0xff, 0x11);
      break;
    default:
      break;
    }
  }

  /* ad36: move timer */
  if (RB(0x5a32) != 0) {
    int r = RSB(0x5a4b + bp) - RSB(0x0a88 + bp);
    WB(0x5a4b + bp, (uint8_t)r);
    if (r < 0) f_0000_ae68(RB(0x5a4f + bp), 0xff);
  }
  /* ad50: walking */
  bl = RB(0x5a49 + bp);
  if (RB(0x26b0 + bl) != 0) {
    uint8_t d = RB(0x0a86 + bp);
    bool input = true;
    if (RB(0x5a3e) != 0) {               /* after the knock-down: drift apart unless steered away */
      input = false;
      if (RB(0x5a45) != 0 && RB(0x5fc6) != 0 && ((RB(0x5fc6) ^ d) & 0x80)) input = true;
    }
    if (input) {
      d = RB(0x5fc6);
      if (RB(0x0abd) != 0 && RB(0x5fc7) != 0) d = 0;
    }
    uint8_t x = (uint8_t)(d + RB(0x5a47 + bp));
    if (x < 0x30) x = 0x30;
    if (x > 0x4c) x = 0x4c;
    WB(0x5a47 + bp, x);
  }
  if (RB(0x5a41) == 0) f_0dfe_b217();
}

/* 0000:ab7e count steps for the walk animation */
static void f_0000_ab7e(unsigned bx) {
  uint8_t al = RB(0x5a47 + bx) & 0xfc, ah = RB(0x5a4d + bx) & 0xfc;
  WB(0x5a4d + bx, al);
  if (al != ah) WB(0x5a51 + bx, RB(0x5a51 + bx) + 1);
}

/* 0000:aafa both fighters, in random order; they never pass each other */
static void f_0000_aafa(void) {
  unsigned al = RB(0x5a3f) ^ 1u;
  if (RB(0x5a3e) == 0) al = (unsigned)msc_rand();
  WB(0x5a3a, al & 1);
  if (RB(0x5a3b) != 0) {
    WB(0x5a3b, RB(0x5a3b) - 1);
    if (RB(0x5a3b) == 0) f_0000_ab98();
  }
  al = RB(0x5a3d) ^ 1u;
  if (RB(0x5a3c) == 0) al = (unsigned)msc_rand();
  al &= 1;
  f_0000_abbd(al);
  f_0000_abbd(al ^ 1);
  unsigned bx = RB(0x5a3a);
  uint8_t x = RB(0x5a47 + bx);
  if (RB(0x5a3e) != 0) x = RB(0x5a47 + (bx ^ 1));
  if (RB(0x5a3c) != 0 || RB(0x5a48) < RB(0x5a47)) {
    WB(0x5a47, x);
    WB(0x5a48, x);
  }
  for (int i = 1; i >= 0; i--) f_0000_ab7e((unsigned)i);
}

/* --- 0000:a9e5 fight_tick ------------------------------------------------------- */
void f_0000_a9e5(void) {
  WB(0x5a44, RB(0x5a44) + 1);
  f_0000_aafa();
  WW(0x5653, RW(0x5a47));
  WW(0x5655, RW(0x5a49));
  WW(0x5657, RW(0x5a4b));
  WW(0x5659, RW(0x5a51));
  bool end = false;
  if (RB(DS_DEMO) != 0) {
    if (RW(0x5a34) == 0) end = true;
    else WW(0x5a34, RW(0x5a34) - 1);
  }
  if (!end) {
    if (RB(0x5a45) == 0) goto out;
    WB(0x5a40, RB(0x5a40) - 1);
    if (RSB(0x5a40) > 0) goto out;
  }
  if (RB(DS_DEMO) != 0) {                /* a demo fight ends the demo */
    WB(DS_MATCH_EXIT, 1);
    WB(DS_SIM_ENABLED, 0);
    WB(0x599b, 1);
    goto out;
  }
  if (RB(0x08f0) != 2)                   /* the fighting penalty (b8e3 by phase 9 of the sim) */
    WB(0x5a19, RB(0x2688 + (msc_rand() & 3)) | 0x40);
  {
    uint8_t a = RB(0x5a53), b = RB(0x5a54);
    uint8_t al = a >= b ? (uint8_t)(a - b) : (uint8_t)(b - a);
    al = (uint8_t)(al / 0x17);
    if (RSB(0x08f1) < 0x0c) {
      al >>= 1;
      if (RSB(0x08f1) < 6) al >>= 1;
    }
    WW(0x594a, (unsigned)(uint8_t)(al + 1) * 10u);
  }
  WB(0x53f8, RB(0x090e) ? 5 : 0);
  WB(0x53fa, 1);
  WB(0x53f9, 0);
  WB(0x53fb, 1);
  WB(DS_PHASE, 9);
  WB(0x5a1b, 0);
  WW(0x5948, 0x14);
  if (RB(0x5a3f) == 0) {                 /* DS:5922 = the winner, 5924 = the loser */
    unsigned si = RW(0x5922);
    WW(0x5922, RW(0x5924));
    WW(0x5924, si);
  }
  {
    unsigned bx = RW(0x5924);
    WB(bx + 0x15, RB(bx + 0x15) | 0x40);
    uint8_t al = RB(bx + 0x23);
    if (RB(bx + 0x1d) != 0) al = (uint8_t)(al + 0x14);
    WB(0x595f + al, 0x8c);
  }
out:
  WB(0x565b, 1);
}

/* --- assets (627c: FIGHT bank -> DS:9644, frame table DS:bd50 from DS:02a4; picture DS:ad92) --- */

typedef struct { const Sprite *spr; bool mirrored; } Frame;

#define NUM_FIGHT_FRAMES 0x44
static SpriteBank s_bank;
static Picture    s_pic;
static Frame      s_frames[NUM_FIGHT_FRAMES];
static int        s_num_frames;
static bool       s_loaded, s_load_failed;

/* 0dfe:a260 (as in match_render.c): ' ' skipped, '\r' mirrored copies follow, '\n' normal. */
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
  SDL_snprintf(path, sizeof path, "%sFIGHT.PMS", match_sim_data_dir());
  if (!bank_load(&s_bank, path)) { s_load_failed = true; return false; }
  SDL_snprintf(path, sizeof path, "%sFIGHT.PMC", match_sim_data_dir());
  if (!pic_load(&s_pic, path)) { bank_free(&s_bank); s_load_failed = true; return false; }
  s_num_frames = frame_table(&s_bank, 0x02a4, s_frames, NUM_FIGHT_FRAMES);
  if (s_num_frames != NUM_FIGHT_FRAMES)
    SDL_Log("match_fight: %d fight frames (expected %d)", s_num_frames, NUM_FIGHT_FRAMES);
  s_loaded = true;
  return true;
}

/* --- 0000:627c fight_intro (frame loop) ------------------------------------------- */

static char     s_vs[0x80];
static const char *s_taunt = "";
static uint32_t s_intro_end;
static uint8_t  s_saved_sim;

/* 0000:8368 player name: roster entry (837e) + 0x0b */
static const char *player_name(unsigned p) {
  unsigned s = (RB(p + 0x1d) ? RW(0x08fe) : RW(0x08fc)) + (unsigned)(0x16 * RB(p + 0x23)) + 3u;
  return (const char *)&g_ds[(s + 0x0b) & 0xffff];
}

/* 0000:67ea remap_lut_init (MCGA): DS:994c[i] = i */
static void f_0000_67ea(void) {
  for (unsigned i = 0; i < 0x100; i++) WB(0x994c + i, i);
}

static void intro_begin(void) {
  s_saved_sim = RB(DS_SIM_ENABLED);
  WB(DS_SIM_ENABLED, 0);
  WB(0xbab2, 1);                         /* (cleared at the end: "627c running") */
  /* 66e2: rink assets and songs freed, music off. The port keeps the rink loaded. */
  WB(0xaa84, 0);
  WB(0xad90, 0);
  music_stop();
  const char *a = player_name(RW(0x5922)), *b = player_name(RW(0x5924));
  if (msc_rand() & 1) { const char *t = a; a = b; b = t; }
  snprintf(s_vs, sizeof s_vs, "%s\nvs.\n%s", a, b);
  unsigned i = (unsigned)(((msc_rand() & 0xff) * 0x2d) >> 8);
  s_taunt = (const char *)&g_ds[RW(0x0418 + 2 * i)];
  f_0000_67ea();
  load_assets();                         /* 6568 back buffers, FIGHT bank + picture, 3 songs */
  s_intro_end = ds_u32(DS_TICKS) + INTRO_TICKS;
}

static void intro_end(void) {
  WB(0xad10, 1);
  WB(DS_SIM_ENABLED, s_saved_sim);
  music_cc22("FIGHT.MUS", true);         /* cc22(DS:a8c8, 1) */
  WB(0xad90, 1);
  WB(0xbab2, 0);
}

static void intro_draw(void) {
  vid_clear(0);                          /* 0dfe:d2fb */
  ui_prompt(0xa0, 0x64, s_vs);           /* 0dfe:a748 */
  ui_prompt(0xa0, 0xa0, s_taunt);        /* 0dfe:a760 */
}

bool match_fight_frame(void) {
  if (RB(0xbab2) != 0) {                 /* intro up */
    if (ds_u32(DS_TICKS) < s_intro_end) { intro_draw(); return true; }
    intro_end();
    return false;
  }
  if (RB(0x58e4) == 7) {
    if (RB(0xad10) == 0) { intro_begin(); intro_draw(); return true; }
    return false;
  }
  if (RB(0xad10) != 0) {                 /* back from the fight: 5b74 -> 676c, 5c4c -> 67ea */
    WB(0xad10, 0);
    WB(0xad90, 0);
    music_stop();
    f_0000_67ea();
    WB(0xaa84, 1);
    WB(0x5683, 1);
  }
  return false;
}

/* --- 0000:afce fight_draw (view 2) ------------------------------------------------ */

/* Port extra (team_colors.c): each fighter's jersey palette; the fight sprites' jersey ramp
 * is 0x16..0x1b. s_team_side is the side f_0000_2512 chose (-1 = none). */
static uint32_t s_team_pal[2][256];
static int s_team_side = -1;

/* 0000:2512 team_color_remap (MCGA), as in match_render.c; in the fight view the colours
 * 0x16..0x1b are swapped with DS:008a[]. Port extra: with team colours on, the team's
 * jersey palette instead of the remap. */
static void f_0000_2512(unsigned rec) {
  WB(0xbad8, 0);
  WW(0x6030, 0);
  s_team_side = -1;
  if (RSB(rec + 0x17) < 4) WB(0xbad8, 1);
  uint8_t team = RB(rec + 0x1d);
  if (team >= 2) return;
  if (g_opt_team_colors) {
    team_colors_palette(team, 0x16, s_team_pal[team]);
    /* the swap partners DS:008a[0x16..0x1b] (fa fb fc fd 26 27) are the other
     * fighter's jersey ramp in these sprites */
    for (unsigned c = 0x16; c < 0x1c; c++)
      s_team_pal[team][RB(0x8a + c)] = team_side_color(team ^ 1, (int)(c - 0x16));
    s_team_side = team;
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

/* 0dfe:c62a on the 320x200 screen: left = x - hot_x (w - hot_x for a mirrored copy),
 * clamped to >= 0 and even; top = y - hot_y. */
static void screen_frame(const Frame *f, int x, int y, unsigned remap_ds, int team_side) {
  if (!f || !f->spr) return;
  const Sprite *s = f->spr;
  int hot = f->mirrored ? s->w - s->hot_x : s->hot_x;
  int rx = x - hot;
  if (rx < 0) rx = 0;
  rx &= ~1;
  const uint8_t *remap = (remap_ds == 0x994c && (s->flags & 0x8000)) ? &g_ds[0x994c] : NULL;
  int ox = VID_ORIGIN_X();
  if (team_side >= 0 && (s->flags & 0x8000)) sprite_set_palette(s_team_pal[team_side]);
  sprite_blit(s, ox + rx, y - s->hot_y, f->mirrored, remap, ox, 0, ox + VID_BASE_W, VID_H);
  sprite_set_palette(NULL);
}

static uint16_t s_seen_frame;

static void f_0000_afce(void) {
  struct { unsigned idx, x, remap; int team; uint8_t depth; } e[64];
  unsigned n = 0;
  if (RB(0x58e3) == 0) return;
  if (RW(0xbaa4) != s_seen_frame) {      /* once per drawn sim frame, as the original */
    s_seen_frame = RW(0xbaa4);
    WB(0x5aa4, RB(0x5aa4) + 1);
    if (RB(0x5aa4) >= 3) WB(0x5aa4, 0);
  }
  for (int f = 1; f >= 0; f--) {
    WW(0x6030, 0);
    f_0000_2512(RW(0x5922 + 2 * (unsigned)f));
    uint8_t x = RB(0x58db + (unsigned)f);
    if (f) x = (uint8_t)(x + RB(0x272e + RB(0x58dd + 1)));
    unsigned sx = (unsigned)(x & 0xfc) << 1;
    uint8_t mv = RB(0x58dd + (unsigned)f);
    int8_t dh = RSB(0x58df + (unsigned)f);
    uint8_t dl = RB(0x58e1 + (unsigned)f);
    unsigned bx = RW(0x270a + 2u * mv);
    for (int guard = 0; dh < RSB(bx) && guard < 64; guard++) { /* entry by timer threshold */
      bx++;
      while (RB(bx) != 0) bx++;
      bx++;
    }
    for (;;) {
      bx++;
      uint8_t al = RB(bx);
      if (al == 0) break;
      if (al == 0xff) al = (uint8_t)((dl & 1) + 0x13);
      if (al == 0x18) al = (uint8_t)(al + RB(0x5aa4));
      al--;                              /* 0000:b07f */
      if (al & 0x80) continue;
      if (n >= 64) continue;
      e[n].depth = RB(0x2740 + al);
      e[n].idx = al + (f ? 0x22u : 0u);
      e[n].remap = RW(0x6030);
      e[n].team = s_team_side;
      e[n].x = sx;
      n++;
    }
  }
  /* 0000:b0b3: draw by depth DS:2740 ascending (signed), 0x80 = drawn */
  if (n == 0) return;
  uint8_t al = 0x81;
  do {
    uint8_t ah = 0x7f;
    for (unsigned i = 0; i < n; i++) {
      uint8_t bl = e[i].depth;
      if (bl == 0x80) continue;
      if (al == bl) {
        WW(0x6030, e[i].remap);
        if (e[i].idx < (unsigned)s_num_frames) screen_frame(&s_frames[e[i].idx], (int)e[i].x, 0xaa, e[i].remap, e[i].team);
        e[i].depth = 0x80;
      } else if ((int8_t)bl < (int8_t)ah) {
        ah = bl;
      }
    }
    al = ah;
  } while (al != 0x7f);
  WW(0x6030, 0);
}

void match_fight_draw(void) {
  if (RB(0xad10) == 0 || !load_assets()) return;  /* 06c2 view 2 without 627c: nothing */
  pic_apply_palette(&s_pic);             /* 7824(DS:5cc2) = the palette of FIGHT */
  vid_clear(0);
  pic_blit(&s_pic, 0, VID_ORIGIN_X(), s_pic.w);
  f_0000_afce();
}
