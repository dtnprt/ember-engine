/* mapimg: render a map from a ROM to PNG.
 * usage: mapimg rom.gba map_file group num out.png */
#include "../src/rom.h"
#include "../src/symmap.h"
#include "../src/maprender.h"
#include "../src/png.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *map; Image img;
    uint32_t groups, grp, hdr, lay;
    int use_tgt, g, n;
    if (argc != 6) { fprintf(stderr, "usage: %s rom map_file group num out.png\n", argv[0]); return 2; }
    if (rom_load(&rom, argv[1], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    if (!rom.profile) { fprintf(stderr, "unknown ROM\n"); return 1; }
    map = symmap_load(argv[2]);
    if (!map) { fprintf(stderr, "cannot read map file\n"); return 1; }
    use_tgt = rom.profile->lang == LANG_DE;
    if (symmap_lookup(map, "gMapGroups", use_tgt, &groups)) { fprintf(stderr, "gMapGroups missing\n"); return 1; }
    g = atoi(argv[3]); n = atoi(argv[4]);
    grp = rom_ptr(&rom, rom_u32(&rom, groups + g * 4));
    if (grp == 0xFFFFFFFFu) { fprintf(stderr, "bad group\n"); return 1; }
    hdr = rom_ptr(&rom, rom_u32(&rom, grp + n * 4));
    if (hdr == 0xFFFFFFFFu) { fprintf(stderr, "bad map number\n"); return 1; }
    lay = rom_ptr(&rom, rom_u32(&rom, hdr));
    if (map_render(&rom, lay, &img, &err)) { fprintf(stderr, "render: %s\n", err); return 1; }
    if (png_write_rgba(argv[5], img.rgba, img.w, img.h)) { fprintf(stderr, "png write failed\n"); return 1; }
    printf("map %d.%d: %ux%u px -> %s\n", g, n, img.w, img.h, argv[5]);
    image_free(&img); symmap_free(map); rom_free(&rom);
    return 0;
}
