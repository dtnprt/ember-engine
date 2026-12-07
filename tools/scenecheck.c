/* scenecheck: plays the intro, the title screen and Oak's speech headless and prints one hash per frame, so the
 * cut scenes from a game pack can be compared with the ROM's frame by frame.
 *   scenecheck ROM MAPDIR [--pack PACK] [frames per scene] */
#include "../src/game.h"
#include "../src/pack.h"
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
    Rom rom; const char *err; SymMap *sym;
    const char *pack_dir = NULL;
    int frames = 600, i, f;
    for (i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--pack") && i + 1 < argc) pack_dir = argv[++i];
        else frames = atoi(argv[i]);
    }
    if (argc >= 3 && !strcmp(argv[1], "-")) {                /* ROM "-": the pack alone */
        Pack *p;
        if (!pack_dir || !(p = pack_open(pack_dir, &err)) || pack_rom_stub(p, &rom, &err)) { fprintf(stderr, "%s\n", pack_dir ? err : "ROM - needs --pack"); return 2; }
        sym = NULL;
        world_init_pack(&W, &rom, p);
    } else {
        if (argc < 3 || rom_load(&rom, argv[1], &err) || !rom.profile) { fprintf(stderr, "usage: scenecheck ROM|- MAPDIR [--pack PACK] [frames]\n"); return 2; }
        sym = symmap_open(argv[2], &rom);
        if (!sym || world_init(&W, &rom, sym, &err)) return 2;
        if (pack_dir && !(W.pack = pack_open(pack_dir, &err))) { fprintf(stderr, "%s\n", err); return 2; }
    }
    if (W.pack) {
        Rom *cm; uint32_t scr;
        mod_set_pack_mode(1);
        script_set_family(rom_family(W.rom));
        mod_runtime(&rom, sym);
        pack_lua_files(W.pack, mod_pack_file);
        if (pack_scripts(W.pack, &W, script_cmd_find, mod_named_scripts) < 0) return 2;
        if ((cm = pack_script_memory(W.pack, &scr))) mod_set_code(cm, scr, scr + 0x10000, scr + 0x20000);
        if (pack_sound(W.pack, &W) < 0 || pack_assets(W.pack, &W) < 0) return 2;
        if (getenv("SB_ZERO_ROM")) memset(rom.data, 0, rom.size);   /* proves the pack needs no ROM data */
    }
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
