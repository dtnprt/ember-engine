/* scenecheck: plays the intro, the title screen and Oak's speech headless and prints one hash per frame, so the
 * cut scenes from a game pack can be compared with the ROM's frame by frame.
 *   scenecheck ROM MAPDIR [--pack PACK] [frames per scene] */
#include "../src/game.h"
#include "../src/pack.h"
#include "toolboot.h"
#include "../src/mod.h"
#include "../src/intro.h"
#include "../src/title.h"
#include "../src/oak.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FW 240
#define FH 160
static uint32_t fb[FW * FH];

static uint64_t hash(void)
{
    uint64_t h = 1469598103934665603ull;
    int i;
    for (i = 0; i < FW * FH; i++) { h ^= fb[i]; h *= 1099511628211ull; }
    return h;
}

int main(int argc, char **argv)
{
    static World W; static Game g;
    Rom rom; const char *err;
    const char *pack_dir = NULL;
    int frames = 600, i, f;
    for (i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--pack") && i + 1 < argc) pack_dir = argv[++i];
        else frames = atoi(argv[i]);
    }
    if (argc < 3) { fprintf(stderr, "usage: scenecheck PACK|ROM MAPDIR [--pack PACK] [frames]\n"); return 2; }
    if (tool_world(&W, &rom, pack_dir ? pack_dir : argv[1], argv[2], &err)) { fprintf(stderr, "%s\n", err); return 2; }
    srand(1);
    if (game_init(&g, &W, 4, 1, 6, 6, &err)) { fprintf(stderr, "%s\n", err); return 2; }
    intro_start(&g);
    for (f = 0; f < frames && intro_update(&g, 0); f++) { intro_render(&g, fb, FW, FH, FW); printf("intro %d %016llx\n", f, (unsigned long long)hash()); }
    intro_end();
    title_start(&g);
    for (f = 0; f < frames; f++) { if (title_update(&g, 0, 0)) break; title_render(&g, fb, FW, FH, FW); printf("title %d %016llx\n", f, (unsigned long long)hash()); }
    title_end();
    oak_start(&g);                                            /* A every 20 frames: through the speech */
    for (f = 0; f < frames * 4; f++) {
        unsigned a = f % 20 == 19 ? BTN_A : 0;
        if (!oak_update(&g, a, a)) break;
        oak_render(&g, fb, FW, FH, FW);
        printf("oak %d %016llx\n", f, (unsigned long long)hash());
    }
    oak_end();
    return 0;
}
