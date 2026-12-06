#include "game.h"
#include <stdlib.h>
#include <string.h>
#include "gen3text.h"

static uint32_t ptr_off(const Rom *r, uint32_t p)
{
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}

/* ---- sprites --------------------------------------------------------------- */

static void sprite_load(const World *w, Sprite *s, unsigned gfx)
{
    const Rom *r = w->rom;
    uint32_t info, images, pal_ptr = 0xFFFFFFFFu, e;
    unsigned tag, i, t, k;
    s->loaded = 1; s->ok = 0;
    if (gfx >= 152) return;
    info = ptr_off(r, rom_u32(r, w->gfx_info_ptrs + gfx * 4));
    if (info == 0xFFFFFFFFu || info + 0x24 > r->size) return;
    tag = r->data[info + 2] | r->data[info + 3] << 8;
    s->w = (int16_t)(r->data[info + 8] | r->data[info + 9] << 8);
    s->h = (int16_t)(r->data[info + 10] | r->data[info + 11] << 8);
    images = ptr_off(r, rom_u32(r, info + 0x1C));
    if (images == 0xFFFFFFFFu || s->w < 8 || s->h < 8 || s->w > 64 || s->h > 64) return;
    for (e = w->sprite_pals; e + 8 <= r->size; e += 8) {
        uint32_t d = rom_u32(r, e);
        if (!d) break;
        if ((unsigned)(r->data[e + 4] | r->data[e + 5] << 8) == tag) { pal_ptr = ptr_off(r, d); break; }
    }
    if (pal_ptr == 0xFFFFFFFFu) return;
    for (i = 0; i < 16; i++) {
        unsigned c = r->data[pal_ptr + i * 2] | r->data[pal_ptr + i * 2 + 1] << 8;
        s->pal[i] = 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
    }
    for (i = 0; i < 9; i++) {
        uint32_t d = ptr_off(r, rom_u32(r, images + i * 8));
        unsigned size = r->data[images + i * 8 + 4] | r->data[images + i * 8 + 5] << 8;
        int tw = s->w / 8;
        if (d == 0xFFFFFFFFu || size != (unsigned)(s->w * s->h / 2) || d + size > r->size) break;
        s->frame[i] = malloc((size_t)s->w * s->h);
        if (!s->frame[i]) break;
        for (t = 0; t < (unsigned)(tw * s->h / 8); t++)
            for (k = 0; k < 64; k++) {
                uint8_t b = r->data[d + t * 32 + k / 2];
                unsigned idx = (k & 1) ? b >> 4 : b & 15;
                int px = (int)(t % tw) * 8 + (int)(k % 8), py = (int)(t / tw) * 8 + (int)(k / 8);
                s->frame[i][py * s->w + px] = (uint8_t)idx;
            }
        s->nframes = (int)i + 1;
    }
    s->ok = s->nframes > 0;
}

static const Sprite *get_sprite(Game *g, unsigned gfx)
{
    Sprite *s;
    if (gfx >= 256) return NULL;
    s = &g->sprites[gfx];
    if (!s->loaded) sprite_load(g->world, s, gfx);
    return s->ok ? s : NULL;
}

static void blit_sprite(uint32_t *fb, const Sprite *s, int frame, int hflip, int sx, int sy)
{
    int x, y;
    if (frame >= s->nframes) frame = 0;
    for (y = 0; y < s->h; y++) {
        int dy = sy + y;
        if (dy < 0 || dy >= SCREEN_H) continue;
        for (x = 0; x < s->w; x++) {
            int dx = sx + x, ux = hflip ? s->w - 1 - x : x;
            uint8_t c = s->frame[frame][y * s->w + ux];
            if (c && dx >= 0 && dx < SCREEN_W) fb[dy * SCREEN_W + dx] = s->pal[c];
        }
    }
}

/* ---- background ------------------------------------------------------------- */

static const int bg_of_layer[3][2] = { {1, 2}, {0, 1}, {0, 2} };   /* [layer type][metatile layer] -> 0 bottom,1 middle,2 top */

static void draw_tile(const Map *m, uint32_t *fb, unsigned entry, int sx, int sy)
{
    unsigned tile = entry & 0x3FF, pal = entry >> 12;
    int hf = (entry >> 10) & 1, vf = (entry >> 11) & 1, px, py;
    const Tileset *ts = tile < NUM_TILES_PRIMARY ? &m->pri : &m->sec;
    const uint8_t *src;
    const uint32_t *pl;
    if (tile >= NUM_TILES_PRIMARY) tile -= NUM_TILES_PRIMARY;
    if (tile >= ts->ntiles || pal >= NUM_PALS_TOTAL) return;
    src = ts->pix + (size_t)tile * 64;
    pl = (pal < NUM_PALS_PRIMARY ? m->pri.pal : m->sec.pal)[pal];
    for (py = 0; py < 8; py++) {
        int dy = sy + py;
        if (dy < 0 || dy >= SCREEN_H) continue;
        for (px = 0; px < 8; px++) {
            int dx = sx + px;
            uint8_t c = src[(vf ? 7 - py : py) * 8 + (hf ? 7 - px : px)];
            if (c && dx >= 0 && dx < SCREEN_W) fb[dy * SCREEN_W + dx] = pl[c];
        }
    }
}

static void draw_bg(const Map *m, uint32_t *fb, int pass, int camx, int camy)
{
    int bx0 = camx >> 4, by0 = camy >> 4, bx, by;
    const Rom *r = m->rom;
    for (by = by0; by <= (camy + SCREEN_H - 1) >> 4; by++)
        for (bx = bx0; bx <= (camx + SCREEN_W - 1) >> 4; bx++) {
            unsigned id = map_draw_id(m, bx, by), type, layer;
            uint32_t mo;
            int sx = bx * 16 - camx, sy = by * 16 - camy;
            if (id >= NUM_METATILES_PRIMARY + 384) id = 0;
            type = (map_attr(m, id) >> 29) & 3;
            if (type > 2) type = 0;
            mo = (id < NUM_METATILES_PRIMARY ? m->pri.meta_off + id * 16 : m->sec.meta_off + (id - NUM_METATILES_PRIMARY) * 16);
            if (mo + 16 > r->size) continue;
            for (layer = 0; layer < 2; layer++) {
                int k;
                if (bg_of_layer[type][layer] != pass) continue;
                for (k = 0; k < 4; k++)
                    draw_tile(m, fb, r->data[mo + (layer * 4 + k) * 2] | r->data[mo + (layer * 4 + k) * 2 + 1] << 8,
                              sx + (k & 1) * 8, sy + (k >> 1) * 8);
            }
        }
}

/* ---- game ------------------------------------------------------------------- */

static const int dx_of[5] = {0, 0, 0, -1, 1}, dy_of[5] = {0, 1, -1, 0, 0};

static void set_music(Game *g) { g->want_music = g->map.music; }


static void init_objects(Game *g);

/* ---- map scripts ---------------------------------------------------------------- */

static uint32_t map_script_entry(const Game *g, int type)
{
    const Rom *r = g->world->rom;
    uint32_t t = rom_u32(r, g->map.header_off + 8), o;
    if ((t >> 24) != 8) return 0;
    for (o = t & 0xFFFFFF; o + 5 <= r->size && r->data[o]; o += 5)
        if (r->data[o] == type) return rom_u32(r, o + 1);
    return 0;
}

static void run_sync(Game *g, uint32_t addr)
{
    if (!addr) return;
    script_start(g, addr, -1);
    script_run(g);
}

static void map_enter(Game *g)
{
    run_sync(g, map_script_entry(g, 3));          /* ON_TRANSITION */
    init_objects(g);
    run_sync(g, map_script_entry(g, 1));          /* ON_LOAD */
}

/* ON_FRAME_TABLE: {var, value, script} entries, ended by var == 0 */
static int frame_scripts(Game *g)
{
    const Rom *r = g->world->rom;
    uint32_t t = map_script_entry(g, 2), o;
    if ((t >> 24) != 8) return 0;
    for (o = t & 0xFFFFFF; o + 8 <= r->size; o += 8) {
        unsigned var = r->data[o] | r->data[o + 1] << 8, val = r->data[o + 2] | r->data[o + 3] << 8;
        if (!var) break;
        if (var >= 0x4000 && g->save.vars[(var - 0x4000) & 0xFF] == val) {
            script_start(g, rom_u32(r, o + 4), -1);
            return g->script.active;
        }
    }
    return 0;
}

static int npc_facing(unsigned movement);
static void init_objects(Game *g)
{
    int i;
    memset(g->objs, 0, sizeof g->objs); memset(&g->pl, 0, sizeof g->pl);
    for (i = 0; i < g->map.nobj; i++) {
        g->objs[i].facing = npc_facing(g->map.obj[i].movement);
        g->objs[i].hidden = g->map.obj[i].flag && flag_get(g, g->map.obj[i].flag);
    }
}

int game_init(Game *g, const World *w, int group, int num, int x, int y, const char **err)
{
    memset(g, 0, sizeof *g);
    g->world = w;
    g->player_gfx = w->rom->profile && w->rom->profile->game == GAME_LEAFGREEN ? 7 : 0;
    if (map_load(w, group, num, &g->map)) { *err = "cannot load map"; return -1; }
    g->x = x; g->y = y; g->facing = DIR_SOUTH; g->want_music = -1;
    if (textres_load(&g->text, w)) { *err = "cannot load text resources"; return -1; }
    {
        int de = w->rom->profile && w->rom->profile->lang == LANG_DE;
        gen3_encode(de ? "ROT" : "RED", g->player_name, 16);
        gen3_encode(de ? "BLAU" : "BLUE", g->rival_name, 16);
    }
    memset(g->str_var, 0xFF, sizeof g->str_var);
    map_enter(g);
    set_music(g);
    return 0;
}

void game_free(Game *g)
{
    int i, k;
    map_free(&g->map);
    for (i = 0; i < 256; i++) for (k = 0; k < 9; k++) free(g->sprites[i].frame[k]);
}

static int object_at(const Game *g, int x, int y)
{
    int i;
    for (i = 0; i < g->map.nobj; i++)
        if (!g->objs[i].hidden && g->map.obj[i].x == x && g->map.obj[i].y == y && g->map.obj[i].gfx < 152) return i;
    return -1;
}

static int blocked(const Game *g, int x, int y)
{
    uint16_t b = map_block(&g->map, x, y);
    if (b == 0xFFFF) return 1;
    if ((b >> 10) & 3) return 1;
    return object_at(g, x, y) >= 0;
}

static int warp_at(const Map *m, int x, int y)
{
    int i;
    for (i = 0; i < m->nwarp; i++) if (m->warp[i].x == x && m->warp[i].y == y) return i;
    return -1;
}

static void do_warp(Game *g, int wi)
{
    Map nm;
    WarpEvent w = g->map.warp[wi];
    int idx;
    if (map_load(g->world, w.group, w.num, &nm)) return;
    idx = w.warp_id < nm.nwarp ? w.warp_id : 0;
    map_free(&g->map);
    g->map = nm;
    if (g->map.nwarp) { g->x = g->map.warp[idx].x; g->y = g->map.warp[idx].y; }
    g->moving = 0; g->just_warped = 1; g->facing = DIR_SOUTH;
    map_enter(g);
    set_music(g);
}

static void arrive(Game *g)
{
    int nx, ny, ci, wi;
    if (g->x < 0 || g->y < 0 || g->x >= g->map.w || g->y >= g->map.h) {
        ci = map_connection_at(&g->map, g->x, g->y, &nx, &ny);
        if (ci >= 0) {
            Map nm;
            int grp = g->map.conn[ci].group, num = g->map.conn[ci].num;
            if (!map_load(g->world, grp, num, &nm)) {
                map_free(&g->map); g->map = nm; g->x = nx; g->y = ny; map_enter(g); set_music(g);
            }
        }
        return;
    }
    wi = warp_at(&g->map, g->x, g->y);
    if (wi >= 0 && !g->just_warped) { do_warp(g, wi); return; }
    for (wi = 0; wi < g->map.ncoord; wi++) {
        if (g->map.coord[wi].x == g->x && g->map.coord[wi].y == g->y && g->map.coord[wi].var >= 0x4000 &&
            g->save.vars[(g->map.coord[wi].var - 0x4000) & 0xFF] == g->map.coord[wi].value) {
            script_start(g, g->map.coord[wi].script, -1);
            return;
        }
    }
}


/* ---- messages ----------------------------------------------------------------- */

static const uint8_t ext_len[] = { 1, 2, 2, 2, 4, 2, 2, 1, 2, 1, 1, 3, 2, 2, 2, 1, 3, 2, 2, 2, 2, 1, 1, 1, 1 };

void game_msg_show(Game *g, const uint8_t *t)
{
    Msg *m = &g->msg;
    int n = 0, k;
    memset(m->surf, 1, sizeof m->surf);
    while (n < (int)sizeof m->buf - 40) {
        uint8_t c = *t++;
        if (c == 0xFD) {
            const uint8_t *src = NULL;
            uint8_t id = *t++;
            if (id == 1) src = g->player_name;
            else if (id >= 2 && id <= 4) src = g->str_var[id - 2];
            else if (id == 6) src = g->rival_name;
            for (k = 0; src && k < 16 && src[k] != 0xFF && n < (int)sizeof m->buf - 40; k++) m->buf[n++] = src[k];
        } else if (c == 0xFC) {
            int len = *t < sizeof ext_len ? ext_len[*t] : 1;
            m->buf[n++] = c;
            for (k = 0; k < len; k++) m->buf[n++] = *t++;
        } else {
            m->buf[n++] = c;
            if (c == 0xFF) break;
        }
    }
    m->buf[n] = 0xFF;
    m->len = n; m->pos = 0; m->x = 0; m->line = 0; m->timer = 0; m->pause = 0; m->arrow_t = 0;
    m->state = MSG_PRINT;
}

void game_msg_close(Game *g) { g->msg.state = MSG_IDLE; }

static void msg_scroll(Msg *m)
{
    memmove(m->surf, m->surf + 16 * MSG_W, (size_t)(MSG_H - 16) * MSG_W);
    memset(m->surf + (MSG_H - 16) * MSG_W, 1, (size_t)16 * MSG_W);
}

void game_msg_update(Game *g)
{
    Msg *m = &g->msg;
    m->arrow_t++;
    switch (m->state) {
    case MSG_PRINT: {
        uint8_t c;
        if (m->pause > 0) { m->pause--; return; }
        if (m->timer > 0) { m->timer--; if (!(g->held & (BTN_A | BTN_B))) return; m->timer = 0; }
        c = m->buf[m->pos++];
        if (c == 0xFF) { m->state = MSG_DONE; m->arrow_t = 0; }
        else if (c == 0xFE) { m->x = 0; if (m->line < 1) m->line++; else msg_scroll(m); }
        else if (c == 0xFB) m->state = MSG_WAIT_PARA;
        else if (c == 0xFA) m->state = MSG_WAIT_SCROLL;
        else if (c == 0xFC) {
            uint8_t k = m->buf[m->pos];
            if (k == 0x08) m->pause = m->buf[m->pos + 1];
            m->pos += k < sizeof ext_len ? ext_len[k] : 1;
        } else {
            m->x += text_draw_glyph(&g->text, m->surf, MSG_W, m->x, m->line * 16, c, 1, 2, 3);
            m->timer = 1;
        }
        break; }
    case MSG_WAIT_PARA:
        if (g->pressed & (BTN_A | BTN_B)) {
            g->pressed = 0; memset(m->surf, 1, sizeof m->surf); m->x = 0; m->line = 0; m->state = MSG_PRINT;
        }
        break;
    case MSG_WAIT_SCROLL:
        if (g->pressed & (BTN_A | BTN_B)) {
            g->pressed = 0; msg_scroll(m); m->x = 0; m->line = 1; m->state = MSG_PRINT;
        }
        break;
    default: break;
    }
}

void game_face_player(Game *g, int obj)
{
    static const int opposite[5] = { 0, DIR_NORTH, DIR_SOUTH, DIR_EAST, DIR_WEST };
    if (obj >= 0 && obj < g->map.nobj) g->objs[obj].facing = opposite[g->facing];
}

void game_warp(Game *g, int group, int num, int warp_id, int x, int y)
{
    Map nm;
    if (map_load(g->world, group, num, &nm)) return;
    map_free(&g->map);
    g->map = nm;
    if (x >= 0 && y >= 0) { g->x = x; g->y = y; }
    else if (warp_id >= 0 && warp_id < g->map.nwarp) { g->x = g->map.warp[warp_id].x; g->y = g->map.warp[warp_id].y; }
    else { g->x = g->map.w / 2; g->y = g->map.h / 2; }
    g->moving = 0; g->just_warped = 1;
    map_enter(g);
    set_music(g);
}

static int interact(Game *g)
{
    int tx = g->x + dx_of[g->facing], ty = g->y + dy_of[g->facing], o, i;
    o = object_at(g, tx, ty);
    if (o >= 0 && g->map.obj[o].script) { script_start(g, g->map.obj[o].script, o); return g->script.active; }
    for (i = 0; i < g->map.nbg; i++) {
        const BgEvent *b = &g->map.bg[i];
        int ok = b->kind == 0 || (b->kind == 1 && g->facing == DIR_NORTH) || (b->kind == 2 && g->facing == DIR_SOUTH) ||
                 (b->kind == 3 && g->facing == DIR_EAST) || (b->kind == 4 && g->facing == DIR_WEST);
        if (b->x == tx && b->y == ty && ok && b->kind <= 4) { script_start(g, b->script, -1); return g->script.active; }
    }
    return 0;
}

/* ---- scripted object movement ------------------------------------------------- */

static const int dir4[4] = { DIR_SOUTH, DIR_NORTH, DIR_WEST, DIR_EAST };

static int obj_index(Game *g, unsigned id)
{
    int k;
    if (id == 0xFF) return -1;
    for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) return k;
    return -2;
}
static ObjState *obj_state(Game *g, int idx) { return idx == -1 ? &g->pl : &g->objs[idx]; }
static void obj_pos(Game *g, int idx, int *x, int *y)
{
    if (idx == -1) { *x = g->x; *y = g->y; } else { *x = g->map.obj[idx].x; *y = g->map.obj[idx].y; }
}
static void obj_set_pos(Game *g, int idx, int x, int y)
{
    if (idx == -1) { g->x = x; g->y = y; } else { g->map.obj[idx].x = (int16_t)x; g->map.obj[idx].y = (int16_t)y; }
}
static void obj_face(Game *g, int idx, int dir) { if (idx == -1) g->facing = dir; else g->objs[idx].facing = dir; }

void game_apply_movement(Game *g, unsigned id, uint32_t off)
{
    int idx = obj_index(g, id);
    if (idx == -2) return;
    obj_state(g, idx)->mv_pc = off; obj_state(g, idx)->walk_dir = 0; obj_state(g, idx)->delay = 0;
}

int game_movement_busy(Game *g, unsigned id)
{
    int idx = obj_index(g, id);
    ObjState *s;
    if (idx == -2) return 0;
    s = obj_state(g, idx);
    return s->mv_pc || s->walk_dir || s->delay > 0;
}

static void mv_update(Game *g, int idx)
{
    ObjState *s = obj_state(g, idx);
    int guard;
    if (s->walk_dir) {
        if (++s->t >= s->frames) {
            int x, y;
            obj_pos(g, idx, &x, &y);
            obj_set_pos(g, idx, x + dx_of[s->walk_dir], y + dy_of[s->walk_dir]);
            s->walk_dir = 0; s->parity ^= 1;
        }
        return;
    }
    if (s->delay > 0) { s->delay--; return; }
    for (guard = 0; s->mv_pc && guard < 16; guard++) {
        unsigned a = g->world->rom->data[s->mv_pc++];
        int frames = 0, d = -1;
        if (a == 0xFE || s->mv_pc >= g->world->rom->size) { s->mv_pc = 0; return; }
        if (a <= 3) d = dir4[a];
        else if (a >= 4 && a <= 7) d = dir4[a - 4];
        else if (a >= 8 && a <= 0xB) { d = dir4[a - 8]; frames = 32; }
        else if (a >= 0xC && a <= 0xF) { d = dir4[a - 0xC]; frames = 32; }
        else if (a >= 0x10 && a <= 0x13) { d = dir4[a - 0x10]; frames = 16; }
        else if (a >= 0x14 && a <= 0x17) { d = dir4[a - 0x14]; frames = 32; }
        else if (a >= 0x18 && a <= 0x1C) { s->delay = 1 << (a - 0x18); return; }
        else if (a >= 0x1D && a <= 0x20) { d = dir4[a - 0x1D]; frames = 8; }
        else if (a >= 0x21 && a <= 0x30) { d = dir4[(a - 0x21) & 3]; s->delay = 16; }
        else if (a >= 0x35 && a <= 0x38) { d = dir4[a - 0x35]; frames = 4; }
        else if (a >= 0x39 && a <= 0x3C) { d = dir4[a - 0x39]; frames = 8; }
        else if (a >= 0x3D && a <= 0x40) { d = dir4[a - 0x3D]; frames = 8; }
        else if (a >= 0x41 && a <= 0x44) { d = dir4[a - 0x41]; frames = 16; }
        else if (a >= 0x4E && a <= 0x51) { d = dir4[a - 0x4E]; frames = 16; }
        else if (a >= 0x52 && a <= 0x55) { d = dir4[a - 0x52]; s->delay = 16; }
        else if (a == 0x4A || a == 0x4B) {
            int x, y, dx, dy;
            obj_pos(g, idx, &x, &y);
            dx = g->x - x; dy = g->y - y;
            d = abs(dx) > abs(dy) ? (dx > 0 ? DIR_EAST : DIR_WEST) : (dy > 0 ? DIR_SOUTH : DIR_NORTH);
            if (a == 0x4B) d = d == DIR_EAST ? DIR_WEST : d == DIR_WEST ? DIR_EAST : d == DIR_SOUTH ? DIR_NORTH : DIR_SOUTH;
        }
        else if (a == 0x60 && idx >= 0) { s->hidden = 1; continue; }
        else if (a == 0x61 && idx >= 0) { s->hidden = 0; continue; }
        else if (a >= 0x62 && a <= 0x66) { s->delay = 32; return; }
        else continue;
        obj_face(g, idx, d);
        if (frames) { s->walk_dir = d; s->t = 0; s->frames = frames; return; }
        if (s->delay) return;
    }
}

static void objects_update(Game *g)
{
    int i;
    for (i = 0; i < g->map.nobj; i++) if (g->objs[i].mv_pc || g->objs[i].walk_dir || g->objs[i].delay) mv_update(g, i);
    if (g->pl.mv_pc || g->pl.walk_dir || g->pl.delay) mv_update(g, -1);
}

static void obj_offset(const ObjState *s, int *ox, int *oy)
{
    int px = s->walk_dir ? s->t * 16 / s->frames : 0;
    *ox = dx_of[s->walk_dir] * px; *oy = dy_of[s->walk_dir] * px;
}

void game_give_mon(Game *g, unsigned species, int level)
{
    if (g->nparty >= 6) return;
    mon_create(g->world, &g->party[g->nparty], species, level, (uint32_t)g->frame * 2654435761u + 12345u * (uint32_t)(g->nparty + 1));
    g->nparty++;
}

void game_update(Game *g, unsigned buttons)
{
    int want = 0;
    if (g->bt.active) { battle_update(g, buttons); return; }
    g->frame++;
    g->pressed = buttons & ~g->prev_buttons; g->prev_buttons = buttons; g->held = buttons;
    objects_update(g);
    if (g->yesno) {
        if (g->pressed & BTN_UP) g->yn_cur = 0;
        if (g->pressed & BTN_DOWN) g->yn_cur = 1;
        if (g->pressed & (BTN_A | BTN_B)) {
            g->save.svars[0xD] = (g->pressed & BTN_B) ? 0 : (uint16_t)(g->yn_cur == 0);
            g->yesno = 0; g->pressed = 0;
        }
        return;
    }
    if (g->script.active || g->msg.state != MSG_IDLE) {
        game_msg_update(g);
        script_run(g);
        if (!g->script.active) game_msg_close(g);
        return;
    }
    if (!g->moving && frame_scripts(g)) return;
    if (g->bump > 0) g->bump--;
    if (g->moving) {
        g->step_t += g->step_len;
        if (g->step_t >= 16) {
            g->x += dx_of[g->facing]; g->y += dy_of[g->facing];
            g->moving = 0; g->step_t = 0; g->parity ^= 1; g->just_warped = 0;
            arrive(g);
        }
        return;
    }
    if (buttons & BTN_UP) want = DIR_NORTH;
    else if (buttons & BTN_DOWN) want = DIR_SOUTH;
    else if (buttons & BTN_LEFT) want = DIR_WEST;
    else if (buttons & BTN_RIGHT) want = DIR_EAST;
    if (!g->moving && (g->pressed & BTN_A) && interact(g)) return;
    if (!want) { g->turn_delay = 0; return; }
    if (want != g->facing) { g->facing = want; g->turn_delay = 8; return; }
    if (g->turn_delay > 0) { g->turn_delay--; return; }
    {
        int tx = g->x + dx_of[want], ty = g->y + dy_of[want];
        if (blocked(g, tx, ty)) {
            int wi = warp_at(&g->map, tx, ty);                /* door in front: walk into it (door tiles are solid in the grid) */
            if (wi >= 0 && object_at(g, tx, ty) < 0) { do_warp(g, wi); return; }
            wi = warp_at(&g->map, g->x, g->y);
            if (wi >= 0 && (map_block(&g->map, tx, ty) == 0xFFFF || (map_block(&g->map, tx, ty) >> 10 & 3))) { do_warp(g, wi); return; }
            g->bump = 8;
            return;
        }
        g->moving = 1; g->step_t = 0; g->step_len = (buttons & BTN_B) ? 2 : 1;
    }
}

static int npc_facing(unsigned movement)
{
    switch (movement) { case 7: return DIR_NORTH; case 9: return DIR_WEST; case 10: return DIR_EAST; default: return DIR_SOUTH; }
}

static void draw_object(Game *g, uint32_t *fb, unsigned gfx, int tx_px, int ty_px, int facing, int walking, int parity, int camx, int camy)
{
    const Sprite *s = get_sprite(g, gfx);
    int frame, flip = 0;
    if (!s) return;
    switch (facing) {
    case DIR_NORTH: frame = walking ? 5 + parity : 1; break;
    case DIR_WEST:  frame = walking ? 7 + parity : 2; break;
    case DIR_EAST:  frame = walking ? 7 + parity : 2; flip = 1; break;
    default:        frame = walking ? 3 + parity : 0; break;
    }
    if (frame >= s->nframes) frame = frame < 3 ? 0 : (facing == DIR_SOUTH ? 0 : facing == DIR_NORTH ? 1 : 2);
    if (frame >= s->nframes) frame = 0;
    blit_sprite(fb, s, frame, flip, tx_px + 8 - s->w / 2 - camx, ty_px + 16 - s->h - camy);
}

void game_render(Game *g, uint32_t *fb)
{
    if (g->bt.active) { battle_render(g, fb); return; }
    int ppx = g->x * 16, ppy = g->y * 16, camx, camy, i, n = 0, order[66];
    int walking;
    if (g->moving) { ppx += dx_of[g->facing] * g->step_t; ppy += dy_of[g->facing] * g->step_t; }
    { int ox, oy; obj_offset(&g->pl, &ox, &oy); ppx += ox; ppy += oy; }
    camx = ppx - (SCREEN_W - 16) / 2; camy = ppy - 72;
    for (i = 0; i < SCREEN_W * SCREEN_H; i++) fb[i] = g->map.pri.pal[0][0];
    draw_bg(&g->map, fb, 0, camx, camy);
    draw_bg(&g->map, fb, 1, camx, camy);
    /* sprites sorted by feet y: objects first, then the player at its position among them */
    for (i = 0; i < g->map.nobj; i++) order[n++] = i;
    order[n++] = -1;
    for (i = 1; i < n; i++) {                               /* insertion sort by y */
        int v = order[i], vy = v < 0 ? ppy : g->map.obj[v].y * 16, j = i - 1;
        while (j >= 0 && (order[j] < 0 ? ppy : g->map.obj[order[j]].y * 16) > vy) { order[j + 1] = order[j]; j--; }
        order[j + 1] = v;
    }
    walking = g->moving;
    for (i = 0; i < n; i++) {
        if (order[i] < 0) {
            int ph = g->moving && g->step_t < 8 ? 1 : 0;
            draw_object(g, fb, (unsigned)g->player_gfx, ppx, ppy, g->facing, (g->moving && ph) || (g->pl.walk_dir && g->pl.t < g->pl.frames / 2), g->pl.walk_dir ? g->pl.parity : g->parity, camx, camy);
            (void)walking;
        } else {
            const ObjectEvent *o = &g->map.obj[order[i]];
            if (o->gfx < 152 && !g->objs[order[i]].hidden)
            {
                const ObjState *os = &g->objs[order[i]];
                int ox, oy;
                obj_offset(os, &ox, &oy);
                draw_object(g, fb, o->gfx, o->x * 16 + ox, o->y * 16 + oy, os->facing, os->walk_dir && os->t < os->frames / 2, os->parity, camx, camy);
            }
        }
    }
    draw_bg(&g->map, fb, 2, camx, camy);
    if (g->yesno) {
        uint8_t surf[48 * MSG_H], t[16];
        int de = g->world->rom->profile && g->world->rom->profile->lang == LANG_DE, x, y;
        memset(surf, 1, sizeof surf);
        gen3_encode(de ? "JA" : "YES", t, 16);
        for (i = 0, x = 10; t[i] != 0xFF; i++) x += text_draw_glyph(&g->text, surf, 48, x, 0, t[i], 1, 2, 3);
        gen3_encode(de ? "NEIN" : "NO", t, 16);
        for (i = 0, x = 10; t[i] != 0xFF; i++) x += text_draw_glyph(&g->text, surf, 48, x, 16, t[i], 1, 2, 3);
        for (y = 0; y < 38; y++) for (x = 0; x < 56; x++) {
            int border = x < 2 || y < 2 || x >= 54 || y >= 36;
            fb[(70 + y) * 240 + 176 + x] = g->text.pal[border ? 2 : 1];
        }
        for (y = 0; y < MSG_H; y++) for (x = 0; x < 48; x++) fb[(74 + y) * 240 + 180 + x] = g->text.pal[surf[y * 48 + x]];
        for (i = 0; i < 5; i++) for (x = 0; x < 5 - 2 * (i > 2 ? i - 2 : 0) && i < 5; x++) fb[(78 + g->yn_cur * 16 + i) * 240 + 181 + x] = g->text.pal[2];
    }
    if (g->msg.state != MSG_IDLE)
        text_draw_dialogue(&g->text, fb, g->msg.surf, g->msg.state == MSG_PRINT ? 0 : 2 + ((g->msg.arrow_t >> 4) & 1));
}
