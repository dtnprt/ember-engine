#ifndef SYMMAP_H
#define SYMMAP_H
#include <stdint.h>
/* Symbol map produced by tools/build_map.sh: "name kind ref_off tgt_off conf".
 * ref = FireRed USA Rev 0, tgt = the matched ROM. */
typedef struct SymMap SymMap;
SymMap *symmap_load(const char *path);
void    symmap_free(SymMap *m);
/* Returns 0 and the ROM offset on success. use_target=0 gives the US offset. */
int     symmap_lookup(const SymMap *m, const char *name, int use_target, uint32_t *off);
int     symmap_set(SymMap *m, const char *name, int use_target, uint32_t off);     /* a mod moved a table */
#include <stddef.h>
/* ROM hacks: how many of 1000 code blocks match the reference ROM (FireRed USA Rev 0) of refs_path, and moving
   the reference offsets of tables the hack placed elsewhere (by reading the code's pointers). */
int     symmap_refs_match(const char *refs_path, const uint8_t *rom, size_t size);
int     symmap_follow_refs(SymMap *m, const char *refs_path, const uint8_t *rom, size_t size, int verbose);
#endif
