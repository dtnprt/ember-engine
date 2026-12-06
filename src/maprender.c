#include "maprender.h"
#include "lz77.h"
#include <stdlib.h>
#include <string.h>

#define NUM_TILES_PRIMARY     640
#define NUM_TILES_TOTAL       1024
#define NUM_METATILES_PRIMARY 640
#define NUM_PALS_PRIMARY      7
#define NUM_PALS_TOTAL        13

uint32_t rom_ptr(const Rom *r, uint32_t p)
{
    if ((p >> 24) != 8) return 0xFFFFFFFFu;
    p &= 0xFFFFFF;
    return p < r->size ? p : 0xFFFFFFFFu;
}

typedef struct {
    uint8_t  *tiles;      /* 4bpp, 32 bytes/tile */
    size_t    tile_bytes;
    uint32_t  pal_off;    /* file offset of palettes[16][16] u16 */
    uint32_t  meta_off;   /* file offset of metatile u16 data */
    int       secondary;
} Tileset;

static uint16_t rd16(const Rom *r, uint32_t o) { return r->data[o] | r->data[o + 1] << 8; }

static int tileset_load(const Rom *r, uint32_t off, Tileset *t)
{
    uint32_t tp, pp, mp;
    if (off == 0xFFFFFFFFu || off + 0x18 > r->size) return -1;
    t->secondary = r->data[off + 1];
    tp = rom_ptr(r, rom_u32(r, off + 4));
    pp = rom_ptr(r, rom_u32(r, off + 8));
    mp = rom_ptr(r, rom_u32(r, off + 12));
    if (tp == 0xFFFFFFFFu || pp == 0xFFFFFFFFu || mp == 0xFFFFFFFFu) return -1;
    t->pal_off = pp;
    t->meta_off = mp;
    if (r->data[off]) {
        t->tiles = lz77_decompress(r->data + tp, r->size - tp, &t->tile_bytes);
        if (!t->tiles) return -1;
    } else {
        size_t n = (t->secondary ? NUM_TILES_TOTAL - NUM_TILES_PRIMARY : NUM_TILES_PRIMARY) * 32;
        if (tp + n > r->size) n = r->size - tp;
        t->tiles = malloc(n);
        if (!t->tiles) return -1;
        memcpy(t->tiles, r->data + tp, n);
        t->tile_bytes = n;
    }
    return 0;
}

static void rgb555(uint16_t c, uint8_t *o)
{
    o[0] = (c & 31) * 255 / 31;
    o[1] = ((c >> 5) & 31) * 255 / 31;
    o[2] = ((c >> 10) & 31) * 255 / 31;
    o[3] = 255;
}

static void draw_tile(const Rom *r, const Tileset *p, const Tileset *s, uint16_t entry,
                      Image *img, uint32_t x0, uint32_t y0, int transparent0)
{
    unsigned tile = entry & 0x3FF, hflip = (entry >> 10) & 1, vflip = (entry >> 11) & 1, pal = entry >> 12;
    const Tileset *ts = tile < NUM_TILES_PRIMARY ? p : s;
    const uint8_t *src;
    uint32_t pal_off;
    int px, py;
    if (tile >= NUM_TILES_PRIMARY) tile -= NUM_TILES_PRIMARY;
    if ((size_t)(tile + 1) * 32 > ts->tile_bytes || pal >= NUM_PALS_TOTAL) return;
    src = ts->tiles + (size_t)tile * 32;
    pal_off = (pal < NUM_PALS_PRIMARY ? p->pal_off : s->pal_off) + pal * 32;
    for (py = 0; py < 8; py++) {
        for (px = 0; px < 8; px++) {
            int sx = hflip ? 7 - px : px, sy = vflip ? 7 - py : py;
            uint8_t b = src[sy * 4 + sx / 2];
            unsigned idx = (sx & 1) ? b >> 4 : b & 0xF;
            uint8_t *dst = img->rgba + ((size_t)(y0 + py) * img->w + x0 + px) * 4;
            if (idx == 0 && transparent0) continue;
            rgb555(rd16(r, pal_off + idx * 2), dst);
        }
    }
}

int map_render(const Rom *rom, uint32_t lo, Image *img, const char **err)
{
    uint32_t w, h, map_off, x, y;
    Tileset pri = {0}, sec = {0};
    int rc = -1;

    memset(img, 0, sizeof *img);
    if (lo == 0xFFFFFFFFu || lo + 0x1A > rom->size) { *err = "bad layout offset"; return -1; }
    w = rom_u32(rom, lo); h = rom_u32(rom, lo + 4);
    map_off = rom_ptr(rom, rom_u32(rom, lo + 12));
    if (!w || !h || w > 512 || h > 512 || map_off == 0xFFFFFFFFu || map_off + w * h * 2 > rom->size) { *err = "bad layout"; return -1; }
    if (tileset_load(rom, rom_ptr(rom, rom_u32(rom, lo + 0x10)), &pri) ||
        tileset_load(rom, rom_ptr(rom, rom_u32(rom, lo + 0x14)), &sec)) { *err = "tileset load failed"; goto out; }

    img->w = w * 16; img->h = h * 16;
    img->rgba = calloc((size_t)img->w * img->h, 4);
    if (!img->rgba) { *err = "out of memory"; goto out; }

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            unsigned id = rd16(rom, map_off + (y * w + x) * 2) & 0x3FF;
            const Tileset *ts = id < NUM_METATILES_PRIMARY ? &pri : &sec;
            uint32_t mo = ts->meta_off + (id < NUM_METATILES_PRIMARY ? id : id - NUM_METATILES_PRIMARY) * 16;
            int layer, k;
            if (mo + 16 > rom->size) continue;
            for (layer = 0; layer < 2; layer++)
                for (k = 0; k < 4; k++)
                    draw_tile(rom, &pri, &sec, rd16(rom, mo + (layer * 4 + k) * 2), img,
                              x * 16 + (k & 1) * 8, y * 16 + (k >> 1) * 8, layer);
        }
    }
    rc = 0;
out:
    free(pri.tiles); free(sec.tiles);
    if (rc) image_free(img);
    return rc;
}

void image_free(Image *img) { free(img->rgba); img->rgba = NULL; }
