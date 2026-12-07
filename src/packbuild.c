/* ember-pack linked into the game: the first start builds the game pack from the ROM (packbuild.h). */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"   /* names and paths are cut on purpose, as in the tool build */
#endif
#define EMBER_PACK_LIB
#include "../tools/ember_pack.c"
