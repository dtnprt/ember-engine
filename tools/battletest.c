/* Stress test: wild and trainer battles with random Pokémon, driven by random button presses. */
#include "../src/game.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv)
{
    Rom rom; const char *err; SymMap *sym; World w; static Game g; static uint32_t fb[SCREEN_W * SCREEN_H];
    int n, ended = 0, stuck = 0, wins = 0, losses = 0, total = argc > 3 ? atoi(argv[3]) : 300;
    if (argc < 3 || rom_load(&rom, argv[1], &err) || !rom.profile) return 1;
    sym = symmap_load(argv[2]);
    if (!sym || world_init(&w, &rom, sym, &err)) return 1;
    srand(7);
    for (n = 0; n < total; n++) {
        int frames = 0, sp = 1 + rand() % 411, lv = 2 + rand() % 60;
        if (game_init(&g, &w, 3, 0, 0, 0, &err)) return 1;
        game_give_mon(&g, (unsigned)(1 + rand() % 251), 5 + rand() % 40);
        if (n & 1) battle_start_wild(&g, (unsigned)sp, lv); else battle_start_trainer(&g, (unsigned)(1 + rand() % 700), 0, 0);
        while (g.bt.active && frames < 40000) {
            unsigned b = 0;
            if (frames % 3 == 0) b |= BTN_A;
            if (rand() % 7 == 0) b |= (unsigned)(1 << (rand() % 4));
            game_update(&g, b);
            if (frames % 50 == 0) game_render(&g, fb);
            frames++;
        }
        if (g.bt.active) stuck++; else { ended++; if (g.bt.outcome == 0) wins++; else if (g.bt.outcome == 1) losses++; }
        game_free(&g);
    }
    printf("battles: %d ended, %d stuck (wins %d, losses %d)\n", ended, stuck, wins, losses);
    return stuck != 0;
}
