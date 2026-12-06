#ifndef MAPRENDER_H
#define MAPRENDER_H
#include "rom.h"
#include <stdint.h>

typedef struct { uint32_t w, h; uint8_t *rgba; } Image;

/* ROM pointer (0x08xxxxxx) -> file offset; returns 0xFFFFFFFF if not a ROM pointer inside the file. */
uint32_t rom_ptr(const Rom *r, uint32_t ptr);

/* Render a map layout (struct MapLayout at file offset) as RGBA. 0 on success. */
int  map_render(const Rom *rom, uint32_t layout_off, Image *img, const char **err);
void image_free(Image *img);
#endif
