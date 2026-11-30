#pragma once
#include <stdbool.h>

/* The title sequence (original state 0, FACEOFF.EXE 0dfe:0008):
 * PRESENT picture, FACE picture, the FACE OFF logo flying in, credits roll.
 * Any key skips to the menu; Esc asks to quit; running to the end starts the demo. */

typedef enum { INTRO_RUNNING, INTRO_TO_MENU, INTRO_TO_DEMO, INTRO_TO_QUIT } IntroResult;

bool        intro_start(const char *data_dir);
void        intro_stop(void);
void        intro_key(int ascii);          /* any key; 27 = Esc */
IntroResult intro_tick(void);              /* one 60 Hz game tick */
void        intro_render(double alpha);
