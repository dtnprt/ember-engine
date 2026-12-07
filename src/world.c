#include "world.h"
#include "pack.h"
#include "lz77.h"
#include <stdlib.h>
#include <string.h>

static uint32_t ptr_off(const Rom *r, uint32_t p)
{
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}
static uint32_t ptr_at(const Rom *r, uint32_t o) { return o + 4 <= r->size ? ptr_off(r, rom_u32(r, o)) : 0xFFFFFFFFu; }
static uint16_t rd16(const Rom *r, uint32_t o) { return o + 2 <= r->size ? r->data[o] | r->data[o + 1] << 8 : 0; }

void world_init_pack(World *w, const Rom *stub, struct Pack *p)
{
    memset(w, 0, sizeof *w);
    w->rom = w->code = w->sound = w->assets = stub;
    w->pack = p;
}

uint32_t world_asset(const World *w, const char *name)
{
    uint32_t o = 0;
    if (w->pack && w->assets != w->rom) return pack_asset(w->pack, name);
    return symmap_lookup(w->sym, name, &o) ? 0 : o;
}

uint32_t world_script(const World *w, const char *label)
{
    uint32_t o;
    if (w->pack && w->code != w->rom) return pack_script_label(w->pack, label);
    return w->sym && !symmap_lookup(w->sym, label, &o) ? 0x08000000u | o : 0;
}

int world_init(World *w, const Rom *rom, const SymMap *sym, const char **err)
{
    memset(w, 0, sizeof *w);
    w->rom = rom; w->code = rom; w->sym = sym;
    if (symmap_lookup(sym, "gMapGroups", &w->map_groups) ||
        symmap_lookup(sym, "gObjectEventGraphicsInfoPointers", &w->gfx_info_ptrs) ||
        symmap_lookup(sym, "sObjectEventSpritePalettes", &w->sprite_pals) ||
        symmap_lookup(sym, "gSongTable", &w->song_table)) {
        *err = "required symbols missing from map file";
        return -1;
    }
    if (rom_family(rom) != FAM_FRLG && symmap_lookup(sym, "sTileBitAttributes", &w->tile_bits)) w->tile_bits = 0;
    w->sound = rom; w->sound_table = w->song_table; w->assets = rom;
    return 0;
}

static uint32_t rgb(uint16_t c)
{
    uint32_t r = (c & 31) * 255 / 31, g = ((c >> 5) & 31) * 255 / 31, b = ((c >> 10) & 31) * 255 / 31;
    return 0xFF000000u | b << 16 | g << 8 | r;
}

#include "behavior_map.inc"

static int tileset_load(const Rom *r, uint32_t off, Tileset *t, int attr16, int prim_tiles, int prim_meta, uint32_t tile_bits)
{
    uint32_t tp, pp, mp, ap;
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    unsigned i, p;
    int secondary;
    memset(t, 0, sizeof *t);
    if (off == 0xFFFFFFFFu || off + 0x18 > r->size) return -1;
    secondary = r->data[off + 1];
    tp = ptr_at(r, off + 4); pp = ptr_at(r, off + 8); mp = ptr_at(r, off + 12);
    ap = ptr_at(r, off + (attr16 ? 0x10 : 0x14));              /* RS/E: attributes before the callback */
    if (tp == 0xFFFFFFFFu || pp == 0xFFFFFFFFu || mp == 0xFFFFFFFFu || ap == 0xFFFFFFFFu) return -1;
    if (r->data[off]) {
        raw = lz77_decompress(r->data + tp, r->size - tp, &raw_len);
        if (!raw) return -1;
    } else {
        raw_len = (secondary ? NUM_TILES_TOTAL - (unsigned)prim_tiles : (unsigned)prim_tiles) * 32u;
        if (tp + raw_len > r->size) raw_len = r->size - tp;
        raw = malloc(raw_len);
        if (!raw) return -1;
        memcpy(raw, r->data + tp, raw_len);
    }
    t->ntiles = (unsigned)(raw_len / 32);
    t->pix = malloc((size_t)t->ntiles * 64 + 1);
    if (!t->pix) { free(raw); return -1; }
    for (i = 0; i < t->ntiles; i++)
        for (p = 0; p < 32; p++) {
            uint8_t b = raw[i * 32 + p];
            t->pix[i * 64 + p * 2] = b & 15;
            t->pix[i * 64 + p * 2 + 1] = b >> 4;
        }
    free(raw);
    for (i = 0; i < 16; i++)
        for (p = 0; p < 16; p++)
            t->pal[i][p] = rgb(rd16(r, pp + i * 32 + p * 2));
    {   /* metatiles and attributes: as many as the tileset half can address */
        unsigned n = secondary ? 1024u - (unsigned)prim_meta : (unsigned)prim_meta, k;
        t->meta = malloc(n * 16); t->attr = malloc(n * sizeof *t->attr);
        if (!t->meta || !t->attr) { free(t->pix); free(t->meta); free(t->attr); memset(t, 0, sizeof *t); return -1; }
        for (k = 0; k < n; k++) {
            unsigned j;
            for (j = 0; j < 8; j++) t->meta[k * 8 + j] = rd16(r, mp + k * 16 + j * 2);
            if (attr16) {
                unsigned a = rd16(r, ap + k * 2), beh = a & 0xFF, enc = 0;
                if (tile_bits && tile_bits + beh < r->size) { unsigned b = r->data[tile_bits + beh]; if (b & 1) enc = (b & 2) ? 2 : 1; }
                t->attr[k] = (uint32_t)rs_behavior[beh] | (uint32_t)enc << 24 | (uint32_t)((a >> 12) & 3) << 29;
            } else t->attr[k] = ap + k * 4 + 4 <= r->size ? rom_u32(r, ap + k * 4) : 0;
        }
        t->nmeta = n;
    }
    return 0;
}

static uint16_t *load_grid(const Rom *r, uint32_t layout, int *w, int *h)
{
    uint32_t mo; uint16_t *g; int i;
    *w = (int)rom_u32(r, layout); *h = (int)rom_u32(r, layout + 4);
    mo = ptr_at(r, layout + 12);
    if (*w <= 0 || *h <= 0 || *w > 512 || *h > 512 || mo == 0xFFFFFFFFu || mo + (size_t)(*w) * (*h) * 2 > r->size) return NULL;
    g = malloc((size_t)(*w) * (*h) * sizeof *g);
    if (!g) return NULL;
    for (i = 0; i < *w * *h; i++) g[i] = rd16(r, mo + i * 2);
    return g;
}

static uint32_t header_of(const World *w, int group, int num)
{
    const Rom *r = w->rom;
    uint32_t g = ptr_at(r, w->map_groups + group * 4);
    if (group < 0 || group > 42 || num < 0 || g == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    return ptr_at(r, g + num * 4);
}

int map_load(const World *w, int group, int num, Map *m)
{
    const Rom *r = w->rom;
    uint32_t hdr, lay, ev, cn;
    int i;
    if (w->pack) return pack_map_load(w->pack, w, group, num, m);
    hdr = header_of(w, group, num);
    memset(m, 0, sizeof *m);
    if (hdr == 0xFFFFFFFFu) return -1;
    lay = ptr_at(r, hdr);
    if (lay == 0xFFFFFFFFu || lay + 0x1A > r->size) return -1;
    m->rom = r; m->group = group; m->num = num; m->header_off = hdr;
    m->grid = load_grid(r, lay, &m->w, &m->h);
    if (!m->grid) return -1;
    m->music = rd16(r, hdr + 0x10);
    m->map_scripts = rom_u32(r, hdr + 8);
    m->mapsec = r->data[hdr + 0x14]; m->cave = r->data[hdr + 0x15]; m->weather = r->data[hdr + 0x16];
    m->map_type = r->data[hdr + 0x17]; m->battle_scene = r->data[hdr + 0x1B];
    switch (rom_family(r)) {                                   /* the flag bytes differ per game */
    case FAM_FRLG:
        m->allow_bike = r->data[hdr + 0x18]; m->allow_escape = r->data[hdr + 0x19] & 1;
        m->allow_run = (r->data[hdr + 0x19] >> 1) & 1; m->show_name = r->data[hdr + 0x19] >> 2; m->floor = r->data[hdr + 0x1A];
        break;
    case FAM_RS:                                               /* no cycling byte: bikes everywhere but indoors */
        m->allow_bike = m->map_type != 8 && m->map_type != 9; m->allow_escape = r->data[hdr + 0x19];
        m->allow_run = 1; m->show_name = r->data[hdr + 0x1A]; break;
    default:                                                   /* Emerald: bitfield */
        m->allow_bike = r->data[hdr + 0x18] & 1; m->allow_escape = (r->data[hdr + 0x18] >> 1) & 1;
        m->allow_run = (r->data[hdr + 0x18] >> 2) & 1; m->show_name = r->data[hdr + 0x18] >> 3; m->floor = r->data[hdr + 0x1A];
        break;
    }
    if (rom_family(r) == FAM_FRLG) {
        m->prim_tiles = 640; m->prim_meta = 640; m->total_meta = 1024; m->prim_pals = 7; m->total_pals = 13; m->attr16 = 0;
        m->bw = r->data[lay + 0x18]; m->bh = r->data[lay + 0x19];
    } else {                                                /* RS/E: fixed 2x2 border, no size fields */
        m->prim_tiles = 512; m->prim_meta = 512; m->total_meta = 1024; m->prim_pals = 6;
        m->total_pals = rom_family(r) == FAM_E ? 13 : 12; m->attr16 = 1;
        m->bw = 2; m->bh = 2;
    }
    m->tile_bits = w->tile_bits;
    if (m->bw < 1 || m->bh < 1 || m->bw * m->bh > 16) { m->bw = 2; m->bh = 2; }
    {
        uint32_t bo = ptr_at(r, lay + 8);
        for (i = 0; i < m->bw * m->bh; i++) m->border[i] = bo != 0xFFFFFFFFu ? rd16(r, bo + i * 2) : 0;
    }
    if (tileset_load(r, ptr_at(r, lay + 0x10), &m->pri, m->attr16, m->prim_tiles, m->prim_meta, w->tile_bits) ||
        tileset_load(r, ptr_at(r, lay + 0x14), &m->sec, m->attr16, m->prim_tiles, m->prim_meta, w->tile_bits)) {
        map_free(m); return -1;
    }
    cn = ptr_at(r, hdr + 0x0C);
    if (cn != 0xFFFFFFFFu) {
        int n = (int)rom_u32(r, cn);
        uint32_t list = ptr_at(r, cn + 4);
        for (i = 0; i < n && i < 8 && list != 0xFFFFFFFFu; i++) {
            uint32_t c = list + i * 12;
            Connection *co = &m->conn[m->nconn];
            uint32_t nh;
            co->dir = r->data[c]; co->offset = (int32_t)rom_u32(r, c + 4); co->group = r->data[c + 8]; co->num = r->data[c + 9];
            if (co->dir < DIR_SOUTH || co->dir > DIR_EAST) continue;       /* dive/emerge: not walkable */
            nh = header_of(w, co->group, co->num);
            if (nh == 0xFFFFFFFFu) continue;
            co->grid = load_grid(r, ptr_at(r, nh), &co->w, &co->h);
            if (co->grid) m->nconn++;
        }
    }
    ev = ptr_at(r, hdr + 4);
    if (ev != 0xFFFFFFFFu) {
        int no = r->data[ev], nw = r->data[ev + 1];
        uint32_t ot = ptr_at(r, ev + 4), wt = ptr_at(r, ev + 8);
        for (i = 0; i < no && i < (int)(sizeof m->obj / sizeof m->obj[0]) && ot != 0xFFFFFFFFu; i++) {
            uint32_t o = ot + i * 24;
            ObjectEvent *e = &m->obj[m->nobj++];
            e->local_id = r->data[o]; e->gfx = r->data[o + 1];
            e->x = (int16_t)rd16(r, o + 4); e->y = (int16_t)rd16(r, o + 6);
            e->movement = r->data[o + 9]; e->script = rom_u32(r, o + 16); e->flag = rd16(r, o + 20);
            e->elevation = r->data[o + 8]; e->range_x = r->data[o + 10] & 15; e->range_y = r->data[o + 10] >> 4;
            e->trainer_type = r->data[o + 12]; e->trainer_range = r->data[o + 14]; e->reveal_flag = (uint16_t)rd16(r, o + 12);
        }
        {
            int nc = r->data[ev + 2];
            uint32_t ct = ptr_at(r, ev + 0xC);
            for (i = 0; i < nc && i < (int)(sizeof m->coord / sizeof m->coord[0]) && ct != 0xFFFFFFFFu; i++) {
                uint32_t o = ct + i * 16;
                m->coord[m->ncoord].x = (int16_t)rd16(r, o); m->coord[m->ncoord].y = (int16_t)rd16(r, o + 2);
                m->coord[m->ncoord].var = (uint16_t)rd16(r, o + 6); m->coord[m->ncoord].value = (uint16_t)rd16(r, o + 8);
                m->coord[m->ncoord].script = rom_u32(r, o + 12); m->ncoord++;
            }
        }
        {
            int nb = r->data[ev + 3];
            uint32_t bt = ptr_at(r, ev + 0x10);
            for (i = 0; i < nb && i < (int)(sizeof m->bg / sizeof m->bg[0]) && bt != 0xFFFFFFFFu; i++) {
                uint32_t o = bt + i * 12;
                BgEvent *e = &m->bg[m->nbg++];
                e->x = (int16_t)rd16(r, o); e->y = (int16_t)rd16(r, o + 2);
                e->elevation = r->data[o + 4]; e->kind = r->data[o + 5]; e->script = rom_u32(r, o + 8);
            }
        }
        for (i = 0; i < nw && i < (int)(sizeof m->warp / sizeof m->warp[0]) && wt != 0xFFFFFFFFu; i++) {
            uint32_t o = wt + i * 8;
            WarpEvent *e = &m->warp[m->nwarp++];
            e->x = (int16_t)rd16(r, o); e->y = (int16_t)rd16(r, o + 2);
            e->elevation = r->data[o + 4]; e->warp_id = r->data[o + 5]; e->num = r->data[o + 6]; e->group = r->data[o + 7];
        }
    }
    return 0;
}

void map_free(Map *m)
{
    int i;
    free(m->grid); free(m->pri.pix); free(m->sec.pix);
    free(m->pri.meta); free(m->sec.meta); free(m->pri.attr); free(m->sec.attr);
    for (i = 0; i < m->nconn; i++) free(m->conn[i].grid);
    memset(m, 0, sizeof *m);
}

int map_connection_at(const Map *m, int x, int y, int *nx, int *ny)
{
    int i;
    for (i = 0; i < m->nconn; i++) {
        const Connection *c = &m->conn[i];
        int cx, cy;
        switch (c->dir) {
        case DIR_SOUTH: cx = x - c->offset; cy = y - m->h; break;
        case DIR_NORTH: cx = x - c->offset; cy = y + c->h; break;
        case DIR_WEST:  cx = x + c->w;      cy = y - c->offset; break;
        default:        cx = x - m->w;      cy = y - c->offset; break;
        }
        if (cx >= 0 && cx < c->w && cy >= 0 && cy < c->h) { *nx = cx; *ny = cy; return i; }
    }
    return -1;
}

uint16_t map_block(const Map *m, int x, int y)
{
    int nx, ny, ci;
    if (x >= 0 && y >= 0 && x < m->w && y < m->h) return m->grid[y * m->w + x];
    ci = map_connection_at(m, x, y, &nx, &ny);
    return ci < 0 ? 0xFFFF : m->conn[ci].grid[ny * m->conn[ci].w + nx];
}

unsigned map_draw_id(const Map *m, int x, int y)
{
    uint16_t b = map_block(m, x, y);
    if (b != 0xFFFF) return b & 0x3FF;
    return m->border[(((y % m->bh) + m->bh) % m->bh) * m->bw + (((x % m->bw) + m->bw) % m->bw)] & 0x3FF;
}

/* metatile attributes, engine layout: behaviour (bits 0-8), encounter type (24-26: 1 land, 2 water), layer type (29-30) */
uint32_t map_attr(const Map *m, unsigned id)
{
    unsigned pm = (unsigned)m->prim_meta;
    if (id < pm) return id < m->pri.nmeta ? m->pri.attr[id] : 0;
    id -= pm;
    return id < m->sec.nmeta ? m->sec.attr[id] : 0;
}

/* the metatile's 8 tile entries, or NULL */
const uint16_t *map_metatile(const Map *m, unsigned id)
{
    unsigned pm = (unsigned)m->prim_meta;
    if (id < pm) return id < m->pri.nmeta ? m->pri.meta + id * 8 : NULL;
    id -= pm;
    return id < m->sec.nmeta ? m->sec.meta + id * 8 : NULL;
}

/* ---- overworld graphics ----------------------------------------------------------------- */

int world_object_gfx_count(const World *w)
{
    if (w->pack) return pack_object_gfx_count(w->pack);
    switch (rom_family(w->rom)) { case FAM_RS: return 218; case FAM_E: return 239; default: return 152; }
}

void sprite_free(Sprite *s)
{
    int k;
    for (k = 0; k < 9; k++) { free(s->frame[k]); s->frame[k] = NULL; }
    s->nframes = 0; s->ok = 0;
}

/* 4bpp GBA tiles (tw tiles per row) -> 8bpp image of w*h */
static void untile(const uint8_t *src, uint8_t *dst, int w, int h)
{
    int tw = w / 8, t, k;
    for (t = 0; t < tw * h / 8; t++)
        for (k = 0; k < 64; k++) {
            uint8_t b = src[t * 32 + k / 2];
            dst[((t / tw) * 8 + k / 8) * w + (t % tw) * 8 + k % 8] = (uint8_t)((k & 1) ? b >> 4 : b & 15);
        }
}

int world_object_gfx(const World *w, unsigned gfx, Sprite *s)
{
    const Rom *r = w->rom;
    uint32_t info, images, pal_ptr = 0xFFFFFFFFu, e;
    unsigned tag, i;
    memset(s, 0, sizeof *s);
    s->loaded = 1;
    if (w->pack) return pack_object_gfx(w->pack, gfx, s);
    if ((int)gfx >= world_object_gfx_count(w)) return -1;
    info = ptr_at(r, w->gfx_info_ptrs + gfx * 4);
    if (info == 0xFFFFFFFFu || info + 0x24 > r->size) return -1;
    tag = rd16(r, info + 2);
    s->w = (int16_t)rd16(r, info + 8);
    s->h = (int16_t)rd16(r, info + 10);
    images = ptr_at(r, info + 0x1C);
    if (images == 0xFFFFFFFFu || s->w < 8 || s->h < 8 || s->w > 64 || s->h > 64) return -1;
    for (e = w->sprite_pals; e + 8 <= r->size; e += 8) {
        uint32_t d = rom_u32(r, e);
        if (!d) break;
        if (rd16(r, e + 4) == tag) { pal_ptr = ptr_at(r, e); break; }
    }
    if (pal_ptr == 0xFFFFFFFFu) return -1;
    for (i = 0; i < 16; i++) s->pal[i] = rgb(rd16(r, pal_ptr + i * 2));
    for (i = 0; i < 9; i++) {
        uint32_t d = ptr_at(r, images + i * 8);
        unsigned size = rd16(r, images + i * 8 + 4);
        if (d == 0xFFFFFFFFu || size != (unsigned)(s->w * s->h / 2) || d + size > r->size) break;
        if (!(s->frame[i] = malloc((size_t)s->w * s->h))) break;
        untile(r->data + d, s->frame[i], s->w, s->h);
        s->nframes = (int)i + 1;
    }
    s->ok = s->nframes > 0;
    return s->ok ? 0 : -1;
}

int world_surf_blob(const World *w, Sprite *s)
{
    const Rom *r = w->rom;
    uint32_t tbl = 0;
    unsigned i;
    memset(s, 0, sizeof *s);
    s->loaded = 1;
    if (w->pack) return pack_surf_blob(w->pack, s);
    s->w = 32; s->h = 32;
    if (symmap_lookup(w->sym, "sPicTable_SurfBlob", &tbl)) return -1;
    for (i = 0; i < 6; i++) {
        uint32_t d = ptr_at(r, tbl + i * 8);
        if (d == 0xFFFFFFFFu || d + 512 > r->size) break;
        if (!(s->frame[i] = malloc(32 * 32))) break;
        untile(r->data + d, s->frame[i], 32, 32);
        s->nframes = (int)i + 1;
    }
    s->ok = s->nframes == 6;
    return s->ok ? 0 : -1;
}

int world_doors(const World *w, DoorGfx **doors)
{
    const Rom *r = w->rom;
    uint32_t t = 0;
    DoorGfx *list;
    int k, n = 0;
    *doors = NULL;
    if (w->pack) return pack_doors(w->pack, doors);
    if (symmap_lookup(w->sym, "sDoorGraphics", &t) && symmap_lookup(w->sym, "gDoorAnimGraphicsTable", &t)) return 0;
    if (!(list = calloc(64, sizeof *list))) return 0;
    for (k = 0; k < 64 && t + (uint32_t)k * 12 + 12 <= r->size; k++) {
        uint32_t e = t + (uint32_t)k * 12, tiles = ptr_at(r, e + 4), pals = ptr_at(r, e + 8);
        DoorGfx *d = &list[n];
        int i;
        if (!rd16(r, e) && !rom_u32(r, e + 4)) break;
        if (tiles == 0xFFFFFFFFu || pals == 0xFFFFFFFFu) continue;
        d->metatile = rd16(r, e); d->sound = r->data[e + 2];
        d->large = rom_family(r) == FAM_FRLG && r->data[e + 3] == 1;      /* RS: one size, the byte is padding */
        d->ntiles = d->large ? 24 : 12;
        if (tiles + (uint32_t)d->ntiles * 32 > r->size || !(d->tiles = malloc((size_t)d->ntiles * 64))) continue;
        for (i = 0; i < d->ntiles; i++) untile(r->data + tiles + i * 32, d->tiles + i * 64, 8, 8);
        for (i = 0; i < (d->large ? 8 : 4); i++) d->pal[i] = r->data[pals + i];
        n++;
    }
    *doors = list;
    return n;
}
