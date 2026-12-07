#ifndef ROM_H
#define ROM_H
#include <stddef.h>
#include <stdint.h>

#define ROM_SIZE_16M 0x1000000u

typedef enum { LANG_EN, LANG_DE } RomLang;
typedef enum { GAME_FIRERED, GAME_LEAFGREEN, GAME_RUBY, GAME_SAPPHIRE, GAME_EMERALD } RomGame;
/* engine family: the games of one family share data layouts, script commands and specials */
typedef enum { FAM_FRLG, FAM_RS, FAM_E } RomFamily;
#define GAME_FAMILY(g) ((g) <= GAME_LEAFGREEN ? FAM_FRLG : (g) <= GAME_SAPPHIRE ? FAM_RS : FAM_E)

/* Known, verified ROM versions. A profile later carries the offset tables. */
typedef struct {
    const char *name;
    char        code[5];   /* header game code, e.g. "BPRE" */
    uint8_t     revision;
    RomGame     game;
    RomLang     lang;
    const char *sha1;      /* NULL = not verified against a reference */
    const char *map;       /* symbol map in data/ */
    int         col;       /* its column for this ROM: 0 = FireRed (USA) Rev 0 offsets, 1 = target offsets */
} RomProfile;

typedef struct {
    uint8_t          *data;
    size_t            size;
    char              title[13];
    char              code[5];
    uint8_t           revision;
    int               header_ok;   /* Nintendo logo + complement checksum */
    char              sha1[41];
    const RomProfile *profile;     /* NULL if unknown */
    int               exact;       /* sha1 matches the profile's sha1 */
    int               hack;        /* unknown ROM recognised as a hack of the profile's ROM */
} Rom;

/* 0 on success, -1 on error (message in *err). */
int  rom_load(Rom *rom, const char *path, const char **err);
void rom_free(Rom *rom);

const RomProfile *rom_profiles(size_t *count);

static inline RomFamily rom_family(const Rom *r) { return r->profile ? GAME_FAMILY(r->profile->game) : FAM_FRLG; }

static inline uint32_t rom_u32(const Rom *r, uint32_t off)
{
    return r->data[off] | r->data[off+1] << 8 | r->data[off+2] << 16 | (uint32_t)r->data[off+3] << 24;
}
#endif
