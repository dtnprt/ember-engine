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
#endif
