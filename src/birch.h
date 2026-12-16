/* Hoenn new game scene: Prof. Birch's speech (gender, name) as in Ruby/Sapphire. */
#ifndef EMBER_BIRCH_H
#define EMBER_BIRCH_H
#include "game.h"
void birch_start(Game *g);
int  birch_update(Game *g, unsigned pressed, unsigned held);  /* 0 when finished: the truck ride starts */
void birch_render(Game *g, uint32_t *fb, int w, int h, int stride);
void birch_end(void);
int  birch_menu(void);                                        /* the open menu (tests): 1 gender, 4 Divers figure */
#endif
