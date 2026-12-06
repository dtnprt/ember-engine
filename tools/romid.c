/* romid: identify GBA ROMs (Pokemon FireRed/LeafGreen versions). */
#include "../src/rom.h"
#include <stdio.h>

int main(int argc, char **argv)
{
    int i, bad = 0;
    if (argc < 2) { fprintf(stderr, "usage: %s rom.gba...\n", argv[0]); return 2; }
    for (i = 1; i < argc; i++) {
        Rom r;
        const char *err = "";
        if (rom_load(&r, argv[i], &err) != 0) {
            printf("%s: ERROR %s\n", argv[i], err);
            bad++;
            continue;
        }
        printf("%-52s %s rev%u  hdr:%s  %s  %s\n", argv[i], r.code, r.revision,
               r.header_ok ? "ok " : "BAD",
               r.profile ? r.profile->name : "UNKNOWN",
               !r.profile ? "" : r.exact ? "[sha1 match]" : "[SHA1 MISMATCH]");
        if (!r.profile || !r.exact || !r.header_ok)
            bad++;
        rom_free(&r);
    }
    return bad ? 1 : 0;
}
