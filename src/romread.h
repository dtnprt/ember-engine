#ifndef ROMREAD_H
#define ROMREAD_H
/* The ROM's own formats, read for ember-pack (romread.c). The engine plays game packs and does not use these. */
#include "world.h"
#include "text.h"
#include "gamedata.h"

/* the world of a ROM: symbol offsets of the tables (gMapGroups, ...); 0 on success */
int rom_world_init(World *w, const Rom *rom, const SymMap *sym, const char **err);
int rom_map_load(const World *w, int group, int num, Map *m);
int rom_layout_load(const World *w, uint32_t lay, Map *m);   /* a layout without a map header */
int rom_object_gfx_count(const World *w);
int rom_object_gfx(const World *w, unsigned gfx, Sprite *s);
int rom_surf_blob(const World *w, Sprite *s);
int rom_doors(const World *w, DoorGfx **doors);
int gamedata_from_rom(const World *w, GameData *d);
int textres_rom(TextRes *t, const World *w);
#endif
