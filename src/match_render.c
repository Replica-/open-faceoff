/* Match rendering: frame tables, sprite frame choice, camera, rink + sprites, HUD.
 * See match.h for the conventions and docs/match.md section 3.
 *
 *   0dfe:a260  frame_table_build   name list -> far ptr table (here: Frame[])
 *   0dfe:a3e8  sprite_mirror_copy  (here: the `mirrored` flag; drawn by sprite_blit)
 *   0000:5c4c  load_players_bank   PLAYERS bank, frame tables, single sprites
 *   0000:67ea  remap_lut_init      DS:994c = identity (MCGA)
 *   0000:8f60  player_sprite_frame (+ helpers 92e6, 92fc)
 *   0000:09d2  world_to_rink_x,  0000:0a22 world_to_rink_y
 *   0000:0ece  camera_target_update (sim side), 0000:8f03, 0000:1a58 camera_scroll_update
 *   0000:06c2  match_render, 0000:20a2 draw_rink_sprites, 0000:244a puck_draw_pos,
 *   0000:2512  team_color_remap, 0000:1fa2 foreground (corner) pieces
 *   0000:0678  HUD dispatch, 0000:0b5e scoreboard_draw, 0000:0ce8 digit string
 *
 * Port model: the original draws one frame per sim tick from the snapshot DS:565e. Here
 * match_render() is called at the display rate. The camera step 1a58 runs once per new
 * snapshot; positions (players x/y, puck x/y/z) and the camera scroll are interpolated
 * between `prev` and the current snapshot. The faithful routines run on g_ds: the snapshot
 * block is saved, the interpolated positions are written into it, the frame is drawn
 * (244a overwrites the puck x/y with rink coordinates, as in the original), then the block
 * is restored.
 *
 * Coordinates: sprites are placed in rink-picture coordinates (848x200 MAINRINK) as with
 * 0dfe:c617 (left edge = x - hot_x, clamped to >= 0, rounded down to even). The visible
 * window is g_fb.width wide, centred on the original 320-px window 9a8e..9a8e+320 and clamped
 * to the picture; screen row = rink row - a62c + 0x36 (0 in the full-screen mode 5).
 *
 * The HUD extras (team panels 1066, 8172, 198a, on-ice text 0d64/0e2e) are in match_hud.c.
 *
 * Not ported: shot cam (view 1) and fight (view 2) screens,
 * the back-buffer column refresh in 1a58 (1e23..1f95, incl. setting DS:5997 in jump-scroll
 * mode), the "skip redraw after 5 frames in a faceoff" shortcut of 06c2, and the
 * CGA/EGA/Tandy paths. */
#include "match.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "assets.h"
#include "team_colors.h"
#include "video.h"

static void apply_rink_palette(void);

/* --- assets / frame tables ------------------------------------------------ */

typedef struct {
  const Sprite *spr;
  bool mirrored;  /* pre-mirrored copy (0dfe:a3e8) */
  bool mode2;     /* bit 15 of the far ptr offset ('\x06' in the name list); unused so far */
} Frame;

#define MAX_PLAYER_FRAMES 0x80
#define NUM_PLAYER_FRAMES 0x72

static Picture    s_rink;
static SpriteBank s_players;
static bool       s_loaded;
static Frame      s_player_frames[MAX_PLAYER_FRAMES]; /* DS:9db0 */
static Frame      s_misc_frames[16];                  /* DS:8f8e */
static Frame      s_ref_frames[16];                   /* DS:9356 */
static Frame      s_corner_frames[8];                 /* DS:bd26 */
static int        s_num_player_frames, s_num_misc_frames, s_num_ref_frames, s_num_corner_frames;
static const Sprite *s_puck, *s_thex, *s_pksh, *s_sbrd, *s_ebar, *s_prd[4], *s_dig[10];

/* 0dfe:a260: parse the name list at DS:names into out[]. 4-char names, ' ' skipped,
 * '\r' = following entries are mirrored copies (a3e8), '\n' = normal again, 0x06 = mode 2.
 * A missing sprite gives a NULL entry. Returns the number of entries. */
static int f_0dfe_a260(const SpriteBank *bank, unsigned names, Frame *out, int cap) {
  int mode = 0, n = 0;
  unsigned si = names;
  while (ds_u8(si) != 0) {
    uint8_t c = ds_u8(si);
    if (c == ' ') { si++; continue; }
    if (c == '\r') { mode = 1; si++; continue; }
    if (c == '\n') { mode = 0; si++; continue; }
    if (c == 0x06) { mode = 2; si++; continue; }
    char name[5];
    for (int k = 0; k < 4; k++) name[k] = (char)ds_u8(si + k);
    name[4] = 0;
    const Sprite *s = bank_find(bank, name);
    if (n < cap) {
      out[n].spr = s;
      out[n].mirrored = s && mode == 1;
      out[n].mode2 = s && mode == 2;
    }
    n++;
    si += 4;
  }
  return n < cap ? n : cap;
}

/* 0000:67ea (MCGA path): DS:994c[i] = i. */
static void f_0000_67ea(void) {
  for (unsigned i = 0; i < 0x100; i++) ds_w8(0x994c + i, i);
}

static const Sprite *single(const char *name) {
  const Sprite *s = bank_find(&s_players, name);
  if (!s) SDL_Log("match_render: sprite %s missing", name);
  return s;
}

bool match_render_load(const char *data_dir) {
  if (s_loaded) return true;
  char path[1100];
  /* 0000:6138 load_mainrink */
  SDL_snprintf(path, sizeof path, "%sMAINRINK.PMC", data_dir);
  if (!pic_load(&s_rink, path)) return false;
  ds_w16(0xba58, (unsigned)s_rink.w);
  /* 0000:5c4c load_players_bank */
  SDL_snprintf(path, sizeof path, "%sPLAYERS.PMS", data_dir);
  if (!bank_load(&s_players, path)) { pic_free(&s_rink); return false; }
  s_num_player_frames = f_0dfe_a260(&s_players, 0x0526, s_player_frames, MAX_PLAYER_FRAMES);
  s_num_misc_frames   = f_0dfe_a260(&s_players, 0x023e, s_misc_frames, 16);
  s_num_ref_frames    = f_0dfe_a260(&s_players, 0x026c, s_ref_frames, 16);
  s_puck = single("puck");
  s_thex = single("thex");
  s_pksh = single("pksh");
  s_sbrd = single("sbrd");
  s_ebar = single("ebar");
  s_prd[0] = NULL;
  s_prd[1] = single("prd1");
  s_prd[2] = single("prd2");
  s_prd[3] = single("prd3");
  s_num_corner_frames = f_0dfe_a260(&s_players, 0x3382, s_corner_frames, 8);
  for (int i = 0; i < 10; i++) {
    char name[5] = { 'd', 'i', 'g', (char)('0' + i), 0 };
    s_dig[i] = single(name);
  }
  f_0000_67ea();
  if (s_num_player_frames != NUM_PLAYER_FRAMES)
    SDL_Log("match_render: %d player frames (expected %d)", s_num_player_frames, NUM_PLAYER_FRAMES);
  (void)s_ebar; (void)s_num_misc_frames; /* loaded like the original; not drawn here */
  ds_w8(0xaa84, 1); /* 0000:5b74: assets loaded */
  apply_rink_palette();
  s_loaded = true;
  return true;
}

void match_render_free(void) {
  if (!s_loaded) return;
  pic_free(&s_rink);
  bank_free(&s_players);
  memset(s_player_frames, 0, sizeof s_player_frames);
  memset(s_misc_frames, 0, sizeof s_misc_frames);
  memset(s_ref_frames, 0, sizeof s_ref_frames);
  memset(s_corner_frames, 0, sizeof s_corner_frames);
  ds_w8(0xaa84, 0);
  s_loaded = false;
}

/* --- 0000:8f60 player_sprite_frame ----------------------------------------- */

static unsigned s_rec; /* bp = player record */
static uint8_t R(unsigned off) { return ds_u8(s_rec + off); }

/* 0000:92e6: bl stays if the (backwards-corrected) facing + 0x46 is negative, else bl = 0.
 * This picks the offset to the mirrored half of a frame group. */
static uint8_t f_0000_92e6(uint8_t bl) {
  uint8_t bh = R(1);
  if (R(0x15) & 4) bh ^= 0x80;
  bh = (uint8_t)(bh + 0x46);
  if (!(bh & 0x80)) bl = 0;
  return bl;
}

/* 0000:92fc (it also leaves al = facing; no caller uses it) */
static uint8_t f_0000_92fc(void) {
  ds_w8(0xb320, 1);
  uint8_t bl = (uint8_t)(f_0000_92e6(3) + 0x54);
  uint8_t al = R(1);
  if (al >= 0x14 && al <= 0x6c) bl = (uint8_t)(bl + 0xfa);
  return bl;
}

/* 0000:8f60: frame index (into DS:9db0, or DS:9356 for the referee) for the record at `rec`.
 * Hand-written asm in the original; transcribed register by register. */
static int f_0000_8f60(unsigned rec) {
  uint8_t al, ah, bl = 0, cl, ch = 0;
  uint16_t bx;
  int b;
  s_rec = rec;
  al = R(0);
  ah = R(0x14);
  cl = R(1);
  if (R(0x1e) == 0x0c) goto L927b;
  if (R(0x15) & 0x40) {
    bl = (uint8_t)(f_0000_92e6(3) + 0x50);
    ds_w8(0xb320, 1);
    goto L92df;
  }
  if (R(0x15) & 0x20) goto L9216;
  if (ds_u8(0x58e4) == 5) {
    ch = R(0x1d);
    if (ds_u8(0x5996) == ch) goto L92c3;
  }
  /* 8faf */
  if (ds_u8(0x58e4) == 8) goto L8fd3;
  if (ds_u8(0x58e4) != 9) goto L8fff;
  if (R(0x1e) == ds_u8(ds_u16(0x5922) + 0x1e) && ds_u16(0x5948) == 0) goto L92c3;
L8fd3:
  if (R(0x1e) == ds_u8(ds_u16(0x5922) + 0x1e) || R(0x1e) == ds_u8(ds_u16(0x5924) + 0x1e)) {
    if (!(R(0x15) & 1) && R(0x16) == 0) {
      bl = (uint8_t)(f_0000_92e6(1) + 0x5c);
      goto L92df;
    }
  }
L8fff:
  if (al == 1 || al == 3) goto L9010;
  goto L9117;

L9010: /* skating / idle */
  if (R(0x15) & 4) cl ^= 0x80;
  if (ds_u8(0x567f) == R(0x1e)) goto L90d9;
  if ((int8_t)ds_u8(0x58e4) < 4 && R(0x16) == 0) goto L90d9;
  if (!(R(0x15) & 8)) goto L907f;
  if (R(0x16) != R(0x2d)) goto L9094;
  al = (uint8_t)(R(0x19) - R(1));
  if ((int8_t)al > 8) goto L904d;
  if ((int8_t)al >= -8) goto L9094;
L904d: /* turning: shl ax,1; and ah,1 -> ah = sign of the turn */
  ah = (uint8_t)(((ah << 1) | (al >> 7)) & 1);
  al = cl;
  if (R(0x15) & 4) { ah |= 2; al = (uint8_t)(al + 0x80); }
  bx = ds_u16(0x776 + ah * 2u);
  al = (uint8_t)((uint8_t)(al + 0x10) >> 5);
  al = ds_u8(bx + al);
  if (al & 0x80) goto L9094;
  bl = al;
  goto L92df;
L907f: /* gliding */
  bl = 0x6e;
  al = (uint8_t)(cl + 0x1f);
  if (al < 0x3e) goto L92df;
  bl++;
  al = (uint8_t)(al + 0x80);
  if (al < 0x3e) goto L92df;
L9094: /* striding without the puck: DS:07aa base, DS:0756 cycle tables */
  ch = ah;
  bl = (uint8_t)((uint8_t)(cl + 0x10) >> 5);
  cl = (uint8_t)(ds_u8(0x7aa + bl) + 0x18);
  bx = ds_u16(0x756 + bl * 2u);
  al = (uint8_t)(ch >> 1);
  if (ds_u8(0x58e4) == 4) {
    ah = R(0x2d);
    if (ah != R(0x24)) goto L90c9;
  }
  al >>= 1;
L90c9:
  while (al >= 6) al -= 6;
  al = ds_u8(bx + al);
  bl = (uint8_t)(cl + al);
  goto L92df;
L90d9: /* with the puck (or standing): DS:07b2 base, DS:0766 cycle tables */
  ch = ah;
  bl = (uint8_t)((uint8_t)(cl + 0x10) >> 5);
  cl = (uint8_t)(ds_u8(0x7b2 + bl) + 0x30);
  bx = ds_u16(0x766 + bl * 2u);
  al = (uint8_t)(ch >> 1);
  if (R(0x16) == 0) {
    al = 0;
  } else {
    while (al >= 6) al -= 6;
    al = ds_u8(bx + al);
  }
  bl = (uint8_t)(cl + al);
  goto L92df;

L9117: /* other actions */
  if (al == 7) {
    bl = f_0000_92fc();
    if ((int8_t)ah >= 2) {
      bl++;
      if ((int8_t)ah >= 4) bl++;
    }
    goto L92df;
  }
  if (al == 9) { bl = (uint8_t)(f_0000_92e6(1) + 0x5a); goto L92df; }
  if (al == 5) {
    bl = f_0000_92fc();
    if (ah >= 2) bl = (uint8_t)(bl + 2);
    goto L92df;
  }
  if (al == 6) {
    bl = f_0000_92fc();
    bl++;
    if (ah >= 2) bl++;
    goto L92df;
  }
  if (al == 0x0b && ds_u8(0x5991) >= 7) {
    bl = (uint8_t)(((ds_u8(0x5ab7) ^ 1) ? 6 : 0) + 0x62);
    if (ah < 7) goto L92df;
    bl++;
    if (ah < 9) goto L92df;
    bl++;
    goto L92df;
  }
  if (al == 0x0c) {
    if (ds_u8(0x5991) >= 7) {
      bl = (uint8_t)(((ds_u8(0x5ab7) ^ 1) ? 6 : 0) + 0x64);
      if (ah < 1) goto L92df;
      bl++;
      if (ah < 3) goto L92df;
      bl++;
      if (ah < 4) goto L92df;
      bl++;
      goto L92df;
    }
    if (cl <= 0x28) { bl = 0x70; goto L92df; }
    if (cl < 0x58) goto L91df;
    if (cl <= 0xa8) { bl = 0x71; goto L92df; }
    if (cl >= 0xd8) { bl = 0x70; goto L92df; }
    goto L9010;
  }
L91df:
  if (al == 2) {
    if (cl <= 0x28) { bl = 3; goto L92df; }
    if (cl < 0x58) goto L9204;
    if (cl <= 0xa8) { bl = 0; goto L92df; }
    if (cl >= 0xd8) { bl = 3; goto L92df; }
    goto L9010;
  }
L9204:
  if (al == 8) { bl = (uint8_t)(f_0000_92e6(1) + 0x70); goto L92df; }
  goto L9010;

L9216: /* flags & 0x20 */
  if (al == 0x0e) goto L9253;
  if (al == 0x0f) goto L923a;
  al = R(1);
  b = 6;
  for (;;) {
    if (al >= ds_u8(0x7ba + b)) break;
    b--;
    if (b <= 0) break;
  }
  bl = (uint8_t)b;
  if (bl >= 6) bl = 0;
  bl = (uint8_t)(bl + 8);
  goto L92df;
L923a:
  bl = (uint8_t)(f_0000_92e6(2) + 0x15);
  if (R(1) <= 0x76 && R(1) >= 0x0a) bl--;
  goto L92df;
L9253:
  bl = (uint8_t)(f_0000_92e6(3) + 0x0f);
  if (R(1) <= 0x76 && R(1) >= 0x0a) { bl--; goto L92df; }
  if (ds_u8(0x5a16) == 0) goto L92df;
  if (ah >= 2) bl++;
  goto L92df;

L927b: /* referee (DS:9356) */
  bl = 7;
  if (ds_u8(0x58e4) == 2) goto L92df;
  if (al > 3) {
    bl = 8;
    if (ah < 2) goto L92df;
    bl++;
    if (ah < 4) goto L92df;
    bl++;
    goto L92df;
  }
  bl = f_0000_92e6(3);
  ah = (uint8_t)((ah >> 1) & 3);
  if (ah == 3) ah = 1;
  bl = (uint8_t)(bl + ah);
  if (R(0x16) != 0) goto L92df;
  if (R(1) < 0x90) goto L92df;
  if (R(1) > 0xf0) goto L92df;
  bl = 6;
  goto L92df;

L92c3:
  bl = f_0000_92e6(2);
  if (R(0x1e) != ds_u8(0x5a1a)) {
    ah = (uint8_t)((ah >> 2) & 1);
    bl = (uint8_t)(bl + ah);
  }
  bl = (uint8_t)(bl + 0x5e);
L92df:
  return bl;
}

/* --- world -> rink transform ---------------------------------------------- */

/* cdq; xor ax,dx; sub ax,dx; sar ax,n; xor ax,dx; sub ax,dx: divide by 2^n toward zero */
static int16_t sdiv_pow2(int16_t v, int n) {
  int32_t a = v < 0 ? -(int32_t)v : v;
  a >>= n;
  return (int16_t)(v < 0 ? -a : a);
}

/* 0000:09d2 world_to_rink_x: x * (0x490 - y/16) / 0x2192 + 0x1a8 (lmul/ldiv, toward zero) */
static int16_t f_0000_09d2(int16_t x, int16_t y) {
  int16_t k = (int16_t)(0x490 - sdiv_pow2(y, 4));
  int32_t p = (int32_t)x * k;
  return (int16_t)(p / 0x2192 + 0x1a8);
}

/* 0000:0a22 world_to_rink_y: 0x77 - (y/128 + y/16) */
static int16_t f_0000_0a22(int16_t y) {
  return (int16_t)(0x77 - (int16_t)(sdiv_pow2(y, 7) + sdiv_pow2(y, 4)));
}

/* --- camera ---------------------------------------------------------------- */

static int16_t abs16(int16_t v) { return (int16_t)(v < 0 ? -v : v); }

/* 0000:0ece camera_target_update (sim side). */
void f_0000_0ece(void) {
  int16_t px, py, lead, old, d, t;
  uint8_t phase = ds_u8(0x565c);
  if (phase == 8 || phase == 9) {
    px = ds_s16(0xad8e);
    py = ds_s16(0xadd6);
    lead = 0;
  } else {
    px = ds_s16(0x53d6);
    py = ds_s16(0x53d8);
    lead = (int16_t)(ds_s16(0x53da) * 2);
  }
  ds_w16(0x53b6, (uint16_t)px);
  ds_w16(0x53b8, (uint16_t)py);
  old = ds_s16(0x939c);
  ds_w16(0x9a84, (uint16_t)(int16_t)(0x6f - sdiv_pow2(py, 6)));
  ds_w16(0x939c, (uint16_t)f_0000_09d2(px, py));
  if (ds_u8(0xbab0) == 0 && lead < 0) lead = 0;
  if (ds_u8(0xbab0) == 1 && lead > 0) lead = 0;
  if (lead > 0x50) lead = 0x50;
  else if (lead < -0x50) lead = -0x50;
  ds_w16(0x9a6e, (uint16_t)(int16_t)(lead + ds_s16(0x939c)));
  d = (int16_t)(ds_s16(0x939c) - old);
  if (abs16((int16_t)(ds_s16(0xbaf2) - d)) > 0x14) {
    if (!(ds_u8(0xbab0) == 0 && d < 0) && !(ds_u8(0xbab0) == 1 && d > 0)) {
      if (ds_u16(0x53b4) == 0) ds_w16(0x53b4, 3);
    }
  }
  if (ds_u16(0x53b4) != 0) {
    ds_w16(0x53b4, ds_u16(0x53b4) - 1u);
    ds_w16(0xbac8, 0x10);
  } else {
    ds_w16(0xbac8, 2);
  }
  t = (int16_t)(d + ds_s16(0xbaf2));
  t = (int16_t)((t + (t < 0)) >> 1); /* cdq; sub ax,dx; sar ax,1 */
  if (t > 0x1e) t = 0x1e;
  ds_w16(0xbaf2, (uint16_t)t);
  int16_t target = ds_u8(0x53f8) == 5 ? 0x64 : 0x7d;
  int16_t v = ds_s16(0x942c);
  if (target > v) {
    v = (int16_t)(v + 3);
    if (target < v) v = target;
  } else if (target < v) {
    v = (int16_t)(v - 3);
    if (target > v) v = target;
  }
  if (v < 0x64) v = 0x64;
  else if (v > 0x7d) v = 0x7d;
  ds_w16(0x942c, (uint16_t)v);
}

/* 0000:8f03: braking point for the smooth scroll. */
static int16_t f_0000_8f03(void) {
  int16_t v = ds_s16(0x943c), b = ds_s16(0xbaf2), acc = ds_s16(0xbac8);
  int32_t p = (int32_t)b * b - (int32_t)v * v;
  int16_t ax;
  if (acc == 4) ax = (int16_t)((int16_t)p >> 2);       /* sar on the low word only */
  else if (acc == 0x10) ax = (int16_t)((int16_t)p >> 4);
  else if (acc != 0) ax = (int16_t)(p / acc);
  else ax = 0; /* idiv by 0 would trap; bac8 is always 2 or 0x10 */
  int16_t bx = (int16_t)(ax - abs16(v));
  ax = (int16_t)((int16_t)(abs16(b) + bx) >> 1);
  int16_t a8b4 = ds_s16(0xa8b4), cam = ds_s16(0x9a8e);
  if (a8b4 < cam) ax = (int16_t)-ax;
  return (int16_t)((int16_t)(ax + a8b4 + cam) >> 1);
}

/* 0000:1a58 camera_scroll_update (render side, MCGA path). */
static void f_0000_1a58(void) {
  int16_t a8b4 = (int16_t)(ds_s16(0x9a6e) - 0xa0);
  int16_t a8cc = (int16_t)(ds_s16(0x9a84) - ds_s16(0x942c));
  int16_t d, ad, acc, si, v;
  ds_w16(0xa8b4, (uint16_t)a8b4);
  if (ds_u8(0x5680) != 5) a8cc = (int16_t)(a8cc + 0x36);
  else a8cc = 0;
  ds_w16(0xa8cc, (uint16_t)a8cc);
  if (ds_u8(0x5683)) {
    ds_w16(0xbaf2, 0);
    ds_w16(0x943c, 0);
    ds_w16(0x9a8e, (uint16_t)a8b4);
    ds_w16(0xa62c, (uint16_t)a8cc);
    ds_w8(0x53ba, 0);
  }
  ds_w16(0xa62c, (uint16_t)a8cc);
  if (ds_u8(0x0910) == 0) goto jump_scroll;

  /* smooth scrolling */
  d = (int16_t)(a8b4 - ds_s16(0x9a8e));
  if (ds_s16(0x943c) == 0 && ds_u8(0x565c) != 8) {
    if (ds_u8(0xbab0) == 0 && ds_s16(0x565e) > 0x386) {
      if (d < 0) d = 0;
    } else if (ds_u8(0xbab0) == 1 && ds_s16(0x565e) < -0x386) {
      if (d > 0) d = 0;
    }
  }
  si = (int16_t)(ds_s16(0x939c) - 0x14);
  if (ds_s16(0x9a8e) > si) goto pin;
  si = (int16_t)(ds_s16(0x939c) - 0x12c);
  if (ds_s16(0x9a8e) < si) goto pin;
  ad = abs16(d);
  acc = 0;
  if (ds_s16(0x943c) == 0 && ad <= 0x64) goto tail;
  if (abs16((int16_t)(ds_s16(0xbaf2) - ds_s16(0x943c))) > 2) ds_w8(0x53ba, 1);
  if (ds_u8(0x53ba) != 0 || ad > 0x3c) {
    ds_w8(0x53ba, 1);
    int16_t t = f_0000_8f03();
    int16_t ahead = (int16_t)(ds_s16(0x9a8e) + ds_s16(0x943c));
    int16_t a = ds_s16(0xbac8);
    if (d >= 0) {
      if (ahead > t) { acc = (int16_t)-a; if (ad <= 0x3c) ds_w8(0x53ba, 0); }
      else acc = a;
    } else {
      if (ahead < t) { acc = a; if (ad <= 0x3c) ds_w8(0x53ba, 0); }
      else acc = (int16_t)-a;
    }
    ds_w16(0x943c, (uint16_t)(int16_t)(ds_s16(0x943c) + acc));
  }
  if (ds_s16(0xbaf2) == 0 && ad < ds_s16(0xbac8)) {
    ds_w16(0x9a8e, (uint16_t)a8b4);
    ds_w16(0x943c, 0);
    ds_w8(0x53ba, 0);
  }
  if (ds_u8(0x53ba) == 0) {
    /* MCGA: round the velocity to even, at least 1 px */
    v = ds_s16(0x943c);
    if (v < 0) v = v > -2 ? -1 : (int16_t)(v & ~1);
    else if (v > 0) v = v < 2 ? 1 : (int16_t)(v & ~1);
    ds_w16(0x943c, (uint16_t)v);
  }
  goto add_velocity;
pin:
  ds_w16(0x9a8e, (uint16_t)si);
  ds_w16(0x943c, ds_u16(0xbaf2));
add_velocity:
  ds_w16(0x9a8e, (uint16_t)(int16_t)(ds_s16(0x9a8e) + ds_s16(0x943c)));
  goto tail;

jump_scroll: {
    int16_t tx = (int16_t)(ds_s16(0x939c) - 0xa0);
    ad = abs16((int16_t)(ds_s16(0x939c) - ds_s16(0x9a8e) - 0xa0));
    if (ad <= 0x88) goto tail;
    if (tx < 0x64 && ds_s16(0x9a8e) == 0) goto tail;
    if (tx > 0x1ac && ds_s16(0x9a8e) == 0x210) goto tail;
    bool first = false;
    unsigned tab = 0x52;
    int cnt = 3;
    int16_t want = a8b4;
    if (ds_u8(0xbab0) == 0 && ds_s16(0x565e) > 0) { first = true; tab = 0x58; cnt = 4; want = tx; }
    if (ds_u8(0xbab0) == 1 && ds_s16(0x565e) < 0) { first = true; tab = 0x60; cnt = 4; want = tx; }
    int16_t best = 0x9b, pos = a8b4;
    for (int i = 0; i < cnt; i++, tab += 2) {
      int16_t dd = abs16((int16_t)(want - ds_s16(tab)));
      if (dd < best) {
        best = dd;
        pos = ds_s16(tab);
        if (first) break;
      }
    }
    ds_w16(0x9a8e, (uint16_t)pos);
  }
tail:
  ds_w16(0x9a8e, ds_u16(0x9a8e) & 0xfffeu); /* MCGA */
  if (ds_s16(0x9a8e) < 0) { ds_w16(0x9a8e, 0); ds_w16(0x943c, 0); }
  si = (int16_t)(ds_s16(0xba58) - 0x140);
  if (ds_u16(0x9a8e) > (uint16_t)si) { ds_w16(0x9a8e, (uint16_t)si); ds_w16(0x943c, 0); }
  if (ds_s16(0xa62c) < 0) ds_w16(0xa62c, 0);
  if (ds_s16(0xa62c) > 0x30) ds_w16(0xa62c, 0x30);
  ds_w16(0xba90, (uint16_t)(int16_t)(ds_s16(0x9a8e) * 8 - 0xe40));
  ds_w16(0xaad0, ds_u16(0xba90) + 0xf00u);
  /* 1e23..1f95: back-buffer column refresh, not needed here */
  ds_w16(0xba9e, ds_u16(0x9a8e));
}

/* --- drawing helpers ---------------------------------------------------- */

static int s_view_left;   /* rink column at framebuffer x 0 */
static int s_view_extra;  /* g_fb.width - 320 */
static int s_cam_y;       /* a62c (interpolated) */
static int s_view_top;    /* first screen row of the rink view */

/* 0dfe:c617 sprite_draw_at into the rink back buffer: left = x - hot_x (clamped to 0, even);
 * a mirrored copy's hot_x is w - hot_x (0dfe:a3e8). Rows clipped to [0, clip_bottom). */
static void rink_sprite(const Sprite *s, bool mirrored, int x, int y, const uint8_t *remap, int clip_bottom) {
  if (!s) return;
  int hot = mirrored ? s->w - s->hot_x : s->hot_x;
  int rx = x - hot;
  if (rx < 0) rx = 0;
  rx &= ~1;
  int ry = y - s->hot_y;
  int y0 = s_view_top - s_cam_y;                /* rink row 0 */
  int y1 = clip_bottom - s_cam_y + s_view_top;  /* rink row clip_bottom */
  if (y0 < s_view_top) y0 = s_view_top;
  if (y1 > VID_H) y1 = VID_H;
  sprite_blit(s, rx - s_view_left, ry - s_cam_y + s_view_top, mirrored,
              (s->flags & 0x8000) ? remap : NULL, 0, y0, g_fb.width, y1);
}

static void rink_frame(const Frame *f, int x, int y, const uint8_t *remap, int clip_bottom) {
  if (f) rink_sprite(f->spr, f->mirrored, x, y, remap, clip_bottom);
}

/* 0dfe:c617 on the screen (HUD rows 0..0x35), 320-px coordinates. */
static void hud_sprite(const Sprite *s, int x, int y) {
  if (!s) return;
  int rx = x - s->hot_x;
  if (rx < 0) rx = 0;
  rx &= ~1;
  sprite_blit(s, rx + VID_ORIGIN_X(), y - s->hot_y, false, NULL, 0, 0, g_fb.width, 0x36);
}

/* Port extra (team_colors.c): each team's own jersey colours, set by f_0000_2512. */
static uint32_t s_team_pal[2][256];   /* true colour: each team's sprite palette */
static bool s_team_pal_on;

/* DS:6030: the colour remap LUT used by the RLE sprite draw (0 = none). */
static const uint8_t *cur_remap(void) {
  (void)s_team_pal_on;
  return ds_u16(0x6030) == 0x994c ? &g_ds[0x994c] : NULL;
}

/* Rink palette + (port extra) the two teams' exact jersey colours (true colour). */
static void apply_rink_palette(void) {
  pic_apply_palette(&s_rink);
  if (g_opt_team_colors) team_colors_apply(ds_u8(0x08f8), ds_u8(0x08f9), s_team_pal[0], s_team_pal[1]);
}

/* --- 0000:2512 team_color_remap (MCGA) ---------------------------------------- */
static void f_0000_2512(unsigned rec) {
  ds_w8(0xbad8, 0);
  ds_w16(0x6030, 0);
  sprite_set_palette(NULL); s_team_pal_on = false;
  if ((int8_t)ds_u8(rec + 0x17) < 4) ds_w8(0xbad8, 1); /* human: draw the thex marker */
  uint8_t team = ds_u8(rec + 0x1d);
  if (team >= 2) return;
  if (g_opt_team_colors && ds_u8(0x5681) != 2) { sprite_set_palette(s_team_pal[team]); s_team_pal_on = true; return; }
  if (ds_u8(0x08fa + team) == 2) return;
  ds_w16(0x6030, 0x994c);
  if (ds_u8(0x5681) == 2) {
    /* fight view: swap 0x16..0x1b with DS:008a[] */
    for (unsigned c = 0x16; c < 0x1c; c++) {
      uint8_t dl = ds_u8(0x8a + c);
      ds_w8(0x994c + c, dl);
      ds_w8(0x994c + dl, c);
    }
  } else {
    for (unsigned c = 0x10; c < 0x16; c++) ds_w8(0x994c + c, c + 0x0c);
  }
}

/* --- 0000:244a puck_draw_pos: snapshot puck x/y := rink coordinates ---------- */
static void f_0000_244a(void) {
  if (ds_u8(0x567f) == 0xff) {
    int16_t x = ds_s16(0x565e), y = ds_s16(0x5660);
    ds_w16(0x565e, (uint16_t)f_0000_09d2(x, y));
    ds_w16(0x5660, (uint16_t)f_0000_0a22(y));
    return;
  }
  unsigned rec = (unsigned)(0x5685 + (int8_t)ds_u8(0x567f) * 0x2e) & 0xffffu; /* imul byte */
  uint8_t dir = ds_u8(rec + 1);
  if (ds_u8(rec + 0x15) & 4) dir = (uint8_t)(dir + 0x80);
  dir = (uint8_t)((uint8_t)(dir + 0x10) >> 5);
  int16_t x = ds_s16(rec + 2), y = ds_s16(rec + 4);
  if (ds_u8(rec + 0x15) & 0x20) {
    unsigned f = (unsigned)(f_0000_8f60(rec) - 8) & 0xffffu;
    if (f < 6) dir = (uint8_t)(f + 8);
  }
  ds_w16(0x565e, (uint16_t)(int16_t)(f_0000_09d2(x, y) + ds_s16(0x68 + dir * 2u)));
  ds_w16(0x5660, (uint16_t)(int16_t)(f_0000_0a22(y) + ds_s16(0x84 + dir * 2u)));
}

/* --- 0000:20a2 draw_rink_sprites ------------------------------------------ */

typedef struct { int idx, sy, sx, next; } Node;

static void f_0000_20a2(void) {
  Node nodes[NUM_PLAYERS + 1];
  int count = 1, head = 0;
  /* Window tests, widened symmetrically for widescreen (original: x in [ba90, aad0) and
   * sx in [9a8e-16, 9a8e+0x150]). */
  int wx0 = s_view_left * 8 - 0xe40, wx1 = wx0 + 0xf00 + s_view_extra * 8;
  int sx0 = s_view_left - 0x10, sx1 = s_view_left + 0x150 + s_view_extra;

  f_0000_244a();
  nodes[0] = (Node){ -1, ds_s16(0x5660), ds_s16(0x565e), -1 };
  for (int i = 0; i < NUM_PLAYERS; i++) {
    unsigned bx = 0x5685 + (unsigned)i * PLAYER_SIZE;
    if (ds_u8(bx) == 0) continue;
    int16_t x = ds_s16(bx + 2), y = ds_s16(bx + 4);
    if (x < wx0 || x >= wx1) continue;
    int sx = f_0000_09d2(x, y);
    if (sx < sx0 || sx > sx1) continue;
    int sy = f_0000_0a22(y);
    /* insert before the first node with a greater sy (stable, ascending) */
    int *link = &head;
    while (*link >= 0 && !(nodes[*link].sy > sy)) link = &nodes[*link].next;
    nodes[count] = (Node){ i, sy, sx, *link };
    *link = count++;
  }

  for (int n = head; n >= 0; n = nodes[n].next) {
    const Node *nd = &nodes[n];
    if (nd->idx == -1) {
      /* puck: not while the referee holds it, nor in phases 1/2 */
      uint8_t ph = ds_u8(0x565c);
      if (ds_u8(0x567f) != 0x0c && nd->sx >= sx0 && nd->sx <= sx1 && ph != 1 && ph != 2) {
        int16_t z = ds_s16(0x5666);
        if (z != 0) {
          rink_sprite(s_pksh, false, nd->sx, nd->sy, cur_remap(), 0xc8);
          rink_sprite(s_puck, false, nd->sx, nd->sy - (z >> 4), cur_remap(), 0xc8);
        } else {
          rink_sprite(s_puck, false, nd->sx, nd->sy, cur_remap(), 0xc8);
        }
      }
    } else {
      int stick = -1;
      unsigned rec = 0x5685 + (unsigned)nd->idx * PLAYER_SIZE;
      const Frame *f;
      ds_w8(0xb320, 0);
      int frame = f_0000_8f60(rec);
      if (ds_u8(rec + 0x1e) == 0x0c) {
        f = frame < s_num_ref_frames ? &s_ref_frames[frame] : NULL;
      } else {
        if (frame >= 0x72) frame = 0;
        /* (CGA/EGA add 0x72 here for the second uniform set; MCGA remaps colours instead) */
        f_0000_2512(rec);
        f = frame < s_num_player_frames ? &s_player_frames[frame] : NULL;
        if (ds_u8(rec) == 2 && frame >= 0 && frame < 4) {
          stick = ds_u8(rec + 0x14) & 1;
          if (frame >= 2) stick += 2;
        }
      }
      int thex_y = nd->sy + (ds_u8(0xb320) ? 0x0f : 0);
      if (ds_u8(rec + 0x27) & 0x10) {
        /* clip_bottom (DS:6040) = row 0x12; no stick */
        rink_frame(f, nd->sx, nd->sy, cur_remap(), 0x12);
        if (ds_u8(0xbad8)) rink_sprite(s_thex, false, nd->sx, thex_y, cur_remap(), 0x12);
      } else {
        rink_frame(f, nd->sx, nd->sy, cur_remap(), 0xc8);
        if (ds_u8(0xbad8)) rink_sprite(s_thex, false, nd->sx, thex_y, cur_remap(), 0xc8);
        if (stick >= 0 && 4 + stick < s_num_player_frames)
          rink_frame(&s_player_frames[4 + stick], nd->sx, nd->sy, cur_remap(), 0xc8); /* DS:9dc0[] */
      }
    }
    /* 2288 */
    ds_w16(0x6030, 0);
    ds_w8(0xbad8, 0);
  }
}

/* --- 0000:1fa2: corner pieces DS:bd26..bd34 at the rink ends ----------------- */
static void f_0000_1fa2(void) {
  /* original tests 9a8e for both ends; widescreen uses the widened window's edges */
  int left = s_view_left, right = s_view_left + s_view_extra;
  if (s_num_corner_frames < 4) return;
  if (left < 0x20) rink_frame(&s_corner_frames[0], 0, 0xc7, NULL, 0xc8);
  if (left < 0x46) rink_frame(&s_corner_frames[1], 0, 0xc7, NULL, 0xc8);
  if (right > 0x1f0) rink_frame(&s_corner_frames[2], 0x350, 0xc7, NULL, 0xc8);
  if (right > 0x1ca) rink_frame(&s_corner_frames[3], 0x350, 0xc7, NULL, 0xc8);
}

/* --- HUD ------------------------------------------------------------------- */

/* 0000:0ce8: digit string, 16 px per character; non-digits leave a gap. */
static void f_0000_0ce8(int x, int y, const char *s) {
  for (; *s; s++, x += 0x10) {
    int d = *s - '0';
    if (d >= 0 && d <= 9) hud_sprite(s_dig[d], x, y);
  }
}

/* 0000:0b5e scoreboard_draw. The original redraws only what changed (caches 53b0..53b3)
 * on a persistent screen; the port redraws the whole strip every frame. */
static void f_0000_0b5e(void) {
  char buf[16];
  vid_fill_rect(0, 0, g_fb.width, 0x36, 0);
  hud_sprite(s_sbrd, 0x60, 0);
  int p = (int8_t)ds_u8(0x9355);
  if (p > 3) p = 3;
  if (p >= 1) hud_sprite(s_prd[p], 0x92, 10);
  unsigned t = ds_u16(0x8fb6);
  SDL_snprintf(buf, sizeof buf, "%02u", t / 60);
  f_0000_0ce8(0x7c, 0x1e, buf);
  SDL_snprintf(buf, sizeof buf, "%02u", t % 60);
  f_0000_0ce8(0xa8, 0x1e, buf);
  ds_w16(0x53b0, t);
  if (ds_u8(0x5912) > 0x63) ds_w8(0x5912, 0);
  SDL_snprintf(buf, sizeof buf, "%2u", (unsigned)ds_u8(0x5912));
  f_0000_0ce8(0x74, 6, buf);
  ds_w8(0x53b2, ds_u8(0x5912));
  if (ds_u8(0x5913) > 0x63) ds_w8(0x5913, 0);
  SDL_snprintf(buf, sizeof buf, "%2u", (unsigned)ds_u8(0x5913));
  f_0000_0ce8(0xb4, 6, buf);
  ds_w8(0x53b3, ds_u8(0x5913));
}

/* 0dfe:c62a of a MISC frame (DS:8f8e[i]) into the HUD buffer DS:ae02; 9626 copies the
 * rectangle (0x60, 0, 0x80, 0x33) of it to the screen (0dfe:c30c), hence the clip. */
static void misc_at(int i, int x, int y) {
  if (i >= s_num_misc_frames || !s_misc_frames[i].spr) return;
  const Frame *f = &s_misc_frames[i];
  int hot = f->mirrored ? f->spr->w - f->spr->hot_x : f->spr->hot_x;
  int l = x - hot;
  if (l < 0) l = 0;
  l &= ~1;
  int ox = VID_ORIGIN_X();
  sprite_blit(f->spr, ox + l, y - f->spr->hot_y, f->mirrored, NULL, ox + 0x60, 0, ox + 0xe0, 0x33);
}

/* 0000:96b2: the faceoff spot DS:5944/5946 is within 0x1e of (x, y) (mirrored) -> rdsp. */
static bool f_0000_96b2(int16_t x, int16_t y) {
  if (abs16((int16_t)(abs16(ds_s16(0x5944)) - x)) > 0x1e) return false;
  if (abs16((int16_t)(abs16(ds_s16(0x5946)) - y)) > 0x1e) return false;
  misc_at(1, 0x60, 0);
  return true;
}

/* 0000:9626 HUD mode 3: close-up of the faceoff in the scoreboard area, from the MISC
 * frames (blsp rdsp rhd1 rhd2 stk0 stk1 puk0 puk1 puk2) at the positions DS:08d2.. */
static void f_0000_9626(void) {
  int ox = VID_ORIGIN_X();
  /* c1cb restores the buffer (the strip already holds it); 2020(0x4c): */
  vid_fill_rect(ox + 0x60, 0, 0xde - 0x60 + 1, 0x33, 0x4c); /* 7308(1, 0x60, 0, 0xde, 0x32) */
  vid_fill_rect(ox + 0x60, 0x32, 0xde - 0x60 + 1, 1, 0);    /* a8dc(0x60, 0xde, 0x32) */
  vid_fill_rect(ox + 0xde, 0, 2, 0x33, 0);                   /* ac52(0xde/0xdf, 0, 0x33), clipped */
  if (ds_s16(0x5944) == 0 && ds_s16(0x5946) == 0) misc_at(0, 0x60, 0); /* centre ice: blsp */
  else if (!f_0000_96b2(0x2f0, 0x290)) f_0000_96b2(0x834, 0x2a1);
  if (ds_u16(0x590a) != 0) {                                 /* 97c9 */
    unsigned b = ds_u8(0x53cb) * 2u;
    misc_at(5, ds_u8(0x8e4 + b), ds_u8(0x8e5 + b));
  }
  if (ds_u8(0x53c5) != 0) {                                  /* 972f: the puck */
    int8_t bl = ds_s8(0x53c6);
    if (bl >= 4) bl = 3;
    unsigned b = (uint8_t)bl * 2u;
    int16_t x = ds_u8(0x8d2 + b);
    int y = ds_u8(0x8d3 + b), i = 6;
    if (ds_s8(0x53c6) >= 3) {
      uint16_t ax = (uint16_t)(x - 0x10);
      ax = (uint16_t)((ax & 0xff00) | ((ax + ds_u8(0x53cc)) & 0xff)); /* add al, [53cc] */
      bool same = ax == ds_u16(0x8d0);
      ds_w16(0x8d0, ax);
      if (!same) i = (ax & 1) ? 8 : 7;
      x = (int16_t)ax;
    }
    misc_at(i, x, y);
  }
  if (ds_u8(0x53c4) == 0) {                                  /* 96ee: the sticks */
    uint8_t bl = ds_u8(0x53c6);
    bool ok = true;
    if (ds_u8(0x53c5) != 0) {
      bl = (uint8_t)(-(int)(uint8_t)(bl - 1) + 1);           /* sub bl,1; neg bl; add bl,1; jl */
      ok = (int8_t)bl >= 0;
    }
    if (ok) misc_at(ds_u8(0x53c5) ? 3 : 2, ds_u8(0x8d2 + bl * 2u), ds_u8(0x8d3 + bl * 2u));
  }
  if (ds_u16(0x5908) != 0) {                                 /* 97a6 */
    unsigned b = ds_u8(0x53ca) * 2u;
    misc_at(4, ds_u8(0x8da + b), ds_u8(0x8db + b));
  }
}

/* 0000:0678: HUD by mode DS:5680, then 0000:1066 team panels (the frame loop calls both
 * before 06c2). Called every display frame; the HUD rows are a persistent strip and the
 * stateful parts run once per new snapshot (match_hud.c). */
static void f_0000_0678(void) {
  if (ds_u8(0xaa84) == 0) return;
  bool tick = match_hud_frame();
  bool shown = s_view_top > 0;           /* mode 5: the rink covers the HUD rows */
  if (shown) match_hud_strip_show();
  switch (ds_u8(0x5680)) {
  case 0:
    f_0000_0b5e();                       /* the port's 0b5e repaints the whole strip ... */
    if (shown) {                         /* ... so put the panels back */
      match_hud_strip_keep(0, 0x60);
      match_hud_strip_keep(0xe0, VID_BASE_W);
    }
    break;
  case 1: case 4: break;                 /* the previous HUD stays */
  case 2: if (tick) match_hud_whistle(); break;     /* 8172 */
  case 3: if (tick) f_0000_9626(); break;
  case 5: if (tick) match_hud_clock_text(); break;  /* 198a */
  default:
    ds_w8(0x53f8, 0);
    ds_w8(0x53fa, 1);
    ds_w8(0x53fc, 1);
    break;
  }
  if (tick) match_hud_panels(s_ebar);    /* 1066 */
  if (shown) match_hud_strip_save();
}

/* --- 0000:06c2 match_render ------------------------------------------------- */

static uint8_t  s_seen_snap[STATE_SIZE], s_seen_prev[STATE_SIZE], s_save[STATE_SIZE];
static uint16_t s_seen_frames;
static bool     s_have_cam;
static int      s_cam_x0, s_cam_x1, s_cam_y0, s_cam_y1; /* 9a8e / a62c before and after the last step */

static int lerp_i(int a, int b, double t) { return (int)lround(a + (b - a) * t); }

/* Interpolate the snapshot word at ds_off from prev; jumps (resets, teleports) are not. */
static void lerp_word(const uint8_t *prev, unsigned ds_off, double alpha, int jump) {
  int16_t cur = ds_s16(ds_off);
  unsigned o = ds_off - DS_SNAPSHOT;
  int16_t old = (int16_t)(prev[o] | prev[o + 1] << 8);
  if (abs(cur - old) > jump) return;
  ds_w16(ds_off, (uint16_t)(int16_t)lerp_i(old, cur, alpha));
}

void match_render(const uint8_t *prev, double alpha) {
  if (!s_loaded) return;
  if (alpha < -0.5) alpha = -0.5; /* a little before the current pair: extrapolated back (see sim_alpha) */
  if (alpha > 1.5) alpha = 1.5;   /* ... or a little past it, before the timer delivers the next step */
  uint8_t *snap = &g_ds[DS_SNAPSHOT];
  uint8_t view = ds_u8(0x5681);
  if (view > 2) { /* 09c4 */
    ds_w8(0x53f9, 0);
    ds_w8(0x53fb, 1);
    return;
  }
  /* The frame loop's fight part (627c intro / return to the rink), then views 1 and 2
   * (full screen, no HUD; the shot cam keeps the rink palette DS:9648). */
  apply_rink_palette();
  if (match_fight_frame()) return;
  view = ds_u8(0x5681);
  if (view == 1) { match_shotcam_draw(prev, alpha); return; } /* 0890: SHOTCAM0/1 + 4ffa */
  if (view == 2) { match_fight_draw(); return; }              /* 094c: FIGHT + afce */

  /* One camera step per new snapshot (the original draws one frame per sim tick). A new
   * snapshot is detected by content (or the frame counter DS:baa4, if the glue bumps it). */
  bool new_tick = !s_have_cam || memcmp(snap, s_seen_snap, STATE_SIZE) != 0 ||
                  (prev && memcmp(prev, s_seen_prev, STATE_SIZE) != 0) || ds_u16(0xbaa4) != s_seen_frames;
  if (new_tick) {
    f_0000_1a58();
    s_cam_x0 = s_cam_x1;
    s_cam_y0 = s_cam_y1;
    s_cam_x1 = ds_s16(0x9a8e);
    s_cam_y1 = ds_s16(0xa62c);
    if (!s_have_cam || ds_u8(0x5683) || abs(s_cam_x1 - s_cam_x0) > 64 || abs(s_cam_y1 - s_cam_y0) > 32) {
      s_cam_x0 = s_cam_x1;
      s_cam_y0 = s_cam_y1;
    }
    memcpy(s_seen_snap, snap, STATE_SIZE);
    if (prev) memcpy(s_seen_prev, prev, STATE_SIZE);
    s_seen_frames = ds_u16(0xbaa4);
    s_have_cam = true;
  }

  /* view window: g_fb.width wide around the original 320-px window, inside the picture */
  int w = g_fb.width;
  s_view_extra = w - VID_BASE_W;
  s_view_left = lerp_i(s_cam_x0, s_cam_x1, alpha) - s_view_extra / 2;
  if (s_view_left > s_rink.w - w) s_view_left = s_rink.w - w;
  if (s_view_left < 0) s_view_left = 0;
  s_cam_y = lerp_i(s_cam_y0, s_cam_y1, alpha);
  s_view_top = ds_u8(0x5680) == 5 ? 0 : 0x36;

  /* interpolated positions into the snapshot (restored below) */
  memcpy(s_save, snap, STATE_SIZE);
  if (prev) {
    lerp_word(prev, DS_SNAPSHOT + 0, alpha, 0x200); /* puck x */
    lerp_word(prev, DS_SNAPSHOT + 2, alpha, 0x200); /* puck y */
    lerp_word(prev, DS_SNAPSHOT + 8, alpha, 0x200); /* puck z */
    for (int i = 0; i < NUM_PLAYERS; i++) {
      unsigned rec = DS_SNAPSHOT + (DS_PLAYERS - DS_STATE) + (unsigned)i * PLAYER_SIZE;
      lerp_word(prev, rec + 2, alpha, 0x200);
      lerp_word(prev, rec + 4, alpha, 0x200);
    }
  }

  apply_rink_palette(); /* 06c2 sets the rink palette DS:9648 on a full redraw */
  /* 0dfe:c1ae + 0dfe:ce6b: rink window -> screen rows 0x36..199 (0..199 in mode 5) */
  pic_blit_rect(&s_rink, s_view_left, s_cam_y, 0, s_view_top, w, VID_H - s_view_top);
  f_0000_20a2();
  sprite_set_palette(NULL);
  f_0000_1fa2();

  memcpy(snap, s_save, STATE_SIZE);

  /* HUD: the frame loop calls 0678/1066 before 06c2 (the rows don't overlap the rink),
   * so on-ice text they add is drawn in the same frame by 0e2e */
  f_0000_0678();
  match_hud_rink_text(VID_ORIGIN_X(), s_view_top, s_view_top, VID_H); /* 0e2e rink_messages_draw */
}
