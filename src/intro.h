/* Boot sequence: copyright, Game Freak logo, intro movie. */
#ifndef EMBER_INTRO_H
#define EMBER_INTRO_H
#include "game.h"
void intro_start(Game *g);
int  intro_update(Game *g, unsigned pressed);     /* 0 when finished (or skipped) */
void intro_render(Game *g, uint32_t *fb, int w, int h, int stride);
void intro_end(void);
#endif
