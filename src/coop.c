/* Co-op multiplayer on one device (see coop.h). */
#include "coop.h"
#include "view.h"
#include "gfx.h"
#include "text.h"
#include "gen3text.h"
#include "gamedata.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE 2                                  /* split line width (pixels) */
#define LINE_COLOR 0xFF181818u

static int same_map(const Game *a, const Game *b) { return a->map.group == b->map.group && a->map.num == b->map.num; }

static void bit_off(uint8_t *m, unsigned f) { f &= 0xFFF; m[f >> 3] &= (uint8_t)~(1u << (f & 7)); }

static void build_mask(Coop *c)
{
    const Game *h = c->p[0];
    int fam = rom_family(h->world->rom);
    unsigned f;
    memset(c->mask, 0xFF, sizeof c->mask);
    for (f = 0; f < 0x20; f++) bit_off(c->mask, f);           /* temporary flags (cleared on every map change) */
    bit_off(c->mask, sys_flag(h, SF_SAFARI_MODE));
    bit_off(c->mask, sys_flag(h, SF_USE_STRENGTH));
    bit_off(c->mask, sys_flag(h, SF_USE_FLASH));
    bit_off(c->mask, fam == FAM_FRLG ? 2096 : fam == FAM_RS ? 2091 : 2091 + 96);   /* FLAG_SYS_(ON_)CYCLING_ROAD */
}

const char *coop_player_save(const Coop *c, int i) { return c->save_path[i]; }

void coop_init(Coop *c, Game *host, const char *host_save)
{
    memset(c, 0, sizeof *c);
    c->n = 1; c->p[0] = host;
    snprintf(c->save_path[0], sizeof c->save_path[0], "%s", host_save ? host_save : "");
    snprintf(c->base, sizeof c->base, "%s", c->save_path[0]);
    host->coop_color = 0; host->nmates = 0;
}

int coop_slot_path(const Coop *c, int slot, char *o, size_t n)
{
    const char *h = c->base;
    size_t l = strlen(h);
    if (!l || slot < 2 || n < 16) { if (n) o[0] = 0; return -1; }
    if (l > 5 && !strcmp(h + l - 5, ".esav")) l -= 5;          /* "x.esav" -> "x.p2.esav", else "x" -> "x.p2.esav" */
    if (l > n - 16) l = n - 16;
    memcpy(o, h, l);
    snprintf(o + l, n - l, ".p%d.esav", slot);
    return 0;
}

static int slot_in_use(const Coop *c, int slot, int except)
{
    int j;
    for (j = 0; j < c->n; j++) if (j != except && c->p[j] && c->slot[j] == slot) return 1;
    return 0;
}

void coop_set_host_slot(Coop *c, int slot)
{
    c->slot[0] = slot >= 2 ? slot : 0;
    if (c->slot[0]) coop_slot_path(c, slot, c->save_path[0], sizeof c->save_path[0]);
    else snprintf(c->save_path[0], sizeof c->save_path[0], "%s", c->base);
}

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

/* the starters of the game (FireRed: Bulbasaur, Charmander, Squirtle; Hoenn: Treecko, Torchic, Mudkip) */
static void starters(const Game *g, unsigned out[3])
{
    static const unsigned fr[3] = { 1, 4, 7 }, rs[3] = { 277, 280, 283 };
    memcpy(out, rom_family(g->world->rom) == FAM_FRLG ? fr : rs, sizeof fr);
}

/* the level of a starter given now: the host's first Pokemon's (a late joiner keeps up), at least 5 */
static int starter_level(const Coop *c)
{
    const Game *h = c->p[0];
    int lv = h->save.nparty ? h->save.party[0].level : 5;
    return lv < 5 ? 5 : lv;
}

/* a new joiner's save: the host's story, an own name, the host's key items and HMs, Poke Balls once the
   story hands them out. auto_mon: a starter the others do not lead with (tools; the menus let it choose) */
static void new_joiner(Coop *c, Game *g, int i, int auto_mon)
{
    const Game *h = c->p[0];
    unsigned st[3], sp = 0;
    int k, j, de = ui_de(h);
    char name[16];
    memset(&g->save, 0, sizeof g->save);
    memcpy(g->save.flags, h->save.flags, sizeof g->save.flags);
    memcpy(g->save.vars, h->save.vars, sizeof g->save.vars);
    memcpy(g->save.rival_name, h->save.rival_name, sizeof g->save.rival_name);
    snprintf(name, sizeof name, de ? "SPIEL.%d" : "PLAYER%d", i + 1);
    gen3_encode(name, g->save.player_name, 16);
    g->save.gender = (h->save.gender + i) & 1;
    g->save.money = 3000;
    g->save.trainer_id = (uint16_t)(rand() & 0xFFFF); g->save.secret_id = (uint16_t)(rand() & 0xFFFF);
    for (k = 0; k < 14; k++) g->save.box_names[k][0] = 0xFF;
    g->save.respawn_group = h->save.respawn_group; g->save.respawn_num = h->save.respawn_num;
    g->save.respawn_x = h->save.respawn_x; g->save.respawn_y = h->save.respawn_y;
    g->save.escape_group = -1;
    g->save.clock_ofs = h->save.clock_ofs; g->save.clock_set = h->save.clock_set;
    for (k = 0; k < BAG_SLOTS; k++) {                          /* what the story gave the host for good: key items, HMs */
        unsigned it = h->save.bag[k].id;
        int pk;
        if (!it || !h->save.bag[k].qty) continue;
        pk = item_pocket(h->world, it);
        if (pk == POCKET_KEY_ITEMS || (pk == POCKET_TM_CASE && it >= 339 && it <= 346)) bag_add(g, it, h->save.bag[k].qty);
    }
    if (flag_get(h, sys_flag(h, SF_POKEDEX_GET))) bag_add(g, 4, 5);   /* POKé BALL: Oak's, after the Pokedex */
    if (!auto_mon || !h->save.nparty) return;
    starters(h, st);
    for (k = 0; k < 3 && !sp; k++) {                            /* the first starter no other player leads with */
        int taken = 0;
        for (j = 0; j < c->n; j++) if (c->p[j] && c->p[j] != g && c->p[j]->save.nparty && c->p[j]->save.party[0].species == st[k]) taken = 1;
        if (!taken) sp = st[k];
    }
    if (!sp) sp = st[i % 3];
    game_give_mon(g, sp, starter_level(c));
    bag_add(g, 13, 5);                                         /* POTION */
}

/* a free tile next to (x, y) on g's map that no player stands on, else (x, y) itself */
static void free_spot(const Coop *c, const Game *g, int x, int y, int *ox, int *oy, int except)
{
    static const int d[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } };
    int k;
    for (k = 0; k < 8; k++) {
        int nx = x + d[k][0], ny = y + d[k][1];
        if (nx < 0 || ny < 0 || nx >= g->map.w || ny >= g->map.h) continue;
        int j, taken = 0;
        if (game_tile_blocked(g, nx, ny) || game_object_at(g, nx, ny) >= 0) continue;
        for (j = 0; j < c->n; j++) if (j != except && c->p[j] && c->p[j]->map.group == g->map.group && c->p[j]->map.num == g->map.num && c->p[j]->x == nx && c->p[j]->y == ny) taken = 1;
        if (taken) continue;
        *ox = nx; *oy = ny; return;
    }
    *ox = x; *oy = y;
}

/* the player stands next to the host, on the host's map */
static void place_by_host(Coop *c, int i)
{
    Game *h = c->p[0], *g = c->p[i];
    int x, y;
    free_spot(c, h, h->x, h->y, &x, &y, i);
    g->save.avatar = h->save.avatar == 2 ? 2 : 0;               /* surfing next to a surfing host */
    game_warp(g, h->map.group, h->map.num, -1, x, y);
    g->facing = h->facing;
    g->fade = 0; g->fade_dir = 0;
}

/* an own save: own party and bag, the host's story */
static int load_joiner(Coop *c, int i, int slot)
{
    Game *g = c->p[i];
    char path[sizeof c->save_path[0]];
    int b;
    if (coop_slot_path(c, slot, path, sizeof path) || save_read(g, path)) return -1;
    for (b = 0; b < 512; b++) g->save.flags[b] = (uint8_t)((g->save.flags[b] & ~c->mask[b]) | (c->flags[b] & c->mask[b]));
    memcpy(g->save.vars + 0x10, c->vars + 0x10, sizeof c->vars - 0x10 * sizeof c->vars[0]);
    return 0;
}

static void set_slot(Coop *c, int i, int slot)
{
    c->slot[i] = slot;
    coop_slot_path(c, slot, c->save_path[i], sizeof c->save_path[i]);
}

/* the first slot nobody plays; fresh: one without a file too */
static int free_slot(const Coop *c, int i, int fresh)
{
    int s;
    char p[sizeof c->save_path[0]];
    for (s = 2; s < 2 + COOP_SLOTS; s++) {
        if (slot_in_use(c, s, i)) continue;
        if (fresh && !coop_slot_path(c, s, p, sizeof p) && file_exists(p)) continue;
        return s;
    }
    return 0;
}

/* the save menu on a new player's view: the joiners' saves nobody plays (name, badges), then a new game */
static void open_save_list(Coop *c, int i)
{
    Game *g = c->p[i];
    uint8_t txt[8][24];
    const uint8_t *tp[8];
    int s, n = 0, k;
    static SaveState st;
    for (s = 2; s < 2 + COOP_SLOTS && n < 7; s++) {
        char p[sizeof c->save_path[0]], nm[24], line[40];
        int badges = 0;
        if (slot_in_use(c, s, i) || coop_slot_path(c, s, p, sizeof p) || save_peek(p, &st)) continue;
        gen3_decode(st.player_name, sizeof st.player_name, nm, sizeof nm);
        for (k = 1; k <= 8; k++) { unsigned f = sys_flag(g, SF_BADGE01 + k - 1); if (st.flags[(f & 0xFFF) >> 3] & (1 << (f & 7))) badges++; }
        snprintf(line, sizeof line, ui_de(g) ? "%-7s %d ORDEN" : "%-7s %d BADGES", nm, badges);
        gen3_encode(line, txt[n], 24);
        c->list_slot[n++] = (uint8_t)s;
    }
    gen3_encode(ui_de(g) ? "NEUES SPIEL" : "NEW GAME", txt[n], 24);
    c->list_slot[n++] = 0;
    for (k = 0; k < n; k++) tp[k] = txt[k];
    c->list_n = n;
    menu_open_choice(g, 8, 8, tp, NULL, n, 0);
    gen3_encode(ui_de(g) ? "Mit welchem Spielstand spielst du?" : "Which save do you play with?", g->ui.note, sizeof g->ui.note);
    g->ui.note_t = 600;
    c->setup[i] = SETUP_LIST;
}

int coop_join(Coop *c, const char **err)
{
    Game *h = c->p[0], *g;
    int i = c->n, slot;
    if (c->n >= COOP_MAX) { *err = "four players at most"; return -1; }
    if (!(g = calloc(1, sizeof *g))) { *err = "out of memory"; return -1; }
    if (c->n == 1) { build_mask(c); memcpy(c->flags, h->save.flags, sizeof c->flags); memcpy(c->vars, h->save.vars, sizeof c->vars); }
    if (game_init(g, h->world, h->map.group, h->map.num, h->x, h->y, err)) { free(g); return -1; }
    c->p[i] = g; c->n++;
    c->setup[i] = SETUP_NONE; c->slot[i] = 0; c->save_path[i][0] = 0;
    if (c->menus) {                                            /* it chooses first; meanwhile a blank player by the host */
        new_joiner(c, g, i, 0);
        place_by_host(c, i);
        open_save_list(c, i);
        return i;
    }
    slot = slot_in_use(c, i + 1, i) ? free_slot(c, i, 0) : i + 1;
    set_slot(c, i, slot);
    if (load_joiner(c, i, slot)) new_joiner(c, g, i, 1);
    place_by_host(c, i);
    return i;
}

/* a new player's menus, one frame (after its game ran) */
static void setup_update(Coop *c, int i)
{
    Game *g = c->p[i];
    switch (c->setup[i]) {
    case SETUP_LIST: {
        int r, slot;
        if (g->ui.mode != UI_NONE) return;
        g->ui.note_t = 0;
        r = g->save.svars[0xD];
        slot = r >= 0 && r < c->list_n ? c->list_slot[r] : 0;
        if (slot && !slot_in_use(c, slot, i) && !load_joiner(c, i, slot)) {
            set_slot(c, i, slot);
            place_by_host(c, i);
            c->setup[i] = SETUP_NONE;
            return;
        }
        if (!(slot = free_slot(c, i, 1)) && !(slot = free_slot(c, i, 0))) slot = 2 + COOP_SLOTS - 1;
        set_slot(c, i, slot);
        new_joiner(c, g, i, 0);
        g->save.gender = 0;
        naming_open_new_game(g);
        c->setup[i] = SETUP_GENDER;
        return; }
    case SETUP_GENDER:
        if (g->ui.mode == UI_GENDER) return;
        if (g->ui.mode == UI_NAMING) { g->ui.name_next = 0; c->setup[i] = SETUP_NAME; return; }   /* its name only, not the rival's */
        c->setup[i] = SETUP_NAME;
        return;
    case SETUP_NAME:
        if (g->ui.mode != UI_NONE) return;
        c->setup[i] = SETUP_NONE;
        if (c->save_path[i][0]) save_write(g, c->save_path[i]);   /* the slot is taken */
        return;
    case SETUP_STARTER: {
        unsigned st[3];
        int r;
        if (g->ui.mode != UI_NONE) return;
        g->ui.note_t = 0;
        c->setup[i] = SETUP_NONE;
        r = g->save.svars[0xD];
        if (r < 0 || r > 2 || g->save.nparty) return;
        starters(g, st);
        game_give_mon(g, st[r], starter_level(c));
        if (g->save.nparty) g->nick_mon = &g->save.party[0];
        return; }
    }
}

static int idle(const Game *g);

/* a player without a Pokemon once the story has handed out the first one: it chooses one of the starters */
static void offer_starter(Coop *c, int i)
{
    Game *g = c->p[i];
    uint8_t nm[3][24];
    const uint8_t *tp[3];
    unsigned st[3];
    int k;
    if (c->setup[i] || g->save.nparty || !idle(g) || g->nick_mon || !flag_get(g, sys_flag(g, SF_POKEMON_GET))) return;
    starters(g, st);
    for (k = 0; k < 3; k++) { species_name(g->world, st[k], nm[k]); tp[k] = nm[k]; }
    menu_open_choice(g, 8, 8, tp, NULL, 3, 0);
    gen3_encode(ui_de(g) ? "Welches POKéMON möchtest du?" : "Which POKéMON do you want?", g->ui.note, sizeof g->ui.note);
    g->ui.note_t = 600;
    c->setup[i] = SETUP_STARTER;
}

/* items a script gave or took: the same for every other player (taken: key items only, the others keep theirs) */
static void share_items(Coop *c)
{
    int i, j, k;
    for (i = 0; i < c->n; i++) {
        Game *g = c->p[i];
        for (k = 0; k < g->ncoop_items; k++) {
            unsigned it = (unsigned)g->coop_items[k][0];
            int q = g->coop_items[k][1];
            for (j = 0; j < c->n; j++) {
                Game *o = c->p[j];
                if (j == i || c->setup[j] == SETUP_LIST || c->setup[j] == SETUP_GENDER) continue;
                if (q > 0) bag_add(o, it, q);
                else if (item_pocket(o->world, it) == POCKET_KEY_ITEMS) bag_remove(o, it, -q);
            }
        }
        g->ncoop_items = 0;
    }
}

/* still choosing its save or name: nothing to save yet, not in the world for the others */
static int in_setup(const Coop *c, int i) { return c->setup[i] == SETUP_LIST || c->setup[i] == SETUP_GENDER || c->setup[i] == SETUP_NAME; }

enum { LINK_NONE, LINK_ASK, LINK_ANSWER, LINK_BATTLE, LINK_PICK, LINK_TRADE };
static void link_abort(Coop *c);
int coop_leave(Coop *c)
{
    Game *g;
    if (c->n <= 1) return c->n;
    if (c->link == LINK_BATTLE && (c->link_a == c->n - 1 || c->link_b == c->n - 1)) link_abort(c);
    g = c->p[--c->n];
    if (c->save_path[c->n][0] && !in_setup(c, c->n)) save_write(g, c->save_path[c->n]);
    c->setup[c->n] = SETUP_NONE; c->slot[c->n] = 0; c->save_path[c->n][0] = 0;
    game_free(g); free(g);
    c->p[c->n] = NULL;
    if (c->n == 1) { c->p[0]->coop_color = 0; c->p[0]->nmates = 0; c->p[0]->cam_fixed = 0; c->merged = 0; }
    return c->n;
}

void coop_end(Coop *c) { while (c->n > 1) coop_leave(c); }

int coop_save_all(Coop *c)
{
    int i, bad = 0;
    for (i = 0; i < c->n; i++) {
        Game *g = c->p[i];
        int k = c->link != LINK_BATTLE ? -1 : i == c->link_a ? 0 : i == c->link_b ? 1 : -1;
        Mon keep[6]; int nkeep = g->save.nparty;
        if (!c->save_path[i][0] || in_setup(c, i)) continue;
        if (k >= 0) {                                   /* in a battle with another player: the team as it was before */
            memcpy(keep, g->save.party, sizeof keep);
            memcpy(g->save.party, c->link_party[k], sizeof keep); g->save.nparty = c->link_nparty[k];
        }
        bad |= save_write(g, c->save_path[i]) != 0;
        if (k >= 0) { memcpy(g->save.party, keep, sizeof keep); g->save.nparty = nkeep; }
    }
    return bad ? -1 : 0;
}

/* ---- the shared world ------------------------------------------------------------------------------- */

static void sync_story(Coop *c)
{
    int i, b, v;
    for (b = 0; b < 512; b++) {
        uint8_t base = c->flags[b], nb = base, m = c->mask[b];
        for (i = 0; i < c->n; i++) {
            uint8_t ch = (uint8_t)((c->p[i]->save.flags[b] ^ base) & m);
            nb = (uint8_t)((nb & ~ch) | (c->p[i]->save.flags[b] & ch));
        }
        c->flags[b] = nb;
        for (i = 0; i < c->n; i++) {
            Game *g = c->p[i];
            uint8_t old = g->save.flags[b], now = (uint8_t)((old & ~m) | (nb & m));
            if (old == now) continue;
            g->save.flags[b] = now;
            for (v = 0; v < 8; v++) if ((old ^ now) & (1 << v)) game_flag_changed(g, (unsigned)(b * 8 + v));
        }
    }
    for (v = 0x10; v < 0x100; v++) {                           /* VAR_TEMP_0..F stay each player's own */
        uint16_t nv = c->vars[v];
        for (i = 0; i < c->n; i++) if (c->p[i]->save.vars[v] != c->vars[v]) nv = c->p[i]->save.vars[v];
        c->vars[v] = nv;
        for (i = 0; i < c->n; i++) c->p[i]->save.vars[v] = nv;
    }
}

/* players on the same map: the people of the one running a script there (else the first) for all others
   that are not running one */
static void sync_people(Coop *c)
{
    int i, j, done[COOP_MAX] = { 0 };
    for (i = 0; i < c->n; i++) {
        int grp[COOP_MAX], ng = 0, auth = -1, k;
        if (done[i]) continue;
        for (j = i; j < c->n; j++) if (!done[j] && same_map(c->p[i], c->p[j]) && c->p[j]->map.nobj == c->p[i]->map.nobj) { grp[ng++] = j; done[j] = 1; }
        if (ng < 2) continue;
        for (k = 0; k < ng && auth < 0; k++) if (c->p[grp[k]]->script.active) auth = grp[k];
        if (auth < 0) auth = grp[0];
        for (k = 0; k < ng; k++) {
            Game *g = c->p[grp[k]];
            if (grp[k] == auth || g->script.active) continue;
            memcpy(g->objs, c->p[auth]->objs, sizeof g->objs);
        }
    }
}

static int visible_player(const Game *g) { return !g->pl.hidden && g->door_seq != 3; }

static void sync_mates(Coop *c)
{
    int i, j;
    for (i = 0; i < c->n; i++) {
        Game *g = c->p[i];
        g->coop_color = c->n > 1 ? i + 1 : 0;
        g->nmates = 0;
        for (j = 0; j < c->n; j++) {
            const Game *o = c->p[j];
            CoopMate *m;
            if (j == i || in_setup(c, j) || !same_map(g, o) || !visible_player(o) || g->nmates >= 3) continue;
            m = &g->mates[g->nmates++];
            m->x = o->x; m->y = o->y; m->facing = o->facing; m->color = j + 1;
            m->gfx = field_player_gfx(o);
            game_player_pixel(o, &m->px, &m->py, &m->walking, &m->parity);
        }
    }
}

/* ---- battles and trades between players ----------------------------------------------------------------- */


static int idle(const Game *g)
{
    return !g->script.active && g->msg.state == MSG_IDLE && g->ui.mode == UI_NONE && !g->bt.active && !g->fade && !g->fade_dir && !g->moving && !g->yesno;
}

static void say(Game *g, const char *de, const char *en, const Game *about)
{
    char t[96], nm[32];
    gen3_decode(about->save.player_name, sizeof about->save.player_name, nm, sizeof nm);
    snprintf(t, sizeof t, ui_de(g) ? de : en, nm);
    gen3_encode(t, g->ui.note, sizeof g->ui.note);
    g->ui.note_t = 240;
}

static void choice(Game *g, const char *const *de, const char *const *en, int n)
{
    uint8_t txt[4][24];
    const uint8_t *tp[4];
    int k;
    for (k = 0; k < n; k++) { gen3_encode(ui_de(g) ? de[k] : en[k], txt[k], 24); tp[k] = txt[k]; }
    menu_open_choice(g, 160, 8, tp, NULL, n, 1);
}

static void link_end(Coop *c) { c->link = LINK_NONE; c->link_t = 0; }

/* after a battle between players: both teams as they were, the games apart again */
static void link_restore(Coop *c)
{
    Game *a = c->p[c->link_a], *b = c->p[c->link_b];
    memcpy(a->save.party, c->link_party[0], sizeof c->link_party[0]); a->save.nparty = c->link_nparty[0];
    memcpy(b->save.party, c->link_party[1], sizeof c->link_party[1]); b->save.nparty = c->link_nparty[1];
    a->link_peer = b->link_peer = NULL;
}

/* a player leaves in the middle of a battle with another one: both games leave it */
static void link_abort(Coop *c)
{
    int k;
    if (c->link != LINK_BATTLE) return;
    for (k = 0; k < 2; k++) {
        Game *g = c->p[k ? c->link_b : c->link_a];
        if (g->bt.active) { g->bt.active = 0; g->bt.pvp = 0; game_msg_close(g); g->want_music = g->map_music; }
    }
    link_restore(c);
    link_end(c);
}

static void link_update(Coop *c)
{
    Game *a, *b;
    int i;
    if (c->link == LINK_NONE) {
        for (i = 0; i < c->n; i++) {
            Game *g = c->p[i];
            int j = g->coop_talk - 1;
            g->coop_talk = 0;
            if (j < 0 || j >= c->n || j == i) continue;
            if (!idle(c->p[j])) { say(g, "%s ist gerade beschäftigt.", "%s is busy right now.", c->p[j]); continue; }
            {
                static const char *const de[3] = { "KAMPF", "TAUSCH", "ZURÜCK" }, *const en[3] = { "BATTLE", "TRADE", "CANCEL" };
                choice(g, de, en, 3);
                say(g, "Was möchtest du mit %s machen?", "What do you want to do with %s?", c->p[j]);
            }
            c->link = LINK_ASK; c->link_a = i; c->link_b = j; c->link_t = 0;
            break;
        }
        return;
    }
    for (i = 0; i < c->n; i++) c->p[i]->coop_talk = 0;        /* busy: no new meeting until this one is over */
    a = c->p[c->link_a]; b = c->p[c->link_b];
    c->link_t++;
    if (c->link_a >= c->n || c->link_b >= c->n) { link_end(c); return; }
    switch (c->link) {
    case LINK_ASK:
        if (a->ui.mode != UI_NONE) return;
        c->link_kind = a->save.svars[0xD];
        a->ui.note_t = 0;
        if (c->link_kind > 1) { link_end(c); return; }
        if (!idle(b)) { say(a, "%s ist gerade beschäftigt.", "%s is busy right now.", b); link_end(c); return; }
        {
            static const char *const de[2] = { "JA", "NEIN" }, *const en[2] = { "YES", "NO" };
            choice(b, de, en, 2);
            say(b, c->link_kind ? "%s möchte tauschen. Einverstanden?" : "%s fordert dich heraus. Annehmen?",
                   c->link_kind ? "%s wants to trade. OK?" : "%s challenges you. Accept?", a);
            say(a, "Warte auf %s...", "Waiting for %s...", b);
        }
        c->link = LINK_ANSWER;
        return;
    case LINK_ANSWER:
        if (b->ui.mode != UI_NONE) return;
        b->ui.note_t = 0;
        if (b->save.svars[0xD] != 0) { say(a, "%s möchte nicht.", "%s said no.", b); link_end(c); return; }
        a->ui.note_t = 0;
        if (c->link_kind == 0) {                                /* battle: each chooses for its own team; both teams as before afterwards */
            if (!a->save.nparty || !b->save.nparty) { link_end(c); return; }
            memcpy(c->link_party[0], a->save.party, sizeof c->link_party[0]); c->link_nparty[0] = a->save.nparty;
            memcpy(c->link_party[1], b->save.party, sizeof c->link_party[1]); c->link_nparty[1] = b->save.nparty;
            battle_start_pvp(a, b);
            if (!a->bt.active) { link_end(c); return; }
            c->link = LINK_BATTLE;
            return;
        }
        a->ui.mode = UI_PICK_MON; a->ui.purpose = 2; a->ui.cursor = 0; a->save.svars[4] = 0xFE;
        b->ui.mode = UI_PICK_MON; b->ui.purpose = 2; b->ui.cursor = 0; b->save.svars[4] = 0xFE;
        c->link = LINK_PICK;
        return;
    case LINK_BATTLE:
        if (a->bt.active || a->in_battle || b->bt.active || b->in_battle) return;
        link_restore(c);
        link_end(c);
        return;
    case LINK_PICK: {
        int sa = a->save.svars[4], sb = b->save.svars[4], k, others = 0;
        if (a->ui.mode != UI_NONE || b->ui.mode != UI_NONE) {   /* one cancelled: so is the trade */
            if (sa == 0xFF && b->ui.mode != UI_NONE) { b->ui.mode = UI_NONE; sb = 0xFF; }
            else if (sb == 0xFF && a->ui.mode != UI_NONE) { a->ui.mode = UI_NONE; sa = 0xFF; }
            else return;
        }
        if (sa >= a->save.nparty || sb >= b->save.nparty) { say(a, "Der Tausch wurde abgebrochen.", "The trade was cancelled.", b); say(b, "Der Tausch wurde abgebrochen.", "The trade was cancelled.", a); link_end(c); return; }
        for (k = 0; k < a->save.nparty; k++) if (k != sa && !a->save.party[k].is_egg) others++;
        if (b->save.party[sb].is_egg && !others) { say(a, "Dann hättest du kein kampffähiges POKéMON mehr.", "You would have no Pokémon left to battle.", b); link_end(c); return; }
        for (others = 0, k = 0; k < b->save.nparty; k++) if (k != sb && !b->save.party[k].is_egg) others++;
        if (a->save.party[sa].is_egg && !others) { say(b, "Dann hättest du kein kampffähiges POKéMON mehr.", "You would have no Pokémon left to battle.", a); link_end(c); return; }
        {
            Mon ma = a->save.party[sa], mb = b->save.party[sb];
            specials_trade_mon(a, sa, &mb);
            specials_trade_mon(b, sb, &ma);
        }
        c->link = LINK_TRADE;
        return; }
    case LINK_TRADE:
        if (a->ui.mode == UI_NONE && b->ui.mode == UI_NONE) { coop_save_all(c); link_end(c); }
        return;
    }
}

void coop_update(Coop *c, const unsigned *buttons)
{
    int i, k;
    Game *h = c->p[0];
    for (i = 0; i < c->n; i++) {
        game_update(c->p[i], buttons[i]);
        if (i && c->p[i]->want_save) { c->p[i]->want_save = 0; h->want_save = 1; }   /* a joiner asked: the frontend saves all */
    }
    if (c->n < 2) return;
    for (i = 0; i < c->n; i++) { setup_update(c, i); offer_starter(c, i); }
    share_items(c);
    link_update(c);
    sync_story(c);
    sync_people(c);
    sync_mates(c);
    for (i = 1; i < c->n; i++) {                               /* the joiners' sounds through the host's mixer */
        Game *g = c->p[i];
        for (k = 0; k < g->nsfx && h->nsfx < 8; k++) h->sfx[h->nsfx++] = g->sfx[k];
        if (g->cry && !h->cry) h->cry = g->cry;
        g->nsfx = 0; g->cry = 0;
    }
}

/* ---- the picture ------------------------------------------------------------------------------------ */

/* the busy player (script, message, menu) when there is at most one and nothing rules out a shared view:
   0..n-1, -1 when all are free, -2 when the views must be split */
static int shared_view_owner(const Coop *c)
{
    int i, busy = -1;
    for (i = 0; i < c->n; i++) {
        const Game *g = c->p[i];
        if (c->setup[i]) return -2;
        if (!same_map(g, c->p[0]) || g->bt.active || game_full_screen_ui(g) || g->fade > 0 || g->fade_dir) return -2;
        if (g->script.active || g->msg.state != MSG_IDLE || g->ui.mode != UI_NONE || g->yesno) {
            if (busy >= 0) return -2;
            busy = i;
        }
    }
    return busy;
}

static void group_box(const Coop *c, int *x0, int *y0, int *x1, int *y1)
{
    int i;
    *x0 = *y0 = 1 << 30; *x1 = *y1 = -(1 << 30);
    for (i = 0; i < c->n; i++) {
        int px, py;
        game_player_pixel(c->p[i], &px, &py, NULL, NULL);
        if (px < *x0) *x0 = px;
        if (py - 16 < *y0) *y0 = py - 16;
        if (px + 16 > *x1) *x1 = px + 16;
        if (py + 16 > *y1) *y1 = py + 16;
    }
}

static void render_sub(Game *g, uint32_t *fb, int W, int x0, int y0, int w, int h)
{
    static uint32_t sub[VIEW_MAX_W * VIEW_MAX_H];
    int vw = view_w, vh = view_h, y;
    view_w = w; view_h = h;
    game_render(g, sub);
    view_w = vw; view_h = vh; fb_stride = vw;
    for (y = 0; y < h; y++) memcpy(fb + (size_t)(y0 + y) * W + x0, sub + (size_t)y * w, (size_t)w * sizeof *fb);
}

void coop_render(Coop *c, uint32_t *fb)
{
    int W, H, owner, i, x0, y0, x1, y1, cols, rows, sw, sh;
    int MW, MH, need_w = 0, need_h = 0, tz, zmax;
    if (c->n < 2) { gfx_fx_off = 0; c->base_w = 0; game_render(c->p[0], fb); return; }
    gfx_fx_off = 1;                                            /* the presenter's field effects need one view */
    if (!c->base_w) { c->base_w = view_w; c->base_h = view_h; c->zoom = view_w * 16; }
    /* the widest picture: the player's aspect, at most VIEW_MAX (two halves / four quarters need the room) */
    if ((long)VIEW_MAX_W * c->base_h <= (long)VIEW_MAX_H * c->base_w) { MW = VIEW_MAX_W; MH = VIEW_MAX_W * c->base_h / c->base_w; }
    else { MH = VIEW_MAX_H; MW = VIEW_MAX_H * c->base_w / c->base_h; }
    if (MW < c->base_w) { MW = c->base_w; MH = c->base_h; }
    owner = shared_view_owner(c);
    if (owner > -2) {
        group_box(c, &x0, &y0, &x1, &y1);
        need_w = x1 - x0; need_h = y1 - y0;
        if (c->merged) c->merged = need_w <= MW - 32 && need_h <= MH - 32;         /* split only when they leave the widest picture */
        else c->merged = need_w <= MW - 128 && need_h <= MH - 96;                  /* join again well inside it */
    } else c->merged = 0;
    /* zoom: the player's own size while the group fits into it with room to spare, wider as they spread, widest when split */
    zmax = MW * 16;
    if (c->merged) {
        long zw = (long)(need_w + 128) * 16, zh = (long)(need_h + 96) * 16 * c->base_w / c->base_h;
        tz = (int)(zw > zh ? zw : zh);
        if (tz < c->base_w * 16) tz = c->base_w * 16;
        if (tz > zmax) tz = zmax;
    } else tz = zmax;
    if (!c->merged) c->zoom = zmax;                            /* split views: the widest at once (a quarter holds a whole GBA picture) */
    else c->zoom += (tz - c->zoom) / 8 + (tz > c->zoom ? 1 : tz < c->zoom ? -1 : 0);
    W = (c->zoom / 16) & ~1; if (W < c->base_w) W = c->base_w; if (W > MW) W = MW;
    H = W * c->base_h / c->base_w; if (H > MH) H = MH;
    view_w = W; view_h = H;
    if (c->merged) {
        Game *g = c->p[owner >= 0 ? owner : 0];
        int tx = (x0 + x1) / 2 - W / 2, ty = (y0 + y1) / 2 - H / 2;
        if (!c->was_merged) { c->cam_x = tx; c->cam_y = ty; }                     /* first frame of a shared view */
        c->cam_x += (tx - c->cam_x) / 6; c->cam_y += (ty - c->cam_y) / 6;
        for (i = 0; i < c->n; i++) c->p[i]->cam_fixed = 0;
        g->cam_fixed = 1; g->cam_x = c->cam_x; g->cam_y = c->cam_y;
        game_render(g, fb);
        g->cam_fixed = 0;
        c->was_merged = 1;
        return;
    }
    c->was_merged = 0;
    cols = 2; rows = c->n <= 2 ? 1 : 2;
    sw = (W - LINE * (cols - 1)) / cols; sh = (H - LINE * (rows - 1)) / rows;
    for (i = 0; i < W * H; i++) fb[i] = LINE_COLOR;
    for (i = 0; i < c->n; i++) {
        int cx = i % cols, cy = i / cols;
        c->p[i]->cam_fixed = 0;
        render_sub(c->p[i], fb, W, cx * (sw + LINE), cy * (sh + LINE), sw, sh);
    }
    fb_stride = W;
}
