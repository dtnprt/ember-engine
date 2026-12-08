#include "rom.h"
#include "sha1.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SHA-1 values for the US ROMs are those pret/pokefirered builds and checks.
 * The German dumps are Rev 0 (header version byte 0); their hashes are
 * recorded here as seen, not checked against an external database. */
static const RomProfile profiles[] = {
    { "FireRed (USA) Rev 0",    "BPRE", 0, GAME_FIRERED,   LANG_EN, "41cb23d8dccc8ebd7c649cd8fbb58eeace6e2fdc", "firered_de_rev0.map", 0 },
    { "FireRed (USA) Rev 1",    "BPRE", 1, GAME_FIRERED,   LANG_EN, "dd5945db9b930750cb39d00c84da8571feebf417", "firered_us_rev1.map", 1 },
    { "LeafGreen (USA) Rev 0",  "BPGE", 0, GAME_LEAFGREEN, LANG_EN, "574fa542ffebb14be69902d1d36f1ec0a4afd71e", "leafgreen_us_rev0.map", 1 },
    { "LeafGreen (USA) Rev 1",  "BPGE", 1, GAME_LEAFGREEN, LANG_EN, "7862c67bdecbe21d1d69ce082ce34327e1c6ed5e", "leafgreen_us_rev1.map", 1 },
    { "Feuerrot (DE) Rev 0",    "BPRD", 0, GAME_FIRERED,   LANG_DE, "18a3758ceeef2c77b315144be2c3910d6f1f69fe", "firered_de_rev0.map", 1 },
    { "Blattgruen (DE) Rev 0",  "BPGD", 0, GAME_LEAFGREEN, LANG_DE, "0802d1fb185ee3ed48d9a22afb25e66424076dac", "leafgreen_de_rev0.map", 1 },
    /* Ruby/Sapphire: pret/pokeruby builds these byte-identically (exact symbol maps) */
    { "Ruby (USA) Rev 0",       "AXVE", 0, GAME_RUBY,      LANG_EN, "f28b6ffc97847e94a6c21a63cacf633ee5c8df1e", "ruby_us_rev0.map", 1 },
    { "Rubin (DE) Rev 0",       "AXVD", 0, GAME_RUBY,      LANG_DE, "1c2a53332382e14dab8815e3a6dd81ad89534050", "ruby_de_rev0.map", 1 },
    { "Saphir (DE) Rev 1",      "AXPD", 1, GAME_SAPPHIRE,  LANG_DE, "7e6e034f9cdca6d2c4a270fdb50a94def5883d17", "sapphire_de_rev1.map", 1 },
    { "Emerald (USA)",          "BPEE", 0, GAME_EMERALD,   LANG_EN, "f3ae088181bf583e55daf962a92bb46f4f1d07b7", "emerald_de_rev0.map", 0 },
    { "Smaragd (DE) Rev 0",     "BPED", 0, GAME_EMERALD,   LANG_DE, "61c2eb2b380b1a75f0c94b767a2d4c26cd7ce4e3", "emerald_de_rev0.map", 1 },
};

const RomProfile *rom_profiles(size_t *count)
{
    *count = sizeof profiles / sizeof profiles[0];
    return profiles;
}

static int check_header(const uint8_t *d)
{
    /* Complement check over 0xA0..0xBC (GBA BIOS boot check). */
    uint8_t chk = 0;
    int i;
    for (i = 0xA0; i <= 0xBC; i++)
        chk += d[i];
    chk = (uint8_t)(-(0x19 + chk));
    /* 0x96 fixed value must be 0x96, first instruction must be an ARM branch (0xEA). */
    return d[0xB2] == 0x96 && d[3] == 0xEA && chk == d[0xBD];
}

int rom_load(Rom *rom, const char *path, const char **err)
{
    FILE *f;
    long sz;
    size_t i, n;
    const RomProfile *p;

    memset(rom, 0, sizeof *rom);
    f = fopen(path, "rb");
    if (!f) { *err = "cannot open file"; return -1; }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0xC0 || sz > 0x2000000) { fclose(f); *err = "size is not a GBA ROM"; return -1; }
    rom->data = malloc((size_t)sz);
    if (!rom->data) { fclose(f); *err = "out of memory"; return -1; }
    if (fread(rom->data, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f); rom_free(rom); *err = "short read"; return -1;
    }
    fclose(f);
    rom->size = (size_t)sz;

    memcpy(rom->title, rom->data + 0xA0, 12);
    rom->title[12] = 0;
    memcpy(rom->code, rom->data + 0xAC, 4);
    rom->code[4] = 0;
    rom->revision = rom->data[0xBC];
    rom->header_ok = check_header(rom->data);
    sha1_hex(rom->data, rom->size, rom->sha1);

    p = rom_profiles(&n);
    for (i = 0; i < n; i++) {
        if (!strcmp(p[i].code, rom->code) && p[i].revision == rom->revision) {
            rom->profile = &p[i];
            rom->exact = p[i].sha1 && !strcmp(p[i].sha1, rom->sha1);
            break;
        }
    }
    return 0;
}

void rom_free(Rom *rom)
{
    free(rom->data);
    rom->data = NULL;
}
