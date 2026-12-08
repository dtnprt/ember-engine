/* animtest: tile animations in the game. Pallet Town's water and flowers change on the GBA's ticks and show the
 * pack's frames; a new map keeps the primary counter. usage: animtest PACK map_dir [a.png b.png] */
#include "../src/game.h"
#include "../src/png.h"
#include "../src/view.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { ok = 0; fprintf(stderr, "check failed: %s\n", #c); } } while (0)

static const TileAnim *find(const Tileset *t, const char *name)
{
    int i;
    for (i = 0; i < t->nanim; i++) if (!strcmp(t->anim[i].name, name)) return &t->anim[i];
    return NULL;
}

/* the frame the tiles of a show, -1 if none */
static int shown(const Tileset *t, const TileAnim *a)
{
    int f;
    for (f = 0; f < a->nframes; f++) if (!memcmp(t->pix + (size_t)a->tile * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)a->ntiles * 64)) return f;
    return -1;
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
    const TileAnim *water, *flower;
    int ok = 1, i, f0;
    if (argc < 3) { fprintf(stderr, "usage: animtest PACK map_dir [a.png b.png]\n"); return 2; }
    if (tool_world(&w, &rom, argv[1], argv[2], &err) || game_init(&g, &w, 3, 0, 0, 0, &err)) { fprintf(stderr, "%s\n", err); return 1; }
    water = find(&g.map.pri, "water"); flower = find(&g.map.pri, "flower");
    CHECK(water && flower && water->nframes == 8 && water->ntiles == 48 && flower->nseq == 5);
    if (!ok) return 1;
    g.x = 12; g.y = 16;                                        /* by the sea */
    game_update(&g, 0);
    CHECK(g.map.pri.anim_applied && shown(&g.map.pri, water) >= 0 && shown(&g.map.pri, flower) >= 0);
    for (i = 0; i < 2000; i++) {                               /* each tick: the frame the counter says */
        unsigned c;
        game_update(&g, 0);
        c = g.tile_anim[0];
        if (c % 16 == 1 && shown(&g.map.pri, water) != water->seq[(c / 16) % water->nseq]) { CHECK(!"water frame"); break; }
        if (c % 16 == 2 && shown(&g.map.pri, flower) != flower->seq[(c / 16) % flower->nseq]) { CHECK(!"flower frame"); break; }
    }
    f0 = shown(&g.map.pri, water);
    if (argc > 4) shot(&g, argv[3]);
    for (i = 0; i < 16; i++) game_update(&g, 0);
    CHECK(shown(&g.map.pri, water) == (f0 + 1) % 8);
    if (argc > 4) shot(&g, argv[4]);
    printf("animtest: %s (%d animations in %s)\n", ok ? "OK" : "FAILED", g.map.pri.nanim, "the primary tileset");
    return ok ? 0 : 1;
}
