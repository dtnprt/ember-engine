/* Reading the ROM's own formats: maps, tilesets, overworld graphics, game data tables, the font. This is
 * ember-pack's side: the engine plays game packs and never calls these. */
#include "romread.h"
#include "text.h"
#include "gamedata.h"
#include "lz77.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t ptr_off(const Rom *r, uint32_t p)
{
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}
static uint32_t ptr_at(const Rom *r, uint32_t o) { return o + 4 <= r->size ? ptr_off(r, rom_u32(r, o)) : 0xFFFFFFFFu; }
static uint16_t rd16(const Rom *r, uint32_t o) { return o + 2 <= r->size ? r->data[o] | r->data[o + 1] << 8 : 0; }

int rom_world_init(World *w, const Rom *rom, const SymMap *sym, const char **err)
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
    if (group < 0 || group > 63 || num < 0 || g == 0xFFFFFFFFu) return 0xFFFFFFFFu;
    return ptr_at(r, g + num * 4);
}

/* a layout's border and tilesets (with the family's tile and palette split) into m */
static int layout_fill(const World *w, uint32_t lay, Map *m)
{
    const Rom *r = w->rom;
    int i;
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
        tileset_load(r, ptr_at(r, lay + 0x14), &m->sec, m->attr16, m->prim_tiles, m->prim_meta, w->tile_bits))
        return -1;
    return 0;
}

/* a layout on its own (no map header): grid, border, tilesets; for layouts only setmaplayoutindex uses */
int rom_layout_load(const World *w, uint32_t lay, Map *m)
{
    const Rom *r = w->rom;
    memset(m, 0, sizeof *m);
    if (lay == 0xFFFFFFFFu || lay + 0x1A > r->size) return -1;
    m->rom = r; m->group = m->num = -1;
    if (!(m->grid = load_grid(r, lay, &m->w, &m->h))) return -1;
    if (layout_fill(w, lay, m)) { map_free(m); return -1; }
    m->dive_group = m->dive_num = m->emerge_group = m->emerge_num = -1;
    return 0;
}

int rom_map_load(const World *w, int group, int num, Map *m)
{
    const Rom *r = w->rom;
    uint32_t hdr, lay, ev, cn;
    int i;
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
    if (layout_fill(w, lay, m)) { map_free(m); return -1; }
    m->dive_group = m->dive_num = m->emerge_group = m->emerge_num = -1;
    cn = ptr_at(r, hdr + 0x0C);
    if (cn != 0xFFFFFFFFu) {
        int n = (int)rom_u32(r, cn);
        uint32_t list = ptr_at(r, cn + 4);
        for (i = 0; i < n && i < 8 && list != 0xFFFFFFFFu; i++) {
            uint32_t c = list + i * 12;
            Connection *co = &m->conn[m->nconn];
            uint32_t nh;
            co->dir = r->data[c]; co->offset = (int32_t)rom_u32(r, c + 4); co->group = r->data[c + 8]; co->num = r->data[c + 9];
            if (co->dir == 5) { m->dive_group = co->group; m->dive_num = co->num; continue; }       /* CONNECTION_DIVE */
            if (co->dir == 6) { m->emerge_group = co->group; m->emerge_num = co->num; continue; }   /* CONNECTION_EMERGE */
            if (co->dir < DIR_SOUTH || co->dir > DIR_EAST) continue;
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

/* graphics ids the game has (FireRed 152, Ruby 218, Emerald 239); a hack that moved the table may have added
   some (Ultra Violet: the Hoenn legendaries 152-156): count the entries that still look like a GraphicsInfo */
int rom_object_gfx_count(const World *w)
{
    const Rom *r = w->rom;
    int n = rom_family(r) == FAM_RS ? 218 : rom_family(r) == FAM_E ? 239 : 152;
    while (n < 239) {
        uint32_t info = ptr_at(r, w->gfx_info_ptrs + (uint32_t)n * 4);
        int gw, gh;
        if (info == 0xFFFFFFFFu || info + 0x24 > r->size || rd16(r, info) != 0xFFFF) break;
        gw = rd16(r, info + 8); gh = rd16(r, info + 10);
        if ((gw != 16 && gw != 32 && gw != 64) || (gh != 16 && gh != 32 && gh != 64) || ptr_at(r, info + 0x1C) == 0xFFFFFFFFu) break;
        n++;
    }
    return n;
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

int rom_object_gfx(const World *w, unsigned gfx, Sprite *s)
{
    const Rom *r = w->rom;
    uint32_t info, images, pal_ptr = 0xFFFFFFFFu, e;
    unsigned tag, i;
    memset(s, 0, sizeof *s);
    s->loaded = 1;
    if ((int)gfx >= rom_object_gfx_count(w)) return -1;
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

int rom_surf_blob(const World *w, Sprite *s)
{
    const Rom *r = w->rom;
    uint32_t tbl = 0;
    unsigned i;
    memset(s, 0, sizeof *s);
    s->loaded = 1;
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

int rom_doors(const World *w, DoorGfx **doors)
{
    const Rom *r = w->rom;
    uint32_t t = 0;
    DoorGfx *list;
    int k, n = 0;
    *doors = NULL;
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

/* ---- game data tables (moved from gamedata.c) ------------------------------------------------------------- */

static uint32_t symv(const World *w, const char *a, const char *b)   /* a table by its FireRed or Ruby name */
{
    uint32_t o;
    if (!symmap_lookup(w->sym, a, &o)) return o;
    if (b && !symmap_lookup(w->sym, b, &o)) return o;
    return 0;
}

static unsigned u16at(const Rom *r, uint32_t o) { return o + 2 <= r->size ? (unsigned)(r->data[o] | r->data[o + 1] << 8) : 0; }

static void name_at(const Rom *r, uint32_t t, unsigned i, unsigned stride, uint8_t *out, int len)
{
    int k;
    out[0] = 0xFF;
    if (!t || t + (i + 1) * stride > r->size) return;
    for (k = 0; k < len - 1 && r->data[t + i * stride + (unsigned)k] != 0xFF; k++) out[k] = r->data[t + i * stride + (unsigned)k];
    out[k] = 0xFF;
}

static uint32_t ptr8(const Rom *r, uint32_t o)            /* a ROM pointer at o as an offset, 0 if none */
{
    uint32_t p = o + 4 <= r->size ? rom_u32(r, o) : 0;
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0;
}

static void items_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    static const uint8_t rs_pocket[6] = { 0, POCKET_ITEMS, POCKET_POKE_BALLS, POCKET_TM_CASE, POCKET_BERRY_POUCH, POCKET_KEY_ITEMS };
    uint32_t t = symv(w, "gItems", NULL);
    int fam = rom_family(r), i;
    d->nitems = fam == FAM_FRLG ? 375 : fam == FAM_RS ? 349 : 377;
    if (!t || !(d->items = calloc((size_t)d->nitems, sizeof *d->items))) { d->nitems = 0; return; }
    for (i = 0; i < d->nitems; i++) {
        ItemEntry *e = &d->items[i];
        uint32_t o = t + (uint32_t)i * 44, ds;
        if (o + 44 > r->size) { e->name[0] = 0xFF; continue; }
        name_at(r, t, (unsigned)i, 44, e->name, 14);
        e->price = (uint16_t)u16at(r, o + 16);
        e->hold = r->data[o + 18]; e->hold_param = r->data[o + 19];
        e->pocket = r->data[o + 26];
        if (fam != FAM_FRLG) e->pocket = e->pocket < 6 ? rs_pocket[e->pocket] : 0;
        if ((ds = ptr8(r, o + 20)) != 0) {
            int n = 0;
            while (n < 512 && ds + (uint32_t)n < r->size && r->data[ds + (uint32_t)n] != 0xFF) n++;
            if ((e->desc = malloc((size_t)n + 1))) { memcpy(e->desc, r->data + ds, (size_t)n); e->desc[n] = 0xFF; e->ndesc = n + 1; }
        }
    }
}

static void trainers_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    uint32_t t = symv(w, "gTrainers", NULL), cn = symv(w, "gTrainerClassNames", NULL), money = symv(w, "gTrainerMoneyTable", NULL), o;
    int fam = rom_family(r), i, k, maxcls = 0, defmoney = 5;
    d->ntrainers = fam == FAM_FRLG ? 743 : fam == FAM_RS ? 694 : 855;
    if (!t || !(d->trainers = calloc((size_t)d->ntrainers, sizeof *d->trainers))) { d->ntrainers = 0; return; }
    for (i = 0; i < d->ntrainers; i++) {
        TrainerEntry *e = &d->trainers[i];
        uint32_t party;
        int flags, n;
        o = t + (uint32_t)i * 40;
        if (o + 40 > r->size) break;
        flags = r->data[o]; n = r->data[o + 0x20];
        e->cls = r->data[o + 1]; e->music = r->data[o + 2]; e->pic = r->data[o + 3];
        for (k = 0; k < 12; k++) e->name[k] = r->data[o + 4 + (uint32_t)k];
        for (k = 0; k < 4; k++) e->items[k] = (uint16_t)u16at(r, o + 0x10 + (uint32_t)k * 2);
        e->dbl = r->data[o + 0x18] != 0;
        e->ai_flags = rom_u32(r, o + 0x1C);
        e->custom_moves = flags & 1; e->held_items = (flags >> 1) & 1;
        if (e->cls > maxcls) maxcls = e->cls;
        if (!(party = ptr8(r, o + 0x24)) || n < 1) continue;
        e->nparty = (uint8_t)(n > 6 ? 6 : n);
        for (k = 0; k < e->nparty; k++) {
            TrainerMon *m = &e->party[k];
            uint32_t p = party + (uint32_t)k * ((flags & 1) ? 16u : 8u), mo;
            int q;
            m->iv = (uint16_t)u16at(r, p); m->level = (uint16_t)u16at(r, p + 2); m->species = (uint16_t)u16at(r, p + 4);
            if (flags & 2) m->item = (uint16_t)u16at(r, p + 6);
            mo = p + ((flags & 2) ? 8u : 6u);
            if (flags & 1) for (q = 0; q < 4; q++) m->moves[q] = (uint16_t)u16at(r, mo + (uint32_t)q * 2);
        }
    }
    d->nclasses = maxcls + 1;
    if (!(d->classes = calloc((size_t)d->nclasses, sizeof *d->classes))) { d->nclasses = 0; return; }
    if (money) {                                            /* (class, factor) pairs; the 0xFF entry is the default */
        for (o = money; o + 4 <= r->size && r->data[o] != 0xFF; o += 4) ;
        if (o + 4 <= r->size) defmoney = r->data[o + 1];
    }
    for (i = 0; i < d->nclasses; i++) {
        TrainerClassEntry *c = &d->classes[i];
        name_at(r, cn, (unsigned)i, 13, c->name, 13);
        c->money = (uint8_t)defmoney;
        if (money) for (o = money; o + 4 <= r->size && r->data[o] != 0xFF; o += 4) if (r->data[o] == i) { c->money = r->data[o + 1]; break; }
        /* the engine's battle music and rivals (FireRed classes; the Hoenn games keep these for now) */
        c->battle_music = 297; c->victory_music = 310;
        if (i == 90) { c->battle_music = 299; c->victory_music = 312; }
        if (i == 84 || i == 87) { c->battle_music = 296; c->victory_music = 312; }
        c->rival = i == 81 || i == 89 || i == 90;
    }
}

static void wild_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    static const int nslots[WILD_KINDS] = { 12, 5, 5, 10 };
    uint32_t t = symv(w, "gWildMonHeaders", NULL), o;
    int n = 0, i, k, q;
    if (!t) return;
    for (o = t; o + 20 <= r->size && r->data[o] != 0xFF; o += 20) n++;
    if (!n || !(d->wild = calloc((size_t)n, sizeof *d->wild))) return;
    d->nwild = n;
    for (i = 0; i < n; i++) {
        WildEntry *e = &d->wild[i];
        o = t + (uint32_t)i * 20;
        e->group = (int8_t)r->data[o]; e->num = (int8_t)r->data[o + 1];
        for (k = 0; k < WILD_KINDS; k++) {
            uint32_t info = ptr8(r, o + 4 + (uint32_t)k * 4), mons;
            if (!info || !(mons = ptr8(r, info + 4))) continue;
            e->area[k].rate = r->data[info];
            e->area[k].n = (uint8_t)nslots[k];
            for (q = 0; q < nslots[k]; q++) {
                uint32_t m = mons + (uint32_t)q * 4;
                if (m + 4 > r->size) break;
                e->area[k].slot[q].min = r->data[m]; e->area[k].slot[q].max = r->data[m + 1];
                e->area[k].slot[q].species = (uint16_t)u16at(r, m + 2);
            }
        }
    }
}

static int text_at(const Rom *r, uint32_t p, uint8_t **out)   /* a game string at p (0xFF incl.) into *out */
{
    int n = 0;
    *out = NULL;
    if (!p) return 0;
    while (n < 1024 && p + (uint32_t)n < r->size && r->data[p + (uint32_t)n] != 0xFF) n++;
    if (!(*out = malloc((size_t)n + 1))) return 0;
    memcpy(*out, r->data + p, (size_t)n); (*out)[n] = 0xFF;
    return n + 1;
}

static void misc_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    int fam = rom_family(r), i, k;
    uint32_t t, o, resp;
    /* Pokédex entries */
    if ((t = symv(w, "gPokedexEntries", NULL)) != 0 && (d->dex = calloc(387, sizeof *d->dex))) {
        d->ndex = 387;
        for (i = 0; i < d->ndex; i++) {
            DexEntry *e = &d->dex[i];
            o = t + (uint32_t)i * 36;
            if (o + 36 > r->size) break;
            for (k = 0; k < 12 && r->data[o + (uint32_t)k] != 0xFF; k++) e->category[k] = r->data[o + (uint32_t)k];
            e->category[k] = 0xFF;
            e->height = (uint16_t)u16at(r, o + 12); e->weight = (uint16_t)u16at(r, o + 14);
            e->ntext = text_at(r, ptr8(r, o + 16), &e->text);
            if (fam != FAM_FRLG) e->ntext2 = text_at(r, ptr8(r, o + 20), &e->text2);
        }
    }
    /* heal locations and where a whiteout respawns (FireRed/LeafGreen) */
    if ((t = symv(w, "sHealLocations", NULL)) != 0) {
        resp = symv(w, "sWhiteoutRespawnHealCenterMapIdxs", NULL);
        d->nheal = fam == FAM_FRLG ? 20 : fam == FAM_RS ? 22 : 22;
        if ((d->heal = calloc((size_t)d->nheal, sizeof *d->heal)))
            for (i = 0; i < d->nheal; i++) {
                HealEntry *e = &d->heal[i];
                o = t + (uint32_t)i * 8;
                e->group = (int8_t)r->data[o]; e->num = (int8_t)r->data[o + 1];
                e->x = (int16_t)u16at(r, o + 2); e->y = (int16_t)u16at(r, o + 4);
                e->respawn_group = e->respawn_num = -1;
                if (resp) { e->respawn_group = (int8_t)r->data[resp + (uint32_t)i * 4]; e->respawn_num = (int8_t)r->data[resp + (uint32_t)i * 4 + 2]; }
            }
        else d->nheal = 0;
    }
    /* region map section names */
    if ((d->mapsec_names = malloc(256 * sizeof *d->mapsec_names))) {
        uint32_t names = symv(w, "sMapNames", NULL), entries = symv(w, "gRegionMapEntries", NULL);
        for (i = 0; i < 256; i++) {
            uint32_t p = 0;
            d->mapsec_names[i][0] = 0xFF;
            if (names && i >= 0x58 && i < 0xC5) p = ptr8(r, names + (uint32_t)(i - 0x58) * 4);     /* FireRed: Kanto only */
            if (entries && i < 0x58) p = ptr8(r, entries + (uint32_t)i * 8 + 4);                 /* Hoenn */
            if (p) { for (k = 0; k < 23 && p + (uint32_t)k < r->size && r->data[p + (uint32_t)k] != 0xFF; k++) d->mapsec_names[i][k] = r->data[p + (uint32_t)k];
                     d->mapsec_names[i][k] = 0xFF; }
        }
    }
    /* in-game trades */
    if ((t = symv(w, "sInGameTrades", "gIngameTrades")) != 0) {
        d->ntrades = fam == FAM_FRLG ? 9 : fam == FAM_RS ? 3 : 4;
        if ((d->trades = calloc((size_t)d->ntrades, sizeof *d->trades)))
            for (i = 0; i < d->ntrades; i++) {
                TradeEntry *e = &d->trades[i];
                const uint8_t *p = r->data + t + (uint32_t)i * 0x3C;
                if (t + (uint32_t)(i + 1) * 0x3C > r->size) break;
                memcpy(e->nick, p, 11); memcpy(e->ivs, p + 0x0E, 6); memcpy(e->contest, p + 0x1C, 5); memcpy(e->ot_name, p + 0x2B, 11);
                e->species = (uint16_t)(p[0x0C] | p[0x0D] << 8); e->second_ability = p[0x14];
                e->ot_id = (uint32_t)(p[0x18] | p[0x19] << 8 | p[0x1A] << 16) | (uint32_t)p[0x1B] << 24;
                e->personality = (uint32_t)(p[0x24] | p[0x25] << 8 | p[0x26] << 16) | (uint32_t)p[0x27] << 24;
                e->item = (uint16_t)(p[0x28] | p[0x29] << 8); e->mail = p[0x2A];
                e->ot_gender = p[0x36]; e->sheen = p[0x37]; e->wanted = (uint16_t)(p[0x38] | p[0x39] << 8);
            }
        else d->ntrades = 0;
    }
    /* VS Seeker rematches (FireRed/LeafGreen): six trainer tiers and the map */
    if ((t = symv(w, "sRematches", NULL)) != 0) {
        int n = 0;
        while (n < 221 && t + (uint32_t)n * 16 + 16 <= r->size && u16at(r, t + (uint32_t)n * 16)) n++;
        if (n && (d->rematches = calloc((size_t)n, sizeof *d->rematches))) {
            d->nrematches = n;
            for (i = 0; i < n; i++) {
                o = t + (uint32_t)i * 16;
                for (k = 0; k < 6; k++) d->rematches[i].trainers[k] = (uint16_t)u16at(r, o + (uint32_t)k * 2);
                d->rematches[i].group = (int8_t)u16at(r, o + 12); d->rematches[i].num = (int8_t)u16at(r, o + 14);
            }
        }
    }
}

TextList *gamedata_text_list(GameData *d, const char *key, int n)
{
    TextList *l, *nt;
    int i;
    for (i = 0; i < d->ntexts; i++) if (!strcmp(d->texts[i].key, key)) return &d->texts[i];
    if (n < 1 || !(nt = realloc(d->texts, (size_t)(d->ntexts + 1) * sizeof *nt))) return NULL;
    d->texts = nt;
    l = &d->texts[d->ntexts];
    memset(l, 0, sizeof *l);
    snprintf(l->key, sizeof l->key, "%s", key);
    if (!(l->s = calloc((size_t)n, sizeof *l->s)) || !(l->len = calloc((size_t)n, sizeof *l->len))) { free(l->s); free(l->len); return NULL; }
    l->n = n;
    d->ntexts++;
    return l;
}

static int text_len_at(const Rom *r, uint32_t p)        /* bytes of the game string at p including 0xFF */
{
    int n = 0;
    while (n < 2048 && p + (uint32_t)n < r->size && r->data[p + (uint32_t)n] != 0xFF) n++;
    return n + 1;
}

static void rom_text_into(const Rom *r, TextList *l, int i, uint32_t p)
{
    if (p && p < r->size) gamedata_text_set(l, i, r->data + p, text_len_at(r, p));
}

static void rom_text_table(const World *w, GameData *d, const char *key, const char *sym, int first, int n, int stride, int per)
{
    const Rom *r = w->rom;
    uint32_t t = symv(w, sym, NULL);
    TextList *l;
    int i, k;
    if (!t || !(l = gamedata_text_list(d, key, first + n * per))) return;
    for (i = 0; i < n; i++)
        for (k = 0; k < per; k++) rom_text_into(r, l, first + i * per + k, ptr8(r, t + (uint32_t)(i * stride + k * 4)));
}

/* Ruby/Sapphire's battle texts in FireRed's numbering: the FD placeholder codes of pokeruby's battle_message.h
   (no COPY_VAR_1..3 or TRAINER1_WIN_TEXT) become pokefirered's, and the string ids after 362 move to their
   FireRed names; the Hoenn-only ones (battle tower, referee) go to 400 + their Ruby id. */
static void rs_battle_fixup(TextList *l)
{
    static const uint8_t fd[0x2B] = {
        0x00, 0x01, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14,
        0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x13, 0x27,
        0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x30 };
    static const struct { uint16_t rs, fr; } ids[] = {
        { 364, 375 }, { 375, 367 }, { 376, 368 }, { 377, 369 }, { 378, 370 }, { 379, 383 }, { 380, 376 } };
    uint8_t *s[512] = { 0 };
    int len[512] = { 0 };
    int i, k;
    if (!l || l->n < 512) return;
    for (i = 0; i < l->n && i < 512; i++) {
        uint8_t *t = l->s[i];
        for (k = 0; t && k + 1 < l->len[i] && t[k] != 0xFF; k++) {
            if (t[k] == 0xFD) { k++; if (t[k] < sizeof fd) t[k] = fd[t[k]]; }
            else if (t[k] == 0xFC) { k++; if (t[k] < 25) k += (int)"\0\1\1\1\3\1\1\0\1\0\0\2\1\1\1\0\2\1\1\1\1\0\0\0\0"[t[k]]; }
        }
    }
    for (i = 363; i < 512; i++) { s[i] = l->s[i]; len[i] = l->len[i]; l->s[i] = NULL; l->len[i] = 0; }
    for (i = 363; i < 400; i++) {
        int to = 400 + i;
        for (k = 0; k < (int)(sizeof ids / sizeof *ids); k++) if (ids[k].rs == i) to = ids[k].fr;
        if (to < 512 && s[i]) { free(l->s[to]); l->s[to] = s[i]; l->len[to] = len[i]; s[i] = NULL; }
    }
    for (i = 363; i < 512; i++) free(s[i]);
}

static void texts_from_rom(const World *w, GameData *d)
{
    static const char *const singles[] = {
        "gText_BillSPc", "gText_SomeoneSPc", "gText_SPc", "gText_ProfOakSPc", "gText_HallOfFame_2", "gText_LogOff",
        "gText_WelcomeToHOF", "gText_NowOn", "gText_Other", "gOtherText_Exit",
        "PokedexRating_Text_LessThan10", "PokedexRating_Text_LessThan20", "PokedexRating_Text_LessThan30",
        "PokedexRating_Text_LessThan40", "PokedexRating_Text_LessThan50", "PokedexRating_Text_LessThan60",
        "PokedexRating_Text_LessThan70", "PokedexRating_Text_LessThan80", "PokedexRating_Text_LessThan90",
        "PokedexRating_Text_LessThan100", "PokedexRating_Text_LessThan110", "PokedexRating_Text_LessThan120",
        "PokedexRating_Text_LessThan130", "PokedexRating_Text_LessThan140", "PokedexRating_Text_LessThan150",
        "PokedexRating_Text_Complete" };
    static const char *const menu_singles[] = { "gText_Player", "gText_Time", "gText_Pokedex", "gText_Badges" };
    const Rom *r = w->rom;
    int fam = rom_family(r), i;
    uint32_t o;
    for (i = 0; i < (int)(sizeof singles / sizeof *singles) + 4; i++) {
        const char *nm = i < (int)(sizeof singles / sizeof *singles) ? singles[i] : menu_singles[i - (int)(sizeof singles / sizeof *singles)];
        if ((o = symv(w, nm, NULL)) == 0 || o + 1 >= r->size) continue;
        if (r->data[o] == 0xFF && r->data[o + 1] != 0xFF) o++;     /* the symbol map hit the previous text's end */
        if (r->data[o] != 0xFF) rom_text_into(r, gamedata_text_list(d, nm, 1), 0, o);
    }
    if (fam == FAM_RS) gamedata_text_list(d, "battle", 512);
    rom_text_table(w, d, "battle", "gBattleStringsTable", 12, fam == FAM_FRLG ? 374 : 351, 4, 1);   /* Ruby: ids up to 362 */
    if (fam == FAM_RS) rs_battle_fixup(gamedata_text_list(d, "battle", 0));
    rom_text_table(w, d, "stat_names", "gStatNamesTable", 0, 8, 4, 1);
    if (fam == FAM_RS) rom_text_table(w, d, "stat_names", "gUnknown_08400F58", 0, 8, 4, 1);
    rom_text_table(w, d, "credits", "sCreditsTexts", 0, 40, 12, 2);
    if (fam == FAM_RS) {                    /* gCreditsEntryPointerTable[page][5] -> {u8, text}: page title, then the names */
        uint32_t t = symv(w, "gCreditsEntryPointerTable", NULL);
        int pages = w->rom->profile && w->rom->profile->lang == LANG_DE ? 49 : 52, pg, k;
        TextList *l = t ? gamedata_text_list(d, "credits", pages * 2) : NULL;
        for (pg = 0; l && pg < pages; pg++) {
            uint8_t buf[512];
            int n = 0, first = 1;
            for (k = 0; k < 5; k++) {
                uint32_t e = ptr8(w->rom, t + (uint32_t)(pg * 5 + k) * 4), tx = e ? ptr8(w->rom, e + 4) : 0;
                int len = tx ? text_len_at(w->rom, tx) - 1 : 0;
                if (!tx || len <= 0) continue;
                if (first) { gamedata_text_set(l, pg * 2, w->rom->data + tx, len + 1); first = 0; continue; }
                if (n && n < 500) buf[n++] = 0xFE;
                if (n + len < 500) { memcpy(buf + n, w->rom->data + tx, (size_t)len); n += len; }
            }
            if (first) { static const uint8_t sp[2] = { 0x00, 0xFF }; gamedata_text_set(l, pg * 2, sp, 2); }
            buf[n++] = 0xFF;
            gamedata_text_set(l, pg * 2 + 1, buf, n);
        }
    }
    rom_text_table(w, d, "elevator_floors", "sFloorNamePointers", 0, 15, 4, 1);
    rom_text_table(w, d, "seagallop_destinations", "sSeagallopDestStrings", 0, 8, 4, 1);
    rom_text_table(w, d, "std_strings", "gStdStringPtrs", 0, 29, 4, 1);
    /* FD 07..0D: the strings before gExpandedPlaceholder_Red in ROM order (Sapphire Ruby Aqua Magma Archie Maxie
       Kyogre Groudon); LeafGreen swaps the pairs */
    if ((o = symv(w, "gExpandedPlaceholder_Red", NULL)) > 64 && o < r->size) {
        static const uint8_t fr[7] = { 1, 3, 2, 5, 4, 7, 6 }, lg[7] = { 0, 2, 3, 4, 5, 6, 7 };
        uint32_t st[8], e = o - 1;
        int back, ok = 1;
        TextList *l;
        for (back = 7; back >= 0; back--) {
            uint32_t s0 = e;
            if (e == 0) { ok = 0; break; }
            while (s0 > 0 && r->data[s0 - 1] != 0xFF) s0--;
            st[back] = s0;
            e = s0 - 1;
        }
        if (ok && (l = gamedata_text_list(d, "placeholders", 7)))
            for (i = 0; i < 7; i++) rom_text_into(r, l, i, st[(r->profile && r->profile->game == GAME_LEAFGREEN ? lg : fr)[i]]);
    }
    /* multichoice lists: (texts, count) pairs; each text entry is (text, unused) */
    if ((o = symv(w, "sMultichoiceLists", "gMultichoiceLists")) != 0) {
        int nl = fam == FAM_FRLG ? 65 : 256;
        for (i = 0; i < nl && o + (uint32_t)i * 8 + 8 <= r->size; i++) {
            uint32_t lp = ptr8(r, o + (uint32_t)i * 8);
            int n = r->data[o + (uint32_t)i * 8 + 4], k;
            char key[32];
            TextList *l;
            if (!lp || n < 1 || n > 32) { if (fam == FAM_FRLG) continue; break; }
            snprintf(key, sizeof key, "multichoice/%d", i);
            if ((l = gamedata_text_list(d, key, n))) for (k = 0; k < n; k++) rom_text_into(r, l, k, ptr8(r, lp + (uint32_t)k * 8));
        }
    }
}

int gamedata_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    uint32_t info = symv(w, "gSpeciesInfo", "gBaseStats"), moves = symv(w, "gBattleMoves", NULL);
    uint32_t snames = symv(w, "gSpeciesNames", NULL), mnames = symv(w, "gMoveNames", NULL), t, o;
    unsigned s, k;
    memset(d, 0, sizeof *d);
    d->nspecies = 441; d->nevo = 412; d->nnational = 412; d->nmoves = 355; d->nabilities = 78; d->ntm = 58;
    d->species = calloc((size_t)d->nspecies, sizeof *d->species);
    d->moves = calloc((size_t)d->nmoves, sizeof *d->moves);
    d->ability_names = calloc((size_t)d->nabilities, sizeof *d->ability_names);
    if (!d->species || !d->moves || !d->ability_names) return -1;
    for (s = 0; s < (unsigned)d->nspecies; s++) {
        SpeciesEntry *e = &d->species[s];
        SpeciesData *o2 = &e->d;
        const uint8_t *p;
        if (s >= 412) {                         /* past NUM_SPECIES: the ROM's tables end here (the egg, Unown B-?) */
            if (s == 412) { if ((t = symv(w, "gText_EggNickname", NULL)) != 0) name_at(r, t, 0, 11, e->name, 12); }
            else { memcpy(e->name, d->species[201].name, sizeof e->name); e->d = d->species[201].d; }
            continue;
        }
        name_at(r, snames, s, 11, e->name, 12);
        if (info && info + s * 28 + 28 <= r->size) {
            unsigned ev;
            p = r->data + info + s * 28;
            for (k = 0; k < 6; k++) o2->base[k] = p[k];
            o2->types[0] = p[6]; o2->types[1] = p[7]; o2->catch_rate = p[8]; o2->exp_yield = p[9]; o2->growth = p[0x13];
            ev = p[10] | p[11] << 8;
            for (k = 0; k < 6; k++) o2->ev_yield[k] = (uint8_t)((ev >> (k * 2)) & 3);
            o2->items[0] = (uint16_t)(p[12] | p[13] << 8); o2->items[1] = (uint16_t)(p[14] | p[15] << 8);
            o2->gender = p[16]; o2->egg_cycles = p[17]; o2->friendship = p[18];
            o2->egg_groups[0] = p[20]; o2->egg_groups[1] = p[21]; o2->abilities[0] = p[22]; o2->abilities[1] = p[23]; o2->safari_flee = p[24];
        }
        if ((t = symv(w, "gLevelUpLearnsets", NULL)) != 0) {
            uint32_t ptr = t + s * 4 + 4 <= r->size ? rom_u32(r, t + s * 4) : 0;
            if ((ptr >> 24) == 8) {
                uint16_t tmp[128];
                int n = 0;
                for (o = ptr & 0xFFFFFF; o + 2 <= r->size && n < 128; o += 2) {
                    unsigned v = u16at(r, o);
                    if (v == 0xFFFF) break;
                    tmp[n++] = (uint16_t)v;
                }
                if (n && (e->learnset = malloc((size_t)n * sizeof *tmp))) { memcpy(e->learnset, tmp, (size_t)n * sizeof *tmp); e->nlearn = n; }
            }
        }
        if (s < (unsigned)d->nevo && (t = symv(w, "gEvolutionTable", NULL)) != 0)
            for (k = 0; k < 5; k++) {
                o = t + s * 40u + k * 8;
                e->evo[k].method = (uint16_t)u16at(r, o); e->evo[k].param = (uint16_t)u16at(r, o + 2); e->evo[k].target = (uint16_t)u16at(r, o + 4);
            }
        if ((t = symv(w, "sTMHMLearnsets", "gTMHMLearnsets")) != 0 && t + s * 8 + 8 <= r->size) memcpy(e->tm, r->data + t + s * 8, 8);
        if ((t = symv(w, "sTutorLearnsets", NULL)) != 0) e->tutors = u16at(r, t + s * 2);
        if (s && s < (unsigned)d->nnational) {
            t = symv(w, "sSpeciesToNationalPokedexNum", "gSpeciesToNationalPokedexNum");
            e->national = (uint16_t)(t ? u16at(r, t + (s - 1) * 2) : s <= 251 ? s : 0);
        }
    }
    if ((t = symv(w, "gEggMoves", NULL)) != 0) {                /* species + 20000, its moves, ..., 0xFFFF */
        int i = 0;
        while (i < 1500) {
            unsigned v = u16at(r, t + (uint32_t)i * 2), sp, n = 0;
            uint16_t tmp[10];
            if (v == 0xFFFF || v <= 20000) break;
            sp = v - 20000;
            for (i++; i < 1500; i++) {
                unsigned m = u16at(r, t + (uint32_t)i * 2);
                if (m > 20000 || m == 0xFFFF) break;
                if (n < 10) tmp[n++] = (uint16_t)m;
            }
            if (sp < (unsigned)d->nspecies && !d->species[sp].egg_moves && n && (d->species[sp].egg_moves = malloc(n * sizeof *tmp))) {
                memcpy(d->species[sp].egg_moves, tmp, n * sizeof *tmp); d->species[sp].negg = (int)n;
            }
        }
    }
    if (r->profile && (r->profile->game == GAME_FIRERED || r->profile->game == GAME_LEAFGREEN) && d->nspecies > 410) {
        /* Deoxys: Attack Forme in FireRed, Defense Forme in LeafGreen (battle stats) */
        static const uint8_t atk[6] = { 50, 180, 20, 150, 180, 20 }, def[6] = { 50, 70, 160, 90, 70, 160 };
        SpeciesEntry *e = &d->species[410];
        memcpy(e->battle_base, r->profile->game == GAME_LEAFGREEN ? def : atk, 6);
        e->battle_base[0] = e->d.base[0];
        e->has_battle_base = 1;
    }
    for (k = 0; k < (unsigned)d->nmoves; k++) {
        MoveEntry *m = &d->moves[k];
        name_at(r, mnames, k, 13, m->name, 14);
        if (moves && moves + k * 12 + 12 <= r->size) {
            const uint8_t *p = r->data + moves + k * 12;
            m->d.effect = p[0]; m->d.power = p[1]; m->d.type = p[2]; m->d.accuracy = p[3]; m->d.pp = p[4];
            m->d.sec_chance = p[5]; m->d.target = p[6]; m->d.priority = (int8_t)p[7]; m->d.flags = (int8_t)p[8];
        }
    }
    t = symv(w, "gAbilityNames", NULL);
    for (k = 0; k < (unsigned)d->nabilities; k++) name_at(r, t, k, 13, d->ability_names[k], 14);
    t = symv(w, "gTypeNames", NULL);
    for (k = 0; k < 32; k++) name_at(r, t, k, 7, d->type_names[k], 8);
    if ((t = symv(w, "gTypeEffectiveness", NULL)) != 0) {
        for (o = t; o + 3 <= r->size && r->data[o] != 0xFF; o += 3) d->nchart++;
        if ((d->chart = malloc((size_t)(d->nchart + 1) * 3))) memcpy(d->chart, r->data + t, (size_t)d->nchart * 3);
    }
    if ((t = symv(w, "gExperienceTables", NULL)) != 0)
        for (s = 0; s < 8; s++) for (k = 0; k < 101; k++) d->exp[s][k] = t + (s * 101 + k) * 4 + 4 <= r->size ? rom_u32(r, t + (s * 101 + k) * 4) : 0;
    if ((t = symv(w, "sTMHMMoves", "TMHMMoves")) != 0) for (k = 0; k < 58; k++) d->tm_moves[k] = (uint16_t)u16at(r, t + k * 2);
    if ((t = symv(w, "sTutorMoves", NULL)) != 0) {
        for (k = 0; k < 15; k++) d->tutor_moves[k] = (uint16_t)u16at(r, t + k * 2);
        /* FireRed/LeafGreen: the starters' ultimate moves (Frenzy Plant, Blast Burn, Hydro Cannon) */
        d->tutor_moves[15] = 338; d->tutor_moves[16] = 307; d->tutor_moves[17] = 308;
        if (d->nspecies > 9) { d->species[3].tutors |= 1u << 15; d->species[6].tutors |= 1u << 16; d->species[9].tutors |= 1u << 17; }
        d->ntutor = 18;
    }
    items_from_rom(w, d);
    trainers_from_rom(w, d);
    wild_from_rom(w, d);
    misc_from_rom(w, d);
    texts_from_rom(w, d);
    return 0;
}

/* ---- font, dialogue frame, text colours (moved from text.c) ------------------------------------------------ */

static uint32_t bgr555(unsigned c)
{
    return 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
}

/* the dialogue frame drawn the way each game's window code does it, into t->frame */
static void frame_tile(TextRes *t, const uint8_t *tile, int tx, int ty, int hflip, int vflip)
{
    int x, y;
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            int dy = ty * 8 + y - 112, dx = tx * 8 + x;
            uint8_t c = tile[(vflip ? 7 - y : y) * 8 + (hflip ? 7 - x : x)];
            if (c && dy >= 0 && dy < 48 && dx < 240) t->frame[dy][dx] = c;
        }
}

static void untile4(const uint8_t *src, uint8_t *dst)          /* one 4bpp 8x8 tile -> 64 indices */
{
    int k;
    for (k = 0; k < 64; k++) dst[k] = (uint8_t)((k & 1) ? src[k / 2] >> 4 : src[k / 2] & 15);
}

int textres_rom(TextRes *t, const World *w)
{
    const Rom *r = w->rom;
    int i, k, c;
    uint32_t gfx, pals, glyphs, widths;
    uint8_t tiles[20][64];
    if (rom_family(r) == FAM_RS || rom_family(r) == FAM_E) {   /* Ruby/Sapphire's dialogue frame (Emerald: the same, FRLG's glyphs) */
        int em = rom_family(r) == FAM_E;
        uint32_t fpal[16];
        static const uint16_t map[5][7] = {                 /* sDialogueFrameTilemap */
            {1, 3, 4, 4, 5, 6, 9}, {11, 9, 9, 9, 9, 0x040B, 9}, {7, 9, 9, 9, 9, 10, 9},
            {0x080B, 9, 9, 9, 9, 0x0C0B, 9}, {0x0801, 0x0803, 0x0804, 0x0804, 0x0805, 0x0806, 9} };
        int tx, ty, W = 26, H = 4;
        if (em ? symmap_lookup(w->sym, "gFontNormalLatinGlyphs", &glyphs) || symmap_lookup(w->sym, "gFontNormalLatinGlyphWidths", &widths) ||
                 symmap_lookup(w->sym, "gMessageBox_Gfx", &gfx) || symmap_lookup(w->sym, "gMessageBox_Pal", &pals)
               : symmap_lookup(w->sym, "gFont3LatinGlyphs", &glyphs) || symmap_lookup(w->sym, "sFont3Widths", &widths) ||
                 symmap_lookup(w->sym, "gDialogueFrame_Gfx", &gfx) || symmap_lookup(w->sym, "gFontDefaultPalette", &pals)) return -1;
        if (gfx + 14 * 32 > r->size || pals + 32 > r->size || glyphs + 256 * 64 > r->size || widths + 256 > r->size) return -1;
        for (i = 0; i < 14; i++) untile4(r->data + gfx + i * 32, tiles[i]);
        for (i = 0; i < 16; i++) fpal[i] = bgr555(r->data[pals + i * 2] | r->data[pals + i * 2 + 1] << 8);
        memcpy(t->frame_pal, fpal, sizeof fpal);
        /* the engine's text colours (FireRed window palette 0): 1 white, 2 dark grey text, 3 light grey shadow */
        memcpy(t->pal, fpal, sizeof fpal);
        if (!em) { t->pal[1] = fpal[15]; t->pal[2] = fpal[1]; t->pal[3] = fpal[8]; }
        for (ty = 0; ty < H + 2; ty++)                      /* DrawDialogueFrame(left 0, top 14, width 26, height 4) */
            for (tx = 0; tx < 30; tx++) {
                int mx = tx, my = ty;
                uint16_t e;
                if (my >= H) my = my - H + 3; else if (my > 1) my = 2;
                if (mx >= W + 2) mx = mx - (W + 2) + 4; else if (mx > 2) mx = 3;
                e = (mx < 7 && my < 5) ? map[my][mx] : 9;
                if (em && (my == 1 || my == 3)) e = mx == 0 ? 7 : mx == 5 ? 10 : 9;   /* Emerald: plain sides */
                if ((e & 0x3FF) >= 14) continue;
                frame_tile(t, tiles[e & 0x3FF], tx, 14 + ty, (e & 0x400) != 0, (e & 0x800) != 0);
            }
        if (em) goto glyphs2bpp;
        for (c = 0; c < 256; c++) {                         /* 4bpp 8x16 glyphs: 15 text, 14 shadow, one empty top row */
            const uint8_t *g = r->data + glyphs + (size_t)c * 64;
            int wd = r->data[widths + c], row, col;
            t->width[c] = (uint8_t)wd;
            for (row = 1; row < 15; row++)
                for (col = 0; col < 8 && col < wd; col++) {
                    uint8_t b = g[(row >> 3) * 32 + (row & 7) * 4 + col / 2];
                    unsigned v = (col & 1) ? b >> 4 : b & 15;
                    if (v == 15 || v == 14) t->glyph[c][(row - 1) * GLYPH_W + col] = (uint8_t)(v == 15 ? 1 : 2);
                }
        }
        return 0;
    }
    if (symmap_lookup(w->sym, "sFontNormalLatinGlyphs", &glyphs) || symmap_lookup(w->sym, "sFontNormalLatinGlyphWidths", &widths) ||
        symmap_lookup(w->sym, "gMenuMessageWindow_Gfx", &gfx) || symmap_lookup(w->sym, "gTextWindowPalettes", &pals)) return -1;
    if (gfx + 640 > r->size || pals + 32 > r->size || glyphs + 256 * 64 > r->size || widths + 256 > r->size) return -1;
    for (i = 0; i < 20; i++) untile4(r->data + gfx + i * 32, tiles[i]);
    for (i = 0; i < 16; i++) t->pal[i] = bgr555(r->data[pals + i * 2] | r->data[pals + i * 2 + 1] << 8);
    memcpy(t->frame_pal, t->pal, sizeof t->pal);
    {   /* frame tiles, see WindowFunc_DrawDialogueFrame: left=2 top=15 width=26 */
        int left = 2, top = 15, wd = 26, x;
        static const struct { int dy, tile[4]; int flip; } rows[6] = {
            {-1, {0, 1, 3, 4}, 0}, {0, {5, 6, 8, 9}, 0}, {1, {10, 11, 12, 13}, 0},
            {2, {10, 11, 12, 13}, 1}, {3, {5, 6, 8, 9}, 1}, {4, {0, 1, 3, 4}, 1} };
        for (i = 0; i < 6; i++) {
            int ty = top + rows[i].dy, f = rows[i].flip;
            frame_tile(t, tiles[rows[i].tile[0]], left - 2, ty, 0, f);
            frame_tile(t, tiles[rows[i].tile[1]], left - 1, ty, 0, f);
            if (i == 0 || i == 5) for (x = 0; x < wd; x++) frame_tile(t, tiles[2], left + x, ty, 0, f);
            frame_tile(t, tiles[rows[i].tile[2]], left + wd, ty, 0, f);
            frame_tile(t, tiles[rows[i].tile[3]], left + wd + 1, ty, 0, f);
        }
    }
glyphs2bpp:
    for (c = 0; c < 256; c++) {                             /* 2bpp 16x16 glyphs in four 8x8 quads: 1 text, 2 shadow */
        const uint8_t *g = r->data + glyphs + (size_t)c * 64;
        int wd = r->data[widths + c], tile, row, col;
        t->width[c] = (uint8_t)wd;
        for (tile = 0; tile < 4; tile++) {
            const uint8_t *td = g + tile * 16;
            int tx = (tile & 1) * 8, ty = (tile >> 1) * 8;
            for (row = 0; row < 8; row++) {
                unsigned word = td[row * 2] | td[row * 2 + 1] << 8;    /* high byte = left four pixels */
                for (col = 0; col < 8; col++) {
                    unsigned byte = col < 4 ? word >> 8 : word & 0xFF;
                    unsigned v = (byte >> (2 * (3 - (col & 3)))) & 3;
                    int px = tx + col, py = ty + row;
                    if (v == 0 || v == 3 || px >= wd || py >= GLYPH_H) continue;
                    t->glyph[c][py * GLYPH_W + px] = (uint8_t)v;
                }
            }
        }
    }
    (void)k;
    return 0;
}
