#ifndef PACKBUILD_H
#define PACKBUILD_H
#include <stddef.h>
/* ember-pack linked into the game (tools/ember_pack.c with EMBER_PACK_LIB): converts the ROM at rom_path into
   the game pack out_path (a .ember file) with the symbol maps in map_dir. 0 on success, else -1 and a message
   in err. Runs once per process (the converter keeps its state in globals). */
#define EMBER_PACKER 15     /* manifest "packer": packs made by an older ember-pack are built again from the ROM */
int ember_pack_build(const char *rom_path, const char *out_path, const char *map_dir, char *err, size_t errn);
#endif
