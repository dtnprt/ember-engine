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

/* a tile animation (water, flowers, fountains): every `every` ticks of the tileset's counter, at `phase`, frame
   seq[(counter / every) % nseq] is copied over tiles tile..tile+ntiles-1 (numbered within the tileset) */
typedef struct {
    char      name[32];
    uint16_t  tile, ntiles, every, phase;
    uint8_t   nseq, nframes, seq[64];
    uint8_t  *frames;              /* nframes * ntiles * 64 bytes, 8bpp indices */
} TileAnim;

typedef struct {
    uint8_t  *pix;                 /* 8bpp palette indices, 64 bytes per 8x8 tile */
    unsigned  ntiles;
    uint32_t  pal[16][16];         /* RGBA (R in the low byte), colour 0 = transparent flag handled by index */
    uint16_t *meta;                /* metatiles: u16[8] each (2 layers x 4 tiles) */
    uint32_t *attr;                /* per metatile, engine layout: behaviour (0-8), encounter (24-26), layer type (29-30) */
    unsigned  nmeta;
    TileAnim *anim;                /* tile animations (packs only), anim_counter: the counter wraps there */
    int       nanim, anim_applied, anim_sync;   /* sync: a secondary tileset's counter starts at the primary's */
    unsigned  anim_counter;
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
    int         dive_group, dive_num, emerge_group, emerge_num;   /* Hoenn: the map below / above (-1 none) */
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
    int      w, h, nframes;
    uint8_t *frame[9];             /* w*h 8bpp indices, 0 = transparent */
    uint32_t pal[16];
    int      loaded, ok;
} Sprite;

/* a door animation: 3 frames of 16x16 (small) or 16x32 (large) as 8x8 tiles in the GBA's order (frame f,
   part p, tile k at f*4*(large+1) + p*4 + k), each tile drawn with a palette slot of the map's tilesets */
typedef struct {
    uint16_t metatile;
    uint8_t  sound, large;
    uint8_t *tiles;                /* 64 bytes (8bpp indices) per tile */
    int      ntiles;
    uint8_t  pal[8];
} DoorGfx;

typedef struct {
    const Rom    *rom;
    const Rom    *code;                    /* script memory: the bytecode, texts and movement lists scripts point at
                                              (0x08xxxxxx); the ROM itself, or the pack's script runtime */
    const SymMap *sym;
    const Rom    *sound;                   /* sound memory for the MP2K player: the ROM, or a pack's (pack_sound) */
    uint32_t      sound_table;             /* its song table */
    const Rom    *assets;                  /* named assets (src/assets.inc): the ROM, or a pack's (pack_assets) */
    uint32_t      map_groups, gfx_info_ptrs, sprite_pals, song_table;
    uint32_t      tile_bits;               /* RS/E: sTileBitAttributes, 0 if none */
    struct Pack  *pack;                    /* maps come from this game pack if set (pack.h) */
    struct GameData *data;                 /* game data tables, loaded on first use (gamedata.h) */
} World;

/* an event script by its label (pret name), as a script address (0x08xxxxxx); 0 if there is none */
/* a world for a game pack alone: no ROM data, no symbol map (stub from pack_rom_stub) */
void world_init_pack(World *w, const Rom *stub, struct Pack *p);

/* offset of a named asset (src/assets.inc) in w->assets, 0 if none */
uint32_t world_asset(const World *w, const char *name);
uint32_t world_script(const World *w, const char *label);
int      map_load(const World *w, int group, int num, Map *m);
int      map_set_layout(const World *w, Map *m, int index);   /* setmaplayoutindex: another layout of the ROM's table */
/* overworld graphics: object sprites (0 if loaded), the surf blob (no palette: drawn with the player's),
   the door animations (malloc'd list, returns the count) */
int      world_object_gfx(const World *w, unsigned gfx, Sprite *s);
int      world_object_gfx_count(const World *w);
int      world_surf_blob(const World *w, Sprite *s);
int      world_doors(const World *w, DoorGfx **doors);
void     sprite_free(Sprite *s);
void     map_free(Map *m);
void     tileset_anim_free(Tileset *t);
void     tileset_anim_apply(Tileset *t, unsigned counter, int all);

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
