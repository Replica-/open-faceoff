/* League Play: FACEOFF.EXE 0dfe:498e and what it leads to. See league.h for the data.
 *
 * Ported (names as in tools/names.txt where they exist):
 *   0dfe:498e league menu loop, 4a8e menu build, 4cea "Next Scheduled Game" window,
 *   4e6e season status window, 5102 teams of the next game, 3f48 schedule pair decode,
 *   42f0 next game, 1c34/1cac/1bc6/9320/939e/93fe season structure menu, 518a start stage,
 *   3e06 schedule / playoff tree setup, 4584 + 4468 division ranking and round 1 seeding,
 *   523a play scheduled game, 524c simulate games, 5742 delay game, 547a scoreboard,
 *   5614 scoreboard entry, 3fb8 game result, 418c playoff series won (ROUND.MUS),
 *   45dc championship (VICTORY), 574a/5906/42b0 tournament history, 56ba standings,
 *   0e76/1038/1174 league table in league mode, 5680 "Press RETURN...", 4bb2/4bca reset,
 *   2ef8/2f7a team to manage / buy franchise, 3198/8d64/8db0 text entry, 3018/30ec GM menu,
 *   2416/2484/2632/2602 roster windows, 3272 edit names, 330e/339c/342a, 285e player picker
 *   (edit mode), 3236 sell franchise.
 *   0000:cdec/ce2c GTEAMS, d1ce/d1ee GTSTAT, ce6a/d0bc/d0fc/d148/d15e roster cache,
 *   d214/cf82/d344 (+ d6a2, d6da) league roster updates, 733a games played.
 * Not ported (notice box instead): GM functions Make Trade Offer (0dfe:3820), Move Players
 * (362e), Retire Players (353a), Coach Functions (3d78 -> playbook 5a8a); the player card
 * ('C' in the player picker, 0dfe:2a12 -> 2c70).
 *
 * The original blocks in its menus and waits; here each wait is a mode of a state machine
 * fed by league_key / league_tick, and every frame redraws the open windows in the order
 * they were opened (the original's save-under windows). */
#include "league.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "assets.h"
#include "dsmem.h"
#include "exe.h"
#include "font.h"
#include "lzhuf.h"
#include "match.h"
#include "music.h"
#include "ui.h"
#include "video.h"

#define RB(o)    ds_u8(o)
#define RSB(o)   ds_s8(o)
#define RW(o)    ds_u16(o)
#define RSW(o)   ds_s16(o)
#define WB(o, v) ds_w8((o), (unsigned)(v))
#define WW(o, v) ds_w16((o), (unsigned)(v))

/* --- DS layout ------------------------------------------------------------------------ */
#define DS_GPARMS      0x08ee  /* GPARMS.BIN, 42 bytes */
#define DS_SIDE_HUMAN  0x08f4  /* [2] 0 = human (team has a GM), 0xff = CPU */
#define DS_TEAM_PICK   0x08f8  /* [2] teams of the game */
#define DS_PLAYED      0x091a  /* GTSTAT.BIN starts here: word games played */
#define DS_LEFT        0x091c  /* word games left */
#define DS_STRUCT      0x091e  /* 0 none, 1 regular season, 2 playoffs */
#define DS_STAGE       0x091f  /* 0, 1 season, 2/3 round 1, 4/5 division, 6/7 conf, 8/9 final */
#define DS_GAME        0x0920  /* game / series index, 0xff = none */
#define DS_OPT         0x0922  /* [6] season structure options */
#define DS_SB_COUNT    0x0928  /* scoreboard entries */
#define DS_SB          0x0929  /* 8 x {team a, team b, score a, score b (0x80 = overtime)} */
#define DS_CHAMP       0x0949  /* last champion, 0xff = none */
#define DS_SCHED       0x094a  /* season: 190 games left per pair; playoffs: 15 x {a, b, word} */
#define DS_STAT_SIZE   0x0a08  /* word 0xee */
#define DS_STAT_DIRTY  0x0a0a
#define DS_TEAMS_DIRTY 0x0e1c
#define DS_TEAMS_LEAGUE 0x0e1d
#define DS_TEAMS       0xae0a  /* GTEAMS.BIN, 20 x 0x41 */
#define DS_ROSTERS     0x8fd2  /* 2 x 0x1bb */
#define DS_SCORE       0x5912  /* [2] */
#define DS_LEAGUE_GAME 0xadd8
#define DS_O_FILES     0x934f
#define DS_RANK        0xadec  /* 5 x {u16 points, u8 team, pad} */
#define DS_TABLE_ORDER 0xbadc  /* [20] team shown in table row i */
#define DS_CURSOR      0xb322  /* table cursor */
#define DS_SELECTED    0xba5c  /* table pick, -1 none */
#define DS_GM_COL      0x5b28  /* table shows 'GM' column */
#define DS_GM_TEAM     0xbaf4  /* team being managed */
#define ROSTER_SIZE    0x1bb
#define TEAM_SIZE      0x41

/* team record (GTEAMS.BIN) */
#define T_GF     0x00   /* word, season goals for / against */
#define T_GA     0x02
#define T_SIMGF  0x04   /* word [2]: simulated games' goals for (team, minor team) */
#define T_SIMGA  0x08   /* word [2] */
#define T_SIMN   0x0c   /* byte [2]: simulated games not yet credited to the players */
#define T_MINORN 0x0e   /* games not yet played by the minor team */
#define T_W      0x0f
#define T_L      0x10
#define T_T      0x11
#define T_LINES  0x12   /* 3 x 6 */
#define T_RATING 0x2a
#define T_FLAGS  0x2b   /* 1 reset player stats, 2 reset minor stats, 4 pick lines, 8 age */
#define T_INDEX  0x2c
#define T_NAME   0x2d
#define T_GM     0x38   /* GM name, "" = no owner (CPU team) */

static unsigned team_rec(int t) { return DS_TEAMS + TEAM_SIZE * (unsigned)(uint8_t)t; }
static unsigned team_rec_s(int t) { return (unsigned)(DS_TEAMS + TEAM_SIZE * (int8_t)t) & 0xffff; }
static const char *dstr(unsigned off) { return (const char *)&g_ds[off & 0xffff]; }

static char s_dir[1024];

/* --- files (0dfe:842e read, 0dfe:84d8 write; no resident archive) --------------------- */
static void data_path(char *out, size_t n, const char *name) { snprintf(out, n, "%s%s", s_dir, name); }

static bool file_read_at(const char *name, long off, unsigned size, unsigned ds_off) {
  char path[1100];
  data_path(path, sizeof path, name);
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  if (fseek(f, off, SEEK_SET) == 0) {
    uint8_t buf[0x600];
    size_t got = fread(buf, 1, size < sizeof buf ? size : sizeof buf, f);
    for (size_t i = 0; i < got; i++) g_ds[(ds_off + i) & 0xffff] = buf[i];
  }
  fclose(f);
  return true;
}

static bool file_write_mem(const char *name, long off, const uint8_t *data, size_t size) {
  char path[1100];
  data_path(path, sizeof path, name);
  FILE *f = fopen(path, "r+b");     /* DOS open for writing: no truncation */
  if (!f) f = fopen(path, "w+b");   /* 1c26:1d67 create */
  if (!f) { SDL_Log("league: can't write %s", path); return false; }
  bool ok = fseek(f, off, SEEK_SET) == 0 && fwrite(data, 1, size, f) == size;
  fclose(f);
  if (!ok) SDL_Log("league: error writing %s", path);
  return ok;
}

static bool file_write_at(const char *name, long off, unsigned size, unsigned ds_off) {
  uint8_t buf[0x600];
  for (unsigned i = 0; i < size && i < sizeof buf; i++) buf[i] = g_ds[(ds_off + i) & 0xffff];
  return file_write_mem(name, off, buf, size);
}

/* 0dfe:85e4 load NAME, or NAME with the extension "AKK" -> "PAK" packed. */
static uint8_t *load_original(const char *name, size_t *size) {
  char path[1100];
  data_path(path, sizeof path, name);
  uint8_t *d = file_read_all(path, size);
  if (d) return d;
  size_t n = strlen(path);
  char *dot = strrchr(path, '.');
  if (dot && (size_t)(dot - path) + 4 <= n) { dot[3] = dot[2]; dot[2] = dot[1]; dot[1] = 'P'; }
  return lzhuf_load_file(path, size);
}

/* 0000:cde2 / d1be / d19e names */
static const char *teams_file(void) { return dstr(0x3dec); }                              /* GTEAMS.BIN */
static const char *stat_file(void) { return dstr(RB(DS_O_FILES) ? 0x3e20 : 0x3e14); }     /* G/OTSTAT.BIN */
static const char *players_file(void) { return dstr(RB(DS_O_FILES) ? 0x3e06 : 0x3df8); }  /* G/OPLAYERS.BIN */

/* 0000:ce2c save GTEAMS if dirty. (Its check of DS:0e1d against 0xffff never matches.) */
static void f_0000_ce2c(void) {
  if (RB(DS_TEAMS_DIRTY)) file_write_at(teams_file(), 0, 0x514, DS_TEAMS);
  WB(DS_TEAMS_DIRTY, 0);
}

/* 0000:cdec load GTEAMS for league `l` unless already loaded. */
static void f_0000_cdec(unsigned l) {
  if (RB(DS_TEAMS_LEAGUE) == (uint8_t)l) return;
  f_0000_ce2c();
  WB(DS_TEAMS_LEAGUE, l);
  WW(0x5b12, 0x514);
  file_read_at(teams_file(), 0, 0x514, DS_TEAMS);
  WB(DS_TEAMS_DIRTY, 0);
}

/* 0000:d1ce load GTSTAT, 0000:d1ee save it if dirty. */
static void f_0000_d1ce(void) {
  file_read_at(stat_file(), 0, RW(DS_STAT_SIZE), DS_PLAYED);
  WB(DS_STAT_DIRTY, 0);
}
static void f_0000_d1ee(void) {
  if (!RB(DS_STAT_DIRTY)) return;
  file_write_at(stat_file(), 0, RW(DS_STAT_SIZE), DS_PLAYED);
  WB(DS_STAT_DIRTY, 0);
}

/* --- ratings (copies of match_sim.c's 0dfe:1544 / 126a / 16d6, same DS) ---------------- */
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
  if (RB(r) != (uint8_t)sum) { WB(r, sum); WB(DS_TEAMS_DIRTY, 1); }
}

static void f_0dfe_16d6(unsigned roster) {
  uint8_t team = RB(roster + 1);
  if (team >= 0x14) return;
  uint8_t n = RB(roster);
  unsigned t = team_rec(team);
  memset(&g_ds[t + T_LINES], 0xff, 18);
  for (int l = 0; l < 3; l++) {
    for (int slot = 0; slot < 6; slot++) {
      int best = -1;
      uint8_t bi = 0;
      for (unsigned i = 0; i < n; i++) {
        int r = f_0dfe_1544(roster, i, 1, 0, (int8_t)RB(0x10e2 + slot));
        if (r > best) { best = r; bi = (uint8_t)i; }
      }
      WB(t + T_LINES + 6 * l + slot, bi);
      WB(DS_TEAMS_DIRTY, 1);
    }
  }
}

/* --- roster cache ---------------------------------------------------------------------- */
/* 0000:d6a2 random 0..n-1, weighted towards 0 */
static unsigned f_0000_d6a2(int n) {
  uint16_t r = (uint16_t)(msc_rand() & 0xff);
  if (!(r & 0x80)) r = (uint16_t)(((msc_rand() & 0xff) * r) >> 8);
  int16_t p = (int16_t)((int16_t)r * (int16_t)n);
  return (uint8_t)((uint16_t)p >> 8);
}

/* 0000:d6da players whose rating fn (d2d0 e=1, d294 e=2, d30c goalies e=0) is > -0x7d00,
 * sorted best first, into list; returns the count. */
static int f_0000_d6da(unsigned roster, int16_t *list, int e) {
  int16_t score[20];
  int cnt = 0;
  unsigned n = RB(roster);
  for (unsigned i = 0; i < n && i < 20; i++) {
    unsigned rec = roster + 3 + 0x16 * i;
    bool goalie = (RB(rec + 5) & 0xf) == 0;
    int16_t v = (int16_t)0x8001;
    if ((e == 0) == goalie) v = f_0dfe_1544(roster, RB(rec + 9), 0, 0, (int8_t)e);
    if (v <= (int16_t)0x8300) continue;
    int pos = 0;
    while (pos < cnt && score[pos] > v) pos++;
    for (int k = cnt; k > pos; k--) { score[k] = score[k - 1]; list[k] = list[k - 1]; }
    score[pos] = v;
    list[pos] = (int16_t)i;
    cnt++;
  }
  return cnt;
}

static unsigned prec(unsigned roster, int idx) { return (roster + 3 + 0x16 * (unsigned)(uint16_t)idx) & 0xffff; }

/* 0000:d214 minor team: play the games it missed (DS team +0x0e) with random scores. */
static void f_0000_d214(int team) {
  unsigned t = team_rec_s(team - 0x14);
  if (RB(t + T_MINORN)) {
    do {
      WW(t + T_SIMGF + 2, RW(t + T_SIMGF + 2) + (msc_rand() & 3) + 1);
      WW(t + T_SIMGA + 2, RW(t + T_SIMGA + 2) + (msc_rand() & 3) + 1);
      WB(t + T_SIMN + 1, RB(t + T_SIMN + 1) + 1);
      WB(t + T_MINORN, RB(t + T_MINORN) - 1);
    } while (RB(t + T_MINORN));
  }
  WB(DS_TEAMS_DIRTY, 1);
}

/* 0000:cf82 the GTEAMS +0x2b flags for roster r of team t (0..19). */
static void f_0000_cf82(int t, unsigned r) {
  unsigned tr = team_rec_s(t);
  bool age = false, reset = false;
  if (RSB(r + 1) < 0x14) {
    if (RB(tr + T_FLAGS) & 4) f_0dfe_16d6(r);
    if (RB(tr + T_FLAGS) & 1) reset = true;
    if (RB(tr + T_FLAGS) & 8) age = true;
    WB(tr + T_FLAGS, RB(tr + T_FLAGS) & 0xf2);
  } else if (RSB(r + 1) < 0x28) {
    if (RB(tr + T_FLAGS) & 2) reset = true;
    WB(tr + T_FLAGS, RB(tr + T_FLAGS) & 0xfd);
  } else {
    goto flags_done;
  }
  WB(DS_TEAMS_DIRTY, 1);
flags_done:
  if (age) {
    for (unsigned i = 0; i < RB(r); i++)
      if (RB(prec(r, i) + 7) < 0x1c) WB(prec(r, i) + 7, RB(prec(r, i) + 7) + 1);
    WB(r + 2, 1);
  }
  if (reset) {
    for (unsigned i = 0; i < RB(r); i++) {
      unsigned p = prec(r, i);
      WW(p, 0); WB(p + 2, 0); WB(p + 3, 0); WB(p + 4, 0);
    }
    WB(r + 2, 1);
  }
}

/* 0000:d344 credit the team's simulated games (+0x0c count, +4 goals for, +8 against; the
 * minor team's at +0x0d/+6/+0xa) to its players: games, goals/assists, penalty minutes,
 * goalie minutes / goals against. */
static void f_0000_d344(int team, unsigned r) {
  int k = team < 0x14 ? 0 : 1;
  unsigned t = team_rec_s(team < 0x14 ? team : team - 0x14);
  int16_t list[20];
  int n = f_0000_d6da(r, list, 1);
  if (n) {
    for (int j = 0; j < n; j++) {
      int16_t cnt = RB(t + T_SIMN + k);
      int16_t v = (int16_t)(cnt - (int16_t)((msc_rand() & 7) * cnt) / 0x23);
      WB(prec(r, list[j]) + 4, RB(prec(r, list[j]) + 4) + v);
    }
    unsigned gf = t + T_SIMGF + 2 * k;
    if (RW(gf)) {
      do {
        unsigned j = f_0000_d6a2(n);
        WB(prec(r, list[j]) + 2, RB(prec(r, list[j]) + 2) + 1);
        int a = (msc_rand() & 1) + 1;
        for (int q = 0; q < a; q++) {
          unsigned j2 = f_0000_d6a2(n);
          if (j2 != j) WB(prec(r, list[j2]) + 3, RB(prec(r, list[j2]) + 3) + 1);
        }
        WW(gf, RW(gf) - 1);
      } while (RW(gf));
    }
  }
  n = f_0000_d6da(r, list, 2);
  if (n) {
    unsigned cx = (unsigned)(msc_rand() & 7) + 0x13;
    int16_t di = (int16_t)(uint16_t)(RB(t + T_SIMN + k) * cx);
    while (di > 0) {
      unsigned j = f_0000_d6a2(n);
      int si = (msc_rand() & 1) ? 2 : 5;
      WW(prec(r, list[j]), RW(prec(r, list[j])) + si);
      di = (int16_t)(di - si);
    }
  }
  n = f_0000_d6da(r, list, 0);
  if (n) {
    uint16_t gp = RB(t + T_SIMN + k);
    uint16_t mins = (uint16_t)(60u * gp);
    uint16_t ga = RW(t + T_SIMGA + 2 * k);
    int j = 0;
    if (n > 1) {
      int cnt = n - 1;
      int16_t *p = list;
      do {
        j += cnt;   /* sic: the compiled loop adds the remaining count to its index */
        uint16_t si = (uint16_t)((msc_rand() & 0xf) + 0x3c);
        uint16_t d = (uint16_t)((uint16_t)(gp * si) / 100u);
        if (!d) d = 1;
        si -= 4;
        uint16_t m = (uint16_t)((uint32_t)mins * si / 100u);
        si -= 4;
        uint16_t g = (uint16_t)((uint32_t)ga * si / 100u);
        unsigned pr = prec(r, *p);
        WW(pr + 2, RW(pr + 2) + m);
        WW(pr, RW(pr) + g);
        WB(pr + 4, RB(pr + 4) + d);
        mins = (uint16_t)(mins - m);
        ga = (uint16_t)(ga - g);
        gp = (uint16_t)(gp - (int16_t)(0x5f * (int16_t)d) / 100);
        p++;
      } while (--cnt);
    }
    if (j < n) {
      unsigned pr = prec(r, list[j]);
      WW(pr + 2, RW(pr + 2) + mins);
      WW(pr, RW(pr) + ga);
      WB(pr + 4, RB(pr + 4) + (uint8_t)gp);
    }
  }
  WB(r + 2, 1);
  WW(t + T_SIMGF + 2 * k, 0);
  WW(t + T_SIMGA + 2 * k, 0);
  WB(t + T_SIMN + k, 0);
  WB(DS_TEAMS_DIRTY, 1);
}

void league_roster_update(int8_t team, unsigned r) {
  if (!r || team < 0) return;
  int k, t;
  if (team >= 0x14) {
    k = 1;
    t = team - 0x14;
    if (RB(team_rec_s(t) + T_MINORN)) f_0000_d214(team);
  } else {
    k = 0;
    t = team;
  }
  if (RB(team_rec_s(t) + T_FLAGS)) f_0000_cf82(t, r);
  if (RB(team_rec_s(t) + T_SIMN + k)) f_0000_d344(team, r);
}

/* 0000:d0bc read roster `team` into the slot. */
static void f_0000_d0bc(unsigned slot, int8_t team) {
  file_read_at(players_file(), (long)(uint16_t)((int16_t)team * ROSTER_SIZE), ROSTER_SIZE, slot);
  WB(slot + 1, team);
  WB(slot + 2, 0);
}

void f_0000_d0fc(unsigned r) {
  if (!RB(r + 2)) return;
  f_0dfe_126a(r);
  WB(r + 2, 0);
  file_write_at(players_file(), (long)(uint16_t)((int16_t)RSB(r + 1) * ROSTER_SIZE), ROSTER_SIZE, r);
}

void f_0000_d148(void) {
  f_0000_d0fc(DS_ROSTERS);
  f_0000_d0fc(DS_ROSTERS + ROSTER_SIZE);
}

/* 0000:d15e forget the cached rosters. */
static void f_0000_d15e(void) {
  WB(0xaa8e, 0xff);
  WB(0xaa8f, 0xff);
  WB(DS_ROSTERS + 2, 0);
  WB(DS_ROSTERS + ROSTER_SIZE + 2, 0);
  WW(0x9640, 0);
}

/* 0000:ce6a roster of a team through the cache. */
static unsigned f_0000_ce6a(int8_t team) {
  unsigned r = 0;
  if (team >= 0) {
    unsigned dx = 0, cx = RW(0x9640);
    for (unsigned si = 0; si < 2; si++)
      if (RB(0xaa8e + si) == RB(DS_O_FILES) && RB(DS_ROSTERS + 1 + si * ROSTER_SIZE) == (uint8_t)team) {
        dx = DS_ROSTERS + si * ROSTER_SIZE;
        cx = si;
      }
    WW(0x9640, cx);
    r = dx;
    if (!dx) {
      WW(0x9640, cx < 1);
      r = DS_ROSTERS + RW(0x9640) * ROSTER_SIZE;
      f_0000_d0fc(r);
      WB(0xaa8e + RW(0x9640), RB(DS_O_FILES));
      f_0000_d0bc(r, team);
    }
  }
  if (r) {
    if (team < 0x14) f_0dfe_126a(r);
    league_roster_update(team, r);
  }
  return r;
}

/* 0000:733a +1 game played for everybody who played (DS:ba60[side*20 + i]). */
static void f_0000_733a(void) {
  for (unsigned side = 0; side < 2; side++) {
    unsigned r = RW(0x08fc + 2 * side);
    for (unsigned i = 0; i < RB(r); i++)
      if (RB(0xba60 + side * 0x14 + i)) WB(prec(r, i) + 4, RB(prec(r, i) + 4) + 1);
    WB(r + 2, 1);
  }
}

/* --- schedule ---------------------------------------------------------------------------- */
/* 0dfe:3f48 the two teams of regular season pair g (0..189); bit 0 of the games left
 * decides who is at home. */
static void f_0dfe_3f48(unsigned g, uint8_t *a, uint8_t *b) {
  g &= 0xff;
  if (g > 0xbd) g = 0;
  uint8_t dl = 1, cl = 0, n = (uint8_t)g;
  while (n--) {
    dl++; cl++;
    if (dl >= 0x14) { dl = (uint8_t)(dl - (uint8_t)(cl - 1)); cl = 0; }
  }
  if (RB(DS_SCHED + g) & 1) { *a = cl; *b = dl; }
  else { *a = dl; *b = cl; }
}

/* 0dfe:4468 rank division d by points (2W + T), ties: owned teams first, then goal difference. */
static void f_0dfe_4468(int d) {
  unsigned rec = DS_TEAMS + 0x145u * (unsigned)d;
  for (int k = 0; k < 5; k++, rec += TEAM_SIZE) {
    uint16_t pts = (uint16_t)(RB(rec + T_W) * 2 + RB(rec + T_T));
    int pos = 0;
    if (k > 0) {
      uint16_t gd = (uint16_t)(RW(rec + T_GF) - RW(rec + T_GA));
      for (pos = 0;;) {
        uint16_t ep = RW(DS_RANK + 4 * pos);
        if (pts > ep) break;
        if (ep == pts) {
          unsigned o = team_rec_s(RB(DS_RANK + 2 + 4 * pos));
          bool rg = RB(rec + T_GM) != 0, og = RB(o + T_GM) != 0;
          if (rg && !og) break;
          if (rg == og && (uint16_t)(RW(o + T_GF) - RW(o + T_GA)) < gd) break;
        }
        pos++;
        if (k <= pos) break;
      }
    }
    if (pos <= 3)
      for (int i = 4; i > pos; i--) memcpy(&g_ds[DS_RANK + 4 * i], &g_ds[DS_RANK + 4 * (i - 1)], 4);
    if (pos < 5) {
      WW(DS_RANK + 4 * pos, pts);
      WB(DS_RANK + 2 + 4 * pos, RB(rec + T_INDEX));
    }
  }
}

/* 0dfe:4584 round 1: 1st vs 4th, 2nd vs 3rd of each division */
static void f_0dfe_4584(void) {
  WB(DS_CHAMP, 0xff);
  unsigned si = DS_SCHED;
  for (int d = 0; d < 4; d++) {
    f_0dfe_4468(d);
    WB(si, RB(DS_RANK + 2)); WB(si + 1, RB(DS_RANK + 14)); si += 4;
    WB(si, RB(DS_RANK + 6)); WB(si + 1, RB(DS_RANK + 10)); si += 4;
  }
}

/* 0dfe:42f0 next game: the first one after the current one in this stage that has games
 * left and doesn't involve the current teams, else any; DS:0920 = 0xff when none. */
static void f_0dfe_42f0(void) {
  if (RB(DS_STRUCT) == 0) return;   /* 6fba */
  unsigned half = RB(DS_STAGE) >> 1;
  uint8_t lo = RB(0x15b4 + half), hi = RB(0x15ba + half);
  if (!(lo <= RB(DS_GAME) && RB(DS_GAME) < hi)) WB(DS_GAME, hi);
  uint8_t cur = RB(DS_GAME);
  unsigned si = DS_SCHED + 4u * cur;
  uint8_t a, b, c = 0, d = 0;
  if (hi <= RB(DS_GAME)) a = b = 0xff;
  else if (RB(DS_STRUCT) == 1) f_0dfe_3f48(RB(DS_GAME), &a, &b);
  else { a = RB(si); b = RB(si + 1); }
  for (int pass = 0; pass < 2; pass++) {
    for (uint8_t n = lo; n < hi; n++) {
      cur++;
      si += 4;
      if (cur >= hi) { cur = lo; si = DS_SCHED + 4u * lo; }
      if (RB(DS_STRUCT) == 1) {
        if (RB(DS_SCHED + cur) == 0) continue;
        if (pass) goto found;
        f_0dfe_3f48(cur, &c, &d);
      } else if (RB(DS_STRUCT) == 2) {
        if (RB(si) == 0xff || RB(si + 1) == 0xff) continue;
        if (pass) goto found;
        c = RB(si); d = RB(si + 1);
      } else {
        continue;
      }
      if (c == a || c == b || d == a || d == b) continue;
      goto found;
    }
  }
  cur = 0xff;
found:
  WB(DS_GAME, cur);
  WB(DS_STAT_DIRTY, 1);
}

/* 0dfe:5102 teams of the next game, human if the team has a GM */
static void f_0dfe_5102(void) {
  if (RB(DS_STRUCT) == 1) {
    uint8_t a, b;
    f_0dfe_3f48(RB(DS_GAME), &a, &b);
    WB(DS_TEAM_PICK, a);
    WB(DS_TEAM_PICK + 1, b);
  } else if (RB(DS_STRUCT) == 2) {
    unsigned p = DS_SCHED + 4u * RB(DS_GAME);
    WB(DS_TEAM_PICK, RB(p));
    WB(DS_TEAM_PICK + 1, RB(p + 1));
  } else {
    WB(DS_TEAM_PICK, 0);
    WB(DS_TEAM_PICK + 1, 0);
  }
  WB(DS_SIDE_HUMAN, RB(team_rec(RB(DS_TEAM_PICK)) + T_GM) ? 0 : 0xff);
  WB(DS_SIDE_HUMAN + 1, RB(team_rec(RB(DS_TEAM_PICK + 1)) + T_GM) ? 0 : 0xff);
}

/* 0dfe:3e06 set up the schedule (regular season) or the playoff tree */
static void f_0dfe_3e06(void) {
  if (RB(DS_STRUCT) == 1) {
    WB(DS_GAME, 0xbe);
    for (unsigned g = 0; g < 0xbe; g++) {
      uint8_t a, b;
      f_0dfe_3f48(g, &a, &b);
      WB(DS_SCHED + g, a / 5 == b / 5 ? RB(DS_OPT) : RB(DS_OPT + 1));
    }
    for (unsigned t = 0; t < 0x14; t++) {
      unsigned r = team_rec(t);
      WW(r + T_GA, 0); WW(r + T_GF, 0);
      WB(r + T_T, 0); WB(r + T_L, 0); WB(r + T_W, 0);
    }
    WW(DS_LEFT, (uint16_t)(0x96 * RB(DS_OPT + 1) + 0x28 * RB(DS_OPT)));
    WW(DS_PLAYED, 0);
  } else if (RB(DS_STRUCT) == 2) {
    WB(DS_GAME, 0xf);
    uint8_t bo = 0;
    for (unsigned dx = 0; dx < 0xf; dx++) {
      if (dx == 0) bo = RB(DS_OPT + 2);
      if (dx == 8) bo = RB(DS_OPT + 3);
      if (dx == 0xc) bo = RB(DS_OPT + 4);
      if (dx == 0xe) bo = RB(DS_OPT + 5);
      unsigned si = DS_SCHED + 4 * dx;
      WB(si, 0xff); WB(si + 1, 0xff);
      WW(si + 2, (RW(si + 2) & 0xf000) | (unsigned)(bo & 0xf) << 8);
    }
    f_0dfe_4584();
  }
  f_0dfe_42f0();
  if (RB(DS_STRUCT) == 1 && RB(DS_GAME) == 0xff) {
    WB(DS_STRUCT, 2);
    WB(DS_STAGE, 3);
    f_0dfe_3e06();
  }
  WB(DS_STAT_DIRTY, 1);
}

/* 0dfe:518a "Start Season / Round 1 / ..." */
static void f_0dfe_518a(void) {
  if (RB(DS_STRUCT) == 0) {
    for (unsigned t = 0; t < 0x14; t++) {
      unsigned r = team_rec(t);
      WW(r + T_GF, 0); WW(r + T_GA, 0);
      WB(r + T_W, 0); WB(r + T_L, 0); WB(r + T_T, 0);
      WB(r + T_FLAGS, RB(r + T_FLAGS) | 3);
      WB(r + T_MINORN, 0);
      for (unsigned k = 0; k < 2; k++) {
        WW(r + T_SIMGF + 2 * k, 0);
        WW(r + T_SIMGA + 2 * k, 0);
        WB(r + T_SIMN + k, 0);
      }
    }
    WB(DS_TEAMS_DIRTY, 1);
  }
  WB(DS_SB_COUNT, 0);
  WB(DS_STAGE, RB(DS_STAGE) + 1);
  WB(DS_STRUCT, RB(0x1648 + RB(DS_STAGE)));
  if (RB(DS_STAGE) == 1) f_0dfe_3e06();
  WB(DS_GAME, 0xff);
  f_0dfe_42f0();
}

/* 0dfe:5614 add the game to the scoreboard (the last 8; keeps 6 when full) */
static void f_0dfe_5614(void) {
  if (RB(DS_SB_COUNT) >= 8) {
    memmove(&g_ds[DS_SB], &g_ds[DS_SB + 8], 6 * 4);
    WB(DS_SB_COUNT, 6);
  }
  unsigned si = DS_SB + 4u * RB(DS_SB_COUNT);
  WB(si, RB(DS_TEAM_PICK));
  WB(si + 1, RB(DS_TEAM_PICK + 1));
  WB(si + 2, RB(DS_SCORE));
  WB(si + 3, RB(DS_SCORE + 1));
  WB(DS_SB_COUNT, RB(DS_SB_COUNT) + 1);
  WB(DS_STAT_DIRTY, 1);
}

/* --- queued screens (0dfe:418c playoff series won, 0dfe:45dc champion) ------------------ */
enum { EV_ROUND, EV_VICTORY };
typedef struct {
  int     kind;
  int     slot, dest;           /* tournament history slots (0..31) */
  uint8_t pre[60], pre_champ;   /* the playoff tree before the change */
} Event;
static Event s_events[4];
static int   s_nevents;

static void push_event(const Event *e) {
  if (s_nevents < (int)(sizeof s_events / sizeof s_events[0])) s_events[s_nevents++] = *e;
}

/* 0dfe:418c team `w` won series DS:0920: it moves on in the tree */
static void f_0dfe_418c(uint8_t w) {
  Event e = { EV_ROUND, 0, 0, { 0 }, 0 };
  int slot = (uint8_t)(RB(DS_GAME) << 1);
  if (RB(DS_SCHED + 1 + 4u * RB(DS_GAME)) == w) slot++;
  bool show = RSB(DS_SIDE_HUMAN) >= 0 || RSB(DS_SIDE_HUMAN + 1) >= 0;
  if (show) {
    memcpy(e.pre, &g_ds[DS_SCHED], 60);
    e.pre_champ = RB(DS_CHAMP);
    e.slot = slot;
  }
  int dest;
  if (RB(DS_GAME) == 0xe) {
    dest = 0x1e;
    WB(DS_CHAMP, w);
  } else {
    unsigned q = 0x096a + ((RB(DS_GAME) & 0xfe) << 1);
    dest = (uint8_t)(RB(DS_GAME) + 0x10);
    if (RB(DS_GAME) & 1) WB(q + 1, w);
    else WB(q, w);
  }
  unsigned p = DS_SCHED + 4u * RB(DS_GAME);
  if (RB(p) == w) WB(p, 0xff);
  else WB(p + 1, 0xff);
  if (show) { e.dest = dest; push_event(&e); }
}

/* 0dfe:45dc the season is over */
static void f_0dfe_45dc(void) {
  if (RB(team_rec_s(RB(DS_CHAMP)) + T_GM)) {
    Event e = { EV_VICTORY, 0, 0, { 0 }, 0 };
    push_event(&e);
  }
  WB(DS_STAGE, 0);
  WB(DS_STRUCT, 0);
  uint8_t dl = RB(DS_TEAMS_DIRTY);
  for (unsigned t = 0; t < 0x14; t++)
    if (RB(team_rec(t) + T_GM)) { WB(team_rec(t) + T_FLAGS, RB(team_rec(t) + T_FLAGS) | 8); dl = 1; }
  WB(DS_TEAMS_DIRTY, dl);
}

/* 0dfe:3fb8 record the result of game DS:0920 (DS:08f8/08f9, DS:5912/5913) */
static void f_0dfe_3fb8(void) {
  if (RB(DS_STRUCT) == 0) return;
  if (RB(DS_STRUCT) == 1) {
    f_0000_cdec(RB(DS_O_FILES));
    unsigned a = team_rec(RB(DS_TEAM_PICK)), b = team_rec(RB(DS_TEAM_PICK + 1));
    uint8_t s0 = RB(DS_SCORE), s1 = RB(DS_SCORE + 1);
    if (s0 == s1) { WB(a + T_T, RB(a + T_T) + 1); WB(b + T_T, RB(b + T_T) + 1); }
    else if (s0 > s1) { WB(a + T_W, RB(a + T_W) + 1); WB(b + T_L, RB(b + T_L) + 1); }
    else { WB(a + T_L, RB(a + T_L) + 1); WB(b + T_W, RB(b + T_W) + 1); }
    WW(a + T_GF, RW(a + T_GF) + s0); WW(a + T_GA, RW(a + T_GA) + s1);
    WW(b + T_GF, RW(b + T_GF) + s1); WW(b + T_GA, RW(b + T_GA) + s0);
    WB(DS_TEAMS_DIRTY, 1);
    WB(a + T_MINORN, RB(a + T_MINORN) + 1);
    WB(b + T_MINORN, RB(b + T_MINORN) + 1);
    unsigned g = DS_SCHED + RB(DS_GAME);
    WB(g, RB(g) - 1);
    WW(DS_PLAYED, RW(DS_PLAYED) + 1);
    WW(DS_LEFT, RW(DS_LEFT) - 1);
    f_0dfe_42f0();
    if (RB(DS_GAME) == 0xff) {
      WB(DS_STRUCT, 2);
      WB(DS_STAGE, RB(DS_STAGE) + 1);
      f_0dfe_3e06();
    }
  } else if (RB(DS_STRUCT) == 2) {
    unsigned p = DS_SCHED + 4u * RB(DS_GAME);
    if (RB(DS_SCORE) == RB(DS_SCORE + 1)) return;
    uint8_t w = RB(DS_SCORE) > RB(DS_SCORE + 1) ? RB(DS_TEAM_PICK) : RB(DS_TEAM_PICK + 1);
    unsigned v;
    if (RB(p) == w) { v = (RW(p + 2) + 1) & 0xf; WB(p + 2, RB(p + 2) & 0xf0); }
    else { v = (RW(p + 2) + 0x10) & 0xf0; WB(p + 2, RB(p + 2) & 0x0f); }
    WW(p + 2, RW(p + 2) | v);
    uint8_t need = (uint8_t)(((RW(p + 2) >> 8) & 0xf) >> 1);
    if ((RB(p + 2) & 0xf) > need) f_0dfe_418c(RB(p));
    else if ((RW(p + 2) & 0xf0) > (unsigned)need << 4) f_0dfe_418c(RB(p + 1));
    f_0dfe_42f0();
    if (RB(DS_GAME) == 0xff) {
      WB(DS_STAGE, RB(DS_STAGE) + 1);
      if (RB(DS_STAGE) >= 0xa) f_0dfe_45dc();
    }
  }
  WB(DS_STAT_DIRTY, 1);
}

/* 0dfe:524c one simulated game (5289..53e1) */
static void sim_one_game(void) {
  for (;;) {
    int di = (int)f_0000_d6a2(3) + 3;
    WB(DS_SCORE, 0); WB(DS_SCORE + 1, 0);
    for (int i = 0; i < di; i++) {
      WB(DS_SCORE, RB(DS_SCORE) + f_0000_d6a2(3));
      WB(DS_SCORE + 1, RB(DS_SCORE + 1) + f_0000_d6a2(3));
    }
    if (RB(DS_SCORE) && RB(DS_SCORE + 1)) break;
    if (msc_rand() & 7) break;
  }
  if (RB(DS_SCORE) == RB(DS_SCORE + 1) && (RB(DS_STRUCT) == 2 || !(msc_rand() & 3))) {
    if (msc_rand() & 1) { unsigned s = DS_SCORE + (msc_rand() & 1); WB(s, RB(s) + 0x81); }
    else { unsigned s = DS_SCORE + (msc_rand() & 1); WB(s, RB(s) + 1); }
  }
  uint16_t str[2];
  for (unsigned i = 0; i < 2; i++) {
    unsigned c = (unsigned)(msc_rand() & 0x7f);
    str[i] = (uint16_t)(RB(team_rec_s(RB(DS_TEAM_PICK + i)) + T_RATING) + c);
  }
  bool swap = str[0] > str[1] ? RB(DS_SCORE) < RB(DS_SCORE + 1) : RB(DS_SCORE) > RB(DS_SCORE + 1);
  if (swap) { uint8_t t = RB(DS_SCORE); WB(DS_SCORE, RB(DS_SCORE + 1)); WB(DS_SCORE + 1, t); }
  f_0dfe_5614();
  WB(DS_SCORE, RB(DS_SCORE) & 0x7f);
  WB(DS_SCORE + 1, RB(DS_SCORE + 1) & 0x7f);
  for (unsigned i = 0; i < 2; i++) {
    unsigned t = team_rec_s(RB(DS_TEAM_PICK + i));
    WW(t + T_SIMGF, RW(t + T_SIMGF) + RB(DS_SCORE + i));
    WW(t + T_SIMGA, RW(t + T_SIMGA) + RB(DS_SCORE + (i < 1)));
    WB(t + T_SIMN, RB(t + T_SIMN) + 1);
  }
  WB(DS_TEAMS_DIRTY, 1);
  f_0dfe_3fb8();
}

/* --- text and windows -------------------------------------------------------------------- */
static int s_tx, s_ty, s_tlx, s_fg = 3, s_bg = 1;   /* DS:191a/191c/191e, 1920/1922 */
static int s_wx, s_wy, s_ww;                        /* current window */

static void t_color(int fg, int bg) { s_fg = fg; s_bg = bg; }
static void t_cursor(int x, int y) {
  if (x != -1) s_tx = s_tlx = x;
  if (y != -1) s_ty = y;
}
static void w_select(int x, int y, int w) { s_wx = x; s_wy = y; s_ww = w; }
static void w_cursor(int x, int y) {           /* 0dfe:8d08 */
  if (x == -2) x = s_ww / 2;
  if (x != -1) x += s_wx;
  if (y != -1) y += s_wy;
  t_cursor(x, y);
}
static void t_putc(int c) {                    /* 0dfe:bcf8 */
  c &= 0xff;
  if (c < 0x20) {
    if (c == '\n') { s_ty += 8; s_tx = s_tlx; }
    else if (c == '\r') s_tx = s_tlx;
    else if (c == 8) s_tx -= 8;
    return;
  }
  font_set_color(s_fg, s_bg);
  font_draw_char(VID_ORIGIN_X() + s_tx, s_ty, (char)c);
  s_tx += 8;
}
static void t_puts(const char *s) { while (*s) t_putc((unsigned char)*s++); }
static void t_puts_c(const char *s) {          /* 0dfe:bcae */
  int x = s_tx, nx = x - (int)strlen(s) * 4;
  t_cursor(nx < 0 ? 0 : nx, -1);
  t_puts(s);
  t_cursor(x, -1);
}
static void fill_rect(int x, int y, int w, int h, int c) { vid_fill_rect(VID_ORIGIN_X() + x, y, w, h, (uint8_t)c); }
static void outline(int x0, int y0, int x1, int y1, int c) {  /* 7308 mode 0 */
  fill_rect(x0, y0, x1 - x0 + 1, 1, c);
  fill_rect(x0, y1, x1 - x0 + 1, 1, c);
  fill_rect(x0, y0, 1, y1 - y0 + 1, c);
  fill_rect(x1, y0, 1, y1 - y0 + 1, c);
}
static void press_return(void) {               /* 0dfe:5680 (the wait is the caller's mode) */
  t_cursor(0xb8, 0xc0);
  t_color(3, 0);
  t_puts(dstr(0x4d78));
}

enum { W_NEXT, W_STATUS, W_SCORE, W_TOURN, W_TABLE, W_ROSTER0, W_ROSTER1, W_COUNT };
static unsigned s_wz[W_COUNT], s_zc;
static void win_open(int w) { if (!s_wz[w]) s_wz[w] = ++s_zc; }
static void win_close(int w) { s_wz[w] = 0; }
static bool win_is_open(int w) { return s_wz[w] != 0; }

/* the tournament window can show a saved tree (queued screens) */
static const uint8_t *s_tree;      /* 60 bytes like DS:094a */
static uint8_t s_tree_champ;
static int s_hl_slot = -1;
static bool s_hl_on;

static void draw_next(void) {      /* 0dfe:4cea */
  ui_window(0, 0x90, 0xd0, 0x38, 2, 3, false);
  w_select(0, 0x90, 0xd0);
  w_cursor(-2, 8);
  t_color(3, 2);
  t_puts_c(dstr(0x4c66));
  if (!(RB(DS_STAGE) & 1) && RB(DS_LEAGUE_GAME)) return;
  w_cursor(-2, 0x18);
  t_color(3, 2);
  for (unsigned i = 0; i < 2; i++) {
    unsigned t = team_rec(RB(DS_TEAM_PICK + i));
    char buf[48];
    if (RB(t + T_GM)) snprintf(buf, sizeof buf, "%s (%s)", dstr(t + T_NAME), dstr(t + T_GM));
    else snprintf(buf, sizeof buf, "%s", dstr(t + T_NAME));
    t_puts_c(buf);
    if (i == 0) { t_puts("\n"); t_puts_c(dstr(0x4c8a)); t_puts("\n"); }
  }
}

static int status_color(void) {
  return RB(DS_LEAGUE_GAME) == 0 ? 5 : (int8_t)RB(0x1638 + (RB(DS_STAGE) >> 1));
}

static void draw_status(void) {    /* 0dfe:4e6e */
  int c = status_color();
  ui_window(0xd0, 0x90, 0x70, 0x38, c, 3, false);
  w_select(0xd0, 0x90, 0x70);
  t_color(3, c);
  w_cursor(8, 0);
  uint8_t st = RB(DS_STAGE);
  if (RB(DS_LEAGUE_GAME) == 0) {
    w_cursor(-2, 0x10);
    t_puts_c(dstr(0x4c90)); t_puts("\n"); t_puts_c(dstr(0x4c9e));
  } else if (st == 0) {
    if (RSB(DS_CHAMP) < 0) return;
    t_puts(dstr(0x4ca4));
    w_cursor(-2, -1);
    t_puts_c(dstr(0x4cb2)); t_puts("\n");
    t_puts_c(dstr(team_rec_s(RB(DS_CHAMP)) + T_NAME));
  } else if (st == 1) {
    t_puts(dstr(0x4cbe));
    w_cursor(0x28, 0x10); t_puts(dstr(0x4cca));
    w_cursor(8, 0x18); t_puts(dstr(0x4cd0));
    char buf[32];
    snprintf(buf, sizeof buf, dstr(0x4cde), RW(DS_PLAYED), RW(DS_LEFT));
    t_puts(buf);
  } else {
    w_cursor(-2, 0);
    t_puts_c(dstr(0x4cea)); t_puts("\n");
    if (st <= 3) t_puts_c(dstr(0x4cf8));
    else if (st <= 5) { t_puts_c(dstr(0x4d00)); t_puts("\n"); t_puts_c(dstr(0x4d0c)); }
    else if (st <= 7) { t_puts_c(dstr(0x4d12)); t_puts("\n"); t_puts_c(dstr(0x4d20)); }
    else {
      t_puts_c(dstr(0x4d26)); t_puts("\n");
      t_puts_c(dstr(0x4d2c)); t_puts("\n");
      t_puts_c(dstr(0x4d3c));
    }
  }
}

static void draw_score(void) {     /* 0dfe:547a */
  ui_window(0, 0x18, 0x140, 0x78, 5, 3, false);
  w_select(0, 0x18, 0x140);
  t_color(3, 5);
  w_cursor(-2, 0);
  t_puts_c(dstr(0x4d42));
  t_color(3, 1);
  for (unsigned k = 0; k < 8; k++) {
    char l1[40], l2[40];
    if (k < RB(DS_SB_COUNT)) {
      unsigned si = DS_SB + 4 * k;
      snprintf(l1, sizeof l1, "%-11s%2d%4s", dstr(team_rec(RB(si)) + T_NAME), RB(si + 2) & 0x7f,
               (RB(si + 2) & 0x80) ? "(Ot)" : "");
      snprintf(l2, sizeof l2, "%-11s%2d%4s", dstr(team_rec(RB(si + 1)) + T_NAME), RB(si + 3) & 0x7f,
               (RB(si + 3) & 0x80) ? "(Ot)" : "");
    } else {
      memset(l1, ' ', 17); l1[17] = 0;
      memcpy(l2, l1, 18);
    }
    w_cursor((k & 1) ? 0xa8 : 0x10, (int)(k >> 1) * 0x18 + 0x18);
    t_puts(l1); t_puts("\n"); t_puts(l2);
  }
}

static void draw_slot(int slot, bool hl) {   /* 0dfe:5906 */
  int col = slot >= 0x1e ? 4 : slot >= 0x1c ? 3 : slot >= 0x18 ? 2 : slot >= 0x10 ? 1 : 0;
  const uint8_t *e = &s_tree[(slot / 2) * 4];
  w_cursor(RSW(0x1652 + 2 * col), RB(0x165c + slot));
  int c = (int8_t)RB(0x1639 + col);
  if (hl) t_color(c, 3); else t_color(3, c);
  uint8_t team;
  unsigned wins = 0;
  if (slot >= 0x1e) team = s_tree_champ;
  else if (slot & 1) { team = e[1]; wins = (unsigned)((e[2] | e[3] << 8) >> 4) & 0xf; }
  else { team = e[0]; wins = (unsigned)e[2] & 0xf; }
  char buf[40];
  if (team != 0xff) snprintf(buf, sizeof buf, "%-10s", dstr(team_rec_s(team) + T_NAME));
  else snprintf(buf, sizeof buf, "%10s", "");
  t_puts(buf);
  if ((e[0] != 0xff || e[1] != 0xff) && slot < 0x1e) {
    t_color(3, 0);
    snprintf(buf, sizeof buf, "%1d", wins);
    t_puts(buf);
  }
}

static void draw_tourn(void) {     /* 0dfe:574a */
  fill_rect(0, 0x18, 0x140, 0xb0, 0xb);
  w_select(0, 0x18, 0x140);
  if (!s_tree) { s_tree = &g_ds[DS_SCHED]; s_tree_champ = RB(DS_CHAMP); }
  t_color(3, 1);
  w_cursor(0xf0, 8);
  t_puts(dstr(0x4dac));
  for (int s = 0; s < 0x1f; s++) draw_slot(s, s == s_hl_slot && s_hl_on);
  static const struct { int x, y, col; unsigned fmt, opt; } lab[4] = {
    { 8, 0xa0, 0, 0x4dc2, 0 }, { 0x58, 0x98, 1, 0x4dd6, 1 }, { 0xb0, 0x90, 2, 0x4df6, 2 }, { 0xf0, 0x78, 3, 0x4e0e, 3 },
  };
  for (int i = 0; i < 4; i++) {
    w_cursor(lab[i].x, lab[i].y);
    t_color(3, (int8_t)RB(0x1639 + lab[i].col));
    unsigned bo = RB(DS_OPT + 2 + lab[i].opt);
    char buf[48];
    snprintf(buf, sizeof buf, dstr(lab[i].fmt), bo / 2 + 1, bo);
    t_puts(buf);
  }
}

static void draw_table_row(int i) {        /* 0dfe:1038 */
  int team = (int8_t)RB(DS_TABLE_ORDER + i);
  int sel = RSW(DS_SELECTED), cur = RSW(DS_CURSOR);
  int bg = i == sel ? (i == cur ? 0xd : 5) : (i == cur ? 0 : 2);
  t_color(3, bg);
  int x = 0, y = i * 8;
  if (i >= 10) { y -= 0x50; x += 0xa8; }
  if (y >= 0x28) y += 0x18;
  y += 0x40;
  w_cursor(x, y);
  unsigned t = (unsigned)(DS_TEAMS + 0x41 * team) & 0xffff;
  char buf[48];
  snprintf(buf, sizeof buf, "%-11s", dstr(t + T_NAME));
  t_puts(buf);
  w_cursor(x + 0x58, -1);
  if (RB(DS_GM_COL)) snprintf(buf, sizeof buf, "%-8s", dstr(t + T_GM));
  else snprintf(buf, sizeof buf, "%2d%3d%3d", RB(t + T_W), RB(t + T_L), RB(t + T_T));
  t_puts(buf);
}

static void draw_table(void) {             /* 0dfe:0e76 */
  fill_rect(0, 0x18, 0x140, 0xb0, 1);
  w_select(0, 0x18, 0x140);
  w_cursor(8, 0x20);
  t_color(3, 1);
  t_puts(dstr(0x40c2));
  for (int conf = 0; conf < 2; conf++) {
    int si = conf ? 0xa8 : 0;
    for (int div = 0; div < 2; div++) {
      int y = 0x30 + div * 0x40;
      t_color(3, 1);
      w_cursor(si + 0x20, y);
      char buf[32];
      snprintf(buf, sizeof buf, dstr(0x40ea), div + 1);
      t_puts(buf);
      w_cursor(si, y + 8);
      t_puts(dstr(0x40f6));
      w_cursor(si + 0x60, y + 8);
      t_puts(dstr(RB(DS_GM_COL) ? 0x40fc : 0x4100));
    }
  }
  for (int i = 0; i < 0x14; i++) draw_table_row(i);
}

/* 0e76's setup part: table order (sorted by division ranking or 0..19) and the GM column */
static void table_open(bool gm_col, bool sorted) {
  WB(DS_GM_COL, gm_col);
  if (sorted) {
    for (int d = 0; d < 4; d++) {
      f_0dfe_4468(d);
      for (int k = 0; k < 5; k++) WB(DS_TABLE_ORDER + 5 * d + k, RB(DS_RANK + 2 + 4 * k));
    }
  } else {
    for (int i = 0; i < 0x14; i++) WB(DS_TABLE_ORDER + i, i);
  }
  if (!win_is_open(W_TABLE)) WW(DS_SELECTED, 0xffff);
  win_open(W_TABLE);
}

/* roster windows (0dfe:2484 / 2632) */
static int      s_rteam[2] = { -1, -1 };   /* DS:9a70 */
static unsigned s_rptr[2];                 /* DS:a642 */
static bool     s_picking;                 /* DS:9a74 cursor shown */
static int      s_player_team;             /* 342a team being edited */
static int      s_rcur[2];                 /* DS:ba5a */

static int roster_side(int team) { return team != RB(DS_GM_TEAM); }  /* 2484 (DS:599a = 0) */

static void roster_open(int team) {        /* 2416 / 2484 */
  int side = roster_side(team);
  s_rteam[side] = team;
  s_rptr[side] = f_0000_ce6a((int8_t)team);
  win_open(side ? W_ROSTER1 : W_ROSTER0);
}
static void roster_close(int side) {       /* 2602 */
  win_close(side ? W_ROSTER1 : W_ROSTER0);
  s_rteam[side] = -1;
}

static void draw_roster(int side) {
  const int ad28 = 0xd;
  int team = s_rteam[side];
  unsigned r = s_rptr[side];
  ui_window(side ? 0xa0 : 0, 0x18, 0xa0, 0xb0, ad28, 3, false);
  w_select(side ? 0xa0 : 0, 0x18, 0xa0);
  t_color(3, ad28);
  w_cursor(0x60, 0);
  t_puts(dstr(0x4514));                    /* a8b2 = 0: goals / assists columns */
  w_cursor(8, 0);
  if (team < 0x14) {
    unsigned t = team_rec(team);
    t_puts(dstr(t + T_NAME));
    if (RB(t + T_GM)) {
      w_cursor(-2, 0xa8);
      char buf[32];
      snprintf(buf, sizeof buf, dstr(0x451c), dstr(t + T_GM));
      t_puts_c(buf);
    }
  } else {
    t_puts(dstr(0x4524));
  }
  if (!r) return;
  for (int i = 0; i < 0x14; i++) {
    w_cursor(8, i * 8 + 8);
    if (RB(r) <= i) { t_color(3, ad28); t_puts(dstr(0x454c)); continue; }
    int bg = ad28;
    if (s_picking && side == roster_side(s_player_team) && s_rcur[side] == i) bg = 0; /* 9a74, side 9a7e */
    unsigned p = prec(r, i);
    char buf[48];
    char pos = (char)RB(0x1362 + (RW(p + 5) & 0xf));
    if (RB(p + 5) & 0xf) snprintf(buf, sizeof buf, "%c %-10s%3d%3d", pos, dstr(p + 0xb), RB(p + 2), RB(p + 3));
    else snprintf(buf, sizeof buf, "%c %-10s      ", pos, dstr(p + 0xb));
    t_color(3, bg);
    t_puts(buf);
  }
}

static void draw_windows(void) {
  for (unsigned z = 1; z <= s_zc; z++) {
    for (int w = 0; w < W_COUNT; w++) {
      if (s_wz[w] != z) continue;
      switch (w) {
      case W_NEXT: draw_next(); break;
      case W_STATUS: draw_status(); break;
      case W_SCORE: draw_score(); break;
      case W_TOURN: draw_tourn(); break;
      case W_TABLE: draw_table(); break;
      case W_ROSTER0: draw_roster(0); break;
      case W_ROSTER1: draw_roster(1); break;
      }
    }
  }
}

/* 4cea / 4e6e refresh: open the windows, the next game's teams */
static void refresh_next(void) {
  win_open(W_NEXT);
  if (((RB(DS_STAGE) & 1) || !RB(DS_LEAGUE_GAME)) && RB(DS_LEAGUE_GAME) == 1) f_0dfe_5102();
}
static void refresh_status(void) {
  if (RB(0x5b48) != RB(DS_STAGE)) win_close(W_STATUS);
  WB(0x5b48, RB(DS_STAGE));
  win_open(W_STATUS);
}

/* --- menus ------------------------------------------------------------------------------- */
static void menu_begin(Menu *m, int x, int y) { memset(m, 0, sizeof *m); m->x = x; m->y = y; }
static void menu_add(Menu *m, unsigned item) {   /* 0dfe:80f0 with an item from DS */
  if (m->count >= 16) return;
  m->value[m->count] = RW(item) & 0xff;
  m->text[m->count] = dstr(RW(item + 2));
  m->count++;
}
static void menu_end(Menu *m, int current) {
  int maxlen = 0;
  for (int i = 0; i < m->count; i++) {
    int l = (int)strlen(m->text[i]);
    if (l > maxlen) maxlen = l;
  }
  m->w = maxlen * 8 + 16;
  m->h = m->count * 16 + 8;
  m->current = current < m->count ? current : 0;
}
static int menu_result(Menu *m, int key) {       /* menu_run: 0x80 + value as a byte */
  int r = menu_key(m, key);
  return r ? (r & 0xff) : 0;
}

static Menu s_menu;
static char s_start_buf[40];                     /* DS:5b2a */

static void build_league_menu(void) {            /* 0dfe:4a8e */
  menu_begin(&s_menu, 0x40, 0x1c);
  menu_add(&s_menu, 0x110a);
  if (RB(DS_STAGE) == 0 || RB(DS_STAGE) == 0xa) menu_add(&s_menu, 0x1618);
  if (!(RB(DS_STAGE) & 1)) {
    snprintf(s_start_buf, sizeof s_start_buf, dstr(0x4b70), dstr(RW(0x163e + (RB(DS_STAGE) & 0xfe))));
    s_menu.value[s_menu.count] = 1;
    s_menu.text[s_menu.count++] = s_start_buf;
  } else {
    f_0dfe_5102();
    menu_add(&s_menu, RB(DS_SIDE_HUMAN) == 0 || RB(DS_SIDE_HUMAN + 1) == 0 ? 0x1620 : 0x1624);
    uint8_t g = RB(DS_GAME);
    f_0dfe_42f0();
    if (g != RB(DS_GAME)) menu_add(&s_menu, 0x1628);
    WB(DS_GAME, g);
  }
  menu_add(&s_menu, 0x162c);
  menu_add(&s_menu, 0x1630);
  menu_add(&s_menu, 0x1634);
  menu_end(&s_menu, 1);                          /* DS:15c1 = value of item 1 */
}

/* season structure options (0dfe:1bc6 / 9320 / 939e / 93fe); descriptors at DS:11c0.. */
static const unsigned k_opts[6] = { 0x11c0, 0x11de, 0x11fc, 0x121a, 0x1238, 0x1256 };
static char s_opt_text[6][40];                   /* DS:9a90 + 0x28 * i */

static int opt_index(unsigned o) {               /* 939e */
  uint8_t v = RB(RW(o + 4));
  for (int i = 0; i < RB(o + 1); i++)
    if (RB(o + 6 + 4 * i) == v) return i;
  return -1;
}
static void opt_format(int i) {                  /* 9320 */
  unsigned o = k_opts[i];
  int k = opt_index(o);
  s_opt_text[i][0] = 0;
  if (k >= 0) snprintf(s_opt_text[i], sizeof s_opt_text[i], "%s%s", dstr(RW(o + 2)), dstr(RW(o + 8 + 4 * k)));
}
static void build_season_menu(void) {           /* 0dfe:1cac */
  menu_begin(&s_menu, 0x28, 0x1e);
  menu_add(&s_menu, 0x110a);
  for (int i = 0; i < 6; i++) {
    opt_format(i);
    s_menu.value[s_menu.count] = RB(k_opts[i]);
    s_menu.text[s_menu.count++] = s_opt_text[i];
  }
  menu_end(&s_menu, 0);
}
static void opt_cycle(int value) {              /* 93fe */
  for (int i = 0; i < 6; i++) {
    unsigned o = k_opts[i];
    if (RB(o) != (value & 0xff)) continue;
    int k = opt_index(o) + 1;
    if (RB(o + 1) <= k) k = 0;
    WB(RW(o + 4), RB(o + 6 + 4 * k));
    opt_format(i);
    return;
  }
}

static void build_gm_menu(void) {               /* 0dfe:30ec */
  menu_begin(&s_menu, 0xa8, 0x40);
  menu_add(&s_menu, 0x110a);
  menu_add(&s_menu, 0x1594);
  if (RB(DS_STRUCT) != 2) { menu_add(&s_menu, 0x1588); menu_add(&s_menu, 0x158c); }
  menu_add(&s_menu, 0x1590);
  menu_add(&s_menu, 0x1598);
  menu_add(&s_menu, 0x159c);
  menu_end(&s_menu, 0);
}

static Menu s_edit_menu;

/* --- state machine ------------------------------------------------------------------------ */
typedef enum {
  M_MENU, M_SEASON, M_SIM, M_SIM_WAIT, M_SIM_END, M_TOURN_WAIT,
  M_STAND_TOURN, M_STAND_SCORE, M_STAND_TABLE, M_RESET1, M_RESET2,
  M_GM_PICK, M_GM_BUY, M_ENTRY, M_GM_MENU, M_GM_EDIT, M_GM_SELL, M_GM_PLAYER, M_NOTICE,
  M_EVENT,
} Mode;

enum { ENTRY_BUY, ENTRY_TEAM, ENTRY_GM, ENTRY_PLAYER };

static Mode         s_mode;
static LeagueResult s_result;
static bool         s_pending;           /* league match requested */
static unsigned     s_idle;              /* ticks since the last key (menu timeouts) */
static int          s_sim_n, s_sim_stage;
static bool         s_sim_esc;
static int          s_saved_cursor;
static const char  *s_notice;
/* text entry 0dfe:3198 */
static int          s_entry_kind, s_entry_max;
static unsigned     s_entry_prompt;
static char         s_entry_buf[16];
/* queued screens */
static int          s_ev_phase, s_ev_step, s_ev_wait;
static Picture      s_victory;
static bool         s_victory_loaded;
static Mode         s_after_events;

static unsigned bios_ticks(unsigned t) { return (unsigned)(((uint64_t)t * 65536u) / (27000u * 8u)); }

static void play_song(const char *mus, bool loop) {   /* 0dfe:85e4 + 0000:cc22 */
  char path[1100];
  data_path(path, sizeof path, mus);
  if (SDL_GetPathInfo(path, NULL) && music_play(path, loop)) return;
  size_t n = strlen(path);
  if (n > 4) { memcpy(path + n - 4, ".PMU", 5); music_play(path, loop); }
}

static void start_events(Mode after);

/* 498e loop top (49b1) */
static void league_loop(void) {
  if (s_nevents) { start_events(M_MENU); return; }
  refresh_next();
  refresh_status();
  build_league_menu();
  s_mode = M_MENU;
  s_idle = 0;
}

/* 498e exit (4a74) */
static void league_exit(LeagueResult r) {
  win_close(W_STATUS);
  win_close(W_NEXT);
  f_0000_d1ee();
  f_0000_ce2c();
  f_0000_d148();
  s_result = r;
}

/* 524c */
static void sim_begin(void) {
  win_open(W_SCORE);
  s_sim_n = 0;
  s_sim_stage = RB(DS_STAGE);
  s_sim_esc = false;
  s_mode = M_SIM;
}
static void sim_close(void) {
  win_close(W_NEXT);
  win_close(W_STATUS);
  win_close(W_SCORE);
  if (RB(DS_GAME) == 0xff) { s_tree = NULL; win_open(W_TOURN); s_mode = M_TOURN_WAIT; }
  else league_loop();
}
static void sim_finish(void) {
  if (s_sim_n) s_mode = M_SIM_END;
  else sim_close();
}
static void sim_check_page(bool stop) {
  if (s_sim_esc) { stop = true; s_sim_esc = false; }
  if (s_sim_n > 7 || (s_sim_n == 7 && !(RB(DS_SB_COUNT) & 1))) { s_mode = M_SIM_WAIT; return; }
  if (stop) sim_finish();
}
static void sim_iter(void) {
  f_0dfe_5102();
  bool stop = false;
  if (RB(DS_SIDE_HUMAN) == 0 || RB(DS_SIDE_HUMAN + 1) == 0 || RB(DS_STAGE) != s_sim_stage) {
    stop = true;
  } else {
    sim_one_game();
    refresh_status();
    refresh_next();
    if (RB(DS_GAME) == 0xff || RB(DS_STAGE) != s_sim_stage) stop = true;
    else s_sim_n++;
  }
  sim_check_page(stop);
}

/* 56ba */
static void stand_score(void) { win_open(W_SCORE); s_mode = M_STAND_SCORE; }
static void stand_begin(void) {
  if ((RB(DS_STRUCT) == 0 && RSB(DS_CHAMP) >= 0) || RB(DS_STRUCT) == 2) {
    s_tree = NULL;
    win_open(W_TOURN);
    s_mode = M_STAND_TOURN;
  } else {
    stand_score();
  }
}

/* 2ef8 */
static void gm_pick_begin(void) {
  table_open(true, false);
  s_mode = M_GM_PICK;
  if (RSW(DS_CURSOR) < 0) WW(DS_CURSOR, 0);
}
static void entry_begin(int kind, unsigned prompt, const char *init, int max) {
  s_entry_kind = kind;
  s_entry_prompt = prompt;
  s_entry_max = max;
  snprintf(s_entry_buf, sizeof s_entry_buf, "%s", init);
  if ((int)strlen(s_entry_buf) > max - 1) s_entry_buf[max - 1] = 0;
  s_mode = M_ENTRY;
}
static void gm_menu_loop(void) {   /* 3018 loop top */
  roster_open(RB(DS_GM_TEAM));
  build_gm_menu();
  s_mode = M_GM_MENU;
  s_idle = 0;
}
static void gm_menu_begin(void) {  /* 2f52.. */
  win_close(W_TABLE);
  gm_menu_loop();
}
static void gm_menu_exit(void) {
  roster_close(1);
  roster_close(0);
  league_loop();
}
static void edit_loop(void) {      /* 3272 loop top */
  roster_open(RB(DS_GM_TEAM));
  s_mode = M_GM_EDIT;
  s_idle = 0;
}
static void player_loop(void) {    /* 342a 3447.. */
  s_picking = true;
  int side = roster_side(s_player_team);
  unsigned r = s_rptr[side];
  if (s_rcur[side] < 0 || s_rcur[side] >= (int)RB(r)) s_rcur[side] = 0;
  s_mode = M_GM_PLAYER;
}
static void player_begin(int team) {
  s_player_team = team;
  roster_open(team);
  player_loop();
}
static void notice(const char *text) { s_notice = text; s_mode = M_NOTICE; }

/* queued screens */
static void start_events(Mode after) {
  s_after_events = after;
  s_mode = M_EVENT;
  s_ev_phase = 0;
}
static void event_done(void) {
  memmove(&s_events[0], &s_events[1], sizeof(Event) * (size_t)(s_nevents - 1));
  s_nevents--;
  s_tree = NULL;
  s_hl_slot = -1;
  win_close(W_TOURN);
  if (s_victory_loaded) { pic_free(&s_victory); s_victory_loaded = false; }
  if (s_nevents) { s_ev_phase = 0; return; }
  if (s_after_events == M_MENU) league_loop();
  else s_mode = s_after_events;
}
static void event_tick(void) {
  Event *e = &s_events[0];
  if (e->kind == EV_VICTORY) {
    if (s_ev_phase == 0) {
      play_song(dstr(0x49d8), true);          /* VICTORY.MUS */
      char path[1100];
      data_path(path, sizeof path, "VICTORY.PMC");
      s_victory_loaded = pic_load(&s_victory, path);
      s_ev_phase = 1;
    }
    return;
  }
  switch (s_ev_phase) {
  case 0:                                     /* 418c: ROUND.MUS, history, wait 0x19 */
    play_song(dstr(0x49ce), true);
    win_open(W_TOURN);
    s_tree = e->pre; s_tree_champ = e->pre_champ;
    s_hl_slot = -1;
    s_ev_wait = 0x19; s_ev_phase = 1; s_ev_step = 0;
    break;
  case 1:                                     /* 42b0(slot): flash 10 x 3 ticks, wait 8 */
  case 3:                                     /* 42b0(dest) */
    if (--s_ev_wait > 0) break;
    if (s_ev_step < 10) {
      s_ev_step++;
      s_hl_slot = s_ev_phase == 1 ? e->slot : e->dest;
      s_hl_on = s_ev_step & 1;
      s_ev_wait = 3;
      break;
    }
    if (s_ev_phase == 1) { s_ev_phase = 2; s_ev_wait = 8; s_hl_slot = -1; }
    else s_ev_phase = 4;                      /* Press RETURN */
    break;
  case 2:
    if (--s_ev_wait > 0) break;
    s_tree = &g_ds[DS_SCHED]; s_tree_champ = RB(DS_CHAMP);
    s_ev_phase = 3; s_ev_step = 0; s_ev_wait = 1;
    break;
  default: break;
  }
}
static void event_key(int key) {
  Event *e = &s_events[0];
  int code = ui_key_code(key, 0);
  if (code == UI_NONE) return;
  if (e->kind == EV_VICTORY) {
    if (s_ev_phase == 1) s_ev_phase = 2;      /* a6f6 answer, then the getkey wait */
    else if (s_ev_phase == 2) event_done();
    return;
  }
  if (s_ev_phase == 4) event_done();
}

/* --- public -------------------------------------------------------------------------------- */
void league_enter(const char *data_dir, bool after_match) {
  snprintf(s_dir, sizeof s_dir, "%s", data_dir);
  if (!after_match) {
    ds_init();
    file_read_at("GPARMS.BIN", 0, 42, DS_GPARMS);
    f_0000_d15e();
    s_nevents = 0;
  }
  memset(s_wz, 0, sizeof s_wz);
  s_zc = 0;
  s_rteam[0] = s_rteam[1] = -1;
  s_picking = false;
  s_result = LEAGUE_RUNNING;
  s_pending = false;
  s_tree = NULL;
  s_hl_slot = -1;
  WB(0x599a, 0);
  WB(DS_LEAGUE_GAME, 1);                    /* 498e */
  WB(DS_O_FILES, 0);
  f_0000_cdec(RB(DS_O_FILES));
  f_0000_d1ce();
  league_loop();
}

bool league_game_pending(void) { return s_pending; }

static const struct { unsigned off, len; } k_keep[] = {
  { 0x08f4, 6 }, { DS_PLAYED, 0xf1 }, { DS_TEAMS_DIRTY, 2 }, { DS_TEAMS, 0x514 },
  { DS_ROSTERS, 2 * ROSTER_SIZE }, { 0xaa8e, 2 }, { 0x9640, 2 }, { DS_LEAGUE_GAME, 1 },
  { DS_O_FILES, 1 }, { DS_CURSOR, 2 }, { DS_SELECTED, 2 }, { DS_GM_TEAM, 1 },
  { 0x08ef, 1 }, { 0x0918, 1 },   /* GPARMS byte the season menu copies DS:0921 into, its dirty flag */
};
static uint8_t s_keep[6 + 0xf1 + 2 + 0x514 + 2 * ROSTER_SIZE + 2 + 2 + 1 + 1 + 2 + 2 + 1 + 1 + 1];

void league_ds_save(void) {
  size_t n = 0;
  for (size_t i = 0; i < sizeof k_keep / sizeof k_keep[0]; i++) {
    memcpy(&s_keep[n], &g_ds[k_keep[i].off], k_keep[i].len);
    n += k_keep[i].len;
  }
}

void league_ds_restore(void) {
  size_t n = 0;
  for (size_t i = 0; i < sizeof k_keep / sizeof k_keep[0]; i++) {
    memcpy(&g_ds[k_keep[i].off], &s_keep[n], k_keep[i].len);
    n += k_keep[i].len;
  }
  s_pending = false;
}

bool league_match_was_league(void) {   /* state_match 01de / 0267: a finished game (DS:599b) */
  return RB(0x599b) && (RB(DS_LEAGUE_GAME) == 1 || RB(DS_LEAGUE_GAME) == 2);
}

void league_match_end(void) {               /* state_match 0275..02c9 */
  f_0000_733a();
  if (RSB(0x9355) > 3) {
    if (RB(DS_SCORE) > RB(DS_SCORE + 1)) WB(DS_SCORE, RB(DS_SCORE) | 0x80);
    if (RB(DS_SCORE + 1) > RB(DS_SCORE)) WB(DS_SCORE + 1, RB(DS_SCORE + 1) | 0x80);
  }
  f_0dfe_5614();
  WB(DS_SCORE, RB(DS_SCORE) & 0x7f);
  WB(DS_SCORE + 1, RB(DS_SCORE + 1) & 0x7f);
  WB(0xbad4, 1);
  f_0dfe_3fb8();
  f_0000_d1ee();
  f_0000_d148();
  WW(0xbaac, 3);
  WB(0xa8d6, 1);
}

static void yes_no(int key, bool *done, bool *yes) {   /* 0dfe:a6f6 */
  int c = ui_key_code(key, 8);
  *done = c != UI_NONE;
  *yes = c == 'Y';
}

/* 1174 team picker; returns the input code when it ends, else 0 */
static int team_picker_key(int key) {
  int code = ui_key_code(key, 0);
  int c = RSW(DS_CURSOR);
  switch (code) {
  case UI_TIMEOUT: case UI_ESC: return code;
  case UI_SELECT: case UI_SPACE: WW(DS_SELECTED, c); return code;
  case UI_LEFT: c -= 10; break;
  case UI_RIGHT: c += 10; break;
  case UI_UP: c -= 1; break;
  case UI_DOWN: c += 1; break;
  default: return 0;
  }
  while (c < 0) c += 0x14;
  while (c >= 0x14) c -= 0x14;
  WW(DS_CURSOR, c);
  return 0;
}

/* strcpy into DS (the entry keeps strings below the field size n) */
static void put_str(unsigned off, const char *s, size_t n) {
  size_t len = strlen(s);
  if (len > n - 1) len = n - 1;
  for (size_t i = 0; i < len; i++) g_ds[(off + i) & 0xffff] = (uint8_t)s[i];
  g_ds[(off + len) & 0xffff] = 0;
}

static void entry_done(int code) {         /* after 3198 */
  bool ok = code == UI_SELECT;
  switch (s_entry_kind) {
  case ENTRY_BUY: {                        /* 2f7a */
    int r = code;
    if (ok) {
      if (s_entry_buf[0]) {
        put_str(team_rec(RB(DS_GM_TEAM)) + T_GM, s_entry_buf, 9);
        WB(DS_TEAMS_DIRTY, 1);
        gm_menu_begin();
        return;
      }
      r = 2;
    }
    if (r == 2) { WW(DS_SELECTED, 0xffff); s_mode = M_GM_PICK; return; }
    win_close(W_TABLE);                    /* 2f66 */
    league_loop();
    return;
  }
  case ENTRY_TEAM:                         /* 330e */
  case ENTRY_GM:                           /* 339c */
    if (ok && s_entry_buf[0]) {
      unsigned t = team_rec(RB(DS_GM_TEAM));
      if (s_entry_kind == ENTRY_TEAM) put_str(t + T_NAME, s_entry_buf, 11);
      else put_str(t + T_GM, s_entry_buf, 9);
      WB(DS_TEAMS_DIRTY, 1);
      roster_close(0);
    }
    edit_loop();
    return;
  case ENTRY_PLAYER:                       /* 342a */
    if (ok && s_entry_buf[0]) {
      int side = roster_side(s_player_team);
      unsigned r = s_rptr[side];
      put_str(prec(r, RB(0xae00)) + 0xb, s_entry_buf, 11);
      WB(r + 2, 1);
    }
    player_loop();
    return;
  }
}

LeagueResult league_key(int key) {
  s_idle = 0;
  int code;
  bool done, yes;
  switch (s_mode) {
  case M_MENU: {
    int r = menu_result(&s_menu, key);
    if (!r) break;
    switch (r) {
    case UI_TIMEOUT: case UI_ESC: league_exit(LEAGUE_TO_MENU); break;
    case 0x80:                             /* 1c34 */
      WB(0x08ef, RB(0x0921));
      build_season_menu();
      s_mode = M_SEASON;
      break;
    case 0x81: f_0dfe_518a(); league_loop(); break;
    case 0x82:                             /* 523a */
      f_0dfe_5102();
      WB(DS_LEAGUE_GAME, 1);
      WW(0xbaac, 1);
      s_pending = true;
      league_exit(LEAGUE_TO_MATCH);
      break;
    case 0x83: sim_begin(); break;
    case 0x84: f_0dfe_42f0(); league_loop(); break;
    case 0x85: win_close(W_STATUS); win_close(W_NEXT); gm_pick_begin(); break;
    case 0x86: stand_begin(); break;
    case 0x87: s_mode = M_RESET1; break;
    default: league_loop(); break;
    }
    break;
  }
  case M_SEASON: {
    int r = menu_result(&s_menu, key);
    if (r >= 0xa0) { opt_cycle(r & 0x7f); WB(0x0918, 1); }
    else if (r == UI_TIMEOUT || r == UI_ESC) { WB(0x0921, RB(0x08ef)); league_loop(); }
    break;
  }
  case M_SIM:
    if ((key & 0xff) == 0x1b) s_sim_esc = true;
    break;
  case M_SIM_WAIT:
    code = ui_key_code(key, 0);
    if (code == UI_NONE) break;
    win_close(W_NEXT);
    win_close(W_STATUS);
    s_sim_n = 0;
    if (code == UI_SELECT) s_mode = M_SIM;
    else sim_finish();
    break;
  case M_SIM_END:
    if (ui_key_code(key, 0) != UI_NONE) sim_close();
    break;
  case M_TOURN_WAIT:
    if (ui_key_code(key, 0) != UI_NONE) { win_close(W_TOURN); league_loop(); }
    break;
  case M_STAND_TOURN:
    if (ui_key_code(key, 0) != UI_NONE) { win_close(W_TOURN); stand_score(); }
    break;
  case M_STAND_SCORE:
    if (ui_key_code(key, 0) == UI_NONE) break;
    win_close(W_SCORE);
    win_close(W_NEXT);
    win_close(W_STATUS);
    s_saved_cursor = RSW(DS_CURSOR);
    WW(DS_CURSOR, 0xffff);
    table_open(false, true);
    s_mode = M_STAND_TABLE;
    break;
  case M_STAND_TABLE:
    if (ui_key_code(key, 0) == UI_NONE) break;
    WW(DS_CURSOR, s_saved_cursor);
    win_close(W_TABLE);
    league_loop();
    break;
  case M_RESET1:
    yes_no(key, &done, &yes);
    if (!done) break;
    if (yes) s_mode = M_RESET2;
    else league_loop();
    break;
  case M_RESET2:                           /* 4bca */
    yes_no(key, &done, &yes);
    if (!done) break;
    if (yes) {
      size_t nt = 0, np = 0;
      uint8_t *t = load_original(dstr(0x4c32), &nt);   /* GTEAMS.AKK */
      uint8_t *p = load_original(dstr(0x4c3e), &np);   /* GPLAYERS.AKK */
      if (t && p) {
        file_write_mem(dstr(0x4c4c), 0, t, nt);        /* GTEAMS.BIN */
        file_write_mem(dstr(0x4c58), 0, p, np);        /* GPLAYERS.BIN */
      } else {
        SDL_Log("league: can't read the original league (GTEAMS/GPLAYERS .AKK/.PAK)");
      }
      SDL_free(t);
      SDL_free(p);
      f_0000_d15e();
      WB(DS_TEAMS_LEAGUE, 0xff);
      f_0000_cdec(RB(DS_O_FILES));
    }
    WB(DS_TEAMS_DIRTY, 0);
    WB(DS_STRUCT, 0);
    WB(DS_STAGE, 0);
    WB(DS_CHAMP, 0xff);
    WB(DS_STAT_DIRTY, 1);
    league_loop();
    break;
  case M_GM_PICK:
    code = team_picker_key(key);
    if (!code) break;
    if (code == UI_SELECT || code == UI_SPACE) {
      WB(DS_GM_TEAM, RB(DS_TABLE_ORDER + RSW(DS_SELECTED)));
      if (RB(team_rec(RB(DS_GM_TEAM)) + T_GM)) { gm_menu_begin(); break; }
      s_mode = M_GM_BUY;
      break;
    }
    win_close(W_TABLE);
    league_loop();
    break;
  case M_GM_BUY:
    yes_no(key, &done, &yes);
    if (!done) break;
    if (yes) entry_begin(ENTRY_BUY, 0x47ee, "", 9);
    else { WW(DS_SELECTED, 0xffff); s_mode = M_GM_PICK; }
    break;
  case M_ENTRY: {                          /* 8db0 */
    code = ui_key_code(key, 1);
    size_t len = strlen(s_entry_buf);
    if (code == UI_BKSP && len) s_entry_buf[--len] = 0;
    if (code >= 0x20 && (int)len < s_entry_max - 1 && !(code == ' ' && len == 0)) {
      s_entry_buf[len++] = (char)code;
      s_entry_buf[len] = 0;
    }
    if (code == UI_SELECT || code == UI_TIMEOUT || code == UI_ESC) {
      while (len && s_entry_buf[len - 1] == ' ') s_entry_buf[--len] = 0;
      entry_done(code);
    }
    break;
  }
  case M_GM_MENU: {
    int r = menu_result(&s_menu, key);
    if (!r) break;
    switch (r) {
    case UI_TIMEOUT: case UI_ESC: gm_menu_exit(); break;
    case 0x80: notice("Make Trade Offer\n\nnot ported yet"); break;   /* 3820 */
    case 0x81: notice("Move Players\n\nnot ported yet"); break;       /* 362e */
    case 0x82: notice("Retire Players\n\nnot ported yet"); break;     /* 353a */
    case 0x83: notice("Coach Functions\n\nnot ported yet"); break;    /* 3d78 */
    case 0x84: menu_open(&s_edit_menu, 0x1378); edit_loop(); break;
    case 0x85: s_mode = M_GM_SELL; break;
    default: gm_menu_loop(); break;
    }
    break;
  }
  case M_GM_EDIT: {
    int r = menu_result(&s_edit_menu, key);
    if (!r) break;
    unsigned t = team_rec(RB(DS_GM_TEAM));
    switch (r) {
    case UI_TIMEOUT: gm_menu_exit(); break;
    case UI_ESC: gm_menu_loop(); break;
    case 0x80: entry_begin(ENTRY_TEAM, 0x4824, dstr(t + T_NAME), 0xb); break;
    case 0x81: entry_begin(ENTRY_GM, 0x483a, dstr(t + T_GM), 9); break;
    case 0x82: player_begin(RB(DS_GM_TEAM)); break;
    case 0x83: player_begin(RB(DS_GM_TEAM) + 0x14); break;
    default: edit_loop(); break;
    }
    break;
  }
  case M_GM_SELL:                          /* 3236 */
    yes_no(key, &done, &yes);
    if (!done) break;
    if (yes) {
      WB(team_rec(RB(DS_GM_TEAM)) + T_GM, 0);
      WB(DS_TEAMS_DIRTY, 1);
      gm_menu_exit();
    } else {
      gm_menu_loop();
    }
    break;
  case M_GM_PLAYER: {                      /* 285e, edit mode (a8b2 = 0, bab1 = 1) */
    int side = roster_side(s_player_team);
    unsigned r = s_rptr[side];
    int n = RB(r);
    code = ui_key_code(key, 0);
    int c = s_rcur[side];
    bool end = false;
    switch (code) {
    case UI_TIMEOUT: case UI_ESC: end = true; break;
    case UI_SELECT: case UI_SPACE: WB(0xae00, c); end = true; break;
    case UI_UP: case UI_LEFT: c--; break;
    case UI_DOWN: case UI_RIGHT: c++; break;
    case 'C': case 'c': break;             /* player card (2a12/2c70): not ported */
    default: break;
    }
    if (c < 0) c = n - 1;
    if (c >= n) c = 0;
    s_rcur[side] = c;
    if (!end) break;
    s_picking = false;
    if (code == UI_TIMEOUT || code == UI_ESC) { edit_loop(); break; }
    entry_begin(ENTRY_PLAYER, 0x4864, dstr(prec(r, RB(0xae00)) + 0xb), 0xb);
    break;
  }
  case M_NOTICE:
    if (ui_key_code(key, 0) != UI_NONE) gm_menu_loop();
    break;
  case M_EVENT:
    event_key(key);
    break;
  }
  LeagueResult res = s_result;
  s_result = LEAGUE_RUNNING;
  return res;
}

LeagueResult league_tick(void) {
  s_idle++;
  switch (s_mode) {
  case M_MENU: case M_SEASON: case M_GM_MENU: case M_GM_EDIT:
    if (bios_ticks(s_idle) < 0x1554) break;   /* menu_run timeout (DS:5cac): result 1 */
    s_idle = 0;
    if (s_mode == M_MENU) {
      league_exit(LEAGUE_TO_MENU);
      s_result = LEAGUE_RUNNING;
      return LEAGUE_TO_MENU;
    }
    if (s_mode == M_SEASON) { WB(0x0921, RB(0x08ef)); league_loop(); }
    else gm_menu_exit();
    break;
  case M_SIM:
    sim_iter();
    break;
  case M_EVENT:
    event_tick();
    break;
  default: break;
  }
  return LEAGUE_RUNNING;
}

void league_draw(void) {
  if (s_mode == M_EVENT && s_nevents && s_events[0].kind == EV_VICTORY) {
    if (s_victory_loaded) {
      pic_apply_palette(&s_victory);
      vid_clear(0);
      pic_blit(&s_victory, 0, VID_ORIGIN_X(), 320);
    }
    if (s_ev_phase <= 1) {
      unsigned t = team_rec_s(RB(DS_CHAMP));
      char buf[200];
      snprintf(buf, sizeof buf, dstr(0x49f4), dstr(t + T_GM), dstr(t + T_NAME));
      ui_prompt(0xa0, 0xbc, buf);
    }
    return;
  }
  draw_windows();
  switch (s_mode) {
  case M_EVENT: if (s_ev_phase == 4) press_return(); break;
  case M_MENU: menu_draw(&s_menu, dstr(0x4b22)); break;
  case M_SEASON: menu_draw(&s_menu, dstr(0x4448)); break;
  case M_SIM_WAIT: case M_SIM_END: case M_TOURN_WAIT: case M_STAND_TOURN: case M_STAND_SCORE:
    press_return();
    break;
  case M_STAND_TABLE:                      /* colours: as left by the last table row */
    w_select(0, 0x18, 0x140);
    w_cursor(-2, 8);
    t_puts_c(dstr(RB(DS_STRUCT) == 1 ? 0x4d8a : 0x4d9c));
    press_return();
    break;
  case M_RESET1: ui_prompt(160, 100, dstr(0x4b7a)); break;
  case M_RESET2: ui_prompt(160, 100, dstr(0x4bc4)); break;
  case M_GM_PICK: ui_prompt(0xa0, 0x20, dstr(0x4790)); break;
  case M_GM_BUY: ui_prompt(160, 100, dstr(0x47aa)); break;
  case M_GM_SELL: ui_prompt(160, 100, dstr(0x4806)); break;
  case M_GM_MENU: menu_draw(&s_menu, dstr(0x4802)); break;
  case M_GM_EDIT: menu_draw(&s_edit_menu, dstr(0x481e)); break;
  case M_GM_PLAYER:
    ui_prompt(roster_side(s_player_team) == 0 ? 0xf0 : 0x50, 0x60, dstr(0x484e));
    break;
  case M_NOTICE: ui_prompt(160, 100, s_notice); break;
  case M_ENTRY: {                          /* 3198 */
    ui_window(0x30, 0x44, 0xc8, 0x40, 0, 3, true);
    t_color(3, 0);
    t_cursor(0x40, 0x54);
    t_puts(dstr(s_entry_prompt));
    outline(0x40 - 3, 0x64 - 3, 0x40 + s_entry_max * 8 + 2, 0x64 + 0xa, 3);   /* 8d64 */
    t_cursor(0x40, 0x64);
    t_puts(s_entry_buf);
    t_color(3, 3);                         /* 8e8a cursor block */
    t_putc(' ');
    break;
  }
  default: break;
  }
}
