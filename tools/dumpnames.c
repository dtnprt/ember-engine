/* dumpnames: print fixed-width Gen-3 string tables from a ROM.
 * usage: dumpnames rom.gba hex_offset entry_size first count */
#include "../src/rom.h"
#include "../src/gen3text.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    Rom r; const char *err = "";
    unsigned long off, esz, first, count, i;
    if (argc != 6) { fprintf(stderr, "usage: %s rom hex_off entry_size first count\n", argv[0]); return 2; }
    if (rom_load(&r, argv[1], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    off = strtoul(argv[2], 0, 16); esz = strtoul(argv[3], 0, 0);
    first = strtoul(argv[4], 0, 0); count = strtoul(argv[5], 0, 0);
    for (i = first; i < first + count; i++) {
        char buf[128];
        if (off + (i + 1) * esz > r.size) break;
        gen3_decode(r.data + off + i * esz, esz, buf, sizeof buf);
        printf("%3lu %s\n", i, buf);
    }
    rom_free(&r);
    return 0;
}
