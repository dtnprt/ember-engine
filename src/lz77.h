#ifndef LZ77_H
#define LZ77_H
#include <stddef.h>
#include <stdint.h>
/* GBA BIOS LZ77 (type 0x10). Returns malloc'd buffer (caller frees) or NULL.
 * src_avail bounds the input read; *out_len receives the decompressed size. */
uint8_t *lz77_decompress(const uint8_t *src, size_t src_avail, size_t *out_len);
#endif
