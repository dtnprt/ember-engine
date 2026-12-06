/* dumpmons: print species / move / item tables from a ROM as TSV.
 * usage: dumpmons rom.gba map_file species|moves|items */
#include "../src/rom.h"
#include "../src/gen3text.h"
#include "../src/symmap.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static const Rom *R; static int TGT; static const SymMap *M;

static uint32_t sym(const char *n)
{
    uint32_t o;
    if (symmap_lookup(M, n, TGT, &o)) { fprintf(stderr, "symbol %s missing\n", n); exit(1); }
    return o;
}

static void name_at(uint32_t base, unsigned esz, unsigned idx, char *out, size_t sz)
{
    gen3_decode(R->data + base + idx * esz, esz, out, sz);
}

static unsigned u16(uint32_t o) { return R->data[o] | R->data[o + 1] << 8; }

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *map;
    char a[64], b[64], c[64], d[64];
    uint32_t sn, si, tn, an, mn, bm, it;
    unsigned i;
    if (argc != 4) { fprintf(stderr, "usage: %s rom map species|moves|items\n", argv[0]); return 2; }
    if (rom_load(&rom, argv[1], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    map = symmap_load(argv[2]);
    if (!map) { fprintf(stderr, "cannot read map\n"); return 1; }
    R = &rom; M = map;
    TGT = rom.profile && rom.profile->lang == LANG_DE;
    if (!rom.profile) { fprintf(stderr, "unknown ROM\n"); return 1; }

    sn = sym("gSpeciesNames"); si = sym("gSpeciesInfo"); tn = sym("gTypeNames");
    an = sym("gAbilityNames"); mn = sym("gMoveNames"); bm = sym("gBattleMoves"); it = sym("gItems");

    if (!strcmp(argv[3], "species")) {
        puts("id\tname\thp\tatk\tdef\tspe\tspa\tspd\ttype1\ttype2\tcatch\texp\tabil1\tabil2");
        for (i = 1; i <= 411; i++) {
            const uint8_t *p = rom.data + si + i * 28;
            name_at(sn, 11, i, a, sizeof a);
            name_at(tn, 7, p[6], b, sizeof b);
            name_at(tn, 7, p[7], c, sizeof c);
            name_at(an, 13, p[0x16], d, sizeof d);
            printf("%u\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%s\t%s\t%u\t%u\t%s\t", i, a,
                   p[0], p[1], p[2], p[3], p[4], p[5], b, c, p[8], p[9], d);
            name_at(an, 13, p[0x17], d, sizeof d);
            printf("%s\n", d);
        }
    } else if (!strcmp(argv[3], "moves")) {
        puts("id\tname\teffect\tpower\ttype\tacc\tpp\tsecondary\ttarget\tpriority");
        for (i = 1; i < 355; i++) {
            const uint8_t *p = rom.data + bm + i * 12;
            name_at(mn, 13, i, a, sizeof a);
            name_at(tn, 7, p[2], b, sizeof b);
            printf("%u\t%s\t%u\t%u\t%s\t%u\t%u\t%u\t%u\t%d\n", i, a, p[0], p[1], b, p[3], p[4], p[5], p[6], (int8_t)p[7]);
        }
    } else if (!strcmp(argv[3], "items")) {
        puts("id\tname\tprice\tpocket");
        for (i = 1; i < 375; i++) {
            uint32_t o = it + i * 44;
            gen3_decode(rom.data + o, 14, a, sizeof a);
            printf("%u\t%s\t%u\t%u\n", u16(o + 14), a, u16(o + 16), rom.data[o + 26]);
        }
    }
    symmap_free(map); rom_free(&rom);
    return 0;
}
