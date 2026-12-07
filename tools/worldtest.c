/* worldtest: load every map of a game pack, render it and random-walk for a while (use with ASan/UBSan).
 * usage: worldtest PACK|ROM map_dir [frames_per_map] */
#include "../src/game.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    static World w; static Game g;
    int frames = argc > 3 ? atoi(argv[3]) : 600, grp, n, maps = 0, fail = 0, warps = 0;
    static uint32_t fb[SCREEN_W * SCREEN_H];
    unsigned seed = 1;
    if (argc < 3) return 2;
    if (tool_world(&w, &rom, argv[1], argv[2], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    for (grp = 0; grp < 64; grp++) {
        for (n = 0; n < 256; n++) {
            Map probe; int f;
            if (!pack_map_id(w.pack, grp, n)) continue;
            if (map_load(&w, grp, n, &probe)) { if (!fail++) fprintf(stderr, "map %d.%d does not load\n", grp, n); continue; }
            map_free(&probe);
            maps++;
            if (game_init(&g, &w, grp, n, 0, 0, &err)) { if (!fail++) fprintf(stderr, "map %d.%d: %s\n", grp, n, err); continue; }
            g.x = g.map.w / 2; g.y = g.map.h / 2;
            for (f = 0; f < frames; f++) {
                unsigned b = 0;
                int before = g.map.num * 100 + g.map.group;
                seed = seed * 1103515245u + 12345u;
                if ((seed >> 16) % 8 == 0) b = 1u << ((seed >> 8) % 4);
                else if (f % 40 > 0) b = 0;
                if ((seed >> 4) & 1) b |= BTN_B;
                if (((seed >> 12) & 7) == 0) b |= BTN_A;
                game_update(&g, b ? b : (1u << ((f / 40) % 4)));
                if (g.map.num * 100 + g.map.group != before) warps++;
                if (f % 50 == 0) game_render(&g, fb);
            }
            game_render(&g, fb);
            game_free(&g);
        }
    }
    printf("maps loaded+walked: %d, failed init: %d, map transitions during walks: %d\n", maps, fail, warps);
    return fail ? 1 : 0;
}
