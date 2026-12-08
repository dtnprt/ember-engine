#include "world.h"
#include "pack.h"
#include <stdlib.h>
#include <string.h>

void world_init_pack(World *w, const Rom *stub, struct Pack *p)
{
    memset(w, 0, sizeof *w);
    w->rom = w->code = w->sound = w->assets = stub;
    w->pack = p;
}

uint32_t world_asset(const World *w, const char *name)
{
    return w->pack ? pack_asset(w->pack, name) : 0;
}

uint32_t world_script(const World *w, const char *label)
{
    return w->pack ? pack_script_label(w->pack, label) : 0;
}

/* ---- maps and overworld graphics: from the game pack ---------------------------------------------------------- */

int map_load(const World *w, int group, int num, Map *m)
{
    memset(m, 0, sizeof *m);
    return w->pack ? pack_map_load(w->pack, w, group, num, m) : -1;
}

int map_set_layout(const World *w, Map *m, int index)
{
    return w->pack ? pack_layout_set(w->pack, m, index) : -1;
}

int world_object_gfx_count(const World *w) { return w->pack ? pack_object_gfx_count(w->pack) : 0; }

int world_object_gfx(const World *w, unsigned gfx, Sprite *s)
{
    memset(s, 0, sizeof *s);
    s->loaded = 1;
    return w->pack ? pack_object_gfx(w->pack, gfx, s) : -1;
}

int world_surf_blob(const World *w, Sprite *s)
{
    memset(s, 0, sizeof *s);
    s->loaded = 1;
    return w->pack ? pack_surf_blob(w->pack, s) : -1;
}

int world_doors(const World *w, DoorGfx **doors)
{
    *doors = NULL;
    return w->pack ? pack_doors(w->pack, doors) : 0;
}

void tileset_anim_free(Tileset *t)
{
    int i;
    for (i = 0; i < t->nanim; i++) free(t->anim[i].frames);
    free(t->anim); t->anim = NULL; t->nanim = 0;
}

/* the tiles the animations show at counter c: those that change at c, or (all) every animation's current frame */
void tileset_anim_apply(Tileset *t, unsigned c, int all)
{
    int i;
    for (i = 0; i < t->nanim; i++) {
        const TileAnim *a = &t->anim[i];
        unsigned k, f;
        if (!a->nseq || !a->nframes || a->tile + a->ntiles > t->ntiles) continue;
        if (all) k = c >= a->phase ? (c - a->phase) / a->every : 0;
        else if (c % a->every != a->phase) continue;
        else k = c / a->every;
        f = a->seq[k % a->nseq];
        if (f < a->nframes) memcpy(t->pix + (size_t)a->tile * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)a->ntiles * 64);
    }
}

void map_free(Map *m)
{
    int i;
    tileset_anim_free(&m->pri); tileset_anim_free(&m->sec);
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

void sprite_free(Sprite *s)
{
    int k;
    for (k = 0; k < 9; k++) { free(s->frame[k]); s->frame[k] = NULL; }
    s->nframes = 0; s->ok = 0;
}
