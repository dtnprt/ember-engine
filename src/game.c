/* Overworld: map, player, objects, scripts hooks, encounters, trainers' line of sight. */
#include "game.h"
#include "gamedata.h"
#include "gfx.h"
#include "frconst.h"
#include "pack.h"
#include "mod.h"
#include "debug.h"
#include "movement_rs.inc"
#include "movement_e.inc"
#include "romread.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t ptr_off(const Rom *r, uint32_t p)
{
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}
static int tgt(const Game *g) { return g->world->rom->profile && g->world->rom->profile->lang == LANG_DE; }

/* ---- sprites --------------------------------------------------------------- */

static const Sprite *get_sprite(Game *g, unsigned gfx)
{
    Sprite *s;
    if (gfx >= 256) return NULL;
    s = &g->sprites[gfx];
    if (!s->loaded) world_object_gfx(g->world, gfx, s);
    return s->ok ? s : NULL;
}

/* The surf blob (sPicTable_SurfBlob, 6 frames of 32x32) drawn with the player's palette. */
static const Sprite *surf_blob(Game *g)
{
    Sprite *s = &g->sprites[255];
    const Sprite *pl = get_sprite(g, (unsigned)field_player_gfx(g));
    if (!s->loaded) world_surf_blob(g->world, s);
    if (!s->ok || !pl) return NULL;
    memcpy(s->pal, pl->pal, sizeof s->pal);
    return s;
}

static void blit_sprite(uint32_t *fb, const Sprite *s, int frame, int hflip, int sx, int sy)
{
    int x, y;
    if (frame >= s->nframes) frame = 0;
    for (y = 0; y < s->h; y++) {
        int dy = sy + y;
        if (dy < 0 || dy >= view_h) continue;
        for (x = 0; x < s->w; x++) {
            int dx = sx + x, ux = hflip ? s->w - 1 - x : x;
            uint8_t c = s->frame[frame][y * s->w + ux];
            if (c && dx >= 0 && dx < view_w) fb[dy * fb_stride + dx] = s->pal[c];
        }
    }
    if (gfx_recording()) gfx_rec(s->frame[frame], s->w, s->h, s->pal, sx, sy, hflip, 0);
}

/* ---- background ------------------------------------------------------------- */

static const int bg_of_layer[3][2] = { {1, 2}, {0, 1}, {0, 2} };   /* [layer type][metatile layer] -> 0 bottom,1 middle,2 top */

static void draw_tile(const Map *m, uint32_t *fb, unsigned entry, int sx, int sy)
{
    unsigned tile = entry & 0x3FF, pal = entry >> 12;
    int hf = (entry >> 10) & 1, vf = (entry >> 11) & 1, px, py;
    const Tileset *ts = tile < (unsigned)m->prim_tiles ? &m->pri : &m->sec;
    const uint8_t *src;
    const uint32_t *pl;
    if (tile >= (unsigned)m->prim_tiles) tile -= (unsigned)m->prim_tiles;
    if (tile >= ts->ntiles || pal >= (unsigned)m->total_pals) return;
    src = ts->pix + (size_t)tile * 64;
    pl = (pal < (unsigned)m->prim_pals ? m->pri.pal : m->sec.pal)[pal];
    for (py = 0; py < 8; py++) {
        int dy = sy + py;
        if (dy < 0 || dy >= view_h) continue;
        for (px = 0; px < 8; px++) {
            int dx = sx + px;
            uint8_t c = src[(vf ? 7 - py : py) * 8 + (hf ? 7 - px : px)];
            if (c && dx >= 0 && dx < view_w) fb[dy * fb_stride + dx] = pl[c];
        }
    }
    if (gfx_recording()) gfx_rec(src, 8, 8, pl, sx, sy, hf, vf);
}

static void draw_bg(const Map *m, uint32_t *fb, int pass, int camx, int camy)
{
    int bx0 = camx >> 4, by0 = camy >> 4, bx, by;
    for (by = by0; by <= (camy + view_h - 1) >> 4; by++)
        for (bx = bx0; bx <= (camx + view_w - 1) >> 4; bx++) {
            unsigned id = map_draw_id(m, bx, by), type, layer;
            const uint16_t *mt;
            int sx = bx * 16 - camx, sy = by * 16 - camy;
            if (id >= (unsigned)m->total_meta) id = 0;
            type = (map_attr(m, id) >> 29) & 3;
            if (type > 2) type = 0;
            if (!(mt = map_metatile(m, id))) continue;
            for (layer = 0; layer < 2; layer++) {
                int k;
                if (bg_of_layer[type][layer] != pass) continue;
                for (k = 0; k < 4; k++)
                    draw_tile(m, fb, mt[layer * 4 + k],
                              sx + (k & 1) * 8, sy + (k >> 1) * 8);
            }
        }
}

/* ---- doors ---------------------------------------------------------------------- */

static int door_gfx_at(Game *g, int x, int y)
{
    unsigned mt = map_block(&g->map, x, y) & 0x3FF;
    int k;
    if (!g->doors_loaded) { g->ndoors = world_doors(g->world, &g->doors); g->doors_loaded = 1; }
    for (k = 0; k < g->ndoors; k++) if (g->doors[k].metatile == mt) return k;
    return -1;
}

int game_door_start(Game *g, int x, int y, int closing)
{
    int e = door_gfx_at(g, x, y), large, sound;
    if (e < 0) { g->door.active = 0; g->door.done = 1; return -1; }
    large = g->doors[e].large; sound = g->doors[e].sound;
    g->door.active = 1; g->door.x = x; g->door.y = y; g->door.gfx = e; g->door.large = large;
    g->door.step = 0; g->door.timer = 0; g->door.closing = closing; g->door.done = 0;
    if (!closing) game_play_se(g, sound ? 18 : 241);
    return 0;
}

/* tile animations: a counter per tileset, as the GBA has them; a newly loaded secondary tileset starts at 0 (or at the
   primary's counter when it says anim_sync), the primary one goes on (walking into the next town keeps the water moving) */
static void tile_anim_update(Game *g)
{
    Tileset *ts[2] = { &g->map.pri, &g->map.sec };
    int s;
    for (s = 0; s < 2; s++) {
        Tileset *t = ts[s];
        unsigned max = t->anim_counter ? t->anim_counter : 0x10000u;
        if (!t->nanim) continue;
        if (!t->anim_applied) {
            if (s == 1) g->tile_anim[1] = t->anim_sync ? g->tile_anim[0] : 0;   /* Mauville, Pacifidlog: in step */
            if (g->tile_anim[s] >= max) g->tile_anim[s] = 0;
            tileset_anim_apply(t, g->tile_anim[s], 1);
            t->anim_applied = 1;
            continue;
        }
        if (++g->tile_anim[s] >= max) g->tile_anim[s] = 0;
        tileset_anim_apply(t, g->tile_anim[s], 0);
    }
}

static void door_update(Game *g)
{
    if (!g->door.active || g->door.done) return;
    if (++g->door.timer >= 4) {
        g->door.timer = 0;
        if (++g->door.step >= 4) {
            g->door.step = 3; g->door.done = 1;
            if (g->door.closing) g->door.active = 0;           /* closed: plain metatile again */
        }
    }
}

static void door_draw(Game *g, uint32_t *fb, int camx, int camy)
{
    static const int open_small[4] = { -1, 0, 4, 8 }, open_large[4] = { -1, 0, 8, 16 };
    const DoorGfx *d;
    int step, off, part, k, px, py;
    if (!g->door.active || g->door.gfx < 0 || g->door.gfx >= g->ndoors) return;
    d = &g->doors[g->door.gfx];
    step = g->door.closing ? 3 - g->door.step : g->door.step;
    off = (g->door.large ? open_large : open_small)[step];
    if (off < 0) return;
    for (part = 0; part < (g->door.large ? 2 : 1); part++) {
        int bx = g->door.x * 16 - camx, by = (g->door.y - (g->door.large ? 1 - part : 0)) * 16 - camy;
        for (k = 0; k < 4; k++) {
            unsigned pal = d->pal[part * 4 + k];
            const uint32_t *pl = (pal < (unsigned)g->map.prim_pals ? g->map.pri.pal : g->map.sec.pal)[pal % (unsigned)g->map.total_pals];
            int tile = off + part * 4 + k;
            const uint8_t *src;
            if (tile >= d->ntiles) return;
            src = d->tiles + tile * 64;
            for (py = 0; py < 8; py++)
                for (px = 0; px < 8; px++) {
                    int dx = bx + (k & 1) * 8 + px, dy = by + (k >> 1) * 8 + py;
                    uint8_t c = src[py * 8 + px];
                    if (dx < 0 || dy < 0 || dx >= view_w || dy >= view_h) continue;
                    fb[dy * fb_stride + dx] = c ? pl[c] : pl[0];
                }
        }
    }
}

/* ---- helpers ------------------------------------------------------------------- */

static const int dx_of[5] = {0, 0, 0, -1, 1}, dy_of[5] = {0, 1, -1, 0, 0};
static const int opposite[5] = { 0, DIR_NORTH, DIR_SOUTH, DIR_EAST, DIR_WEST };

static unsigned grnd(Game *g, unsigned n)
{
    g->rng_seed = (int)((unsigned)g->rng_seed * 1103515245u + 12345u);
    return n ? ((unsigned)g->rng_seed >> 16) % n : 0;
}

#define behavior_at game_behavior_at
#define object_at game_object_at
#define tile_blocked game_tile_blocked
#define interact game_interact
unsigned game_behavior_at(const Game *g, int x, int y)
{
    uint16_t b = map_block(&g->map, x, y);
    if (b == 0xFFFF) return 0;
    return map_attr(&g->map, b & 0x3FF) & 0x1FF;
}
static unsigned encounter_type_at(const Game *g, int x, int y)
{
    uint16_t b = map_block(&g->map, x, y);
    if (b == 0xFFFF) return 0;
    return (map_attr(&g->map, b & 0x3FF) >> 24) & 7;
}

void game_play_se(Game *g, int se) { if (g->nsfx < 8) g->sfx[g->nsfx++] = se; }
void game_play_fanfare(Game *g, int song) { g->fanfare = song; g->fanfare_busy = 1; }
void game_set_music(Game *g, int song) { g->want_music = song; }

static void set_music(Game *g)
{
    g->map_music = g->map.music;
    if (g->saved_music > 0) { g->want_music = g->saved_music; return; }
    g->want_music = g->map.music;
}

static unsigned obj_gfx_max(const Game *g)                 /* graphics ids the game has (FireRed 152, Ruby 218) */
{
    int n = world_object_gfx_count(g->world);
    return (unsigned)(n > 0 ? n : rom_object_gfx_count(g->world));
}

static void init_objects(Game *g);

/* ---- map scripts ---------------------------------------------------------------- */

static uint32_t map_script_entry(const Game *g, int type)
{
    const Rom *r = g->world->code;
    uint32_t t = g->map.map_scripts, o;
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
    g->script.active = 0;
}

/* {var, value, script} tables (ON_FRAME / ON_WARP_INTO): returns the first matching script */
static uint32_t table_script(const Game *g, int type)
{
    const Rom *r = g->world->code;
    uint32_t t = map_script_entry(g, type), o;
    if ((t >> 24) != 8) return 0;
    for (o = t & 0xFFFFFF; o + 8 <= r->size; o += 8) {
        unsigned var = r->data[o] | r->data[o + 1] << 8, val = r->data[o + 2] | r->data[o + 3] << 8;
        if (!var) break;
        if (var >= 0x4000 && var < 0x4100 && g->save.vars[var - 0x4000] == val) return rom_u32(r, o + 4);
    }
    return 0;
}

static void map_enter(Game *g, int warped)
{
    int i;
    for (i = 0; i < 16; i++) g->save.vars[i] = 0;              /* VAR_TEMP_0..F */
    g->weather_now = g->weather_next = -1;                     /* setweather lasts until the next map */
    g->dive_set = 0;                                           /* setdivewarp lasts until the next warp */
    for (i = 0; i < 4; i++) g->save.flags[i] = 0;              /* temp flags 0x00..0x1F */
    g->saved_music = 0;
    field_default_flash(g);
    run_sync(g, map_script_entry(g, 3));          /* ON_TRANSITION */
    init_objects(g);
    run_sync(g, map_script_entry(g, 1));          /* ON_LOAD */
    run_sync(g, map_script_entry(g, 5));          /* ON_RESUME */
    if (warped) run_sync(g, table_script(g, 4));  /* ON_WARP_INTO */
    g->sight_state = 0;
}

void game_run_map_script(Game *g, int type) { run_sync(g, map_script_entry(g, type)); }

/* A map as it looks once its ON_TRANSITION and ON_LOAD scripts ran (setmetatile: doors, bridges, cave mouths),
   worked out on a scratch copy of the game; the caller owns *out (map_free). For planners such as storybot. */
int game_preview_map(const Game *g, int grp, int num, Map *out)
{
    Game *t = malloc(sizeof *t);
    int i;
    if (!t) return -1;
    memcpy(t, g, sizeof *t);
    if (map_load(g->world, grp, num, &t->map)) { free(t); return -1; }
    for (i = 0; i < 16; i++) t->save.vars[i] = 0;
    for (i = 0; i < 4; i++) t->save.flags[i] = 0;
    t->script.active = 0;
    script_quiet = 1;
    run_sync(t, map_script_entry(t, 3));
    run_sync(t, map_script_entry(t, 1));
    script_quiet = 0;
    *out = t->map;
    free(t);
    return 0;
}

static int frame_scripts(Game *g)
{
    uint32_t s = table_script(g, 2);
    if (!s) return 0;
    script_start(g, s, -1);
    return g->script.active;
}

/* OBJ_EVENT_GFX_VAR_0..F (240..255) take their graphics from VAR_OBJ_GFX_ID_0..F (set by map scripts) */
unsigned game_obj_gfx(const Game *g, int i)
{
    unsigned gfx = g->map.obj[i].gfx;
    if (gfx >= 240) gfx = g->save.vars[0x10 + (gfx - 240)];
    return gfx;
}

static void init_objects(Game *g)
{
    int i;
    memset(g->objs, 0, sizeof g->objs); memset(&g->pl, 0, sizeof g->pl);
    for (i = 0; i < g->map.nobj; i++) {
        ObjState *o = &g->objs[i];
        const ObjectEvent *t = &g->map.obj[i];
        o->mv_type = t->movement;
        o->x = t->x; o->y = t->y;
        o->facing = t->movement == 7 ? DIR_NORTH : t->movement == 9 ? DIR_WEST : t->movement == 10 ? DIR_EAST : DIR_SOUTH;
        o->active = !(t->flag && flag_get(g, t->flag)) && game_obj_gfx(g, i) < obj_gfx_max(g);
        o->timer = 30 + (int)grnd(g, 90);
    }
}

/* Objects whose flag got cleared (or that were never removed) appear at their template position. */
static void spawn_objects(Game *g)
{
    int i;
    for (i = 0; i < g->map.nobj; i++) {
        ObjState *o = &g->objs[i];
        const ObjectEvent *t = &g->map.obj[i];
        if (o->active || o->removed || game_obj_gfx(g, i) >= obj_gfx_max(g)) continue;
        if (t->flag && flag_get(g, t->flag)) continue;
        o->active = 1; o->hidden = 0; o->x = t->x; o->y = t->y; o->walk_dir = 0; o->mv_pc = 0;
        o->mv_type = t->movement;
        o->facing = t->movement == 7 ? DIR_NORTH : t->movement == 9 ? DIR_WEST : t->movement == 10 ? DIR_EAST : DIR_SOUTH;
    }
}

int game_obj_index(Game *g, unsigned id)
{
    int k;
    if (id == 0xFF) return -1;
    for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) return k;
    return -2;
}

/* The GBA spawns an object only when it scrolls into view, and checks its hide flag then; objects already on
   screen stay. So a flag change reaches the objects outside the view at once (Mt. Chimney: the grunts at the
   Jagged Pass exit are gone after Maxie, though the script never removes them). */
void game_flag_changed(Game *g, unsigned flag)
{
    int i;
    if (!flag) return;
    for (i = 0; i < g->map.nobj; i++) {
        ObjState *o = &g->objs[i];
        const ObjectEvent *t = &g->map.obj[i];
        int on;
        if (t->flag != flag || (abs(o->x - g->x) <= 8 && abs(o->y - g->y) <= 6)) continue;     /* on screen: stays as it is */
        on = !flag_get(g, flag) && game_obj_gfx(g, i) < obj_gfx_max(g);
        if (on && !o->active) { o->x = t->x; o->y = t->y; o->walk_dir = 0; o->hidden = 0; }
        o->active = on;
    }
}

void game_remove_object(Game *g, unsigned id)
{
    int k = game_obj_index(g, id);
    if (k < 0) return;
    g->objs[k].active = 0; g->objs[k].mv_pc = 0; g->objs[k].walk_dir = 0;
    if (g->map.obj[k].flag) flag_set(g, g->map.obj[k].flag, 1); else g->objs[k].removed = 1;
}

void game_add_object(Game *g, unsigned id)
{
    int k = game_obj_index(g, id);
    if (k < 0) return;
    if (!g->objs[k].active) { g->objs[k].x = g->map.obj[k].x; g->objs[k].y = g->map.obj[k].y; }
    g->objs[k].active = 1; g->objs[k].removed = 0; g->objs[k].hidden = 0;
}

/* ---- init / teardown ------------------------------------------------------------- */

int game_init(Game *g, const World *w, int group, int num, int x, int y, const char **err)
{
    memset(g, 0, sizeof *g);
    g->world = w;
    g->rng_seed = 12345;
    g->player_gfx = 0;
    if (map_load(w, group, num, &g->map)) { *err = "cannot load map"; return -1; }
    g->x = x; g->y = y; g->facing = DIR_SOUTH; g->want_music = -1;
    if (textres_load(&g->text, w)) { *err = "cannot load text resources"; return -1; }
    {
        int de = tgt(g);
        gen3_encode(de ? "ROT" : "RED", g->save.player_name, 16);
        gen3_encode(de ? "BLAU" : "BLUE", g->save.rival_name, 16);
    }
    g->save.money = 3000;
    g->save.respawn_group = 4; g->save.respawn_num = 1; g->save.respawn_x = 6; g->save.respawn_y = 6;
    g->save.trainer_id = 31337; g->save.secret_id = 4242;
    memset(g->str_var, 0xFF, sizeof g->str_var);
    g->sight_obj = -1; g->monpic = 0;
    map_enter(g, 0);
    set_music(g);
    return 0;
}

void game_new(Game *g)
{
    uint32_t reset = world_script(g->world, "EventScript_ResetAllMapFlags");
    int de = ui_de(g), k;
    memset(&g->save, 0, sizeof g->save);
    g->save.money = 3000;
    gen3_encode(de ? "ROT" : "RED", g->save.player_name, 16);
    gen3_encode(de ? "BLAU" : "BLUE", g->save.rival_name, 16);
    for (k = 0; k < 14; k++) g->save.box_names[k][0] = 0xFF;
    g->save.pc_items[0].id = 13; g->save.pc_items[0].qty = 1;   /* gNewGamePCItems: a POTION */
    g->save.trainer_id = (uint16_t)(rand() & 0xFFFF); g->save.secret_id = (uint16_t)(rand() & 0xFFFF);
    g->save.respawn_group = 4; g->save.respawn_num = 0; g->save.respawn_x = 8; g->save.respawn_y = 5;
    g->save.escape_group = -1;
    if (reset) { script_start(g, reset, -1); script_run(g); g->script.active = 0; }
    if (rom_family(g->world->rom) == FAM_FRLG) {
        game_warp(g, 4, 1, -1, 6, 6);                          /* MAP_PALLET_TOWN_PLAYERS_HOUSE_2F */
        g->facing = DIR_NORTH;
    } else {                                                   /* Hoenn: WarpToTruck(), centre of the map */
        g->save.respawn_group = 1; g->save.respawn_num = 0; g->save.respawn_x = 5; g->save.respawn_y = 8; /* Littleroot house (set by the story) */
        game_warp(g, 25, 40, -1, -1, -1);                      /* MAP_INSIDE_OF_TRUCK */
        g->facing = DIR_SOUTH;
        g->truck = 1;                                          /* ExecuteTruckSequence once the field shows */
    }
    naming_open_new_game(g);                                   /* boy/girl, player and rival names */
}

void game_free(Game *g)
{
    int i;
    map_free(&g->map);
    for (i = 0; i < 256; i++) sprite_free(&g->sprites[i]);
    for (i = 0; i < g->ndoors; i++) free(g->doors[i].tiles);
    free(g->doors); g->doors = NULL; g->ndoors = 0; g->doors_loaded = 0;
}

void game_reload_map(Game *g)
{
    Map nm;
    if (map_load(g->world, g->map.group, g->map.num, &nm)) return;
    map_free(&g->map);
    g->map = nm;
    memset(g->rematch, 0, sizeof g->rematch);
    g->floor_box = 0;
    map_enter(g, 0);
    set_music(g);
}

/* ---- collision ---------------------------------------------------------------- */

int game_object_at(const Game *g, int x, int y)
{
    int i;
    for (i = 0; i < g->map.nobj; i++) {
        const ObjState *o = &g->objs[i];
        if (!o->active || o->hidden) continue;
        if (o->x == x && o->y == y) return i;
        if (o->walk_dir && !o->jump && o->x + dx_of[o->walk_dir] == x && o->y + dy_of[o->walk_dir] == y) return i;
    }
    return -1;
}

int game_tile_blocked(const Game *g, int x, int y)
{
    uint16_t b = map_block(&g->map, x, y);
    if (b == 0xFFFF) return 1;
    return (b >> 10) & 3;
}

static int blocked(const Game *g, int x, int y)
{
    if (tile_blocked(g, x, y)) return 1;
    if (g->x == x && g->y == y) return 1;
    return object_at(g, x, y) >= 0;
}

static int warp_at(const Map *m, int x, int y)
{
    int i;
    for (i = 0; i < m->nwarp; i++) if (m->warp[i].x == x && m->warp[i].y == y) return i;
    return -1;
}

static void load_map_at(Game *g, int group, int num, int x, int y, int warped)
{
    Map nm;
    if (map_load(g->world, group, num, &nm)) return;
    if (warped) field_before_warp(g, nm.map_type);
    map_free(&g->map);
    g->map = nm;
    g->step_cb = 0;
    g->x = x; g->y = y;
    g->moving = 0; g->jumping = 0; g->just_warped = 1;
    g->door.active = 0; g->door_seq = 0;
    if (warped && behavior_at(g, x, y) == 0x69) g->door_seq = 3;     /* coming out of a door */
    map_enter(g, warped);
    set_music(g);
    field_map_loaded(g, warped, 0, 0, 0, 0);
}

static void do_warp(Game *g, int wi)
{
    WarpEvent w = g->map.warp[wi];
    Map probe;
    int idx, x = 0, y = 0;
    if (w.num == 127) {                                          /* MAP_DYNAMIC: elevators and the like */
        game_play_se(g, 9);
        game_warp(g, g->save.dyn_group, g->save.dyn_num, g->save.dyn_warp >= 0 && g->save.dyn_warp < 127 ? g->save.dyn_warp : -1,
                  g->save.dyn_warp >= 0 && g->save.dyn_warp < 127 ? -1 : g->save.dyn_x, g->save.dyn_warp >= 0 && g->save.dyn_warp < 127 ? -1 : g->save.dyn_y);
        return;
    }
    if (map_load(g->world, w.group, w.num, &probe)) return;
    idx = w.warp_id < probe.nwarp ? w.warp_id : 0;
    if (idx < probe.nwarp && probe.warp[idx].num == 127) {      /* the target leads back dynamically: remember where we came from */
        g->save.dyn_group = g->map.group; g->save.dyn_num = g->map.num; g->save.dyn_warp = wi; g->save.dyn_x = g->x; g->save.dyn_y = g->y;
    }
    if (probe.nwarp) { x = probe.warp[idx].x; y = probe.warp[idx].y; }
    map_free(&probe);
    game_play_se(g, 9);                                         /* SE_EXIT */
    if (rom_family(g->world->rom) != FAM_FRLG && behavior_at(g, g->x, g->y) == 0x67 && w.group == g->map.group && w.num == g->map.num) {
        /* MB_MOSSDEEP_GYM_WARP (read as MB_REGULAR_WARP) within the map: the objects stay as they are (DoMossdeepGymWarp: SaveObjectEvents, SKIP_OBJECT_EVENT_LOAD),
           so Emerald's turned statues keep their places */
        static ObjState keep[64];
        int k, n = g->map.nobj < 64 ? g->map.nobj : 64;
        memcpy(keep, g->objs, sizeof keep);
        load_map_at(g, w.group, w.num, x, y, 1);
        for (k = 0; k < n && k < g->map.nobj; k++) { g->objs[k].x = keep[k].x; g->objs[k].y = keep[k].y; g->objs[k].facing = keep[k].facing;
            g->objs[k].removed = keep[k].removed; g->objs[k].hidden = keep[k].hidden; g->objs[k].walk_dir = 0; }
    } else
        load_map_at(g, w.group, w.num, x, y, 1);
    g->fade = 16; g->fade_dir = -1;
}

void game_warp(Game *g, int group, int num, int warp_id, int x, int y)
{
    Map probe;
    if (map_load(g->world, group, num, &probe)) return;
    if (x < 0 || y < 0) {
        if (warp_id >= 0 && warp_id < probe.nwarp) { x = probe.warp[warp_id].x; y = probe.warp[warp_id].y; }
        else { x = probe.w / 2; y = probe.h / 2; }
    }
    map_free(&probe);
    load_map_at(g, group, num, x, y, 1);
    g->fade = 16; g->fade_dir = -1;
}

void game_respawn(Game *g)
{
    int k, m;
    for (k = 0; k < g->save.nparty; k++) {
        Mon *p = &g->save.party[k];
        p->hp = p->maxhp; p->status = 0;
        for (m = 0; m < 4; m++) p->pp[m] = (uint8_t)mon_max_pp(g->world, p, m);
    }
    g->save.money -= whiteout_money_loss(g);
    flag_set(g, sys_flag(g, SF_SAFARI_MODE), 0);
    g->script.active = 0; game_msg_close(g);
    game_warp(g, g->save.respawn_group, g->save.respawn_num, -1, g->save.respawn_x, g->save.respawn_y);
    g->facing = DIR_NORTH;
}

/* ---- wild encounters ------------------------------------------------------------- */

static int try_encounter(Game *g)
{
    static const int land_pct[12] = { 20, 20, 10, 10, 10, 10, 5, 5, 4, 4, 1, 1 }, water_pct[5] = { 60, 30, 5, 4, 1 };
    const int *slot_pct;
    int water, nslots;
    unsigned et = encounter_type_at(g, g->x, g->y), beh = behavior_at(g, g->x, g->y);
    const WildArea *wa;
    int rate, roll, k, acc, lv, mn, mx, prev = g->last_behavior;
    if (g->dbg_no_wild) return 0;
    g->last_behavior = (int)beh;
    water = et == 2 && g->save.avatar == 2;
    if ((et != 1 && !water) || !g->save.nparty || getenv("POKE_NO_WILD")) return 0;
    slot_pct = water ? water_pct : land_pct; nslots = water ? 5 : 12;
    if (!(wa = wild_area(g->world, g->map.group, g->map.num, water ? WILD_WATER : WILD_LAND))) return 0;
    rate = wa->rate * 16;
    if (prev != (int)beh && grnd(g, 100) >= 60) return 0;
    rate += g->encounter_buff * 16 / 200;
    if ((int)grnd(g, 1600) >= rate) { g->encounter_buff += wa->rate; return 0; }
    g->encounter_buff = 0;
    roll = (int)grnd(g, 100);
    for (k = 0, acc = 0; k < nslots - 1; k++) { acc += slot_pct[k]; if (roll < acc) break; }
    mn = wa->slot[k].min; mx = wa->slot[k].max;
    if (mx < mn) { int t = mn; mn = mx; mx = t; }
    lv = mn + (int)grnd(g, (unsigned)(mx - mn + 1));
    if (g->repel_steps > 0) {
        int lead = 0, j;
        for (j = 0; j < g->save.nparty; j++) if (g->save.party[j].hp) { lead = g->save.party[j].level; break; }
        if (lv < lead) return 0;
    }
    battle_start_wild(g, wa->slot[k].species, lv);
    return g->bt.active;
}

/* ---- trainers' line of sight --------------------------------------------------------- */

static int trainer_id_of_script(const Game *g, uint32_t script, int *type)
{
    const Rom *r = g->world->code;
    uint32_t o = ptr_off(r, script);
    if (o == 0xFFFFFFFFu || o + 4 > r->size || r->data[o] != 0x5C) return -1;
    *type = r->data[o + 1];
    return r->data[o + 2] | r->data[o + 3] << 8;
}

static int check_sight(Game *g)
{
    int i;
    for (i = 0; i < g->map.nobj; i++) {
        const ObjectEvent *t = &g->map.obj[i];
        ObjState *o = &g->objs[i];
        int tid, type, d, range = t->trainer_range, dir;
        if (!o->active || o->hidden || (t->trainer_type != 1 && t->trainer_type != 3) || range <= 0) continue;
        tid = trainer_id_of_script(g, t->script, &type);
        if (tid < 0 || flag_get(g, 0x500 + (unsigned)tid)) continue;
        for (dir = 1; dir <= 4; dir++) {                        /* TRAINER_TYPE_BURIED (Lavaridge gym) looks every way */
            if (t->trainer_type == 1 && dir != o->facing) continue;
            for (d = 1; d <= range; d++) {
                int tx = o->x + dx_of[dir] * d, ty = o->y + dy_of[dir] * d;
                if (tx == g->x && ty == g->y) {
                    o->facing = dir;
                    g->sight_obj = i; g->sight_state = 1; g->sight_t = 0;
                    game_play_se(g, 0);
                    return 1;
                }
                if (tile_blocked(g, tx, ty) || object_at(g, tx, ty) >= 0) break;
            }
        }
    }
    return 0;
}

static void sight_update(Game *g)
{
    ObjState *o = &g->objs[g->sight_obj];
    g->sight_t++;
    objects_update_one:
    if (o->walk_dir) {
        if (++o->t >= o->frames) {
            o->x += dx_of[o->walk_dir]; o->y += dy_of[o->walk_dir];
            o->walk_dir = 0; o->parity ^= 1;
        }
        return;
    }
    if (g->sight_state == 1) {                                  /* "!" bubble */
        if (g->sight_t > 40) { g->sight_state = 2; g->sight_t = 0; }
        return;
    }
    if (g->sight_state == 2) {                                  /* walk towards the player */
        if (abs(o->x - g->x) + abs(o->y - g->y) > 1) {
            o->walk_dir = o->facing; o->t = 0; o->frames = 16;
            goto objects_update_one;
        }
        g->facing = opposite[o->facing];
        g->sight_state = 0;
        script_start(g, g->map.obj[g->sight_obj].script, g->sight_obj);
        g->sight_obj = -1;
    }
}

/* ---- arriving on a tile ---------------------------------------------------------------- */

static void arrive(Game *g)
{
    int nx, ny, ci, wi;
    field_arrived(g);
    if (g->repel_steps > 0 && --g->repel_steps == 0) {
        gen3_encode(ui_de(g) ? "Die Wirkung von SCHUTZ ist verflogen." : "REPEL's effect wore off...", g->ui.note, sizeof g->ui.note);
        g->ui.note_t = 120;
    }
    if (g->x < 0 || g->y < 0 || g->x >= g->map.w || g->y >= g->map.h) {
        ci = map_connection_at(&g->map, g->x, g->y, &nx, &ny);
        if (ci >= 0) {
            Map nm;
            int grp = g->map.conn[ci].group, num = g->map.conn[ci].num;
            if (!map_load(g->world, grp, num, &nm)) {
                map_free(&g->map); g->map = nm; g->x = nx; g->y = ny; map_enter(g, 0); set_music(g); field_map_loaded(g, 0, 0, 0, 0, 0);
            }
        }
        return;
    }
    wi = warp_at(&g->map, g->x, g->y);
    if (wi >= 0 && !g->just_warped) {
        unsigned b = behavior_at(g, g->x, g->y);
        /* arrow warps (0x62..0x65) trigger by walking against them; other warp tiles trigger on entry */
        if (b < 0x62 || b > 0x65) { do_warp(g, wi); return; }
    }
    for (wi = 0; wi < g->map.ncoord; wi++) {
        if (g->map.coord[wi].x == g->x && g->map.coord[wi].y == g->y && g->map.coord[wi].var >= 0x4000 &&
            g->save.vars[(g->map.coord[wi].var - 0x4000) & 0xFF] == g->map.coord[wi].value) {
            script_start(g, g->map.coord[wi].script, -1);
            if (g->script.active) return;
        }
    }
    if (check_sight(g)) return;
    if (!g->spin_dir && !g->waterfall && daycare_step(g)) return;
    if (g->save.vs_charge < 100 && bag_count(g, 362)) g->save.vs_charge++;
    if (safari_step(g)) return;
    try_encounter(g);
}

/* ---- messages ----------------------------------------------------------------- */

const uint8_t text_ext_len[25] = { 1, 2, 2, 2, 4, 2, 2, 1, 2, 1, 1, 3, 2, 2, 2, 1, 3, 2, 2, 2, 2, 1, 1, 1, 1 };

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
            if (id == 1) src = g->save.player_name;
            else if (id >= 2 && id <= 4) src = g->str_var[id - 2];
            else if (id == 6) src = g->save.rival_name;
            else if (id >= 7 && id <= 13) src = game_text(g->world, "placeholders", id - 7);   /* team / legendary names */
            for (k = 0; src && k < 31 && src[k] != 0xFF && n < (int)sizeof m->buf - 40; k++) m->buf[n++] = src[k];
        } else if (c == 0xFC) {
            int len = *t < sizeof text_ext_len ? text_ext_len[*t] : 1;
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
    int steps = 0;
    m->arrow_t++;
    while (m->state == MSG_PRINT && steps++ < 4) {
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
            m->pos += k < sizeof text_ext_len ? text_ext_len[k] : 1;
        } else {
            m->x += text_draw_glyph(&g->text, m->surf, MSG_W, m->x, m->line * 16, c, 1, 2, 3);
            m->timer = 1;
            if (!(g->held & (BTN_A | BTN_B))) break;
        }
    }
    switch (m->state) {
    case MSG_WAIT_PARA:
        if (g->pressed & (BTN_A | BTN_B)) {
            g->pressed = 0; memset(m->surf, 1, sizeof m->surf); m->x = 0; m->line = 0; m->state = MSG_PRINT;
            game_play_se(g, 5);
        }
        break;
    case MSG_WAIT_SCROLL:
        if (g->pressed & (BTN_A | BTN_B)) {
            g->pressed = 0; msg_scroll(m); m->x = 0; m->line = 1; m->state = MSG_PRINT;
            game_play_se(g, 5);
        }
        break;
    default: break;
    }
}

void game_face_player(Game *g, int obj)
{
    if (obj >= 0 && obj < g->map.nobj) g->objs[obj].facing = opposite[g->facing];
}

/* labels used here must be in script_labels.inc (ember-pack keeps those scripts) */
static uint32_t behavior_script(Game *g, unsigned b)
{
    static const struct { unsigned b; const char *name; } t[] = {
        {0x83, "EventScript_PC"}, {0x85, "EventScript_WallTownMap"}, {0x81, "EventScript_Bookshelf"},
        {0x82, "EventScript_PokeMartShelf"}, {0x90, "EventScript_Food"}, {0xA0, "EventScript_ImpressiveMachine"},
        {0x93, "EventScript_Blueprints"}, {0xA1, "EventScript_VideoGame"}, {0xA2, "EventScript_Burglary"},
        {0x97, "EventScript_Computer"}, {0x89, "EventScript_Cabinet"}, {0x8A, "EventScript_Kitchen"},
        {0x8B, "EventScript_Dresser"}, {0x8C, "EventScript_Snacks"}, {0x94, "EventScript_Painting"},
        {0x95, "EventScript_PowerPlantMachine"}, {0x96, "EventScript_Telephone"}, {0x98, "EventScript_AdvertisingPoster"},
        {0x9A, "EventScript_TrashBin"}, {0x9B, "EventScript_Cup"}, {0x9E, "EventScript_BlinkingLights"},
        {0x9F, "EventScript_NeatlyLinedUpTools"}, {0x8F, "EventScript_Questionnaire"},
    };
    unsigned i;
    for (i = 0; i < sizeof t / sizeof *t; i++)
        if (t[i].b == b) return world_script(g->world, t[i].name);
    return 0;
}

int game_interact(Game *g)
{
    int tx = g->x + dx_of[g->facing], ty = g->y + dy_of[g->facing], o, i;
    o = object_at(g, tx, ty);
    if (o < 0 && behavior_at(g, tx, ty) == 0x80) o = object_at(g, tx + dx_of[g->facing], ty + dy_of[g->facing]);   /* counter */
    if (o >= 0 && g->map.obj[o].script) {
        if (g->objs[o].walk_dir) return 0;
        script_start(g, g->map.obj[o].script, o);
        return g->script.active;
    }
    for (i = 0; i < g->map.nbg; i++) {
        const BgEvent *e = &g->map.bg[i];
        int ok = e->kind == 0 || (e->kind == 1 && g->facing == DIR_NORTH) || (e->kind == 2 && g->facing == DIR_SOUTH) ||
                 (e->kind == 3 && g->facing == DIR_EAST) || (e->kind == 4 && g->facing == DIR_WEST);
        if (e->x == tx && e->y == ty && ok && e->kind <= 4) { script_start(g, e->script, -1); return g->script.active; }
    }
    {
        uint32_t s = behavior_script(g, behavior_at(g, tx, ty));
        if (s) { script_start(g, s, -1); return g->script.active; }
    }
    {
        uint32_t s = field_water_script(g);
        if (s) { script_start(g, s, -1); return g->script.active; }
    }
    return 0;
}

/* Hidden items are found by pressing A while facing them (bg event kind 7). */
static int hidden_item(Game *g)
{
    int tx = g->x + dx_of[g->facing], ty = g->y + dy_of[g->facing], i;
    for (i = 0; i < g->map.nbg; i++) {
        const BgEvent *e = &g->map.bg[i];
        unsigned item, flag;
        if (e->kind != 7 || !((e->x == tx && e->y == ty) || (e->x == g->x && e->y == g->y))) continue;
        item = e->script & 0xFFFF; flag = 0x3E8 + ((e->script >> 16) & 0xFF);
        if (!item || flag_get(g, flag)) continue;
        if (!bag_add(g, item, 1)) {
            uint8_t nm[20], t[96];
            int n;
            flag_set(g, flag, 1);
            item_name(g->world, item, nm);
            n = gen3_encode(ui_de(g) ? "Du hast " : "You found ", t, 40);
            { int k = 0; while (nm[k] != 0xFF && n < 80) t[n++] = nm[k++]; }
            gen3_encode(ui_de(g) ? " gefunden!" : "!", t + n, 30);
            game_msg_show(g, t);
            game_play_fanfare(g, 258);
            return 1;
        }
    }
    return 0;
}

/* ---- scripted object movement ------------------------------------------------- */

static const int dir4[4] = { DIR_SOUTH, DIR_NORTH, DIR_WEST, DIR_EAST };

static ObjState *obj_state(Game *g, int idx) { return idx == -1 ? &g->pl : &g->objs[idx]; }
static void obj_pos(Game *g, int idx, int *x, int *y)
{
    if (idx == -1) { *x = g->x; *y = g->y; } else { *x = g->objs[idx].x; *y = g->objs[idx].y; }
}
static void obj_set_pos(Game *g, int idx, int x, int y)
{
    if (idx == -1) { g->x = x; g->y = y; } else { g->objs[idx].x = x; g->objs[idx].y = y; }
}
static void obj_face(Game *g, int idx, int dir) { if (idx == -1) g->facing = dir; else g->objs[idx].facing = dir; }

void game_apply_movement(Game *g, unsigned id, uint32_t off)
{
    int idx = game_obj_index(g, id);
    if (getenv("POKE_DEBUG")) fprintf(stderr, "applymovement id %u idx %d at %06x\n", id, idx, off);
    if (idx == -2) return;
    obj_state(g, idx)->mv_pc = off; obj_state(g, idx)->walk_dir = 0; obj_state(g, idx)->delay = 0;
}

int game_movement_busy(Game *g, unsigned id)
{
    int idx = game_obj_index(g, id);
    ObjState *s;
    if (idx == -2) return 0;
    s = obj_state(g, idx);
    return s->mv_pc || s->walk_dir || s->delay > 0;
}

/* A scripted walk took the player over a map connection (Briney's boat: Route 104 -> 105 -> 106 -> Dewford). The
   GBA loads the next map when the camera crosses; the running script, the player's own movement and the objects
   still walking along (the boat) come with it, shifted into the new map's coordinates. */
static void cross_connection(Game *g)
{
    int nx, ny, ci = map_connection_at(&g->map, g->x, g->y, &nx, &ny), i, n = 0, dx, dy;
    ObjectEvent ct[8];
    ObjState cs[8];
    ObjState pl = g->pl;
    Script sc = g->script;
    int saved_music = g->saved_music;
    Map nm;
    if (ci < 0 || map_load(g->world, g->map.conn[ci].group, g->map.conn[ci].num, &nm)) return;
    dx = nx - g->x; dy = ny - g->y;
    for (i = 0; i < g->map.nobj && n < 8; i++)
        if (g->objs[i].active && (g->objs[i].mv_pc || g->objs[i].walk_dir)) {
            ct[n] = g->map.obj[i]; cs[n] = g->objs[i];
            cs[n].x += dx; cs[n].y += dy; ct[n].flag = 0; ct[n].script = 0;
            n++;
        }
    map_free(&g->map); g->map = nm; g->x = nx; g->y = ny;
    map_enter(g, 0);
    g->script = sc; g->pl = pl;
    for (i = 0; i < n && g->map.nobj < 64; i++) {
        int k = g->map.nobj++;
        g->map.obj[k] = ct[i]; g->objs[k] = cs[i];
    }
    if (sc.active) { g->saved_music = saved_music; g->map_music = g->map.music; }   /* the script's playbgm (sailing) keeps playing */
    else set_music(g);
    field_map_loaded(g, 0, 0, 0, 0, 0);
}

static void mv_update(Game *g, int idx)
{
    ObjState *s = obj_state(g, idx);
    int guard;
    if (s->walk_dir) {
        if (++s->t >= s->frames) {
            int x, y, n = s->jump == 1 ? 2 : s->jump == 3 ? 0 : 1;
            obj_pos(g, idx, &x, &y);
            obj_set_pos(g, idx, x + dx_of[s->walk_dir] * n, y + dy_of[s->walk_dir] * n);
            s->walk_dir = 0; s->parity ^= 1; s->jump = 0;
            if (idx == -1) g->just_warped = 0;
            if (idx == -1 && (g->x < 0 || g->y < 0 || g->x >= g->map.w || g->y >= g->map.h)) { cross_connection(g); return; }
            if (idx == -1) { uint16_t blk = map_block(&g->map, g->x, g->y); if (blk != 0xFFFF && (blk >> 12) != 15) g->elev = blk >> 12; }   /* stepping off a boat */
            if (idx >= 0 && game_obj_gfx(g, idx) == field_gfx(g, OG_BOULDER)) field_boulder_landed(g, idx);
            if (idx >= 0 && game_obj_gfx(g, idx) == field_gfx(g, OG_BOULDER) && g->objs[idx].active && !g->script.active) {   /* boulder on a Victory Road switch */
                int bx = g->objs[idx].x, by = g->objs[idx].y, c;
                if (game_behavior_at(g, bx, by) == 0x20)
                    for (c = 0; c < g->map.ncoord; c++)
                        if (g->map.coord[c].x == bx && g->map.coord[c].y == by && g->map.coord[c].script) { script_start(g, g->map.coord[c].script, -1); break; }
            }
        }
        return;
    }
    if (s->delay > 0) { s->delay--; return; }
    for (guard = 0; s->mv_pc && guard < 16; guard++) {
        unsigned a = g->world->code->data[s->mv_pc++];
        int frames = 0, d = -1;
        if (rom_family(g->world->rom) == FAM_RS) a = mv_rs_to_frlg[a];       /* the engine speaks FireRed's ids */
        else if (rom_family(g->world->rom) == FAM_E) a = mv_e_to_frlg[a];
        if (a == 0xFE || s->mv_pc >= g->world->code->size) { s->mv_pc = 0; return; }
        if (a <= 7) d = dir4[a & 3];                                               /* face (fast) */
        else if (a >= 0x08 && a <= 0x0B) { d = dir4[a - 0x08]; frames = 64; }      /* walk slower */
        else if (a >= 0x0C && a <= 0x0F) { d = dir4[a - 0x0C]; frames = 32; }      /* walk slow */
        else if (a >= 0x10 && a <= 0x13) { d = dir4[a - 0x10]; frames = 16; }      /* walk normal */
        else if (a >= 0x14 && a <= 0x17) { d = dir4[a - 0x14]; frames = 32; s->jump = 1; }   /* jump 2 */
        else if (a >= 0x18 && a <= 0x1C) { s->delay = 1 << (a - 0x18); return; }  /* delay 1,2,4,8,16 */
        else if (a >= 0x1D && a <= 0x20) { d = dir4[a - 0x1D]; frames = 8; }      /* walk fast */
        else if (a >= 0x21 && a <= 0x30) { d = dir4[(a - 0x21) & 3]; s->delay = a <= 0x24 ? 32 : a <= 0x28 ? 16 : a <= 0x2C ? 8 : 4; }
        else if (a >= 0x31 && a <= 0x34) { d = dir4[a - 0x31]; frames = 8; }      /* ride water current */
        else if (a >= 0x35 && a <= 0x38) { d = dir4[a - 0x35]; frames = 4; }      /* walk faster */
        else if (a >= 0x39 && a <= 0x3C) { d = dir4[a - 0x39]; frames = 8; }      /* slide */
        else if (a >= 0x3D && a <= 0x40) { d = dir4[a - 0x3D]; frames = 8; }      /* player run */
        else if (a >= 0x41 && a <= 0x44) { d = dir4[a - 0x41]; frames = 16; }
        else if (a >= 0x46 && a <= 0x49) { d = dir4[a - 0x46]; frames = 16; s->jump = 2; }   /* jump special: one tile */
        else if (a == 0x4A || a == 0x4B) {
            int x, y, dx, dy;
            obj_pos(g, idx, &x, &y);
            dx = g->x - x; dy = g->y - y;
            if (idx == -1) { dx = 0; dy = 1; }
            d = abs(dx) > abs(dy) ? (dx > 0 ? DIR_EAST : DIR_WEST) : (dy > 0 ? DIR_SOUTH : DIR_NORTH);
            if (a == 0x4B) d = opposite[d];
        }
        else if (a >= 0x4E && a <= 0x51) { d = dir4[a - 0x4E]; frames = 16; s->jump = 2; }   /* jump: one tile */
        else if (a >= 0x52 && a <= 0x59) { d = dir4[(a - 0x52) & 3]; frames = 16; s->jump = 3; }
        else if (a == 0x60 && idx >= 0) { s->hidden = 1; continue; }
        else if (a == 0x61 && idx >= 0) { s->hidden = 0; continue; }
        else if (a >= 0x62 && a <= 0x66) { s->delay = 40; return; }               /* emote bubbles */
        else if (a >= 0x9B && a <= 0x9E) { d = dir4[a - 0x9B]; frames = 32; }
        else continue;
        obj_face(g, idx, d);
        if (frames) { s->walk_dir = d; s->t = 0; s->frames = frames; return; }
        if (s->delay) return;
    }
}

/* Ambient NPC behaviour: wander inside the template range, look around. */
static void npc_ai(Game *g, int i)
{
    ObjState *o = &g->objs[i];
    const ObjectEvent *t = &g->map.obj[i];
    static const int sets[][3] = {
        /* MOVEMENT_TYPE_FACE_DOWN_AND_UP (0x0D) .. FACE_DOWN_LEFT_AND_RIGHT (0x16) */
        {DIR_SOUTH, DIR_NORTH, 0}, {DIR_WEST, DIR_EAST, 0}, {DIR_NORTH, DIR_WEST, 0}, {DIR_NORTH, DIR_EAST, 0},
        {DIR_SOUTH, DIR_WEST, 0}, {DIR_SOUTH, DIR_EAST, 0}, {DIR_SOUTH, DIR_NORTH, DIR_WEST}, {DIR_SOUTH, DIR_NORTH, DIR_EAST},
        {DIR_NORTH, DIR_WEST, DIR_EAST}, {DIR_SOUTH, DIR_WEST, DIR_EAST} };
    if (o->walk_dir || o->mv_pc || o->delay) return;
    if (--o->timer > 0) return;
    o->timer = 48 + (int)grnd(g, 120);
    if (o->mv_type == 1) { o->facing = dir4[grnd(g, 4)]; return; }
    if (o->mv_type >= 0x0D && o->mv_type <= 0x16) {
        const int *p = sets[o->mv_type - 0x0D];
        o->facing = p[grnd(g, p[2] ? 3u : 2u)];
        return;
    }
    if (o->mv_type >= 2 && o->mv_type <= 6) {
        int d, nx, ny;
        if (o->mv_type == 2) d = dir4[grnd(g, 4)];
        else if (o->mv_type <= 4) d = grnd(g, 2) ? DIR_NORTH : DIR_SOUTH;
        else d = grnd(g, 2) ? DIR_WEST : DIR_EAST;
        o->facing = d;
        nx = o->x + dx_of[d]; ny = o->y + dy_of[d];
        if (abs(nx - t->x) > t->range_x || abs(ny - t->y) > t->range_y) return;
        if (blocked(g, nx, ny) || (g->moving && g->x + dx_of[g->facing] == nx && g->y + dy_of[g->facing] == ny)) return;
        if (warp_at(&g->map, nx, ny) >= 0) return;
        { int k; for (k = 0; k < g->nmates; k++) if (abs(g->mates[k].x - nx) + abs(g->mates[k].y - ny) <= 1) return; }   /* co-op players */
        o->walk_dir = d; o->t = 0; o->frames = 16;
    }
}

static void objects_update(Game *g, int ambient)
{
    int i;
    for (i = 0; i < g->map.nobj; i++) {
        ObjState *o = &g->objs[i];
        if (!o->active) continue;
        if (o->mv_pc || o->walk_dir || o->delay) mv_update(g, i);
        else if (ambient) npc_ai(g, i);
    }
    if (g->pl.mv_pc || g->pl.walk_dir || g->pl.delay) mv_update(g, -1);
}

static void obj_offset(const ObjState *s, int *ox, int *oy)
{
    int n = s->jump == 1 ? 32 : s->jump == 3 ? 0 : 16;
    int px = s->walk_dir && s->frames ? s->t * n / s->frames : 0;
    *ox = dx_of[s->walk_dir] * px + s->spr_x; *oy = dy_of[s->walk_dir] * px + s->spr_y;
    if (s->walk_dir && s->jump && s->frames) {
        int t = s->t * 16 / s->frames;                    /* 0..16 */
        *oy -= (s->jump == 1 ? 12 : 6) * (t * (16 - t)) / 64;
    }
}

void game_give_mon(Game *g, unsigned species, int level)
{
    Mon m;
    mon_create(g->world, &m, species, level, (uint32_t)g->frame * 2654435761u + 12345u * (uint32_t)(g->save.nparty + 1) + (uint32_t)g->rng_seed);
    game_give_mon_full(g, &m);
}

/* A mon the player receives: fill in the OT when it has none yet, register it in the Pokédex. */
void game_claim_mon(Game *g, Mon *m)
{
    int k;
    if (!m->ot_name[0] || m->ot_name[0] == 0xFF) {
        for (k = 0; k < 7 && g->save.player_name[k] != 0xFF; k++) m->ot_name[k] = g->save.player_name[k];
        m->ot_name[k] = 0xFF;
        m->ot_id = g->save.trainer_id | (uint32_t)g->save.secret_id << 16;
        m->ot_gender = (uint8_t)g->save.gender;
    }
    if (m->species && m->species < 440 && !m->is_egg) {
        g->save.seen[m->species >> 3] |= (uint8_t)(1 << (m->species & 7));
        g->save.caught[m->species >> 3] |= (uint8_t)(1 << (m->species & 7));
    }
}

int game_give_mon_full(Game *g, const Mon *m)
{
    Mon c = *m;
    game_claim_mon(g, &c);
    if (g->save.nparty >= 6) return -1;
    g->save.party[g->save.nparty] = c;
    return g->save.nparty++;
}

/* ---- update ------------------------------------------------------------------------ */

static int ledge_dir(unsigned b)
{
    switch (b) { case 0x38: return DIR_EAST; case 0x39: return DIR_WEST; case 0x3A: return DIR_NORTH; case 0x3B: return DIR_SOUTH; }
    return 0;
}
static unsigned arrow_for(int dir) { return dir == DIR_EAST ? 0x62u : dir == DIR_WEST ? 0x63u : dir == DIR_NORTH ? 0x64u : 0x65u; }

void game_update(Game *g, unsigned buttons)
{
    int want = 0;
    g->nsfx = 0; g->cry = 0;
    if (g->fanfare_busy > 0) g->fanfare_busy--;
    if (g->fade_dir) {                                          /* screen fades run on top of everything */
        g->fade += g->fade_dir;
        if (g->fade <= 0) { g->fade = 0; g->fade_dir = 0; }
        if (g->fade >= 16) { g->fade = 16; g->fade_dir = 0; }
    }
    if (g->bt.active) { battle_update(g, buttons); g->in_battle = 1; return; }
    if (g->in_battle) {                         /* back on the field: ON_RESUME runs (Route 12/16 Snorlax leave this way) */
        Script saved = g->script;
        g->in_battle = 0;
        run_sync(g, map_script_entry(g, 5));
        g->script = saved;
    }
    g->frame++;
    g->save.play_frames++;
    door_update(g);
    tile_anim_update(g);
    g->pressed = buttons & ~g->prev_buttons; g->prev_buttons = buttons; g->held = buttons;
    if (g->ui.note_t > 0) g->ui.note_t--;
    if (g->poison_flash > 0) g->poison_flash--;
    if (g->shake_n > 0) {                                         /* ShakeScreen / elevator */
        if (++g->shake_t % (g->shake_dur > 0 ? g->shake_dur : 1) == 0) {
            g->shake_dx = g->shake_dx ? 0 : g->shake_ax; g->shake_dy = g->shake_dy ? 0 : g->shake_ay;
            if (--g->shake_n == 0) g->shake_dx = g->shake_dy = 0;
        }
    }
    if (g->blackout) { g->blackout = 0; game_respawn(g); return; }
    if (g->nick_mon && g->ui.mode == UI_NONE && g->fade_dir == 0) { nick_ask_open(g, g->nick_mon); g->nick_mon = NULL; return; }
    if (g->ui.mode != UI_NONE && g->ui.mode != UI_MULTI && g->ui.mode != UI_SHOP && g->ui.mode != UI_SHOP_QTY) { menu_update(g); return; }
    spawn_objects(g);
    objects_update(g, !g->script.active && g->msg.state == MSG_IDLE && g->sight_state == 0);
    if (g->ui.mode != UI_NONE) { game_msg_update(g); menu_update(g); return; }
    if (g->yesno) {
        if (g->msg.state == MSG_PRINT) game_msg_update(g);
        if (g->pressed & BTN_UP) { if (g->yn_cur) game_play_se(g, 5); g->yn_cur = 0; }
        if (g->pressed & BTN_DOWN) { if (!g->yn_cur) game_play_se(g, 5); g->yn_cur = 1; }
        if (g->pressed & (BTN_A | BTN_B)) {
            g->save.svars[0xD] = (g->pressed & BTN_B) ? 0 : (uint16_t)(g->yn_cur == 0);
            g->yesno = 0; g->pressed = 0;
            game_play_se(g, 5);
        }
        return;
    }
    if (g->sight_state) { sight_update(g); return; }
    specials_field_update(g);
    if (field_truck_update(g)) return;
    if (g->door_seq && !g->script.active) {
        switch (g->door_seq) {
        case 1:                                                 /* door opening in front of the player */
            if (g->door.done) { g->door_seq = 2; g->moving = 1; g->step_t = 0; g->step_len = 1; }
            return;
        case 2:                                                 /* walking into the door */
            if (++g->step_t < 16) return;
            g->x += dx_of[g->facing]; g->y += dy_of[g->facing];
            g->moving = 0; g->step_t = 0; g->door_seq = 0;
            { int wi = warp_at(&g->map, g->x, g->y); if (wi >= 0) do_warp(g, wi); }
            return;
        case 3:                                                 /* arrived inside a door: open it */
            if (g->fade_dir) return;
            if (!g->door.active && game_door_start(g, g->x, g->y, 0)) { g->door_seq = 0; return; }
            if (g->door.done) { g->door_seq = 4; g->facing = DIR_SOUTH; g->moving = 1; g->step_t = 0; g->step_len = 1; }
            return;
        case 4:                                                 /* step out */
            if (++g->step_t < 16) return;
            g->y += 1; g->moving = 0; g->step_t = 0; g->parity ^= 1; g->just_warped = 0;
            game_door_start(g, g->x, g->y - 1, 1);
            g->door_seq = 5;
            arrive(g);
            return;
        case 5:
            if (!g->door.active) g->door_seq = 0;
            return;
        default: g->door_seq = 0;
        }
    }
    if (g->script.active || g->msg.state != MSG_IDLE) {
        game_msg_update(g);
        if (g->script.active) script_run(g);
        else if (g->msg.state == MSG_DONE && (g->pressed & (BTN_A | BTN_B))) {
            game_msg_close(g);
            if (g->blackout_after_msg) { g->blackout_after_msg = 0; g->blackout = 1; }
        }
        if (!g->script.active && !g->bt.active && g->ui.mode == UI_NONE && g->msg.state == MSG_DONE && !g->msg.len) game_msg_close(g);
        return;
    }
    if (!g->moving && !g->jumping && frame_scripts(g)) return;
    if (g->bump > 0) g->bump--;
    if (g->fish_state) { field_update_fishing(g); return; }
    if (g->jumping) {
        if (++g->step_t >= (g->hop ? 16 : 32)) {
            int n = g->hop ? 1 : 2;
            g->x += dx_of[g->facing] * n; g->y += dy_of[g->facing] * n;
            g->jumping = 0; g->hop = 0; g->step_t = 0; g->parity ^= 1; g->just_warped = 0;
            arrive(g);
        }
        return;
    }
    if (!g->moving) {
        int fd = field_forced_dir(g);
        if (fd) { g->facing = fd; g->moving = 1; g->step_t = 0; g->step_len = g->spin_dir ? 2 : 1; return; }
    }
    if (g->moving) {
        g->step_t += g->step_len;
        if (g->step_t < 16) return;
        g->x += dx_of[g->facing]; g->y += dy_of[g->facing];
        g->moving = 0; g->step_t = 0; g->parity ^= 1; g->just_warped = 0;
        arrive(g);
        if (g->script.active || g->bt.active || g->sight_state || g->msg.state != MSG_IDLE) return;
        if (!(buttons & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT))) return;
    }
    if (g->pressed & BTN_START) { menu_open_start(g); game_play_se(g, 5); return; }
    if (buttons & BTN_UP) want = DIR_NORTH;
    else if (buttons & BTN_DOWN) want = DIR_SOUTH;
    else if (buttons & BTN_LEFT) want = DIR_WEST;
    else if (buttons & BTN_RIGHT) want = DIR_EAST;
    if ((g->pressed & BTN_A) && g->nmates) {                    /* co-op: talking to another player */
        int k, tx = g->x + dx_of[g->facing], ty = g->y + dy_of[g->facing];
        for (k = 0; k < g->nmates; k++) if (g->mates[k].x == tx && g->mates[k].y == ty) { g->coop_talk = g->mates[k].color; game_play_se(g, 5); return; }
    }
    if ((g->pressed & BTN_A) && (interact(g) || hidden_item(g))) { game_play_se(g, 5); return; }
    if ((g->pressed & BTN_B) && g->save.avatar == 3) { uint32_t ds = field_dive_script(g, 1); if (ds) { script_start(g, ds, -1); return; } }
    if (!want) { g->turn_delay = 0; return; }
    if (want != g->facing) { g->facing = want; g->turn_delay = 6; return; }
    if (g->turn_delay > 0) { g->turn_delay--; if (g->turn_delay) return; }
    {
        int tx = g->x + dx_of[want], ty = g->y + dy_of[want];
        unsigned b = behavior_at(g, tx, ty);
        int here_warp = warp_at(&g->map, g->x, g->y);
        if (here_warp >= 0 && behavior_at(g, g->x, g->y) == arrow_for(want)) { do_warp(g, here_warp); return; }   /* before water checks: the S.S. Anne gangway */
        if (g->dbg_noclip && tx >= 0 && ty >= 0 && tx < g->map.w && ty < g->map.h && warp_at(&g->map, tx, ty) < 0) {
            g->moving = 1; g->step_t = 0; g->step_len = 2;   /* debug: through walls, water and people */
            return;
        }
        if (field_try_move(g, want)) return;
        if (ledge_dir(b) == want && !blocked(g, tx + dx_of[want], ty + dy_of[want]) && object_at(g, tx, ty) < 0) {
            g->jumping = 1; g->step_t = 0;
            game_play_se(g, 10);
            return;
        }
        if (blocked(g, tx, ty) || ledge_dir(b)) {
            int wi = warp_at(&g->map, tx, ty);                /* door in front: walk into it (door tiles are solid in the grid) */
            if (wi >= 0 && b != 0 && object_at(g, tx, ty) < 0) {   /* behaviour 0: no warp tile (a closed door, IsWarpMetatileBehavior) */
                if (b == 0x69 && !game_door_start(g, tx, ty, 0)) { g->door_seq = 1; return; }
                do_warp(g, wi); return;
            }
            if (here_warp >= 0 && (map_block(&g->map, tx, ty) == 0xFFFF || (map_block(&g->map, tx, ty) >> 10 & 3))) {
                do_warp(g, here_warp); return;
            }
            if (!g->bump) game_play_se(g, 7);
            g->bump = 16;
            return;
        }
        g->moving = 1; g->step_t = 0; g->step_len = g->save.avatar == 1 ? 4 : (buttons & BTN_B) && g->save.avatar == 0 ? 2 : 1;
    }
}

/* ---- rendering ------------------------------------------------------------------- */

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

static void draw_shadow(uint32_t *fb, int x, int y)
{
    int i, j;
    for (j = 0; j < 4; j++) for (i = 0; i < 12; i++) {
        int X = x + 2 + i, Y = y + 13 + j;
        if ((j == 0 || j == 3) && (i < 2 || i > 9)) continue;
        if (X >= 0 && X < view_w && Y >= 0 && Y < view_h) {
            uint32_t c = fb[Y * fb_stride + X];
            fb[Y * fb_stride + X] = 0xFF000000u | ((c >> 1) & 0x7F7F7F);
        }
    }
}

static void draw_bubble(uint32_t *fb, int x, int y)
{
    static const char *art[12] = {
        " ######### ", "#.........#", "#....X....#", "#....X....#", "#....X....#", "#....X....#",
        "#.........#", "#....X....#", "#.........#", " ####.#### ", "     .#    ", "     #     " };
    int i, j;
    for (j = 0; j < 12; j++) for (i = 0; art[j][i]; i++) {
        int X = x + i, Y = y + j;
        uint32_t c = art[j][i] == '#' ? 0xFF303030u : art[j][i] == '.' ? 0xFFFFFFFFu : art[j][i] == 'X' ? 0xFF2020D0u : 0;
        if (c && X >= 0 && X < view_w && Y >= 0 && Y < view_h) fb[Y * fb_stride + X] = c;
    }
}

int view_w = SCREEN_W, view_h = SCREEN_H, fb_stride = SCREEN_W;

/* ---- the 240x160 UI in a larger view ---------------------------------------------------------
   Full-screen UIs and battles are drawn at 240x160, centred, and their edge rows/columns are stretched out to
   the view's border. Boxes over the field are drawn into a transparent layer; every group of touching boxes is
   then anchored to the side of the view it sits on (start menu top right, money box top left, text box bottom
   centre), so the layout keeps its look on a wider screen. */
static uint32_t ui_layer[SCREEN_W * SCREEN_H];

static uint32_t mode_of(const uint32_t *px, int n)         /* most frequent colour */
{
    uint32_t key[256]; int cnt[256], i, best = 0;
    memset(cnt, 0, sizeof cnt);
    for (i = 0; i < n; i++) {
        unsigned h = (px[i] * 2654435761u) >> 24;
        int probe = 0;
        while (cnt[h] && key[h] != px[i] && probe++ < 256) h = (h + 1) & 255;
        if (probe >= 256) continue;
        key[h] = px[i]; cnt[h]++;
    }
    for (i = 1; i < 256; i++) if (cnt[i] > cnt[best]) best = i;
    return cnt[best] ? key[best] : px[0];
}

/* Colour of the margins beside layer row y in battles: the most frequent colour of 7 rows across the whole width, so
   the background bands continue while thin lines, platforms and boxes do not smear outwards. */
static uint32_t edge_colour(int y)
{
    static uint32_t px[7 * SCREEN_W / 2];
    int n = 0, yy, x;
    for (yy = y - 3; yy <= y + 3; yy++) {
        if (yy < 0 || yy >= SCREEN_H) continue;
        for (x = 0; x < SCREEN_W; x += 2) px[n++] = ui_layer[yy * SCREEN_W + x];
    }
    return mode_of(px, n);
}

static void full_ui(Game *g, uint32_t *fb, void (*draw)(Game *, uint32_t *), int battle)
{
    int ox = (view_w - SCREEN_W) / 2, oy = battle ? view_h - SCREEN_H : (view_h - SCREEN_H) / 2, x, y;
    uint32_t backdrop = 0;
    if (view_w == SCREEN_W && view_h == SCREEN_H) { fb_stride = SCREEN_W; draw(g, fb); return; }
    fb_stride = SCREEN_W; draw(g, ui_layer); fb_stride = view_w;
    if (view_w < SCREEN_W || view_h < SCREEN_H) {              /* a view smaller than the GBA picture: its middle */
        int sx = view_w < SCREEN_W ? (SCREEN_W - view_w) / 2 : 0, sy = view_h < SCREEN_H ? (SCREEN_H - view_h) / 2 : 0;
        int w = view_w < SCREEN_W ? view_w : SCREEN_W, h = view_h < SCREEN_H ? view_h : SCREEN_H;
        for (y = 0; y < view_h; y++) for (x = 0; x < view_w; x++) fb[y * view_w + x] = 0xFF000000u;
        ox = (view_w - w) / 2; oy = (view_h - h) / 2;
        for (y = 0; y < h; y++) {
            memcpy(fb + (y + oy) * view_w + ox, ui_layer + (y + sy) * SCREEN_W + sx, (size_t)w * sizeof *fb);
            memcpy(gfx_tmask + (y + oy) * view_w + ox, gfx_lmask + (y + sy) * SCREEN_W + sx, (size_t)w);
        }
        return;
    }
    if (!battle) {                                             /* menus: one backdrop colour from the frame's rim */
        static uint32_t rim[2 * SCREEN_W + 2 * SCREEN_H];
        int n = 0;
        for (x = 0; x < SCREEN_W; x++) { rim[n++] = ui_layer[x]; rim[n++] = ui_layer[(SCREEN_H - 1) * SCREEN_W + x]; }
        for (y = 0; y < SCREEN_H; y++) { rim[n++] = ui_layer[y * SCREEN_W]; rim[n++] = ui_layer[y * SCREEN_W + SCREEN_W - 1]; }
        backdrop = mode_of(rim, n);
    }
    for (y = 0; y < view_h; y++) {
        int sy = y - oy;
        uint32_t *o = fb + y * view_w, l, r;
        if (sy < 0 || sy >= SCREEN_H) {                        /* above/below: the top/bottom rows' colour */
            uint32_t c = backdrop;
            if (battle) c = mode_of(ui_layer + (sy < 0 ? 0 : (SCREEN_H - 8)) * SCREEN_W, 8 * SCREEN_W);
            for (x = 0; x < view_w; x++) o[x] = c;
            continue;
        }
        l = r = battle ? edge_colour(sy) : backdrop;
        for (x = 0; x < ox; x++) o[x] = l;
        memcpy(o + ox, ui_layer + sy * SCREEN_W, SCREEN_W * sizeof *o);
        memcpy(gfx_tmask + y * view_w + ox, gfx_lmask + sy * SCREEN_W, SCREEN_W);
        for (x = ox + SCREEN_W; x < view_w; x++) o[x] = r;
    }
}

static uint32_t *ui_begin(uint32_t *fb)
{
    if (view_w == SCREEN_W && view_h == SCREEN_H) return fb;
    memset(ui_layer, 0, sizeof ui_layer);                       /* alpha 0 = nothing drawn */
    memset(gfx_lmask, 0, sizeof gfx_lmask);
    fb_stride = SCREEN_W;
    return ui_layer;
}

static void ui_end(uint32_t *fb)
{
    enum { MAXB = 32 };
    static uint8_t lab[SCREEN_W * SCREEN_H];
    static int stack[SCREEN_W * SCREEN_H];
    int bx0[MAXB], by0[MAXB], bx1[MAXB], by1[MAXB], merged[MAXB], nb = 0, i, j, x, y, changed;
    if (view_w == SCREEN_W && view_h == SCREEN_H) return;
    fb_stride = view_w;
    memset(lab, 0, sizeof lab);
    for (i = 0; i < SCREEN_W * SCREEN_H; i++) {                 /* bounding boxes of the drawn parts */
        int sp = 0, b;
        if (!(ui_layer[i] >> 24) || lab[i]) continue;
        if (nb == MAXB) break;
        b = nb++;
        bx0[b] = bx1[b] = i % SCREEN_W; by0[b] = by1[b] = i / SCREEN_W; merged[b] = b;
        lab[i] = (uint8_t)(b + 1); stack[sp++] = i;
        while (sp) {
            int p = stack[--sp], px = p % SCREEN_W, py = p / SCREEN_W, d;
            if (px < bx0[b]) bx0[b] = px;
            if (px > bx1[b]) bx1[b] = px;
            if (py < by0[b]) by0[b] = py;
            if (py > by1[b]) by1[b] = py;
            for (d = 0; d < 4; d++) {
                int nx = px + (d == 0) - (d == 1), ny = py + (d == 2) - (d == 3), q = ny * SCREEN_W + nx;
                if (nx < 0 || ny < 0 || nx >= SCREEN_W || ny >= SCREEN_H || lab[q] || !(ui_layer[q] >> 24)) continue;
                lab[q] = (uint8_t)(b + 1); stack[sp++] = q;
            }
        }
    }
    do {                                                        /* boxes closer than 4 px move together */
        changed = 0;
        for (i = 0; i < nb; i++) for (j = i + 1; j < nb; j++) {
            if (merged[i] != i || merged[j] != j) continue;
            if (bx0[j] > bx1[i] + 4 || bx0[i] > bx1[j] + 4 || by0[j] > by1[i] + 4 || by0[i] > by1[j] + 4) continue;
            if (bx0[j] < bx0[i]) bx0[i] = bx0[j];
            if (bx1[j] > bx1[i]) bx1[i] = bx1[j];
            if (by0[j] < by0[i]) by0[i] = by0[j];
            if (by1[j] > by1[i]) by1[i] = by1[j];
            merged[j] = i; changed = 1;
        }
    } while (changed);
    {
        int ox[MAXB], oy[MAXB];
        for (i = 0; i < nb; i++) {
            int r = i, cx, cy, w, h;
            while (merged[r] != r) r = merged[r];
            cx = (bx0[r] + bx1[r]) / 2; cy = (by0[r] + by1[r]) / 2; w = bx1[r] - bx0[r] + 1; h = by1[r] - by0[r] + 1;
            ox[i] = w > 160 || (cx > 100 && cx < 140) ? (view_w - SCREEN_W) / 2 : cx < SCREEN_W / 2 ? 0 : view_w - SCREEN_W;
            oy[i] = h > 120 || (cy > 70 && cy < 90) ? (view_h - SCREEN_H) / 2 : cy < SCREEN_H / 2 ? 0 : view_h - SCREEN_H;
        }
        for (y = 0; y < SCREEN_H; y++) for (x = 0; x < SCREEN_W; x++) {
            int l = lab[y * SCREEN_W + x];
            if (l) {
                fb[(y + oy[l - 1]) * view_w + x + ox[l - 1]] = ui_layer[y * SCREEN_W + x];
                gfx_tmask[(y + oy[l - 1]) * view_w + x + ox[l - 1]] = gfx_lmask[y * SCREEN_W + x];
            }
        }
    }
}

int game_full_screen_ui(const Game *g);
static int full_screen_ui(int mode)
{
    return mode == UI_TRADE || mode == UI_SLOTS || mode == UI_CLOCK || mode == UI_STARTER || mode == UI_OPTIONS || mode == UI_PARTY || mode == UI_BAG || mode == UI_SUMMARY || mode == UI_PARTY_ACTION || mode == UI_BAG_ACTION ||
           mode == UI_DEX || mode == UI_PICK_MON || mode == UI_TRAINER_CARD || mode == UI_NAMING || mode == UI_GENDER ||
           mode == UI_PC || mode == UI_PC_ITEMS || mode == UI_FLY || mode == UI_LEARN || mode == UI_EVOLVE || mode == UI_HATCH;
}

int game_full_screen_ui(const Game *g) { return full_screen_ui(g->ui.mode); }

void game_player_pixel(const Game *g, int *px, int *py, int *walking, int *parity)
{
    int ox, oy, x = g->x * 16, y = g->y * 16;
    if (g->moving || g->jumping) { x += dx_of[g->facing] * g->step_t; y += dy_of[g->facing] * g->step_t; }
    obj_offset(&g->pl, &ox, &oy);
    *px = x + ox; *py = y + oy;
    if (walking) *walking = (g->moving && g->step_t < 8) || (g->jumping && g->step_t < 16) || (g->pl.walk_dir && g->pl.t < g->pl.frames / 2);
    if (parity) *parity = g->pl.walk_dir ? g->pl.parity : g->parity;
}

/* co-op: a small arrow in the player's colour above the head */
static void draw_marker(uint32_t *fb, int x, int y, int color)
{
    static const uint32_t col[5] = { 0, 0xFF3030E8u, 0xFFE87830u, 0xFF30C040u, 0xFF20C8F0u };   /* red, blue, green, yellow (ABGR) */
    int r, c;
    if (color < 1 || color > 4) return;
    for (r = 0; r < 5; r++) for (c = -4 + r; c <= 4 - r; c++) {
        int X = x + c, Y = y + r;
        if (X < 0 || Y < 0 || X >= view_w || Y >= view_h) continue;
        fb[Y * view_w + X] = (r == 0 || c == -4 + r || c == 4 - r) ? 0xFF000000u : col[color];
    }
}

void game_render(Game *g, uint32_t *fb)
{
    int ppx, ppy, camx, camy, i, n = 0, order[66], ys[66], fade;
    uint32_t *ui;
    fb_stride = view_w;
    gfx_frame_begin(fb, ui_layer);
    gfx_fx.frame = (int)g->frame;
    if (g->bt.active) { full_ui(g, fb, battle_render, 1); goto overlay; }
    if (full_screen_ui(g->ui.mode)) { full_ui(g, fb, menu_render, 0); goto overlay; }
    ppx = g->x * 16; ppy = g->y * 16;
    if (g->moving) { ppx += dx_of[g->facing] * g->step_t; ppy += dy_of[g->facing] * g->step_t; }
    if (g->jumping) { ppx += dx_of[g->facing] * g->step_t; ppy += dy_of[g->facing] * g->step_t; }
    { int ox, oy; obj_offset(&g->pl, &ox, &oy); ppx += ox; ppy += oy; }
    camx = ppx - (view_w - 16) / 2; camy = ppy - (view_h - 16) / 2;
    if (g->cam_fixed) { camx = g->cam_x; camy = g->cam_y; }
    camx += g->shake_dx + g->pan_x; camy += g->shake_dy + g->pan_y;
    for (i = 0; i < view_w * view_h; i++) fb[i] = g->map.pri.pal[0][0];
    draw_bg(&g->map, fb, 0, camx, camy);
    draw_bg(&g->map, fb, 1, camx, camy);
    door_draw(g, fb, camx, camy);
    for (i = 0; i < g->map.nobj; i++) {                     /* sprites sorted by feet y */
        int ox, oy;
        if (!g->objs[i].active || g->objs[i].hidden) continue;
        obj_offset(&g->objs[i], &ox, &oy);
        order[n] = i; ys[n++] = g->objs[i].y * 16 + dy_of[g->objs[i].walk_dir] * (g->objs[i].walk_dir ? g->objs[i].t * 16 / (g->objs[i].frames ? g->objs[i].frames : 1) : 0);
    }
    order[n] = -1; ys[n++] = ppy;
    for (i = 0; i < g->nmates; i++) { order[n] = -2 - i; ys[n++] = g->mates[i].py; }
    for (i = 1; i < n; i++) {
        int v = order[i], vy = ys[i], j = i - 1;
        while (j >= 0 && ys[j] > vy) { order[j + 1] = order[j]; ys[j + 1] = ys[j]; j--; }
        order[j + 1] = v; ys[j + 1] = vy;
    }
    for (i = 0; i < n; i++) {
        if (order[i] <= -2) {
            const CoopMate *m = &g->mates[-2 - order[i]];
            draw_object(g, fb, (unsigned)m->gfx, m->px, m->py, m->facing, m->walking, m->parity, camx, camy);
        } else if (order[i] < 0) {
            int ph;
            if (g->door_seq == 2 && g->step_t >= 8) continue;          /* vanished into the door */
            if (g->door_seq == 3) continue;                            /* still inside */
            if (g->pl.hidden) continue;                                /* hideobjectat LOCALID_PLAYER */
            ph = (g->moving && g->step_t < 8) || (g->jumping && g->step_t < 16);
            int jy = 0;
            if (g->jumping) { int t = g->hop ? g->step_t : g->step_t / 2; jy = -12 * (t * (16 - t)) / 64; draw_shadow(fb, ppx - camx, ppy - camy); }
            if (g->save.avatar == 2 && !g->jumping) {
                const Sprite *bl = surf_blob(g);
                int base = g->facing == DIR_NORTH ? 2 : (g->facing == DIR_WEST || g->facing == DIR_EAST) ? 4 : 0;
                int ph2 = (int)(g->frame / 48) & 1, bob = (int)((g->frame / 16) & 1);
                if (bl) blit_sprite(fb, bl, base + ph2, g->facing == DIR_EAST, ppx - camx - 8, ppy - camy - 8 + bob);
                jy = bob - 2;
            }
            draw_object(g, fb, (unsigned)field_player_gfx(g), ppx, ppy + jy, g->facing, ph || (g->pl.walk_dir && g->pl.t < g->pl.frames / 2), g->pl.walk_dir ? g->pl.parity : g->parity, camx, camy);
        } else {
            const ObjState *os = &g->objs[order[i]];
            int ox, oy;
            obj_offset(os, &ox, &oy);
            draw_object(g, fb, game_obj_gfx(g, order[i]), os->x * 16 + ox, os->y * 16 + oy, os->facing, os->walk_dir && os->t < os->frames / 2, os->parity, camx, camy);
            if (g->sight_state == 1 && g->sight_obj == order[i]) draw_bubble(fb, os->x * 16 + 3 - camx, os->y * 16 - 30 - camy);
        }
    }
    draw_bg(&g->map, fb, 2, camx, camy);
    if (g->coop_color) {
        if (!g->pl.hidden && g->door_seq != 3) draw_marker(fb, ppx - camx + 8, ppy - camy - 26, g->coop_color);
        for (i = 0; i < g->nmates; i++) draw_marker(fb, g->mates[i].px - camx + 8, g->mates[i].py - camy - 26, g->mates[i].color);
    }
    if (g->dbg_view) debug_draw_field(g, fb, camx, camy);
    gfx_fx.clear = g->map.pri.pal[0][0]; gfx_fx.camx = camx; gfx_fx.camy = camy;
    gfx_fx.outdoor = field_outdoors(g); gfx_fx.weather = field_weather(g);
    gfx_world_done(fb);
    if (gfx_opt[GO_SOFTLIGHT] && field_map_is_dark(g)) { gfx_fx.dark = 1; gfx_fx.dark_x = ppx - camx + 8; gfx_fx.dark_y = ppy - camy; gfx_fx.dark_r = field_flash_radius(g); }
    else field_render_dark(g, fb, ppx - camx + 8, ppy - camy);
    ui = ui_begin(fb);
    if (g->monpic) {
        int x, y;
        ui_box(ui, g->monpic_x, g->monpic_y, 80, 80);
        for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
            uint8_t c = g->monpic_pix[y * 64 + x];
            int X = g->monpic_x + 8 + x, Y = g->monpic_y + 8 + y;
            if (c && X < SCREEN_W && Y < SCREEN_H) ui[Y * fb_stride + X] = g->monpic_pal[c];
        }
    }
    if (g->msg.state != MSG_IDLE)
        text_draw_dialogue(&g->text, ui, g->msg.surf, g->msg.state == MSG_PRINT || g->yesno ? 0 : 2 + ((g->msg.arrow_t >> 4) & 1));
    if (g->yesno) {
        ui_box(ui, 176, 70, 56, 40);
        ui_text_s(g, ui, 192, 74, ui_de(g) ? "JA" : "YES", UI_FG, UI_SH);
        ui_text_s(g, ui, 192, 90, ui_de(g) ? "NEIN" : "NO", UI_FG, UI_SH);
        ui_cursor(ui, 182, 78 + g->yn_cur * 16);
    }
    if (g->ui.mode == UI_NONE || g->ui.mode == UI_MULTI) specials_render_overlay(g, ui);
    if (g->ui.mode != UI_NONE) menu_render(g, ui);
    ui_end(fb);
    if (g->poison_flash > 0 && !gfx_world_fx())                 /* field poison: purple flash */
        for (i = 0; i < view_w * view_h; i++) {
            uint32_t c = fb[i];
            unsigned r = ((c & 0xFF) + 0xA0) / 2, gg = ((c >> 8) & 0xFF) / 2, b = (((c >> 16) & 0xFF) + 0xC0) / 2;
            fb[i] = 0xFF000000u | b << 16 | gg << 8 | r;
        }
overlay:
    if (g->ui.note_t > 0 && !g->bt.active) {
        ui = ui_begin(fb);
        ui_box(ui, 4, 132, 232, 24);
        ui_text(g, ui, 10, 136, g->ui.note, UI_FG, UI_SH);
        ui_end(fb);
    }
    fb_stride = view_w;
    /* a full-screen menu opened while the field is faded out (a script's fadescreen before the nickname screen):
       the menu shows, the field fades in again when it closes */
    fade = g->fade;
    if (!g->bt.active && full_screen_ui(g->ui.mode) && g->fade_dir == 0) fade = 0;
    if (gfx_world_fx()) {                                       /* the presenter fades (and flashes) on top */
        gfx_fx.fade = fade;
        if (g->poison_flash > 0 && !g->bt.active && !full_screen_ui(g->ui.mode))
            for (i = 0; i < view_w * view_h; i++) {
                uint32_t c = fb[i];
                unsigned r = ((c & 0xFF) + 0xA0) / 2, gg = ((c >> 8) & 0xFF) / 2, b = (((c >> 16) & 0xFF) + 0xC0) / 2;
                fb[i] = 0xFF000000u | b << 16 | gg << 8 | r;
            }
        return;
    }
    if (fade > 0) {
        int k = fade > 16 ? 16 : fade;
        for (i = 0; i < view_w * view_h; i++) {
            uint32_t c = fb[i];
            unsigned r = (c & 0xFF) * (unsigned)(16 - k) / 16, gg = ((c >> 8) & 0xFF) * (unsigned)(16 - k) / 16, b = ((c >> 16) & 0xFF) * (unsigned)(16 - k) / 16;
            fb[i] = 0xFF000000u | b << 16 | gg << 8 | r;
        }
    }
}

/* ---- starting from a game pack ------------------------------------------------------------------------------ */

int game_open_pack(World *w, Rom *stub, const char *pack_path, const char **err)
{
    Pack *p = pack_open(pack_path, err);
    if (!p) return -1;
    if (pack_rom_stub(p, stub, err)) { pack_close(p); return -1; }
    world_init_pack(w, stub, p);
    return 0;
}

int game_boot_pack(World *w, const char **err)
{
    Rom *cm;
    uint32_t scr;
    script_set_family(rom_family(w->rom));
    if (mod_runtime(w->rom)) { *err = "pack: cannot start the Lua runtime"; return -1; }
    pack_lua_files(w->pack, mod_pack_file);
    if (pack_scripts(w->pack, w, script_cmd_find, mod_named_scripts) < 0) { *err = "pack: errors in the scripts (see the log)"; return -1; }
    if ((cm = pack_script_memory(w->pack, &scr))) mod_set_code(cm, scr, scr + 0x10000, scr + 0x20000);
    if (pack_sound(w->pack, w) < 0) { *err = "pack: errors in the sound data (see the log)"; return -1; }
    if (pack_assets(w->pack, w) < 0) { *err = "pack: errors in gfx/assets.lua (see the log)"; return -1; }
    return 0;
}
