/* The match's frame-loop controls: keyboard, pause/abort prompts, coach menus, period
 * break and match end. See match.h for the conventions and docs/match.md sections 1 and 4.
 *
 *   0000:528e  match_keyboard      F1 scroll mode, F2 full-screen rink, Ctrl+P, Ctrl+Q, Space,
 *                                  per-side keys by layout DS:5914[side]
 *   0000:5530  next_line, 0000:5576 line_change, 0000:5abe extra_attacker
 *   0000:598c  pull_goalie, 0000:415c (player back on the ice; its own copy is in match_ai.c)
 *   0000:7632  call_play, 0000:7708 play_assign
 *   0dfe:17d2  coach_menu          (+ 0dfe:192e menu build, 0dfe:1d34 score window,
 *                                   0dfe:1d22 game summary, 0dfe:211a, 0dfe:5680)
 *   0000:56a0  coach_team_menu     Modify Lines / Playbook / Call a Time-Out, 0000:5838 time-out
 *   state_match 00f6..0159 (period break), 01b0..02e0 (match end)
 *
 * Port model: the original blocks in yes_no_dialog / menu_run while its timer ISR keeps
 * running. Here a prompt or menu is a mode fed with keys (match_frame_key) and ticks
 * (match_frame_tick); game.c keeps calling match_tick() meanwhile. The sim is held the
 * way the original holds it: DS:0042 = 0 for the pause/abort prompts (and at the period
 * break, where the sim stopped itself), phase 6 for the Space coach menu.
 *
 * Also here: Game Options 0dfe:1a44 (+ 1b14/1bc6 build, 93fe/9320/939e option items; shown
 * once by the first coach menu, DS:ad96) and the GPARMS.BIN save 0000:ca84; the pre-game
 * coach menu (state_match 005d, match_frame_pregame); the team roster window
 * 0dfe:2416/2484/2632/2602 with the player card 2c70; the roster cursor 0dfe:285e and
 * Modify Lines 0dfe:4798. Ctrl+Enter (coach menu, Game Options) opens Adjust Joystick
 * 0dfe:7a20 from joystick.c. The Playbook 0dfe:5a8a with its play editor 6146 is at the end
 * (playbook_*, also for League Play's Coach Functions).
 *
 * The league end of the match (733a, 0dfe:5614, 3fb8, stats saving) is league_match_end()
 * in league.c, called by game.c after the box score. Not ported (on purpose): the
 * manual-quiz checksum that 192e/1d34 fold into DS:a964 (the port keeps the value
 * match_sim_setup sets). Port extra: F1 during a fight shows the fight controls. */
#include "match.h"

#include <stdio.h>
#include <string.h>

#include "exe.h"
#include "font.h"
#include "joystick.h"
#include "ui.h"
#include "team_colors.h"
#include "video.h"

#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

#define PHASE()  RB(DS_PHASE)

static const char *dstr(unsigned off) { return (const char *)&g_ds[off & 0xffff]; }

/* BIOS ticks (0040:006c) from the 60 Hz tick DS:5b06 (game-flow.md). */
static uint32_t bios_now(void) { return (uint32_t)(((uint64_t)ds_u32(DS_TICKS) * 65536u) / (27000u * 8u)); }

/* --- helpers copied from other files (static there) ------------------------------ */

static int16_t abs16(int16_t v) { return (int16_t)(v < 0 ? -v : v); }

/* 0dfe:af4b angle of (x, y) (as match_sim.c) */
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

/* 0dfe:1544 player rating (as match_sim.c): roster, player idx, a = penalise players
 * already in a line, c = subtract fatigue, e = position code or < 0. */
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

/* --- lines, goalie, plays ------------------------------------------------------------ */

/* 0000:5abe extra attacker for a pulled goalie: the best rated (1544 with fatigue, as a
 * forward) roster player who is not in the current line. */
static unsigned f_0000_5abe(unsigned team) {
  unsigned roster = RW(0x08fc + 2 * team);
  unsigned lp = (uint16_t)(RW(0x590c + 2 * team) + RB(0x5910 + team) * 6 + 0x12);
  uint8_t best = 0, bestv = 0;
  for (unsigned di = 0; di < RB(roster); di++) {
    int cx;
    for (cx = 0; cx < 6; cx++)
      if ((uint8_t)di == RB(lp + cx)) break;
    if (cx < 6) continue;                        /* on the ice */
    uint8_t v = f_0dfe_1544(roster, di & 0xff, 0, 1, 2);
    if (v >= bestv) { bestv = v; best = (uint8_t)di; }
  }
  return best;
}

/* 0000:5576 line change for `team` to line DS:5910[team] */
static void f_0000_5576(unsigned team) {
  WB(0x598e + team, 8);
  unsigned lp = (uint16_t)(RW(0x590c + 2 * team) + RSB(0x5910 + team) * 6 + 0x12);
  if (PHASE() == 6) return;
  unsigned p = team ? 0x5511 : DS_PLAYERS;
  for (int k = 0; k < 6; k++, p += PLAYER_SIZE) {
    unsigned al = (k == 0 && RB(0x591e + team)) ? f_0000_5abe(team) : RB(lp + (unsigned)k);
    WB(p + 0x29, al);
    if (RB(p + 0x15) & 0x20) WB(p + 0x23, al);
    if (RB(p + 0x23) == RB(p + 0x29)) match_sim_ai_73da(p);
  }
  if (RB(0x53f8) == 5) {
    char buf[8];
    snprintf(buf, sizeof buf, "%d", RSB(0x5910 + team) + 1);  /* DS:31d0 */
    match_hud_text(team ? 0x130 : 8, 0xb8, buf, (unsigned)RSB(0x08fa + team), 0, 0x50);
  }
}

/* 0000:5530 next_line(team): phases 1/4/5, rink view only */
void match_frame_next_line(unsigned team) {
  uint8_t ph = PHASE();
  if (ph != 4 && ph != 1 && ph != 5) return;
  if (RB(0x53f9) != 0) return;
  unsigned si = 0x5910 + (team & 0xff);
  WB(si, RB(si) + 1);
  if (RB(si) > 2) WB(si, 0);
  f_0000_5576(team & 0xff);
}

/* 0000:415c player p comes (back) on the ice. match_ai.c has the same routine (static). */
static void f_0000_415c(unsigned p) {
  WB(p + 0x18, 3);
  WB(p + 0x00, 3);
  WB(p + 0x19, 0xc0);
  WB(p + 0x01, 0xc0);
  WW(p + 4, RW(p + 4) + 0x50);
  WB(p + 0x23, RB(p + 0x29));
  WB(p + 0x27, RB(p + 0x27) & 0xf7);
  match_sim_ai_73da(p);
  if (RB(p + 0x22) == 0) {                       /* goalie slot */
    if (RB(0x591e + RB(p + 0x1d)) == 0) {        /* the goalie himself: back to the net */
      WB(p + 0x15, RB(p + 0x15) | 0xa1);
      WB(p + 0x1f, 6);
      WB(p + 0x20, 6);
      WW(p + 0x0c, RB(p + 0x1d) ? 0x0a90 : 0xf570);
      WW(p + 0x0e, 0);
      WB(p + 0x21, f_0dfe_af4b((int16_t)(RSW(p + 0x0c) - RSW(p + 2)), (int16_t)-RSW(p + 4)));
      return;
    }
    WB(p + 0x15, RB(p + 0x15) & 0xdf);           /* the extra attacker */
    WB(p + 0x16, 0);
    WB(p + 0x1a, 0);
  }
  if (PHASE() == 1) {
    WB(p + 0x1f, 6);
    unsigned si = RB(p + 0x1e) * 2u;
    WW(p + 0x0c, RW(0xab22 + si));
    WW(p + 0x0e, RW(0xacee + si));
    match_sim_keep_in_rink(p);
    WB(p + 0x21, RB(0xab10 + RB(p + 0x1e)));
    WB(p + 0x15, RB(p + 0x15) | 1);
    return;
  }
  if (PHASE() == 5) {
    WB(p + 0x15, RB(p + 0x15) | 1);
    WB(p + 0x1f, 2);
    WB(p + 0x20, 2);
    f_0000_3830(p);
  }
}

/* 0000:598c pull / return the goalie of `team` ("Pulling Goalie" / "Goalie"). The line
 * slot is updated in phases 1, 4 and 5; in phase 6 only the flag DS:591e toggles. */
void match_frame_pull_goalie(unsigned team) {
  team &= 0xff;
  unsigned p = team ? 0x5511 : DS_PLAYERS;
  if (RB(p + 0x1e) == RB(DS_PUCK_OWNER)) return;  /* not while he has the puck */
  bool upd = false;
  uint8_t ph = PHASE();
  if (ph == 1 || ph == 4 || ph == 5) upd = true;
  else if (ph != 6) return;
  WB(0x591e + team, RB(0x591e + team) == 0);
  const char *txt = dstr(RB(0x591e + team) ? 0x32f6 : 0x3306);
  int x = team ? 0x138 - (int)strlen(txt) * 8 : 8;
  match_hud_text(x, 0x22, txt, (unsigned)RSB(0x08fa + team), 0, 0x2d);
  if (!upd) return;
  /* 837e(p): result unused */
  if (RB(0x591e + team)) {
    WB(p + 0x29, f_0000_5abe(team));
  } else {
    unsigned lp = (uint16_t)(RW(0x590c + 2 * team) + RB(0x5910 + team) * 6u);
    WB(p + 0x29, RB(lp + 0x12));
    if (RB(p + 0x23) == RB(p + 0x29)) f_0000_415c(p);
  }
}

/* 0000:7708 give player p the play slot at si (target, path): order 10 */
static void f_0000_7708(unsigned p, unsigned si) {
  WB(p + 0x20, 0x0a);
  WB(p + 0x1f, 0x0a);
  WB(p + 0x28, 0);
  WW(p + 0x10, RW(si));
  WW(p + 0x12, RW(si + 2));
  WW(p + 0x0a, si + 4);
  if (RB(p + 0x1d) == 0) {
    WW(p + 0x10, (uint16_t)-RSW(p + 0x10));
    WW(p + 0x12, (uint16_t)-RSW(p + 0x12));
  }
}

/* 0000:7632 call_play(team, play): live play only; the 5 skaters get the play's slots */
static void f_0000_7632(unsigned team, unsigned play) {
  if (PHASE() != 4) return;
  unsigned rec = (uint16_t)(0x72 * (play & 0xff) + 0xb324);
  char buf[0x20];
  if (RB(rec) != 0) {
    snprintf(buf, sizeof buf, dstr(0x3ace), dstr(rec));  /* "Play: %s" */
    unsigned si = rec + 0x0e, p = team ? 0x553f : 0x542b;
    for (int k = 0; k < 5; k++, p += PLAYER_SIZE, si += 0x14) f_0000_7708(p, si);
  } else {
    snprintf(buf, sizeof buf, "%s", dstr(0x3ad8));      /* "(no play)" */
  }
  int x = (team & 0xff) ? 0x138 - (int)strlen(buf) * 8 : 8;
  match_hud_text(x, 0x0c, buf, (unsigned)RSB(0x08fa + (team & 0xff)), 0, 0x5a);
}

/* 0000:5838 time-out: one less left, DS:5988 = 1, everybody's fatigue halved */
static void f_0000_5838(unsigned team) {
  if (RB(0x5920 + team) == 0) return;
  WB(0x5920 + team, RB(0x5920 + team) - 1);
  WB(0x5988, 1);
  for (unsigned si = 0; si < 0x28; si++) WB(0x595f + si, RB(0x595f + si) >> 1);
}

/* --- modes ------------------------------------------------------------------------------ */

typedef enum {
  M_NONE,
  M_PAUSE_WAIT,     /* Ctrl+P: wait_ticks(15) before the prompt */
  M_PAUSE,          /* "Game is paused." */
  M_ABORT,          /* "Do you really want to abort this game? (Y/N)" */
  M_COACH,          /* 17d2 main menu over the 1d34 score window */
  M_SUMMARY,        /* 1d22 inside the coach menu */
  M_SUB,            /* 56a0 Coach <team> */
  M_SUB_MSG,        /* 56a0 time-out messages */
  M_SUB_CONFIRM,    /* 56a0 time-out Y/N */
  M_END_SUMMARY,    /* 1d22 after the game */
  M_OPTIONS,        /* 1a44 Game Options */
  M_LINES,          /* 4798 Modify Lines (roster cursor 285e) */
  M_JOYSTICK,       /* 7a20 Adjust Joystick (joystick.c) */
  M_PLAYBOOK,       /* 5a8a Playbook (playbook_*) */
  M_FIGHT_HELP,     /* port extra: F1 in a fight, the fight controls (sim paused) */
} Mode;

typedef enum { THEN_COACH_TOP, THEN_COACH_MENU, THEN_SUB, THEN_OPTIONS } Then;
enum { COACH_SPACE, COACH_PERIOD, COACH_PREGAME };

static Mode     s_mode;
static Then     s_then;              /* where M_SUMMARY / M_JOYSTICK return to */
static int      s_reason;
static uint8_t  s_saved_sim;         /* DS:0042 saved by the pause/abort prompts */
static int      s_wait, s_pending_key;
static const char *s_msg;
static char     s_msgbuf[0xc8];
static Menu     s_menu;              /* DS:130a, built by 192e */
static Menu     s_sub_menu;          /* DS:016a */
static bool     s_sub_menu_ok;
static unsigned s_sub_team;
static uint32_t s_sub_since;
static char     s_coach_text[2][0x22]; /* DS:aa90 / aab2 */
static MatchFrameResult s_result;
static bool     s_ended;
static uint32_t s_since;             /* menu_run / input_get timeout start (DS:5cac BIOS ticks) */

static bool        s_song_req, s_song_loop;
static const char *s_song;
static void song(const char *name, bool loop) { s_song_req = true; s_song = name; s_song_loop = loop; }

bool match_frame_song(const char **name, bool *loop) {
  if (!s_song_req) return false;
  s_song_req = false;
  *name = s_song;
  *loop = s_song_loop;
  return true;
}

bool match_frame_busy(void) { return s_mode != M_NONE; }


/* 0dfe:7a20 Adjust Joystick (joystick.c), then back to `then` */
static void adjust_joystick(Then then) {
  s_then = then;
  s_mode = M_JOYSTICK;
  joystick_adjust_start();
}

/* menu_open for a menu built at run time (0dfe:8216 + 80f0) */
static void menu_build(Menu *m, unsigned def, int x, int y, int n, const int *value, const char *const *text) {
  memset(m, 0, sizeof *m);
  m->def = def;
  m->count = n;
  m->x = x;
  m->y = y;
  int maxlen = 0;
  for (int i = 0; i < n; i++) {
    m->value[i] = value[i];
    m->text[i] = text[i];
    int len = (int)strlen(text[i]);
    if (len > maxlen) maxlen = len;
  }
  m->w = maxlen * 8 + 16;
  m->h = n * 16 + 8;
  m->current = 0;
}

static void then(Then t);
static void sub_show(void);

/* --- GPARMS.BIN (0000:ca84) ---------------------------------------------------------- */

/* 0000:ca84: if DS:0918 (settings changed: Game Options, F1, F2) write DS:0916 bytes from
 * DS:08ee to GPARMS.BIN at offset 0 (84d8 writes into the existing file). The original
 * calls it from its main loop between states; the port calls it when the match frame
 * code hands control back (pre-game menu done, match left). */
static void f_0000_ca84(void) {
  if (!RB(0x0918)) return;
  char path[1100];
  snprintf(path, sizeof path, "%s%s", match_sim_data_dir() ? match_sim_data_dir() : "", dstr(0x3d88));
  unsigned n = RW(0x0916);
  if (n > 0x100) n = 0x100;
  FILE *f = fopen(path, "r+b");
  if (!f) f = fopen(path, "wb");
  if (f) {
    fwrite(&g_ds[0x08ee], 1, n, f);
    fclose(f);
  }
  WB(0x0918, 0);
}

/* --- Game Options 0dfe:1a44 ------------------------------------------------------------ */

/* The menu DS:130a (shared with the coach menu) and its option list DS:a64c: per item the
 * option record { u8 id, u8 n, u16 label, u16 variable, n x { u8 value, u8 -, u16 text } }
 * and the item text buffer DS:9a90 + 0x28 * i. */
static Menu     s_opt;
static unsigned s_opt_rec[16];
static char     s_opt_text[16][0x28];
static Then     s_opt_then;

/* 0dfe:939e index of the current value of option record r (first match), or -1 */
static int f_0dfe_939e(unsigned r) {
  if (RB(r + 1) == 0) return -1;
  uint8_t v = RB(RW(r + 4));
  for (int i = 0; i < RB(r + 1); i++)
    if (RB(r + 6 + 4u * (unsigned)i) == v) return i;
  return -1;
}

/* 0dfe:9320 item text = sprintf("%s%s", label, current choice). (With a value that is not
 * in the table the original reads past it; the port leaves the text empty.) */
static void f_0dfe_9320(int i) {
  unsigned r = s_opt_rec[i];
  int k = f_0dfe_939e(r);
  if (k < 0) { s_opt_text[i][0] = 0; return; }
  snprintf(s_opt_text[i], sizeof s_opt_text[i], dstr(0x52a8), dstr(RW(r + 2)), dstr(RW(r + 8 + 4u * (unsigned)k)));
}

/* 0dfe:1bc6 append option record r to the menu (80f0, at most 0x14 items) */
static void f_0dfe_1bc6(unsigned r) {
  int i = s_opt.count;
  if (i >= 16) return;
  s_opt.value[i] = RB(r);            /* the high byte is stack garbage; menu_run returns al */
  s_opt_rec[i] = r;
  s_opt.text[i] = s_opt_text[i];
  s_opt.count++;
  f_0dfe_9320(i);
}

/* 0dfe:1b14 build the options menu at (0x28, 0x0c) */
static void f_0dfe_1b14(void) {
  memset(&s_opt, 0, sizeof s_opt);
  s_opt.def = 0x130a;
  s_opt.x = 0x28;
  s_opt.y = 0x0c;
  s_opt.value[0] = RW(0x110a);       /* "Looks OK to me" (0x82) */
  s_opt.text[0] = dstr(RW(0x110c));
  s_opt_rec[0] = 0;
  s_opt.count = 1;
  if (!RB(0x5998)) {                 /* pre-game only */
    f_0dfe_1bc6(0x12b0);             /* Player 1: (DS:0900) */
    f_0dfe_1bc6(0x12ce);             /* Player 2: (DS:0901) */
    if (RSB(0x08f4) >= 0 && RSB(0x08f5) >= 0) f_0dfe_1bc6(0x12ec); /* Play against each other / on same team (0912) */
    f_0dfe_1bc6(0x11a2);             /* Minutes per Period (08f1) */
    f_0dfe_1bc6(0x112a);             /* Players per Team (08f2) */
  }
  f_0dfe_1bc6(0x1148);               /* Full / Relaxed / Aussie Rules (08f0) */
  f_0dfe_1bc6(0x1166);               /* Computer Skill Level (08ef) */
  f_0dfe_1bc6(0x1184);               /* Game Speed (08ee) */
  f_0dfe_1bc6(0x1274);               /* Shot-Cam (08f3) */
  f_0dfe_1bc6(0x1292);               /* Fights (090f) */
  int maxlen = 0;                    /* 7d70 sizes the window once, at the first draw */
  for (int i = 0; i < s_opt.count; i++) {
    int len = (int)strlen(s_opt.text[i]);
    if (len > maxlen) maxlen = len;
  }
  s_opt.w = maxlen * 8 + 16;
  s_opt.h = s_opt.count * 16 + 8;
  s_opt.current = 0;
}

/* 0dfe:93fe the option with id: next choice (wrapping) into its variable, new item text */
static void f_0dfe_93fe(unsigned id) {
  int i;
  for (i = 0; i < s_opt.count; i++)
    if (i > 0 && (s_opt.value[i] & 0xff) == (int)id) break;
  if (i >= s_opt.count) return;
  unsigned r = s_opt_rec[i];
  int k = (int8_t)(f_0dfe_939e(r) + 1);
  if (RB(r + 1) <= k) k = 0;
  WB(RW(r + 4), RB(r + 6 + 4u * (unsigned)k));
  f_0dfe_9320(i);                    /* 927e: redraw the item */
}

static void options_open(Then t) {
  /* d2fb */
  f_0dfe_1b14();
  WW(0x5cac, 0x1554);
  s_opt_then = t;
  s_since = bios_now();
  s_mode = M_OPTIONS;
}

static void options_result(int r) {
  r &= 0xff;
  if (r == UI_CTRL_ENTER) {          /* 7eea, 7a20 Adjust Joystick, back to 1a53 */
    adjust_joystick(THEN_OPTIONS);
    return;
  }
  if (r >= 0xa0) {
    unsigned id = (unsigned)r & 0x7f;
    do f_0dfe_93fe(id);
    while ((r == 0xad || r == 0xae) && RB(0x0900) == RB(0x0901) && RB(0x0900) != 4); /* no shared controller */
    WB(0x0918, 1);
  }
  if (r == 0x80 || r <= 3) {         /* "Looks OK to me" (0x82 -> al 2), Esc, timeout */
    s_mode = M_NONE;
    then(s_opt_then);
  }
}

/* --- team roster window 0dfe:2416 / 2484, cursor 0dfe:285e -------------------------------- */

/* The window of side s (DS:9394[s]; x = 0 or 0xa0) shows team DS:9a70[s] with roster
 * DS:a642[s]. DS:a8b2 = lines mode, 9a74 = cursor shown at row DS:ba5a[s] / line b321,
 * DS:9a72[s] players of 93a8 + 5 s highlighted, a8af = player card (2c70) on. */
static bool s_roster_open[2];

/* 0dfe:2416 (and 2484): open / refresh the roster window of `team` */
static void f_0dfe_2416(unsigned team) {
  team &= 0xff;
  unsigned side;
  if (s_roster_open[0] && RB(0x9a70) == team) side = 0;
  else if (s_roster_open[1] && RB(0x9a71) == team) side = 1;
  else if (RB(0x599a)) side = team == RB(0x08f8) ? 0 : 1;   /* 2484 */
  else side = team == RB(0xbaf4) ? 0 : 1;
  WB(0xad28, 0x0d);                                          /* 6 on CGA */
  WW(0x9a7e, side);
  WB(0x9a70 + side, team);
  /* ce6a(team): the roster; for the match's teams that is DS:08fc / 08fe */
  WW(0xa642 + 2 * side, RW(team == RB(0x08f8) ? 0x08fc : 0x08fe));
  WB(0xbabc + side, 0);
  s_roster_open[side] = true;
}

/* 0dfe:2602 close the roster window of side s */
static void f_0dfe_2602(unsigned side) {
  if (!s_roster_open[side]) return;
  s_roster_open[side] = false;
  WB(0x9a70 + side, 0xff);
  WB(0xbabc + side, 1);
}

static int roster_count(void) { return RB(RW(0xa642 + 2 * RW(0x9a7e))); }

/* 0dfe:2a12 cursor to (row, line) (the rows are redrawn every frame here) */
static void f_0dfe_2a12(int row, int line) {
  WB(0xb321, line);
  WB(0xba5a + RW(0x9a7e), row);
}

/* 285e entry */
static void picker_begin(void) {
  unsigned side = RW(0x9a7e);
  WB(0x9a74, 1);
  if (RSB(0xba5a + side) < 0 || RB(0xba5a + side) >= roster_count()) WB(0xba5a + side, 0);
  f_0dfe_2a12(RSB(0xba5a + side), RSB(0xb321));
  s_since = bios_now();
}

/* 285e loop body for one input code (input_get(2 or 0x12)): 0 while it runs, else the
 * code; Enter / Space put the cursor row in DS:ae00. Up/Down move the row; Left/Right
 * move the row too outside lines mode, or the line when DS:bad0; C toggles the card. */
static int picker_code(int code) {
  unsigned side = RW(0x9a7e);
  int n = roster_count();
  int row = RSB(0xba5a + side), line = RSB(0xb321);
  bool done = false;
  switch (code) {
  case UI_TIMEOUT: case UI_ESC: done = true; break;
  case UI_SELECT: case UI_SPACE: WB(0xae00, RB(0xba5a + side)); done = true; break;
  case UI_LEFT: if (!RB(0xa8b2)) row--; else if (RB(0xbad0)) line--; break;
  case UI_RIGHT: if (!RB(0xa8b2)) row++; else if (RB(0xbad0)) line++; break;
  case UI_UP: row--; break;
  case UI_DOWN: row++; break;
  case 'C': case 'c': WB(0xa8af, RB(0xa8af) == 0); break;
  default: break;
  }
  if (n > 0) {
    if (row < 0) row = n - 1;
    if (row >= n) row = 0;
  }
  if (line < 0) line = 2;
  if (line >= 3) line = 0;
  f_0dfe_2a12(row, line);
  s_since = bios_now();
  if (!done) return 0;
  WB(0x9a74, 0);                     /* 2c2a closes the card */
  WB(0xbab1, 0);
  return code;
}

/* --- Modify Lines 0dfe:4798 --------------------------------------------------------------- */

static int         s_ln_step;        /* 0: pick a position, 1: pick the player for it */
static unsigned    s_ln_side;        /* [bp-0e] */
static int         s_ln_px;          /* prompt centre x ([bp-4]) */
static int         s_ln_pos;         /* [bp-6] slot in the line */
static const char *s_ln_prompt;

/* the 6 slots of line l of the coached team (GTEAMS record +0x12) */
static unsigned line_slots(int l) { return (uint16_t)(0xae1c + 0x41 * RSB(0xbaf4) + l * 6); }

/* 4910: "Select a position from one of the three lines." */
static void lines_select(void) {
  WB(0x9a72 + s_ln_side, 0);
  f_0dfe_2416(RB(0xbaf4));
  s_ln_side = RB(0x9a7e);
  s_ln_prompt = dstr(0x4a30);
  WB(0xbad0, 1);
  s_ln_step = 0;
  picker_begin();
  s_mode = M_LINES;
}

static void lines_begin(void) {
  WB(0xa8b2, 1);
  WB(0xa8af, 0);
  WB(0xb321, 0);
  s_ln_side = RB(0x9a70) == RB(0xbaf4) ? 0 : 1;
  s_ln_px = s_ln_side ? 0x14 : 0xf0;
  WB(0xbabc + s_ln_side, 1);
  lines_select();
}

static void lines_code(int code) {
  int r = picker_code(code);
  if (r == 0) return;
  unsigned side = s_ln_side;
  if (s_ln_step == 0) {
    if (r <= 2) {                    /* 4960: done */
      WB(0x9a72 + side, 0);
      WB(0xa8b2, 0);
      WB(0xbabc + side, 1);
      sub_show();                    /* back to the 56a0 loop */
      return;
    }
    unsigned si = line_slots(RSB(0xb321));
    int cl = -1;
    for (int k = 0; k < 6; k++)
      if (RB(si + (unsigned)k) == RB(0xae00)) cl = k;
    if (cl < 0) { lines_select(); return; }   /* not in that line */
    s_ln_pos = cl;
    WB(0x93a8 + side * 5, RB(0xae00));
    WB(0x9a72 + side, 1);
    WB(0xbad0, 0);
    s_ln_prompt = dstr(0x4a6e);      /* "Assign position to which player?" */
    s_ln_step = 1;
    picker_begin();
    return;
  }
  if (r > 2 && RB(0x93a8 + side * 5) != RB(0xae00)) {
    unsigned si = line_slots(RSB(0xb321));
    for (unsigned k = 0; k < 6; k++)  /* the new player's old slot in this line gets the old one */
      if (RB(si + k) == RB(0xae00)) { WB(si + k, RB(0x93a8 + side * 5)); break; }
    WB(si + (unsigned)s_ln_pos, RB(0xae00));
    WB(0x0e1c, 1);                   /* GTEAMS changed */
  }
  WB(0x9a72 + side, 0);              /* 2a60 */
  lines_select();
}

/* 0dfe:192e build the coach menu DS:130a at (0x58, 0x50) from the items at DS:110e.. */
static void f_0dfe_192e(void) {
  int value[8], n = 0;
  const char *text[8];
#define ITEM(item, t) do { value[n] = RW(item); text[n] = (t) ? (t) : dstr(RW((item) + 2)); n++; } while (0)
  if (!RB(0x5998)) ITEM(0x110e, NULL);           /* Play Hockey (pre-game) */
  else if (RB(0x5999)) ITEM(0x1116, NULL);       /* Return to Game */
  else ITEM(0x1112, NULL);                       /* Start Next Period */
  /* dd40 checksum - 0x9be added to DS:a964 (manual quiz): skipped */
  ITEM(0x111a, NULL);                            /* Game Options */
  if (RB(0x08f4) == 0) {
    snprintf(s_coach_text[0], sizeof s_coach_text[0], dstr(0x4426), dstr(0xae37 + 0x41u * RB(0x08f8)));
    ITEM(0x111e, s_coach_text[0]);               /* Coach <team 0> */
  }
  if (RB(0x08f5) == 0) {
    snprintf(s_coach_text[1], sizeof s_coach_text[1], dstr(0x4430), dstr(0xae37 + 0x41u * RB(0x08f9)));
    ITEM(0x1122, s_coach_text[1]);               /* Coach <team 1> */
  }
  ITEM(0x1126, NULL);                            /* Game Summary */
#undef ITEM
  menu_build(&s_menu, 0x130a, 0x58, 0x50, n, value, text);
}

/* 17d2 loop top (184b): the summary first while DS:939f (period not started), then the menu */
static void coach_top(void) {
  if (RB(0x5998) && RB(0x939f)) { s_mode = M_SUMMARY; s_then = THEN_COACH_MENU; return; }
  f_0dfe_192e();
  s_since = bios_now();
  s_mode = M_COACH;
}

/* 0dfe:17d2 coach_menu entry */
static void coach_open(int reason) {
  s_reason = reason;
  /* d2fb; 6250 music off; COACH.MUS looped (cc22(song, 1)) */
  song(dstr(0x4416), true);
  WB(0xad90, 1);
  WW(0x5cac, RB(0x5998) ? 0 : 0x1554);
  if (RB(0xad96)) {                              /* 1a44 Game Options, the first time */
    WB(0xad96, 0);
    options_open(THEN_COACH_TOP);
    return;
  }
  coach_top();
}

void match_frame_pregame(void) {
  s_result = MF_RUNNING;
  s_ended = false;
  s_roster_open[0] = s_roster_open[1] = false;
  WB(DS_SIM_ENABLED, 0);                         /* state_match starts the sim only at 00ba */
  WB(0x5998, 0);                                 /* match_sim_setup set it (state_match 0080) */
  coach_open(COACH_PREGAME);
}

/* 528e after the Space coach menu: 939f = 0, 5868, 53fc = 1, 7276 faceoff_setup. Those
 * are static in match_sim.c and only reachable through match_sim_period_break(), which
 * does them between intermission resets; run it and undo the resets (fatigue DS:595f,
 * acec, 5987 and the outputs of the 70c6 it runs after 7276), then do the CPU line changes
 * that 7276 skipped because period_break had cleared DS:acec (58f4 is the last call of
 * 7276 that has an effect). */
static void space_menu_done(void) {
  uint8_t fat[0x28], ba52[6];
  memcpy(fat, &g_ds[0x595f], sizeof fat);
  memcpy(ba52, &g_ds[0xba52], sizeof ba52);
  uint8_t acec = RB(0xacec), c5987 = RB(0x5987), ad3a = RB(0xad3a), ad3b = RB(0xad3b);
  uint8_t sim = RB(DS_SIM_ENABLED), a58 = RB(0x9a58);
  WB(0x9a58, 0);
  match_sim_period_break();
  memcpy(&g_ds[0x595f], fat, sizeof fat);
  memcpy(&g_ds[0xba52], ba52, sizeof ba52);
  WB(0xacec, acec);
  WB(0x5987, c5987);
  WB(0xad3a, ad3a);
  WB(0xad3b, ad3b);
  WB(DS_SIM_ENABLED, sim);
  WB(0x9a58, a58);
  match_sim_ai_58f4(0);
  match_sim_ai_58f4(1);
}

/* 17d2 exit (1910): set_sim_rate, menu timeout back, then the caller's continuation */
static void coach_done(int r) {
  if (r == 0x80) r = 3;
  WW(DS_SIM_STEP, RW(0x0e00 + 2u * RB(0x08ee)));  /* 0000:c77a */
  WW(0x5cac, 0x1554);
  s_mode = M_NONE;
  /* COACH.MUS ends here: on the period / time-out paths the faceoff setup 7276 (below,
   * synchronously) stops it with its own forced tune; a queued stop would kill that tune. */
  if (s_reason == COACH_PREGAME) {               /* state_match 0070..007d */
    song(NULL, false);
    f_0000_ca84();
    if (r <= 2) { WW(0xbaac, 3); s_result = MF_TO_MENU; }
    else s_result = MF_PREGAME_PLAY;
    return;
  }
  if (s_reason == COACH_PERIOD) {
    if (!RB(DS_MATCH_EXIT)) match_sim_period_break();   /* state_match 0114..0159 */
  } else {
    space_menu_done();                                   /* 528e 5474..5481 */
  }
}

/* 56a0 loop top (56b2) */
static void sub_show(void) {
  unsigned team = s_sub_team;
  WB(0x9a82, team);
  WB(0x599a, 1);
  WB(0xbaf4, RB(0x08f8 + team));
  f_0dfe_2416(RB(0xbaf4));                       /* the team's roster window */
  if (!s_sub_menu_ok) { menu_open(&s_sub_menu, 0x016a); s_sub_menu_ok = true; }
  s_sub_menu.x = team ? 0x10 : 0xb0;             /* DS:016c */
  WW(0x5cac, 0x2aa8);
  s_sub_since = bios_now();
  s_mode = M_SUB;
}

static void sub_exit(void) {
  f_0dfe_2602(0);
  f_0dfe_2602(1);
  then(THEN_COACH_MENU);                         /* back in 17d2: 18a8 -> 184b */
}

/* 56a0 "Call a Time-Out" */
static void sub_timeout(void) {
  unsigned team = s_sub_team;
  if (RB(0x5988)) s_msg = dstr(0x320c);                     /* already active */
  else if (!RB(0x5998) || !RB(0x5999)) s_msg = dstr(0x3250); /* only during regular play */
  else if (RB(0x5920 + team) == 0) s_msg = dstr(0x32d2);     /* none left */
  else {
    snprintf(s_msgbuf, sizeof s_msgbuf, dstr(0x3286), RB(0x5920 + team),
             dstr(RB(0x5920 + team) > 1 ? 0x3282 : 0x3284));
    s_msg = s_msgbuf;
    s_mode = M_SUB_CONFIRM;
    return;
  }
  s_mode = M_SUB_MSG;
}

static void sub_key(int key) {
  int raw = menu_key(&s_sub_menu, key);
  if (raw == 0) return;
  int r = raw & 0xff;            /* al: "Looks OK to me" is 0x80 + 0x82 -> 2 */
  if (r == 0x20 || r == 1 || r == 2) { sub_exit(); return; }
  switch (r) {
  case 0x80: lines_begin(); return;                                        /* 0dfe:4798 */
  case 0x81:                                                               /* 0dfe:5a8a */
    f_0dfe_2602(0);
    f_0dfe_2602(1);
    playbook_open();
    s_mode = M_PLAYBOOK;
    return;
  case 0x82: sub_timeout(); return;
  default: sub_show(); return;
  }
}

static void coach_result(int r) {
  switch (r) {
  case 0x11: WB(DS_MATCH_EXIT, 1); r = 2; break; /* Ctrl+Q */
  case UI_TIMEOUT: if (RB(0x5998)) r = 0xff; break;
  case UI_CTRL_ENTER: adjust_joystick(THEN_COACH_MENU); return;                          /* 7a20 */
  case 0x81: options_open(THEN_COACH_MENU); return;                                        /* 1a44 */
  case 0x82: case 0x83: s_sub_team = (unsigned)(r - 0x82); sub_show(); return;             /* 56a0 */
  case 0x84: s_mode = M_SUMMARY; s_then = THEN_COACH_MENU; return;                         /* 1d22 */
  default: break;
  }
  if (r == 0x80 || r <= 3) { coach_done(r); return; }
  then(THEN_COACH_MENU);                         /* loop 184b */
}

static void coach_key(int key) {
  int r = menu_key(&s_menu, key);
  if (r != 0) coach_result(r);
}

static void then(Then t) {
  switch (t) {
  case THEN_COACH_TOP: coach_top(); break;
  case THEN_COACH_MENU: f_0dfe_192e(); s_since = bios_now(); s_mode = M_COACH; break;
  case THEN_SUB: sub_show(); break;
  case THEN_OPTIONS: s_since = bios_now(); s_mode = M_OPTIONS; break;  /* 1a53: same menu again */
  }
}

/* input_get(8) as yes_no_dialog waits for it: any key with a code */
static int prompt_code(int key) { return ui_key_code(key, 8); }

/* --- port extra: fight help (F1 during a fight) ------------------------------------------ */

/* The fight screen is up (view 2, FIGHT loaded by 627c) in a real match. */
static bool fight_on_screen(void) {
  return !RB(DS_DEMO) && RB(0x5681) == 2 && RB(0xad10) != 0 && RB(0xbab2) == 0 && PHASE() == 7;
}

/* From the fight sim (match_fight.c): moves 0/1 guard head/body (up/down), A + up = head
 * punch (2), A = body punch (3), A held toward the other = grab (4 -> headlock 0x0d/0x0c);
 * a head punch is blocked only by the head guard, a body punch only by the body guard, the
 * grab by the head guard; in the headlock A punches (7); with the other down, A at his spot
 * dives on him (0x0e) and A punches from on top (0x10). Hits only land up close. */
static const char *const k_fight_help[] = {
  "FIGHT CONTROLS",
  "",
  "Left / Right   move",
  "Up             guard your head",
  "Down           guard your body",
  "Fire + Up      punch to the head",
  "Fire           punch to the body",
  "Hold Fire and",
  "push toward    grab a headlock",
  "",
  "Head punches get past a body",
  "guard, body punches past a head",
  "guard. A head guard stops grabs.",
  "Punches only land up close.",
  "In a headlock: Fire to punch.",
  "He's down: Fire on top of him",
  "to jump on, then Fire to punch.",
  "Keyboard: up-toward = head",
  "punch, down-toward = body punch.",
  "",
  "Press any key to fight",
};

static void fight_help_draw(void) {
  int n = (int)(sizeof k_fight_help / sizeof k_fight_help[0]);
  int w = 34 * 8 + 16, h = n * 8 + 14;
  int x = (320 - w) / 2, y = (VID_H - h) / 2;
  ui_window(x, y, w, h, 3, 1, true);
  font_set_color(0, FONT_TRANSPARENT);
  for (int i = 0; i < n; i++) {
    const char *s = k_fight_help[i];
    int tx = i == 0 || i == n - 1 ? x + (w - font_line_width(s)) / 2 : x + 8;
    font_draw_text(VID_ORIGIN_X() + tx, y + 7 + i * 8, s, -1);
  }
}

static void fight_hint_draw(void) {
  static const char hint[] = "F1: Help";
  int w = font_line_width(hint) + 8;
  int x = 320 - w - 2, y = 2;
  vid_fill_rect(VID_ORIGIN_X() + x, y, w, 11, 3);
  font_set_color(0, FONT_TRANSPARENT);
  font_draw_text(VID_ORIGIN_X() + x + 4, y + 2, hint, -1);
}

/* --- 0000:528e, one key ------------------------------------------------------------------ */

static void f_0000_528e_key(int key) {
  if (RB(DS_DEMO)) {                             /* any key ends the demo */
    WB(0x599b, 1);
    WB(DS_SIM_ENABLED, 0);
    WB(DS_MATCH_EXIT, 1);
    WW(0xbaac, 3);
    return;
  }
  int ascii = key & 0xff;
  if (ascii == 0) {
    int scan = (key >> 8) & 0xff;
    if (scan == 0x3b && fight_on_screen()) {     /* port extra: F1 in a fight = its controls */
      s_saved_sim = RB(DS_SIM_ENABLED);
      WB(DS_SIM_ENABLED, 0);
      s_mode = M_FIGHT_HELP;
      return;
    }
    if (scan == 0x3b) {                          /* F1: smooth / jump scrolling */
      if (RB(0x53f9) != 0) return;
      WB(0x0910, RB(0x0910) == 0);
      WB(0x0918, 1);
    } else if (scan == 0x3c) {                   /* F2: full-screen rink in live play */
      if (RB(0x53f9) != 0 || PHASE() != 4) return;
      if (RB(0x53f8) == 5) {
        WB(0x53f8, 0);
        WB(0x53fa, 1);
        WB(0x53fc, 1);
        WB(0x090e, 0);
      } else {
        WB(0x53f8, 5);
        WB(0x090e, 1);
      }
      WB(0x0918, 1);
    }
    return;
  }
  int c = (ascii >= 'a' && ascii <= 'z') ? ascii - 0x20 : ascii;  /* 1c26:194e toupper */
  if (c == 0x10) {                               /* Ctrl+P */
    s_saved_sim = RB(DS_SIM_ENABLED);
    WB(DS_SIM_ENABLED, 0);
    WW(0x5cac, 0);
    s_wait = 0x0f;                               /* wait_ticks(15) */
    s_pending_key = 0;
    s_mode = M_PAUSE_WAIT;
    return;
  }
  if (c == 0x11) {                               /* Ctrl+Q */
    s_saved_sim = RB(DS_SIM_ENABLED);
    WB(DS_SIM_ENABLED, 0);
    s_mode = M_ABORT;
    return;
  }
  if (c == 0x20) {                               /* Space: coach menu before the drop */
    if (PHASE() != 1 && PHASE() != 2) return;
    WB(DS_PHASE, 6);
    song(NULL, false);                           /* 67c0 */
    coach_open(COACH_SPACE);
    return;
  }
  for (unsigned side = 0; side < 2; side++) {
    unsigned gt = RW(0x590c + 2 * side);         /* GTEAMS record: plays at +0x24..0x27 */
    if (RB(0x5914 + side) == 0) {                /* Tab, 1-4, 5 */
      if (c == 9) { if (RB(0x5916 + side)) match_frame_next_line(side); }
      else if (c >= 0x31 && c <= 0x34) f_0000_7632(side, RB(gt + (unsigned)c - 0x0d));
      else if (c == 0x35) match_frame_pull_goalie(side);
    } else if (RB(0x5914 + side) == 1) {         /* Backspace, 8 9 0 -, = */
      if (c == 8) { if (RB(0x5916 + side)) match_frame_next_line(side); }
      else if (c == 0x2d) f_0000_7632(side, RB(gt + 0x27));
      else if (c == 0x30) f_0000_7632(side, RB(gt + 0x26));
      else if (c == 0x38 || c == 0x39) f_0000_7632(side, RB(gt + (unsigned)c - 0x14));
      else if (c == 0x3d) match_frame_pull_goalie(side);
    }
  }
}

void match_frame_key(int key) {
  switch (s_mode) {
  case M_NONE: f_0000_528e_key(key); break;
  case M_PAUSE_WAIT: if (!s_pending_key) s_pending_key = key; break; /* stays in the BIOS buffer */
  case M_FIGHT_HELP:
    if (prompt_code(key) == UI_NONE) break;
    WB(DS_SIM_ENABLED, s_saved_sim);
    s_mode = M_NONE;
    break;
  case M_PAUSE:
    if (prompt_code(key) == UI_NONE) break;
    WW(0x5cac, 0x1554);
    WB(DS_SIM_ENABLED, s_saved_sim);
    s_mode = M_NONE;
    break;
  case M_ABORT: {
    int code = prompt_code(key);
    if (code == UI_NONE) break;
    s_mode = M_NONE;
    if (code == 'Y') {
      WB(DS_MATCH_EXIT, 1);
      WW(0xbaac, 3);
    } else {
      WB(DS_SIM_ENABLED, s_saved_sim);
    }
    break;
  }
  case M_COACH: s_since = bios_now(); coach_key(key); break;
  case M_OPTIONS: {
    s_since = bios_now();
    int r = menu_key(&s_opt, key);
    if (r != 0) options_result(r);
    break;
  }
  case M_LINES: {
    int code = ui_key_code(key, 0);
    if (code != UI_NONE) lines_code(code);
    break;
  }
  case M_JOYSTICK:
    joystick_adjust_key(key);
    if (!joystick_adjust_active()) then(s_then);
    break;
  case M_PLAYBOOK:
    playbook_key(key);
    if (!playbook_active()) sub_show();          /* back in the 56a0 loop */
    break;
  case M_SUMMARY:                               /* 5680: " Press RETURN... ", input_get(0) */
    if (ui_key_code(key, 0) != UI_NONE) then(s_then);
    break;
  case M_SUB: sub_key(key); break;
  case M_SUB_MSG:
    if (prompt_code(key) != UI_NONE) sub_show();
    break;
  case M_SUB_CONFIRM: {
    int code = prompt_code(key);
    if (code == UI_NONE) break;
    if (code == 'Y') f_0000_5838(s_sub_team);
    sub_show();
    break;
  }
  case M_END_SUMMARY:
    if (ui_key_code(key, 0) == UI_NONE) break;
    WW(0x5cac, 0x1554);
    WW(0xbaac, 3);
    s_mode = M_NONE;
    s_result = MF_TO_MENU;
    break;
  }
}

/* --- per tick ------------------------------------------------------------------------------ */

/* state_match exit path 01b0..02e0 */
static void match_end(void) {
  s_ended = true;
  WB(DS_SIM_ENABLED, 0);
  song(NULL, false);                             /* 6680 */
  if (RB(0x599b) == 0) { s_result = MF_TO_QUIT_PROMPT; return; }  /* aborted: state 2 */
  if (RB(DS_DEMO)) { s_result = RW(0xbaac) == 3 ? MF_TO_MENU : MF_TO_TITLE; return; }
  bool win = (RSB(0x08f4) >= 0 && RB(0x5912) >= RB(0x5913)) ||
             (RSB(0x08f5) >= 0 && RB(0x5913) >= RB(0x5912));
  if (win) {
    song(dstr(0x30f2), true);                    /* VICTORY.MUS */
    WB(0xad90, 1);
  }
  WW(0x5cac, 0);
  s_mode = M_END_SUMMARY;                        /* 0dfe:1d22 box score, then state 3 */
  /* league play (DS:add8 = 1/2): 733a, 0dfe:5614, 3fb8, stats: league_match_end (game.c) */
}

/* control goes back to the caller (state change): settings to GPARMS.BIN (ca84, main loop) */
static MatchFrameResult hand_back(void) {
  MatchFrameResult r = s_result;
  s_result = MF_RUNNING;
  /* 02d6: d15e, except after a finished league game (0275..02ce flushes them instead) */
  if (s_ended && !(RB(0x599b) && !RB(DS_DEMO) && (RB(0xadd8) == 1 || RB(0xadd8) == 2)))
    match_sim_rosters_forget();
  s_ended = false;
  s_mode = M_NONE;
  s_roster_open[0] = s_roster_open[1] = false;
  f_0000_ca84();
  return r;
}

static bool timed_out(void) { return RW(0x5cac) && bios_now() - s_since >= RW(0x5cac); }

MatchFrameResult match_frame_tick(void) {
  if (s_result != MF_RUNNING) return hand_back();
  switch (s_mode) {
  case M_COACH: if (timed_out()) coach_result(UI_TIMEOUT); break;
  case M_OPTIONS: if (timed_out()) options_result(UI_TIMEOUT); break;
  case M_LINES: if (timed_out()) lines_code(UI_TIMEOUT); break;
  case M_JOYSTICK:
    joystick_adjust_tick();
    if (!joystick_adjust_active()) then(s_then);
    break;
  case M_PLAYBOOK:
    playbook_tick();
    if (!playbook_active()) sub_show();
    break;
  case M_PAUSE_WAIT:
    if (--s_wait <= 0) {
      s_mode = M_PAUSE;
      if (s_pending_key) { int k = s_pending_key; s_pending_key = 0; match_frame_key(k); }
    }
    break;
  case M_SUB:
    if (bios_now() - s_sub_since >= RW(0x5cac)) sub_exit();  /* menu_run timeout: 1 */
    break;
  case M_NONE:
    if (s_ended) break;
    if (RB(DS_DEMO)) {                           /* 528e: a joystick button ends the demo */
      for (unsigned n = 0; n < 2; n++) {
        if (!RB(n ? 0x93a1 : 0x939e)) continue;
        unsigned c = RW(0x2974 + 2 * n);         /* controller_read(n) -> DS:5fc2 */
        if (RB(c) || RB(c + 1)) f_0000_528e_key(0);
      }
    }
    if (match_over()) { match_end(); break; }
    if (RB(0x9354)) {                            /* period over: 00fd..0105 */
      WB(DS_PHASE, 6);
      song(NULL, false);                         /* 67c0 */
      coach_open(COACH_PERIOD);
    }
    break;
  default: break;
  }
  if (s_result != MF_RUNNING) return hand_back();
  return MF_RUNNING;
}

/* --- drawing --------------------------------------------------------------------------- */

static int s_tx, s_tx0, s_ty;
static void cursor(int x, int y) { if (x != -1) { s_tx = x; s_tx0 = x; } if (y != -1) s_ty = y; }

/* Port extra (true colour): the box score's name bars (colour DS:08fa[t]) in the team's own
 * colour, with readable black/white text on them (colour 3). */
static void team_ink(unsigned t, int col) {
  if (!g_opt_team_colors) return;
  uint32_t bg = team_side_color((int)t, 3);
  vid_override_color((uint8_t)col, bg);
  vid_override_color(3, team_text_color(bg));
}
static void team_ink_off(int col) {
  if (!g_opt_team_colors) return;
  vid_override_off((uint8_t)col);
  vid_override_off(3);
}
static void puts8(const char *s) {
  for (; *s; s++) {
    if (*s == '\n') { s_ty += 8; s_tx = s_tx0; continue; }
    font_draw_char(VID_ORIGIN_X() + s_tx, s_ty, *s);
    s_tx += 8;
  }
}

/* 0dfe:211a the players of `list` (20 counters by roster index) with "(n)" if > 1 */
static void f_0dfe_211a(int x, unsigned list, unsigned team) {
  unsigned roster = RW(0x08fc + 2 * team);
  for (unsigned i = 0; i < 0x14; i++) {
    if (RB(list + i) == 0) continue;
    cursor(x, s_ty + 8);
    if (s_ty > 0xb8) return;
    puts8(dstr(roster + i * 0x16 + 0x0e));
    if (RB(list + i) > 1) {
      char buf[8];
      cursor(x + 0x70, -1);
      snprintf(buf, sizeof buf, dstr(0x4506), RB(list + i));  /* "(%d)" */
      puts8(buf);
    }
  }
}

/* 0dfe:1d34 score window: (0, 0, 320, 0x34) above the coach menu; full screen with the
 * goals, assists and penalties for the game summary (1d22). */
static void f_0dfe_1d34(bool full) {
  int ox = VID_ORIGIN_X();
  int h = full ? 0xc8 : 0x34;
  ui_window(0, 0, 0x140, h, 1, 3, false);
  font_set_color(3, FONT_TRANSPARENT);
  vid_fill_rect(ox + 3, 0x13, 0x13c - 3 + 1, 1, 3);
  vid_fill_rect(ox + 0xa0, 0x13, 1, h - 5 - 0x13 + 1, 3);
  cursor(8, 8);
  if (RB(0x599b)) {
    puts8(dstr(0x4460));                         /* Final */
    if (RSB(0x9355) > 3) puts8(dstr(0x4466));    /* " - Overtime" */
  } else {
    int p = RSB(0x9355);
    bool ot = false;
    if (!RB(0x5999)) p--;
    else if (p > 3) { ot = true; p -= 3; }
    static const unsigned name[] = { 0x4472, 0x447c, 0x4482, 0x448a };  /* Pre-Game First Second Third */
    puts8(dstr(p >= 0 && p <= 3 ? name[p] : 0x4490));                 /* else Overtime */
    if (ot) puts8(dstr(0x449a));
    if (p != 0) puts8(dstr(RB(0x5999) ? 0x44a4 : 0x44ac));             /* " Period" / " Intermission" */
  }
  /* DS:a964 = 0x9be (manual quiz): skipped */
  char buf[0x20];
  for (unsigned t = 0; t < 2; t++) {
    int x = 8 + (int)t * 0xa0;
    int col = RSB(0x08fa + t);
    font_set_color(3, FONT_TRANSPARENT);
    cursor(x + 0x50, 0x18);
    puts8(dstr(0x44ba));                         /* "1 2 3  T" */
    team_ink(t, col);                            /* port extra: team-coloured bars */
    font_set_color(3, col);
    cursor(x, 0x20);
    snprintf(buf, sizeof buf, dstr(RB(0x5918 + t) >= 10 ? 0x44c4 : 0x44cc),
             dstr((uint16_t)(0x41 * RSB(0x08f8 + t) + 0xae37)));
    puts8(buf);
    for (int k = 0; k < 3; k++) {
      int per = RSB(0x9355);
      if (k + 1 < per || (k + 1 == per && RB(0x5999))) {
        snprintf(buf, sizeof buf, dstr(k == 0 ? 0x44d6 : 0x44da), RB(0x5918 + t + 2u * (unsigned)k));
        puts8(buf);
      } else {
        puts8(dstr(k == 0 ? 0x44de : 0x44e0));
      }
    }
    snprintf(buf, sizeof buf, dstr(0x44e4), RB(0x5912 + t));
    puts8(buf);
    if (!full) { team_ink_off(col); continue; }
    font_set_color(4, FONT_TRANSPARENT);
    cursor(x, 0x30);
    puts8(dstr(0x44e8));                         /* Goals: */
    font_set_color(3, col);
    f_0dfe_211a(x + 8, 0x599c + 0x14 * t, t);
    if (s_ty > 0xa8) { team_ink_off(col); continue; }
    cursor(x, s_ty + 0x10);
    font_set_color(4, FONT_TRANSPARENT);
    puts8(dstr(0x44f0));                         /* Assists: */
    font_set_color(3, col);
    f_0dfe_211a(x + 8, 0x59c4 + 0x14 * t, t);
    if (s_ty > 0xa8) { team_ink_off(col); continue; }
    cursor(x, s_ty + 0x10);
    font_set_color(4, FONT_TRANSPARENT);
    puts8(dstr(0x44fa));                         /* Penalties: */
    font_set_color(3, col);
    f_0dfe_211a(x + 8, 0x59ec + 0x14 * t, t);
    team_ink_off(col);
  }
}

/* 0dfe:1d22 = 1d34(1) + 0dfe:5680 */
static void f_0dfe_1d22_draw(void) {
  f_0dfe_1d34(true);
  font_set_color(3, 0);
  cursor(0xb8, 0xc0);
  puts8(dstr(0x4d78));                           /* " Press RETURN... " */
}

/* text_puts_centred (0dfe:bcae) on x = cx */
static void puts_centred(int cx, int y, const char *s) {
  cursor(cx - (int)strlen(s) * 4, y);
  puts8(s);
}

/* 0dfe:2632 row i of the roster window of side s (window y 0x18, rows from +8) */
static void f_0dfe_2632(unsigned side, int i) {
  unsigned roster = RW(0xa642 + 2 * side);
  int x = side ? 0xa0 : 0, fill = RB(0xad28);
  char buf[0x40];
  cursor(x + 8, 0x18 + 8 + i * 8);
  if (RB(roster) <= i) {
    font_set_color(3, fill);
    puts8(dstr(0x454c));                         /* blank row */
    return;
  }
  int bg = fill;
  if (RB(0x9a74) && RSB(0xba5a + side) == i) bg = 0;          /* cursor */
  for (int k = 0; k < RSB(0x9a72 + side); k++)                 /* picked players */
    if (RB(0x93a8 + side * 5 + (unsigned)k) == i) bg = bg == 0 ? 0x0a : 2;
  unsigned rec = roster + 0x16u * (unsigned)i + 3;
  int pos = RB(0x1362 + (RW(rec + 5) & 0xf));   /* "GFFFDD" */
  if (RB(0xa8b2)) {                              /* lines: name, then the slot in lines 1-3 */
    font_set_color(3, fill);
    snprintf(buf, sizeof buf, dstr(0x4560), pos, dstr(rec + 0x0b));
    puts8(buf);
    unsigned si = (uint16_t)(0xae1c + 0x41 * RSB(0x9a70 + side));
    for (int l = 0; l < 3; l++, si += 6) {
      int cl = 6;
      for (int k = 0; k < 6; k++)
        if (RB(si + (unsigned)k) == i) cl = k;
      font_set_color(3, l == RSB(0xb321) ? bg : fill);
      puts8(dstr(RW(0x136a + 2u * (unsigned)cl)));  /* " G", " C", "rW", .. "  " */
    }
    return;
  }
  if (RB(rec + 5) & 0xf) snprintf(buf, sizeof buf, dstr(0x456a), pos, dstr(rec + 0x0b), RB(rec + 2), RB(rec + 3));
  else snprintf(buf, sizeof buf, dstr(0x457a), pos, dstr(rec + 0x0b));  /* goalie */
  font_set_color(3, bg);
  puts8(buf);
}

/* 0dfe:2484 the roster window of side s: (x, 0x18, 0xa0, 0xb0), fill DS:ad28, frame 3 */
static void f_0dfe_2484_draw(unsigned side) {
  int team = RSB(0x9a70 + side);
  int x = side ? 0xa0 : 0, fill = RB(0xad28);
  char buf[0x40];
  ui_window(x, 0x18, 0xa0, 0xb0, fill, 3, false);
  font_set_color(3, fill);
  cursor(x + 0x60, 0x18);
  puts8(dstr(RB(0xa8b2) ? 0x450c : 0x4514));    /* "L 1 2 3" / "   G  A" */
  cursor(x + 8, 0x18);
  if (team < 0x14) {
    unsigned t = (uint16_t)(0x41 * team);
    puts8(dstr(0xae37 + t));
    if (RB(0xae42 + t)) {
      snprintf(buf, sizeof buf, dstr(0x451c), dstr(0xae42 + t));  /* "GM: %s" */
      puts_centred(x + 0x50, 0x18 + 0xa8, buf);
    }
  } else {
    puts8(dstr(0x4524));                         /* MINOR TEAM */
  }
  for (int i = 0; i < 0x14; i++) f_0dfe_2632(side, i);
}

/* 0dfe:2c70 the player card of the cursor row, beside the roster window */
void f_0dfe_2c70_draw(void) {
  unsigned side = RW(0x9a7e);
  unsigned roster = RW(0xa642 + 2 * side);
  int i = RSB(0xba5a + side);
  if (i < 0 || i >= RB(roster)) return;
  int x = (side ? 0 : 0xa0) + 0x10, fill = 6;    /* 7 on CGA */
  char buf[0x60];
  ui_window(x, 0x30, 0x80, 0x68, fill, 3, true);
  font_set_color(3, fill);
  puts_centred(x + 0x40, 0x38, dstr((uint16_t)(0xae37 + 0x41 * RSB(0x9a70 + side))));
  unsigned rec = roster + 0x16u * (unsigned)i + 3;
  unsigned w = RW(rec + 5);
  cursor(x + 8, 0x40);
  snprintf(buf, sizeof buf, dstr(0x45b4), RB(rec + 8), dstr(rec + 0x0b));   /* "#%-2d %s\n" */
  puts8(buf);
  snprintf(buf, sizeof buf, dstr(0x45be), RB(0x1362 + (w & 0xf)));         /* "Position: %c" */
  puts8(buf);
  int ht = (int)((w >> 8) & 0xf) + 0x41;
  snprintf(buf, sizeof buf, dstr(0x45ce), ht / 12, ht % 12, (int)((w >> 12) & 0xf) * 3 + 0xa7, RB(rec + 7) + 0x11);
  puts8(buf);
  if (RB(rec + 5) & 0xf) snprintf(buf, sizeof buf, dstr(0x45e8), RB(rec + 2), RB(rec + 3), RB(rec + 4), RW(rec));
  else snprintf(buf, sizeof buf, dstr(0x461c), RW(rec + 2), RW(rec), RB(rec + 4));  /* goalie */
  puts8(buf);
}

static void rosters_draw(void) {
  for (unsigned s = 0; s < 2; s++)
    if (s_roster_open[s]) f_0dfe_2484_draw(s);
}

static void sub_draw(void) {
  if (RB(0x5988)) {                              /* "Time-Out" at (0, 0) */
    font_set_color(0, 3);
    cursor(0, 0);
    puts8(dstr(0x31fc));
  }
}

void match_frame_draw(void) {
  font_set_clip_rows(0, VID_H);
  switch (s_mode) {
  case M_NONE: if (fight_on_screen()) fight_hint_draw(); break;
  case M_PAUSE_WAIT: break;
  case M_FIGHT_HELP: fight_help_draw(); break;
  case M_PAUSE: ui_prompt(160, 100, dstr(0x31a8)); break;
  case M_ABORT: ui_prompt(160, 100, dstr(0x317a)); break;
  case M_COACH:
    f_0dfe_1d34(false);
    menu_draw(&s_menu, dstr(0x4420));            /* "Game" */
    break;
  case M_SUMMARY: case M_END_SUMMARY: f_0dfe_1d22_draw(); break;
  case M_SUB:
    rosters_draw();
    sub_draw();
    menu_draw(&s_sub_menu, dstr(0x3206));        /* "Coach" */
    break;
  case M_SUB_MSG: case M_SUB_CONFIRM:
    rosters_draw();
    sub_draw();
    ui_prompt(160, 100, s_msg);
    break;
  case M_OPTIONS: menu_draw(&s_opt, dstr(0x443a)); break;  /* "Game Options" */
  case M_LINES:
    rosters_draw();
    ui_prompt(s_ln_px, 0x64, s_ln_prompt);
    if (RB(0x9a74) && RB(0xa8af)) f_0dfe_2c70_draw();
    break;
  case M_JOYSTICK: joystick_adjust_draw(); break;
  case M_PLAYBOOK: playbook_draw(); break;
  }
}

/* --- Playbook 0dfe:5a8a ------------------------------------------------------------------
 *
 *   5a8a  playbook          menu DS:167c "Playbook": Next Page / Use / Edit / Delete / Create
 *   5b80  load the SCRIPT bank (frames DS:ad42 from the names at DS:16d4) and draw the rink
 *         diagram ("rink") into a 320 x 96 back buffer, shown at (0x18, 0x22) by 5f48
 *   5f48 + 65f2  diagram: the rink and the script of the current skater (DS:adbc)
 *   5ec4/63c6/5fa6/6084/60c0  current play DS:93a2, skater DS:9429 (1..5), the "Play:" window
 *   5ede next play, 5e64 delete, 5d56 create, 6c7c "Use this Play" (team's 4 play keys),
 *   5f20 + 6146 the play editor (6440 key + blink 6590/652e, 678a direction / pass target,
 *   69f6 starting position, 696c name, 6900 help), 6a90 keep in the rink, 6b28/6c0a the
 *   team's "Current Plays" window, 5d28 save PLAYBOOK.BIN if changed (DS:a979), 5caa free.
 *
 * A play (DS:b324 + 0x72 n): name (14) at +0, skaters 1..5 x 0x14 from +0x0e = { x, y,
 * script[16] }; a script byte is a command << 4 | argument: 1x move in direction x (8ths of
 * a turn), 2x pass to slot x, 30 slap shot, 40 backwards, 0 = end. Plays 0..3 are read-only.
 * The original blocks in input_get / menu_run; here each wait is a phase fed with keys. */

#include "assets.h"

static SpriteBank    s_pb_bank;              /* SCRIPT bank (DS:8fce) */
static const Sprite *s_pb_spr[0x13];         /* DS:ad42: rink scea..scse scgl..scld scps scsh swiv scpt */
static bool          s_pb_loaded, s_pb_failed;

typedef enum {
  PB_OFF, PB_MENU, PB_MSG, PB_DELETE, PB_ENTRY, PB_REPLACE, PB_EDIT, PB_DIR, PB_START,
} PbPhase;
static PbPhase     s_pb;
static Menu        s_pb_menu;                /* DS:167c */
static bool        s_pb_menu_ok;
static uint32_t    s_pb_since;               /* input_get / menu_run timeout start */
static uint32_t    s_pb_blink_t;             /* DS:bd48 */
static bool        s_pb_plays_win;           /* DS:9948 "Current Plays" window open */
static const char *s_pb_help;                /* DS:bd38 help box (68a6), text DS:5b4c */
static const char *s_pb_msg;
static char        s_pb_msgbuf[0xb4];
static void      (*s_pb_after)(void);        /* after the message / delete prompt */
static void      (*s_pb_entry_done)(int code);
static char        s_pb_entry[16];           /* 3198 buffer */
static unsigned    s_pb_entry_prompt;
static int         s_pb_new;                 /* 5d56: the empty play found */
static uint8_t     s_pb_cmd;                 /* 6146 [bp-6]: the code being dispatched */
static uint8_t     s_pb_dir_t;               /* 678a [bp-2]: command (0x10 / 0x20) */
static int         s_pb_dir_lo, s_pb_dir_hi, s_pb_dir_skip, s_pb_dir_res;

#define PB_PLAY(n)  ((uint16_t)(0xb324 + 0x72 * (unsigned)(n)))
#define PB_CUR()    RB(0x93a2)
#define PB_SLOT()   RSB(0x9429)
#define PB_STEP()   RSB(0xaced)
#define PB_REC()    RW(0xadbc)
#define PB_RO()     RB(0xad26)

static void pb_edit_top(void);
static void pb_edit_dispatch(void);
static void pb_menu_top(void);

/* 0dfe:af2e sine / af2c cosine (copies of match_ai.c's) */
static int16_t pb_sin(uint8_t a) {
  uint8_t al = a & 0x7f;
  if (a & 0x40) al = (uint8_t)(0x80 - al);
  al = (uint8_t)(RB(0x2832 + al) >> 1);
  if (a & 0x80) al = (uint8_t)-al;
  return (int8_t)al;
}
static int16_t pb_cos(uint8_t a) { return pb_sin((uint8_t)(a + 0x40)); }

static unsigned pb_strlen(unsigned o) { unsigned n = 0; while (RB(o + n)) n++; return n; }
static void pb_strcpy(unsigned dst, const char *s) { do WB(dst++, (uint8_t)*s); while (*s++); }

/* 0dfe:5b80 (the bank part; the back buffer is the diagram drawn every frame) */
static void f_0dfe_5b80(void) {
  if (s_pb_loaded || s_pb_failed) return;
  char path[1100];
  snprintf(path, sizeof path, "%sSCRIPT.PMS", match_sim_data_dir());
  if (!bank_load(&s_pb_bank, path)) { s_pb_failed = true; return; }  /* original: asks for the disk */
  int n = 0;                                    /* 0dfe:a260 on DS:16d4 */
  for (unsigned si = 0x16d4; RB(si) && n < 0x13;) {
    if (RB(si) == ' ' || RB(si) == '\r' || RB(si) == '\n') { si++; continue; }
    char name[5];
    for (int k = 0; k < 4; k++) name[k] = (char)RB(si + (unsigned)k);
    name[4] = 0;
    s_pb_spr[n++] = bank_find(&s_pb_bank, name);
    si += 4;
  }
  s_pb_loaded = true;
}

/* 0dfe:6a90 keep a script position inside the rink (rounded corners) */
static void f_0dfe_6a90(int16_t *x, int16_t *y) {
  int16_t cx = (int16_t)(*x < 0 ? -*x : *x), dx = (int16_t)(*y < 0 ? -*y : *y);
  if (cx > 0xbc0) cx = 0xbc0;
  if (dx > 0x500) dx = 0x500;
  while ((int16_t)((cx - 0x980) + (dx - 0x2c0)) > 0x240) { cx -= 0x20; dx -= 0x20; }
  *x = *x < 0 ? (int16_t)-cx : cx;
  *y = *y < 0 ? (int16_t)-dx : dx;
}

/* 0dfe:63c6 select skater slot (1..5) of the current play */
static void f_0dfe_63c6(int slot) {
  if (slot < 1) slot = 1;
  if (slot > 5) slot = 5;
  WB(0x9429, slot);
  WW(0xadbc, (uint16_t)(0xb31e + 0x72 * PB_CUR() + 0x14 * slot));
  int len = (int)pb_strlen(PB_REC() + 4);
  if ((int8_t)len < PB_STEP()) WB(0xaced, len);
  WW(0x9a56, 0x20);
  WW(0x9a5e, slot * 8);
  /* bd3a == 0: 5f48 redraws the diagram (here: every frame) */
}

/* 0dfe:5fa6 the "Play:" window: its rows go through 63c6 for slots 1..5, then back */
static void f_0dfe_5fa6(void) {
  int keep = PB_SLOT();
  for (int s = 1; s < 6; s++) f_0dfe_63c6(s);
  f_0dfe_63c6(keep);
}

/* 0dfe:5ec4 */
static void f_0dfe_5ec4(int n) {
  WB(0x93a2, n);
  f_0dfe_63c6(PB_SLOT());
  f_0dfe_5fa6();
}

/* 0dfe:5ede next play with a name (or the 16th one tried) */
static void f_0dfe_5ede(void) {
  int cnt = 0, cl = PB_CUR();
  for (;;) {
    if (++cl >= 0x10) cl = 0;
    if (RB(PB_PLAY(cl)) != 0) break;
    if (++cnt >= 0x10) break;
  }
  WB(0x93a2, cl);
  f_0dfe_5ec4(cl);
}

/* 0dfe:6062 clear play n */
static void f_0dfe_6062(int n) {
  memset(&g_ds[PB_PLAY(n)], 0, 0x72);
  WB(0xa979, 1);
}

/* 0dfe:5d28 PLAYBOOK.BIN back (84d8: into the existing file) if it changed */
static void f_0dfe_5d28(void) {
  if (!RB(0xbaa8) || !RB(0xa979)) return;
  char path[1100];
  snprintf(path, sizeof path, "%s%s", match_sim_data_dir(), dstr(0x4eaa));
  FILE *f = fopen(path, "r+b");
  if (!f) f = fopen(path, "wb");
  if (f) {
    fwrite(&g_ds[0xb324], 1, 0x720, f);
    fclose(f);
  }
  WB(0xa979, 0);
}

/* --- waits ----------------------------------------------------------------------------- */

static void pb_message(const char *text, void (*after)(void)) {   /* yes_no_dialog a6dc */
  s_pb_msg = text;
  s_pb_after = after;
  s_pb = PB_MSG;
}

static void pb_entry(unsigned prompt, const char *init, void (*done)(int)) {  /* 3198(.., 0xe) */
  s_pb_entry_prompt = prompt;
  snprintf(s_pb_entry, sizeof s_pb_entry, "%s", init);
  s_pb_entry[0xd] = 0;
  s_pb_entry_done = done;
  s_pb = PB_ENTRY;
}

/* 0dfe:68a6 help box at (0x140, 0xa0) (kept while the text is the same), 68e6 closes it */
static void f_0dfe_68a6(unsigned text) { s_pb_help = dstr(text); }
static void f_0dfe_68e6(void) { s_pb_help = NULL; }

/* 0dfe:6440 start: 6590 (blink on: hide the current step, inverse cursor) */
static void pb_wait(PbPhase ph) {
  WB(0xab0c, 1);
  WB(0xa978, 1);
  s_pb_blink_t = bios_now();
  s_pb_since = bios_now();
  s_pb = ph;
}

/* 6440 body for one input_get(0) code: 0 while it keeps waiting, else the code (letters
 * M P S B -> 0x10..0x40 when the play can be edited) after 652e (blink off). */
static int f_0dfe_6440_code(int code) {
  if (code == UI_NONE) return 0;
  if (code > 0xf && !PB_RO()) {
    switch (code) {
    case 'M': case 'm': code = 0x10; break;
    case 'P': case 'p': code = 0x20; break;
    case 'S': case 's': code = 0x30; break;
    case 'B': case 'b': code = 0x40; break;
    default: code = 0; break;
    }
  }
  if (code == 0) return 0;
  WB(0xab0c, 0);                 /* 652e */
  WB(0xa978, 0);
  return code;
}

/* --- 0dfe:6c7c "Use this Play": which of the team's 4 play keys gets it ---------------- */

static void pb_replace_begin(void) {
  if (RSB(0xab0d) < 0) WB(0xab0d, 0);
  if (RSB(0xab0d) >= 4) WB(0xab0d, 3);
  WB(0xab0c, 1);                 /* 6df8 */
  s_pb_blink_t = bios_now();
  s_pb_since = bios_now();
  s_pb = PB_REPLACE;
}

static void pb_replace_code(int code) {
  if (code == UI_NONE) return;
  WB(0xab0c, 0);                 /* 6dc0 */
  bool done = false;
  switch (code) {
  case UI_TIMEOUT: case UI_ESC: done = true; break;
  case UI_SELECT: case UI_SPACE:
    WB(0xae2e + 0x41 * RSB(0xbaf4) + RSB(0xab0d), PB_CUR());   /* GTEAMS +0x24.. */
    WB(0x0e1c, 1);
    s_pb_plays_win = false;      /* 6c62 */
    done = true;
    break;
  case UI_UP: WB(0xab0d, RSB(0xab0d) - 1); if (RSB(0xab0d) < 0) WB(0xab0d, 3); break;
  case UI_DOWN: WB(0xab0d, RSB(0xab0d) + 1); if (RSB(0xab0d) >= 4) WB(0xab0d, 0); break;
  default: break;
  }
  if (done) { pb_menu_top(); return; }
  pb_replace_begin();            /* 6cbe: 6df8 again */
}

/* --- 0dfe:6146 editor -------------------------------------------------------------------- */

/* 6900 the help text for the cursor */
static void f_0dfe_6900(void) {
  unsigned t;
  if (PB_RO()) t = 0x5048;
  else if (PB_STEP() >= 0) {
    unsigned len = pb_strlen(PB_REC() + 4);
    t = (RB(PB_REC() + 4 + (unsigned)PB_STEP()) != 0 || len >= 0xf) ? 0x507a : 0x50c0;
  } else t = PB_SLOT() ? 0x5102 : 0x512c;
  f_0dfe_68a6(t);
}

static void pb_edit_done(void) {          /* 63bd */
  f_0dfe_68e6();
  pb_menu_top();                          /* 5f20 -> 5a8a loop */
}

/* 6163 loop top */
static void pb_edit_top(void) {
  if (PB_SLOT() == 0) WB(0xaced, 0xff);
  f_0dfe_6900();
  pb_wait(PB_EDIT);
}

/* delete the step at i (627e / 62c0 body) */
static void pb_delete_at(int i) {
  unsigned s = PB_REC() + 4;
  int len = (int)pb_strlen(s);
  for (; i < len; i++) WB(s + (unsigned)i, RB(s + (unsigned)i + 1));
  WB(0xa979, 1);
}

/* 678a done: s[aced] = command | DS:5b4a, then 6375.. */
static void pb_dir_finish(void) {
  WB(PB_REC() + 4 + (unsigned)PB_STEP(), s_pb_dir_t | RB(0x5b4a));
  if (s_pb_dir_res) {                     /* cancelled: 627e deletes the new step */
    if (PB_STEP() >= 0) pb_delete_at(PB_STEP());
    pb_edit_top();
    return;
  }
  WB(0xaced, PB_STEP() + 1);              /* 637c */
  WB(0xa979, 1);
  if (s_pb_cmd == 0x10) { pb_edit_dispatch(); return; }   /* 638e: another move */
  pb_edit_top();
}

/* 678a loop top 67de: wrap DS:5b4a into [lo, hi] skipping the passer, show it, wait */
static void pb_dir_top(void) {
  if (RSB(0x5b4a) == s_pb_dir_skip) WB(0x5b4a, RB(0x5b4a) + 1);
  if (s_pb_dir_lo > RSB(0x5b4a)) WB(0x5b4a, s_pb_dir_hi);
  if (s_pb_dir_hi < RSB(0x5b4a)) WB(0x5b4a, s_pb_dir_lo);
  WB(PB_REC() + 4 + (unsigned)PB_STEP(), s_pb_dir_t | RB(0x5b4a));
  pb_wait(PB_DIR);
}

/* 0dfe:678a the argument of the new step: direction (move) or pass target */
static void f_0dfe_678a(void) {
  uint8_t t = RB(PB_REC() + 4 + (unsigned)PB_STEP()) & 0xf0;
  s_pb_dir_t = t;
  if (t == 0x10) {
    f_0dfe_68a6(0x4ff2);
    s_pb_dir_lo = 0; s_pb_dir_hi = 7; s_pb_dir_skip = -1;
  } else if (t == 0x20) {
    f_0dfe_68a6(0x501e);
    s_pb_dir_lo = 0; s_pb_dir_hi = 5; s_pb_dir_skip = PB_SLOT();
  } else {
    WB(0x5b4a, 0);
    s_pb_dir_res = 0;
    pb_dir_finish();
    return;
  }
  pb_dir_top();
}

static void pb_dir_code(int code) {
  code = f_0dfe_6440_code(code);
  if (!code) return;
  switch (code) {
  case UI_TIMEOUT: case UI_ESC: s_pb_dir_res = 1; code = 0; break;
  case UI_SELECT: case UI_SPACE: code = 0; s_pb_dir_res = 0; break;
  case UI_LEFT: WB(0x5b4a, RB(0x5b4a) + 1); break;
  case UI_RIGHT:
    WB(0x5b4a, RB(0x5b4a) - 1);
    if (RSB(0x5b4a) == s_pb_dir_skip) WB(0x5b4a, RB(0x5b4a) - 1);
    break;
  default: s_pb_dir_res = 1; break;       /* 686a (keeps going) */
  }
  if (code) { pb_dir_top(); return; }
  pb_dir_finish();
}

/* 0dfe:69f6 starting position */
static void pb_start_top(void) {
  f_0dfe_68a6(0x5162);
  pb_wait(PB_START);
}
static void pb_start_code(int code) {
  code = f_0dfe_6440_code(code);
  if (!code) return;
  unsigned r = PB_REC();
  int16_t x = RSW(r), y = RSW(r + 2);
  switch (code) {
  case 0: case 1: case 2: case 3: case 4: code = 0; break;
  case 5: x -= 0x5e; break;
  case 6: x += 0x5e; break;
  case 7: y += 0x5e; break;
  case 8: y -= 0x5e; break;
  default: break;
  }
  f_0dfe_6a90(&x, &y);
  WW(r, (uint16_t)x);
  WW(r + 2, (uint16_t)y);
  WB(0xa979, 1);
  if (code) { pb_start_top(); return; }
  pb_edit_top();
}

/* 0dfe:696c the play's name */
static void pb_rename_done(int code) {
  if (code == UI_SELECT && s_pb_entry[0]) {
    pb_strcpy(PB_PLAY(PB_CUR()), s_pb_entry);
    WB(0xa979, 1);
    f_0dfe_5fa6();
  }
  pb_edit_top();
}

/* 6178: one 6440 code (s_pb_cmd) */
static void pb_edit_dispatch(void) {
  unsigned s = PB_REC() + 4;
  int len = (int)pb_strlen(s);
  int code = s_pb_cmd;
  switch (code) {
  case 0: case 1: case 2: pb_edit_done(); return;                       /* 61a6 */
  case 3: case 4:                                                       /* 61ae */
    if (PB_RO() || PB_STEP() >= 0) break;
    if (PB_SLOT()) { pb_start_top(); return; }                          /* 69f6 */
    f_0dfe_68e6();                                                      /* 696c */
    pb_entry(0x5150, dstr(PB_PLAY(PB_CUR())), pb_rename_done);
    return;
  case 5:                                                               /* 61d6 */
    if (PB_STEP() > (PB_RO() ? 0 : -1)) WB(0xaced, PB_STEP() - 1);
    break;
  case 6:                                                               /* 61f6 */
    if (PB_STEP() < 0 || RB(s + (unsigned)PB_STEP()) != 0) WB(0xaced, PB_STEP() + 1);
    break;
  case 7:                                                               /* 621a */
    WB(0x9429, PB_SLOT() > 0 ? PB_SLOT() - 1 : 5);
    if (PB_RO() && PB_SLOT() <= 0) WB(0x9429, 1);
    if (PB_SLOT() != 0) f_0dfe_63c6(PB_SLOT());
    else WB(0xaced, 0xff);
    break;
  case 8:                                                               /* 625e */
    WB(0x9429, PB_SLOT() < 5 ? PB_SLOT() + 1 : 1);
    f_0dfe_63c6(PB_SLOT());
    break;
  case 9:                                                               /* 62c0 Backspace */
    if (PB_RO() || PB_STEP() <= 0) break;
    pb_delete_at(PB_STEP() - 1);
    WB(0xaced, PB_STEP() - 1);
    break;
  case 10:                                                              /* 6274 Del */
    if (PB_RO() || PB_STEP() < 0) break;
    pb_delete_at(PB_STEP());
    break;
  default:                                                              /* 6310 a command */
    if (PB_RO() || PB_STEP() < 0) break;
    if (len >= 0xf) { pb_message(dstr(0x4fc6), pb_edit_top); return; }  /* script full */
    for (int i = len; i >= PB_STEP(); i--) WB(s + (unsigned)i + 1, RB(s + (unsigned)i));
    WB(s + (unsigned)PB_STEP(), code);
    f_0dfe_678a();
    return;
  }
  pb_edit_top();
}

static void pb_edit_code(int code) {
  code = f_0dfe_6440_code(code);
  if (!code) return;
  s_pb_cmd = (uint8_t)code;
  pb_edit_dispatch();
}

/* 0dfe:6146 */
static void f_0dfe_6146(void) {
  WB(0xad26, PB_CUR() < 4 ? 1 : 0);
  pb_edit_top();
}

/* 0dfe:5f20 Edit this Play */
static void f_0dfe_5f20(void) {
  if (RB(PB_PLAY(PB_CUR())) != 0) {
    s_pb_plays_win = false;                 /* 6c62 */
    f_0dfe_6146();
    return;
  }
  pb_message(dstr(0x4f7e), pb_menu_top);     /* no current play */
}

/* 0dfe:5e64 Delete this Play */
static void pb_delete_yes(void) {
  f_0dfe_6062(PB_CUR());
  f_0dfe_5ede();
  s_pb_plays_win = false;
  pb_menu_top();
}
static void f_0dfe_5e64(void) {
  if (PB_CUR() < 4) { pb_message(dstr(0x4efa), pb_menu_top); return; }
  snprintf(s_pb_msgbuf, sizeof s_pb_msgbuf, dstr(0x4f42), dstr(PB_PLAY(PB_CUR())));
  s_pb_msg = s_pb_msgbuf;
  s_pb_after = pb_delete_yes;
  s_pb = PB_DELETE;
}

/* 0dfe:5d56 Create New Play */
static void pb_new_done(int code) {
  if (code <= 2) { pb_menu_top(); return; }
  int cl = s_pb_new;
  f_0dfe_6062(cl);
  unsigned p = PB_PLAY(cl);
  pb_strcpy(p, s_pb_entry);
  for (unsigned k = 0; k < 5; k++) {           /* starting positions DS:1732 / 173c */
    WB(p + 0x12 + 0x14 * k, 0);
    WW(p + 0x0e + 0x14 * k, RW(0x1732 + 2 * k));
    WW(p + 0x10 + 0x14 * k, RW(0x173c + 2 * k));
  }
  f_0dfe_5ec4(cl);
  s_pb_plays_win = false;
  f_0dfe_5f20();
}
static void f_0dfe_5d56(void) {
  int cl = 0;
  while (cl < 0x10 && RB(PB_PLAY(cl)) != 0) cl++;
  if (cl >= 0x10) { pb_message(dstr(0x4eca), pb_menu_top); return; }  /* no space */
  s_pb_new = cl;
  pb_entry(0x4eb8, "", pb_new_done);
}

/* --- 0dfe:5a8a ------------------------------------------------------------------------------ */

static void pb_exit(void) {
  s_pb_plays_win = false;         /* 6c62 */
  f_0dfe_5d28();                  /* (6048 closes the play window, 5caa frees the bank) */
  s_pb = PB_OFF;
}

/* 5ad4 loop top: 6b28 (the team's plays), the menu */
static void pb_menu_top(void) {
  s_pb_plays_win = true;
  if (!s_pb_menu_ok) { menu_open(&s_pb_menu, 0x167c); s_pb_menu_ok = true; }
  WW(0x5cac, 0x1554);
  s_pb_since = bios_now();
  s_pb = PB_MENU;
}

static void pb_menu_result(int r) {
  r &= 0xff;
  switch (r) {
  case 0x81: pb_replace_begin(); return;     /* Use this Play */
  case 0x82: f_0dfe_5f20(); return;          /* Edit */
  case 0x83: f_0dfe_5e64(); return;          /* Delete */
  case 0x84: f_0dfe_5d56(); return;          /* Create */
  case 1: case 2: pb_exit(); return;         /* Looks OK (0x102) / Esc / timeout */
  case 0x80: f_0dfe_5ede(); break;           /* Next Playbook Page */
  default: break;
  }
  pb_menu_top();
}

void playbook_open(void) {
  f_0dfe_5b54();
  f_0dfe_5b80();
  s_pb_help = NULL;
  f_0dfe_5ec4(PB_CUR());
  pb_menu_top();
}

bool playbook_active(void) { return s_pb != PB_OFF; }

void playbook_key(int key) {
  switch (s_pb) {
  case PB_OFF: break;
  case PB_MENU: {
    s_pb_since = bios_now();
    int r = menu_key(&s_pb_menu, key);
    if (r) pb_menu_result(r);
    break;
  }
  case PB_MSG:
    if (prompt_code(key) != UI_NONE) s_pb_after();
    break;
  case PB_DELETE: {
    int c = prompt_code(key);
    if (c == UI_NONE) break;
    if (c == 'Y') s_pb_after();
    else pb_menu_top();
    break;
  }
  case PB_ENTRY: {                            /* 3198 / 8db0 */
    int code = ui_key_code(key, 1);
    size_t len = strlen(s_pb_entry);
    if (code == UI_BKSP && len) s_pb_entry[--len] = 0;
    if (code >= 0x20 && len < 0xe - 1 && !(code == ' ' && len == 0)) {
      s_pb_entry[len++] = (char)code;
      s_pb_entry[len] = 0;
    }
    if (code == UI_SELECT || code == UI_TIMEOUT || code == UI_ESC) {
      while (len && s_pb_entry[len - 1] == ' ') s_pb_entry[--len] = 0;
      s_pb_entry_done(code);
    }
    break;
  }
  case PB_REPLACE: pb_replace_code(ui_key_code(key, 0)); break;
  case PB_EDIT: pb_edit_code(ui_key_code(key, 0)); break;
  case PB_DIR: pb_dir_code(ui_key_code(key, 0)); break;
  case PB_START: pb_start_code(ui_key_code(key, 0)); break;
  }
}

void playbook_tick(void) {
  uint32_t now = bios_now();
  bool wait = s_pb == PB_EDIT || s_pb == PB_DIR || s_pb == PB_START || s_pb == PB_REPLACE;
  if (wait) {                                 /* 64da / 6d6c: on 10 ticks, off 6 */
    if (RB(0xab0c) ? now > s_pb_blink_t + 10 : now > s_pb_blink_t + 6) {
      bool on = !RB(0xab0c);
      WB(0xab0c, on);
      if (s_pb != PB_REPLACE) WB(0xa978, on);
      s_pb_blink_t = now;
    }
  }
  if ((wait || s_pb == PB_MENU) && RW(0x5cac) && now - s_pb_since >= RW(0x5cac)) {
    switch (s_pb) {
    case PB_MENU: pb_menu_result(UI_TIMEOUT); break;
    case PB_REPLACE: pb_replace_code(UI_TIMEOUT); break;
    case PB_EDIT: pb_edit_code(UI_TIMEOUT); break;
    case PB_DIR: pb_dir_code(UI_TIMEOUT); break;
    case PB_START: pb_start_code(UI_TIMEOUT); break;
    default: break;
    }
  }
}

/* --- drawing ------------------------------------------------------------------------------- */

/* c617 into the diagram back buffer, which 5f48 (ce6b) shows at (0x18, 0x22): (0x18, 0) .. */
static void pb_sprite(int idx, int x, int y) {
  const Sprite *s = s_pb_spr[idx];
  if (!s) return;
  int left = x - s->hot_x;
  if (left < 0) left = 0;
  left &= ~1;
  int ox = VID_ORIGIN_X();
  sprite_blit(s, ox + left, y - s->hot_y + 0x22, false, NULL, ox + 0x18, 0x22, ox + 0x128, 0x82);
}

/* 0dfe:65f2 the script of skater record r */
static void f_0dfe_65f2(unsigned r) {
  int16_t x = RSW(r), y = RSW(r + 2);
  unsigned p = r + 4;
  for (int si = 0;; si++) {
    uint8_t b = RB(p++);
    int spr = -1, dxo = 0, dyo = 0;
    int16_t vx = 0, vy = 0;
    unsigned lo = b & 0xf;
    switch (b & 0xf0) {
    case 0x00: if (si == 0) spr = 0x12; break;                 /* scpt: start */
    case 0x10:                                                  /* move: arrow */
      spr = 1 + (int)lo;
      vx = (int16_t)(pb_cos((uint8_t)(lo << 5)) * 5);
      vy = (int16_t)(pb_sin((uint8_t)(lo << 5)) * 5);
      break;
    case 0x20:                                                  /* pass: target label */
      dxo = 8; dyo = -8;
      spr = si == PB_STEP() ? (lo < 6 ? 9 + (int)lo : -1) : 0x0f;
      break;
    case 0x30: spr = 0x10; break;                               /* scsh */
    case 0x40: spr = 0x11; break;                               /* swiv */
    default: break;
    }
    if (spr > 0x12) spr = -1;
    if (spr >= 0 && !(RB(0xa978) && si == PB_STEP())) {
      int sy = -((int16_t)(y * 2) / 0x39 - dyo) + 0x2f;
      int sx = (int16_t)(x * 2) / 0x2f + dxo + 0xa0;
      pb_sprite(spr, sx, sy);
    }
    x = (int16_t)(x + vx);
    y = (int16_t)(y + vy);
    f_0dfe_6a90(&x, &y);
    if (b == 0) break;
  }
}

/* 0dfe:60c0 item i of skater `slot`'s row (i < 0: "C:" label), in the colours set */
static void pb_item(int slot, int i) {
  unsigned r = (uint16_t)(0xb31e + 0x72 * PB_CUR() + 0x14 * (unsigned)slot);
  if (i < 0) {
    cursor(0x20 - 0x18, 0x90 + slot * 8);
    puts8(dstr(0x1758 + 3 * (unsigned)slot));
    puts8(dstr(0x4fc4));
    return;
  }
  char c[2] = { (char)RB(0x1746 + ((RB(r + 4 + (unsigned)i) >> 4) & 0xf)), 0 };
  cursor(0x20 + i * 8, 0x90 + slot * 8);
  puts8(c);
}

void playbook_draw(void) {
  if (s_pb == PB_OFF) return;
  int ox = VID_ORIGIN_X();
  /* 5f48: the rink diagram and the current skater's script */
  if (s_pb_spr[0]) {
    const Sprite *rk = s_pb_spr[0];
    sprite_blit(rk, ox + 0x18 - rk->hot_x, 0x22 - rk->hot_y, false, NULL, ox + 0x18, 0x22, ox + 0x128, 0x82);
  } else {
    vid_fill_rect(ox + 0x18, 0x22, 0x110, 0x60, 3);
  }
  f_0dfe_65f2(PB_REC());
  /* 5fa6: window (0, 0x90, 0xb8, 0x38), fill 2, frame 3 */
  bool blink = RB(0xab0c) && (s_pb == PB_EDIT || s_pb == PB_DIR || s_pb == PB_START);
  ui_window(0, 0x90, 0xb8, 0x38, 2, 3, false);
  font_set_color(blink && PB_SLOT() == 0 ? 2 : 3, blink && PB_SLOT() == 0 ? 3 : 2);
  cursor(8, 0x90);
  puts8(dstr(0x4fbc));                               /* "Play: " */
  font_set_color(3, 2);
  puts8(dstr(PB_PLAY(PB_CUR())));
  for (int slot = 1; slot < 6; slot++) {
    unsigned r = (uint16_t)(0xb31e + 0x72 * PB_CUR() + 0x14 * (unsigned)slot);
    font_set_color(3, 2);
    pb_item(slot, -1);
    int n = (int)pb_strlen(r + 4);
    for (int i = 0; i < n; i++) pb_item(slot, i);
  }
  if (blink && PB_SLOT() != 0) {                     /* 6590: 60c0(aced) inverse */
    font_set_color(2, 3);
    pb_item(PB_SLOT(), PB_STEP());
  }
  /* 6b28: the team's "Current Plays", (0xb8, 0x90, 0x88, 0x38), fill 5, frame 3 */
  if (s_pb_plays_win) {
    unsigned t = (uint16_t)(0x41 * RSB(0xbaf4));
    char buf[0x2a];
    ui_window(0xb8, 0x90, 0x88, 0x38, 5, 3, false);
    font_set_color(3, 5);
    puts_centred(0xb8 + 0x44, 0x90, dstr(0xae37 + t));
    if (RB(0xae42 + t)) {
      snprintf(buf, sizeof buf, dstr(0x518c), dstr(0xae42 + t));   /* "GM: %s" */
      puts_centred(0xb8 + 0x44, 0x90 + 0x30, buf);
    }
    cursor(0xb8 + 8, 0x90 + 8);
    puts8(dstr(0x5194));                             /* "Current Plays:" */
    for (int i = 0; i < 4; i++) {                    /* 6c0a */
      bool inv = s_pb == PB_REPLACE && RB(0xab0c) && i == RSB(0xab0d);
      font_set_color(inv ? 5 : 3, inv ? 3 : 5);
      snprintf(buf, sizeof buf, dstr(0x51a4), i + 1, dstr(PB_PLAY(RB(0xae2e + t + (unsigned)i))));
      cursor(0xb8 + 8, 0x90 + 0x10 + i * 8);
      puts8(buf);
    }
  }
  if (s_pb_help) ui_prompt(0x140, 0xa0, s_pb_help);
  switch (s_pb) {
  case PB_MENU: menu_draw(&s_pb_menu, dstr(0x4e8a)); break;        /* "Playbook" */
  case PB_REPLACE: ui_prompt(0x60, 0xac, dstr(0x51aa)); break;
  case PB_MSG: case PB_DELETE: ui_prompt(160, 100, s_pb_msg); break;
  case PB_ENTRY: {                                                  /* 3198 */
    ui_window(0x30, 0x44, 0xc8, 0x40, 0, 3, true);
    font_set_color(3, 0);
    cursor(0x40, 0x54);
    puts8(dstr(s_pb_entry_prompt));
    int x0 = 0x40 - 3, y0 = 0x64 - 3, x1 = 0x40 + 0xe * 8 + 2, y1 = 0x64 + 0xa;   /* 8d64 */
    vid_fill_rect(ox + x0, y0, x1 - x0 + 1, 1, 3);
    vid_fill_rect(ox + x0, y1, x1 - x0 + 1, 1, 3);
    vid_fill_rect(ox + x0, y0, 1, y1 - y0 + 1, 3);
    vid_fill_rect(ox + x1, y0, 1, y1 - y0 + 1, 3);
    cursor(0x40, 0x64);
    puts8(s_pb_entry);
    font_set_color(3, 3);                                           /* 8e8a cursor block */
    puts8(" ");
    break;
  }
  default: break;
  }
}
