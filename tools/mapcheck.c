/* mapcheck: render every map of two ROMs and compare pixels.
 * usage: mapcheck romA.gba romB.gba map_file [outdir_for_mismatches] */
#include "../src/rom.h"
#include "../src/symmap.h"
#include "../src/maprender.h"
#include "../src/png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NGROUPS 43

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static int header_layout(const Rom *r, uint32_t hdr, uint32_t *lay)
{
    uint32_t l;
    if (hdr == 0xFFFFFFFFu || hdr + 0x1C > r->size) return -1;
    l = rom_ptr(r, rom_u32(r, hdr));
    if (l == 0xFFFFFFFFu || l + 0x1A > r->size) return -1;
    if (rom_u32(r, l) == 0 || rom_u32(r, l) > 512 || rom_u32(r, l + 4) > 512) return -1;
    *lay = l;
    return 0;
}

int main(int argc, char **argv)
{
    Rom a, b; const char *err = "";
    SymMap *m; uint32_t ga, gb, starts[NGROUPS];
    int g, total = 0, same = 0, bad = 0;
    if (argc < 4) { fprintf(stderr, "usage: %s romA romB map [outdir]\n", argv[0]); return 2; }
    if (rom_load(&a, argv[1], &err) || rom_load(&b, argv[2], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    m = symmap_load(argv[3]);
    if (!m || !a.profile || !b.profile) { fprintf(stderr, "bad input\n"); return 1; }
    { SymMap *mb = symmap_open(argv[3], &b); symmap_column(m, 0); m = symmap_open(argv[3], &a);
      symmap_lookup(m, "gMapGroups", &ga); if (mb) symmap_lookup(mb, "gMapGroups", &gb); }
    for (g = 0; g < NGROUPS; g++) starts[g] = rom_ptr(&a, rom_u32(&a, ga + g * 4));
    {
        uint32_t sorted[NGROUPS];
        memcpy(sorted, starts, sizeof sorted);
        qsort(sorted, NGROUPS, sizeof *sorted, cmp_u32);
        for (g = 0; g < NGROUPS; g++) {
            uint32_t ta = starts[g], tb = rom_ptr(&b, rom_u32(&b, gb + g * 4)), end = 0xFFFFFFFFu, n, i;
            for (i = 0; i < NGROUPS; i++) if (sorted[i] > ta) { end = sorted[i]; break; }
            for (n = 0; ta + n * 4 < end; n++) {
                uint32_t la, lb;
                Image ia, ib;
                if (header_layout(&a, rom_ptr(&a, rom_u32(&a, ta + n * 4)), &la)) break;
                if (header_layout(&b, rom_ptr(&b, rom_u32(&b, tb + n * 4)), &lb)) { bad++; total++; continue; }
                total++;
                if (map_render(&a, la, &ia, &err) || map_render(&b, lb, &ib, &err)) { bad++; continue; }
                if (ia.w == ib.w && ia.h == ib.h && !memcmp(ia.rgba, ib.rgba, (size_t)ia.w * ia.h * 4)) same++;
                else { bad++; if (argc > 4) { char p[256]; snprintf(p, sizeof p, "%s/%d_%u_a.png", argv[4], g, n); png_write_rgba(p, ia.rgba, ia.w, ia.h); snprintf(p, sizeof p, "%s/%d_%u_b.png", argv[4], g, n); png_write_rgba(p, ib.rgba, ib.w, ib.h); } }
                image_free(&ia); image_free(&ib);
            }
        }
    }
    printf("maps: %d, pixel-identical: %d, differing/failed: %d\n", total, same, bad);
    return 0;
}
