/* A small picture processor modelled on the GBA's: 4 tile backgrounds, sprites (with affine scaling),
 * 2 windows, alpha blending / brighten / darken and palette fades. Used by the cut scenes (intro, title
 * screen, Prof. Oak's speech), which the original game builds from exactly these pieces. Own code. */
#ifndef EMBER_PPU_H
#define EMBER_PPU_H
#include <stdint.h>
#include <stddef.h>
#include "rom.h"

#define PPU_W 240
#define PPU_H 160
#define PPU_OBJS 128

enum { L_BG0 = 1, L_BG1 = 2, L_BG2 = 4, L_BG3 = 8, L_OBJ = 16, L_FX = 32, L_BD = 32, L_ALL = 63 };
enum { BLD_NONE, BLD_ALPHA, BLD_LIGHT, BLD_DARK };

typedef struct {
    int on, prio, bpp8;
    int hofs, vofs;
    int size;                       /* GBA screen size: 0 32x32, 1 64x32, 2 32x64, 3 64x64 tiles */
    uint8_t *tiles; size_t tiles_len;   /* owned */
    uint16_t map[64 * 64];          /* in VRAM order (32x32 screen blocks) */
    int tile_base;                  /* added to every map tile number */
} PpuBg;

typedef struct {
    int on, prio, pal, bpp8;
    int x, y;                       /* top-left of the sprite's box on screen (as in OAM) */
    int w, h;
    const uint8_t *sheet; int tile; /* 1D tile sheet and first tile */
    int hflip, vflip;
    int affine, dbl;                /* dbl: box is twice the size (ST_OAM_AFFINE_DOUBLE) */
    int pa, pb, pc, pd;             /* 8.8 matrix (screen -> texture) */
    int blend;                      /* semi-transparent object */
    int win;                        /* object window */
} PpuObj;

typedef struct {
    PpuBg bg[4];
    PpuObj obj[PPU_OBJS];
    uint16_t pal[512];              /* BG 0-255, OBJ 256-511 (BGR555) */
    uint16_t shown[512];            /* after palette fades */
    int force_blank;
    /* windows: on, rect (right/bottom exclusive), inside masks; outside mask */
    int win_on[2], win_l[2], win_r[2], win_t[2], win_b[2];
    uint8_t winin[2], winout, winobj;
    int objwin_on;
    /* blending */
    int bld; uint8_t t1, t2; int eva, evb, evy;
    /* palette fade (BeginNormalPaletteFade): pal = unfaded, shown = faded, as in the original */
    uint32_t fade_mask; int fade_delay, fade_wait, fade_cur, fade_to, fade_step, fade_active;
    uint16_t fade_col;
    int line_evy_on; uint8_t line_evy[PPU_H];   /* per-scanline brightness (scanline effect on BLDY) */
} Ppu;

void ppu_reset(Ppu *p);
void ppu_free(Ppu *p);

/* loading from the ROM (offsets); return 0 on success */
uint8_t *ppu_lz(const Rom *r, uint32_t off, size_t *len);
int  ppu_bg_tiles(Ppu *p, int bg, const Rom *r, uint32_t off, int lz);   /* replaces the tile data */
int  ppu_bg_tiles_raw(Ppu *p, int bg, const uint8_t *data, size_t len);  /* copies */
int  ppu_bg_map(Ppu *p, int bg, const Rom *r, uint32_t off, int lz, size_t at);  /* at: entry index */
void ppu_pal(Ppu *p, int index, const Rom *r, uint32_t off, int count);  /* index 0-511 */
void ppu_pal_raw(Ppu *p, int index, const uint16_t *c, int count);
void ppu_fill_map(Ppu *p, int bg, uint16_t entry);
void ppu_put_map(Ppu *p, int bg, int tx, int ty, uint16_t entry);

/* fades: mask bit n = palette n (0-15 BG, 16-31 OBJ); coefficients 0..16 */
void ppu_fade(Ppu *p, uint32_t mask, int delay, int from, int to, uint16_t col);
void ppu_blend_pals(Ppu *p, uint32_t mask, int coef, uint16_t col);   /* shown = pal mixed with col (BlendPalettes) */
void ppu_set_col(Ppu *p, int index, uint16_t c);                        /* writes both buffers */
void ppu_gray(Ppu *p, int index, int count);                            /* grey tint of the unfaded colours */
int  ppu_fading(const Ppu *p);
void ppu_step(Ppu *p);                          /* once per frame: advances the fade */

/* sprites */
PpuObj *ppu_obj(Ppu *p, int i);
void ppu_obj_scale(PpuObj *o, int sx, int sy);  /* 8.8 scale factors (256 = 1:1), as an affine matrix */

/* draws the frame into out (stride in pixels), in the engine's frame buffer format (0xAABBGGRR) */
void ppu_render(Ppu *p, uint32_t *out, int stride);
static inline uint16_t ppu_rgb(int r, int g, int b) { return (uint16_t)(r | g << 5 | b << 10); }
#define PPU_WHITE 0x7FFF
#define PPU_BLACK 0x0000
#endif
