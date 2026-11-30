/* Match HUD extras: team panels, the whistle text, the clock countdown and the on-ice
 * text messages. See match.h for the conventions and docs/match.md section 3.
 *
 *   0000:1066  hud_panels_draw     left/right team panels, one step per frame (DS:93a0 0..5)
 *   0000:13b4  team_panel_draw     panel background, bevel, team name, then by DS:a97e[team]:
 *   0000:1516  line_bar_draw         0 "Line" 1 2 3 with the fatigue bars (ebar)
 *   0000:1700  penalties_draw        1 "Penalties:" list
 *   0000:189e  select_draw           2 "Select:" player
 *   0000:166c  line_bar_height, 0000:16aa panel_clear, 0000:1a14 (clip rows)
 *   0000:8172  whistle_text_draw   HUD mode 2: DS:a980 lines in the scoreboard area
 *   0000:198a  clock_text          HUD mode 5 (F2): the last 60/120 s as on-ice text
 *   0000:0d64  rink_text_add, 0000:0e2e rink_messages_draw (8 slots x 0x36 at DS:ab3c)
 *   0dfe:7308 rect/fill, 0dfe:9c7c bevel, 0dfe:a8dc hline, 0dfe:ac52 vline (MCGA)
 *
 * Port model: the HUD rows 0..0x35 are a persistent part of the original's screen; each
 * routine only redraws what changed. The port keeps that screen area in a 320 x 0x36 strip:
 * match_render's HUD dispatch shows the strip, draws over it and saves it again. The
 * original draws one frame per sim tick, so the stateful routines (1066 cycles every 6
 * frames, 8172 runs when the scoreboard is dirty) run once per new snapshot ("tick" frames,
 * DS:baa4 changed); the other display frames just show the strip. On-ice text is drawn
 * every display frame from what the last tick frame drew (0e2e unlinks the expired slots
 * after drawing, so a message with duration 0 lives for exactly one original frame).
 *
 * Not ported: 0dfe:c5ce (marks the text area for the back buffer refresh; the port redraws
 * the rink every frame), the CGA/EGA/Tandy variants (DS:5cb0 != 0x13). */
#include "match.h"

#include <stdio.h>
#include <string.h>

#include "font.h"
#include "team_colors.h"
#include "video.h"

#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

#define HUD_H 0x36

/* --- the persistent strip, tick detection ------------------------------------ */

static uint8_t  s_strip[VID_BASE_W * HUD_H];
static uint32_t s_strip_rgb[VID_BASE_W * HUD_H]; /* true colour of the kept strip */
static bool     s_have_frame, s_tick, s_first;
static uint16_t s_last_frame;

bool match_hud_frame(void) {
  /* While a prompt or menu is open the original's frame loop is blocked in it: no HUD
   * steps, no expiry of on-ice text (the next frame after it is a tick frame). */
  if (match_frame_busy()) { s_tick = false; return false; }
  uint16_t f = ds_u16(0xbaa4);
  bool new_match = !s_have_frame || f < s_last_frame;
  if (new_match) {
    memset(s_strip, 0, sizeof s_strip);
    s_first = true;   /* the frame loop's first frame: 5682..5684 = 1 (0000:00e7) */
  } else if (f != s_last_frame) {
    s_first = false;
  }
  s_tick = new_match || f != s_last_frame;
  s_last_frame = f;
  s_have_frame = true;
  return s_tick;
}

bool match_hud_first(void) { return s_first; }

static bool dirty(unsigned off) { return ds_u8(off) != 0 || s_first; }

void match_hud_strip_show(void) {
  vid_fill_rect(0, 0, g_fb.width, HUD_H, 0);
  match_hud_strip_keep(0, VID_BASE_W);
}

void match_hud_strip_keep(int x0, int x1) {
  int ox = VID_ORIGIN_X();
  for (int y = 0; y < HUD_H; y++)
    for (int x = x0; x < x1; x++)
      fb_set_rgb(y * g_fb.width + ox + x, s_strip[y * VID_BASE_W + x], s_strip_rgb[y * VID_BASE_W + x]);
}

void match_hud_strip_save(void) {
  int ox = VID_ORIGIN_X();
  for (int y = 0; y < HUD_H; y++)
    { memcpy(&s_strip[y * VID_BASE_W], &g_fb.pixels[y * g_fb.width + ox], VID_BASE_W);
      memcpy(&s_strip_rgb[y * VID_BASE_W], &g_fb.rgb[y * g_fb.width + ox], VID_BASE_W * sizeof(uint32_t)); }
}

/* --- drawing primitives (MCGA, 320-px screen coordinates) ---------------------- */

static int s_color;              /* DS:5cb8 (0dfe:ae22) */
static int s_clip0 = 0, s_clip1 = HUD_H;
static int s_tx, s_tx0, s_ty;    /* text cursor DS:191a / 191e / 191c */

/* 0dfe:c2f4 set_clip_rows(y0, y1) */
static void set_clip(int y0, int y1) { s_clip0 = y0; s_clip1 = y1; font_set_clip_rows(y0, y1); }

static void plot_rect(int x0, int y0, int x1, int y1, int c) {
  if (x0 < 0) x0 = 0;
  if (x1 > VID_BASE_W - 1) x1 = VID_BASE_W - 1;
  if (y0 < s_clip0) y0 = s_clip0;
  if (y1 > s_clip1 - 1) y1 = s_clip1 - 1;
  if (x1 < x0 || y1 < y0) return;
  vid_fill_rect(VID_ORIGIN_X() + x0, y0, x1 - x0 + 1, y1 - y0 + 1, (uint8_t)c);
}

/* 0dfe:7308(1, x0, y0, x1, y1): filled rectangle, corners swapped into order */
static void fill(int x0, int y0, int x1, int y1) {
  if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
  if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
  plot_rect(x0, y0, x1, y1, s_color);
}
static void hline(int x0, int x1, int y) { if (x0 > x1) { int t = x0; x0 = x1; x1 = t; } plot_rect(x0, y, x1, y, s_color); } /* a8dc */
static void vline(int x, int y0, int y1) { if (y0 > y1) { int t = y0; y0 = y1; y1 = t; } plot_rect(x, y0, x, y1, s_color); } /* ac52 */

/* 0dfe:9c7c(0, x, y, w, h): raised bevel in the current colour */
static void bevel(int x, int y, int w, int h) {
  int base = s_color;
  s_color = 3;
  hline(x, x + w - 2, y);
  vline(x, y, y + h - 2);
  s_color = base + 8;
  hline(x + 1, x + w - 2, y + 1);
  vline(x + 1, y + 1, y + h - 3);
  s_color = 0;
  hline(x, x + w - 1, y + h - 1);
  vline(x + w - 1, y, y + h - 1);
  s_color = 0x0b;
  hline(x + 1, x + w - 2, y + h - 2);
  vline(x + w - 2, y + 2, y + h - 2);
  s_color = base;
}

/* Port extra (true colour): while team t's panel is drawn, its panel colour DS:08fa[t]
 * (and the bevel's +8 shade) become the team's own colours, and text on the panel turns
 * black or white to stay readable. */
static int s_panel_depth, s_panel_team = -1, s_panel_col;
static uint32_t s_panel_text;

static void panel_begin(int team) {
  if (!g_opt_team_colors) return;
  if (s_panel_depth++ > 0) return;
  int col = RSB(0x08fa + team) & 0xff;
  uint32_t bg = team_side_color(team, 3);
  vid_override_color((uint8_t)col, bg);
  vid_override_color((uint8_t)(col + 8), team_side_color(team, 1));
  s_panel_col = col;
  s_panel_text = team_text_color(bg);
  s_panel_team = team;
}

static void panel_end(void) {
  if (!g_opt_team_colors || s_panel_depth == 0) return;
  if (--s_panel_depth > 0) return;
  vid_override_off((uint8_t)s_panel_col);
  vid_override_off((uint8_t)(s_panel_col + 8));
  vid_override_off(3);
  s_panel_team = -1;
}

static void text_color(int fg, int bg) {                                     /* 0dfe:bc67 */
  font_set_color(fg, bg);
  if (s_panel_team >= 0) {
    if (fg == 3 && (bg == s_panel_col || bg == FONT_TRANSPARENT)) vid_override_color(3, s_panel_text);
    else vid_override_off(3);
  }
}
static void text_cursor(int x, int y) {                                      /* 0dfe:bc46 */
  if (x != -1) { s_tx = x; s_tx0 = x; }
  if (y != -1) s_ty = y;
}
static void text_putc(char c) {                                              /* 0dfe:bcf8 */
  unsigned char u = (unsigned char)c;
  if (u < 0x20) {
    if (u == '\n') { s_ty += RW(0x1918); s_tx = s_tx0; }
    else if (u == '\r') s_tx = s_tx0;
    else if (u == '\t') s_tx = (s_tx + 0x40) & 0x3f;
    else if (u == 8) s_tx -= 8;
    return;
  }
  font_draw_char(VID_ORIGIN_X() + s_tx, s_ty, c);
  s_tx += 8;
}
static void text_puts(const char *s) { while (*s) text_putc(*s++); }       /* 0dfe:bc96 */
static void text_puts_centred(const char *s) {                               /* 0dfe:bcae */
  int x = s_tx, l = s_tx - (int)strlen(s) * 4;
  if (l < 0) l = 0;
  text_cursor(l, -1);
  text_puts(s);
  text_cursor(x, -1);
}

static void sprite_at(const Sprite *s, int x, int y) {                       /* 0dfe:c617 */
  if (!s) return;
  int l = x - s->hot_x;
  if (l < 0) l = 0;
  l &= ~1;
  sprite_blit(s, VID_ORIGIN_X() + l, y - s->hot_y, false, NULL,
              VID_ORIGIN_X(), s_clip0, VID_ORIGIN_X() + VID_BASE_W, s_clip1);
}

/* --- players / rosters ---------------------------------------------------------- */

/* 0000:837e stats record of a player: roster(team) + 0x16 * player+23 + 3 */
static unsigned f_0000_837e(unsigned p) {
  unsigned base = RB(p + 0x1d) ? RW(0x08fe) : RW(0x08fc);
  return (uint16_t)(base + 0x16 * RB(p + 0x23) + 3);
}
/* 0000:8368 player name */
static const char *f_0000_8368(unsigned p) { return (const char *)&g_ds[(uint16_t)(f_0000_837e(p) + 0x0b)]; }

static uint32_t now(void) { return ds_u32(DS_TICKS); }
static uint32_t ba96(int t) { return ds_u32(0xba96 + 4u * (unsigned)t); }  /* per-panel timer */
static void ba96_set(int t) { ds_w32(0xba96 + 4u * (unsigned)t, now()); }

/* --- on-ice text ------------------------------------------------------------------ */

/* 0000:0d64 add an on-ice text (x, y relative to the rink view, colour, bg, duration in
 * 60 Hz ticks). Slot: +0 next, +2 x, +4 y, +6 expiry tick (dword), +a colour, +b bg,
 * +c used, +d length, +e text. Linked from DS:baaa. */
void match_hud_text(int x, int y, const char *text, unsigned color, unsigned bg, unsigned dur) {
  if (RB(0x53f9) != 0) return;
  unsigned slot = 0xab3c;
  int i;
  for (i = 0; i < 8; i++, slot += 0x36)
    if (RB(slot + 0x0c) == 0) break;
  if (i >= 8) return;
  size_t len = strlen(text);
  if (len > 0x36 - 0x0f) len = 0x36 - 0x0f;  /* the original strcpy's without a limit */
  memcpy(&g_ds[slot + 0x0e], text, len);
  WB(slot + 0x0e + len, 0);
  WB(slot + 0x0d, len);
  WW(slot + 2, x);
  WW(slot + 4, y);
  ds_w32(slot + 6, now() + (uint16_t)dur);
  WB(slot + 0x0a, color);
  WB(slot + 0x0b, bg);
  WB(slot + 0x0c, 1);
  WW(slot, 0);
  unsigned si = 0xbaaa;
  while (RW(si) != 0) si = RW(si);
  WW(si, slot);
}

typedef struct { int16_t x, y; uint8_t fg, bg; char text[0x30]; } ShownText;
static ShownText s_shown[8];
static int       s_num_shown;

/* 0000:0e2e rink_messages_draw. (ox, oy): screen position of the rink view's (0, 0);
 * rows clipped to [y0, y1). */
void match_hud_rink_text(int ox, int oy, int y0, int y1) {
  if (s_tick) {
    s_num_shown = 0;
    unsigned prev = 0xbaaa, si = RW(0xbaaa);
    while (si != 0) {
      if (s_num_shown < 8) {
        ShownText *t = &s_shown[s_num_shown++];
        t->x = RSW(si + 2);
        t->y = RSW(si + 4);
        t->fg = RB(si + 0x0a);
        t->bg = RB(si + 0x0b);
        snprintf(t->text, sizeof t->text, "%s", (const char *)&g_ds[si + 0x0e]);
      }
      if (ds_u32(si + 6) > now()) {
        prev = si;
      } else {           /* expired: unlink after drawing */
        WW(prev, RW(si));
        WB(si + 0x0c, 0);
      }
      si = RW(si);
    }
  }
  font_set_clip_rows(y0, y1);
  for (int i = 0; i < s_num_shown; i++) {
    font_set_color(s_shown[i].fg, s_shown[i].bg);
    font_draw_text(ox + s_shown[i].x, oy + s_shown[i].y, s_shown[i].text, -1);
  }
  font_set_clip_rows(0, VID_H);
}

/* --- team panels ------------------------------------------------------------------ */

/* 0000:1a14 (MCGA): 0dfe:cb9c (screen copy; nothing to do here), clip rows 0..0x32 */
static void f_0000_1a14(void) {
  set_clip(0, 0x32);
  WB(0x6056, 0);
}

/* 0000:166c fatigue bar height of a line, 1..0x18 (DS:ba52[team*3 + line]) */
static int8_t f_0000_166c(int team, int line) {
  int v = 0x18 - ds_u8((unsigned)(0xba52 + team * 3 + line)) / 5;
  if (v < 1) v = 1;
  return (int8_t)v;
}

/* 0000:16aa clear the panel below the team name */
static void f_0000_16aa(int team) {
  panel_begin(team);  /* port extra: team colours */
  int x = team ? 0xe0 : 0;
  s_color = RSB(0x08fa + team);
  fill(x + 2, 0x18, x + 0x5d, 0x31);
  panel_end();
}

static const Sprite *s_ebar;

/* 0000:1516 line number + fatigue bar n (0..2 team 0, 3..5 team 1) */
static void f_0000_1516(int n) {
  panel_begin(n >= 3);  /* port extra: team colours */
  int team = n >= 3, line = team ? n - 3 : n;
  int x = team ? 0xe0 : 0;
  int col = RB(0x08fa + team);
  int8_t h = f_0000_166c(team, line);
  x += line * 16 + 0x28;
  if ((int8_t)line == RSB(0x5910 + team)) {      /* current line: blinks when tired */
    if (h > 10) WB(0xaa8c + team, 0);
    else WB(0xaa8c + team, RB(0xaa8c + team) + 1);
    if (RB(0xaa8c + team) & 1) text_color(3, 0);
    else text_color(0, 3);
  } else {
    text_color(3, col);
  }
  text_cursor(x, 0x28);
  char buf[8];
  snprintf(buf, sizeof buf, "%d", line + 1);      /* DS:311c */
  text_puts(buf);
  unsigned c = 0x8f88 + (unsigned)n;
  if (h < RSB(c)) {                              /* shorter than drawn: erase the top */
    s_color = col;
    fill(x + 8, 0x30 - RSB(c), x + 0x0f, 0x30 - h);
  }
  sprite_at(s_ebar, x + 8, 0x30 - h);            /* DS:ad2e ebar */
  WB(c, (uint8_t)h);
  panel_end();
}

/* 0000:1700 "Penalties:" and the players in the box */
static void f_0000_1700(int team) {
  panel_begin(team);  /* port extra: team colours */
  int col = RSB(0x08fa + team);
  int x = team ? 0xe4 : 4;
  text_color(3, col);
  int base = team ? 6 : 0, cnt = 0;
  for (int k = base; k < base + 6; k++)
    if (RW(0x592c + 2u * (unsigned)k) != 0) cnt++;
  if (cnt >= 3) {
    cnt = 3;
    text_cursor(x, 0x18);
  } else {
    text_cursor(x + 8, 0x18);
    text_puts((const char *)&g_ds[0x3120]);      /* "Penalties:" */
    text_cursor(x, 0x20);
  }
  unsigned roster = RW(0x08fc + 2u * (unsigned)team);
  for (int k = base; k < base + 6 && cnt > 0; k++) {
    int16_t t = RSW(0x592c + 2u * (unsigned)k);
    if (t == 0) continue;
    cnt--;
    unsigned p = player_rec(k);
    const char *name = (const char *)&g_ds[(uint16_t)(0x16 * RB(p + 0x23) + roster + 0x0e)];
    char buf[0x20];
    snprintf(buf, sizeof buf, "%-7.6s%1d:%02d\n", name, t / 60, t % 60); /* DS:312c */
    text_puts(buf);
  }
  if (s_ty < 0x34) {
    s_color = col;
    fill(x - 2, s_ty, x + 0x57, 0x31);
  }
  panel_end();
}

/* 0000:189e "Select:" the player DS:a958[team] (set when a human switches skaters) */
static void f_0000_189e(int team) {
  panel_begin(team);  /* port extra: team colours */
  f_0000_16aa(team);
  int col = RSB(0x08fa + team);
  int x = team ? 0xe4 : 4;
  text_color(3, col);
  text_cursor(x, 0x18);
  text_puts((const char *)&g_ds[0x3154]);        /* "Select:" */
  text_cursor(x, 0x20);
  unsigned p = RW(0xa958 + 2u * (unsigned)team);
  char buf[0x20];
  snprintf(buf, sizeof buf, "%-9.8s%s", f_0000_8368(p),          /* DS:3166 (MCGA) */
           (const char *)&g_ds[RW(0x46 + 2u * RB(p + 0x22))]);    /* " G", " C", "RW" ... */
  text_puts(buf);
  WW(0xa958 + 2u * (unsigned)team, 0);
  panel_end();
}

/* 0000:13b4 whole team panel */
static void f_0000_13b4(int team) {
  panel_begin(team);  /* port extra: team colours */
  int col = RSB(0x08fa + team);
  int x = team ? 0xe0 : 0;
  set_clip(0, 0x36);
  s_color = col;
  fill(x, 0, x + 0x5f, 0x33);
  bevel(x, 0, 0x60, 0x34);
  set_clip(0, 0x32);
  text_color(3, FONT_TRANSPARENT);
  text_cursor(x + 0x30, 8);
  text_puts_centred((const char *)&g_ds[(uint16_t)(RW(0x590c + 2u * (unsigned)team) + 0x2d)]); /* team name */
  switch (RSB(0xa97e + team)) {
  case 0:
    text_cursor(x + 4, 0x28);
    text_puts((const char *)&g_ds[0x3116]);      /* "Line" */
    for (int l = 0; l < 3; l++) {
      int n = team * 3 + l;
      WB(0x8f88 + n, 0);
      f_0000_1516(n);
    }
    break;
  case 1: f_0000_1700(team); break;
  case 2: f_0000_189e(team); break;
  default: break;
  }
  panel_end();
}

/* 0000:1066 hud_panels_draw: once per (original) frame. */
void match_hud_panels(const Sprite *ebar) {
  s_ebar = ebar;
  WB(0x93a0, RB(0x93a0) + 1);
  if (RSB(0x93a0) >= 6) WB(0x93a0, 0);
  uint8_t mode = RB(0x5680);
  int8_t c = RSB(0x93a0);
  if (mode == 0 || mode == 3 || mode == 2) {
    f_0000_1a14();
    WW(0x1918, 8);
    if (dirty(0x5684)) {                         /* full redraw */
      set_clip(0, 0x36);
      s_color = 0;
      fill(0, 0x33, 0x13f, 0x35);
      set_clip(0, 0x32);
      for (int t = 0; t < 2; t++) {
        WB(0xa97e + t, RB(0x9a51) && RW(0xa958 + 2u * (unsigned)t) ? 2 : 0);
        ba96_set(t);
        f_0000_13b4(t);
      }
      goto out;
    }
    int t = c >= 3;
    if (c == 0 || c == 3) {
      bool back = false;
      switch (RSB(0xa97e + t)) {
      case 0:                                    /* every 100 ticks: penalties to show? */
        if (ba96(t) + 0x64 < now()) {
          ba96_set(t);
          int k;
          for (k = 0; k < 6; k++)
            if (RW(0x592c + 2u * (unsigned)(t * 6 + k)) != 0) break;
          if (k < 6) {
            f_0000_16aa(t);
            WB(0xa97e + t, 1);
          }
        }
        break;
      case 1:                                    /* penalties shown for 60 ticks */
        if (ba96(t) + 0x3c < now()) { ba96_set(t); back = true; }
        break;
      case 2:
        if (RB(0x9a51) == 0) back = true;
        break;
      default: break;
      }
      if (back) {                                /* back to the line bars */
        WB(0xa97e + t, 0);
        f_0000_16aa(t);
        f_0000_1516(c + 1);
        f_0000_1516(c + 2);
      }
    }
    switch (RSB(0xa97e + t)) {
    case 0: f_0000_1516(RSB(0x93a0)); break;
    case 1: f_0000_1700(t); break;
    case 2: if (RW(0xa958 + 2u * (unsigned)t) != 0) f_0000_189e(t); break;
    default: break;
    }
  } else {
    /* no panels (shot cam, fight, full-screen rink): redraw them later; a tired current
     * line shows its number at the bottom of the rink */
    WB(0x53fc, 1);
    if (c == 0 || c == 3) {
      int t = c >= 1;
      int8_t line = RSB(0x5910 + t);
      int8_t h = f_0000_166c(t, line);
      if (h > 10) {
        ba96_set(t);
      } else if (ba96(t) + 0x3c < now()) {
        ba96_set(t);
        char buf[8];
        snprintf(buf, sizeof buf, "%d", line + 1);  /* DS:3112 */
        match_hud_text(t ? 0x130 : 8, 0xb8, buf, 0, (unsigned)RSB(0x08fa + t), 0x1e); /* black on team colour */
      }
    }
  }
out:
  set_clip(0, HUD_H);
  font_set_clip_rows(0, VID_H);
}

/* --- HUD mode 2: the whistle text ---------------------------------------------------- */

/* 0000:8172: the referee's text DS:a980 in the scoreboard area, one line per '\n'; a line
 * starting with a byte 1/2 gets that team's colour as background. Runs when the
 * scoreboard is dirty (DS:5682). Like the original it splits DS:a980 in place. */
void match_hud_whistle(void) {
  if (!dirty(0x5682)) return;
  f_0000_1a14();
  set_clip(0, 0x36);
  s_color = 3;
  hline(0x60, 0xde, 0);
  s_color = 0;
  fill(0x60, 1, 0xdf, 0x31);
  fill(0, 0x34, 0x13f, 0x35);
  s_color = 0x0b;
  hline(0x60, 0xde, 0x32);
  s_color = 8;
  hline(0x60, 0xde, 0x33);
  text_cursor(0xa0, 8);
  unsigned si = 0xa980;
  do {
    text_color(3, 0);
    unsigned di = si;
    while (RB(si) != 0 && RB(si) != '\n') si++;
    if (RB(si) != 0) { WB(si, 0); si++; }
    if (RB(di) != 0) {
      if (RSB(di) < 3) {
        int g = RSB(di);
        di++;
        text_color(3, RSB(0x08f9 + g));
      }
      text_puts_centred((const char *)&g_ds[di]);
      text_putc('\n');
    }
  } while (RB(si) != 0);
  set_clip(0, HUD_H);
  font_set_clip_rows(0, VID_H);
}

/* --- HUD mode 5 ------------------------------------------------------------------------- */

/* 0000:198a: in the full-screen view the last minute (two with periods of 5+ minutes) of
 * the clock is shown as on-ice text for one frame. */
void match_hud_clock_text(void) {
  int lim = RB(0x08f1) < 5 ? 0x3c : 0x78;
  if (lim < RSW(0x8fb6)) return;
  unsigned t = RW(0x8fb6);
  char buf[12];
  snprintf(buf, sizeof buf, "%1u:%02u", t / 60, t % 60);  /* DS:3170 */
  match_hud_text(0x90, 6, buf, 3, 0, 0);
}
