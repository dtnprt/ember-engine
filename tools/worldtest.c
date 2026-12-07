/* worldtest: load every map of a ROM, render it and random-walk for a while (use with ASan/UBSan).
 * usage: worldtest rom map_file [frames_per_map] */
#include "../src/game.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *sym; World w; Game g;
    int frames = argc > 3 ? atoi(argv[3]) : 600, grp, n, ngroups, maps = 0, fail = 0, warps = 0;
    static uint32_t fb[SCREEN_W * SCREEN_H];
    uint32_t starts[64], i;
    unsigned seed = 1;
    if (argc < 3) return 2;
    if (rom_load(&rom, argv[1], &err) || !rom.profile) return 1;
    sym = symmap_open(argv[2], &rom);
    if (!sym || world_init(&w, &rom, sym, &err)) { fprintf(stderr, "%s\n", err); return 1; }
    for (ngroups = 0; ngroups < 64; ngroups++) {          /* the group arrays lie before gMapGroups */
        uint32_t p = rom_u32(&rom, w.map_groups + ngroups * 4);
        if ((p >> 24) != 8 || (p & 0xFFFFFF) >= w.map_groups) break;
        starts[ngroups] = p & 0xFFFFFF;
    }
    for (grp = 0; grp < ngroups; grp++) {
        uint32_t end = w.map_groups;
        for (i = 0; i < ngroups; i++) if (starts[i] > starts[grp] && starts[i] < end) end = starts[i];
        for (n = 0; starts[grp] + (uint32_t)n * 4 < end; n++) {
            Map probe; int f;
            if (map_load(&w, grp, n, &probe)) break;                 /* end of group / invalid */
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
    symmap_free(sym); rom_free(&rom);
    return fail ? 1 : 0;
}
