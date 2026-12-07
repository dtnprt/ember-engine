/* Prints the battle texts of a few battles (wild, trainer, double, Safari) played with the first move,
 * to check the ROM strings, placeholders and the event order by eye. */
#include "../src/game.h"
#include "../src/gen3text.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    Rom rom; const char *err; static World w; static Game g;
    int n, total = argc > 3 ? atoi(argv[3]) : 4, seen = -1;
    if (argc < 3) { fprintf(stderr, "usage: battledump PACK|ROM map_dir [battles] [seed]\n"); return 2; }
    if (tool_world(&w, &rom, argv[1], argv[2], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    srand(argc > 4 ? atoi(argv[4]) : 3);
    for (n = 0; n < total; n++) {
        int frames = 0, k;
        if (game_init(&g, &w, 3, 0, 0, 0, &err)) return 1;
        for (k = 0; k < 3; k++) { unsigned sp; do sp = (unsigned)(1 + rand() % 411); while (sp > 251 && sp < 277); game_give_mon(&g, sp, 20 + rand() % 30); }
        switch (n % 4) {
        case 0: battle_start_wild(&g, (unsigned)(1 + rand() % 251), 10 + rand() % 30); break;
        case 1: battle_start_trainer(&g, (unsigned)(1 + rand() % 742), 0, 0); break;
        case 2: { int t; for (t = 1; t < 742; t++) { unsigned id = (unsigned)(1 + (rand() % 742)); battle_start_trainer(&g, id, 0, 0); if (g.bt.dbl) break; g.bt.active = 0; } break; }
        default: g.battle_kind = BK_SAFARI; g.save.safari_balls = 30; battle_start_wild(&g, (unsigned)(1 + rand() % 251), 25); break;
        }
        printf("=== battle %d (%s%s)\n", n, g.bt.trainer ? "trainer" : "wild", g.bt.dbl ? ", double" : "");
        seen = -1;
        while (g.bt.active && frames < 200000) {
            unsigned b = frames % 3 == 0 ? BTN_A : 0;
            if (frames % 3 == 0 && rand() % 4 == 0) b = (unsigned)(1 << (rand() % 4));
            if (g.bt.phase == BP_EVENTS && g.bt.cur_ev >= 0 && g.bt.cur_ev != seen && g.bt.cur_ev < g.bt.nev) {
                char out[400];
                BtEvent *e = &g.bt.ev[g.bt.cur_ev];
                seen = g.bt.cur_ev;
                if (e->text[0] != 0xFF) {
                    gen3_decode(e->text, sizeof e->text, out, sizeof out);
                    printf("  %s   [hp %d/%d %d/%d]\n", out, e->hp[0], e->hp[1], e->hp[2], e->hp[3]);
                }
            }
            if (g.bt.phase != BP_EVENTS) seen = -1;
            game_update(&g, b);
            frames++;
        }
        printf("  -> outcome %d\n", g.bt.outcome);
        game_free(&g);
    }
    return 0;
}
