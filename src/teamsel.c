#include "teamsel.h"

#include <SDL3/SDL.h>
#include <string.h>

#include "exe.h"
#include "font.h"
#include "lzhuf.h"
#include "ui.h"
#include "video.h"

/* GTEAMS.BIN: 20 records of 0x41 bytes (loaded at DS:ae0a). */
#define REC_W     0x0f
#define REC_L     0x10
#define REC_T     0x11
#define REC_NAME  0x2d

#define STR_CONF     0x40c2  /* "WESTERN CONFERENCE    EASTERN CONFERENCE" */
#define STR_DIVISION 0x40ea  /* "Division %d" */
#define STR_TEAM     0x40f6  /* "TEAM" */
#define STR_WLT      0x4100  /* "W  L  T" */
#define STR_SEL_P2   0x3e80  /* "Select Player 2 team:" */
#define STR_SEL_P1   0x3e96  /* "Select Player 1 team:" */

#define WIN_Y 24             /* 8852(0, 24, 320, 176) filled with colour 1 */

static uint8_t s_teams[NUM_TEAMS * TEAM_REC_SIZE];
static int s_cursor;         /* DS:b322 */
static int s_selected;       /* DS:ba5c, -1 = none */
static int s_player;         /* si in 0dfe:0a1e */
static int s_pick[2];        /* DS:8f8 */

bool teams_load(const char *data_dir) {
  char path[1100];
  SDL_snprintf(path, sizeof path, "%sGTEAMS.BIN", data_dir);
  size_t n = 0;
  uint8_t *d = file_read_all(path, &n);
  if (!d || n < sizeof s_teams) { SDL_Log("teams: can't read %s", path); SDL_free(d); return false; }
  memcpy(s_teams, d, sizeof s_teams);
  SDL_free(d);
  for (int i = 0; i < NUM_TEAMS; i++) s_teams[i * TEAM_REC_SIZE + REC_NAME + 11] = 0; /* "%-11s" field */
  return true;
}

const char *team_name(int t) { return (const char *)&s_teams[t * TEAM_REC_SIZE + REC_NAME]; }
int teamsel_team(int p) { return s_pick[p]; }

void teamsel_start(void) {
  s_cursor = 0;
  s_selected = -1;
  s_player = 0;
  s_pick[0] = s_pick[1] = -1;
}

/* 0dfe:1174 + the loop in 0dfe:0a1e. */
TeamSelResult teamsel_key(int key) {
  int code = ui_key_code(key, 0);
  switch (code) {
  case UI_TIMEOUT: return TEAMSEL_TIMEOUT;
  case UI_ESC:
    if (s_player == 0) return TEAMSEL_CANCEL;
    s_player = 0;           /* 0dfe:0aa7: back to player 1 */
    s_selected = -1;
    return TEAMSEL_RUNNING;
  case UI_SELECT: case UI_SPACE: {
    s_selected = s_cursor;
    int team = s_cursor;     /* DS:badc[i] = i for exhibitions */
    if (s_player == 1 && team == s_pick[0]) { s_player = 0; s_selected = -1; return TEAMSEL_RUNNING; }
    s_pick[s_player++] = team;
    return s_player >= 2 ? TEAMSEL_DONE : TEAMSEL_RUNNING;
  }
  case UI_LEFT: s_cursor -= 10; break;
  case UI_RIGHT: s_cursor += 10; break;
  case UI_UP: s_cursor -= 1; break;
  case UI_DOWN: s_cursor += 1; break;
  default: return TEAMSEL_RUNNING;
  }
  while (s_cursor < 0) s_cursor += NUM_TEAMS;
  while (s_cursor >= NUM_TEAMS) s_cursor -= NUM_TEAMS;
  return TEAMSEL_RUNNING;
}

static void text_at(int x, int y, const char *s) { font_draw_text(VID_ORIGIN_X() + x, WIN_Y + y, s, -1); }

/* 0dfe:1038 */
static void draw_team_row(int i) {
  int bg = i == s_selected ? (i == s_cursor ? 0x0d : 5) : (i == s_cursor ? 0 : 2);
  font_set_color(3, bg);
  int x = 0, y = i * 8;
  if (i >= 10) { y -= 0x50; x += 0xa8; }
  if (y >= 0x28) y += 0x18;
  y += 0x40;
  char buf[48];
  SDL_snprintf(buf, sizeof buf, "%-11s", team_name(i));
  text_at(x, y, buf);
  const uint8_t *r = &s_teams[i * TEAM_REC_SIZE];
  SDL_snprintf(buf, sizeof buf, "%2d%3d%3d", r[REC_W], r[REC_L], r[REC_T]);
  text_at(x + 0x58, y, buf);
}

void teamsel_draw(void) {
  vid_fill_rect(VID_ORIGIN_X(), WIN_Y, 320, 176, 1);          /* 8b2a with colour 1 */
  font_set_color(3, 1);
  text_at(8, 0x20, exe_ds_str(STR_CONF));
  for (int conf = 0; conf < 2; conf++) {
    int x = conf ? 0xa8 : 0;
    for (int div = 0; div < 2; div++) {
      int y = 0x30 + div * 0x40;
      char buf[32];
      SDL_snprintf(buf, sizeof buf, exe_ds_str(STR_DIVISION), div + 1);
      font_set_color(3, 1);
      text_at(x + 0x20, y, buf);
      text_at(x, y + 8, exe_ds_str(STR_TEAM));
      text_at(x + 0x60, y + 8, exe_ds_str(STR_WLT));
    }
  }
  for (int i = 0; i < NUM_TEAMS; i++) draw_team_row(i);
  ui_prompt(0xa0, 0x20, exe_ds_str(s_player ? STR_SEL_P2 : STR_SEL_P1));
}
