/* animtest: tile animations in the game. On every tick each animation of the map's two tilesets shows the frame its
 * counter says (checked for 2000 ticks); a secondary tileset with anim_sync starts at the primary counter.
 * usage: animtest PACK map_dir [GROUP.NUM [a.png b.png]]   (default: the first map, 3.0 in FireRed: Pallet Town) */
#include "../src/game.h"
#include "../src/png.h"
#include "../src/view.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ok = 1;
#define CHECK(c) do { if (!(c)) { ok = 0; fprintf(stderr, "check failed: %s\n", #c); } } while (0)

static int frame_ok(const Tileset *t, const TileAnim *a, unsigned f)
{
    return f < a->nframes && !memcmp(t->pix + (size_t)a->tile * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)a->ntiles * 64);
}

static void shot(Game *g, const char *path)
{
    static uint32_t fb[VIEW_MAX_W * VIEW_MAX_H];
    game_render(g, fb);
    png_write_rgba(path, (const uint8_t *)fb, (uint32_t)view_w, (uint32_t)view_h);
}

int main(int argc, char **argv)
{
    static World w; static Game g;
    Rom rom; const char *err = "";
    int i, s, group = 3, num = 0, total = 0, bad = 0;
    if (argc < 3) { fprintf(stderr, "usage: animtest PACK map_dir [GROUP.NUM [a.png b.png]]\n"); return 2; }
    if (argc > 3 && sscanf(argv[3], "%d.%d", &group, &num) != 2) { fprintf(stderr, "map: GROUP.NUM\n"); return 2; }
    if (tool_world(&w, &rom, argv[1], argv[2], &err) || game_init(&g, &w, group, num, 0, 0, &err)) { fprintf(stderr, "%s\n", err); return 1; }
    total = g.map.pri.nanim + g.map.sec.nanim;
    CHECK(total > 0);
    g.tile_anim[0] = 77;                                       /* the primary counter somewhere; a sync tileset follows */
    game_update(&g, 0);
    CHECK(g.map.pri.anim_applied || !g.map.pri.nanim);
    if (g.map.sec.nanim) CHECK(g.tile_anim[1] == (g.map.sec.anim_sync ? g.tile_anim[0] : 0u));
    for (i = 0; i < 2000 && bad < 5; i++) {
        game_update(&g, 0);
        if (argc > 5 && i == 1000) shot(&g, argv[4]);
        if (argc > 5 && i == 1016) shot(&g, argv[5]);
        for (s = 0; s < 2; s++) {
            const Tileset *t = s ? &g.map.sec : &g.map.pri;
            unsigned c = g.tile_anim[s];
            int k;
            for (k = 0; k < t->nanim; k++) {
                const TileAnim *a = &t->anim[k];
                if (c % a->every != a->phase) continue;
                if (!frame_ok(t, a, a->seq[(c / a->every) % a->nseq])) { bad++; ok = 0; fprintf(stderr, "%s: wrong frame at tick %u\n", a->name, c); }
            }
        }
    }
    printf("animtest: %s (map %d.%d: %d + %d animations%s)\n", ok ? "OK" : "FAILED", group, num, g.map.pri.nanim, g.map.sec.nanim,
           g.map.sec.anim_sync ? ", secondary in step with the primary" : "");
    return ok ? 0 : 1;
}
