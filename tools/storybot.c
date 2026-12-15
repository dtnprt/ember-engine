/* Story test bot: plays the game headless from a step file (tests/story/NN.txt).
 *
 * The bot finds its own way: across maps (warps and map connections, breadth-first over the map graph) and
 * within a map (breadth-first over the collision grid, ledges included). It presses through dialogue, answers
 * yes/no boxes and menus from a queue (default: first choice), fights battles with the strongest move and
 * stops on the first failed expectation.
 *
 * Usage: storybot ROM MAP STEPFILE [--load save] [--shots dir] [-v]
 *
 * Step file, one command per line ('#' comments):
 *   goto MAP [X Y]        travel to a map (MAP_* name), optionally to a tile on it
 *   walk X Y              walk to a tile on the current map
 *   talk ID               walk next to object ID (local id), face it, press A
 *   use X Y               walk next to tile X,Y, face it, press A (signs, PCs, items, doors with scripts)
 *   step DIR [N]          walk N tiles (up/down/left/right) without path finding
 *   stepto DIR X Y        one step that has to end at X,Y (slides and forced walks included); retried after battles
 *   press KEYS            e.g. "press A A B start"
 *   answer A [B ...]      queue answers for the next prompts: yes / no (yes/no box or first/second menu entry) or a menu index
 *   wait N                run N frames with auto-dialogue
 *   until FLAG [N]        keep pressing through dialogue until FLAG is set (max N frames)
 *   expect flag|noflag NAME / expect map NAME / expect var NAME VALUE / expect party N / expect item ID [QTY]
 *   wild fight|run|catch  what to do in wild battles (default fight); catch: throw the bag's best ball in
 *                         scripted ones (legendaries; fight on when there is none), run from the others
 *   whiteout ok|fail      losing all battles is a failure unless allowed (default fail)
 *   cheat level N | heal | autoheal on|off | give SPECIES LV | item ID QTY | flag NAME | money N | move SLOT K MOVE
 *   save PATH / load PATH / shot NAME / echo TEXT */
#include "../src/game.h"
#include "../src/battle_int.h"
#include "../src/png.h"
#include "../src/pack.h"
#include "toolboot.h"
#include "../src/mod.h"
#include "../src/gen3text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static Game g;
static World W;
static uint32_t fb[SCREEN_W * SCREEN_H];
static long frames;
static int verbose, wild_run, line_no;
static const char *shot_dir = "build/story";
static int answers[32], nanswers;
static void push_answer(int a) { if (nanswers < 32) answers[nanswers++] = a; }

/* ---- names ---------------------------------------------------------------------------------------- */

typedef struct { char name[64]; long val; } Const;
static Const *consts; static int nconsts;

static void load_consts(const char *path)
{
    FILE *f = fopen(path, "r");
    char ln[256], nm[128];
    long v;
    if (!f) return;
    while (fgets(ln, sizeof ln, f)) {
        if (sscanf(ln, "#define %127s %li", nm, &v) == 2) {
            consts = realloc(consts, sizeof *consts * (size_t)(nconsts + 1));
            snprintf(consts[nconsts].name, sizeof consts[nconsts].name, "%s", nm);
            consts[nconsts++].val = v;
        }
    }
    fclose(f);
}

static int hoenn;
#define GF_TREE field_gfx(&g, OG_TREE)
#define GF_ROCK field_gfx(&g, OG_ROCK)
#define GF_BOULDER field_gfx(&g, OG_BOULDER)
#define GF_BALL field_gfx(&g, OG_ITEM_BALL)                                       /* Ruby/Sapphire pack */
static long cval(const char *s)
{
    int i;
    if (isdigit((unsigned char)s[0]) || s[0] == '-') return strtol(s, NULL, 0);
    for (i = 0; i < nconsts; i++) if (!strcmp(consts[i].name, s)) return consts[i].val;
    {
        int gp, nm;
        char tail;
        if (sscanf(s, "MAP_%d_%d%c", &gp, &nm, &tail) == 2) return (gp << 8) | nm;   /* a hack's unnamed map */
    }
    fprintf(stderr, "line %d: unknown name %s\n", line_no, s);
    exit(2);
}
static const char *map_name(int grp, int num)
{
    int i;
    static char buf[4][24];
    static int k;
    for (i = 0; i < nconsts; i++) if (!strncmp(consts[i].name, "MAP_", 4) && consts[i].val == ((grp << 8) | num) && strcmp(consts[i].name, "MAP_GROUPS_COUNT")) return consts[i].name;
    k = (k + 1) & 3;
    snprintf(buf[k], sizeof buf[k], "MAP_%d_%d", grp, num);                          /* a hack's unnamed map */
    return buf[k];
}

/* ---- running the game ------------------------------------------------------------------------------ */

static void fail(const char *fmt, const char *a)
{
    char path[256];
    fprintf(stderr, "FAIL line %d: ", line_no);
    fprintf(stderr, fmt, a);
    fprintf(stderr, "  (map %s %d,%d, frame %ld)\n", map_name(g.map.group, g.map.num), g.x, g.y, frames);
    fprintf(stderr, "  state: bt %d phase %d script %d msg %d ui %d fade %d/%d yesno %d sight %d door %d moving %d\n", g.bt.active, g.bt.phase, g.script.active, g.msg.state, g.ui.mode,
            g.fade, g.fade_dir, g.yesno, g.sight_state, g.door_seq, g.moving);
    fprintf(stderr, "  script pc %#x wait %d id %d frames %d\n", g.script.pc, g.script.wait, g.script.wait_id, g.script.wait_frames);
    if (g.bt.active) battle_render(&g, fb); else game_render(&g, fb);
    snprintf(path, sizeof path, "%s/fail.png", shot_dir);
    png_write_rgba(path, (const uint8_t *)fb, SCREEN_W, SCREEN_H);
    exit(1);
}

static int allow_whiteout, autoheal, was_battle, wild_catch;
static void heal_party(void)
{
    int k, j;
    for (k = 0; k < g.save.nparty; k++) { Mon *m = &g.save.party[k]; m->hp = m->maxhp; m->status = 0; for (j = 0; j < 4; j++) m->pp[j] = (uint8_t)mon_max_pp(g.world, m, j); }
}
static int bt_log, seen_ev = -1;
static void tick(unsigned b)
{
    if (bt_log && g.bt.active && g.bt.phase == BP_EVENTS && g.bt.cur_ev >= 0 && g.bt.cur_ev != seen_ev && g.bt.cur_ev < g.bt.nev) {
        char out[400];
        BtEvent *e = &g.bt.ev[g.bt.cur_ev];
        seen_ev = g.bt.cur_ev;
        if (e->text[0] != 0xFF) { gen3_decode(e->text, sizeof e->text, out, sizeof out); fprintf(stderr, "    | %s   [hp %d/%d %d/%d]\n", out, e->hp[0], e->hp[1], e->hp[2], e->hp[3]); }
    }
    if (g.bt.active && g.bt.phase != BP_EVENTS) seen_ev = -1;
    game_update(&g, b); frames++;
    if (was_battle && !g.bt.active && autoheal) heal_party();
    was_battle = g.bt.active;
    if (g.blackout && !allow_whiteout) fail("whited out%s", "");
}

static int best_move(void)
{
    Battle *b = &g.bt;
    int at = b->cur_b, k, best = -1, bs = -1, t = b_alive(&g, at ^ 1) ? at ^ 1 : at ^ 3;
    uint16_t *mv = b_moves(&g, at);
    uint8_t *pp = b_pp(&g, at);
    for (k = 0; k < 4; k++) {
        MoveData md;
        int sc, e1, e2;
        if (!mv[k] || !pp[k] || !move_usable(&g, at, k, 1) || bmove(&g, mv[k], &md)) continue;
        e1 = type_effect(g.world, md.type, b->bt[t].type[0]); e2 = b->bt[t].type[1] != b->bt[t].type[0] ? type_effect(g.world, md.type, b->bt[t].type[1]) : 10;
        /* status moves only when nothing does damage (type effectiveness says nothing about them) */
        sc = !md.power ? 1 : md.power * e1 * e2 * (md.type == b->bt[at].type[0] || md.type == b->bt[at].type[1] ? 3 : 2) * (md.accuracy ? md.accuracy : 100);
        if (sc > bs) { bs = sc; best = k; }
    }
    return best < 0 ? 0 : best;
}

/* position of the best ball in the battle bag list (Master Ball first, then the highest catch bonus), -1 if none */
static int best_ball(void)
{
    static const uint16_t pref[] = { 1, 2, 3, 4 };            /* MASTER, ULTRA, GREAT, POKé BALL */
    int idx[BAG_SLOTS], n = menu_bag_list(&g, 9, idx, BAG_SLOTS), k, j;
    for (j = 0; j < 4; j++) for (k = 0; k < n; k++) if (g.save.bag[idx[k]].id == pref[j] && g.save.bag[idx[k]].qty) return k;
    for (k = 0; k < n; k++) if (item_is_ball(g.save.bag[idx[k]].id) && g.save.bag[idx[k]].qty) return k;
    return -1;
}

/* one frame of autopilot when something other than free walking is going on; returns 0 if the player is free */
static int autopilot(void)
{
    static int flip, runs, menu_seen;
    flip ^= 1;
    if (!g.bt.active) runs = 0;
    if (g.bt.active) {
        Battle *b = &g.bt;
        if (b->phase != BP_MENU) menu_seen = 0;
        switch (b->phase) {
        case BP_MENU:
            if (b->cursor) { b->cursor = 0; }
            if (!menu_seen) { menu_seen = 1; runs++; }
            /* scripted battles are fought; so is a wild one we cannot run from (ARENA TRAP, SHADOW TAG) */
            if (wild_run && !b->trainer && b->kind == BK_NORMAL && !g.script.active && runs <= 3) b->cursor = 3;
            if (b->kind == BK_SAFARI) b->cursor = 3;                                                   /* safari: always run */
            if (wild_catch && !b->trainer && g.script.active && (b->kind == BK_NORMAL || b->kind == BK_LEGENDARY) && best_ball() >= 0) b->cursor = 1;   /* bag */
            tick(flip ? BTN_A : 0); return 1;
        case BP_MOVES: b->move_cursor = best_move(); tick(flip ? BTN_A : 0); return 1;
        case BP_BAG: {
            int i = wild_catch && !b->trainer && g.script.active ? best_ball() : -1;
            if (i >= 0) b->sub_cursor = i;
            tick(flip ? (i >= 0 ? BTN_A : BTN_B) : 0); return 1;
        }
        case BP_PARTY: tick(flip ? (b->forced_switch ? BTN_A : BTN_B) : 0); return 1;
        case BP_LEARN: tick(flip ? ((frames / 2) % 2 ? BTN_A : BTN_B) : 0); return 1;
        default: tick(flip ? BTN_A : 0); return 1;
        }
    }
    if (g.yesno) {
        unsigned key = BTN_A;
        if (nanswers) { int a = answers[0]; memmove(answers, answers + 1, sizeof answers[0] * (size_t)--nanswers); if (a == -2 || a == 1) key = BTN_B; }
        tick(0); tick(key); tick(0);
        return 1;
    }
    if (g.ui.mode != UI_NONE) {
        switch (g.ui.mode) {
        case UI_NICK_ASK: tick(0); tick(BTN_B); return 1;
        case UI_NAMING: tick(0); tick(BTN_START); tick(0); tick(BTN_A); return 1;
        case UI_MULTI:
            if (nanswers) { int a = answers[0]; memmove(answers, answers + 1, sizeof answers[0] * (size_t)--nanswers); g.ui.cursor = a == -1 ? 0 : a == -2 ? 1 : a; }
            tick(0); tick(BTN_A); return 1;
        case UI_LEARN: tick(flip ? ((frames / 2) % 2 ? BTN_A : BTN_B) : 0); return 1;
        case UI_SHOP: case UI_SHOP_QTY: case UI_START: case UI_BAG: case UI_PARTY: case UI_PC: case UI_PC_ITEMS: case UI_DEX: case UI_TRAINER_CARD:
            tick(flip ? BTN_B : 0); return 1;
        default: tick(flip ? BTN_A : 0); return 1;
        }
    }
    if (g.script.active || g.msg.state != MSG_IDLE || g.sight_state || g.door_seq || g.fade_dir || g.moving || g.jumping || g.fish_state) {
        tick(flip && (g.script.active || g.msg.state != MSG_IDLE) ? BTN_A : 0);
        return 1;
    }
    return 0;
}

static void settle(int max)
{
    int n = 0, quiet = 0;
    while (n++ < max) {
        if (autopilot()) { quiet = 0; continue; }
        tick(0);
        if (++quiet > 8) return;
    }
}

#define MAXG 50
#define MAXN 128                     /* maps per group (group 1 has 123) */
#define MAXC 255
typedef struct { int loaded, ok; Map m; uint8_t *comp; int ncomp; uint32_t fhash; } MInfo;
#define NODE(grp, num, c) ((((grp) * MAXN) + (num)) * 256 + (c))
#define NODES (MAXG * MAXN * 256)
static MInfo *info(int grp, int num);
static int land_nodes(MInfo *mi, int wi, int *out);
static int comp_at(MInfo *mi, int x, int y);
static int goal_node = -1;          /* the region a kind-2 goal has to land in */
static int want_node = -1, nbans;     /* final region of the current go_to; learned dead edges */
static int tried_doors[256][3], ntried_doors, door_depth;
static void note_door(int x, int y) { if (ntried_doors < 256) { tried_doors[ntried_doors][0] = g.map.group << 8 | g.map.num; tried_doors[ntried_doors][1] = x; tried_doors[ntried_doors][2] = y; ntried_doors++; } }
static int cur_node(void);

/* ---- path finding ---------------------------------------------------------------------------------- */

#define PAD 1
static int pw, ph;
/* planner states are (tile, carried height level): a bridge tile (level 15) keeps the level you came with */
static int32_t prev[(256 + 2) * (256 + 2) * 16];
static uint8_t pdir[(256 + 2) * (256 + 2) * 16];
static int qbuf[(256 + 2) * (256 + 2) * 16];
static uint8_t bad_edge[(256 + 2) * (256 + 2)];     /* bit per direction learned to fail */
static int bad_group = -1, bad_num = -1;
static const int DX[5] = { 0, 0, 0, -1, 1 }, DY[5] = { 0, 1, -1, 0, 0 };     /* DIR_SOUTH 1, NORTH 2, WEST 3, EAST 4 */
static const unsigned KEY[5] = { 0, BTN_DOWN, BTN_UP, BTN_LEFT, BTN_RIGHT };

static int idx(int x, int y) { return (y + PAD) * pw + (x + PAD); }
static int seen_tile(int x, int y) { int e; for (e = 0; e < 16; e++) if (prev[idx(x, y) * 16 + e] != -2) return 1; return 0; }
static int inside(int x, int y) { return x >= -PAD && y >= -PAD && x < g.map.w + PAD && y < g.map.h + PAD; }

static int water(unsigned b) { return (b >= 0x10 && b <= 0x15) || b == 0x17 || b == 0x19 || b == 0x1A || b == 0x1B || (b >= 0x50 && b <= 0x53); }
static int current(unsigned b) { return b >= 0x50 && b <= 0x53; }      /* one-way water: not planned through (TODO: as slides) */
static int ledge_of(unsigned b) { return b == 0x38 ? 4 : b == 0x39 ? 3 : b == 0x3A ? 2 : b == 0x3B ? 1 : 0; }
static int caps(void);
/* a warp on a solid tile with behaviour 0 never fires (IsWarpMetatileBehavior): spare exit tiles beside a door mat */
static int warp_dead(const Map *m, int i)
{
    uint16_t k = map_block(m, m->warp[i].x, m->warp[i].y);
    return k != 0xFFFF && ((k >> 10) & 3) && (map_attr(m, k & 0x3FF) & 0x1FF) == 0;
}
static int spin_of(unsigned b) { return b == 0x54 ? 4 : b == 0x55 ? 3 : b == 0x56 ? 2 : b == 0x57 ? 1 : 0; }
/* Hoenn's MB_WALK_* / MB_SLIDE_*: move on while standing on them, stop on the first other tile */
static int walk_of(unsigned b) { return rom_family(W.rom) != FAM_FRLG && b >= 0x40 && b <= 0x47 ? 4 - (int)((b - 0x40) & 3) : 0; }
static int current(unsigned b);
static int slide_tile(unsigned b) { return spin_of(b) || walk_of(b) || b == 0x23 || b == 0x13 || current(b); }   /* 0x13: a waterfall carries you down; currents carry a surfer */

/* where a step from x,y in direction d onto a spin or ice tile ends (the step target must be such a tile);
   pass(x, y) says whether a tile can be entered. Returns 0 if the slide never stops. */
static int sl_e = -1, sl_e_out = -1;
static int elev_step(const Map *m, int e, int ax, int ay, int bx, int by);
static int elev_after(const Map *m, int e, int ax, int ay, int bx, int by);
static int slide(int x, int y, int d, unsigned (*bh)(int, int), int (*pass)(int, int), int *ox, int *oy)
{
    int cx = x + DX[d], cy = y + DY[d], sd, ice, n;
    unsigned b = bh(cx, cy);
    if (b == 0x13) {                                     /* down the waterfall to the first tile below it */
        if (d == 2 && (caps() & 8)) {                   /* up it with WATERFALL (A when bumping into it) */
            while (bh(cx, cy - 1) == 0x13) cy--;
            *ox = cx; *oy = cy - 1;
            return 1;
        }
        if (d != 1) return 0;
        while (bh(cx, cy + 1) == 0x13) cy++;
        *ox = cx; *oy = cy + 1;
        return 1;
    }
    if (current(b)) {                                    /* surfing into a current: carried along until it ends or is blocked */
        if (!(caps() & 1)) return 0;
        for (n = 0; n < 400; n++) {
            unsigned cb = bh(cx, cy);
            int cd, nx, ny;
            if (!current(cb)) break;
            cd = cb == 0x50 ? 4 : cb == 0x51 ? 3 : cb == 0x52 ? 2 : 1;
            nx = cx + DX[cd]; ny = cy + DY[cd];
            if (!pass(nx, ny) && !current(bh(nx, ny))) break;
            if (game_object_at(&g, nx, ny) >= 0) break;
            cx = nx; cy = ny;
        }
        if (n >= 400) return 0;
        *ox = cx; *oy = cy;
        return 1;
    }
    if (walk_of(b)) {                                    /* sl_e >= 0 (live planner): height levels stop the walk too */
        int e = sl_e >= 0 ? elev_after(&g.map, sl_e, x, y, cx, cy) : -1;
        for (n = 0; n < 400 && walk_of(bh(cx, cy)); n++) {
            int wd = walk_of(bh(cx, cy)), nx = cx + DX[wd], ny = cy + DY[wd];
            if (!pass(nx, ny) && !slide_tile(bh(nx, ny))) break;
            if (game_object_at(&g, nx, ny) >= 0) break;
            if (e >= 0 && !elev_step(&g.map, e, cx, cy, nx, ny)) break;
            if (e >= 0) e = elev_after(&g.map, e, cx, cy, nx, ny);
            cx = nx; cy = ny;
        }
        if (n >= 400) return 0;
        *ox = cx; *oy = cy; sl_e_out = e;
        return 1;
    }
    sd = spin_of(b) ? spin_of(b) : d; ice = b == 0x23 && !spin_of(b);
    for (n = 0; n < 400; n++) {
        int nx = cx + DX[sd], ny = cy + DY[sd];
        unsigned nb;
        if (!pass(nx, ny) && !slide_tile(bh(nx, ny))) break;
        if (slide_tile(bh(nx, ny)) && !pass(nx, ny) && game_object_at(&g, nx, ny) >= 0) break;
        cx = nx; cy = ny; nb = bh(cx, cy);
        if (spin_of(nb)) { sd = spin_of(nb); ice = 0; }
        else if (nb == 0x58) break;
        else if (ice && nb != 0x23) break;
        else if (nb == 0x23 && !ice) ice = 1;
    }
    if (n >= 400) return 0;
    *ox = cx; *oy = cy;
    return 1;
}

/* height levels: a step between two tiles of different real levels (1..14) is not possible; level 0 and 15
   (stairs, bridges) connect everything, and water is left to the surf rules */
static int elev_edge(const Map *m, int ax, int ay, int bx, int by)
{
    uint16_t A = map_block(m, ax, ay), B = map_block(m, bx, by);
    int ea, eb;
    if (A == 0xFFFF || B == 0xFFFF) return 1;
    ea = (A >> 12) & 15; eb = (B >> 12) & 15;
    if (ea == 0 || eb == 0 || ea == 15 || eb == 15 || ea == eb) return 1;
    if (water(map_attr(m, A & 0x3FF) & 0x1FF) || water(map_attr(m, B & 0x3FF) & 0x1FF)) return 1;
    return 0;
}

/* the GBA rules (ObjectEventUpdateElevation, IsElevationMismatchAt) for a walker carrying level e */
static int lvl(const Map *m, int x, int y) { uint16_t k = map_block(m, x, y); return k == 0xFFFF ? 0 : (k >> 12) & 15; }
static int elev_step(const Map *m, int e, int ax, int ay, int bx, int by)
{
    int t = lvl(m, bx, by);
    uint16_t A = map_block(m, ax, ay), B = map_block(m, bx, by);
    if (e == 0 || t == 0 || t == 15 || t == e) return 1;
    if ((A != 0xFFFF && water(map_attr(m, A & 0x3FF) & 0x1FF)) || (B != 0xFFFF && water(map_attr(m, B & 0x3FF) & 0x1FF))) return 1;
    return 0;
}
static int elev_after(const Map *m, int e, int ax, int ay, int bx, int by)
{
    int t = lvl(m, bx, by);
    if (t == 15 || lvl(m, ax, ay) == 15) return e;
    return t;
}

static int avoided(const Map *m, int x, int y);
static int warp_occupied(const Map *m, int i);
static int passable(int x, int y)
{
    uint16_t blk = map_block(&g.map, x, y);
    unsigned b;
    if (blk == 0xFFFF || ((blk >> 10) & 3) || avoided(&g.map, x, y)) return 0;
    { int o = game_object_at(&g, x, y); if (o >= 0 && !(game_obj_gfx(&g, o) == GF_TREE && (caps() & 2)) && !(game_obj_gfx(&g, o) == GF_ROCK && (caps() & 4)) && game_obj_gfx(&g, o) != GF_BALL) return 0; }
    b = game_behavior_at(&g, x, y);
    if (water(b) && g.save.avatar != 2 && !(caps() & 1)) return 0;      /* water: when surfing or able to start */
    if (b == 0x13 && !(caps() & 8)) return 0;                          /* waterfall */
    if (current(b)) return 0;
    if (ledge_of(b) || slide_tile(b)) return 0;
    return 1;
}
/* behaviour for slides; a tile with collision (a rock lying on the ice) reads as 0x1FF, so a slide stops before it */
static unsigned live_beh(int x, int y) { uint16_t k = map_block(&g.map, x, y); return k != 0xFFFF && ((k >> 10) & 3) ? 0x1FF : game_behavior_at(&g, x, y); }

/* goal kinds */
typedef struct { int kind, x, y, grp, num; } Goal;          /* kind 0 tile, 1 adjacent to tile, 2 map */

static int goal_reached_at(const Goal *G, int x, int y, int *final_dir)
{
    int i;
    *final_dir = 0;
    if (G->kind == 0) return x == G->x && y == G->y;
    if (G->kind == 1) {
        for (i = 1; i <= 4; i++) if (x + DX[i] == G->x && y + DY[i] == G->y) { *final_dir = i; return 1; }
        return 0;
    }
    if (G->kind == 3) {                       /* next to the tile, facing it in direction G->grp */
        if (x + DX[G->grp] == G->x && y + DY[G->grp] == G->y) { *final_dir = G->grp; return 1; }
        return 0;
    }
    /* region: reached directly (same map, via ledges), warp tiles leading there, or connection tiles */
    if (G->grp == g.map.group && G->num == g.map.num) {
        MInfo *mi = info(g.map.group, g.map.num);
        if (x >= 0 && y >= 0 && x < g.map.w && y < g.map.h && comp_at(mi, x, y) >= 0 && NODE(g.map.group, g.map.num, comp_at(mi, x, y)) == goal_node) return 1;
        /* otherwise fall through: a warp of this map into another region of it (teleporter pads) */
    }
    if (x < 0 || y < 0 || x >= g.map.w || y >= g.map.h) {
        int nx, ny, ci = map_connection_at(&g.map, x, y, &nx, &ny);
        MInfo *t;
        if (ci < 0 || g.map.conn[ci].group != G->grp || g.map.conn[ci].num != G->num) return 0;
        t = info(G->grp, G->num);
        return t && comp_at(t, nx, ny) >= 0 && NODE(G->grp, G->num, comp_at(t, nx, ny)) == goal_node;
    }
    for (i = 0; i < g.map.nwarp; i++) {
        WarpEvent *w = &g.map.warp[i];
        int k;
        if (w->num != 127 && (w->group != G->grp || w->num != G->num)) continue;
        if (warp_dead(&g.map, i) || warp_occupied(&g.map, i)) continue;
        { int out[4], nl = land_nodes(info(g.map.group, g.map.num), i, out), q, hit = 0; for (q = 0; q < nl; q++) hit |= out[q] == goal_node; if (!hit) continue; }
        if (w->x == x && w->y == y && passable(x, y)) {
            unsigned b = game_behavior_at(&g, x, y);
            *final_dir = b == 0x62 ? 4 : b == 0x63 ? 3 : b == 0x64 ? 2 : b == 0x65 ? 1 : 0;
            if (!*final_dir && x == g.x && y == g.y) continue;     /* standing on it: step off and on again */
            return 1;
        }
        if (!passable(w->x, w->y)) for (k = 1; k <= 4; k++) if (x + DX[k] == w->x && y + DY[k] == w->y) { *final_dir = k; return 1; }
    }
    return 0;
}

/* BFS from the player; returns the first direction to go (0 = already there / no path: *found tells) */
static int plan(const Goal *G, int *found, int *final_dir, int *dist)
{
    int head = 0, tail = 0, s, x, y, d;
    pw = g.map.w + 2 * PAD; ph = g.map.h + 2 * PAD;
    if (bad_group != g.map.group || bad_num != g.map.num) { memset(bad_edge, 0, sizeof bad_edge); bad_group = g.map.group; bad_num = g.map.num; }
    for (s = 0; s < pw * ph * 16; s++) prev[s] = -2;
    *found = 0; *dist = 0;
    s = idx(g.x, g.y) * 16 + (g.elev & 15); prev[s] = -1; qbuf[tail++] = s;
    while (head < tail) {
        int cs = qbuf[head++], c = cs / 16, e = cs % 16, fd;
        x = c % pw - PAD; y = c / pw - PAD;
        if (goal_reached_at(G, x, y, &fd)) {
            int first = 0, n = 0;
            *found = 1; *final_dir = fd;
            while (prev[cs] >= 0) { first = pdir[cs]; cs = prev[cs]; n++; }
            *dist = n;
            return first;
        }
        if (x < 0 || y < 0 || x >= g.map.w || y >= g.map.h) continue;      /* do not wander outside */
        for (d = 1; d <= 4; d++) {
            int nx = x + DX[d], ny = y + DY[d], ni, lb, ne;
            if (bad_edge[c] & (1 << d)) continue;
            if (!inside(nx, ny)) continue;
            lb = ledge_of(game_behavior_at(&g, nx, ny));
            if (lb == d && inside(nx + DX[d], ny + DY[d]) && passable(nx + DX[d], ny + DY[d])) { nx += DX[d]; ny += DY[d]; }
            else if (slide_tile(live_beh(nx, ny)) && game_object_at(&g, nx, ny) < 0) {
                int sx, sy;
                int ok;
                if (!elev_step(&g.map, e, x, y, nx, ny)) continue;          /* the first slide tile must be on our level */
                sl_e = e; sl_e_out = -1;
                ok = slide(x, y, d, live_beh, passable, &sx, &sy);
                sl_e = -1;
                if (!ok || !inside(sx, sy) || (sx == x && sy == y)) continue;
                nx = sx; ny = sy;
                if (sl_e_out >= 0) {                                        /* walked: the level it ends with */
                    ne = sl_e_out;
                    ni = idx(nx, ny) * 16 + ne;
                    if (prev[ni] != -2) continue;
                    goto have_ne;
                }
            }
            else if (!passable(nx, ny)) continue;
            else if (!elev_step(&g.map, e, x, y, nx, ny)) continue;
            ne = elev_after(&g.map, e, x, y, nx, ny);
            ni = idx(nx, ny) * 16 + ne;
            if (prev[ni] != -2) continue;
          have_ne:
            if (nx >= 0 && ny >= 0 && nx < g.map.w && ny < g.map.h) {      /* do not step on other warps on the way */
                int w, fd2, is_warp = 0;
                for (w = 0; w < g.map.nwarp; w++) if (g.map.warp[w].x == nx && g.map.warp[w].y == ny) is_warp = 1;
                if (is_warp && !goal_reached_at(G, nx, ny, &fd2)) continue;
            }
            prev[ni] = cs; pdir[ni] = (uint8_t)d; qbuf[tail++] = ni;
        }
    }
    return 0;
}

/* walk towards the goal until reached; returns 0 on success, -1 if no path */
static int travel(const Goal *G, long max_frames)
{
    long start = frames;
    int stuck = 0, last_grp = g.map.group, last_num = g.map.num;
    while (frames - start < max_frames) {
        int found, fd, dist, d, k, ox, oy;
        if (autopilot()) continue;
        if (G->kind == 2 && g.map.group == G->grp && g.map.num == G->num && cur_node() == goal_node) return 0;
        if (g.map.group != last_grp || g.map.num != last_num) { last_grp = g.map.group; last_num = g.map.num; return G->kind == 2 && g.map.group == G->grp && g.map.num == G->num ? 0 : -1; }
        d = plan(G, &found, &fd, &dist);
        if (!found && G->kind == 2) {                  /* standing on the warp we want to take: step off first */
            int w, k2, on = 0;
            for (w = 0; w < g.map.nwarp; w++) if (g.map.warp[w].x == g.x && g.map.warp[w].y == g.y) on = 1;
            for (k2 = 1; on && k2 <= 4; k2++) if (passable(g.x + DX[k2], g.y + DY[k2])) {
                int t2, sx = g.x, sy = g.y;
                for (t2 = 0; t2 < 40 && !g.moving && g.x == sx && g.y == sy; t2++) tick(KEY[k2]);
                break;
            }
            if (on) { settle(30); d = plan(G, &found, &fd, &dist); }
        }
        if (!found) {                                   /* maybe a walking NPC is in the way: give it time */
            int w2, k3;
            for (w2 = 0; w2 < 12 && !found; w2++) {
                for (k3 = 0; k3 < 30; k3++) { if (autopilot()) continue; tick(0); }
                d = plan(G, &found, &fd, &dist);
            }
            if (!found) return -1;
        }
        if (dist == 0) {
            if (!fd) return 0;
            /* face / push in the final direction */
            if (G->kind == 1 || G->kind == 3) { if (g.facing != fd) { tick(KEY[fd]); settle(10); for (k = 0; k < 6 && g.facing != fd; k++) tick(KEY[fd]); } settle(4); return 0; }
            ox = g.x; oy = g.y;
            for (k = 0; k < 40 && g.x == ox && g.y == oy && g.map.group == last_grp && g.map.num == last_num && !g.script.active && !g.fade_dir; k++) tick(KEY[fd]);
            tick(0);
            if (++stuck > 6) return -1;
            continue;
        }
        ox = g.x; oy = g.y;
        if (verbose > 1) fprintf(stderr, "    at %d,%d go %d (dist %d)\n", g.x, g.y, d, dist);
        for (k = 0; k < 48; k++) {
            tick(KEY[d]);
            if (g.moving || g.jumping || g.x != ox || g.y != oy || g.map.group != last_grp || g.map.num != last_num || g.script.active || g.bt.active || g.msg.state != MSG_IDLE || g.ui.mode || g.door_seq) break;
        }
        for (k = 0; k < 800; k++) {                    /* until really standing (spin tiles restart the move a frame later) */
            if (g.moving || g.jumping) { tick(0); continue; }
            tick(0);
            if (!g.moving && !g.jumping) break;
        }
        if (g.x == ox && g.y == oy && g.map.group == last_grp && g.map.num == last_num && !g.script.active && !g.bt.active && g.msg.state == MSG_IDLE && !g.ui.mode) {
            { int o = game_object_at(&g, ox + DX[d], oy + DY[d]);
              if (o >= 0 && game_obj_gfx(&g, o) == GF_BALL && g.facing == d) {                          /* pick up the item */
                  tick(0); tick(BTN_A); tick(0); settle(1500);
                  if (verbose) fprintf(stderr, "  picked up item at %d,%d\n", ox + DX[d], oy + DY[d]);
                  continue;
              }
              if (o < 0 && g.save.avatar == 2 && (caps() & 8) && g.facing == d && d == 2 && game_behavior_at(&g, ox, oy - 1) == 0x13) {   /* climb the waterfall */
                  nanswers = 0; push_answer(-1);
                  tick(0); tick(BTN_A); tick(0); settle(3000);
                  if (verbose) fprintf(stderr, "  waterfall at %d,%d -> %d,%d\n", ox, oy, g.x, g.y);
                  continue;
              }
              if (o < 0 && g.save.avatar != 2 && (caps() & 1) && g.facing == d && water(game_behavior_at(&g, ox + DX[d], oy + DY[d]))) {   /* start surfing */
                  nanswers = 0; push_answer(-1);
                  tick(0); tick(BTN_A); tick(0); settle(2000);
                  if (verbose) fprintf(stderr, "  surf at %d,%d: avatar %d\n", ox, oy, g.save.avatar);
                  if (g.save.avatar == 2) continue;
              }
              if (o >= 0 && game_obj_gfx(&g, o) == GF_ROCK && (caps() & 4) && g.facing == d) {         /* smash the rock */
                  nanswers = 0; push_answer(-1);
                  tick(0); tick(BTN_A); tick(0); settle(2000);
                  if (verbose) fprintf(stderr, "  smashed rock at %d,%d\n", ox + DX[d], oy + DY[d]);
                  continue;
              }
              if (o >= 0 && game_obj_gfx(&g, o) == GF_TREE && (caps() & 2) && g.facing == d) {         /* cut the tree */
                  nanswers = 0; push_answer(-1);
                  tick(0); tick(BTN_A);
                  if (verbose) fprintf(stderr, "  cut tree at %d,%d: script %d yesno %d msg %d facing %d\n", ox + DX[d], oy + DY[d], g.script.active, g.yesno, g.msg.state, g.facing);
                  tick(0); settle(2000);
                  continue;
              } }
            if (verbose) fprintf(stderr, "  blocked %d,%d dir %d\n", ox, oy, d);
            bad_edge[idx(ox, oy)] |= (uint8_t)(1 << d);
            if (++stuck > 60) return -1;
        } else stuck = 0;
    }
    return -1;
}

/* ---- region graph ------------------------------------------------------------------------------------
 * Nodes are connected walkable areas ("regions") of a map; one map can have several (Route 2 is split by the
 * Viridian Forest, ledges make one-way links). Edges: warps, map connections, ledge jumps. Water counts as
 * walkable once the party can surf, cut trees once it can cut. */

static MInfo *minfo[MAXG][MAXN];
static int caps_now = -1;

static int caps(void)
{
    /* badge flags: FireRed FLAG_BADGE01_GET = 0x820 (Soul 5 surf, Cascade 2 cut, Marsh 6 smash, Volcano 7 waterfall);
       Ruby/Sapphire 0x807 (Balance 5 surf, Stone 1 cut, Dynamo 3 smash, Rain 8 waterfall) */
    int c = 0, k, j;
    unsigned b = rom_family(W.rom) == FAM_E ? 0x866 : hoenn ? 0x806 : 0x81F;   /* FLAG_BADGE01_GET - 1 */
    int surf = hoenn ? 5 : 5, cut = hoenn ? 1 : 2, smash = hoenn ? 3 : 6, fall = hoenn ? 8 : 7;
    for (k = 0; k < g.save.nparty; k++) for (j = 0; j < 4; j++) {
        unsigned mv = g.save.party[k].moves[j];
        if (mv == 57 && flag_get(&g, b + surf)) c |= 1;     /* SURF */
        if (mv == 15 && flag_get(&g, b + cut)) c |= 2;      /* CUT */
        if (mv == 249 && flag_get(&g, b + smash)) c |= 4;   /* ROCK SMASH */
        if (mv == 127 && flag_get(&g, b + fall)) c |= 8;    /* WATERFALL */
    }
    return c;
}

static unsigned beh(const Map *m, int x, int y) { uint16_t b = map_block(m, x, y); return b == 0xFFFF ? 0 : map_attr(m, b & 0x3FF) & 0x1FF; }

/* `avoid MAP VAR`: the map's coord events on VAR are walls for the planner (Route 111's desert pushes the player
   back without the Go-Goggles); `unavoid MAP` lifts it */
static struct { int grp, num; unsigned var; } avoids[16];
static int navoid, allow_x = -1, allow_y = -1, was_x = -1, was_y = -1;              /* allow: the coord event a `trigger` heads for */
static int avoided(const Map *m, int x, int y)
{
    int i, k;
    if ((x == allow_x && y == allow_y) || (x == was_x && y == was_y)) return 0;
    for (i = 0; i < navoid; i++) {
        if (avoids[i].grp != m->group || avoids[i].num != m->num) continue;
        for (k = 0; k < m->ncoord; k++) if (m->coord[k].x == x && m->coord[k].y == y && m->coord[k].var == avoids[i].var) return 1;
    }
    return 0;
}

static int static_pass(const Map *m, int x, int y, int cp)
{
    uint16_t blk;
    unsigned b;
    int i;
    if (x < 0 || y < 0 || x >= m->w || y >= m->h) return 0;
    if (avoided(m, x, y)) return 0;
    blk = m->grid[y * m->w + x];
    if ((blk >> 10) & 3) return 0;
    b = beh(m, x, y);
    if (ledge_of(b) || slide_tile(b)) return 0;
    if (water(b) && !(cp & 1)) return 0;
    if (b == 0x13 && !(cp & 8)) return 0;
    if (current(b)) return 0;
    for (i = 0; i < m->nwarp; i++) if (m->warp[i].x == x && m->warp[i].y == y) return 0;   /* warps are exits, not floor */
    if (m->group == g.map.group && m->num == g.map.num) {   /* the current map: objects where they are now */
        int o = game_object_at(&g, x, y);
        if (o >= 0) {
            unsigned gf = game_obj_gfx(&g, o), mv = g.map.obj[o].movement;
            if (gf == GF_TREE) return (cp & 2) != 0;
            if (gf == GF_ROCK) return (cp & 4) != 0;
            if (gf == GF_BALL) return 1;                          /* item ball: picked up on the way */
            if (gf == GF_BOULDER) return 0;
            if (mv < 2 || mv > 6) return 0;                  /* standing NPCs and items block; wanderers move away */
        }
        return 1;
    }
    for (i = 0; i < m->nobj; i++) {
        const ObjectEvent *o = &m->obj[i];
        if (o->x != x || o->y != y || (o->flag && flag_get(&g, o->flag)) || (o->gfx >= (hoenn ? 218 : world_object_gfx_count(g.world)) && o->gfx < 240) || o->gfx == GF_BALL) continue;
        if (o->gfx == GF_TREE) { if (!(cp & 2)) return 0; continue; }   /* cut tree */
        if (o->gfx == GF_ROCK) { if (!(cp & 4)) return 0; continue; }   /* rock smash rock */
        if (o->gfx == GF_BOULDER) return 0;                          /* boulder: `boulder` command */
        if (o->movement < 2 || o->movement > 6) return 0;
    }
    return 1;
}

static const Map *st_m; static int st_cp;
static unsigned st_beh(int x, int y) { uint16_t k = map_block(st_m, x, y); return k != 0xFFFF && ((k >> 10) & 3) ? 0x1FF : beh(st_m, x, y); }
static int st_pass(int x, int y) { return static_pass(st_m, x, y, st_cp); }

static void label(MInfo *mi, int cp)
{
    const Map *m = &mi->m;
    static int q[256 * 256];
    int x, y, n = 0;
    free(mi->comp);
    mi->comp = malloc((size_t)(m->w * m->h));
    memset(mi->comp, 0xFF, (size_t)(m->w * m->h));
    for (y = 0; y < m->h; y++) for (x = 0; x < m->w; x++) {
        int head = 0, tail = 0;
        if (mi->comp[y * m->w + x] != 0xFF || !static_pass(m, x, y, cp) || n >= MAXC) continue;
        mi->comp[y * m->w + x] = (uint8_t)n; q[tail++] = y * m->w + x;
        while (head < tail) {
            int c = q[head++], cx = c % m->w, cy = c / m->w, d;
            for (d = 1; d <= 4; d++) {
                int nx = cx + DX[d], ny = cy + DY[d];
                if (nx < 0 || ny < 0 || nx >= m->w || ny >= m->h || mi->comp[ny * m->w + nx] != 0xFF || !static_pass(m, nx, ny, cp) || !elev_edge(m, cx, cy, nx, ny)) continue;
                mi->comp[ny * m->w + nx] = (uint8_t)n; q[tail++] = ny * m->w + nx;
            }
        }
        n++;
    }
    mi->ncomp = n;
}

static MInfo *info(int grp, int num)
{
    MInfo *mi;
    int cp = caps();
    if (grp < 0 || grp >= MAXG || num < 0 || num >= MAXN) return NULL;
    if (cp != caps_now) {                                     /* new field moves: relabel everything */
        int a, b2;
        for (a = 0; a < MAXG; a++) for (b2 = 0; b2 < MAXN; b2++) if (minfo[a][b2] && minfo[a][b2]->ok) label(minfo[a][b2], cp);
        caps_now = cp;
    }
    if (!minfo[grp][num]) minfo[grp][num] = calloc(1, sizeof(MInfo));
    mi = minfo[grp][num];
    if (!mi->loaded) {
        mi->loaded = 1;
        if (getenv("NOPREVIEW") ? map_load(&W, grp, num, &mi->m) : game_preview_map(&g, grp, num, &mi->m)) return mi;   /* with its ON_LOAD setmetatiles */
        mi->ok = 1;
        label(mi, cp);
    }
    {   /* object visibility and ON_LOAD metatiles depend on flags and vars: redo them when those changed */
        uint32_t h = 2166136261u; size_t k;
        for (k = 0; k < sizeof g.save.flags; k++) h = (h ^ g.save.flags[k]) * 16777619u;
        for (k = 16; k < 256; k++) h = (h ^ g.save.vars[k]) * 16777619u;
        if (mi->ok && mi->fhash != h) {
            Map nm;
            mi->fhash = h;
            if (!getenv("NOPREVIEW") && !(grp == g.map.group && num == g.map.num) && !game_preview_map(&g, grp, num, &nm)) { map_free(&mi->m); mi->m = nm; }
            label(mi, cp);
        }
    }
    /* the current map may have been changed by scripts (setmetatile: opened doors, beams, cut grass) */
    if (mi->ok && grp == g.map.group && num == g.map.num && mi->m.w == g.map.w && mi->m.h == g.map.h &&
        memcmp(mi->m.grid, g.map.grid, sizeof(uint16_t) * (size_t)(g.map.w * g.map.h))) {
        memcpy(mi->m.grid, g.map.grid, sizeof(uint16_t) * (size_t)(g.map.w * g.map.h));
        label(mi, cp);
    }
    if (mi->ok && grp == g.map.group && num == g.map.num) {   /* objects moved by scripts (Emerald's rotating statues) */
        static uint32_t ohash; static int ogrp = -1, onum = -1;
        uint32_t h = 2166136261u; int k;
        for (k = 0; k < g.map.nobj && k < 64; k++) h = (h ^ (uint32_t)(g.objs[k].x * 977 + g.objs[k].y * 31 + g.objs[k].removed)) * 16777619u;
        if (ogrp == grp && onum == num && ohash != h) label(mi, cp);
        ohash = h; ogrp = grp; onum = num;
    }
    return mi->ok ? mi : NULL;
}

/* the coord event a `trigger` heads for (and then stands on) is not avoided; the current map's regions follow it */
static void set_allow(int x, int y)
{
    int a, b2;
    was_x = allow_x; was_y = allow_y; allow_x = x; allow_y = y;  /* was: the last one, where the player may still stand */
    for (a = 0; a < MAXG; a++) for (b2 = 0; b2 < MAXN; b2++) if (minfo[a][b2] && minfo[a][b2]->ok && navoid) label(minfo[a][b2], caps());
}

static int comp_at(MInfo *mi, int x, int y)
{
    int d;
    if (!mi) return -1;
    if (x >= 0 && y >= 0 && x < mi->m.w && y < mi->m.h && mi->comp[y * mi->m.w + x] != 0xFF) return mi->comp[y * mi->m.w + x];
    for (d = 1; d <= 4; d++) {                                /* standing on a door / solid warp tile: the area next to it */
        int nx = x + DX[d], ny = y + DY[d];
        if (nx >= 0 && ny >= 0 && nx < mi->m.w && ny < mi->m.h && mi->comp[ny * mi->m.w + nx] != 0xFF) return mi->comp[ny * mi->m.w + nx];
    }
    return -1;
}

/* regions a player standing on x,y can walk into (the tile's own, or those around a warp/door tile) */
static int regions_at(MInfo *mi, int x, int y, int *out)
{
    int d, n = 0, k, reach;
    if (x >= 0 && y >= 0 && x < mi->m.w && y < mi->m.h && mi->comp[y * mi->m.w + x] != 0xFF) { out[0] = mi->comp[y * mi->m.w + x]; return 1; }
    /* next to it; for landing tiles inside a wall (League rooms: a script walks the player in) up to 3 tiles away */
    for (reach = 1; reach <= 3 && !n; reach++)
        for (d = 1; d <= 4; d++) {
            int nx = x + DX[d] * reach, ny = y + DY[d] * reach, c, dup = 0;
            if (nx < 0 || ny < 0 || nx >= mi->m.w || ny >= mi->m.h || (c = mi->comp[ny * mi->m.w + nx]) == 0xFF) continue;
            for (k = 0; k < n; k++) dup |= out[k] == c;
            if (!dup) out[n++] = c;
        }
    return n;
}

/* all regions warp wi of map mi can lead to (as nodes); 0 if unknown */
static int land_nodes(MInfo *mi, int wi, int *out)
{
    const WarpEvent *w = &mi->m.warp[wi];
    MInfo *t;
    int grp, num, x, y, r[4], n, k;
    if (w->num == 127) {
        if (mi->m.group != g.map.group || mi->m.num != g.map.num || g.save.dyn_group < 0) return 0;
        grp = g.save.dyn_group; num = g.save.dyn_num;
        t = info(grp, num);
        if (!t) return 0;
        if (g.save.dyn_warp >= 0 && g.save.dyn_warp < 127 && g.save.dyn_warp < t->m.nwarp) { x = t->m.warp[g.save.dyn_warp].x; y = t->m.warp[g.save.dyn_warp].y; }
        else { x = g.save.dyn_x; y = g.save.dyn_y; }
    } else {
        int id;
        grp = w->group; num = w->num;
        t = info(grp, num);
        if (!t || !t->m.nwarp) return 0;
        id = w->warp_id < t->m.nwarp ? w->warp_id : 0;
        x = t->m.warp[id].x; y = t->m.warp[id].y;
    }
    n = regions_at(t, x, y, r);
    for (k = 0; k < n; k++) out[k] = NODE(grp, num, r[k]);
    return n;
}

/* someone stands on the warp (Lavaridge gym: trainers buried in the hot springs) */
static int warp_occupied(const Map *m, int i)
{
    int x = m->warp[i].x, y = m->warp[i].y, k;
    if (m->group == g.map.group && m->num == g.map.num) {
        int o = game_object_at(&g, x, y);
        return o >= 0 && (g.map.obj[o].movement < 2 || g.map.obj[o].movement > 6) && game_obj_gfx(&g, o) != GF_BALL;
    }
    for (k = 0; k < m->nobj; k++) {
        const ObjectEvent *o = &m->obj[k];
        if (o->x == x && o->y == y && !(o->flag && flag_get(&g, o->flag)) && o->gfx < (hoenn ? 218 : world_object_gfx_count(g.world)) && o->gfx != GF_BALL && (o->movement < 2 || o->movement > 6)) return 1;
    }
    return 0;
}

/* calls fn(target node, kind, data) for each exit of region c; kind 0 warp (data = warp index), 1 connection, 2 ledge */
typedef void (*edge_fn)(int src, int dst);
static void edges(int grp, int num, int c, edge_fn fn)
{
    MInfo *mi = info(grp, num);
    int i, x, y, d, src = NODE(grp, num, c);
    if (!mi) return;
    for (i = 0; i < mi->m.nwarp; i++) {
        const WarpEvent *w = &mi->m.warp[i];
        int t, k, near = 0;
        if (warp_dead(&mi->m, i) || warp_occupied(&mi->m, i)) continue;
        for (k = 1; k <= 4; k++) {                           /* a warp is an exit of every region next to it */
            int nx = w->x + DX[k], ny = w->y + DY[k];
            if (nx >= 0 && ny >= 0 && nx < mi->m.w && ny < mi->m.h && mi->comp[ny * mi->m.w + nx] == c) near = 1;
        }
        if (!near) continue;
        { int out[4], nl = land_nodes(mi, i, out); for (t = 0; t < nl; t++) fn(src, out[t]); }
    }
    for (y = 0; y < mi->m.h; y++) for (x = 0; x < mi->m.w; x++) {
        if (mi->comp[y * mi->m.w + x] != c) continue;
        if (x == 0 || y == 0 || x == mi->m.w - 1 || y == mi->m.h - 1) for (d = 1; d <= 4; d++) {
            int ox = x + DX[d], oy = y + DY[d], tx, ty, ci;
            MInfo *t;
            if (ox >= 0 && oy >= 0 && ox < mi->m.w && oy < mi->m.h) continue;
            ci = map_connection_at(&mi->m, ox, oy, &tx, &ty);
            if (ci < 0) continue;
            t = info(mi->m.conn[ci].group, mi->m.conn[ci].num);
            if (t && tx >= 0 && ty >= 0 && tx < t->m.w && ty < t->m.h && t->comp[ty * t->m.w + tx] != 0xFF)
                fn(src, NODE(mi->m.conn[ci].group, mi->m.conn[ci].num, t->comp[ty * t->m.w + tx]));
        }
        for (d = 1; d <= 4; d++) {
            int lx = x + DX[d], ly = y + DY[d], sx, sy;
            if (lx < 0 || ly < 0 || lx >= mi->m.w || ly >= mi->m.h || !slide_tile(beh(&mi->m, lx, ly))) continue;
            st_m = &mi->m; st_cp = caps_now;
            if (!slide(x, y, d, st_beh, st_pass, &sx, &sy) || sx < 0 || sy < 0 || sx >= mi->m.w || sy >= mi->m.h) continue;
            if (mi->comp[sy * mi->m.w + sx] != 0xFF) { if (mi->comp[sy * mi->m.w + sx] != c) fn(src, NODE(grp, num, mi->comp[sy * mi->m.w + sx])); continue; }
            {   /* stopped on the ice (a rock ahead): slide on from there, in every direction, until floor */
                static int sq[4096]; static uint8_t seen[1 << 16];
                int qh = 0, qt = 0, W = mi->m.w;
                if (W * mi->m.h > (1 << 16)) continue;
                memset(seen, 0, (size_t)(W * mi->m.h));
                sq[qt++] = sy * W + sx; seen[sy * W + sx] = 1;
                while (qh < qt) {
                    int px = sq[qh] % W, py = sq[qh] / W, d2; qh++;
                    for (d2 = 1; d2 <= 4; d2++) {
                        int nx = px + DX[d2], ny = py + DY[d2], ex, ey;
                        if (nx < 0 || ny < 0 || nx >= W || ny >= mi->m.h) continue;
                        if (slide_tile(st_beh(nx, ny))) { if (!slide(px, py, d2, st_beh, st_pass, &ex, &ey)) continue; }
                        else if (st_pass(nx, ny)) { ex = nx; ey = ny; }
                        else continue;
                        if (ex < 0 || ey < 0 || ex >= W || ey >= mi->m.h) continue;
                        if (mi->comp[ey * W + ex] != 0xFF) { if (mi->comp[ey * W + ex] != c) fn(src, NODE(grp, num, mi->comp[ey * W + ex])); }
                        else if (!seen[ey * W + ex] && qt < 4096) { seen[ey * W + ex] = 1; sq[qt++] = ey * W + ex; }
                    }
                }
            }
        }
        for (d = 1; d <= 4; d++) {
            int lx = x + DX[d], ly = y + DY[d], ax = lx + DX[d], ay = ly + DY[d];
            if (lx < 0 || ly < 0 || lx >= mi->m.w || ly >= mi->m.h || ledge_of(beh(&mi->m, lx, ly)) != d) continue;
            if (ax >= 0 && ay >= 0 && ax < mi->m.w && ay < mi->m.h && mi->comp[ay * mi->m.w + ax] != 0xFF && mi->comp[ay * mi->m.w + ax] != c)
                fn(src, NODE(grp, num, mi->comp[ay * mi->m.w + ax]));
        }
    }
}

static int *gprv, *gq, gtail;
static int bans[512][2];
static int is_banned(int a, int b) { int i; for (i = 0; i < nbans; i++) if (bans[i][0] == a && bans[i][1] == b) return 1; return 0; }
static void visit(int src, int dst)
{
    if (dst < 0 || dst >= NODES || gprv[dst] != -2 || is_banned(src, dst)) return;
    gprv[dst] = src; gq[gtail++] = dst;
}

/* want_node: final region of the current go_to (declared above) */
static int cur_node(void)
{
    MInfo *mi = info(g.map.group, g.map.num);
    int r[4], n, k;
    if (!mi) return -1;
    n = regions_at(mi, g.x, g.y, r);           /* on a warp tile between regions: the one we are heading for */
    for (k = 0; k < n; k++) {
        int nd = NODE(g.map.group, g.map.num, r[k]);
        if (nd == want_node || nd == goal_node) return nd;
    }
    return n ? NODE(g.map.group, g.map.num, r[0]) : -1;
}

/* next region to head for (-1: none); target region tc < 0 = any region of the target map */
static int next_node(int tg, int tn, int tc)
{
    int head = 0, s = cur_node(), i;
    if (!gprv) { gprv = malloc(sizeof(int) * NODES); gq = malloc(sizeof(int) * NODES); }
    if (s < 0) return -1;
    for (i = 0; i < NODES; i++) gprv[i] = -2;
    gtail = 0; gprv[s] = -1; gq[gtail++] = s;
    while (head < gtail) {
        int c = gq[head++], m = c / 256;
        if (m / MAXN == tg && m % MAXN == tn && (tc < 0 || c % 256 == tc) && c != s) { while (gprv[c] != s) c = gprv[c]; return c; }
        if (c == s && m / MAXN == tg && m % MAXN == tn && (tc < 0 || c % 256 == tc)) return s;
        edges(m / MAXN, m % MAXN, c % 256, visit);
    }
    return -1;
}

/* no route: press A at every reachable blocked bg event of this map once (card-key doors, switches); 1 if something changed */
static int doors_tried_grp = -1, doors_tried_num = -1;
/* map states (grid hashes) already seen: toggling switches back and forth is no progress */
static uint32_t seen_states[1024]; static int nseen;
static int new_state(void)
{
    uint32_t h = 2166136261u ^ (uint32_t)(g.map.group << 8 | g.map.num); int i, n = g.map.w * g.map.h;
    for (i = 0; i < n; i++) h = (h ^ g.map.grid[i]) * 16777619u;
    for (i = 0; i < nseen; i++) if (seen_states[i] == h) return 0;
    if (nseen < 1024) seen_states[nseen++] = h;
    return 1;
}

/* where to stand for a bg event: kinds 1-4 need the player to face north/south/east/west */
static Goal bg_goal(BgEvent e)
{
    static const int need[5] = { 0, 2, 1, 4, 3 };
    Goal G = { 1, e.x, e.y, 0, 0 };
    if (e.kind >= 1 && e.kind <= 4) { G.kind = 3; G.grp = need[e.kind]; }
    return G;
}

static int open_doors(void)
{
    int i, changed = 0;
    uint16_t *before;
    if (doors_tried_grp == g.map.group && doors_tried_num == g.map.num) return 0;
    doors_tried_grp = g.map.group; doors_tried_num = g.map.num;
    new_state();
    before = malloc(sizeof(uint16_t) * (size_t)(g.map.w * g.map.h));
    memcpy(before, g.map.grid, sizeof(uint16_t) * (size_t)(g.map.w * g.map.h));
    for (i = 0; i < g.map.nbg; i++) {
        BgEvent e = g.map.bg[i];
        Goal G = bg_goal(e);
        int found, fd, dist, k;
        if (e.kind > 4 || !e.script || !game_tile_blocked(&g, e.x, e.y)) continue;
        plan(&G, &found, &fd, &dist);
        if (!found) continue;
        if (verbose) fprintf(stderr, "  trying bg event at %d,%d\n", e.x, e.y);
        note_door(e.x, e.y);
        if (travel(&G, 3000)) continue;
        for (k = 0; k < 4; k++) tick(0);
        tick(BTN_A); tick(0); settle(1500);
        if (memcmp(before, g.map.grid, sizeof(uint16_t) * (size_t)(g.map.w * g.map.h)) && new_state()) changed = 1;
        if (g.map.w * g.map.h == 0) break;
    }
    free(before);
    if (changed) doors_tried_grp = -1;             /* new areas: may try again later */
    return changed;
}

/* no route even after trying the doors here: walk to a not yet tried door of the target map (reachable through
   other maps) and press A there */

static void go_to(int tg, int tn, int tx, int ty);
static int remote_door(int tg, int tn)
{
    int qi, i, k, n, sec;
    static int order[4096];
    MInfo *tm = info(tg, tn);
    if (door_depth > 2 || !tm) return 0;
    sec = tm->m.mapsec;                /* only maps of the same place (all Silph Co. floors) */
    next_node(-1, -1, -1);                                  /* BFS over everything reachable */
    n = gtail < 4096 ? gtail : 4096;
    memcpy(order, gq, sizeof(int) * (size_t)n);
    for (qi = 0; qi < n; qi++) {
        int nd = order[qi], grp = nd / 256 / MAXN, num = nd / 256 % MAXN, c = nd % 256;
        MInfo *mi = info(grp, num);
        if (!mi || mi->m.mapsec != sec) continue;
        for (i = 0; i < mi->m.nbg; i++) {
            BgEvent e = mi->m.bg[i];
            int tried = 0, d;
            if (e.kind > 4 || !e.script || !((mi->m.grid[e.y * mi->m.w + e.x] >> 10) & 3)) continue;
            for (k = 0; k < ntried_doors; k++) tried |= tried_doors[k][0] == (grp << 8 | num) && tried_doors[k][1] == e.x && tried_doors[k][2] == e.y;
            if (tried) continue;
            for (d = 1; d <= 4; d++) {
                int ax = e.x + DX[d], ay = e.y + DY[d];
                { Goal bg = bg_goal(e); if (bg.kind == 3 && (ax + DX[bg.grp] != e.x || ay + DY[bg.grp] != e.y)) continue; }
                if (ax < 0 || ay < 0 || ax >= mi->m.w || ay >= mi->m.h || mi->comp[ay * mi->m.w + ax] != c) continue;
                if (ntried_doors < 256) { tried_doors[ntried_doors][0] = grp << 8 | num; tried_doors[ntried_doors][1] = e.x; tried_doors[ntried_doors][2] = e.y; ntried_doors++; }
                if (verbose) fprintf(stderr, "  going to bg event %d,%d of %s\n", e.x, e.y, map_name(grp, num));
                { int sw = want_node, sb = nbans;
                  door_depth++;
                  go_to(grp, num, ax, ay);
                  door_depth--;
                  want_node = sw; nbans = sb; }
                { Goal G = bg_goal(e); if (travel(&G, 3000)) { if (verbose) fprintf(stderr, "  could not get next to it\n"); return 1; } }
                for (k = 0; k < 4; k++) tick(0);
                tick(BTN_A);
                if (verbose) fprintf(stderr, "  pressed A at %d,%d facing %d: script %d\n", g.x, g.y, g.facing, g.script.active);
                tick(0); settle(1500);
                doors_tried_grp = -1;
                return 1;
            }
        }
    }
    return 0;
}

/* travel with the door fallback */
static int reach(const Goal *G)
{
    int r;
    while ((r = travel(G, 20000)) != 0 && open_doors()) ;
    return r;
}

static void go_to(int tg, int tn, int tx, int ty)
{
    int tries = 0, tc = -1;
    nbans = 0;
    for (;;) {
        int s, nx;
        Goal G;
        if (tx >= 0) { MInfo *t = info(tg, tn); tc = comp_at(t, tx, ty); }    /* regions get renumbered when doors open */
        want_node = tc >= 0 ? NODE(tg, tn, tc) : -1;
        s = cur_node();
        if (g.map.group == tg && g.map.num == tn && (tc < 0 || s % 256 == tc)) return;
        nx = next_node(tg, tn, tc);
        if (nx < 0 && open_doors()) continue;
        if (nx < 0 && remote_door(tg, tn)) continue;
        if (nx < 0) fail("no route to %s", map_name(tg, tn));
        if (nx == s) return;
        G.kind = 2; G.grp = nx / 256 / MAXN; G.num = nx / 256 % MAXN; G.x = G.y = 0;
        goal_node = nx;
        if (verbose) fprintf(stderr, "  %s#%d -> %s#%d\n", map_name(g.map.group, g.map.num), s % 256, map_name(G.grp, G.num), nx % 256);
        { int tr = travel(&G, 20000);
          if (verbose) fprintf(stderr, "    now %s#%d at %d,%d (travel %d)\n", map_name(g.map.group, g.map.num), cur_node() % 256, g.x, g.y, tr);
        if (tr || cur_node() == s) {
            if (cur_node() != s) continue;                          /* ended up elsewhere (script warp) */
            if (nbans < 512) { bans[nbans][0] = s; bans[nbans][1] = nx; nbans++; }
            if (++tries > 40) fail("cannot reach %s", map_name(tg, tn));
        } }
    }
}


/* ---- Strength boulders: BFS over (player, boulder) for one boulder ---------------------------------- */

static int bfree(int x, int y, int self)        /* walkable for the player, ignoring boulder `self` */
{
    int o = game_object_at(&g, x, y);
    uint16_t blk = map_block(&g.map, x, y);
    unsigned b;
    if (x < 0 || y < 0 || x >= g.map.w || y >= g.map.h || blk == 0xFFFF || ((blk >> 10) & 3)) return 0;
    if (o >= 0 && o != self && game_obj_gfx(&g, o) != GF_BALL && !(game_obj_gfx(&g, o) == GF_ROCK && (caps() & 4))) return 0;
    b = game_behavior_at(&g, x, y);
    if (water(b) || ledge_of(b) || slide_tile(b)) return 0;
    if (b < 0x62 || b > 0x65) { int w; for (w = 0; w < g.map.nwarp; w++) if (g.map.warp[w].x == x && g.map.warp[w].y == y) return 0; }   /* no stairs / holes (arrow warps only fire when walking on) */
    return 1;
}

static int push_boulder(int oi, int tx, int ty)
{
    int W2 = g.map.w, H2 = g.map.h, N = W2 * H2, start, k;
    int32_t *par; uint8_t *act; int *q; int head = 0, tail = 0, goal = -1;
    if (oi < 0) fail("%s", "no such boulder");
    par = malloc(sizeof(int32_t) * (size_t)N * (size_t)N); act = malloc((size_t)N * (size_t)N); q = malloc(sizeof(int) * (size_t)N * (size_t)N);
    for (k = 0; k < N * N; k++) par[k] = -2;
    start = (g.y * W2 + g.x) * N + g.objs[oi].y * W2 + g.objs[oi].x;
    par[start] = -1; q[tail++] = start;
    while (head < tail && goal < 0) {
        int c = q[head++], p = c / N, b = c % N, px = p % W2, py = p / W2, bx = b % W2, by = b / W2, d;
        if (bx == tx && by == ty) { goal = c; break; }
        for (d = 1; d <= 4; d++) {
            int nx = px + DX[d], ny = py + DY[d], ns;
            if (nx == bx && ny == by) {                             /* push: the boulder moves, the player stays */
                int cx = bx + DX[d], cy = by + DY[d];
                unsigned cb;
                if ((!bfree(cx, cy, oi) && !(cx == tx && cy == ty && game_behavior_at(&g, cx, cy) == 0x66)) || game_object_at(&g, cx, cy) >= 0) continue;
                cb = game_behavior_at(&g, cx, cy);
                if (cb == 0x66 && (cx != tx || cy != ty)) continue;          /* holes only as the goal */
                ns = p * N + cy * W2 + cx;
            } else {
                if (!bfree(nx, ny, oi) || !elev_edge(&g.map, px, py, nx, ny)) continue;
                ns = (ny * W2 + nx) * N + b;
            }
            if (par[ns] != -2) continue;
            par[ns] = c; act[ns] = (uint8_t)d; q[tail++] = ns;
        }
    }
    free(q);
    if (goal < 0) { if (verbose) fprintf(stderr, "  no push plan for boulder %d,%d -> %d,%d from %d,%d (%d states)\n", g.objs[oi].x, g.objs[oi].y, tx, ty, g.x, g.y, tail); free(par); free(act); return -1; }
    {   /* replay */
        int path[4096], n = 0, c = goal, i;
        while (par[c] >= 0 && n < 4096) { path[n++] = act[c]; c = par[c]; }
        free(par); free(act);
        for (i = n - 1; i >= 0; i--) {
            int d = path[i], ox = g.x, oy = g.y, bx0 = g.objs[oi].x, by0 = g.objs[oi].y, t;
            int pushing = ox + DX[d] == bx0 && oy + DY[d] == by0;
            if (pushing && !flag_get(&g, sys_flag(&g, SF_USE_STRENGTH))) {                  /* activate STRENGTH first */
                if (g.facing != d) { tick(KEY[d]); tick(0); settle(10); }
                nanswers = 0; push_answer(-1);
                tick(0); tick(BTN_A); tick(0); settle(1500);
                if (!flag_get(&g, sys_flag(&g, SF_USE_STRENGTH))) fail("%s", "STRENGTH did not activate");
            }
            for (t = 0; t < 60; t++) {
                tick(KEY[d]);
                if (verbose > 1 && pushing) fprintf(stderr, "      t%d facing %d moving %d script %d msg %d ui %d bump %d walk %d\n", t, g.facing, g.moving, g.script.active, g.msg.state, g.ui.mode, g.bump, g.objs[oi].walk_dir);
                if (pushing ? (g.objs[oi].walk_dir || g.objs[oi].x != bx0 || g.objs[oi].y != by0) : (g.moving || g.x != ox || g.y != oy)) break;
            }
            tick(0);
            for (t = 0; t < 60 && (g.objs[oi].walk_dir || g.moving); t++) tick(0);   /* the boulder takes 16 frames */
            settle(40);
            while (autopilot()) {}
            if (pushing && !g.objs[oi].active) return 0;                              /* fell through a hole */
            if (pushing ? (g.objs[oi].x == bx0 && g.objs[oi].y == by0) : (g.x == ox && g.y == oy)) {
                if (verbose) fprintf(stderr, "  boulder step %d failed at %d,%d (boulder %d,%d) strength %d facing %d script %d\n", d, g.x, g.y, g.objs[oi].x, g.objs[oi].y, flag_get(&g, sys_flag(&g, SF_USE_STRENGTH)), g.facing, g.script.active);
                return -1;
            }
        }
    }
    return 0;
}


/* ---- several boulders: BFS over (player, up to 3 boulders) until the player stands on a tile --------- */

#define SV_MAXB 7
#define SV_HASH (1u << 22)
/* a search state: player tile and the boulders' tiles (sorted), 16 bits each, in two words */
typedef struct { uint64_t k0, k1; int32_t parent; int32_t pos; uint8_t act; } SvNode;
static SvNode *sv_nodes; static int32_t *sv_hash; static int sv_n;

static void sv_key(int p, const int *b, int nb, uint64_t *k0, uint64_t *k1)
{
    int s[SV_MAXB], i, j;
    uint64_t a = (uint64_t)p, c = 0;
    for (i = 0; i < nb; i++) s[i] = b[i];
    for (i = 0; i < nb; i++) for (j = i + 1; j < nb; j++) if (s[j] < s[i]) { int t = s[i]; s[i] = s[j]; s[j] = t; }
    for (i = 0; i < nb; i++) { if (i < 3) a = a << 16 | (uint64_t)s[i]; else c = c << 16 | (uint64_t)s[i]; }
    *k0 = a; *k1 = c;
}
static int sv_find_add(int p, const int *b, int nb, int parent, int act, int *added)
{
    uint64_t k0, k1;
    uint32_t h;
    sv_key(p, b, nb, &k0, &k1);
    h = (uint32_t)(((k0 ^ (k1 * 0xC2B2AE3D27D4EB4Full)) * 0x9E3779B97F4A7C15ull) >> 42) & (SV_HASH - 1);
    while (sv_hash[h] >= 0) { const SvNode *n = &sv_nodes[sv_hash[h]]; if (n->k0 == k0 && n->k1 == k1) { *added = 0; return sv_hash[h]; } h = (h + 1) & (SV_HASH - 1); }
    if (sv_n >= 3000000) { *added = 0; return -1; }
    sv_nodes[sv_n].k0 = k0; sv_nodes[sv_n].k1 = k1; sv_nodes[sv_n].pos = p; sv_nodes[sv_n].parent = parent; sv_nodes[sv_n].act = (uint8_t)act;
    sv_hash[h] = sv_n; *added = 1;
    return sv_n++;
}

static int sv_limit = 4;                          /* solve X Y [N]: the N boulders nearest to the player move */
static int sv_ids[SV_MAXB], sv_nids;             /* solve X Y N ID...: these boulders (local ids) instead */
static int solve_to(int tx, int ty)
{
    int W2 = g.map.w, bi[SV_MAXB], nb = 0, i, head = 0, goal = -1;
    int bpos[SV_MAXB];
    int32_t *bstate;                                  /* boulder positions per node, nb each */
    for (i = 0; i < sv_nids; i++) {                    /* boulders named by local id */
        int k;
        for (k = 0; k < g.map.nobj; k++) if (g.objs[k].active && g.map.obj[k].local_id == sv_ids[i] && nb < SV_MAXB) bi[nb++] = k;
    }
    /* the boulders nearest to the player */
    for (i = 0; !sv_nids && i < g.map.nobj && nb < SV_MAXB && nb < sv_limit; i++) {
        int best = -1, bd = 1 << 30, k;
        for (k = 0; k < g.map.nobj; k++) {
            int d, used = 0, q;
            if (!g.objs[k].active || game_obj_gfx(&g, k) != GF_BOULDER) continue;
            for (q = 0; q < nb; q++) used |= bi[q] == k;
            if (used) continue;
            d = abs(g.objs[k].x - g.x) + abs(g.objs[k].y - g.y);
            if (d < bd) { bd = d; best = k; }
        }
        if (best < 0) break;
        bi[nb++] = best;
    }
    sv_nodes = malloc(sizeof(SvNode) * 3000000); sv_hash = malloc(sizeof(int32_t) * SV_HASH); bstate = malloc(sizeof(int32_t) * 3000000 * SV_MAXB);
    memset(sv_hash, 0xFF, sizeof(int32_t) * SV_HASH); sv_n = 0;
    for (i = 0; i < nb; i++) bpos[i] = g.objs[bi[i]].y * W2 + g.objs[bi[i]].x;
    for (i = 0; i < nb; i++) g.objs[bi[i]].active = 0;     /* searched boulders live in the state, not on the map */
    { int added; int s0 = sv_find_add(g.y * W2 + g.x, bpos, nb, -1, 0, &added); memcpy(bstate + s0 * SV_MAXB, bpos, sizeof(int) * (size_t)nb); }
    while (head < sv_n && goal < 0) {
        int c = head++, p = sv_nodes[c].pos, px = p % W2, py = p / W2, d;
        int *bp = (int *)(bstate + c * SV_MAXB);
        if (px == tx && py == ty) { goal = c; break; }
        for (d = 1; d <= 4; d++) {
            int nx = px + DX[d], ny = py + DY[d], np = ny * W2 + nx, hit = -1, k, nbp[SV_MAXB], added, id;
            if (nx < 0 || ny < 0 || nx >= W2 || ny >= g.map.h) continue;
            for (k = 0; k < nb; k++) { nbp[k] = bp[k]; if (bp[k] == np) hit = k; }
            if (hit >= 0) {                                   /* push */
                int cx = nx + DX[d], cy = ny + DY[d], q, occ = 0;
                if (!bfree(cx, cy, bi[hit]) || game_object_at(&g, cx, cy) >= 0) continue;
                if (game_behavior_at(&g, cx, cy) == 0x66) continue;
                for (q = 0; q < nb; q++) occ |= bp[q] == cy * W2 + cx;
                if (occ) continue;
                nbp[hit] = cy * W2 + cx;
                id = sv_find_add(p, nbp, nb, c, d | 8, &added);
            } else {
                int ok = (nx == tx && ny == ty) ? !game_tile_blocked(&g, nx, ny) : bfree(nx, ny, -1);
                if (!ok || !elev_edge(&g.map, px, py, nx, ny)) continue;
                id = sv_find_add(np, nbp, nb, c, d, &added);
            }
            if (id >= 0 && added) memcpy(bstate + id * SV_MAXB, nbp, sizeof(int) * (size_t)nb);
        }
    }
    for (i = 0; i < nb; i++) g.objs[bi[i]].active = 1;
    if (verbose) fprintf(stderr, "  solve %d,%d: %d boulders, %d states, %s\n", tx, ty, nb, sv_n, goal >= 0 ? "found" : "no way");
    if (goal < 0) { free(sv_nodes); free(sv_hash); free(bstate); return -1; }
    {
        int path[8192], n = 0, c = goal, k;
        while (sv_nodes[c].parent >= 0 && n < 8192) { path[n++] = sv_nodes[c].act; c = sv_nodes[c].parent; }
        free(sv_nodes); free(sv_hash); free(bstate);
        for (k = n - 1; k >= 0; k--) {
            int d = path[k] & 7, push = path[k] & 8, ox = g.x, oy = g.y, t, o = game_object_at(&g, ox + DX[d], oy + DY[d]);
            int bx0 = o >= 0 ? g.objs[o].x : -1, by0 = o >= 0 ? g.objs[o].y : -1;
            if (push && !flag_get(&g, sys_flag(&g, SF_USE_STRENGTH))) {
                if (g.facing != d) { tick(KEY[d]); tick(0); settle(10); }
                nanswers = 0; push_answer(-1);
                tick(0); tick(BTN_A); tick(0); settle(1500);
            }
            if (!push && o >= 0 && game_obj_gfx(&g, o) == GF_ROCK) {      /* rock in the way */
                if (g.facing != d) { tick(KEY[d]); tick(0); settle(10); }
                nanswers = 0; push_answer(-1); tick(0); tick(BTN_A); tick(0); settle(2000);
            }
            for (t = 0; t < 60; t++) {
                tick(KEY[d]);
                if (push ? (o >= 0 && (g.objs[o].walk_dir || g.objs[o].x != bx0 || g.objs[o].y != by0)) : (g.moving || g.x != ox || g.y != oy)) break;
            }
            tick(0);
            for (t = 0; t < 60 && ((o >= 0 && g.objs[o].walk_dir) || g.moving); t++) tick(0);
            settle(40);
            while (autopilot()) {}
            if (push ? (o < 0 || (g.objs[o].x == bx0 && g.objs[o].y == by0)) : (g.x == ox && g.y == oy)) {
                if (verbose) fprintf(stderr, "  solve step %d (%s) failed at %d,%d\n", d, push ? "push" : "walk", g.x, g.y);
                return -1;
            }
        }
    }
    return 0;
}

/* ---- commands --------------------------------------------------------------------------------------- */

static int dir_of(const char *s)
{
    if (!strcmp(s, "down")) return 1;
    if (!strcmp(s, "up")) return 2;
    if (!strcmp(s, "left")) return 3;
    if (!strcmp(s, "right")) return 4;
    return 0;
}

static unsigned key_of(const char *s)
{
    if (!strcmp(s, "A")) return BTN_A;
    if (!strcmp(s, "B")) return BTN_B;
    if (!strcmp(s, "start")) return BTN_START;
    if (!strcmp(s, "select")) return BTN_SELECT;
    { int d = dir_of(s); return d ? KEY[d] : 0; }
}

static void shot(const char *name)
{
    char path[256];
    if (g.bt.active) battle_render(&g, fb); else game_render(&g, fb);
    snprintf(path, sizeof path, "%s/%s.png", shot_dir, name);
    png_write_rgba(path, (const uint8_t *)fb, SCREEN_W, SCREEN_H);
}

static void run_line(char *ln);
static void run_line(char *ln)
{
    char *tok[16];
    int n = 0;
    char *p = strtok(ln, " \t\r\n");
    while (p && n < 16) { if (p[0] == '#') break; tok[n++] = p; p = strtok(NULL, " \t\r\n"); }
    if (!n) return;
    {   /* "ruby: CMD" / "sapphire: CMD": only for that edition (header code AXV / AXP); other lines for both */
        const char *ed = !strcmp(tok[0], "ruby:") ? "AXV" : !strcmp(tok[0], "sapphire:") ? "AXP" : NULL;
        int i;
        if (ed) {
            if (strncmp(W.rom->code, ed, 3)) return;
            for (i = 1; i < n; i++) tok[i - 1] = tok[i];
            if (!--n) return;
        }
    }
    if (verbose) { int i; fprintf(stderr, "[%d] ", line_no); for (i = 0; i < n; i++) fprintf(stderr, "%s ", tok[i]); fprintf(stderr, "\n"); }
    if (!strcmp(tok[0], "goto") && n >= 2) {
        long m = cval(tok[1]);
        go_to((int)(m >> 8), (int)(m & 0xFF), n >= 4 ? (int)cval(tok[2]) : -1, n >= 4 ? (int)cval(tok[3]) : -1);
        if (n >= 4) { Goal G = { 0, (int)cval(tok[2]), (int)cval(tok[3]), 0, 0 }; if (reach(&G)) fail("cannot walk to %s", tok[2]); }
        settle(200);
    } else if (!strcmp(tok[0], "usemove") && n >= 3) {         /* usemove SLOT MOVE: field move from the party menu */
        field_use_move(&g, atoi(tok[1]), (unsigned)cval(tok[2]));
        settle(600);
    } else if (!strcmp(tok[0], "solve") && n >= 3) {           /* solve X Y [N]: walk there, pushing the N nearest boulders */
        int tries;
        sv_limit = n >= 4 ? atoi(tok[3]) : 4;
        for (sv_nids = 0; sv_nids + 4 < n && sv_nids < SV_MAXB; sv_nids++) sv_ids[sv_nids] = atoi(tok[4 + sv_nids]);
        for (tries = 0; tries < 3; tries++) if (!solve_to((int)cval(tok[1]), (int)cval(tok[2]))) break;
        if (tries == 3) fail("cannot solve the way to %s", tok[1]);
        settle(300);
    } else if (!strcmp(tok[0], "trigger") && n >= 4) {          /* walk onto a coord event; the scene may start (and warp) earlier */
        long m = cval(tok[1]);
        set_allow((int)cval(tok[2]), (int)cval(tok[3]));
        go_to((int)(m >> 8), (int)(m & 0xFF), -1, -1);
        if (g.map.group == (m >> 8) && g.map.num == (m & 0xFF) && g.x == allow_x && g.y == allow_y) {   /* standing on it: off and on again */
            int d;
            for (d = 1; d <= 4; d++) if (passable(g.x + DX[d], g.y + DY[d])) { Goal N = { 0, g.x + DX[d], g.y + DY[d], 0, 0 }; reach(&N); break; }
        }
        if (g.map.group == (m >> 8) && g.map.num == (m & 0xFF)) {
            Goal G = { 0, allow_x, allow_y, 0, 0 };
            if (reach(&G) && !(g.x == G.x && g.y == G.y) && g.map.group == (m >> 8) && g.map.num == (m & 0xFF)) {
                /* not in this region (and no scene took us away): by warp pads to a neighbour first */
                MInfo *t = info((int)(m >> 8), (int)(m & 0xFF));
                int d;
                for (d = 1; d <= 4; d++) if (comp_at(t, G.x + DX[d], G.y + DY[d]) >= 0) break;
                if (d <= 4) { go_to((int)(m >> 8), (int)(m & 0xFF), G.x + DX[d], G.y + DY[d]); reach(&G); }
            }
        }
        /* the tile stays allowed: the next route starts on it (left without pressing it again) */
        settle(300);
    } else if (!strcmp(tok[0], "walk") && n >= 3) {
        Goal G = { 0, (int)cval(tok[1]), (int)cval(tok[2]), 0, 0 };
        if (reach(&G)) fail("cannot walk to %s", tok[1]);
        settle(200);
    } else if ((!strcmp(tok[0], "talk") && n >= 2) || (!strcmp(tok[0], "use") && n >= 3)) {
        Goal G = { 1, 0, 0, 0, 0 };
        int k, tries = 0;
      again:
        if (!strcmp(tok[0], "talk")) {
            int id = (int)cval(tok[1]), i = game_obj_index(&g, (unsigned)id);
            if (i < 0 || !g.objs[i].active) fail("object %s not here", tok[1]);
            G.x = g.objs[i].x; G.y = g.objs[i].y;
        } else { G.x = (int)cval(tok[1]); G.y = (int)cval(tok[2]); }
        if (reach(&G)) {                                    /* maybe only reachable through other maps */
            MInfo *mi = info(g.map.group, g.map.num);
            int d2, grp = g.map.group, num = g.map.num, ox = G.x, oy = G.y;
            for (d2 = 1; d2 <= 4; d2++) {
                int ax = ox + DX[d2], ay = oy + DY[d2];
                if (ax < 0 || ay < 0 || ax >= mi->m.w || ay >= mi->m.h || mi->comp[ay * mi->m.w + ax] == 0xFF) continue;
                go_to(grp, num, ax, ay);
                if (!reach(&G)) break;
            }
            if (d2 > 4) fail("cannot reach %s", tok[1]);
        }
        for (k = 0; k < 4; k++) tick(0);
        tick(BTN_A); tick(0);
        {   /* a wandering NPC may have stepped away while we walked up: nothing started, so try again */
            int started = g.script.active || g.msg.state != MSG_IDLE || g.bt.active;
            settle(3000);
            if (!started && !strcmp(tok[0], "talk") && ++tries < 6) {
                int i = game_obj_index(&g, (unsigned)cval(tok[1]));
                if (i >= 0 && g.objs[i].active && (g.objs[i].x != G.x || g.objs[i].y != G.y)) goto again;
            }
        }
    } else if (!strcmp(tok[0], "heal") || !strcmp(tok[0], "counter")) {
        /* heal: talk to the nurse across the counter; counter ID: any object across a counter */
        int i, k, id = n >= 2 ? (int)cval(tok[1]) : -1;
        Goal G = { 0, 0, 0, 0, 0 };
        for (i = 0; i < g.map.nobj; i++) if (g.objs[i].active && (id >= 0 ? g.map.obj[i].local_id == id : game_obj_gfx(&g, i) == 64)) break;
        if (i == g.map.nobj) fail("no %s here", tok[0]);
        G.x = g.objs[i].x; G.y = g.objs[i].y + 2;
        if (travel(&G, 20000)) fail("cannot reach the counter%s", "");
        for (k = 0; k < 8 && g.facing != 2; k++) tick(KEY[2]);
        settle(10);
        tick(0); tick(BTN_A);
        if (verbose) fprintf(stderr, "  counter: at %d,%d facing %d script %d obj %d\n", g.x, g.y, g.facing, g.script.active, i);
        tick(0);
        if (!strcmp(tok[0], "heal")) push_answer(-1);
        settle(3000);
        if (!strcmp(tok[0], "heal")) for (k = 0; k < g.save.nparty; k++) if (!g.save.party[k].is_egg && g.save.party[k].hp != g.save.party[k].maxhp) fail("party not healed%s", "");
    } else if (!strcmp(tok[0], "trashcans")) {
        /* Vermilion gym: the switches are random; read them like a player who has seen the solution */
        static const int cx[15] = { 1, 3, 5, 7, 9, 1, 3, 5, 7, 9, 1, 3, 5, 7, 9 }, cy[15] = { 10, 10, 10, 10, 10, 12, 12, 12, 12, 12, 14, 14, 14, 14, 14 };
        int k;
        for (k = 0; k < 2; k++) {
            unsigned id = g.save.vars[k];
            char a[8], b2[8]; char ln2[64];
            if (id < 1 || id > 15) fail("trash can switch %s out of range", k ? "2" : "1");
            snprintf(a, sizeof a, "%d", cx[id - 1]); snprintf(b2, sizeof b2, "%d", cy[id - 1]);
            snprintf(ln2, sizeof ln2, "use %s %s", a, b2);
            run_line(ln2);
        }
        if (!flag_get(&g, 0x264)) fail("trash can puzzle not solved%s", "");
    } else if (!strcmp(tok[0], "step") && n >= 2) {
        int d = dir_of(tok[1]), cnt = n >= 3 ? atoi(tok[2]) : 1, k;
        for (k = 0; k < cnt; k++) {
            int ox = g.x, oy = g.y, t;
            for (t = 0; t < 40 && !g.moving && !g.jumping && g.x == ox && g.y == oy && !g.script.active && !g.bt.active; t++) tick(KEY[d]);
            for (t = 0; t < 64 && (g.moving || g.jumping); t++) tick(0);
            settle(50);
        }
        settle(200);
    } else if (!strcmp(tok[0], "stepto") && n >= 4) {          /* stepto DIR X Y: one step (slides included) that must end at X,Y;
                                                                   repeated when a battle or a message swallowed it */
        int d = dir_of(tok[1]), x = atoi(tok[2]), y = atoi(tok[3]), tries, t;
        for (tries = 0; tries < 4 && (!tries || !(g.x == x && g.y == y)); tries++) {   /* at least one step: it may lead back here */
            int ox = g.x, oy = g.y;
            for (t = 0; t < 40 && !g.moving && !g.jumping && g.x == ox && g.y == oy && !g.script.active && !g.bt.active; t++) tick(KEY[d]);
            for (t = 0; t < 64 && (g.moving || g.jumping); t++) tick(0);
            settle(300);
        }
        if (!(g.x == x && g.y == y)) { char why[96]; snprintf(why, sizeof why, "stepto: at %d,%d, not %d,%d", g.x, g.y, x, y); fail("%s", why); }
    } else if (!strcmp(tok[0], "press")) {
        int i;
        for (i = 1; i < n; i++) { tick(0); tick(key_of(tok[i])); tick(0); int k; for (k = 0; k < 10; k++) tick(0); }
    } else if (!strcmp(tok[0], "boulder") && n >= 4) {         /* boulder ID X Y: push it there with STRENGTH */
        int oi = game_obj_index(&g, (unsigned)atoi(tok[1])), tries, d;
        MInfo *mi = info(g.map.group, g.map.num);
        if (oi >= 0 && mi) for (d = 1; d <= 4; d++) {           /* first get next to it (maybe through other floors) */
            int ax = g.objs[oi].x + DX[d], ay = g.objs[oi].y + DY[d], c = comp_at(mi, ax, ay);
            if (c < 0 || mi->comp[ay * mi->m.w + ax] == 0xFF) continue;
            if (NODE(g.map.group, g.map.num, c) != cur_node() && next_node(g.map.group, g.map.num, c) < 0) continue;
            go_to(g.map.group, g.map.num, ax, ay);
            break;
        }
        for (tries = 0; tries < 5; tries++) if (!push_boulder(oi, (int)cval(tok[2]), (int)cval(tok[3]))) break;
        if (tries == 5) fail("cannot push boulder %s", tok[1]);
        settle(300);
    } else if (!strcmp(tok[0], "dive") || !strcmp(tok[0], "emerge")) {   /* dive [X Y]: surf there, A, yes; emerge: B, yes */
        int up = tok[0][0] == 'e', gg = g.map.group, gn = g.map.num, t;
        if (!up && n >= 3) { Goal G = { 0, (int)cval(tok[1]), (int)cval(tok[2]), 0, 0 }; if (reach(&G)) fail("cannot surf to %s", tok[1]); settle(50); }
        push_answer(-1);
        for (t = 0; t < 4 && !g.script.active; t++) { tick(up ? BTN_B : BTN_A); tick(0); }
        if (!g.script.active) fail("%s", up ? "cannot emerge here" : "cannot dive here");
        for (t = 0; t < 2000 && (g.script.active || g.fade) && g.map.group == gg && g.map.num == gn; t++) if (!autopilot()) tick(0);
        settle(200);
        if (g.map.group == gg && g.map.num == gn) fail("%s", up ? "did not emerge" : "did not dive");
    } else if (!strcmp(tok[0], "answer")) {
        int i;
        for (i = 1; i < n; i++) push_answer( !strcmp(tok[i], "yes") ? -1 : !strcmp(tok[i], "no") ? -2 : atoi(tok[i]));
    } else if (!strcmp(tok[0], "wait") && n >= 2) {
        long k, m = atol(tok[1]);
        for (k = 0; k < m; k++) if (!autopilot()) tick(0);
    } else if (!strcmp(tok[0], "until") && n >= 2) {
        long f = cval(tok[1]), m = n >= 3 ? atol(tok[2]) : 20000, k;
        for (k = 0; k < m && !flag_get(&g, (unsigned)f); k++) if (!autopilot()) tick(k & 1 ? BTN_A : 0);
        if (!flag_get(&g, (unsigned)f)) fail("flag %s never set", tok[1]);
    } else if (!strcmp(tok[0], "expect") && n >= 3) {
        if (!strcmp(tok[1], "flag") && !flag_get(&g, (unsigned)cval(tok[2]))) fail("flag %s not set", tok[2]);
        if (!strcmp(tok[1], "noflag") && flag_get(&g, (unsigned)cval(tok[2]))) fail("flag %s is set", tok[2]);
        if (!strcmp(tok[1], "map")) { long m = cval(tok[2]); if (g.map.group != (m >> 8) || g.map.num != (m & 0xFF)) fail("not on map %s", tok[2]); }
        if (!strcmp(tok[1], "var") && n >= 4) { long v = cval(tok[2]); if (v < 0x4000 || g.save.vars[(v - 0x4000) & 0xFF] != cval(tok[3])) { char t[64]; snprintf(t, sizeof t, "%s = %u", tok[2], v >= 0x4000 ? g.save.vars[(v - 0x4000) & 0xFF] : 0); fail("var %s, expected other value", t); } }
        if (!strcmp(tok[1], "party") && g.save.nparty < atoi(tok[2])) fail("party smaller than %s", tok[2]);
        if (!strcmp(tok[1], "noitem") && bag_count(&g, (unsigned)cval(tok[2])) > 0) fail("item %s still in the bag", tok[2]);
        if (!strcmp(tok[1], "item") && bag_count(&g, (unsigned)cval(tok[2])) < (n >= 4 ? atoi(tok[3]) : 1)) fail("item %s missing", tok[2]);
    } else if (!strcmp(tok[0], "wild") && n >= 2) { wild_catch = !strcmp(tok[1], "catch"); wild_run = wild_catch || !strcmp(tok[1], "run"); }
    else if (!strcmp(tok[0], "cheat") && n >= 2) {
        int k;
        if (!strcmp(tok[1], "heal")) heal_party();
        else if (!strcmp(tok[1], "autoheal") && n >= 3) autoheal = !strcmp(tok[2], "on");
        else if (!strcmp(tok[1], "level") && n >= 3) {
            for (k = 0; k < g.save.nparty; k++) {
                Mon *m = &g.save.party[k]; SpeciesData sd;
                if (m->is_egg || species_data(g.world, m->species, &sd)) continue;
                if (m->level < atoi(tok[2])) { m->level = (uint8_t)atoi(tok[2]); m->exp = exp_for_level(g.world, sd.growth, m->level); mon_calc_stats(g.world, m); m->hp = m->maxhp; }
                {   /* moves as if a player had levelled it up and kept the strong attacks: HMs kept, then the
                       strongest damaging moves of the learnset and the current set (one per type) */
                    static const uint16_t hm[] = { 15, 19, 57, 70, 148, 127, 249, 291 };
                    uint16_t lm[40] = { 0 }, nm[4] = { 0 };
                    int nl = learnset_moves(g.world, m->species, m->level, 0, lm, 36), j, h, f = 0;
                    for (j = 0; j < 4; j++) if (m->moves[j]) lm[nl++] = m->moves[j];
                    for (j = 0; j < 4; j++) for (h = 0; h < 8; h++) if (m->moves[j] == hm[h]) nm[f++] = m->moves[j];
                    while (f < 4) {
                        int bi = -1, bsc = 0, q;
                        for (j = 0; j < nl; j++) {
                            MoveData md; int dup = 0, sc;
                            if (!lm[j] || move_data(g.world, lm[j], &md) || !md.power || md.power >= 200) continue;
                            for (q = 0; q < f; q++) { MoveData m2; dup |= nm[q] == lm[j] || (!move_data(g.world, nm[q], &m2) && m2.power && m2.type == md.type); }
                            if (dup) continue;
                            sc = md.power * (md.accuracy ? md.accuracy : 100) * (md.type == sd.types[0] || md.type == sd.types[1] ? 3 : 2);
                            if (sc > bsc) { bsc = sc; bi = j; }
                        }
                        if (bi < 0) break;
                        nm[f++] = lm[bi];
                    }
                    for (j = nl - 1; j >= 0 && f < 4; j--) { int dup = 0, q; for (q = 0; q < f; q++) dup |= nm[q] == lm[j]; if (!dup) nm[f++] = lm[j]; }
                    for (j = 0; j < 4; j++) { MoveData md; m->moves[j] = nm[j]; m->pp[j] = nm[j] && !move_data(g.world, nm[j], &md) ? md.pp : 0; }
                }
            }
        }
        else if (!strcmp(tok[1], "warp") && n >= 5) { long m = cval(tok[2]); game_warp(&g, (int)(m >> 8), (int)(m & 0xFF), -1, (int)cval(tok[3]), (int)cval(tok[4])); settle(300); }   /* stands in for ESCAPE ROPE / FLY */
        else if (!strcmp(tok[1], "dex") && n >= 3) { int sp; for (sp = 1; sp <= atoi(tok[2]) && sp < 56 * 8; sp++) { g.save.seen[sp / 8] |= (uint8_t)(1 << (sp % 8)); g.save.caught[sp / 8] |= (uint8_t)(1 << (sp % 8)); } }   /* species 1..N seen + caught */
        else if (!strcmp(tok[1], "give") && n >= 4) game_give_mon(&g, (unsigned)cval(tok[2]), atoi(tok[3]));
        else if (!strcmp(tok[1], "item") && n >= 4) bag_add(&g, (unsigned)cval(tok[2]), atoi(tok[3]));
        else if (!strcmp(tok[1], "flag") && n >= 3) flag_set(&g, (unsigned)cval(tok[2]), 1);
        else if (!strcmp(tok[1], "money") && n >= 3) g.save.money = (unsigned)atoi(tok[2]);
        else if (!strcmp(tok[1], "move") && n >= 5) { int s = atoi(tok[2]), j = atoi(tok[3]); MoveData md; unsigned mv = (unsigned)cval(tok[4]);
            if (s < g.save.nparty && j < 4 && !move_data(g.world, mv, &md)) { g.save.party[s].moves[j] = (uint16_t)mv; g.save.party[s].pp[j] = md.pp; } }
    } else if ((!strcmp(tok[0], "save") || !strcmp(tok[0], "load")) && n >= 2) {
        /* save/load @NN: build/story/<STORY_PFX>NN.esav (run_all.sh sets it; unset: "rs" on Hoenn, "" on Kanto) */
        char path[256];
        if (tok[1][0] == '@') { const char *p = getenv("STORY_PFX"); snprintf(path, sizeof path, "build/story/%s%s.esav", p ? p : hoenn ? "rs" : "", tok[1] + 1); }
        else snprintf(path, sizeof path, "%s", tok[1]);
        if (tok[0][0] == 's') { if (save_write(&g, path)) fail("cannot save %s", path); }
        else { if (save_read(&g, path)) fail("cannot load %s", path); settle(100); }
    }
    else if (!strcmp(tok[0], "shot") && n >= 2) shot(tok[1]);
    else if (!strcmp(tok[0], "info")) {
        int i;
        printf("  map %s %d,%d (%dx%d) facing %d elev %d avatar %d dive %d.%d emerge %d.%d  money %u\n", map_name(g.map.group, g.map.num), g.x, g.y, g.map.w, g.map.h, g.facing, g.elev, g.save.avatar, g.map.dive_group, g.map.dive_num, g.map.emerge_group, g.map.emerge_num, g.save.money);
        for (i = 0; i < g.save.nparty; i++) printf("    party %d: species %d lv %d hp %d/%d moves %d %d %d %d\n", i, g.save.party[i].species, g.save.party[i].level, g.save.party[i].hp, g.save.party[i].maxhp,
                                                   g.save.party[i].moves[0], g.save.party[i].moves[1], g.save.party[i].moves[2], g.save.party[i].moves[3]);
        for (i = 0; i < g.map.nobj; i++) if (g.objs[i].active && !g.objs[i].hidden) printf("    obj id %d gfx %d at %d,%d flag %d\n", g.map.obj[i].local_id, g.map.obj[i].gfx, g.objs[i].x, g.objs[i].y, g.map.obj[i].flag);
        for (i = 0; i < g.map.nwarp; i++) printf("    warp %d,%d -> %s\n", g.map.warp[i].x, g.map.warp[i].y, map_name(g.map.warp[i].group, g.map.warp[i].num));
        for (i = 0; i < g.map.ncoord; i++) printf("    coord %d,%d var %#x=%d\n", g.map.coord[i].x, g.map.coord[i].y, g.map.coord[i].var, g.map.coord[i].value);
        for (i = 0; i < g.map.nbg; i++) printf("    bg %d,%d kind %d\n", g.map.bg[i].x, g.map.bg[i].y, g.map.bg[i].kind);
    }
    else if (!strcmp(tok[0], "pass") && n >= 3) { int x = atoi(tok[1]), y = atoi(tok[2]); printf("  pass %d,%d: static %d live %d avoided %d beh %#x ledge %d slide %d\n", x, y, static_pass(&g.map, x, y, caps()), passable(x, y), avoided(&g.map, x, y), beh(&g.map, x, y), ledge_of(beh(&g.map, x, y)), slide_tile(beh(&g.map, x, y))); }
    else if (!strcmp(tok[0], "beh") && n >= 3) printf("  behaviour at %s,%s: %#x block %#x\n", tok[1], tok[2], game_behavior_at(&g, atoi(tok[1]), atoi(tok[2])), map_block(&g.map, atoi(tok[1]), atoi(tok[2])));
    else if (!strcmp(tok[0], "route") && n >= 2) {
        long m = cval(tok[1]);
        int c, chain[256], k = 0, tg = (int)(m >> 8), tn = (int)(m & 0xFF), found = -1, i;
        if (verbose) {
            MInfo *mi = info(g.map.group, g.map.num);
            for (i = 0; i < mi->m.nwarp; i++) { int out[4], nl = land_nodes(mi, i, out), q; printf("    warp %d,%d ->", mi->m.warp[i].x, mi->m.warp[i].y); for (q = 0; q < nl; q++) printf(" %s#%d", map_name(out[q] / 256 / MAXN, out[q] / 256 % MAXN), out[q] % 256); printf("\n"); }
        }
        next_node(tg, tn, -1);
        for (i = 0; i < gtail; i++) { int nd = gq[i]; if (nd / 256 == tg * MAXN + tn) { found = nd; break; } }
        if (found < 0) printf("  no route\n");
        for (c = found; c >= 0 && k < 256; c = gprv[c]) chain[k++] = c;
        while (k-- > 0) printf("  -> %s#%d\n", map_name(chain[k] / 256 / MAXN, chain[k] / 256 % MAXN), chain[k] % 256);
        { MInfo *mi = info(g.map.group, g.map.num); int x, y, d2;
          if (verbose) for (y = 0; y < mi->m.h; y++) for (x = 0; x < mi->m.w; x++) for (d2 = 1; d2 <= 4; d2++) {
              int lx = x + DX[d2], ly = y + DY[d2], sx, sy;
              if (mi->comp[y * mi->m.w + x] == 0xFF || lx < 0 || ly < 0 || lx >= mi->m.w || ly >= mi->m.h || !slide_tile(beh(&mi->m, lx, ly))) continue;
              st_m = &mi->m; st_cp = caps_now;
              if (slide(x, y, d2, st_beh, st_pass, &sx, &sy)) printf("    slide %d,%d dir %d -> %d,%d (region %d -> %d)\n", x, y, d2, sx, sy, mi->comp[y * mi->m.w + x],
                  sx >= 0 && sy >= 0 && sx < mi->m.w && sy < mi->m.h ? mi->comp[sy * mi->m.w + sx] : -1);
          } }
    }
    else if (!strcmp(tok[0], "reach")) {      /* debug: tiles the live planner reaches */
        Goal G = { 0, -100, -100, 0, 0 }; int found, fd, dist, x, y;
        plan(&G, &found, &fd, &dist);
        for (y = 0; y < g.map.h; y++) { for (x = 0; x < g.map.w; x++) putchar(x == g.x && y == g.y ? '@' : seen_tile(x, y) ? '+' : passable(x, y) ? '.' : slide_tile(game_behavior_at(&g, x, y)) ? 's' : '#'); putchar('\n'); }
    }
    else if (!strcmp(tok[0], "regions")) {
        MInfo *mi = info(g.map.group, g.map.num);
        int x, y;
        for (y = 0; y < mi->m.h; y++) {
            for (x = 0; x < mi->m.w; x++) {
                int c = mi->comp[y * mi->m.w + x];
                unsigned b = beh(&mi->m, x, y);
                putchar(x == g.x && y == g.y ? '@' : spin_of(b) ? "?SNWE"[spin_of(b)] : walk_of(b) ? "?snwe"[walk_of(b)] : b == 0x58 ? '*' : b == 0x23 ? '=' : ledge_of(b) ? "?v^<>"[ledge_of(b)] : c == 255 ? (water(b) ? '~' : '#') : "0123456789abcdefghijklmnopqrstuvwxyz"[c % 36]);
            }
            putchar('\n');
        }
    }
    else if (!strcmp(tok[0], "avoid") && n >= 3 && navoid < 16) {
        long m = cval(tok[1]);
        avoids[navoid].grp = (int)(m >> 8); avoids[navoid].num = (int)(m & 0xFF); avoids[navoid].var = (unsigned)cval(tok[2]); navoid++;
        caps_now = -1;                                        /* relabel */
    }
    else if (!strcmp(tok[0], "unavoid") && n >= 2) {
        long m = cval(tok[1]); int i, k = 0;
        for (i = 0; i < navoid; i++) if (avoids[i].grp != (int)(m >> 8) || avoids[i].num != (int)(m & 0xFF)) avoids[k++] = avoids[i];
        navoid = k; caps_now = -1;
    }
    else if (!strcmp(tok[0], "echo")) { int i; printf("  "); for (i = 1; i < n; i++) printf("%s ", tok[i]); printf("\n"); }
    else fail("unknown command %s", tok[0]);
}

int main(int argc, char **argv)
{
    Rom rom; const char *err;
    const char *steps = NULL, *load = NULL, *pack_dir = NULL;
    FILE *f;
    char ln[512];
    int i;
    for (i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "--load") && i + 1 < argc) load = argv[++i];
        else if (!strcmp(argv[i], "--pack") && i + 1 < argc) pack_dir = argv[++i];
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc) shot_dir = argv[++i];
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!strcmp(argv[i], "-vv")) verbose = 2;
        else if (!strcmp(argv[i], "-b")) bt_log = 1;
    }
    if (argc < 4) { fprintf(stderr, "usage: storybot PACK|ROM MAP STEPFILE [--pack PACK] [--load save] [--shots dir] [-v]\n"); return 2; }
    if (tool_world(&W, &rom, pack_dir ? pack_dir : argv[1], argv[2], &err)) { fprintf(stderr, "%s\n", err); return 2; }
    steps = argv[3];
    if (rom_family(W.rom) == FAM_RS) load_consts("src/rsconst.h");   /* Ruby/Sapphire: flags, vars, map ids by name */
    else if (rom_family(W.rom) == FAM_E) load_consts("src/econst.h");
    else { load_consts("src/frconst.h"); load_consts("src/mapids.h"); }
    hoenn = rom_family(W.rom) != FAM_FRLG;
    srand(1);
    { const char *sm = getenv("SB_MAP"); int mg = 4, mn = 1; if (sm) { long v = cval(sm); mg = (int)(v >> 8); mn = (int)(v & 0xFF); } if (game_init(&g, &W, mg, mn, 6, 6, &err)) return 2; }
    mod_bind_game(&g);
    if (load) { if (save_read(&g, load)) { fprintf(stderr, "cannot load %s\n", load); return 2; } }
    else if (!getenv("SB_MAP")) { game_new(&g); g.ui.mode = UI_NONE; }
    f = fopen(steps, "r");
    if (!f) { fprintf(stderr, "cannot open %s\n", steps); return 2; }
    while (fgets(ln, sizeof ln, f)) { line_no++; run_line(ln); }
    fclose(f);
    printf("OK %s: %ld frames (%.1f min game time), map %s %d,%d\n", steps, frames, frames / 3600.0, map_name(g.map.group, g.map.num), g.x, g.y);
    return 0;
}
