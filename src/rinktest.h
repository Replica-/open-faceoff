#pragma once
#include <stdbool.h>

/* Placeholder for the match (original state 1): a skater chasing the puck on
 * MAINRINK. Used as the attract-mode demo until the real match is ported. */
bool rinktest_init(const char *data_dir);
void rinktest_shutdown(void);
void rinktest_tick(void);
void rinktest_render(double alpha);
