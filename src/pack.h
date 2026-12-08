#ifndef PACK_H
#define PACK_H
/* Game packs (docs/pack-format.md): reading a pack folder. Shared by the engine, ember-pack and the editor. */
#include "world.h"
#include "text.h"

typedef struct Pack Pack;

Pack *pack_open(const char *dir, const char **err);
void  pack_close(Pack *p);
const char *pack_dir(const Pack *p);
uint8_t *pack_read(const Pack *p, const char *rel, size_t *len);   /* a file of the pack, malloc'd; NULL if missing */
int   pack_reload_maps(Pack *p);
int   pack_tileset(Pack *p, const char *name, Tileset *t);   /* tilesets/<name>.*, loaded as the game does */
void  tileset_free(Tileset *t);
int   tileset_encode(const Tileset *t, int secondary, uint8_t *out[4], size_t len[4]);   /* .png .meta .attr .lua */
uint8_t *tileanim_encode(const Tileset *t, int k, int secondary, size_t *len);   /* tilesets/<name>.anim.<anim>.png */
const char *pack_behavior_name(unsigned id);           /* MB_* name of an engine behaviour id, or NULL */
int   pack_behavior_id(const char *name);              /* -1 if unknown */
int   pack_file_count(const Pack *p);                  /* the files of a .ember, in name order (0 for a folder) */
const char *pack_file_name(const Pack *p, int i);                       /* reads maps/index.lua again (after a new map was written) */
/* replaces or adds files (paths relative to the pack); a .ember is rewritten (other entries copied as they are) */
int   pack_write(Pack *p, int n, const char *const *names, const uint8_t *const *data, const size_t *lens, const char **err);

/* maps: by save game id (group/num) or by name */
int   pack_map_load(Pack *p, const World *w, int group, int num, Map *m);
int   pack_layout_set(Pack *p, Map *m, int index);         /* setmaplayoutindex */
int   pack_map_find(const Pack *p, const char *id, int *group, int *num);
const char *pack_map_id(const Pack *p, int group, int num);
int   pack_map_count(const Pack *p);

/* overworld graphics (see world.h) */
int   pack_object_gfx(Pack *p, unsigned gfx, Sprite *s);
int   pack_object_gfx_count(Pack *p);
int   pack_surf_blob(Pack *p, Sprite *s);
int   pack_doors(Pack *p, DoorGfx **doors);

/* font, dialogue frame and text colours (gfx/font, gfx/ui) */
int   pack_text(Pack *p, TextRes *t);
struct GameData;
int   pack_gamedata(Pack *p, struct GameData *d);   /* the data/ Lua files */

/* event scripts (scripts/): assembles them into the script memory and points w->code at it. 0 = done,
   1 = the pack has none (scripts stay in the ROM), -1 = errors (reported on stderr). find = script_cmd_find. */
int      pack_scripts(Pack *p, World *w, int (*find)(const char *, const char **),
                      void (*named)(void (*def)(void *ctx, const char *label, unsigned id), void *ctx));
/* Ember-Only scripts (scripts/lua/ in the index): run(rel, source) for each, before pack_scripts; named
   (mod_named_scripts) then gives pack_scripts the labels they define, as stubs that call Lua (MOD_OPCODE) */
int      pack_lua_files(Pack *p, int (*run)(const char *rel, const char *src, size_t len));
Rom     *pack_script_memory(Pack *p, uint32_t *scratch);    /* scratch: 64 KiB scratch, then 64 KiB free space */
uint32_t pack_script_label(Pack *p, const char *name);      /* script address (0x08xxxxxx) of a label, 0 if none */

/* sound (sound/): assembles songs, voice groups, samples, waves and key split tables into the image the MP2K
   player reads and points w->sound / w->sound_table at it. 0 = done, 1 = none in the pack, -1 = errors. */
int      pack_sound(Pack *p, World *w);
int      pack_cry(Pack *p, unsigned id, int8_t **pcm, uint32_t *n, uint32_t *pitch);   /* by cry id; pcm malloc'd */
int      pack_cry_id(Pack *p, unsigned hoenn_index);       /* cry id of species 277 + hoenn_index, -1 if none */

/* named assets (gfx/assets.lua, src/assets.inc): assembled into an image, w->assets points at it.
   0 = done, 1 = none in the pack, -1 = errors. pack_asset: an asset's offset in that image, 0 if none. */
int      pack_assets(Pack *p, World *w);
uint32_t pack_asset(const Pack *p, const char *name);

/* a pack-only start: r becomes a ROM without data that carries the game profile of the pack (manifest
   engine/source code + revision); 0 on success */
int      pack_rom_stub(Pack *p, Rom *r, const char **err);

/* manifest values; def if missing */
int   pack_manifest_int(Pack *p, const char *section, const char *key, int def);
const char *pack_manifest_str(Pack *p, const char *section, const char *key, char *buf, size_t n);
#endif
