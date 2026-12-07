#ifndef WORLD_H
#define WORLD_H
#include "rom.h"
#include "symmap.h"
#include <stdint.h>

#define NUM_TILES_PRIMARY     640
#define NUM_TILES_TOTAL       1024
#define NUM_METATILES_PRIMARY 640
#define NUM_PALS_PRIMARY      7
#define NUM_PALS_TOTAL        13

enum { DIR_NONE, DIR_SOUTH, DIR_NORTH, DIR_WEST, DIR_EAST };     /* same numbering as MapConnection */
enum { LAYER_NORMAL, LAYER_COVERED, LAYER_SPLIT };

typedef struct {
    uint8_t  *pix;                 /* 8bpp palette indices, 64 bytes per 8x8 tile */
    unsigned  ntiles;
    uint32_t  pal[16][16];         /* RGBA (R in the low byte), colour 0 = transparent flag handled by index */
    uint16_t *meta;                /* metatiles: u16[8] each (2 layers x 4 tiles) */
    uint32_t *attr;                /* per metatile, engine layout: behaviour (0-8), encounter (24-26), layer type (29-30) */
    unsigned  nmeta;
} Tileset;

typedef struct { int dir, offset, group, num, w, h; uint16_t *grid; } Connection;
typedef struct {
    uint8_t  local_id, gfx, movement, range_x, range_y, trainer_type, trainer_range, elevation;
    uint16_t reveal_flag;                 /* boulders: flag cleared when it falls through a hole (shown on the floor below) */
    int16_t  x, y; uint32_t script; uint16_t flag;
} ObjectEvent;
typedef struct { int16_t x, y; uint8_t elevation, warp_id, num, group; } WarpEvent;

typedef struct { int16_t x, y; uint8_t elevation, kind; uint32_t script; } BgEvent;

typedef struct {
    const Rom  *rom;
    int         group, num;
    int         w, h;
    uint16_t   *grid;
    uint16_t    border[16]; int bw, bh;
    Tileset     pri, sec;
    int         nconn;  Connection conn[8];
    int         nobj;   ObjectEvent obj[64];
    int         nwarp;  WarpEvent warp[64];      /* Saffron gym: 33 */
    int         ncoord; struct { int16_t x, y; uint16_t var, value; uint32_t script; } coord[64];   /* Route 23: 42 */
    int         nbg;    BgEvent bg[64];
    uint16_t    music;
    uint32_t    header_off;                /* ROM backend only; going away */
    uint32_t    map_scripts;               /* ROM address of the map script table (until scripts are Lua) */
    uint8_t     mapsec, cave, weather, map_type, floor, battle_scene;
    uint8_t     allow_bike, allow_escape, allow_run, show_name;
    /* per engine family: FireRed 640/1024 tiles, 640 primary metatiles, 7/13 palettes, u32 attributes;
       Ruby/Sapphire/Emerald 512/1024, 512, 6/12 (E 6/13), u16 attributes */
    int         prim_tiles, prim_meta, total_meta, prim_pals, total_pals, attr16;
    uint32_t    tile_bits;                 /* RS/E sTileBitAttributes (wild encounter / surfable per behaviour) */
} Map;

typedef struct {
    const Rom    *rom;
    const SymMap *sym;
    uint32_t      map_groups, gfx_info_ptrs, sprite_pals, song_table;
    uint32_t      tile_bits;               /* RS/E: sTileBitAttributes, 0 if none */
    struct Pack  *pack;                    /* maps come from this game pack if set (pack.h) */
} World;

int      world_init(World *w, const Rom *rom, const SymMap *sym, const char **err);
int      map_load(const World *w, int group, int num, Map *m);
void     map_free(Map *m);

/* Raw map block (metatile | collision<<10 | elevation<<12) at map coordinates; follows
 * connections for coordinates outside the map. Returns 0xFFFF if undefined. */
uint16_t map_block(const Map *m, int x, int y);
/* Metatile id to draw at (x,y): block lookup, falling back to the map border. */
unsigned map_draw_id(const Map *m, int x, int y);
uint32_t map_attr(const Map *m, unsigned metatile);
const uint16_t *map_metatile(const Map *m, unsigned metatile);   /* 8 tile entries, NULL if out of range */
/* Resolve a position outside the map into the connected map; returns the connection index or -1. */
int      map_connection_at(const Map *m, int x, int y, int *nx, int *ny);
#endif
