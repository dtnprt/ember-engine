/* Stress test: wild, trainer (single and double), Safari, ghost and tutorial battles with random Pokémon,
 * driven by random button presses. */
#include "../src/game.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    Rom rom; const char *err; static World w; static Game g; static uint32_t fb[SCREEN_W * SCREEN_H];
    int n, ended = 0, stuck = 0, outc[6] = { 0 }, dbl = 0, total = argc > 3 ? atoi(argv[3]) : 300;
    if (argc < 3) { fprintf(stderr, "usage: battletest PACK|ROM map_dir [battles]\n"); return 2; }
    if (tool_world(&w, &rom, argv[1], argv[2], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    srand(7);
    for (n = 0; n < total; n++) {
        int frames = 0, sp = 1 + rand() % 411, lv = 2 + rand() % 60, k, np = 1 + rand() % 4;
        if (game_init(&g, &w, 3, 0, 0, 0, &err)) return 1;
        for (k = 0; k < np; k++) {
            game_give_mon(&g, (unsigned)(1 + rand() % 386), 5 + rand() % 60);
            if (rand() % 3 == 0) g.save.party[k].item = (uint16_t)(133 + rand() % 243);
        }
        bag_add(&g, 4, 20); bag_add(&g, 13, 5); bag_add(&g, 22, 3); bag_add(&g, 75, 2);
        g.save.money = 5000;
        switch (n % 8) {
        case 0: case 2: battle_start_trainer(&g, (unsigned)(1 + rand() % 742), 0, 0); break;
        case 4: {                                          /* a double battle */
            int t;
            if (g.save.nparty < 2) game_give_mon(&g, (unsigned)(1 + rand() % 251), 30);
            for (t = 0; t < 2000; t++) { battle_start_trainer(&g, (unsigned)(1 + rand() % 742), 0, 0); if (g.bt.dbl) break; g.bt.active = 0; }
            break; }
        case 5: g.battle_kind = BK_SAFARI; g.save.safari_balls = 30; battle_start_wild(&g, (unsigned)sp, lv); break;
        case 6: g.battle_kind = (rand() & 1) ? BK_GHOST : BK_GHOST_SEEN; battle_start_wild(&g, 105, 30); break;
        case 7: if (rand() % 4 == 0) { g.battle_kind = BK_OLD_MAN; battle_start_wild(&g, 13, 5); } else { g.battle_kind = BK_LEGENDARY; battle_start_wild(&g, (unsigned)sp, lv); } break;
        default: battle_start_wild(&g, (unsigned)sp, lv); break;
        }
        dbl += g.bt.dbl;
        while (g.bt.active && frames < 400000) {
            unsigned b = 0;
            if (frames % 3 == 0) b |= BTN_A;
            if (rand() % 7 == 0) b |= (unsigned)(1 << (rand() % 4));
            if (rand() % 23 == 0) b |= BTN_B;
            game_update(&g, b);
            if (frames % 50 == 0) game_render(&g, fb);
            frames++;
        }
        if (g.bt.active) {
            stuck++;
            fprintf(stderr, "stuck #%d phase %d cur_ev %d nev %d msg %d ui %d dbl %d cur_b %d hp %d/%d/%d/%d\n", n, g.bt.phase, g.bt.cur_ev, g.bt.nev,
                    g.msg.state, g.ui.mode, g.bt.dbl, g.bt.cur_b, g.bt.hp[0], g.bt.hp[1], g.bt.hp[2], g.bt.hp[3]);
        } else { ended++; if (g.bt.outcome >= 0 && g.bt.outcome < 6) outc[g.bt.outcome]++; }
        game_free(&g);
    }
    printf("battles: %d ended, %d stuck, %d doubles (won %d, lost %d, ran %d, caught %d, foe fled %d)\n", ended, stuck, dbl,
           outc[0], outc[1], outc[2], outc[3], outc[4]);
    return stuck != 0;
}
