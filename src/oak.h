/* New game scene: controls guide, Pikachu introduction and Prof. Oak's speech (gender, names). */
#ifndef EMBER_OAK_H
#define EMBER_OAK_H
#include "game.h"
void oak_start(Game *g);
int  oak_update(Game *g, unsigned pressed, unsigned held);  /* 0 when finished: the game starts */
void oak_render(Game *g, uint32_t *fb, int w, int h, int stride);
void oak_end(void);
int  oak_menu(void);                                        /* the open menu (tests): 1 gender, 4 Divers figure */
#endif
