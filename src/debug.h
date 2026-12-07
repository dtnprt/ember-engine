/* Developer tools in the game (src/debug.c): F3 info panel and field view, F4 menu, Tab fast forward. */
#ifndef DEBUG_H
#define DEBUG_H
#include "game.h"

enum { DK_UP = 1, DK_DOWN, DK_LEFT, DK_RIGHT, DK_ENTER, DK_BACK, DK_ESC };

int  debug_menu_open(void);
void debug_toggle_menu(Game *g);
void debug_key(Game *g, int key);                  /* DK_*, while the menu is open */
void debug_text(Game *g, const char *s);           /* typed text (filters, numbers) */
void debug_draw_field(const Game *g, uint32_t *fb, int camx, int camy);   /* game.c, when g->dbg_view */
void debug_draw(const Game *g, uint32_t *buf, int w, int h, int fps, int fast);   /* over the window */
#endif
