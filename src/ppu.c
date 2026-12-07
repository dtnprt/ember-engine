/* See ppu.h. A per-pixel compositor following the GBA's rules: for every pixel the two topmost visible layers
 * (by priority, objects before backgrounds of the same priority, lower background number first) are found,
 * the window decides which layers and effects apply there, then the colour effect is applied. */
#include "ppu.h"
#include "lz77.h"
#include <stdlib.h>
#include <string.h>

void ppu_reset(Ppu *p)
{
    ppu_free(p);
    memset(p, 0, sizeof *p);
    p->winout = L_ALL;
}

void ppu_free(Ppu *p)
{
    int i;
    for (i = 0; i < 4; i++) { free(p->bg[i].tiles); p->bg[i].tiles = NULL; p->bg[i].tiles_len = 0; }
}

uint8_t *ppu_lz(const Rom *r, uint32_t off, size_t *len)
{
    if (!off || off >= r->size) return NULL;
    return lz77_decompress(r->data + off, r->size - off, len);
}

int ppu_bg_tiles(Ppu *p, int bg, const Rom *r, uint32_t off, int lz)
{
    PpuBg *b = &p->bg[bg];
    size_t n = 0;
    uint8_t *d = lz ? ppu_lz(r, off, &n) : NULL;
    if (!lz) {                                     /* raw data: callers pass the length via tiles_len first */
        n = b->tiles_len;
        if (!off || off + n > r->size) return -1;
        d = malloc(n);
        if (d) memcpy(d, r->data + off, n);
    }
    if (!d) return -1;
    free(b->tiles);
    b->tiles = d; b->tiles_len = n;
    return 0;
}

int ppu_bg_tiles_raw(Ppu *p, int bg, const uint8_t *data, size_t len)
{
    PpuBg *b = &p->bg[bg];
    uint8_t *d = malloc(len ? len : 1);
    if (!d) return -1;
    memcpy(d, data, len);
    free(b->tiles);
    b->tiles = d; b->tiles_len = len;
    return 0;
}

int ppu_bg_map(Ppu *p, int bg, const Rom *r, uint32_t off, int lz, size_t at)
{
    PpuBg *b = &p->bg[bg];
    size_t n = 0, i;
    uint8_t *d;
    if (!lz) return -1;
    d = ppu_lz(r, off, &n);
    if (!d) return -1;
    for (i = 0; i + 1 < n && at + i / 2 < 64 * 64; i += 2) b->map[at + i / 2] = (uint16_t)(d[i] | d[i + 1] << 8);
    free(d);
    return 0;
}

void ppu_pal(Ppu *p, int index, const Rom *r, uint32_t off, int count)
{
    int i;
    for (i = 0; i < count && index + i < 512; i++) {
        uint32_t o = off + (uint32_t)i * 2;
        if (o + 1 < r->size) p->pal[index + i] = p->shown[index + i] = (uint16_t)((r->data[o] | r->data[o + 1] << 8) & 0x7FFF);
    }
}

void ppu_pal_raw(Ppu *p, int index, const uint16_t *c, int count)
{
    int i;
    for (i = 0; i < count && index + i < 512; i++) p->pal[index + i] = p->shown[index + i] = c[i] & 0x7FFF;
}

void ppu_set_col(Ppu *p, int index, uint16_t c) { if (index >= 0 && index < 512) p->pal[index] = p->shown[index] = c & 0x7FFF; }

void ppu_fill_map(Ppu *p, int bg, uint16_t entry) { int i; for (i = 0; i < 64 * 64; i++) p->bg[bg].map[i] = entry; }

static int map_index(int size, int tx, int ty)
{
    int wide = size & 1, block;
    block = (tx >> 5) + (ty >> 5) * (wide ? 2 : 1);
    return block * 1024 + (ty & 31) * 32 + (tx & 31);
}

void ppu_put_map(Ppu *p, int bg, int tx, int ty, uint16_t entry)
{
    int w = (p->bg[bg].size & 1) ? 64 : 32, h = (p->bg[bg].size & 2) ? 64 : 32;
    if (tx < 0 || ty < 0 || tx >= w || ty >= h) return;
    p->bg[bg].map[map_index(p->bg[bg].size, tx, ty)] = entry;
}

/* ---- palettes ---------------------------------------------------------------------------------------- */

static uint16_t mix(uint16_t c, uint16_t to, int coef)
{
    int r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    int R = to & 31, G = to >> 5 & 31, B = to >> 10 & 31;
    r += (R - r) * coef / 16; g += (G - g) * coef / 16; b += (B - b) * coef / 16;
    return (uint16_t)(r | g << 5 | b << 10);
}

void ppu_blend_pals(Ppu *p, uint32_t mask, int coef, uint16_t col)
{
    int i;
    for (i = 0; i < 512; i++) if (mask >> (i >> 4) & 1) p->shown[i] = mix(p->pal[i], col, coef);
}

void ppu_gray(Ppu *p, int index, int count)
{
    int i;
    for (i = 0; i < count && index + i < 512; i++) {
        uint16_t c = p->pal[index + i];
        int g = ((c & 31) * 77 + (c >> 5 & 31) * 151 + (c >> 10 & 31) * 29) >> 8;
        if (g > 31) g = 31;
        p->pal[index + i] = (uint16_t)(g | g << 5 | g << 10);
    }
}

void ppu_fade(Ppu *p, uint32_t mask, int delay, int from, int to, uint16_t col)
{
    int step = 2;
    if (delay < 0) { step = 2 - delay; delay = 0; }     /* as the original: a negative delay fades faster */
    p->fade_mask = mask; p->fade_delay = delay; p->fade_wait = 0;
    p->fade_cur = from; p->fade_to = to; p->fade_col = col;
    p->fade_step = to > from ? step : -step;
    p->fade_active = 1;
}

int ppu_fading(const Ppu *p) { return p->fade_active; }

void ppu_step(Ppu *p)
{
    if (!p->fade_active) return;
    if (p->fade_wait < p->fade_delay) { p->fade_wait++; return; }
    p->fade_wait = 0;
    ppu_blend_pals(p, p->fade_mask, p->fade_cur, p->fade_col);
    if (p->fade_cur == p->fade_to) { p->fade_active = 0; return; }
    p->fade_cur += p->fade_step;
    if ((p->fade_step > 0 && p->fade_cur > p->fade_to) || (p->fade_step < 0 && p->fade_cur < p->fade_to)) p->fade_cur = p->fade_to;
}

/* ---- sprites -------------------------------------------------------------------------------------------- */

PpuObj *ppu_obj(Ppu *p, int i) { return i >= 0 && i < PPU_OBJS ? &p->obj[i] : NULL; }

void ppu_obj_scale(PpuObj *o, int sx, int sy)
{
    o->affine = 1;
    o->pa = sx ? 65536 / sx : 0; o->pb = 0; o->pc = 0; o->pd = sy ? 65536 / sy : 0;
}

/* ---- render ------------------------------------------------------------------------------------------------ */

static int bg_pixel(const PpuBg *b, int x, int y)          /* palette index (0 transparent) */
{
    int w = (b->size & 1) ? 512 : 256, h = (b->size & 2) ? 512 : 256;
    int px = (x + b->hofs) & (w - 1), py = (y + b->vofs) & (h - 1);
    uint16_t e = b->map[map_index(b->size, px >> 3, py >> 3)];
    int t = (e & 0x3FF) + b->tile_base, fx = px & 7, fy = py & 7;
    if (e & 0x400) fx = 7 - fx;
    if (e & 0x800) fy = 7 - fy;
    if (b->bpp8) {
        size_t o = (size_t)t * 64 + fy * 8 + fx;
        return o < b->tiles_len ? b->tiles[o] : 0;
    } else {
        size_t o = (size_t)t * 32 + fy * 4 + (fx >> 1);
        int v;
        if (o >= b->tiles_len) return 0;
        v = (b->tiles[o] >> ((fx & 1) * 4)) & 15;
        return v ? (e >> 12) * 16 + v : 0;
    }
}

static int obj_texel(const PpuObj *o, int tx, int ty)
{
    int tw = o->w >> 3, t = o->tile + (ty >> 3) * tw + (tx >> 3);   /* 1D mapping */
    if (o->bpp8) return o->sheet[(size_t)t * 64 + (ty & 7) * 8 + (tx & 7)];
    {
        int v = (o->sheet[(size_t)t * 32 + (ty & 7) * 4 + ((tx & 7) >> 1)] >> ((tx & 1) * 4)) & 15;
        return v ? o->pal * 16 + v : 0;
    }
}

void ppu_render(Ppu *p, uint32_t *out, int stride)
{
    static uint16_t ocol[PPU_W]; static uint8_t oprio[PPU_W], oblend[PPU_W], owin[PPU_W], ohas[PPU_W];
    uint32_t lut[512];
    int x, y, i;
    for (i = 0; i < 512; i++) {
        uint16_t c = p->shown[i];
        int r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
        lut[i] = 0xFF000000u | (uint32_t)(b << 3 | b >> 2) << 16 | (uint32_t)(g << 3 | g >> 2) << 8 | (uint32_t)(r << 3 | r >> 2);   /* ABGR, as the engine's frame buffer */
    }
    for (y = 0; y < PPU_H; y++) {
        uint32_t *row = out + (size_t)y * stride;
        if (p->force_blank) { for (x = 0; x < PPU_W; x++) row[x] = 0xFFFFFFFFu; continue; }
        memset(ohas, 0, sizeof ohas); memset(owin, 0, sizeof owin);
        /* objects: lower index wins among objects; per pixel keep the best priority */
        for (i = PPU_OBJS - 1; i >= 0; i--) {
            const PpuObj *o = &p->obj[i];
            int bw, bh, ly;
            if (!o->on || !o->sheet) continue;
            bw = o->w << (o->affine && o->dbl); bh = o->h << (o->affine && o->dbl);
            ly = y - o->y;
            if (ly < 0 || ly >= bh) continue;
            for (x = 0; x < bw; x++) {
                int sx = o->x + x, tx, ty, c;
                if (sx < 0 || sx >= PPU_W) continue;
                if (o->affine) {
                    int dx = x - bw / 2, dy = ly - bh / 2;
                    tx = ((o->pa * dx + o->pb * dy) >> 8) + o->w / 2;
                    ty = ((o->pc * dx + o->pd * dy) >> 8) + o->h / 2;
                    if (tx < 0 || ty < 0 || tx >= o->w || ty >= o->h) continue;
                } else {
                    tx = o->hflip ? o->w - 1 - x : x;
                    ty = o->vflip ? o->h - 1 - ly : ly;
                }
                c = obj_texel(o, tx, ty);
                if (!c) continue;
                if (o->win) { owin[sx] = 1; continue; }
                if (!ohas[sx] || o->prio <= oprio[sx]) {
                    ohas[sx] = 1; oprio[sx] = (uint8_t)o->prio; ocol[sx] = (uint16_t)(256 + c); oblend[sx] = (uint8_t)o->blend;
                }
            }
        }
        for (x = 0; x < PPU_W; x++) {
            int mask = L_ALL, top = -1, second = -1, tl = L_BD, sl = L_BD, pr, k, n = 0;
            int cand[2], candl[2];
            if (p->win_on[0] && x >= p->win_l[0] && x < p->win_r[0] && y >= p->win_t[0] && y < p->win_b[0]) mask = p->winin[0];
            else if (p->win_on[1] && x >= p->win_l[1] && x < p->win_r[1] && y >= p->win_t[1] && y < p->win_b[1]) mask = p->winin[1];
            else if (p->objwin_on && owin[x]) mask = p->winobj;
            else if (p->win_on[0] || p->win_on[1] || p->objwin_on) mask = p->winout;
            /* collect the two topmost opaque layers */
            for (pr = 0; pr < 4 && n < 2; pr++) {
                if (ohas[x] && oprio[x] == pr && (mask & L_OBJ)) { cand[n] = ocol[x]; candl[n] = L_OBJ; n++; }
                for (k = 0; k < 4 && n < 2; k++) {
                    const PpuBg *b = &p->bg[k];
                    int c;
                    if (!b->on || b->prio != pr || !(mask & (1 << k)) || !b->tiles) continue;
                    c = bg_pixel(b, x, y);
                    if (c) { cand[n] = c; candl[n] = 1 << k; n++; }
                }
            }
            top = n > 0 ? cand[0] : 0; tl = n > 0 ? candl[0] : L_BD;
            second = n > 1 ? cand[1] : 0; sl = n > 1 ? candl[1] : L_BD;
            {
                uint16_t a = p->shown[top], b = p->shown[second];
                int eff = (mask & L_FX) ? p->bld : BLD_NONE, ra, ga, ba, evy = p->line_evy_on ? p->line_evy[y] : p->evy;
                int obj_semi = tl == L_OBJ && oblend[x] && (p->t2 & sl);
                if (obj_semi) eff = BLD_ALPHA;
                else if (!(p->t1 & tl)) eff = BLD_NONE;
                if (eff == BLD_ALPHA && !(p->t2 & sl)) eff = BLD_NONE;
                if (eff == BLD_NONE) { row[x] = lut[top]; continue; }
                ra = a & 31; ga = a >> 5 & 31; ba = a >> 10 & 31;
                if (eff == BLD_ALPHA) {
                    ra = (ra * p->eva + (b & 31) * p->evb) >> 4;
                    ga = (ga * p->eva + (b >> 5 & 31) * p->evb) >> 4;
                    ba = (ba * p->eva + (b >> 10 & 31) * p->evb) >> 4;
                } else if (eff == BLD_LIGHT) {
                    ra += (31 - ra) * evy >> 4; ga += (31 - ga) * evy >> 4; ba += (31 - ba) * evy >> 4;
                } else {
                    ra -= ra * evy >> 4; ga -= ga * evy >> 4; ba -= ba * evy >> 4;
                }
                if (ra > 31) ra = 31;
                if (ga > 31) ga = 31;
                if (ba > 31) ba = 31;
                row[x] = 0xFF000000u | (uint32_t)(ba << 3 | ba >> 2) << 16 | (uint32_t)(ga << 3 | ga >> 2) << 8 | (uint32_t)(ra << 3 | ra >> 2);
            }
        }
    }
}
