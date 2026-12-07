#ifndef PNG_H
#define PNG_H
#include <stddef.h>
#include <stdint.h>
/* Write an RGBA8 image as PNG (stored/uncompressed deflate; no zlib needed). 0 on success. */
int png_write_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);
/* Read a PNG (8 bits per channel: grey, RGB, palette, grey+alpha, RGBA; not interlaced) as RGBA8 with an own
   inflate. Returns a malloc'd buffer or NULL. */
uint8_t *png_read_rgba(const char *path, uint32_t *w, uint32_t *h);
/* Indexed (palette) PNG: one byte per pixel; pal (ABGR, R in the low byte) gets the PNG palette (may be NULL).
   png_read_indexed returns NULL for images that are not indexed. */
int png_write_indexed(const char *path, const uint8_t *idx, uint32_t w, uint32_t h, const uint32_t *pal, int npal, int transparent0);
uint8_t *png_read_indexed(const char *path, uint32_t *w, uint32_t *h, uint32_t *pal);
uint8_t *png_read_indexed_mem(const uint8_t *data, size_t len, uint32_t *w, uint32_t *h, uint32_t *pal);
uint8_t *png_encode_indexed(const uint8_t *idx, uint32_t w, uint32_t h, const uint32_t *pal, int npal, int transparent0, size_t *len);
#endif
