#ifndef SYMMAP_H
#define SYMMAP_H
#include <stdint.h>
#include "rom.h"
/* Symbol map produced by tools/build_map.sh or tools/sym_to_map.py: "name kind ref_off tgt_off conf".
 * ref = FireRed USA Rev 0, tgt = the matched ROM. Each ROM version has its map (RomProfile.map) and reads one
 * column of it (RomProfile.col). */
typedef struct SymMap SymMap;
SymMap *symmap_load(const char *path);              /* column 1 */
/* The map for this ROM: its profile's map file in the folder of path (path may also name a folder or another
   map there); falls back to path itself. Sets the column. */
SymMap *symmap_open(const char *path, const Rom *rom);
void    symmap_column(SymMap *m, int col);
void    symmap_free(SymMap *m);
/* Returns 0 and the ROM offset on success, from the map's column (or the given one). */
int     symmap_lookup(const SymMap *m, const char *name, uint32_t *off);
int     symmap_lookup_col(const SymMap *m, const char *name, int col, uint32_t *off);
int     symmap_set(SymMap *m, const char *name, uint32_t off);     /* a mod moved a table */
const char *symmap_name_at(SymMap *m, uint32_t off);              /* a data/label symbol at off, or NULL */
size_t  symmap_count(const SymMap *m);
const char *symmap_entry(const SymMap *m, size_t i, uint32_t *off);  /* i-th symbol: name, offset (column) */
#include <stddef.h>
/* ROM hacks: how many of 1000 code blocks match the reference ROM (FireRed USA Rev 0) of refs_path, and moving
   the reference offsets of tables the hack placed elsewhere (by reading the code's pointers). */
int     symmap_refs_match(const char *refs_path, const uint8_t *rom, size_t size);
int     symmap_follow_refs(SymMap *m, const char *refs_path, const uint8_t *rom, size_t size, int verbose);
#endif
