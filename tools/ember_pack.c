/* ember-pack: builds a game pack (docs/pack-format.md) from the user's own ROM.
 *   ember-pack ROM OUT.ember [SYMBOL_MAP_DIR]      (or a folder name instead of OUT.ember, for development)
 * All knowledge about ROM layouts belongs here; the engine only reads packs. Packs contain the ROM's content:
 * local use only, never commit or distribute them.
 * Maps, tilesets, graphics, texts, data tables and event scripts (scripts/, see pack/scripts.inc). */
#include "../src/rom.h"
#include "../src/symmap.h"
#include "../src/world.h"
#include "../src/png.h"
#include "../src/lz77.h"
#include "../src/text.h"
#include "../src/zip.h"
#include "../src/gamedata.h"
#include "../src/romread.h"
#include "../src/gen3text.h"
#include "../src/packbuild.h"
#include "../src/pack.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

static const char *const behavior_names[512] __attribute__((unused)) = {
#include "../src/behavior_names.inc"
};

/* name tables per family: FireRed/LeafGreen plain, Ruby/Sapphire *_rs, Emerald *_e; HT/HN pick the Hoenn one at run time */
typedef struct { int id; const char *name; } IdName;
typedef struct { int group, num; const char *name; } MapName;
#include "pack/names_frlg.inc"
#define map_names map_names_rs
#define song_names song_names_rs
#define obj_gfx_names obj_gfx_names_rs
#define species_ids species_ids_rs
#define move_ids move_ids_rs
#define item_ids item_ids_rs
#define ability_ids ability_ids_rs
#define multichoice_ids multichoice_ids_rs
#define heal_ids heal_ids_rs
#define mapsec_ids mapsec_ids_rs
#define trainer_pic_ids trainer_pic_ids_rs
#define trainer_class_ids trainer_class_ids_rs
#define trainer_ids trainer_ids_rs
#define flag_names flag_names_rs
#define var_names var_names_rs
#define movement_names movement_names_rs
#define map_script_names map_script_names_rs
#define fade_names fade_names_rs
#define movement_type_names movement_type_names_rs
#define text_color_names text_color_names_rs
#include "pack/names_rs.inc"
#undef flag_names
#undef var_names
#undef movement_names
#undef map_script_names
#undef fade_names
#undef movement_type_names
#undef text_color_names
#undef map_names
#undef song_names
#undef obj_gfx_names
#undef species_ids
#undef move_ids
#undef item_ids
#undef ability_ids
#undef multichoice_ids
#undef heal_ids
#undef mapsec_ids
#undef trainer_pic_ids
#undef trainer_class_ids
#undef trainer_ids
#define map_names map_names_e
#define song_names song_names_e
#define obj_gfx_names obj_gfx_names_e
#define species_ids species_ids_e
#define move_ids move_ids_e
#define item_ids item_ids_e
#define ability_ids ability_ids_e
#define multichoice_ids multichoice_ids_e
#define heal_ids heal_ids_e
#define mapsec_ids mapsec_ids_e
#define trainer_pic_ids trainer_pic_ids_e
#define trainer_class_ids trainer_class_ids_e
#define trainer_ids trainer_ids_e
#define flag_names flag_names_e
#define var_names var_names_e
#define movement_names movement_names_e
#define map_script_names map_script_names_e
#define fade_names fade_names_e
#define movement_type_names movement_type_names_e
#define text_color_names text_color_names_e
#include "pack/names_e.inc"
#undef flag_names
#undef var_names
#undef movement_names
#undef map_script_names
#undef fade_names
#undef movement_type_names
#undef text_color_names
#undef map_names
#undef song_names
#undef obj_gfx_names
#undef species_ids
#undef move_ids
#undef item_ids
#undef ability_ids
#undef multichoice_ids
#undef heal_ids
#undef mapsec_ids
#undef trainer_pic_ids
#undef trainer_class_ids
#undef trainer_ids
#define N(a) (sizeof (a) / sizeof *(a))
#define HT(x) (rom_family(&rom) == FAM_E ? x##_e : x##_rs)
#define HN(x) (rom_family(&rom) == FAM_E ? N(x##_e) : N(x##_rs))
#include "../src/data_names.inc"

/* text.c's drawing code refers to the engine's screen; the converter never draws */
#ifdef EMBER_PACK_LIB                                         /* linked into the game: errors return */
#include <setjmp.h>
static jmp_buf die_jmp;
static char die_msg[300];
#else
int view_w = 240, view_h = 160, fb_stride = 240;
void gfx_mark_text(const uint32_t *px) { (void)px; }
#endif

static Rom rom;
static SymMap *sym;
static World world;
static char out[1024];

#ifdef EMBER_PACK_LIB
static void die(const char *m) { snprintf(die_msg, sizeof die_msg, "%s", m); longjmp(die_jmp, 1); }
#else
static void die(const char *m) { fprintf(stderr, "ember-pack: %s\n", m); exit(1); }
#endif

/* outputs: built in memory, then written into the pack (a .ember ZIP file or, for development, a folder) */
typedef struct { char rel[256]; char *b; size_t n, cap; } Out;
static ZipWriter *zw;
static int nfiles;

static Out *open_out(const char *rel)
{
    Out *o = calloc(1, sizeof *o);
    if (!o) die("out of memory");
    snprintf(o->rel, sizeof o->rel, "%s", rel);
    return o;
}

static void obytes(Out *o, const void *d, size_t n)
{
    if (o->n + n + 1 > o->cap) {
        size_t nc = o->cap ? o->cap * 2 : 4096;
        while (nc < o->n + n + 1) nc *= 2;
        if (!(o->b = realloc(o->b, nc))) die("out of memory");
        o->cap = nc;
    }
    memcpy(o->b + o->n, d, n); o->n += n;
}

static void oprintf(Out *o, const char *fmt, ...)
{
    char tmp[2048];
    va_list ap;
    int n;
    va_start(ap, fmt); n = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (n < 0 || n >= (int)sizeof tmp) die("output line too long");
    obytes(o, tmp, (size_t)n);
}

static void oputc(Out *o, int c) { char ch = (char)c; obytes(o, &ch, 1); }

static void put_file(const char *rel, const void *data, size_t n)
{
    if (zw) { if (zip_add(zw, rel, data, n)) die("cannot write the pack file"); }
    else {
        char p[1400];
        FILE *f;
        snprintf(p, sizeof p, "%s/%s", out, rel);
        if (!(f = fopen(p, "wb")) || (n && fwrite(data, 1, n, f) != n) || fclose(f)) die("cannot write a file of the pack");
    }
    nfiles++;
}

static void close_out(Out *o)
{
    put_file(o->rel, o->b ? o->b : "", o->n);
    free(o->b); free(o);
}

static void mkdirs(const char *rel)
{
    char p[1400];
    if (zw) return;
    snprintf(p, sizeof p, "%s/%s", out, rel);
    MKDIR(p);
}

static uint32_t ptr_at(uint32_t o)
{
    uint32_t v;
    if (o + 4 > rom.size) return 0xFFFFFFFFu;
    v = rom_u32(&rom, o);
    return (v >> 25) == 4 && (v & 0x1FFFFFF) < rom.size ? (v & 0x1FFFFFF) : 0xFFFFFFFFu;
}

static const char *map_name(int group, int num)
{
    static char buf[8][32];
    static int k;
    size_t i;
    if (rom_family(&rom) != FAM_FRLG) {
        for (i = 0; i < HN(map_names); i++)
            if (HT(map_names)[i].group == group && HT(map_names)[i].num == num) return HT(map_names)[i].name;
    } else {
        for (i = 0; i < sizeof map_names / sizeof *map_names; i++)
            if (map_names[i].group == group && map_names[i].num == num) return map_names[i].name;
    }
    k = (k + 1) & 7;
    snprintf(buf[k], sizeof buf[k], "MAP_%d_%d", group, num);
    return buf[k];
}

static const char *song_name(int id)
{
    static char buf[24];
    size_t i;
    if (rom_family(&rom) != FAM_FRLG) {
        for (i = 0; i < HN(song_names); i++) if (HT(song_names)[i].id == id) return HT(song_names)[i].name;
    } else {
        for (i = 0; i < sizeof song_names / sizeof *song_names; i++) if (song_names[i].id == id) return song_names[i].name;
    }
    snprintf(buf, sizeof buf, "SONG_%d", id);
    return buf;
}

/* a name for the data at off: its symbol, else prefix_<offset> */
static const char *data_name(uint32_t off, const char *prefix)
{
    static char buf[4][96];
    static int k;
    const char *s = symmap_name_at(sym, off);
    k = (k + 1) & 3;
    if (s) snprintf(buf[k], sizeof buf[k], "%s", s);
    else snprintf(buf[k], sizeof buf[k], "%s_%06X", prefix, (unsigned)off);
    return buf[k];
}

static void hexcol(Out *f, uint32_t c) { oprintf(f, "\"#%02x%02x%02x\"", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF); }

/* ---- tilesets ------------------------------------------------------------------- */

/* Tile animations, from the games' sources (pret pokefirered src/tileset_anims.c, pokeruby src/tileset_anim.c): the
   tileset's callback names the set; the frames come from the frame tables in the ROM, a pointer per step. tile is
   counted within the tileset (secondary ones start at 640 / 512 in VRAM). Some sets need more than one table:
   stagger: n targets of 4 tiles each, one tick apart, each its steps later (Rustboro's water, Ever Grande's flowers);
   rot: the steps shifted (Lavaridge's second steam vent); Mauville: 12 steps of one table, then another one's. */
enum { AK_TABLE, AK_MAUVILLE };
typedef struct {
    const char *init, *table, *table2, *name;
    uint16_t tile, ntiles, every, phase, counter;
    uint8_t n, n2, stagger, kind, sync;
    int8_t rot;
} AnimSpec;
static const AnimSpec frlg_anims[] = {
    { "InitTilesetAnim_General", "sTilesetAnims_General_SandWatersEdge", NULL, "sand_waters_edge", 464, 18, 8, 0, 640, 8, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_General", "sTilesetAnims_General_Water_Current_LandWatersEdge", NULL, "water", 416, 48, 16, 1, 640, 8, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_General", "sTilesetAnims_General_Flower", NULL, "flower", 508, 4, 16, 2, 640, 5, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_CeladonCity", "sTilesetAnims_CeladonCity_Fountain", NULL, "fountain", 744 - 640, 8, 12, 0, 120, 5, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_SilphCo", "sTilesetAnims_SilphCo_Fountain", NULL, "fountain", 976 - 640, 8, 10, 0, 160, 4, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_MtEmber", "sTilesetAnims_MtEmber_Steam", NULL, "steam", 896 - 640, 8, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_VermilionGym", "sTilesetAnims_VermilionGym_MotorizedDoor", NULL, "door", 880 - 640, 7, 2, 0, 240, 2, 0, 0, 0, 0, 0 },
    { "InitTilesetAnim_CeladonGym", "sTilesetAnims_CeladonGym_Flowers", NULL, "flowers", 739 - 640, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
};
/* Ruby/Sapphire: BG_TILE_ADDR(n) is tile 4n; secondary tiles from 512; the secondary counter is the primary's length
   (256) unless the set says otherwise; Mauville and Pacifidlog start at the primary counter (sync) */
static const AnimSpec rs_anims[] = {
    { "TilesetCB_General", "gTilesetAnims_General0", NULL, "flower", 508, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_General", "gTilesetAnims_General1", NULL, "water", 432, 30, 16, 1, 256, 8, 0, 0, 0, 0, 0 },
    { "TilesetCB_General", "gTilesetAnims_General2", NULL, "sand_water_edge", 464, 10, 16, 2, 256, 8, 0, 0, 0, 0, 0 },
    { "TilesetCB_General", "gTilesetAnims_General3", NULL, "waterfall", 496, 6, 16, 3, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_General", "gTilesetAnims_General4", NULL, "land_water_edge", 480, 10, 16, 4, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_Building", "gTilesetAnims_InsideBuilding0", NULL, "tv", 496, 4, 8, 0, 256, 2, 0, 0, 0, 0, 0 },
    { "TilesetCB_Rustboro", "gTilesetAnims_Rustboro0", NULL, "windy_water", 640 - 512, 4, 8, 0, 256, 8, 0, 8, AK_TABLE, 0, 0 },
    { "TilesetCB_Rustboro", "gTilesetAnims_Rustboro1", NULL, "fountain", 960 - 512, 4, 8, 0, 256, 2, 0, 0, 0, 0, 0 },
    { "TilesetCB_Mauville", "gTilesetAnims_Mauville0", "gTilesetAnims_Mauville2", "flower_a", 608 - 512, 4, 8, 0, 256, 12, 4, 8, AK_MAUVILLE, 1, 0 },
    { "TilesetCB_Mauville", "gTilesetAnims_Mauville1", "gTilesetAnims_Mauville3", "flower_b", 640 - 512, 4, 8, 0, 256, 12, 4, 8, AK_MAUVILLE, 1, 0 },
    { "TilesetCB_Lavaridge", "gTilesetAnims_Lavaridge0", NULL, "steam_a", 800 - 512, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_Lavaridge", "gTilesetAnims_Lavaridge0", NULL, "steam_b", 804 - 512, 4, 16, 0, 256, 4, 0, 0, 0, 0, 2 },
    { "TilesetCB_Lavaridge", "gTilesetAnims_Lavaridge1_Cave0", NULL, "lava", 672 - 512, 4, 16, 1, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_EverGrande", "gTilesetAnims_EverGrande0", NULL, "flowers", 736 - 512, 4, 8, 0, 256, 8, 0, 8, AK_TABLE, 0, 0 },
    { "TilesetCB_Pacifidlog", "gTilesetAnims_Pacifidlog0", NULL, "log_bridges", 976 - 512, 30, 16, 0, 256, 4, 0, 0, 0, 1, 0 },
    { "TilesetCB_Pacifidlog", "gTilesetAnims_Pacifidlog1", NULL, "water_currents", 1008 - 512, 8, 16, 1, 256, 8, 0, 0, 0, 1, 0 },
    { "TilesetCB_Underwater", "gTilesetAnims_Underwater0", NULL, "seaweed", 1008 - 512, 4, 16, 0, 128, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_SootopolisGym", "gTilesetAnims_SootopolisGym0", NULL, "front_waterfall", 1008 - 512, 12, 8, 0, 240, 3, 0, 0, 0, 0, 0 },
    { "TilesetCB_SootopolisGym", "gTilesetAnims_SootopolisGym1", NULL, "side_waterfall", 976 - 512, 20, 8, 0, 240, 3, 0, 0, 0, 0, 0 },
    { "TilesetCB_Cave", "gTilesetAnims_Lavaridge1_Cave0", NULL, "lava", 928 - 512, 4, 16, 1, 256, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_EliteFour", "gTilesetAnims_EliteFour0", NULL, "floor_light", 992 - 512, 4, 64, 0, 128, 2, 0, 0, 0, 0, 0 },
    { "TilesetCB_EliteFour", "gTilesetAnims_EliteFour1", NULL, "wall_lights", 1016 - 512, 1, 8, 1, 128, 4, 0, 0, 0, 0, 0 },
    { "TilesetCB_MauvilleGym", "gTilesetAnims_MauvilleGym0", NULL, "electric_gates", 656 - 512, 16, 2, 0, 256, 2, 0, 0, 0, 0, 0 },
    { "TilesetCB_BikeShop", "gTilesetAnims_BikeShop0", NULL, "blinking_lights", 1008 - 512, 9, 4, 0, 256, 2, 0, 0, 0, 0, 0 },
};

/* Emerald (pret pokeemerald src/tileset_anims.c): Ruby's sets under new names, plus Dewford, Slateport, Sootopolis,
   the Battle Frontier flags and the Battle Pyramid */
#define E_(x) "InitTilesetAnim_" x
static const AnimSpec e_anims[] = {
    { E_("General"), "gTilesetAnims_General_Flower", NULL, "flower", 508, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("General"), "gTilesetAnims_General_Water", NULL, "water", 432, 30, 16, 1, 256, 8, 0, 0, 0, 0, 0 },
    { E_("General"), "gTilesetAnims_General_SandWaterEdge", NULL, "sand_water_edge", 464, 10, 16, 2, 256, 8, 0, 0, 0, 0, 0 },
    { E_("General"), "gTilesetAnims_General_Waterfall", NULL, "waterfall", 496, 6, 16, 3, 256, 4, 0, 0, 0, 0, 0 },
    { E_("General"), "gTilesetAnims_General_LandWaterEdge", NULL, "land_water_edge", 480, 10, 16, 4, 256, 4, 0, 0, 0, 0, 0 },
    { E_("Building"), "gTilesetAnims_Building_TvTurnedOn", NULL, "tv", 496, 4, 8, 0, 256, 2, 0, 0, 0, 0, 0 },
    { E_("Rustboro"), "gTilesetAnims_Rustboro_WindyWater", NULL, "windy_water", 128, 4, 8, 0, 256, 8, 0, 8, AK_TABLE, 0, 0 },
    { E_("Rustboro"), "gTilesetAnims_Rustboro_Fountain", NULL, "fountain", 448, 4, 8, 0, 256, 2, 0, 0, 0, 0, 0 },
    { E_("Dewford"), "gTilesetAnims_Dewford_Flag", NULL, "flag", 170, 6, 8, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("Slateport"), "gTilesetAnims_Slateport_Balloons", NULL, "balloons", 224, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("Mauville"), "gTilesetAnims_Mauville_Flower1", "gTilesetAnims_Mauville_Flower1_B", "flower_a", 96, 4, 8, 0, 256, 12, 4, 8, AK_MAUVILLE, 1, 0 },
    { E_("Mauville"), "gTilesetAnims_Mauville_Flower2", "gTilesetAnims_Mauville_Flower2_B", "flower_b", 128, 4, 8, 0, 256, 12, 4, 8, AK_MAUVILLE, 1, 0 },
    { E_("Lavaridge"), "gTilesetAnims_Lavaridge_Steam", NULL, "steam_a", 288, 4, 16, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("Lavaridge"), "gTilesetAnims_Lavaridge_Steam", NULL, "steam_b", 292, 4, 16, 0, 256, 4, 0, 0, 0, 0, 2 },
    { E_("Lavaridge"), "gTilesetAnims_Lavaridge_Cave_Lava", NULL, "lava", 160, 4, 16, 1, 256, 4, 0, 0, 0, 0, 0 },
    { E_("EverGrande"), "gTilesetAnims_EverGrande_Flowers", NULL, "flowers", 224, 4, 8, 0, 256, 8, 0, 8, AK_TABLE, 0, 0 },
    { E_("Pacifidlog"), "gTilesetAnims_Pacifidlog_LogBridges", NULL, "log_bridges", 464, 30, 16, 0, 256, 4, 0, 0, 0, 1, 0 },
    { E_("Pacifidlog"), "gTilesetAnims_Pacifidlog_WaterCurrents", NULL, "water_currents", 496, 8, 16, 1, 256, 8, 0, 0, 0, 1, 0 },
    { E_("Sootopolis"), "gTilesetAnims_Sootopolis_StormyWater", NULL, "stormy_water", 240, 96, 16, 0, 256, 8, 0, 0, 0, 0, 0 },
    { E_("BattleFrontierOutsideWest"), "gTilesetAnims_BattleFrontierOutsideWest_Flag", NULL, "flag", 218, 6, 8, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("BattleFrontierOutsideEast"), "gTilesetAnims_BattleFrontierOutsideEast_Flag", NULL, "flag", 218, 6, 8, 0, 256, 4, 0, 0, 0, 0, 0 },
    { E_("Underwater"), "gTilesetAnims_Underwater_Seaweed", NULL, "seaweed", 496, 4, 16, 0, 128, 4, 0, 0, 0, 0, 0 },
    { E_("SootopolisGym"), "gTilesetAnims_SootopolisGym_SideWaterfall", NULL, "side_waterfall", 496, 12, 8, 0, 240, 3, 0, 0, 0, 0, 0 },
    { E_("SootopolisGym"), "gTilesetAnims_SootopolisGym_FrontWaterfall", NULL, "front_waterfall", 464, 20, 8, 0, 240, 3, 0, 0, 0, 0, 0 },
    { E_("Cave"), "gTilesetAnims_Lavaridge_Cave_Lava", NULL, "lava", 416, 4, 16, 1, 256, 4, 0, 0, 0, 0, 0 },
    { E_("EliteFour"), "gTilesetAnims_EliteFour_FloorLight", NULL, "floor_light", 480, 4, 64, 1, 128, 2, 0, 0, 0, 0, 0 },
    { E_("EliteFour"), "gTilesetAnims_EliteFour_WallLights", NULL, "wall_lights", 504, 1, 8, 1, 128, 4, 0, 0, 0, 0, 0 },
    { E_("MauvilleGym"), "gTilesetAnims_MauvilleGym_ElectricGates", NULL, "electric_gates", 144, 16, 2, 0, 256, 2, 0, 0, 0, 0, 0 },
    { E_("BikeShop"), "gTilesetAnims_BikeShop_BlinkingLights", NULL, "blinking_lights", 496, 9, 4, 0, 256, 2, 0, 0, 0, 0, 0 },
    { E_("BattlePyramid"), "gTilesetAnims_BattlePyramid_Torch", NULL, "torch", 151, 8, 8, 0, 256, 3, 0, 0, 0, 0, 0 },
    { E_("BattlePyramid"), "gTilesetAnims_BattlePyramid_StatueShadow", NULL, "statue_shadow", 135, 8, 8, 0, 256, 3, 0, 0, 0, 0, 0 },
};
#undef E_

/* the frame pointers of a table of n entries */
static void anim_table(const char *name, unsigned n, uint32_t *out)
{
    uint32_t off;
    unsigned k;
    if (symmap_lookup(sym, name, &off)) { fprintf(stderr, "ember-pack: %s is not in the symbol map\n", name); die("a tile animation table is missing"); }
    for (k = 0; k < n; k++) if ((out[k] = ptr_at(off + k * 4)) == 0xFFFFFFFFu) die("bad tile animation frame");
}

/* an animation from the frame pointer of each step: the distinct frames, in the order they first come */
static void anim_add(Tileset *t, const char *name, unsigned tile, unsigned ntiles, unsigned every, unsigned phase, const uint32_t *steps, unsigned nsteps)
{
    TileAnim *a, *na;
    uint32_t ptrs[64];
    unsigned k, f;
    if (!(na = realloc(t->anim, ((size_t)t->nanim + 1) * sizeof *t->anim))) die("out of memory");
    t->anim = na;
    a = &t->anim[t->nanim];
    memset(a, 0, sizeof *a);
    snprintf(a->name, sizeof a->name, "%s", name);
    a->tile = (uint16_t)tile; a->ntiles = (uint16_t)ntiles; a->every = (uint16_t)every; a->phase = (uint16_t)phase;
    for (k = 0; k < nsteps && k < sizeof a->seq; k++) {
        if (steps[k] + ntiles * 32 > rom.size) die("bad tile animation frame");
        for (f = 0; f < a->nframes && ptrs[f] != steps[k]; f++) ;
        if (f == a->nframes) ptrs[a->nframes++] = steps[k];
        a->seq[a->nseq++] = (uint8_t)f;
    }
    if (!(a->frames = malloc((size_t)a->nframes * ntiles * 64 + 1))) die("out of memory");
    for (f = 0; f < a->nframes; f++)                           /* 4bpp, low nibble first */
        for (k = 0; k < ntiles * 32; k++) {
            uint8_t b = rom.data[ptrs[f] + k];
            a->frames[(size_t)f * ntiles * 64 + k * 2] = b & 15;
            a->frames[(size_t)f * ntiles * 64 + k * 2 + 1] = b >> 4;
        }
    t->nanim++;
}

static void tileset_anims(uint32_t off, Tileset *t)
{
    size_t i, nspec;
    const AnimSpec *spec;
    uint32_t cb1 = off + 0x14 <= rom.size ? rom_u32(&rom, off + 0x10) : 0, cb2 = off + 0x18 <= rom.size ? rom_u32(&rom, off + 0x14) : 0;
    if (!sym) return;
    if (rom_family(&rom) == FAM_RS) { spec = rs_anims; nspec = sizeof rs_anims / sizeof *rs_anims; }
    else if (rom_family(&rom) == FAM_E) { spec = e_anims; nspec = sizeof e_anims / sizeof *e_anims; }
    else { spec = frlg_anims; nspec = sizeof frlg_anims / sizeof *frlg_anims; }
    for (i = 0; i < nspec; i++) {
        const AnimSpec *sp = &spec[i];
        uint32_t init, tab[16], tab2[16], steps[64];
        unsigned s, nsteps;
        int d, nd = sp->stagger ? sp->stagger : 1;
        if (symmap_lookup(sym, sp->init, &init) || (cb1 != (init | 0x08000001u) && cb2 != (init | 0x08000001u))) continue;
        anim_table(sp->table, sp->n, tab);
        if (sp->table2) anim_table(sp->table2, sp->n2, tab2);
        t->anim_counter = sp->counter;
        if (sp->sync) t->anim_sync = 1;
        for (d = 0; d < nd; d++) {
            char name[32];
            if (sp->stagger) snprintf(name, sizeof name, "%s_%d", sp->name, d);
            else snprintf(name, sizeof name, "%s", sp->name);
            if (sp->kind == AK_MAUVILLE) {                     /* step s of target d: (s - d) as a u16 */
                nsteps = sp->counter / sp->every;
                for (s = 0; s < nsteps; s++) {
                    unsigned a = (s - (unsigned)d) & 0xFFFFu;
                    steps[s] = a < sp->n ? tab[a] : tab2[a % sp->n2];
                }
            } else {                                           /* a table, shifted: target d's steps d later */
                int rot = sp->rot - (sp->stagger ? d : 0);
                nsteps = sp->n;
                for (s = 0; s < nsteps; s++) steps[s] = tab[(((int)s + rot) % (int)sp->n + (int)sp->n) % (int)sp->n];
            }
            anim_add(t, name, sp->tile + (unsigned)d * 4, sp->ntiles, sp->every, sp->phase + (unsigned)(sp->stagger ? d : 0), steps, nsteps);
        }
    }
}

static uint32_t done_ts[512]; static int ndone_ts;

static void write_tileset(uint32_t off, const Tileset *t, int secondary)
{
    const char *name = data_name(off, "Tileset");
    static const char *const ext[4] = { "png", "meta", "attr", "lua" };
    char rel[1400];
    uint8_t *out[4];
    size_t len[4];
    Tileset c = *t;
    int i;
    for (i = 0; i < ndone_ts; i++) if (done_ts[i] == off) return;
    if (ndone_ts < 512) done_ts[ndone_ts++] = off;
    c.anim = NULL; c.nanim = 0; c.anim_counter = 0; c.anim_sync = 0;
    tileset_anims(off, &c);
    for (i = 0; i < c.nanim; i++) {                            /* tiles only the animation fills (Sootopolis Gym's
                                                                  waterfall): the tileset grows, with the first frame */
        const TileAnim *a = &c.anim[i];
        if (a->tile + a->ntiles > c.ntiles) {
            uint8_t *px = calloc((size_t)(a->tile + a->ntiles) * 64 + 1, 1);
            if (!px) die("out of memory");
            memcpy(px, c.pix, (size_t)c.ntiles * 64);
            if (c.pix != t->pix) free(c.pix);
            c.pix = px; c.ntiles = (unsigned)a->tile + a->ntiles;
        }
    }
    for (i = 0; i < c.nanim; i++) {
        const TileAnim *a = &c.anim[i];
        if (c.pix != t->pix && a->tile + a->ntiles > t->ntiles) {    /* the new tiles show the first frame */
            unsigned q;
            for (q = 0; q < a->ntiles; q++)
                if (a->tile + q >= t->ntiles) memcpy(c.pix + ((size_t)a->tile + q) * 64, a->frames + ((size_t)a->seq[0] * a->ntiles + q) * 64, 64);
        }
    }
    if (tileset_encode(&c, secondary, out, len)) die("cannot encode a tileset");
    for (i = 0; i < 4; i++) {
        if (!out[i]) continue;                                 /* no tiles: no png */
        snprintf(rel, sizeof rel, "tilesets/%s.%s", name, ext[i]);
        put_file(rel, out[i], len[i]);
        free(out[i]);
    }
    for (i = 0; i < c.nanim; i++) {
        size_t n;
        uint8_t *png = tileanim_encode(&c, i, secondary, &n);
        if (!png) die("cannot encode tile animation");
        snprintf(rel, sizeof rel, "tilesets/%s.anim.%s.png", name, c.anim[i].name);
        put_file(rel, png, n);
        free(png);
    }
    tileset_anim_free(&c);
    if (c.pix != t->pix) free(c.pix);
}

/* ---- layouts and maps ------------------------------------------------------------- */

static uint32_t done_lay[1024]; static int ndone_lay;

static const char *write_layout(uint32_t lay, const Map *m)
{
    const char *name = data_name(lay, "Layout");
    static char keep[96];
    char rel[256];
    int i;
    Out *f;
    snprintf(keep, sizeof keep, "%s", name);
    for (i = 0; i < ndone_lay; i++) if (done_lay[i] == lay) return keep;
    if (ndone_lay < 1024) done_lay[ndone_lay++] = lay;
    snprintf(rel, sizeof rel, "layouts/%s.bin", keep);
    f = open_out(rel);
    for (i = 0; i < m->w * m->h; i++) { oputc(f, m->grid[i] & 0xFF); oputc(f, m->grid[i] >> 8); }
    close_out(f);
    snprintf(rel, sizeof rel, "layouts/%s.lua", keep);
    f = open_out(rel);
    oprintf(f, "return {\n  width = %d, height = %d,\n  border_width = %d, border_height = %d, border = {", m->w, m->h, m->bw, m->bh);
    for (i = 0; i < m->bw * m->bh; i++) oprintf(f, "%s0x%04X", i ? ", " : "", m->border[i]);
    oprintf(f, "},\n  primary = \"%s\",", data_name(ptr_at(lay + 0x10), "Tileset"));
    oprintf(f, " secondary = \"%s\",\n}\n", data_name(ptr_at(lay + 0x14), "Tileset"));
    close_out(f);
    write_tileset(ptr_at(lay + 0x10), &m->pri, 0);
    write_tileset(ptr_at(lay + 0x14), &m->sec, 1);
    return keep;
}

/* ---- overworld graphics ---------------------------------------------------------------------- */

static void put_png(const char *rel, const uint8_t *img, int w, int h, const uint32_t *pal)
{
    size_t n = 0;
    uint8_t *png = png_encode_indexed(img, (uint32_t)w, (uint32_t)h, pal, 16, 1, &n);
    if (!png) die("cannot encode png");
    put_file(rel, png, n);
    free(png);
}

static void palette_lua(Out *f, const char *key, const uint32_t *pal)
{
    int i;
    oprintf(f, "  %s = {", key);
    for (i = 0; i < 16; i++) { hexcol(f, pal[i]); oprintf(f, "%s", i < 15 ? "," : ""); }
    oprintf(f, "},\n");
}

/* frames side by side in one indexed PNG + a Lua sidecar */
static void write_strip(const char *base, const Sprite *s, int with_pal)
{
    char rel[300];
    uint8_t *img = calloc((size_t)s->w * s->nframes * s->h + 1, 1);
    Out *f;
    int fr, y;
    static const uint32_t grey[16] = {0xFF000000,0xFF111111,0xFF222222,0xFF333333,0xFF444444,0xFF555555,0xFF666666,0xFF777777,
                                      0xFF888888,0xFF999999,0xFFAAAAAA,0xFFBBBBBB,0xFFCCCCCC,0xFFDDDDDD,0xFFEEEEEE,0xFFFFFFFF};
    if (!img) die("out of memory");
    for (fr = 0; fr < s->nframes; fr++)
        for (y = 0; y < s->h; y++) memcpy(img + (size_t)y * s->w * s->nframes + (size_t)fr * s->w, s->frame[fr] + y * s->w, (size_t)s->w);
    snprintf(rel, sizeof rel, "%s.png", base);
    put_png(rel, img, s->w * s->nframes, s->h, with_pal ? s->pal : grey);
    free(img);
    snprintf(rel, sizeof rel, "%s.lua", base);
    f = open_out(rel);
    oprintf(f, "return {\n  width = %d, height = %d, frames = %d,\n", s->w, s->h, s->nframes);
    if (with_pal) palette_lua(f, "palette", s->pal);
    oprintf(f, "}\n");
    close_out(f);
}

static const char *obj_name(unsigned id)
{
    static char buf[32];
    size_t i;
    if (rom_family(&rom) != FAM_FRLG) {
        for (i = 0; i < HN(obj_gfx_names); i++) if (HT(obj_gfx_names)[i].id == (int)id) return HT(obj_gfx_names)[i].name;
    } else {
        for (i = 0; i < sizeof obj_gfx_names / sizeof *obj_gfx_names; i++) if (obj_gfx_names[i].id == (int)id) return obj_gfx_names[i].name;
    }
    snprintf(buf, sizeof buf, "OBJ_EVENT_GFX_%u", id);
    return buf;
}

static int write_overworld_gfx(void)
{
    int n = rom_object_gfx_count(&world), i, k, cnt = 0;
    DoorGfx *doors;
    Sprite s;
    Out *f;
    mkdirs("gfx"); mkdirs("gfx/objects"); mkdirs("gfx/field"); mkdirs("gfx/doors");
    f = open_out("gfx/objects/index.lua");
    oprintf(f, "-- object event graphics: the id is the number map objects use\nreturn {\n  count = %d,\n", n);
    for (i = 0; i < n; i++) {
        char base[160];
        if (rom_object_gfx(&world, (unsigned)i, &s)) { sprite_free(&s); continue; }
        snprintf(base, sizeof base, "gfx/objects/%s", obj_name((unsigned)i));
        write_strip(base, &s, 1);
        oprintf(f, "  {id = %d, name = \"%s\"},\n", i, obj_name((unsigned)i));
        sprite_free(&s);
        cnt++;
    }
    oprintf(f, "}\n");
    close_out(f);
    if (!rom_surf_blob(&world, &s)) write_strip("gfx/field/surf_blob", &s, 0);
    sprite_free(&s);

    n = rom_doors(&world, &doors);
    f = open_out("gfx/doors/index.lua");
    oprintf(f, "-- door animations: 3 frames, 16x16 or 16x32 (large); tile palettes are slots of the map's tilesets\nreturn {\n");
    for (i = 0; i < n; i++) {
        const DoorGfx *d = &doors[i];
        int fh = d->large ? 32 : 16, fr, part, t, y, x;
        uint8_t *img = calloc(48 * (size_t)fh, 1);
        char rel[64];
        static const uint32_t grey[16] = {0xFF000000,0xFF111111,0xFF222222,0xFF333333,0xFF444444,0xFF555555,0xFF666666,0xFF777777,
                                          0xFF888888,0xFF999999,0xFFAAAAAA,0xFFBBBBBB,0xFFCCCCCC,0xFFDDDDDD,0xFFEEEEEE,0xFFFFFFFF};
        if (!img) die("out of memory");
        for (fr = 0; fr < 3; fr++)
            for (part = 0; part < (d->large ? 2 : 1); part++)
                for (k = 0; k < 4; k++) {
                    t = fr * (d->large ? 8 : 4) + part * 4 + k;
                    for (y = 0; y < 8; y++) for (x = 0; x < 8; x++)
                        img[(part * 16 + (k >> 1) * 8 + y) * 48 + fr * 16 + (k & 1) * 8 + x] = d->tiles[t * 64 + y * 8 + x];
                }
        snprintf(rel, sizeof rel, "gfx/doors/door_%02d.png", i);
        put_png(rel, img, 48, fh, grey);
        free(img);
        oprintf(f, "  {metatile = 0x%03X, sound = %d, large = %s, image = \"door_%02d\", palettes = {", d->metatile, d->sound,
                d->large ? "true" : "false", i);
        for (k = 0; k < (d->large ? 8 : 4); k++) oprintf(f, "%s%d", k ? ", " : "", d->pal[k]);
        oprintf(f, "}},\n");
        free(d->tiles);
    }
    oprintf(f, "}\n");
    close_out(f);
    free(doors);
    return cnt;
}

/* ---- text ----------------------------------------------------------------------------------- */

static void write_text(void)
{
    TextRes *t = calloc(1, sizeof *t);
    uint8_t *img;
    uint32_t prev[16];
    Out *f;
    int c, x, y;
    if (!t || textres_rom(t, &world)) die("cannot read the font");
    mkdirs("gfx/font"); mkdirs("gfx/ui");
    if (!(img = calloc(GLYPH_W * 16 * GLYPH_H * 16, 1))) die("out of memory");
    for (c = 0; c < 256; c++)
        for (y = 0; y < GLYPH_H; y++)
            for (x = 0; x < GLYPH_W; x++) img[((c / 16) * GLYPH_H + y) * GLYPH_W * 16 + (c % 16) * GLYPH_W + x] = t->glyph[c][y * GLYPH_W + x];
    for (c = 0; c < 16; c++) prev[c] = 0xFFFFFFFFu;
    prev[1] = t->pal[2]; prev[2] = t->pal[3];                  /* preview: text and shadow colours */
    put_png("gfx/font/normal.png", img, GLYPH_W * 16, GLYPH_H * 16, prev);
    free(img);
    f = open_out("gfx/font/normal.lua");
    oprintf(f, "-- glyphs by character code (16 per row): 1 text, 2 shadow\nreturn {\n  cell_width = %d, cell_height = %d,\n  widths = {", GLYPH_W, GLYPH_H);
    for (c = 0; c < 256; c++) oprintf(f, "%s%s%d", c ? "," : "", c % 32 ? "" : "\n    ", t->width[c]);
    oprintf(f, "},\n}\n");
    close_out(f);
    put_png("gfx/ui/dialogue_frame.png", &t->frame[0][0], 240, 48, t->frame_pal);
    f = open_out("gfx/ui/dialogue_frame.lua");
    oprintf(f, "-- the dialogue frame over screen rows 112-159; index 0 shows the text background\nreturn {\n");
    palette_lua(f, "palette", t->frame_pal);
    oprintf(f, "}\n");
    close_out(f);
    f = open_out("gfx/ui/text.lua");
    oprintf(f, "-- text colours: 1 background, 2 text, 3 shadow\nreturn {\n");
    palette_lua(f, "palette", t->pal);
    oprintf(f, "}\n");
    close_out(f);
    free(t);
}

/* ---- data tables ---------------------------------------------------------------------- */

static const char *idn(const char *const *tab, size_t n, unsigned i, const char *prefix)
{
    static char buf[8][40];
    static int k;
    if (i < n && tab[i]) return tab[i];
    k = (k + 1) & 7;
    snprintf(buf[k], sizeof buf[k], "%s%u", prefix, i);
    return buf[k];
}
static int fam_rs(void) { return rom_family(&rom) != FAM_FRLG; }
static const char *species_id(unsigned i) { return fam_rs() ? idn(HT(species_ids), HN(species_ids), i, "SPECIES_") : idn(species_ids, N(species_ids), i, "SPECIES_"); }
static const char *move_id(unsigned i) { return fam_rs() ? idn(HT(move_ids), HN(move_ids), i, "MOVE_") : idn(move_ids, N(move_ids), i, "MOVE_"); }
static const char *item_id(unsigned i) { return fam_rs() ? idn(HT(item_ids), HN(item_ids), i, "ITEM_") : idn(item_ids, N(item_ids), i, "ITEM_"); }
static const char *ability_id(unsigned i) { return fam_rs() ? idn(HT(ability_ids), HN(ability_ids), i, "ABILITY_") : idn(ability_ids, N(ability_ids), i, "ABILITY_"); }
static const char *trainer_id(unsigned i) { return fam_rs() ? idn(HT(trainer_ids), HN(trainer_ids), i, "TRAINER_") : idn(trainer_ids, N(trainer_ids), i, "TRAINER_"); }
static const char *class_id(unsigned i) { return fam_rs() ? idn(HT(trainer_class_ids), HN(trainer_class_ids), i, "TRAINER_CLASS_") : idn(trainer_class_ids, N(trainer_class_ids), i, "TRAINER_CLASS_"); }
static const char *pic_id(unsigned i) { return fam_rs() ? idn(HT(trainer_pic_ids), HN(trainer_pic_ids), i, "TRAINER_PIC_") : idn(trainer_pic_ids, N(trainer_pic_ids), i, "TRAINER_PIC_"); }
static const char *mapsec_id(unsigned i) { return fam_rs() ? idn(HT(mapsec_ids), HN(mapsec_ids), i, "MAPSEC_") : idn(mapsec_ids, N(mapsec_ids), i, "MAPSEC_"); }
static const char *heal_id(unsigned i) { return fam_rs() ? idn(HT(heal_ids), HN(heal_ids), i, "HEAL_LOCATION_") : idn(heal_ids, N(heal_ids), i, "HEAL_LOCATION_"); }
static const char *type_id(unsigned i) { return idn(type_names, N(type_names), i, "TYPE_"); }

static int ostr_battle;
static void ostr(Out *f, const uint8_t *s, int max)    /* a game string as a Lua string literal */
{
    static char u[8192];
    const char *c;
    if (ostr_battle) text_to_utf8_battle(gen3_charmap(), s, (size_t)max, u, sizeof u);
    else text_to_utf8(gen3_charmap(), s, (size_t)max, u, sizeof u);
    oputc(f, '"');
    for (c = u; *c; c++) {
        if (*c == '\n') { oputc(f, '\\'); oputc(f, 'n'); continue; }
        if (*c == '\f') { oputc(f, '\\'); oputc(f, 'f'); continue; }
        if (*c == '\v') { oputc(f, '\\'); oputc(f, 'v'); continue; }
        if ((unsigned char)*c < 0x20) { oprintf(f, "\\%03d", (unsigned char)*c); continue; }
        if (*c == '"' || *c == '\\') oputc(f, '\\');
        oputc(f, *c);
    }
    oputc(f, '"');
}

#include "pack/scripts.inc"
#include "pack/sound.inc"
#include "pack/assets.inc"

static void write_texts(GameData *d)
{
    static const char *const lists[] = { "stat_names", "credits", "elevator_floors", "seagallop_destinations", "std_strings", "placeholders" };
    Out *f;
    int i, k, top = -1;
    mkdirs("text");
    f = open_out("text/strings.lua");
    oprintf(f, "-- single texts outside scripts, by their pret names (game text; {XX}: a control code)\nreturn {\n");
    for (i = 0; i < d->ntexts; i++) {
        const TextList *l = &d->texts[i];
        if (strchr(l->key, '/') || l->n != 1 || !l->s[0] || !strcmp(l->key, "placeholders")) continue;
        oprintf(f, "  %s = ", l->key); ostr(f, l->s[0], l->len[0]); oprintf(f, ",\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("text/battle.lua");
    oprintf(f, "-- battle messages by STRINGID\nreturn {\n");
    ostr_battle = 1;
    for (i = 0; i < d->ntexts; i++) {
        const TextList *l = &d->texts[i];
        if (strcmp(l->key, "battle")) continue;
        for (k = 0; k < l->n; k++) {
            if (!l->s[k]) continue;
            oprintf(f, "  %s = ", idn(battle_string_names, N(battle_string_names), (unsigned)k, "STRINGID_"));
            ostr(f, l->s[k], l->len[k]); oprintf(f, ",\n");
        }
    }
    oprintf(f, "}\n");
    ostr_battle = 0;
    close_out(f);

    f = open_out("text/lists.lua");
    oprintf(f, "-- text lists: credits are (title, names) per page; placeholders are {FD}{07}..{FD}{0D}\nreturn {\n");
    for (k = 0; k < (int)N(lists); k++)
        for (i = 0; i < d->ntexts; i++) {
            const TextList *l = &d->texts[i];
            int j;
            if (strcmp(l->key, lists[k])) continue;
            oprintf(f, "  %s = {\n", l->key);
            for (j = 0; j < l->n; j++) { oprintf(f, "    "); if (l->s[j]) ostr(f, l->s[j], l->len[j]); else oprintf(f, "false"); oprintf(f, ",\n"); }
            oprintf(f, "  },\n");
        }
    oprintf(f, "}\n");
    close_out(f);

    for (i = 0; i < d->ntexts; i++) if (!strncmp(d->texts[i].key, "multichoice/", 12) && atoi(d->texts[i].key + 12) > top) top = atoi(d->texts[i].key + 12);
    f = open_out("text/multichoice.lua");
    oprintf(f, "-- multichoice menus in id order: their texts\nreturn {\n");
    for (k = 0; k <= top; k++) {
        char key[32];
        const char *mid = fam_rs() ? idn(HT(multichoice_ids), HN(multichoice_ids), (unsigned)k, "MULTICHOICE_") : idn(multichoice_ids, N(multichoice_ids), (unsigned)k, "MULTICHOICE_");
        snprintf(key, sizeof key, "multichoice/%d", k);
        oprintf(f, "  { id = \"%s\"", mid);
        for (i = 0; i < d->ntexts; i++) {
            const TextList *l = &d->texts[i];
            int j;
            if (strcmp(l->key, key)) continue;
            for (j = 0; j < l->n; j++) { oprintf(f, ", "); if (l->s[j]) ostr(f, l->s[j], l->len[j]); else oprintf(f, "false"); }
        }
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);
}

static void write_data(void)
{
    GameData d;
    Out *f;
    int i, k;
    mkdirs("data");
    if (gamedata_from_rom(&world, &d)) die("cannot read the data tables");
    f = open_out("data/types.lua");
    oprintf(f, "-- type names and the type chart: attacker, defender, damage x10; \"foresight\" separates the entries Foresight ignores\nreturn {\n  names = {\n");
    for (i = 0; i < 32; i++) if (d.type_names[i][0] != 0xFF && type_names[i]) { oprintf(f, "    %s = ", type_id((unsigned)i)); ostr(f, d.type_names[i], 8); oprintf(f, ",\n"); }
    oprintf(f, "  },\n  chart = {\n");
    for (i = 0; i < d.nchart; i++) {
        if (d.chart[i][0] == 0xFE) { oprintf(f, "    \"foresight\",\n"); continue; }
        oprintf(f, "    { \"%s\", \"%s\", %d },\n", type_id(d.chart[i][0]), type_id(d.chart[i][1]), d.chart[i][2]);
    }
    oprintf(f, "  },\n}\n");
    close_out(f);

    f = open_out("data/items.lua");
    oprintf(f, "-- items in id order\nreturn {\n");
    for (i = 0; i < d.nitems; i++) {
        const ItemEntry *e = &d.items[i];
        oprintf(f, "  { id = \"%s\", name = ", item_id((unsigned)i)); ostr(f, e->name, 14);
        oprintf(f, ", price = %d, pocket = \"%s\"", e->price, idn(pocket_names, N(pocket_names), e->pocket, "POCKET_"));
        if (e->hold || e->hold_param) oprintf(f, ", hold = \"%s\", hold_param = %d", idn(hold_effect_names, N(hold_effect_names), e->hold, "HOLD_EFFECT_"), e->hold_param);
        if (e->desc) { oprintf(f, ",\n    description = "); ostr(f, e->desc, e->ndesc); }
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/trainer_classes.lua");
    oprintf(f, "-- trainer classes in id order: name, prize money factor, rival (shown with the rival's name), music\nreturn {\n");
    for (i = 0; i < d.nclasses; i++) {
        const TrainerClassEntry *c = &d.classes[i];
        oprintf(f, "  { id = \"%s\", name = ", class_id((unsigned)i)); ostr(f, c->name, 13);
        oprintf(f, ", money = %d%s, battle_music = \"%s\", battle_music_id = %d", c->money, c->rival ? ", rival = true" : "", song_name(c->battle_music), c->battle_music);
        oprintf(f, ", victory_music = \"%s\", victory_music_id = %d },\n", song_name(c->victory_music), c->victory_music);
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/trainer_pics.lua");
    {
        int npics = fam_rs() ? (int)HN(trainer_pic_ids) : (int)N(trainer_pic_ids);
        for (i = 0; i < d.ntrainers; i++) if (d.trainers[i].pic + 1 > npics) npics = d.trainers[i].pic + 1;
        oprintf(f, "-- trainer pictures in id order (the images follow with the battle graphics)\nreturn {\n");
        for (i = 0; i < npics; i++) oprintf(f, "  \"%s\",\n", pic_id((unsigned)i));
        oprintf(f, "}\n");
    }
    close_out(f);

    f = open_out("data/trainers.lua");
    oprintf(f, "-- trainers in id order; music: encounter music id (| 0x80 female); ai: AI flag bits\nreturn {\n");
    for (i = 0; i < d.ntrainers; i++) {
        const TrainerEntry *t = &d.trainers[i];
        oprintf(f, "  { id = \"%s\", class = \"%s\", name = ", trainer_id((unsigned)i), class_id(t->cls)); ostr(f, t->name, 12);
        oprintf(f, ", pic = \"%s\", music = %d", pic_id(t->pic), t->music);
        if (t->dbl) oprintf(f, ", double = true");
        if (t->ai_flags) oprintf(f, ", ai = %u", (unsigned)t->ai_flags);
        if (t->items[0] || t->items[1] || t->items[2] || t->items[3])
            oprintf(f, ", items = { \"%s\", \"%s\", \"%s\", \"%s\" }", item_id(t->items[0]), item_id(t->items[1]), item_id(t->items[2]), item_id(t->items[3]));
        if (t->nparty) {
            oprintf(f, ",\n    party = {\n");
            for (k = 0; k < t->nparty; k++) {
                const TrainerMon *m = &t->party[k];
                oprintf(f, "      { species = \"%s\", level = %d, iv = %d", species_id(m->species), m->level, m->iv);
                if (t->held_items) oprintf(f, ", item = \"%s\"", item_id(m->item));
                if (t->custom_moves) oprintf(f, ", moves = { \"%s\", \"%s\", \"%s\", \"%s\" }", move_id(m->moves[0]), move_id(m->moves[1]), move_id(m->moves[2]), move_id(m->moves[3]));
                oprintf(f, " },\n");
            }
            oprintf(f, "    }");
        }
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/encounters.lua");
    {
        static const char *const kinds[WILD_KINDS] = { "land", "water", "rock_smash", "fishing" };
        oprintf(f, "-- wild encounters per map (the first entry of a map counts): rate, then { min level, max level, species }\n");
        oprintf(f, "-- per slot. Slots: land 12, water 5, rock_smash 5, fishing 10 (old rod 2, good rod 3, super rod 5)\nreturn {\n");
        for (i = 0; i < d.nwild; i++) {
            const WildEntry *e = &d.wild[i];
            int q;
            oprintf(f, "  { map = \"%s\"", map_name(e->group, e->num));
            for (k = 0; k < WILD_KINDS; k++) {
                if (!e->area[k].n) continue;
                oprintf(f, ",\n    %s = { rate = %d", kinds[k], e->area[k].rate);
                for (q = 0; q < e->area[k].n; q++)
                    oprintf(f, ", { %d, %d, \"%s\" }", e->area[k].slot[q].min, e->area[k].slot[q].max, species_id(e->area[k].slot[q].species));
                oprintf(f, " }");
            }
            oprintf(f, " },\n");
        }
        oprintf(f, "}\n");
    }
    close_out(f);

    f = open_out("data/abilities.lua");
    oprintf(f, "return {\n");
    for (i = 0; i < d.nabilities; i++) { oprintf(f, "  { id = \"%s\", name = ", ability_id((unsigned)i)); ostr(f, d.ability_names[i], 14); oprintf(f, " },\n"); }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/moves.lua");
    oprintf(f, "-- target and flags are the Gen 3 bit fields\nreturn {\n");
    for (i = 0; i < d.nmoves; i++) {
        const MoveData *m = &d.moves[i].d;
        oprintf(f, "  { id = \"%s\", name = ", move_id((unsigned)i)); ostr(f, d.moves[i].name, 14);
        oprintf(f, ", effect = \"%s\", power = %d, type = \"%s\", accuracy = %d, pp = %d, chance = %d, target = %d, priority = %d, flags = %d },\n",
                idn(effect_names, N(effect_names), m->effect, "EFFECT_"), m->power, type_id(m->type), m->accuracy, m->pp, m->sec_chance, m->target, m->priority, (uint8_t)m->flags);
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/experience.lua");
    oprintf(f, "-- experience needed for levels 0..100 per growth rate\nreturn {\n");
    for (i = 0; i < 8; i++) {
        if (!growth_names[i]) continue;
        oprintf(f, "  %s = {", growth_names[i]);
        for (k = 0; k <= 100; k++) oprintf(f, "%s%u", k ? ", " : " ", (unsigned)d.exp[i][k]);
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/teachable.lua");
    oprintf(f, "-- moves taught by TM/HM (in TM order, HMs last) and by move tutors\nreturn {\n  tm = {");
    for (i = 0; i < d.ntm; i++) oprintf(f, "%s\"%s\"", i ? ", " : " ", move_id(d.tm_moves[i]));
    oprintf(f, " },\n  tutor = {");
    for (i = 0; i < d.ntutor; i++) oprintf(f, "%s\"%s\"", i ? ", " : " ", move_id(d.tutor_moves[i]));
    oprintf(f, " },\n}\n");
    close_out(f);

    f = open_out("data/species.lua");
    oprintf(f, "-- species in id order; evolutions: method, parameter (level, item or 0), target\nreturn {\n");
    for (i = 0; i < d.nspecies; i++) {
        const SpeciesEntry *e = &d.species[i];
        const SpeciesData *sd = &e->d;
        oprintf(f, "  { id = \"%s\", name = ", species_id((unsigned)i)); ostr(f, e->name, 12);
        if (e->national) oprintf(f, ", national = %d", e->national);
        oprintf(f, ",\n    base = { %d, %d, %d, %d, %d, %d }", sd->base[0], sd->base[1], sd->base[2], sd->base[3], sd->base[4], sd->base[5]);
        oprintf(f, ", types = { \"%s\", \"%s\" }", type_id(sd->types[0]), type_id(sd->types[1]));
        oprintf(f, ", catch_rate = %d, exp_yield = %d, growth = \"%s\",\n", sd->catch_rate, sd->exp_yield, idn(growth_names, N(growth_names), sd->growth, "GROWTH_"));
        oprintf(f, "    ev_yield = { %d, %d, %d, %d, %d, %d }", sd->ev_yield[0], sd->ev_yield[1], sd->ev_yield[2], sd->ev_yield[3], sd->ev_yield[4], sd->ev_yield[5]);
        oprintf(f, ", items = { \"%s\", \"%s\" }, gender = %d, egg_cycles = %d, friendship = %d,\n", item_id(sd->items[0]), item_id(sd->items[1]), sd->gender, sd->egg_cycles, sd->friendship);
        oprintf(f, "    egg_groups = { \"%s\", \"%s\" }", idn(egg_group_names, N(egg_group_names), sd->egg_groups[0], "EGG_GROUP_"), idn(egg_group_names, N(egg_group_names), sd->egg_groups[1], "EGG_GROUP_"));
        oprintf(f, ", abilities = { \"%s\", \"%s\" }, safari_flee = %d", ability_id(sd->abilities[0]), ability_id(sd->abilities[1]), sd->safari_flee);
        if (e->has_battle_base) oprintf(f, ",\n    battle_base = { %d, %d, %d, %d, %d, %d }", e->battle_base[0], e->battle_base[1], e->battle_base[2], e->battle_base[3], e->battle_base[4], e->battle_base[5]);
        if (e->nlearn) {
            oprintf(f, ",\n    learnset = {");
            for (k = 0; k < e->nlearn; k++) oprintf(f, "%s{ %d, \"%s\" }", k ? ", " : " ", e->learnset[k] >> 9, move_id(e->learnset[k] & 0x1FF));
            oprintf(f, " }");
        }
        if (i < d.nevo) {
            int any = 0;
            for (k = 0; k < 5; k++) {
                const Evolution *ev = &e->evo[k];
                const char *param;
                char num[16];
                if (!ev->method && !ev->param && !ev->target) continue;
                if (ev->method == 6 || ev->method == 7) param = item_id(ev->param);   /* EVO_TRADE_ITEM, EVO_ITEM */
                else { snprintf(num, sizeof num, "%u", ev->param); param = num; }
                oprintf(f, "%s{ \"%s\", %s%s%s, \"%s\" }", any ? ", " : ",\n    evolutions = { ", idn(evo_names, N(evo_names), ev->method, "EVO_"),
                        param == num ? "" : "\"", param, param == num ? "" : "\"", species_id(ev->target));
                any = 1;
            }
            if (any) oprintf(f, " }");
        }
        {
            int any = 0;
            for (k = 0; k < d.ntm && k < 64; k++) if ((e->tm[k / 8] >> (k % 8)) & 1) { oprintf(f, "%s\"%s\"", any ? ", " : ",\n    tm = { ", move_id(d.tm_moves[k])); any = 1; }
            if (any) oprintf(f, " }");
            any = 0;
            for (k = 0; k < d.ntutor; k++) if ((e->tutors >> k) & 1) { oprintf(f, "%s\"%s\"", any ? ", " : ",\n    tutor = { ", move_id(d.tutor_moves[k])); any = 1; }
            if (any) oprintf(f, " }");
        }
        if (e->negg) {
            oprintf(f, ",\n    egg_moves = {");
            for (k = 0; k < e->negg; k++) oprintf(f, "%s\"%s\"", k ? ", " : " ", move_id(e->egg_moves[k]));
            oprintf(f, " }");
        }
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);
    f = open_out("data/pokedex.lua");
    oprintf(f, "-- Pokédex entries by national number (entry 1 = number 0): category, height (dm), weight (hg), text\nreturn {\n");
    for (i = 0; i < d.ndex; i++) {
        const DexEntry *e = &d.dex[i];
        oprintf(f, "  { category = "); ostr(f, e->category, 13);
        oprintf(f, ", height = %d, weight = %d", e->height, e->weight);
        if (e->text) { oprintf(f, ",\n    text = "); ostr(f, e->text, e->ntext); }
        if (e->text2) { oprintf(f, ",\n    text2 = "); ostr(f, e->text2, e->ntext2); }
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/heal_locations.lua");
    oprintf(f, "-- heal locations from id 1: where Fly and Teleport land; respawn: where a whiteout returns to\nreturn {\n");
    for (i = 0; i < d.nheal; i++) {
        const HealEntry *e = &d.heal[i];
        oprintf(f, "  { id = \"%s\", map = \"%s\", x = %d, y = %d", heal_id((unsigned)i + 1), map_name(e->group, e->num), e->x, e->y);
        if (e->respawn_group >= 0) oprintf(f, ", respawn = \"%s\"", map_name(e->respawn_group, e->respawn_num));
        oprintf(f, " },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/map_sections.lua");
    {
        int top = 0;
        for (i = 0; i < 256; i++) if (d.mapsec_names && d.mapsec_names[i][0] != 0xFF) top = i + 1;
        oprintf(f, "-- region map sections in id order (the maps' mapsec): name\nreturn {\n");
        for (i = 0; i < top; i++) {
            oprintf(f, "  { id = \"%s\"", mapsec_id((unsigned)i));
            if (d.mapsec_names[i][0] != 0xFF) { oprintf(f, ", name = "); ostr(f, d.mapsec_names[i], 24); }
            oprintf(f, " },\n");
        }
        oprintf(f, "}\n");
    }
    close_out(f);

    f = open_out("data/trades.lua");
    oprintf(f, "-- in-game trades: the mon received (species, nickname, IVs, OT, ...) and the species wanted for it\nreturn {\n");
    for (i = 0; i < d.ntrades; i++) {
        const TradeEntry *e = &d.trades[i];
        oprintf(f, "  { species = \"%s\", nickname = ", species_id(e->species)); ostr(f, e->nick, 11);
        oprintf(f, ", wanted = \"%s\",\n    ivs = { %d, %d, %d, %d, %d, %d }, second_ability = %s, personality = %u, item = \"%s\",\n",
                species_id(e->wanted), e->ivs[0], e->ivs[1], e->ivs[2], e->ivs[3], e->ivs[4], e->ivs[5], e->second_ability ? "true" : "false",
                (unsigned)e->personality, item_id(e->item));
        oprintf(f, "    ot_name = "); ostr(f, e->ot_name, 11);
        oprintf(f, ", ot_id = %u, ot_gender = %d, contest = { %d, %d, %d, %d, %d }, sheen = %d, mail = %d },\n",
                (unsigned)e->ot_id, e->ot_gender, e->contest[0], e->contest[1], e->contest[2], e->contest[3], e->contest[4], e->sheen, e->mail);
    }
    oprintf(f, "}\n");
    close_out(f);

    f = open_out("data/rematches.lua");
    oprintf(f, "-- VS Seeker rematches: the trainer's tiers (\"skip\": no battle at that tier) and the map\nreturn {\n");
    for (i = 0; i < d.nrematches; i++) {
        const RematchEntry *e = &d.rematches[i];
        oprintf(f, "  { map = \"%s\", trainers = {", map_name(e->group, e->num));
        for (k = 0; k < 6 && e->trainers[k]; k++) {
            if (e->trainers[k] == 0xFFFF) oprintf(f, "%s\"skip\"", k ? ", " : " ");
            else oprintf(f, "%s\"%s\"", k ? ", " : " ", trainer_id(e->trainers[k]));
        }
        oprintf(f, " } },\n");
    }
    oprintf(f, "}\n");
    close_out(f);

    write_texts(&d);
    printf("  data: %d species, %d moves, %d abilities, %d items, %d trainers, %d encounter tables\n", d.nspecies, d.nmoves, d.nabilities, d.nitems, d.ntrainers, d.nwild);
    gamedata_free(&d);
}

static const char *const dir_names[] = {"none", "south", "north", "west", "east", "dive", "emerge"};

/* ", script = \"Label\"" for a script pointer (nothing for none) */
#define LREF(p) (script_label(p) ? ", script = \"" : ""), (script_label(p) ? script_label(p) : ""), (script_label(p) ? "\"" : "")

static void write_map(int group, int num, const Map *m, Out *index)
{
    uint32_t hdr = m->header_off, lay = ptr_at(hdr), cn = ptr_at(hdr + 0x0C);
    const char *layout = write_layout(lay, m);
    char rel[256], id[96];                                     /* map_name's buffers rotate: keep our own copy */
    int i;
    Out *f;
    snprintf(id, sizeof id, "%s", map_name(group, num));
    snprintf(rel, sizeof rel, "maps/%s.lua", id);
    f = open_out(rel);
    oprintf(f, "return {\n  id = \"%s\", group = %d, num = %d, layout = \"%s\",\n", id, group, num, layout);
    oprintf(f, "  music = \"%s\", music_id = %d, mapsec = %d, cave = %d, weather = %d, map_type = %d, floor = %d, battle_scene = %d,\n",
            song_name(m->music), m->music, m->mapsec, m->cave, m->weather, m->map_type, m->floor, m->battle_scene);
    oprintf(f, "  allow_bike = %s, allow_escape = %s, allow_run = %s, show_name = %d,\n",
            m->allow_bike ? "true" : "false", m->allow_escape ? "true" : "false", m->allow_run ? "true" : "false", m->show_name);
    {
        int k;
        for (k = 0; k < nsmaps; k++)
            if (smaps[k].group == group && smaps[k].num == num && smaps[k].table) oprintf(f, "  map_scripts = \"%s\",\n", smaps[k].tname);
    }
    oprintf(f, "  connections = {\n");
    if (cn != 0xFFFFFFFFu) {                                   /* all of them, dive/emerge included */
        int n = (int)rom_u32(&rom, cn);
        uint32_t list = ptr_at(cn + 4);
        for (i = 0; i < n && i < 16 && list != 0xFFFFFFFFu; i++) {
            uint32_t c = list + (uint32_t)i * 12;
            unsigned d = rom.data[c];
            oprintf(f, "    {dir = \"%s\", offset = %d, map = \"%s\"},\n", d < 7 ? dir_names[d] : "none",
                    (int)(int32_t)rom_u32(&rom, c + 4), map_name(rom.data[c + 8], rom.data[c + 9]));
        }
    }
    oprintf(f, "  },\n  objects = {\n");
    for (i = 0; i < m->nobj; i++) {
        const ObjectEvent *o = &m->obj[i];
        oprintf(f, "    {id = %d, gfx = %d, x = %d, y = %d, elevation = %d, movement = %d, range_x = %d, range_y = %d, "
                   "trainer_type = %d, trainer_range = %d, reveal_flag = %d, flag = %d%s%s%s},\n",
                o->local_id, o->gfx, o->x, o->y, o->elevation, o->movement, o->range_x, o->range_y,
                o->trainer_type, o->trainer_range, o->reveal_flag, o->flag, LREF(o->script));
    }
    oprintf(f, "  },\n  warps = {\n");
    for (i = 0; i < m->nwarp; i++) {
        const WarpEvent *w = &m->warp[i];
        oprintf(f, "    {x = %d, y = %d, elevation = %d, map = \"%s\", warp = %d},\n", w->x, w->y, w->elevation,
                w->group == 0x7F ? "MAP_DYNAMIC" : map_name(w->group, w->num), w->warp_id);
    }
    oprintf(f, "  },\n  triggers = {\n");
    for (i = 0; i < m->ncoord; i++)
        oprintf(f, "    {x = %d, y = %d, var = %d, value = %d%s%s%s},\n", m->coord[i].x, m->coord[i].y,
                m->coord[i].var, m->coord[i].value, LREF(m->coord[i].script));
    oprintf(f, "  },\n  signs = {\n");
    for (i = 0; i < m->nbg; i++)
        if (m->bg[i].kind <= 4)
            oprintf(f, "    {x = %d, y = %d, elevation = %d, kind = %d%s%s%s},\n", m->bg[i].x, m->bg[i].y,
                    m->bg[i].elevation, m->bg[i].kind, LREF(m->bg[i].script));
        else oprintf(f, "    {x = %d, y = %d, elevation = %d, kind = %d, data = 0x%08X},\n", m->bg[i].x, m->bg[i].y,
                     m->bg[i].elevation, m->bg[i].kind, (unsigned)m->bg[i].script);
    oprintf(f, "  },\n}\n");
    close_out(f);
    oprintf(index, "  {group = %d, num = %d, id = \"%s\"},\n", group, num, id);
}

static int pack_main(int argc, char **argv)
{
    const char *err = NULL, *mapdir = argc > 3 ? argv[3] : "data/";
    char hack_refs[1100] = "";
    int g, n, nmaps = 0;
    Out *f;
    if (argc < 3) { fprintf(stderr, "usage: ember-pack ROM OUTFILE.ember|OUTDIR [SYMBOL_MAP_DIR]\n"); return 2; }
    if (rom_load(&rom, argv[1], &err)) die(err ? err : "cannot read the ROM");
    if (!rom.profile) {                                      /* a ROM hack? match its code against FireRed (USA) */
        size_t np, ml = strlen(mapdir);
        const RomProfile *pr = rom_profiles(&np);
        int m;
        if (strstr(mapdir, ".map")) { const char *sl = strrchr(mapdir, '/'); ml = sl ? (size_t)(sl - mapdir + 1) : 0; }   /* a map file: its folder */
        snprintf(hack_refs, sizeof hack_refs, "%.*s%sfirered_us_rev0.refs", (int)ml, mapdir, ml && mapdir[ml - 1] != '/' ? "/" : "");
        m = symmap_refs_match(hack_refs, rom.data, rom.size);
        if (m < 600) die(m ? "unknown ROM (not close enough to FireRed USA Rev 0)" : "unknown ROM (supported: Pokemon FireRed / LeafGreen / Ruby)");
        rom.profile = &pr[0]; rom.hack = 1;
        printf("ROM hack \"%s\" (%s): %d.%d%% of the code matches %s\n", rom.title, rom.code, m / 10, m % 10, pr[0].name);
    }
    if (!(sym = symmap_open(mapdir, &rom))) die("no symbol map for this ROM");
    if (rom.hack) printf("  %d tables moved by the hack\n", symmap_follow_refs(sym, hack_refs, rom.data, rom.size, 1));
    if (rom_world_init(&world, &rom, sym, &err)) die(err);
    snprintf(out, sizeof out, "%s", argv[2]);
    {
        size_t l = strlen(out);
        if (l > 6 && !strcmp(out + l - 6, ".ember")) { if (!(zw = zip_create(out))) die("cannot create the pack file"); }
        else { MKDIR(out); mkdirs("maps"); mkdirs("layouts"); mkdirs("tilesets"); }
    }

    {
        uint32_t starts[64];
        int ngroups, i;
        for (ngroups = 0; ngroups < 64; ngroups++) {           /* the group arrays lie before gMapGroups */
            uint32_t p = ptr_at(world.map_groups + (uint32_t)ngroups * 4);
            if (p == 0xFFFFFFFFu || p >= world.map_groups) break;
            starts[ngroups] = p;
        }
        smaps = calloc(64 * 256, sizeof *smaps);
        for (g = 0; g < ngroups; g++) {
            uint32_t end = world.map_groups;
            for (i = 0; i < ngroups; i++) if (starts[i] > starts[g] && starts[i] < end) end = starts[i];
            for (n = 0; starts[g] + (uint32_t)n * 4 < end && n < 256; n++) {
                Map m;
                if (rom_map_load(&world, g, n, &m)) break;
                map_free(&m);
                smaps[nsmaps].group = g; smaps[nsmaps].num = n; nsmaps++;
            }
        }
    }
    scripts_discover();
    f = open_out("maps/index.lua");
    oprintf(f, "-- all maps of the pack: group/num are the save game's map ids\nreturn {\n");
    {
        int i;
        for (i = 0; i < nsmaps; i++) {
            Map m;
            if (rom_map_load(&world, smaps[i].group, smaps[i].num, &m)) continue;
            write_map(smaps[i].group, smaps[i].num, &m, f);
            map_free(&m);
            nmaps++;
        }
    }
    oprintf(f, "}\n");
    close_out(f);

    /* every layout of the ROM's layout table, by index (setmaplayoutindex swaps a map's layout for one of them,
       e.g. the Cave of Origin's lava or water), and layouts/index.lua: index -> name */
    {
        uint32_t tab, end = 0xFFFFFFFFu, o;
        size_t k;
        if (!symmap_lookup(sym, "gMapLayouts", &tab)) {
            for (k = 0; k < symmap_count(sym); k++) {
                uint32_t so;
                symmap_entry(sym, k, &so);
                if (so > tab && so < end) end = so;
            }
            if (end == 0xFFFFFFFFu || end - tab > 4 * 1024) end = tab + 4 * 1024;
            f = open_out("layouts/index.lua");
            oprintf(f, "-- the ROM's layout table: index (setmaplayoutindex) -> layout\nreturn {\n");
            for (o = tab; o + 4 <= end; o += 4) {
                uint32_t lay = ptr_at(o);
                Map m;
                if (lay == 0xFFFFFFFFu) { oprintf(f, "  false,\n"); continue; }
                if (rom_layout_load(&world, lay, &m)) { oprintf(f, "  false,\n"); continue; }
                oprintf(f, "  \"%s\",\n", write_layout(lay, &m));
                map_free(&m);
            }
            oprintf(f, "}\n");
            close_out(f);
        }
    }
    f = open_out("manifest.lua");
    {
        const Map *dummy = NULL; (void)dummy;
        int frlg = rom_family(&rom) == FAM_FRLG, de = rom.profile->lang == LANG_DE;
        oprintf(f, "-- built by ember-pack from %s; contains the ROM's content: local use only, do not distribute\n", rom.profile->name);
        oprintf(f, "return {\n  format = 1, packer = %d,\n  name = \"%s\", lang = \"%s\",\n", EMBER_PACKER, rom.profile->name, de ? "de" : "en");
        oprintf(f, "  source = { code = \"%s\", revision = %d, sha1 = \"%s\" },\n", rom.code, rom.revision, rom.sha1);
        oprintf(f, "  engine = { code = \"%s\", revision = %d },   -- the game the engine plays it as\n", rom.profile->code, rom.profile->revision);
        oprintf(f, "  limits = { tiles_primary = %d, metatiles_primary = %d, metatiles_total = 1024, pals_primary = %d, pals_total = %d },\n",
                frlg ? 640 : 512, frlg ? 640 : 512, frlg ? 7 : 6, frlg ? 13 : rom_family(&rom) == FAM_E ? 13 : 12);
        if (frlg) oprintf(f, "  start = { map = \"MAP_PALLET_TOWN_PLAYERS_HOUSE_2F\", x = 6, y = 6, facing = \"north\" },\n");
        else oprintf(f, "  start = { map = \"MAP_INSIDE_OF_TRUCK\", facing = \"south\" },\n");
        oprintf(f, "}\n");
    }
    close_out(f);
    {
        int nobj = write_overworld_gfx();
        write_text();
        write_data();
        write_scripts();
        write_sound();
        write_assets();
        printf("  %d object graphics, surf blob, doors\n", nobj);
    }
    if (zw && zip_finish(zw)) die("cannot write the pack file");
    printf("%s: %d maps, %d layouts, %d tilesets, %d files -> %s\n", rom.profile->name, nmaps, ndone_lay, ndone_ts, nfiles, out);
    symmap_free(sym); rom_free(&rom);
    return 0;
}

#ifdef EMBER_PACK_LIB
int ember_pack_build(const char *rom_path, const char *out_path, const char *map_dir, char *err, size_t errn)
{
    char *argv[4];
    argv[0] = (char *)"ember-pack"; argv[1] = (char *)rom_path; argv[2] = (char *)out_path; argv[3] = (char *)map_dir;
    if (setjmp(die_jmp)) {
        snprintf(err, errn, "%s", die_msg);
        if (zw) zw = NULL;                                     /* the half-written file is removed below */
        remove(out_path);
        return -1;
    }
    return pack_main(4, argv) ? -1 : 0;
}
#else
int main(int argc, char **argv) { return pack_main(argc, argv); }
#endif
