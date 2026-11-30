#pragma once
#include <stdbool.h>

/* Exhibition team selection (FACEOFF.EXE 0dfe:0a1e): the league table screen
 * (0dfe:0e76), "Select Player N team:", the cursor picker (0dfe:1174). */

typedef enum { TEAMSEL_RUNNING, TEAMSEL_DONE, TEAMSEL_CANCEL, TEAMSEL_TIMEOUT } TeamSelResult;

#define NUM_TEAMS 20
#define TEAM_REC_SIZE 0x41

bool          teams_load(const char *data_dir);   /* GTEAMS.BIN */
const char   *team_name(int team);
void          teamsel_start(void);
TeamSelResult teamsel_key(int key);
void          teamsel_draw(void);
int           teamsel_team(int player);           /* DS:8f8[player] */
