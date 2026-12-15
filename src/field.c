/* Field mechanics: elevation, surfing, waterfall, currents and spin/ice tiles, Strength boulders,
 * dark caves and Flash, field moves from the party menu, Fly, Dig/Teleport/Escape Rope, bike, fishing. */
#include "game.h"
#include "gamedata.h"
#include <stdlib.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
static const int dx[5] = {0, 0, 0, -1, 1}, dy[5] = {0, 1, -1, 0, 0};

enum { MV_CUT = 15, MV_FLY = 19, MV_SURF = 57, MV_STRENGTH = 70, MV_FLASH = 148, MV_DIG = 91, MV_TELEPORT = 100,
       MV_SOFTBOILED = 135, MV_MILK_DRINK = 208, MV_SWEET_SCENT = 230, MV_ROCK_SMASH = 249, MV_WATERFALL = 127 };
#define HOENN(g) (rom_family((g)->world->rom) != FAM_FRLG)   /* Ruby/Sapphire and Emerald */
#define SONG_SURF (HOENN(g) ? 365 : 305)         /* MUS_SURF */
#define SONG_CYCLING (HOENN(g) ? 403 : 282)      /* MUS_CYCLING */

static uint32_t script_sym(const Game *g, const char *n) { return world_script(g->world, n); }
static void note(Game *g, const char *s) { gen3_encode(s, g->ui.note, sizeof g->ui.note); g->ui.note_t = 100; }
static int map_type(const Game *g) { return g->map.map_type; }
static int outdoors(int t) { return t == 1 || t == 2 || t == 3 || t == 6; }

int field_surfable(unsigned b)
{
    return b == 0x10 || b == 0x11 || b == 0x12 || b == 0x13 || b == 0x15 || b == 0x1A || b == 0x1B || (b >= 0x50 && b <= 0x53);
}

static int tile_elev(const Game *g, int x, int y) { uint16_t b = map_block(&g->map, x, y); return b == 0xFFFF ? 0 : (b >> 12) & 15; }
static int elev_mismatch(const Game *g, int x, int y)
{
    int e = tile_elev(g, x, y);
    if (!g->elev || e == 0 || e == 15) return 0;
    return e != g->elev;
}
static int warp_here(const Game *g, int x, int y)
{
    int i;
    for (i = 0; i < g->map.nwarp; i++) if (g->map.warp[i].x == x && g->map.warp[i].y == y) return 1;
    return 0;
}
static int is_ledge(unsigned b) { return b >= 0x38 && b <= 0x3B; }
static int free_tile(const Game *g, int x, int y)
{
    return !game_tile_blocked(g, x, y) && game_object_at(g, x, y) < 0 && !(g->x == x && g->y == y);
}

int field_player_gfx(const Game *g) { return (g->save.gender ? 7 : 0) + (g->save.avatar == 1 ? 1 : g->save.avatar >= 2 ? 2 : 0); }   /* under water: the surf sprite for now */

static int party_has_move(const Game *g, unsigned move)
{
    int k, m;
    for (k = 0; k < g->save.nparty; k++) for (m = 0; m < 4; m++) if (g->save.party[k].moves[m] == move) return 1;
    return 0;
}

static void bump(Game *g) { if (!g->bump) game_play_se(g, 7); g->bump = 16; }

int field_try_move(Game *g, int dir)
{
    int tx = g->x + dx[dir], ty = g->y + dy[dir], o, k, mate = 0;
    unsigned b = game_behavior_at(g, tx, ty);
    for (k = 0; k < g->nmates; k++) mate |= g->mates[k].x == tx && g->mates[k].y == ty;
    if (!mate) g->mate_push = 0;
    else if (++g->mate_push < 30) return 1;                            /* co-op: another player is in the way; keep pushing to pass */
    if (g->save.avatar == 2) {                                         /* surfing */
        if (field_surfable(b)) {
            if (b == 0x13 && dir == DIR_NORTH) { bump(g); return 1; } /* up a waterfall: needs the move */
            return 0;
        }
        if (map_block(&g->map, tx, ty) != 0xFFFF && free_tile(g, tx, ty) && !is_ledge(b)) {   /* hop onto land */
            g->save.avatar = 0; g->hop = 1; g->jumping = 1; g->step_t = 0;
            g->want_music = g->map_music;
            return 1;
        }
        return 0;
    }
    o = game_object_at(g, tx, ty);
    if (o >= 0 && game_obj_gfx(g, o) == field_gfx(g, OG_BOULDER) && flag_get(g, field_sys_flag(g, 0)) && !g->objs[o].walk_dir) {   /* Strength boulder */
        int bx = tx + dx[dir], by = ty + dy[dir];
        unsigned bb = game_behavior_at(g, bx, by);
        if (free_tile(g, bx, by) && !field_surfable(bb) && !is_ledge(bb) && map_block(&g->map, bx, by) != 0xFFFF) {
            ObjState *s = &g->objs[o];
            s->walk_dir = dir; s->t = 0; s->frames = 16; s->jump = 0; s->mv_pc = 0;
            game_play_se(g, 207);
        }
        return 1;
    }
    if (o < 0 && !warp_here(g, tx, ty) && (field_surfable(b) || elev_mismatch(g, tx, ty))) { bump(g); return 1; }
    return 0;
}

/* a pushed boulder stopped: it falls through a hole (and shows up on the floor below) */
void field_boulder_landed(Game *g, int i)
{
    ObjState *s = &g->objs[i];
    if (game_behavior_at(g, s->x, s->y) != 0x66) return;
    game_remove_object(g, g->map.obj[i].local_id);
    if (g->map.obj[i].reveal_flag) flag_set(g, g->map.obj[i].reveal_flag, 0);
    game_play_se(g, 37);
}

int field_forced_dir(Game *g)
{
    unsigned b = game_behavior_at(g, g->x, g->y);
    if (g->waterfall) {
        if (b == 0x13 || game_behavior_at(g, g->x, g->y - 1) == 0x13) return DIR_NORTH;
        g->waterfall = 0;
    }
    if (g->spin_dir) {
        int d = g->spin_dir & 7;
        if (!free_tile(g, g->x + dx[d], g->y + dy[d]) || elev_mismatch(g, g->x + dx[d], g->y + dy[d])) { g->spin_dir = 0; return 0; }
        return d;
    }
    if (g->save.avatar == 2 && b == 0x13 && field_surfable(game_behavior_at(g, g->x, g->y + 1)) && free_tile(g, g->x, g->y + 1))
        return DIR_SOUTH;                                               /* a waterfall carries you down */
    if (g->save.avatar == 2 && b >= 0x50 && b <= 0x53) {
        static const int cur[4] = { DIR_EAST, DIR_WEST, DIR_NORTH, DIR_SOUTH };
        int d = cur[b - 0x50];
        if (field_surfable(game_behavior_at(g, g->x + dx[d], g->y + dy[d])) && free_tile(g, g->x + dx[d], g->y + dy[d])) return d;
    }
    return 0;
}

/* Icefall Cave (IcefallCaveIcePerStepCallback): thin ice cracks under the player, cracked ice breaks and
   VAR_TEMP_1 = 1 lets the map's frame script drop the player to B1F. The thin-ice spots the player has
   cracked are remembered in temp flags 1..9 (MarkIcePuzzleCoordVisited). */
static const uint8_t ice_coords[9][2] = { {8,3}, {10,5}, {15,5}, {8,9}, {9,9}, {16,9}, {8,10}, {9,10}, {8,14} };

static void set_mt(Game *g, int x, int y, unsigned mt)
{
    if (x >= 0 && y >= 0 && x < g->map.w && y < g->map.h)
        g->map.grid[y * g->map.w + x] = (uint16_t)((g->map.grid[y * g->map.w + x] & 0xF000) | (mt & 0x3FF));
}

/* Sootopolis Gym (RS, PerStepCallback_8069DD4): thin ice cracks and counts VAR_ICE_STEP_COUNT up (the map's frame
   table opens the stairs at 8, 28 and 69), cracked ice breaks and sets it to 0 (the player falls to B1F). The
   cracked spots are bits in VAR_TEMP_1..7 by row (sub_8069CFC), so ON_LOAD can draw them again. */
static const uint8_t soot_row_var[20] = { 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 0, 0, 5, 6, 7, 0, 0, 8, 9, 10 };
static int soot_ice_bit(int x, int y) { return (unsigned)(x - 3) < 11 && (unsigned)(y - 6) < 14 && y < 20 && soot_row_var[y]; }

void field_soot_ice_redraw(Game *g)                               /* SetSootopolisGymCrackedIceMetatiles */
{
    int x, y;
    for (y = 0; y < g->map.h && y < 20; y++)
        for (x = 0; x < g->map.w; x++)
            if (soot_ice_bit(x, y) && (g->save.vars[soot_row_var[y]] >> (x - 3) & 1)) set_mt(g, x, y, 0x20E);
}

static void field_ice_step(Game *g, unsigned b)
{
    int i;
    if (HOENN(g)) {
        if (b == 0x26) {
            g->save.vars[0x4022 - 0x4000]++;
            set_mt(g, g->x, g->y, 0x20E); game_play_se(g, 42);
            if (soot_ice_bit(g->x, g->y)) g->save.vars[soot_row_var[g->y]] |= (uint16_t)(1u << (g->x - 3));
        } else if (b == 0x27) {
            g->save.vars[0x4022 - 0x4000] = 0;
            set_mt(g, g->x, g->y, 0x206); game_play_se(g, 41);
        }
        return;
    }
    if (b == 0x26) {
        for (i = 0; i < 9; i++) if (ice_coords[i][0] == g->x && ice_coords[i][1] == g->y) flag_set(g, (unsigned)i + 1, 1);
        set_mt(g, g->x, g->y, 0x35A); game_play_se(g, 36);
    } else if (b == 0x27) {
        set_mt(g, g->x, g->y, 0x35B); game_play_se(g, 35);
        g->save.vars[0x4001 - 0x4000] = 1;
    }
}

/* ---- Hoenn: the truck ride of a new game (field_special_scene.c: ExecuteTruckSequence) ----------------------
   The screen starts black, the truck rumbles (camera bob, boxes hop), fades in, brakes (camera sways), and
   the back door opens. The boxes keep their offsets afterwards (setstepcallback 5, EndTruckSequence). */
enum { SE_TRUCK_MOVE = 49, SE_TRUCK_STOP = 50, SE_TRUCK_UNLOAD = 51, SE_TRUCK_DOOR = 52 };
enum { MT_TRUCK_DOOR_TOP = 0x20D, MT_TRUCK_DOOR_MID = 0x215, MT_TRUCK_DOOR_BOTTOM = 0x21D,
       MT_TRUCK_LIGHT_TOP = 0x208, MT_TRUCK_LIGHT_MID = 0x210, MT_TRUCK_LIGHT_BOTTOM = 0x218 };
static const int8_t truck_sway[19] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 2, 2, 2, 2, 2, -1, -1, -1, 0 };

static int truck_bob(int t) { return !(t % 120) ? -1 : (t % 10) <= 4 ? 1 : 0; }      /* GetTruckCameraBobbingY */
static int truck_box(int t) { return !((t + 120) % 180) ? -1 : 0; }                  /* GetTruckBoxMovement */

static void truck_boxes(Game *g, int x0, int y0, int x1, int y1, int x2, int y2)
{
    static const int ids[3] = { 1, 2, 3 };                    /* LOCALID_TRUCK_BOX_TOP, _BOTTOM_L, _BOTTOM_R */
    const int xy[3][2] = { { x0, y0 }, { x1, y1 }, { x2, y2 } };
    int k;
    for (k = 0; k < 3; k++) {
        int i = game_obj_index(g, (unsigned)ids[k]);
        if (i >= 0) { g->objs[i].spr_x = xy[k][0]; g->objs[i].spr_y = xy[k][1]; }
    }
}

static void truck_door(Game *g, int open)
{
    set_mt(g, 4, 1, open ? MT_TRUCK_LIGHT_TOP : MT_TRUCK_DOOR_TOP);
    set_mt(g, 4, 2, open ? MT_TRUCK_LIGHT_MID : MT_TRUCK_DOOR_MID);
    set_mt(g, 4, 3, open ? MT_TRUCK_LIGHT_BOTTOM : MT_TRUCK_DOOR_BOTTOM);
}

int field_truck_update(Game *g)
{
    int *d = g->truck_d, x;
    if (!g->truck) {
        if (g->step_cb == 5) truck_boxes(g, 3, 3, 0, -3, -3, 0);      /* EndTruckSequence */
        return 0;
    }
    if (g->truck == 1) {                                     /* waiting for the names to be chosen */
        if (g->ui.mode != UI_NONE) return 1;
        truck_door(g, 0);
        g->fade = 16; g->fade_dir = 0;                       /* CpuFastFill(0, gPlttBufferFaded) */
        g->truck = 2; g->truck_t = 0;
        return 1;
    }
    switch (g->truck) {
    case 2:                                                  /* still, in the dark */
        if (++g->truck_t == 90) { g->truck_t = 0; d[0] = 0; g->truck = 3; game_play_se(g, SE_TRUCK_MOVE); }
        return 1;
    case 3: case 4:                                          /* driving (Task_Truck1); 4: fading in */
        truck_boxes(g, 3, truck_box(d[0] + 30) * 4 + 3, 0, truck_box(d[0]) * 2 - 3, -3, truck_box(d[0]) * 4);
        d[0]++;
        g->pan_x = 0; g->pan_y = truck_bob(d[0]);
        g->truck_t++;
        if (g->truck == 3 && g->truck_t == 150) { g->fade = 16; g->fade_dir = -1; g->truck = 4; g->truck_t = 0; }
        else if (g->truck == 4 && !g->fade_dir && g->truck_t > 300) {
            g->truck = 5; d[0] = d[1] = d[2] = 0;
            game_play_se(g, SE_TRUCK_STOP);
        }
        return 1;
    case 5: case 6:                                          /* braking (Task_Truck2, then Task_Truck3) */
        if (g->truck == 5) d[2]++;
        if (++d[0] > 5) { d[0] = 0; d[1]++; }
        if (d[1] == 19) { g->pan_x = g->pan_y = 0; g->truck = 7; g->truck_t = 0; return 1; }
        x = truck_sway[d[1]];
        if (g->truck == 5) {
            if (x == 2) g->truck = 6;
            g->pan_x = x; g->pan_y = truck_bob(d[2]);
            truck_boxes(g, 3 - x, truck_box(d[2] + 30) * 4 + 3, -x, truck_box(d[2]) * 2 - 3, -3 - x, truck_box(d[2]) * 4);
        } else {
            g->pan_x = x; g->pan_y = 0;
            truck_boxes(g, 3 - x, 3, -x, -3, -3 - x, 0);
        }
        return 1;
    case 7:
        if (++g->truck_t == 90) { game_play_se(g, SE_TRUCK_UNLOAD); g->truck = 8; g->truck_t = 0; }
        return 1;
    case 8:
        if (++g->truck_t == 120) { truck_door(g, 1); game_play_se(g, SE_TRUCK_DOOR); g->truck = 0; return 0; }
        return 1;
    }
    g->truck = 0;
    return 0;
}

void field_icefall_cracked(Game *g)              /* special SetIcefallCaveCrackedIceMetatiles */
{
    int i;
    for (i = 0; i < 9; i++) if (flag_get(g, (unsigned)i + 1)) set_mt(g, ice_coords[i][0], ice_coords[i][1], 0x35A);
}

void field_arrived(Game *g)
{
    int e = tile_elev(g, g->x, g->y);
    unsigned b = game_behavior_at(g, g->x, g->y);
    if (e != 15) g->elev = e;
    if (b >= 0x54 && b <= 0x57) { static const int sp[4] = { DIR_EAST, DIR_WEST, DIR_NORTH, DIR_SOUTH }; g->spin_dir = sp[b - 0x54]; }
    else if (b == 0x58) g->spin_dir = 0;
    else if (HOENN(g) && b >= 0x40 && b <= 0x47) {                      /* MB_WALK_* / MB_SLIDE_*: carried on while on such tiles */
        static const int fm[4] = { DIR_EAST, DIR_WEST, DIR_NORTH, DIR_SOUTH };
        g->spin_dir = fm[(b - 0x40) & 3] | 8;
    }
    else if (b == 0x23) g->spin_dir = g->facing | 8;                    /* ice: slide on */
    else if (g->spin_dir & 8) g->spin_dir = 0;
    if (g->step_cb == 4) field_ice_step(g, b);
    if (g->step_cb == 7 && HOENN(g)) {      /* Granite Cave / Sky Pillar cracked floor */
        if (b == 0x66) var_set(g, 0x4022, 0);                         /* MB_CRACKED_FLOOR_HOLE: VAR_ICE_STEP_COUNT */
        else if (b == 0x1D2) {                                        /* MB_CRACKED_FLOOR (engine 0x100 | Ruby id): breaks behind the player */
            unsigned mt = g->map.grid[g->y * g->map.w + g->x] & 0x3FFu;
            if (!(g->save.avatar == 1 && g->step_len >= 2)) var_set(g, 0x4022, 0);
            set_mt(g, g->x, g->y, mt == 0x22F ? 0x206 : 0x237);
        }
    }
}

/* Dive (TrySetDiveWarp): down from deep water (engine 0x12 on Hoenn maps) to the map's dive connection, up from
   under water where surfacing is allowed (not 0x19) to its emerge connection, both at the same x,y; maps without
   the connection ask their ON_DIVE_WARP script (setdivewarp). Needs the Mind Badge and DIVE in the party. */
static int dive_target(Game *g, int emerge)
{
    int grp = emerge ? g->map.emerge_group : g->map.dive_group, num = emerge ? g->map.emerge_num : g->map.dive_num;
    unsigned b = game_behavior_at(g, g->x, g->y);
    if (emerge ? (map_type(g) != 5 || b == 0x19) : (g->save.avatar != 2 || b != 0x12)) return 0;
    if (grp < 0) {                                  /* setdivewarp of ON_RESUME (kept until the next warp) or ON_DIVE_WARP */
        if (!g->dive_set) game_run_map_script(g, 6);
        return g->dive_set;
    }
    g->dive_group = grp; g->dive_num = num; g->dive_x = g->x; g->dive_y = g->y; g->dive_set = 1;
    return 1;
}

uint32_t field_dive_script(Game *g, int emerge)
{
    int rs = rom_family(g->world->rom) == FAM_RS;                    /* Emerald: FireRed's label names */
    if (!flag_get(g, field_badge_flag(g, 7)) || !dive_target(g, emerge)) return 0;
    if (emerge) return script_sym(g, rs ? "S_UseDiveUnderwater" : "EventScript_UseDiveUnderwater");
    return script_sym(g, rs ? "UseDiveScript" : "EventScript_UseDive");
}

uint32_t field_water_script(Game *g)
{
    int tx = g->x + dx[g->facing], ty = g->y + dy[g->facing];
    unsigned b = game_behavior_at(g, tx, ty);
    int surf = party_has_move(g, MV_SURF);
    { uint32_t ds = g->save.avatar == 2 ? field_dive_script(g, 0) : 0; if (ds) return ds; }
    if (g->save.avatar != 2) {
        if (b == 0x11 && surf) return script_sym(g, "EventScript_CurrentTooFast");
        if (flag_get(g, field_badge_flag(g, HOENN(g) ? 5 : 5)) && surf && field_surfable(b) && b != 0x13 && free_tile(g, tx, ty)) return script_sym(g, "EventScript_UseSurf");
    }
    if (b == 0x13) {
        int rs = rom_family(g->world->rom) == FAM_RS, em = rom_family(g->world->rom) == FAM_E;   /* RS: S_UseWaterfall; E: EventScript_UseWaterfall */
        if (flag_get(g, field_badge_flag(g, rs || em ? 8 : 7)) && g->save.avatar == 2 && g->facing == DIR_NORTH)
            return script_sym(g, rs ? "S_UseWaterfall" : em ? "EventScript_UseWaterfall" : "EventScript_Waterfall");
        return script_sym(g, rs ? "S_CannotUseWaterfall" : em ? "EventScript_CannotUseWaterfall" : "EventScript_CantUseWaterfall");
    }
    return 0;
}

void field_effect(Game *g, int id)
{
    switch (id) {
    case 9:                                                             /* FLDEFF_USE_SURF: hop onto the water */
        g->save.avatar = 2; g->elev = 1; g->hop = 1; g->jumping = 1; g->step_t = 0;
        g->want_music = SONG_SURF;
        break;
    case 43: g->waterfall = 1; break;                                   /* FLDEFF_USE_WATERFALL */
    case 44:                                                            /* FLDEFF_USE_DIVE: down or up */
        if (g->dive_set) {
            int wid = g->dive_x < -1 ? -1 - g->dive_x : -1;
            g->dive_set = 0;
            game_warp(g, g->dive_group, g->dive_num, wid, wid >= 0 ? -1 : g->dive_x, wid >= 0 ? -1 : g->dive_y);
        }
        break;
    case 2: game_play_se(g, 121); break;                                /* cut */
    case 37: game_play_se(g, 124); break;                               /* rock smash */
    default: break;
    }
}

int field_outdoors(const Game *g) { return outdoors(map_type(g)); }
/* Ruby/Sapphire WEATHER_ROUTE119_CYCLE (20) and WEATHER_ROUTE123_CYCLE (21) change with the day (TranslateWeatherNum) */
int field_weather(const Game *g)
{
    static const uint8_t r119[4] = { 2, 3, 5, 3 }, r123[4] = { 2, 2, 3, 2 };   /* sunny, light rain, medium rain */
    int w = g->weather_now >= 0 ? g->weather_now : g->map.weather;
    if (HOENN(g) && (w == 20 || w == 21)) {
        int stage = (int)((game_clock_minutes(g) / 1440) & 3);
        w = (w == 20 ? r119 : r123)[stage];
    }
    return w;
}
unsigned field_gfx(const Game *g, int og)
{
    static const uint8_t fr[4] = { 95, 96, 97, 92 }, rs[4] = { 82, 86, 87, 59 };
    return (HOENN(g) ? rs : fr)[og & 3];
}

unsigned sys_flag(const Game *g, int sf)
{
    static const uint16_t fr[SF_BADGE01] = { 2088, 2089, 2048, 2092, 2112, 2053, 2054 },
                          rs[SF_BADGE01] = { 2048, 2049, 2092, 2052, 2102, 2089, 2088 };
    int fam = rom_family(g->world->rom), e = fam == FAM_E ? 96 : 0;    /* Emerald: Ruby's flags, 0x60 later */
    if (sf >= SF_BADGE01) return fam != FAM_FRLG ? 2055u + (unsigned)e + (unsigned)(sf - SF_BADGE01) : 2080u + (unsigned)(sf - SF_BADGE01);
    return fam != FAM_FRLG ? (unsigned)(rs[sf] + e) : fr[sf];
}

/* sFlashLevelPixelRadii: Ruby/Sapphire 200 72 56 40 24 0 (darkest 4); FireRed's dark caves stay at 24 until Flash */
int field_flash_radius(const Game *g)
{
    static const int rs[6] = { 0, 72, 56, 40, 24, 0 };
    if (HOENN(g)) return g->flash_level > 0 && g->flash_level < 6 ? rs[g->flash_level] : 0;
    return g->flash_level > 0 ? 24 : 0;
}
void field_default_flash(Game *g)
{
    int rs = HOENN(g);
    g->flash_level = !g->map.cave ? 0 : flag_get(g, field_sys_flag(g, 1)) ? (rs ? 1 : 0) : (rs ? 4 : 7);
}
int field_map_is_dark(const Game *g) { return field_flash_radius(g) > 0; }

void field_map_loaded(Game *g, int warped, int prev_group, int prev_num, int prev_x, int prev_y)
{
    int e = tile_elev(g, g->x, g->y);
    g->elev = e == 15 ? 0 : e;
    g->spin_dir = 0; g->waterfall = 0;
    if (warped) {
        flag_set(g, field_sys_flag(g, 0), 0);                          /* Strength and Flash end on map change */
        flag_set(g, field_sys_flag(g, 1), 0);
    }
    if (map_type(g) == 5) g->save.avatar = 3;                          /* MAP_TYPE_UNDERWATER */
    else if (g->save.avatar == 3) g->save.avatar = field_surfable(game_behavior_at(g, g->x, g->y)) ? 2 : 0;
    if (g->save.avatar == 2 && !field_surfable(game_behavior_at(g, g->x, g->y))) g->save.avatar = 0;
    if (g->save.avatar == 1 && !g->map.allow_bike) g->save.avatar = 0;
    if (g->save.avatar == 2) g->want_music = SONG_SURF;
    else if (g->save.avatar == 1 && g->saved_music <= 0) g->want_music = SONG_CYCLING;
    (void)prev_group; (void)prev_num; (void)prev_x; (void)prev_y;
}

/* called by game.c before a warp changes maps: remember where to escape to */
void field_before_warp(Game *g, int new_type);
void field_before_warp(Game *g, int new_type)
{
    if (outdoors(map_type(g)) && !outdoors(new_type) && new_type != 8) {
        g->save.escape_group = g->map.group; g->save.escape_num = g->map.num;
        g->save.escape_x = g->x; g->save.escape_y = g->y + 1;
    }
    if (outdoors(new_type) && new_type != 0) g->save.escape_group = -1;
}

void field_render_dark(Game *g, uint32_t *fb, int px, int py)
{
    int x, y, r = field_flash_radius(g);
    if (r <= 0) return;
    for (y = 0; y < view_h; y++)
        for (x = 0; x < view_w; x++) {
            int ddx = x - px, ddy = y - py;
            if (ddx * ddx + ddy * ddy > r * r) fb[y * fb_stride + x] = 0xFF000000u;
        }
}

/* ---- field moves from the party menu ------------------------------------------------- */

static const struct { unsigned move; int badge; } field_moves[] = {
    { MV_CUT, 0x821 }, { MV_FLY, 0x822 }, { MV_SURF, 0x824 }, { MV_STRENGTH, 0x823 }, { MV_FLASH, 0x820 },
    { MV_ROCK_SMASH, 0x825 }, { MV_WATERFALL, 0x826 }, { MV_DIG, 0 }, { MV_TELEPORT, 0 },
    { MV_SOFTBOILED, 0 }, { MV_MILK_DRINK, 0 }, { MV_SWEET_SCENT, 0 },
};

int field_moves_of(Game *g, const Mon *m, uint16_t *out)
{
    int n = 0, k, j;
    for (k = 0; k < 4; k++)
        for (j = 0; j < (int)(sizeof field_moves / sizeof *field_moves); j++)
            if (m->moves[k] == field_moves[j].move && n < 4) out[n++] = (uint16_t)m->moves[k];
    (void)g;
    return n;
}

static int badge_ok(Game *g, unsigned move)
{
    unsigned j;
    for (j = 0; j < sizeof field_moves / sizeof *field_moves; j++)
        if (field_moves[j].move == move) {
            static const struct { unsigned move; int rs; } hoenn[] = {             /* Ruby/Sapphire's HM badges */
                { MV_CUT, 1 }, { MV_FLASH, 2 }, { MV_ROCK_SMASH, 3 }, { MV_STRENGTH, 4 }, { MV_SURF, 5 }, { MV_FLY, 6 }, { MV_WATERFALL, 8 } };
            int k;
            if (HOENN(g)) {
                for (k = 0; k < (int)(sizeof hoenn / sizeof *hoenn); k++) if (hoenn[k].move == move) return flag_get(g, field_badge_flag(g, hoenn[k].rs));
                return 1;
            }
            return !field_moves[j].badge || flag_get(g, (unsigned)field_moves[j].badge);
        }
    return 0;
}

static void close_ui(Game *g) { memset(&g->ui, 0, sizeof g->ui); }

static void warp_heal(Game *g, int idx, int to_center)
{
    const HealEntry *h = heal_location(g->world, idx);
    if (!h) return;
    if (to_center) { if (h->respawn_group >= 0) game_respawn(g); }
    else game_warp(g, h->group, h->num, -1, h->x, h->y);
}

static int can_escape(Game *g) { return g->map.allow_escape && g->save.escape_group >= 0 && !outdoors(map_type(g)); }

static void do_escape(Game *g)
{
    game_warp(g, g->save.escape_group, g->save.escape_num, -1, g->save.escape_x, g->save.escape_y);
    g->facing = DIR_SOUTH;
    g->save.escape_group = -1;
}

void field_use_move(Game *g, int slot, unsigned move)
{
    Mon *m = &g->save.party[slot];
    if (!badge_ok(g, move)) { note(g, DE(g, "Dazu brauchst du einen neuen ORDEN.", "You need a new BADGE.")); return; }
    switch (move) {
    case MV_CUT:   /* the braille door of the Dotted Hole in Ruin Valley (CutMoveRuinValleyCheck) */
        if (!flag_get(g, 739) && g->map.group == 3 && g->map.num == 0x3D && g->x == 24 && g->y == 25 && g->facing == 2) {
            close_ui(g);
            g->map.grid[24 * g->map.w + 24] = (uint16_t)((g->map.grid[24 * g->map.w + 24] & 0xF000) | 0x358);
            game_play_se(g, 20); flag_set(g, 739, 1);
            return;
        }
        /* fall through */
    case MV_ROCK_SMASH: case MV_STRENGTH: case MV_SURF: case MV_WATERFALL:
        close_ui(g);
        if (!game_interact(g)) note(g, DE(g, "Das kann hier nicht eingesetzt werden.", "You can't use that here."));
        return;
    case MV_FLASH:
        if (!g->map.cave || flag_get(g, field_sys_flag(g, 1))) { note(g, DE(g, "Das kann hier nicht eingesetzt werden.", "You can't use that here.")); return; }
        flag_set(g, field_sys_flag(g, 1), 1); g->flash_level = HOENN(g) ? 1 : 0; close_ui(g); game_play_se(g, 121);
        return;
    case MV_FLY:
        if (!outdoors(map_type(g))) { note(g, DE(g, "Das kann hier nicht eingesetzt werden.", "You can't use that here.")); return; }
        memset(&g->ui, 0, sizeof g->ui); g->ui.mode = UI_FLY;
        return;
    case MV_TELEPORT:
        if (!outdoors(map_type(g)) && !g->map.allow_escape) { note(g, DE(g, "Das kann hier nicht eingesetzt werden.", "You can't use that here.")); return; }
        close_ui(g); g->save.avatar = 0;
        game_warp(g, g->save.respawn_group, g->save.respawn_num, -1, g->save.respawn_x, g->save.respawn_y);
        return;
    case MV_DIG:
        if (!can_escape(g)) { note(g, DE(g, "Das kann hier nicht eingesetzt werden.", "You can't use that here.")); return; }
        close_ui(g); do_escape(g);
        return;
    case MV_SOFTBOILED: case MV_MILK_DRINK:
        if (m->hp <= m->maxhp / 5) { note(g, DE(g, "Nicht genug KP...", "Not enough HP...")); return; }
        g->ui.mode = UI_PICK_MON; g->ui.purpose = 3; g->ui.from = slot; g->ui.cursor = 0;
        return;
    case MV_SWEET_SCENT:
        close_ui(g);
        g->steps_since_battle = 0; g->encounter_buff = 100000;
        note(g, DE(g, "Ein süßer Duft liegt in der Luft...", "A sweet scent wafts through the air..."));
        return;
    }
}

/* ---- key items ------------------------------------------------------------------------- */

int field_use_key_item(Game *g, unsigned item)
{
    if (item == 362) return vs_seeker_use(g);                          /* VS SEEKER */
    if (item == 360 || item == 259 || item == 272) {                    /* BICYCLE; Hoenn: MACH BIKE, ACRO BIKE */
        if (g->save.avatar == 2 || !g->map.allow_bike) { note(g, DE(g, "Das kann hier nicht benutzt werden.", "You can't use that here.")); return 1; }
        g->save.avatar = g->save.avatar == 1 ? 0 : 1;
        g->want_music = g->save.avatar == 1 ? SONG_CYCLING : g->map_music;
        game_play_se(g, 11);
        close_ui(g);
        return 1;
    }
    if (item >= 262 && item <= 264) {                                   /* fishing rods */
        int tx = g->x + dx[g->facing], ty = g->y + dy[g->facing];
        if (!field_surfable(game_behavior_at(g, tx, ty)) || game_behavior_at(g, tx, ty) == 0x13) {
            note(g, DE(g, "Das kann hier nicht benutzt werden.", "You can't use that here.")); return 1;
        }
        close_ui(g);
        g->fish_state = 1; g->fish_t = 60 + rand() % 60; g->fish_rod = (int)item - 262;
        return 1;
    }
    if (item == 85) {                                                   /* ESCAPE ROPE */
        if (!can_escape(g)) { note(g, DE(g, "Das kann hier nicht benutzt werden.", "You can't use that here.")); return 1; }
        bag_remove(g, item, 1); close_ui(g); do_escape(g);
        return 1;
    }
    return 0;
}

void field_update_fishing(Game *g)
{
    static const int old_p[2] = {70, 30}, good_p[3] = {60, 20, 20}, super_p[5] = {40, 40, 15, 4, 1};
    static const int base[3] = {0, 2, 5}, cnt[3] = {2, 3, 5};
    if (!g->fish_state) return;
    if (g->fish_state == 1) {
        if (--g->fish_t > 0) return;
        if (rand() % 100 < 50 + g->fish_rod * 20) {
            g->fish_state = 2; g->fish_t = 40;
            note(g, DE(g, "Oh! Da hat etwas angebissen!", "Oh! A bite!"));
        } else { g->fish_state = 0; note(g, DE(g, "Nicht mal ein Knabbern...", "Not even a nibble...")); }
        return;
    }
    if (g->fish_state == 2) {
        const WildArea *wa = wild_area(g->world, g->map.group, g->map.num, WILD_FISH);
        int roll, k, acc, lv, mn, mx;
        const int *pp = g->fish_rod == 0 ? old_p : g->fish_rod == 1 ? good_p : super_p;
        if (!(g->pressed & BTN_A)) { if (--g->fish_t <= 0) { g->fish_state = 0; note(g, DE(g, "Es ist entkommen...", "It got away...")); } return; }
        g->fish_state = 0; g->ui.note_t = 0;
        if (!wa) { note(g, DE(g, "Nicht mal ein Knabbern...", "Not even a nibble...")); return; }
        roll = rand() % 100;
        for (k = 0, acc = 0; k < cnt[g->fish_rod] - 1; k++) { acc += pp[k]; if (roll < acc) break; }
        k += base[g->fish_rod];
        mn = wa->slot[k].min; mx = wa->slot[k].max;
        if (mx < mn) { int x = mn; mn = mx; mx = x; }
        lv = mn + rand() % (mx - mn + 1);
        battle_start_wild(g, wa->slot[k].species, lv);
    }
}

/* ---- Fly ------------------------------------------------------------------------------ */

static int fly_flag(int heal) { return heal <= 11 ? 0x890 + heal - 1 : heal == 12 ? 0x8A2 : heal == 13 ? 0x8A3 : 0x89B + heal - 14; }

static int fly_list(Game *g, int *out)
{
    int n = 0, h;
    for (h = 1; h <= 20; h++) if (flag_get(g, (unsigned)fly_flag(h))) out[n++] = h;
    return n;
}

static void heal_name(Game *g, int heal, uint8_t *out)
{
    const HealEntry *h = heal_location(g->world, heal);
    Map m;
    out[0] = 0xFF;
    if (h && !map_load(g->world, h->group, h->num, &m)) {
        unsigned sec = m.mapsec;
        map_free(&m);
        mapsec_name(g->world, sec, out);
        out[20] = 0xFF;                                    /* the fly list's width */
    }
}

int field_update_ui(Game *g)
{
    Ui *u = &g->ui;
    int list[24], n = fly_list(g, list);
    if (u->mode != UI_FLY) return 0;
    if (!n) { close_ui(g); return 0; }
    if (g->pressed & BTN_UP) { u->cursor = (u->cursor + n - 1) % n; game_play_se(g, 5); }
    if (g->pressed & BTN_DOWN) { u->cursor = (u->cursor + 1) % n; game_play_se(g, 5); }
    if (g->pressed & BTN_B) { close_ui(g); game_play_se(g, 5); return 0; }
    if (g->pressed & BTN_A) {
        int h = list[u->cursor];
        close_ui(g);
        g->save.avatar = 0;
        warp_heal(g, h, 0);
        return 0;
    }
    return 1;
}

void field_render_ui(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int list[24], n = fly_list(g, list), i, top;
    ui_fill(fb, 0xFF70A060u);
    ui_box(fb, 4, 4, SCREEN_W - 8, 22);
    ui_text_s(g, fb, 14, 8, DE(g, "Wohin fliegen?", "Fly to where?"), UI_FG, UI_SH);
    ui_box(fb, 4, 30, SCREEN_W - 8, 126);
    top = u->cursor > 6 ? u->cursor - 6 : 0;
    for (i = 0; i < 7 && top + i < n; i++) {
        uint8_t nm[24];
        heal_name(g, list[top + i], nm);
        ui_text(g, fb, 26, 36 + i * 16, nm, UI_FG, UI_SH);
        if (top + i == u->cursor) ui_cursor(fb, 14, 41 + i * 16);
    }
}

/* Rock Smash: FR rolls the area's rock encounter rate (x16 out of 2880), then one of five slots. */
int field_rock_smash_encounter(Game *g)
{
    const WildArea *wa = wild_area(g->world, g->map.group, g->map.num, WILD_ROCK);
    static const int prob[5] = { 60, 30, 5, 4, 1 };
    int roll, k, acc, mn, mx;
    if (!wa || rand() % 2880 >= wa->rate * 16) return 0;
    roll = rand() % 100;
    for (k = 0, acc = 0; k < 4; k++) { acc += prob[k]; if (roll < acc) break; }
    mn = wa->slot[k].min; mx = wa->slot[k].max;
    if (mx < mn) { int x = mn; mn = mx; mx = x; }
    if (g->repel_steps > 0 && g->save.nparty && mn + (mx - mn) < g->save.party[0].level) return 0;
    battle_start_wild(g, wa->slot[k].species, mn + rand() % (mx - mn + 1));
    return 1;
}
