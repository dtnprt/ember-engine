/* Title screen (after the intro). */
#ifndef EMBER_TITLE_H
#define EMBER_TITLE_H
#include "game.h"
void title_start(Game *g);
int  title_update(Game *g, unsigned pressed, unsigned held);   /* 0 running, 1 to the main menu, 2 restart the intro */
void title_render(Game *g, uint32_t *fb, int w, int h, int stride);
void title_end(void);
#endif
