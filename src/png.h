#ifndef PNG_H
#define PNG_H
#include <stdint.h>
/* Write an RGBA8 image as PNG (stored/uncompressed deflate; no zlib needed). 0 on success. */
int png_write_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);
/* Read a PNG (8 bits per channel: grey, RGB, palette, grey+alpha, RGBA; not interlaced) as RGBA8 with an own
   inflate. Returns a malloc'd buffer or NULL. */
uint8_t *png_read_rgba(const char *path, uint32_t *w, uint32_t *h);
#endif
