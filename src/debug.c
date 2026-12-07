/* Developer tools in the game: an info panel with a collision/event view of the field (F3), a menu
 * (F4: warp to any map, walk through walls, no wild battles, heal, give Pokémon/items/money, flags and
 * variables) and fast forward (Tab, in main.c). Keyboard only, no SDL here: main.c passes the keys. */
#include "debug.h"
#include "dbgfont.h"
#include "gen3text.h"
#include "mon.h"
#include "pack.h"
#include "view.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static const char *const behavior_names[512] = {
#include "behavior_names.inc"
};

typedef struct { const char *id; int group, num; } DbgMap;

enum { M_MAIN, M_WARP, M_PROMPT };
enum { A_WARP, A_NOCLIP, A_NOWILD, A_HEAL, A_MON, A_LEVEL, A_SPECIES, A_MOVE, A_ITEM, A_TAKE, A_MONEY, A_FLAG, A_VAR, A_COUNT };

static struct {
    int open, menu, cur, scroll;
    DbgMap *maps; int nmaps;
    char filter[48];
    int action, step;                    /* prompts: action, which of its numbers */
    long nums[3];
    char input[32];
    char note[96];
} D;

int debug_menu_open(void) { return D.open; }

static int map_cmp(const void *a, const void *b) { return strcmp(((const DbgMap *)a)->id, ((const DbgMap *)b)->id); }

static void list_maps(const Game *g)
{
    int gr, n;
    if (D.maps || !g->world->pack) return;
    D.maps = calloc(2048, sizeof *D.maps);
    for (gr = 0; D.maps && gr < 64; gr++)
        for (n = 0; n < 256 && D.nmaps < 2048; n++) {
            const char *id = pack_map_id(g->world->pack, gr, n);
            if (id) { D.maps[D.nmaps].id = id; D.maps[D.nmaps].group = gr; D.maps[D.nmaps].num = n; D.nmaps++; }
        }
    if (D.maps) qsort(D.maps, (size_t)D.nmaps, sizeof *D.maps, map_cmp);
}

static int matches(const char *id)
{
    size_t n = strlen(D.filter), i;
    if (!n) return 1;
    for (; *id; id++) {
        for (i = 0; i < n && id[i] && toupper((unsigned char)id[i]) == toupper((unsigned char)D.filter[i]); i++) ;
        if (i == n) return 1;
    }
    return 0;
}

static int filtered(int *out, int max)
{
    int i, n = 0;
    for (i = 0; i < D.nmaps && n < max; i++) if (matches(D.maps[i].id)) out[n++] = i;
    return n;
}

void debug_toggle_menu(Game *g)
{
    D.open = !D.open;
    D.menu = M_MAIN; D.cur = 0; D.note[0] = 0;
    list_maps(g);
}

static const char *prompt_of(int a, int step)
{
    switch (a) {
    case A_MON: return step ? "level" : "species id";
    case A_ITEM: case A_TAKE: return step ? "quantity" : "item id";
    case A_LEVEL: return step ? "level" : "party slot (1-6)";
    case A_SPECIES: return step ? "new species id" : "party slot (1-6)";
    case A_MOVE: return step == 0 ? "party slot (1-6)" : step == 1 ? "move slot (1-4)" : "move id (0 = none)";
    case A_MONEY: return "money (0-999999)";
    case A_FLAG: return "flag id (toggles it)";
    case A_VAR: return step ? "value" : "variable id (0x4000-)";
    default: return "";
    }
}

static int prompt_steps(int a)
{
    return a == A_MOVE ? 3 : a == A_MON || a == A_ITEM || a == A_TAKE || a == A_VAR || a == A_LEVEL || a == A_SPECIES ? 2 : 1;
}

static void run(Game *g, int a)
{
    uint8_t nm[24];
    char buf[48];
    int k, m;
    switch (a) {
    case A_NOCLIP: g->dbg_noclip = !g->dbg_noclip; snprintf(D.note, sizeof D.note, "walk through walls %s", g->dbg_noclip ? "on" : "off"); break;
    case A_NOWILD: g->dbg_no_wild = !g->dbg_no_wild; snprintf(D.note, sizeof D.note, "wild battles %s", g->dbg_no_wild ? "off" : "on"); break;
    case A_HEAL:
        for (k = 0; k < g->save.nparty; k++) {
            Mon *p = &g->save.party[k];
            p->hp = p->maxhp; p->status = 0;
            for (m = 0; m < 4; m++) p->pp[m] = (uint8_t)mon_max_pp(g->world, p, m);
        }
        snprintf(D.note, sizeof D.note, "party healed");
        break;
    case A_MONEY:
        if (D.nums[0] < 0 || D.nums[0] > 999999) { snprintf(D.note, sizeof D.note, "money is 0-999999"); break; }
        g->save.money = (uint32_t)D.nums[0]; snprintf(D.note, sizeof D.note, "money %u", (unsigned)g->save.money);
        break;
    case A_LEVEL: {
        SpeciesData sd;
        Mon *p;
        int hp_lost;
        if (D.nums[0] < 1 || D.nums[0] > g->save.nparty || D.nums[1] < 1 || D.nums[1] > 100) { snprintf(D.note, sizeof D.note, "no such slot/level"); break; }
        p = &g->save.party[D.nums[0] - 1];
        if (species_data(g->world, p->species, &sd)) break;
        hp_lost = p->maxhp - p->hp;
        p->level = (uint8_t)D.nums[1];
        p->exp = exp_for_level(g->world, sd.growth, p->level);
        mon_calc_stats(g->world, p);
        p->hp = p->maxhp - hp_lost > 0 ? p->maxhp - hp_lost : 1;
        species_name(g->world, p->species, nm); gen3_decode(nm, 12, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, "%s is level %d", buf, p->level);
        break;
    }
    case A_SPECIES: {
        Mon *p;
        uint8_t old[24];
        int hp_lost, k;
        if (D.nums[0] < 1 || D.nums[0] > g->save.nparty || D.nums[1] < 1 || D.nums[1] > 440) { snprintf(D.note, sizeof D.note, "no such slot/species"); break; }
        p = &g->save.party[D.nums[0] - 1];
        species_name(g->world, p->species, old);
        for (k = 0; k < 11 && p->nick[k] == old[k] && old[k] != 0xFF; k++) ;
        if (k == 11 || (p->nick[k] == 0xFF && old[k] == 0xFF)) p->nick[0] = 0xFF;   /* not nicknamed: takes the new name */
        hp_lost = p->maxhp - p->hp;
        p->species = (uint16_t)D.nums[1];
        mon_calc_stats(g->world, p);
        p->hp = p->maxhp - hp_lost > 0 ? p->maxhp - hp_lost : 1;
        species_name(g->world, p->species, nm); gen3_decode(nm, 12, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, "slot %ld is now %s", D.nums[0], buf);
        break;
    }
    case A_MOVE: {
        Mon *p;
        if (D.nums[0] < 1 || D.nums[0] > g->save.nparty || D.nums[1] < 1 || D.nums[1] > 4 || D.nums[2] < 0 || D.nums[2] > 354) { snprintf(D.note, sizeof D.note, "no such slot/move"); break; }
        p = &g->save.party[D.nums[0] - 1];
        p->moves[D.nums[1] - 1] = (uint16_t)D.nums[2];
        p->pp[D.nums[1] - 1] = D.nums[2] ? (uint8_t)mon_max_pp(g->world, p, (int)D.nums[1] - 1) : 0;
        move_name(g->world, (unsigned)D.nums[2], nm); gen3_decode(nm, 14, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, "move %ld: %s", D.nums[1], D.nums[2] ? buf : "-");
        break;
    }
    case A_TAKE:
        item_name(g->world, (unsigned)D.nums[0], nm); gen3_decode(nm, 16, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, D.nums[0] < 1 || D.nums[1] < 1 || bag_remove(g, (unsigned)D.nums[0], (int)D.nums[1]) ? "not that many %s" : "took %s", buf);
        break;
    case A_MON:
        if (D.nums[0] < 1 || D.nums[0] > 440 || D.nums[1] < 1 || D.nums[1] > 100) { snprintf(D.note, sizeof D.note, "no such species/level"); break; }
        if (g->save.nparty >= 6) { snprintf(D.note, sizeof D.note, "the party is full"); break; }
        game_give_mon(g, (unsigned)D.nums[0], (int)D.nums[1]);
        species_name(g->world, (unsigned)D.nums[0], nm); gen3_decode(nm, 12, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, "got %s, level %ld", buf, D.nums[1]);
        break;
    case A_ITEM:
        if (D.nums[0] < 1 || D.nums[0] > 999 || D.nums[1] < 1 || D.nums[1] > 999) { snprintf(D.note, sizeof D.note, "no such item/quantity"); break; }
        item_name(g->world, (unsigned)D.nums[0], nm); gen3_decode(nm, 16, buf, sizeof buf);
        snprintf(D.note, sizeof D.note, bag_add(g, (unsigned)D.nums[0], (int)D.nums[1]) ? "no room for %s" : "got %s", buf);
        break;
    case A_FLAG:
        if (D.nums[0] < 0 || D.nums[0] > 0xFFF) { snprintf(D.note, sizeof D.note, "no such flag"); break; }
        flag_set(g, (unsigned)D.nums[0], !flag_get(g, (unsigned)D.nums[0]));
        snprintf(D.note, sizeof D.note, "flag 0x%03lX = %d", D.nums[0], flag_get(g, (unsigned)D.nums[0]));
        break;
    case A_VAR:
        if (D.nums[0] < 0x4000 || D.nums[0] > 0x40FF) { snprintf(D.note, sizeof D.note, "variables are 0x4000-0x40FF"); break; }
        var_set(g, (unsigned)D.nums[0], (unsigned)D.nums[1]);
        snprintf(D.note, sizeof D.note, "var 0x%04lX = %u", D.nums[0], var_value(g, (unsigned)D.nums[0]));
        break;
    }
}

void debug_key(Game *g, int key)
{
    if (!D.open) return;
    if (D.menu == M_MAIN) {
        if (key == DK_UP) D.cur = (D.cur + A_COUNT - 1) % A_COUNT;
        else if (key == DK_DOWN) D.cur = (D.cur + 1) % A_COUNT;
        else if (key == DK_ESC || key == DK_BACK) D.open = 0;
        else if (key == DK_ENTER) {
            D.note[0] = 0;
            if (D.cur == A_WARP) { D.menu = M_WARP; D.scroll = 0; D.filter[0] = 0; D.step = 0; }
            else if (D.cur != A_NOCLIP && D.cur != A_NOWILD && D.cur != A_HEAL) {
                D.menu = M_PROMPT; D.action = D.cur; D.step = 0; D.input[0] = 0;
            } else run(g, D.cur);
        }
    } else if (D.menu == M_WARP) {
        int idx[2048], n = filtered(idx, 2048);
        if (key == DK_ESC) D.menu = M_MAIN;
        else if (key == DK_BACK) { size_t l = strlen(D.filter); if (l) D.filter[l - 1] = 0; else D.menu = M_MAIN; D.step = 0; }
        else if (key == DK_UP && D.step > 0) D.step--;
        else if (key == DK_DOWN && D.step < n - 1) D.step++;
        else if (key == DK_ENTER && n) {
            const DbgMap *m = &D.maps[idx[D.step < n ? D.step : 0]];
            if (g->bt.active || g->script.active) snprintf(D.note, sizeof D.note, "not during a battle or a script");
            else { game_warp(g, m->group, m->num, 0, -1, -1); D.open = 0; }
        }
    } else {
        if (key == DK_ESC) D.menu = M_MAIN;
        else if (key == DK_BACK) { size_t l = strlen(D.input); if (l) D.input[l - 1] = 0; }
        else if (key == DK_ENTER) {
            char *end;
            long v = strtol(D.input, &end, 0);
            if (!D.input[0] || *end) { snprintf(D.note, sizeof D.note, "a number, please (0x.. for hex)"); return; }
            D.nums[D.step++] = v; D.input[0] = 0; D.note[0] = 0;
            if (D.step >= prompt_steps(D.action)) { run(g, D.action); D.menu = M_MAIN; }
        }
    }
}

void debug_text(Game *g, const char *s)
{
    (void)g;
    if (!D.open) return;
    if (D.menu == M_WARP && strlen(D.filter) + strlen(s) < sizeof D.filter - 1) { strcat(D.filter, s); D.step = 0; }
    if (D.menu == M_PROMPT && strlen(D.input) + strlen(s) < sizeof D.input - 1) strcat(D.input, s);
}

/* ---- the field view: collision, elevation and events over the map (game resolution) ---------------- */
void debug_draw_field(const Game *g, uint32_t *fb, int camx, int camy)
{
    Surf s;
    int bx, by, i;
    s.px = fb; s.w = view_w; s.h = view_h; s.stride = fb_stride;
    for (by = camy >> 4; by <= (camy + view_h) >> 4; by++)
        for (bx = camx >> 4; bx <= (camx + view_w) >> 4; bx++) {
            uint16_t b = map_block(&g->map, bx, by);
            int x = bx * 16 - camx, y = by * 16 - camy;
            char t[4];
            if (b == 0xFFFF) continue;
            if ((b >> 10) & 3) dbg_blend(&s, x, y, 16, 16, RGB(230, 30, 30), 110);
            else if ((b >> 12) != (unsigned)g->elev && (b >> 12) && g->elev) dbg_blend(&s, x, y, 16, 16, RGB(250, 200, 40), 70);
            snprintf(t, sizeof t, "%X", b >> 12);
            dbg_text(&s, x + 6, y + 5, 1, (b >> 12) == (unsigned)g->elev ? RGB(255, 255, 255) : RGB(255, 230, 120), t);
        }
    for (i = 0; i < g->map.nwarp; i++) dbg_frame(&s, g->map.warp[i].x * 16 - camx, g->map.warp[i].y * 16 - camy, 16, 16, RGB(255, 80, 220));
    for (i = 0; i < g->map.nbg; i++) dbg_frame(&s, g->map.bg[i].x * 16 - camx, g->map.bg[i].y * 16 - camy, 16, 16, RGB(255, 220, 60));
    for (i = 0; i < g->map.ncoord; i++) {
        int x = g->map.coord[i].x * 16 - camx, y = g->map.coord[i].y * 16 - camy;
        dbg_frame(&s, x + 1, y + 1, 14, 14, var_value((Game *)g, g->map.coord[i].var) == g->map.coord[i].value ? RGB(90, 230, 110) : RGB(60, 110, 70));
    }
    for (i = 0; i < g->map.nobj; i++)
        if (g->objs[i].active && !g->objs[i].hidden) dbg_frame(&s, g->objs[i].x * 16 - camx, g->objs[i].y * 16 - camy, 16, 16, RGB(80, 220, 255));
}

/* ---- the panel and the menu (window resolution) ------------------------------------------------------ */
static const char *facing_name(int f) { return f == DIR_NORTH ? "N" : f == DIR_SOUTH ? "S" : f == DIR_WEST ? "W" : f == DIR_EAST ? "E" : "-"; }

static void tile_line(const Game *g, Surf *s, int x, int y, int sc, const char *label, int tx, int ty)
{
    uint16_t b = map_block(&g->map, tx, ty);
    const char *bn;
    if (b == 0xFFFF) { dbg_textf(s, x, y, sc, RGB(200, 200, 200), "%s %d,%d  outside", label, tx, ty); return; }
    bn = behavior_names[map_attr(&g->map, b & 0x3FF) & 0x1FF];
    dbg_textf(s, x, y, sc, RGB(200, 200, 200), "%s %d,%d  mt %03X  coll %d  elev %X  %s", label, tx, ty, b & 0x3FF, (b >> 10) & 3, b >> 12, bn ? bn : "?");
}

void debug_draw(const Game *g, uint32_t *buf, int w, int h, int fps, int fast)
{
    Surf s;
    int sc = w >= 1200 ? 2 : 1, lh = DBG_CH * sc + 2, x = 8, y = 8, i;
    static const int dx[5] = { 0, 0, 0, -1, 1 }, dy[5] = { 0, 1, -1, 0, 0 };
    s.px = buf; s.w = w; s.h = h; s.stride = w;
    if (g->dbg_view) {
        const char *id = g->world->pack ? pack_map_id(g->world->pack, g->map.group, g->map.num) : NULL;
        dbg_blend(&s, 0, 0, 72 * DBG_CW * sc + 16, lh * 6 + 12, RGB(0, 0, 0), 170);
        dbg_textf(&s, x, y, sc, RGB(255, 255, 255), "%s  (%d.%d)  %dx%d", id ? id : "?", g->map.group, g->map.num, g->map.w, g->map.h); y += lh;
        dbg_textf(&s, x, y, sc, RGB(255, 255, 255), "x %d  y %d  elev %d  facing %s  avatar %d", g->x, g->y, g->elev, facing_name(g->facing), g->save.avatar); y += lh;
        tile_line(g, &s, x, y, sc, "here ", g->x, g->y); y += lh;
        tile_line(g, &s, x, y, sc, "ahead", g->x + dx[g->facing < 5 ? g->facing : 0], g->y + dy[g->facing < 5 ? g->facing : 0]); y += lh;
        dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "script %s  battle %s  money %u  frame %lu",
                  g->script.active ? "running" : "idle", g->bt.active ? "yes" : "no", (unsigned)g->save.money, g->frame); y += lh;
        dbg_textf(&s, x, y, sc, RGB(120, 220, 255), "%d fps%s%s%s   F3 info  F4 menu  Tab fast", fps, fast ? "  FAST" : "",
                  g->dbg_noclip ? "  NOCLIP" : "", g->dbg_no_wild ? "  NO WILD" : "");
    } else if (fast || g->dbg_noclip || g->dbg_no_wild)
        dbg_text_shadow(&s, 8, 8, sc, RGB(120, 220, 255), fast ? ">> FAST" : g->dbg_noclip ? "NOCLIP" : "NO WILD");
    if (!D.open) return;
    {
        static const char *const names[A_COUNT] = { "Warp to map...", "Walk through walls", "Wild battles", "Heal party",
                                                     "Give Pokemon...", "Set level...", "Change species...", "Set move...", "Give item...", "Take item...", "Set money...", "Toggle flag...", "Set variable..." };
        int bw = 46 * DBG_CW * sc + 24, bh = h - 40, bx = (w - bw) / 2, by = 20, rows;
        if (bh > 24 * lh) bh = 24 * lh;
        dbg_blend(&s, bx, by, bw, bh, RGB(10, 12, 20), 225);
        dbg_frame(&s, bx, by, bw, bh, RGB(80, 150, 255));
        x = bx + 12; y = by + 10;
        if (D.menu == M_MAIN) {
            dbg_text(&s, x, y, sc, RGB(120, 220, 255), "DEBUG  (arrows, Enter, Esc)"); y += lh * 2;
            for (i = 0; i < A_COUNT; i++) {
                char line[80];
                snprintf(line, sizeof line, "%s%s", names[i],
                         i == A_NOCLIP ? (g->dbg_noclip ? ": on" : ": off") : i == A_NOWILD ? (g->dbg_no_wild ? ": off" : ": on") : "");
                if (i == D.cur) dbg_fill(&s, bx + 4, y - 2, bw - 8, lh, RGB(50, 90, 170));
                dbg_text(&s, x, y, sc, RGB(255, 255, 255), line);
                y += lh;
            }
        } else if (D.menu == M_WARP) {
            int idx[2048], n = filtered(idx, 2048), first;
            dbg_textf(&s, x, y, sc, RGB(120, 220, 255), "warp to: %s_", D.filter); y += lh * 2;
            rows = (by + bh - y - lh) / lh;
            first = D.step - rows / 2; if (first > n - rows) first = n - rows; if (first < 0) first = 0;
            for (i = first; i < n && i < first + rows; i++) {
                if (i == D.step) dbg_fill(&s, bx + 4, y - 2, bw - 8, lh, RGB(50, 90, 170));
                dbg_textf(&s, x, y, sc, RGB(255, 255, 255), "%s", D.maps[idx[i]].id);
                y += lh;
            }
            if (!n) dbg_text(&s, x, y, sc, RGB(200, 200, 200), "no map matches");
        } else {
            dbg_textf(&s, x, y, sc, RGB(120, 220, 255), "%s", names[D.action]); y += lh * 2;
            dbg_textf(&s, x, y, sc, RGB(255, 255, 255), "%s: %s_", prompt_of(D.action, D.step), D.input); y += lh;
            if (D.action == A_MON || D.action == A_ITEM || D.action == A_TAKE) {
                long v = strtol(D.input, NULL, 0);
                uint8_t nm[24]; char nbuf[48];
                if (D.step == 0 && v > 0 && v <= (D.action == A_MON ? 440 : 999)) {
                    if (D.action == A_MON) { species_name(g->world, (unsigned)v, nm); gen3_decode(nm, 12, nbuf, sizeof nbuf); }
                    else { item_name(g->world, (unsigned)v, nm); gen3_decode(nm, 16, nbuf, sizeof nbuf); }
                    dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "= %s", nbuf);
                }
            }
            if (D.action == A_MONEY) dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "now %u", (unsigned)g->save.money);
            if (D.action == A_SPECIES && D.step == 1) {
                long v = strtol(D.input, NULL, 0);
                uint8_t nm[24]; char nbuf[48];
                if (v > 0 && v <= 440) { species_name(g->world, (unsigned)v, nm); gen3_decode(nm, 12, nbuf, sizeof nbuf); dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "= %s", nbuf); }
            }
            if (D.action == A_MOVE && D.step == 1 && D.nums[0] >= 1 && D.nums[0] <= g->save.nparty) {
                int k;
                for (k = 0; k < 4; k++) {
                    uint8_t nm[24]; char nbuf[48];
                    unsigned mv = g->save.party[D.nums[0] - 1].moves[k];
                    move_name(g->world, mv, nm); gen3_decode(nm, 14, nbuf, sizeof nbuf);
                    dbg_textf(&s, x, y + k * lh, sc, RGB(200, 200, 200), "%d: %s", k + 1, mv ? nbuf : "-");
                }
            }
            if (D.action == A_MOVE && D.step == 2) {
                long v = strtol(D.input, NULL, 0);
                uint8_t nm[24]; char nbuf[48];
                if (v > 0 && v <= 354) { move_name(g->world, (unsigned)v, nm); gen3_decode(nm, 14, nbuf, sizeof nbuf); dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "= %s", nbuf); }
            }
            if ((D.action == A_LEVEL || D.action == A_SPECIES || D.action == A_MOVE) && D.step == 0) {
                int k;
                for (k = 0; k < g->save.nparty; k++) {
                    uint8_t nm[24]; char nbuf[48];
                    species_name(g->world, g->save.party[k].species, nm); gen3_decode(nm, 12, nbuf, sizeof nbuf);
                    dbg_textf(&s, x, y + k * lh, sc, RGB(200, 200, 200), "%d: %s  L%d", k + 1, nbuf, g->save.party[k].level);
                }
            }
            if (D.action == A_FLAG && D.input[0]) {
                long v = strtol(D.input, NULL, 0);
                if (v >= 0 && v <= 0xFFF) dbg_textf(&s, x, y, sc, RGB(200, 200, 200), "now %d", flag_get(g, (unsigned)v));
            }
        }
        if (D.note[0]) dbg_text(&s, x, by + bh - lh - 4, sc, RGB(255, 200, 100), D.note);
    }
}
