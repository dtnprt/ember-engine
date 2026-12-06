/* Script specials that are not part of the day care: move tutors (incl. Cape Brink), move relearner and
 * deleter, in-game trades, Game Corner (coins, slot machine), Safari Zone, elevators, the Seagallop ferry,
 * the VS Seeker and rematches, Hall of Fame, credits and assorted small helpers. Follows FR's sources;
 * all data (trades, texts, tables) is read from the ROM. */
#include "game.h"
#include "frconst.h"
#include "mapids.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
#define SV(n) (g->save.svars[(n) & 0x1F])
#define RES SV(0xD)

static uint32_t symo(const Game *g, const char *n) { uint32_t o; return symmap_lookup(g->world->sym, n, ui_de(g), &o) ? 0 : o; }
static const uint8_t *rom_ptr(const Game *g, uint32_t w)
{
    const Rom *r = g->world->rom;
    if ((w >> 24) != 8 || (w & 0xFFFFFF) >= r->size) return NULL;
    return r->data + (w & 0xFFFFFF);
}
static const uint8_t *rom_sym_text(const Game *g, const char *n) { uint32_t o = symo(g, n); return o ? g->world->rom->data + o : NULL; }
static void copy_str(uint8_t *dst, const uint8_t *src, int max)
{
    int k;
    for (k = 0; k < max - 1 && src && src[k] != 0xFF; k++) dst[k] = src[k];
    dst[k] = 0xFF;
}
static void num_str(uint8_t *dst, unsigned v) { char b[16]; snprintf(b, sizeof b, "%u", v); gen3_encode(b, dst, 16); }
static int cur_map(const Game *g) { return g->map.group << 8 | g->map.num; }
static Mon *sel_mon(Game *g) { return &g->save.party[SV(4) % 6]; }
static int count_badges(const Game *g) { int i, n = 0; for (i = 0; i < 8; i++) n += flag_get(g, FLAG_BADGE01_GET + i); return n; }

typedef struct { uint8_t *b; int n, max; } Tb;
static void tb_s(Tb *t, const char *s)
{
    uint8_t tmp[200];
    int l = gen3_encode(s, tmp, sizeof tmp), k;
    for (k = 0; k < l && t->n < t->max - 1; k++) t->b[t->n++] = tmp[k];
    t->b[t->n] = 0xFF;
}
static void tb_g(Tb *t, const uint8_t *s) { for (; s && *s != 0xFF && t->n < t->max - 1; s++) t->b[t->n++] = *s; t->b[t->n] = 0xFF; }

static void open_pick(Game *g, int purpose, unsigned pending)
{
    memset(&g->ui, 0, sizeof g->ui);
    g->ui.mode = UI_PICK_MON; g->ui.purpose = purpose; g->ui.pending_item = (uint16_t)pending;
}

/* ---- in-game trades ------------------------------------------------------------------------- */

enum { TR_SIZE = 0x3C };
static uint32_t trade_entry(const Game *g, unsigned idx) { uint32_t t = symo(g, "sInGameTrades"); return t && idx < 9 ? t + idx * TR_SIZE : 0; }

static void trade_make_mon(Game *g, Mon *m, unsigned idx, int level)
{
    const uint8_t *d = g->world->rom->data + trade_entry(g, idx);
    int k;
    unsigned sp = d[0x0C] | d[0x0D] << 8;
    uint32_t pers = d[0x24] | d[0x25] << 8 | d[0x26] << 16 | (uint32_t)d[0x27] << 24;
    mon_create(g->world, m, sp, level, pers);
    for (k = 0; k < 6; k++) m->iv[k] = d[0x0E + k];
    { SpeciesData sd; m->ability = (uint8_t)(d[0x14] && !species_data(g->world, sp, &sd) && sd.abilities[1] ? 1 : 0); }
    m->ot_id = d[0x18] | d[0x19] << 8 | d[0x1A] << 16 | (uint32_t)d[0x1B] << 24;
    copy_str(m->nick, d, 11);
    copy_str(m->ot_name, d + 0x2B, 8);
    m->ot_gender = d[0x36];
    m->item = (uint16_t)(d[0x28] | d[0x29] << 8);
    m->met_loc = 0xFE; m->met_level = (uint8_t)level;
    mon_calc_stats(g->world, m);
    m->hp = m->maxhp;
}

/* Trade scene: the player's mon leaves, the new one arrives; then a trade evolution may follow. */
static void trade_open(Game *g)
{
    Ui *u = &g->ui;
    int slot = SV(5) % 6;
    unsigned idx = SV(4);
    uint32_t e = trade_entry(g, idx);
    if (!e || slot >= g->save.nparty) return;
    memset(u, 0, sizeof *u);
    u->mode = UI_TRADE; u->tr_slot = slot; u->tr_idx = (int)idx;
    load_mon_pic(g->world, g->save.party[slot].species, 1, u->ev_pix[0], u->ev_pal[0]);
    { const uint8_t *d = g->world->rom->data + e; load_mon_pic(g->world, d[0x0C] | d[0x0D] << 8, 1, u->ev_pix[1], u->ev_pal[1]); }
    game_set_music(g, 0x13A);      /* MUS_EVOLUTION as trade music stand-in */
}

static int trade_update(Game *g)
{
    Ui *u = &g->ui;
    Tb t = { u->lr_msg, 0, sizeof u->lr_msg };
    Mon *p = &g->save.party[u->tr_slot];
    u->lr_msg_t++;
    switch (u->lr_stage) {
    case 0:
        if (u->lr_msg_t == 1) {
            uint8_t nm[16]; mon_name(g->world, p, nm);
            tb_s(&t, DE(g, "Tschüss, ", "So long, ")); tb_g(&t, nm); tb_s(&t, "!");
            g->cry = p->species;
        }
        if (u->lr_msg_t > 40 && (g->pressed & (BTN_A | BTN_B))) { u->lr_stage = 1; u->lr_msg_t = 0; u->lr_msg[0] = 0xFF; }
        return 1;
    case 1:                                                        /* both pics slide past each other */
        if (u->lr_msg_t > 90) {
            Mon m;
            uint8_t nm[16];
            trade_make_mon(g, &m, (unsigned)u->tr_idx, p->level);
            *p = m;
            game_claim_mon(g, p);                                  /* Pokédex only: OT stays the trader's */
            g->save.game_stats[4]++;
            mon_name(g->world, p, nm);
            tb_s(&t, DE(g, "Pass gut auf ", "Take good care of ")); tb_g(&t, nm); tb_s(&t, "!");
            game_play_fanfare(g, 0x175); g->cry = p->species;
            u->lr_stage = 2; u->lr_msg_t = 0;
        }
        return 1;
    case 2:
        if (u->lr_msg_t > 30 && !g->fanfare_busy && (g->pressed & (BTN_A | BTN_B))) {
            unsigned evo = evolution_by_item(g->world, p, 0);       /* trade evolution */
            int slot = u->tr_slot;
            game_set_music(g, g->map_music);
            memset(u, 0, sizeof *u);
            if (evo) { evolve_open(g, slot, evo, 1); return 1; }
            return 0;
        }
        return 1;
    }
    return 1;
}

static void trade_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int x, y, k;
    ui_fill(fb, 0xFF486088u);
    for (k = 0; k < 2; k++) {
        int px, py = 28;
        if (u->lr_stage == 0) { if (k) continue; px = 88; }
        else if (u->lr_stage == 1) { int t = u->lr_msg_t * 3; px = k ? SCREEN_W - t + 0 : 88 - t; if (k) px = SCREEN_W + 8 - t; if (k && px < 88) px = 88; py = k ? 40 : 20; }
        else { if (!k) continue; px = 88; }
        for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
            uint8_t v = u->ev_pix[k][y * 64 + x];
            int X = px + x, Y = py + y;
            if (v && X >= 0 && X < SCREEN_W && Y >= 0 && Y < SCREEN_H) fb[Y * fb_stride + X] = u->ev_pal[k][v];
        }
    }
    if (u->lr_msg[0] != 0xFF && u->lr_stage != 1) ui_draw_msg(g, fb, u->lr_msg);
}

/* ---- slot machine (FR slot_machine.c: reels, match lines, payouts, machine bias) ------------------ */

enum { IC_7, IC_ROCKET, IC_PIKA, IC_PSY, IC_CHERRY, IC_MAGNE, IC_SHELL };
static const uint8_t reels[3][21] = {
    { IC_7, IC_PSY, IC_CHERRY, IC_ROCKET, IC_PIKA, IC_SHELL, IC_PIKA, IC_MAGNE, IC_7, IC_SHELL, IC_PSY, IC_ROCKET, IC_CHERRY, IC_PIKA, IC_SHELL, IC_7, IC_MAGNE, IC_PIKA, IC_ROCKET, IC_SHELL, IC_PIKA },
    { IC_7, IC_MAGNE, IC_CHERRY, IC_PSY, IC_ROCKET, IC_MAGNE, IC_CHERRY, IC_PSY, IC_PIKA, IC_MAGNE, IC_CHERRY, IC_PSY, IC_7, IC_MAGNE, IC_CHERRY, IC_ROCKET, IC_PSY, IC_SHELL, IC_MAGNE, IC_PSY, IC_CHERRY },
    { IC_7, IC_PSY, IC_SHELL, IC_MAGNE, IC_PIKA, IC_PSY, IC_SHELL, IC_MAGNE, IC_PIKA, IC_PSY, IC_MAGNE, IC_SHELL, IC_PIKA, IC_PSY, IC_MAGNE, IC_SHELL, IC_PIKA, IC_PSY, IC_MAGNE, IC_SHELL, IC_ROCKET } };
static const uint16_t bias_tab[6][7] = {
    { 0x1fa1, 0x2eab, 0x3630, 0x39f3, 0x3bd4, 0x3bfc, 0x0049 }, { 0x1f97, 0x2ea2, 0x3627, 0x39e9, 0x3bca, 0x3bf8, 0x0049 },
    { 0x1f91, 0x2e9b, 0x3620, 0x39e3, 0x3bc4, 0x3bf4, 0x0049 }, { 0x1f87, 0x2e92, 0x3617, 0x39d9, 0x3bba, 0x3bef, 0x0050 },
    { 0x1f7f, 0x2e89, 0x360e, 0x39d1, 0x3bb2, 0x3bea, 0x0050 }, { 0x1fc9, 0x2efc, 0x3696, 0x3a63, 0x3c49, 0x3c8b, 0x0073 } };
static const uint16_t payout_tab[7] = { 0, 2, 6, 8, 15, 100, 300 };
static const uint8_t lines[5][4] = { {0, 4, 8, 3}, {0, 3, 6, 2}, {1, 4, 7, 1}, {2, 5, 8, 2}, {2, 4, 6, 3} };

static int icon_at(const int *pos, int reel, int row) { return reels[reel][(pos[reel] + 1 + row) % 21]; }
static int rank_of(int ic) { return ic == IC_7 ? 6 : ic == IC_ROCKET ? 5 : (ic == IC_PIKA || ic == IC_PSY) ? 4 : (ic == IC_MAGNE || ic == IC_SHELL) ? 3 : 1; }

static int slot_payout(const int *pos, int bet, int *best)
{
    int vis[9], i, pay = 0;
    *best = 0;
    for (i = 0; i < 3; i++) { vis[i] = icon_at(pos, 0, i); vis[3 + i] = icon_at(pos, 1, i); vis[6 + i] = icon_at(pos, 2, i); }
    for (i = 0; i < 5; i++) {
        int a = vis[lines[i][0]], b = vis[lines[i][1]], c = vis[lines[i][2]], m = 0;
        if (bet < lines[i][3]) continue;
        if (a == IC_CHERRY) m = b == IC_CHERRY ? 2 : 1;
        else if (a == b && a == c) m = rank_of(a);
        pay += payout_tab[m];
        if (m > *best) *best = m;
    }
    return pay;
}

static void slots_open(Game *g, unsigned machine)
{
    Ui *u = &g->ui;
    memset(u, 0, sizeof *u);
    u->mode = UI_SLOTS; u->sl_machine = (int)(machine % 6);
    u->sl_pos[0] = rand() % 21; u->sl_pos[1] = rand() % 21; u->sl_pos[2] = rand() % 21;
    u->lr_stage = 0;  /* 0 betting, 1 spinning, 2 result */
}

static void slot_bias(Ui *u)
{
    unsigned r = (unsigned)(rand() & 0xFFFF) / 4;
    int i;
    for (i = 0; i < 6; i++) if (r < bias_tab[u->sl_machine][i]) break;
    u->sl_bias = i == 0 ? 0 : i;       /* 0 none, else payout rank to aim for */
    if (i >= 6 && (rand() & 0x3FFF) >= bias_tab[u->sl_machine][6] * 8) u->sl_bias = 0;
}

/* Pick where reel k stops (it may slip up to 4 symbols) so that the machine's bias is honoured. */
static int slot_stop(Ui *u, int k)
{
    int s, best_s = 0, best_v = -1000;
    for (s = 0; s <= 4; s++) {
        int pos[3] = { u->sl_pos[0], u->sl_pos[1], u->sl_pos[2] }, v = 0, i, best;
        pos[k] = (u->sl_pos[k] + s) % 21;
        if (k == 2) {
            slot_payout(pos, u->sl_bet, &best);
            v = u->sl_bias ? (best == u->sl_bias ? 100 : best > 0 && best < u->sl_bias ? 10 : 0) : (best == 0 ? 100 : 0);
        } else {
            for (i = 0; i < 5; i++) {
                int c0, c1;
                if (u->sl_bet < lines[i][3]) continue;
                c0 = icon_at(pos, 0, lines[i][0] % 3);
                c1 = k == 1 ? icon_at(pos, 1, lines[i][1] % 3) : -1;
                if (u->sl_bias == 1 || u->sl_bias == 2) { if (c0 == IC_CHERRY && (u->sl_bias == 1 ? (k == 0 || c1 != IC_CHERRY) : (k == 0 || c1 == IC_CHERRY))) v = 50; }
                else if (u->sl_bias) { if (rank_of(c0) == u->sl_bias && (k == 0 || c1 == c0)) v = 50; }
                else if (c0 != IC_CHERRY && (k == 0 || c1 != c0)) v = 20;
            }
        }
        v -= s;
        if (v > best_v) { best_v = v; best_s = s; }
    }
    return (u->sl_pos[k] + best_s) % 21;
}

static int slots_update(Game *g)
{
    Ui *u = &g->ui;
    u->sl_t++;
    switch (u->lr_stage) {
    case 0:
        if (g->pressed & BTN_B) { memset(u, 0, sizeof *u); return 0; }
        if ((g->pressed & BTN_DOWN) && u->sl_bet < 3 && g->save.coins > 0) { g->save.coins--; u->sl_bet++; game_play_se(g, 5); }
        if ((g->pressed & BTN_A) && u->sl_bet == 0 && g->save.coins > 0) {      /* A: bet the maximum */
            while (u->sl_bet < 3 && g->save.coins > 0) { g->save.coins--; u->sl_bet++; }
            game_play_se(g, 5);
        }
        else if ((g->pressed & BTN_A) && u->sl_bet > 0) {
            slot_bias(u);
            u->lr_stage = 1; u->sl_stopped = 0; u->sl_spin = 0; u->sl_win = 0;
        }
        if (g->save.coins == 0 && u->sl_bet == 0 && (g->pressed & BTN_A)) { memset(u, 0, sizeof *u); return 0; }
        return 1;
    case 1:
        if ((u->sl_t & 3) == 0) { int k; for (k = u->sl_stopped; k < 3; k++) u->sl_pos[k] = (u->sl_pos[k] + 20) % 21; }
        if ((g->pressed & BTN_A) && u->sl_t > 10) {
            u->sl_pos[u->sl_stopped] = slot_stop(u, u->sl_stopped);
            u->sl_stopped++; u->sl_t = 0; game_play_se(g, 5);
            if (u->sl_stopped == 3) {
                int best;
                u->sl_win = slot_payout(u->sl_pos, u->sl_bet, &best);
                g->save.coins = (uint16_t)(g->save.coins + u->sl_win > 9999 ? 9999 : g->save.coins + u->sl_win);
                if (u->sl_win) game_play_fanfare(g, best >= 5 ? 0x173 : 0x172);
                u->lr_stage = 2; u->sl_t = 0;
            }
        }
        return 1;
    case 2:
        if (u->sl_t > 20 && !g->fanfare_busy && (g->pressed & (BTN_A | BTN_B))) { u->lr_stage = 0; u->sl_bet = 0; u->sl_win = 0; }
        return 1;
    }
    return 1;
}

static void draw_icon(Game *g, uint32_t *fb, int ic, int x, int y)
{
    static const uint16_t sp[7] = { 0, 0, 25, 54, 0, 81, 90 };
    switch (ic) {
    case IC_7: ui_rect(fb, x + 2, y + 2, 28, 28, 0xFF2020D0u); ui_text_s(g, fb, x + 12, y + 8, "7", 0xFFF8F8F8u, 0xFF101010u); break;
    case IC_ROCKET: ui_rect(fb, x + 2, y + 2, 28, 28, 0xFF202020u); ui_text_s(g, fb, x + 11, y + 8, "R", 0xFF2020E0u, 0xFF101010u); break;
    case IC_CHERRY: ui_rect(fb, x + 8, y + 12, 8, 8, 0xFF2828E0u); ui_rect(fb, x + 17, y + 14, 8, 8, 0xFF2828E0u); ui_rect(fb, x + 14, y + 4, 2, 9, 0xFF20A020u); break;
    default: ui_mon_icon(g, fb, sp[ic], x, y, 0); break;
    }
}

static void slots_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int i, k, r;
    char buf[48];
    ui_fill(fb, 0xFF283048u);
    ui_rect(fb, 60, 20, 120, 104, 0xFFF0F0F0u);
    for (k = 0; k < 3; k++) for (r = 0; r < 3; r++) draw_icon(g, fb, icon_at(u->sl_pos, k, r), 66 + k * 38, 24 + r * 34);
    for (i = 0; i < 5; i++) if (u->sl_bet >= lines[i][3] && lines[i][0] % 3 == lines[i][2] % 3) ui_rect(fb, 56, 40 + (lines[i][0] % 3) * 34, 4, 4, 0xFF30C0F0u);
    ui_box(fb, 0, 128, SCREEN_W, 32);
    snprintf(buf, sizeof buf, DE(g, "MÜNZEN %u  EINSATZ %d", "COINS %u  BET %d"), g->save.coins, u->sl_bet);
    ui_text_s(g, fb, 8, 132, buf, UI_FG, UI_SH);
    if (u->lr_stage == 0) ui_text_s(g, fb, 8, 146, DE(g, "A/UNTEN: setzen  A: Start  B: Ende", "A/DOWN: bet  A: start  B: quit"), UI_FG, UI_SH);
    else if (u->lr_stage == 1) ui_text_s(g, fb, 8, 146, DE(g, "A: Walze stoppen", "A: stop reel"), UI_FG, UI_SH);
    else { snprintf(buf, sizeof buf, u->sl_win ? DE(g, "Gewonnen: %d Münzen!", "You won %d coins!") : DE(g, "Leider nichts.", "No luck."), u->sl_win); ui_text_s(g, fb, 8, 146, buf, UI_FG, UI_SH); }
}

/* ---- Hall of Fame and credits -------------------------------------------------------------- */

enum { UI_HOF_STAGE_MONS = 10, UI_CREDITS_STAGE = 20 };

static int hof_update(Game *g)
{
    Ui *u = &g->ui;
    u->lr_msg_t++;
    if (u->lr_stage < g->save.nparty) {
        if (u->lr_msg_t == 1) {
            Mon *m = &g->save.party[u->lr_stage];
            if (m->is_egg) { u->lr_stage++; u->lr_msg_t = 0; return 1; }
            load_mon_pic(g->world, m->species, 1, u->ev_pix[0], u->ev_pal[0]);
            g->cry = m->species;
        }
        if (u->lr_msg_t > 120 || (u->lr_msg_t > 20 && (g->pressed & BTN_A))) { u->lr_stage++; u->lr_msg_t = 0; }
        return 1;
    }
    if (u->lr_msg_t > 30 && (g->pressed & BTN_A)) {
        memset(u, 0, sizeof *u);
        flag_set(g, FLAG_SYS_GAME_CLEAR, 1);
        g->save.game_stats[10]++;
        g->save.vars[VAR_MAP_SCENE_INDIGO_PLATEAU_EXTERIOR - 0x4000] = 1;
        g->want_save = 1;
        game_warp(g, MAP_GROUP_OF(MAP_INDIGO_PLATEAU_EXTERIOR), MAP_NUM_OF(MAP_INDIGO_PLATEAU_EXTERIOR), -1, 11, 6);
        return 0;
    }
    return 1;
}

static void hof_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int x, y;
    ui_fill(fb, 0xFF184060u);
    if (u->lr_stage < g->save.nparty) {
        Mon *m = &g->save.party[u->lr_stage];
        uint8_t nm[16], t[64];
        char lv[16];
        for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) { uint8_t v = u->ev_pix[0][y * 64 + x]; if (v) fb[(28 + y) * fb_stride + 88 + x] = u->ev_pal[0][v]; }
        ui_box(fb, 0, 112, SCREEN_W, 48);
        mon_name(g->world, m, nm);
        ui_text(g, fb, 16, 120, nm, UI_FG, UI_SH);
        snprintf(lv, sizeof lv, "Lv%d", m->level);
        ui_text_s(g, fb, 180, 120, lv, UI_FG, UI_SH);
        copy_str(t, m->ot_name, 8);
        ui_text_s(g, fb, 16, 138, "OT/", UI_FG, UI_SH); ui_text(g, fb, 44, 138, t, UI_FG, UI_SH);
    } else {
        const uint8_t *w = rom_sym_text(g, "gText_WelcomeToHOF");
        int k;
        for (k = 0; k < g->save.nparty && k < 6; k++) ui_mon_icon(g, fb, g->save.party[k].is_egg ? 412 : g->save.party[k].species, 24 + k * 34, 40, (int)(g->frame / 16) & 1);
        ui_box(fb, 0, 112, SCREEN_W, 48);
        if (w) { uint8_t t[64]; copy_str(t, w, 60); ui_text(g, fb, 16, 124, t, UI_FG, UI_SH); }
        ui_text(g, fb, 16, 140, g->save.player_name, UI_FG, UI_SH);
    }
}

/* Credits: the staff pages from sCreditsTexts, then the game restarts at the respawn point. */
static int credits_pages(const Game *g) { return symo(g, "sCreditsTexts") ? 40 : 0; }

static int credits_update(Game *g)
{
    Ui *u = &g->ui;
    u->lr_msg_t++;
    if (u->lr_msg_t > 180 || (g->pressed & BTN_A && u->lr_msg_t > 20)) { u->lr_stage++; u->lr_msg_t = 0; }
    if (u->lr_stage >= credits_pages(g) + 1) {
        memset(u, 0, sizeof *u);
        g->save.vars[VAR_MAP_SCENE_INDIGO_PLATEAU_EXTERIOR - 0x4000] = 0;
        game_warp(g, MAP_GROUP_OF(MAP_PALLET_TOWN_PLAYERS_HOUSE_2F), MAP_NUM_OF(MAP_PALLET_TOWN_PLAYERS_HOUSE_2F), -1, 6, 6);
        game_set_music(g, g->map_music);
        return 0;
    }
    return 1;
}

static void credits_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    uint32_t t = symo(g, "sCreditsTexts");
    ui_fill(fb, 0xFF000000u);
    if (u->lr_stage < credits_pages(g) && t) {
        const uint8_t *ti = rom_ptr(g, rom_u32(g->world->rom, t + (uint32_t)u->lr_stage * 12));
        const uint8_t *nm = rom_ptr(g, rom_u32(g->world->rom, t + (uint32_t)u->lr_stage * 12 + 4));
        int line = 0, y = 30;
        uint8_t buf[64];
        const uint8_t *src[2] = { ti, nm };
        int s;
        if (!ti) { u->lr_stage = 1000; return; }
        for (s = 0; s < 2; s++) {
            const uint8_t *p = src[s];
            while (p && *p != 0xFF && line < 9) {
                int n = 0;
                while (*p != 0xFF && *p != 0xFE && n < 60) buf[n++] = *p++;
                buf[n] = 0xFF;
                ui_text(g, fb, (SCREEN_W - text_width(g, buf)) / 2, y, buf, s ? 0xFFF8F8F8u : 0xFF60C8F8u, 0xFF404040u);
                y += 14; line++;
                if (*p == 0xFE) p++;
            }
            y += 8;
        }
    } else ui_text_s(g, fb, 96, 72, DE(g, "ENDE", "THE END"), 0xFFF8F8F8u, 0xFF404040u);
}

/* UI_TRADE also hosts the Hall of Fame (tr_idx = -1) and the credits (tr_idx = -2). */
int specials_ui_update(Game *g)
{
    if (g->ui.mode == UI_SLOTS) return slots_update(g);
    if (g->ui.tr_idx == -1) return hof_update(g);
    if (g->ui.tr_idx == -2) return credits_update(g);
    return trade_update(g);
}

void specials_ui_render(Game *g, uint32_t *fb)
{
    if (g->ui.mode == UI_SLOTS) { slots_render(g, fb); return; }
    if (g->ui.tr_idx == -1) { hof_render(g, fb); return; }
    if (g->ui.tr_idx == -2) { credits_render(g, fb); return; }
    trade_render(g, fb);
}

/* Coin / money / elevator-floor windows drawn over the field. */
void specials_render_overlay(Game *g, uint32_t *fb)
{
    char buf[32];
    if (g->money_box) {
        ui_box(fb, 0, 0, 88, 34);
        ui_text_s(g, fb, 8, 3, DE(g, "GELD", "MONEY"), UI_FG, UI_SH);
        snprintf(buf, sizeof buf, "%u$", (unsigned)g->save.money);
        ui_text_s(g, fb, 80 - (int)strlen(buf) * 6, 17, buf, UI_FG, UI_SH);
    }
    if (g->coin_box) {
        ui_box(fb, 0, 0, 88, 34);
        ui_text_s(g, fb, 8, 3, DE(g, "MÜNZEN", "COINS"), UI_FG, UI_SH);
        snprintf(buf, sizeof buf, "%u", (unsigned)g->save.coins);
        ui_text_s(g, fb, 80 - (int)strlen(buf) * 6, 17, buf, UI_FG, UI_SH);
    }
    if (g->floor_box) {
        const uint8_t *now = rom_sym_text(g, "gText_NowOn");
        uint8_t t[32];
        ui_box(fb, 176, 8, 64, 34);
        if (now) { copy_str(t, now, 30); ui_text(g, fb, 182, 11, t, UI_FG, UI_SH); }
        ui_text(g, fb, 232 - text_width(g, g->floor_name), 25, g->floor_name, UI_FG, UI_SH);
    }
}

/* ---- Safari Zone ---------------------------------------------------------------------------- */

static uint32_t script_sym(const Game *g, const char *n) { uint32_t o = symo(g, n); return o ? 0x08000000u | o : 0; }

int safari_step(Game *g)
{
    if (!flag_get(g, FLAG_SYS_SAFARI_MODE)) return 0;
    if (g->save.safari_steps > 0 && --g->save.safari_steps == 0) {
        uint32_t s = script_sym(g, "SafariZone_EventScript_TimesUp");
        if (s) { script_start(g, s, -1); return 1; }
    }
    return 0;
}

/* ---- elevators ------------------------------------------------------------------------------ */

static int elevator_floor(const Game *g)
{
    static const struct { uint16_t map; uint8_t floor, pos; } tab[] = {
        { MAP_SILPH_CO_1F, 4, 10 }, { MAP_SILPH_CO_2F, 5, 9 }, { MAP_SILPH_CO_3F, 6, 8 }, { MAP_SILPH_CO_4F, 7, 7 },
        { MAP_SILPH_CO_5F, 8, 6 }, { MAP_SILPH_CO_6F, 9, 5 }, { MAP_SILPH_CO_7F, 10, 4 }, { MAP_SILPH_CO_8F, 11, 3 },
        { MAP_SILPH_CO_9F, 12, 2 }, { MAP_SILPH_CO_10F, 13, 1 }, { MAP_SILPH_CO_11F, 14, 0 },
        { MAP_ROCKET_HIDEOUT_B1F, 3, 0 }, { MAP_ROCKET_HIDEOUT_B2F, 2, 1 }, { MAP_ROCKET_HIDEOUT_B4F, 0, 2 },
        { MAP_CELADON_CITY_DEPARTMENT_STORE_1F, 4, 4 }, { MAP_CELADON_CITY_DEPARTMENT_STORE_2F, 5, 3 },
        { MAP_CELADON_CITY_DEPARTMENT_STORE_3F, 6, 2 }, { MAP_CELADON_CITY_DEPARTMENT_STORE_4F, 7, 1 },
        { MAP_CELADON_CITY_DEPARTMENT_STORE_5F, 8, 0 },
        { MAP_TRAINER_TOWER_LOBBY, 4, 1 } };
    int m = g->save.dyn_group << 8 | g->save.dyn_num, i;
    for (i = 0; i < (int)(sizeof tab / sizeof tab[0]); i++) if (tab[i].map == m) return tab[i].floor | tab[i].pos << 8;
    if (m >= MAP_TRAINER_TOWER_1F && m <= MAP_TRAINER_TOWER_ROOF) return 4;
    return 4;
}

/* ---- VS Seeker and rematches ---------------------------------------------------------------- */

enum { NREMATCH = 221, SKIP_ID = 0xFFFF };

static int rematch_index(const Game *g, unsigned tid)
{
    uint32_t t = symo(g, "sRematches");
    const Rom *r = g->world->rom;
    int i;
    if (!t) return -1;
    for (i = 0; i < NREMATCH; i++) {
        uint32_t o = t + (uint32_t)i * 16;
        unsigned a = r->data[o] | r->data[o + 1] << 8;
        if (!a) break;
        if (a == tid) return i;
    }
    return -1;
}

static unsigned rematch_tier(const Game *g, int idx, int *tier_out)
{
    const Rom *r = g->world->rom;
    uint32_t o = symo(g, "sRematches") + (uint32_t)idx * 16;
    int j;
    for (j = 1; j < 6; j++) {
        unsigned id = r->data[o + j * 2] | r->data[o + j * 2 + 1] << 8;
        if (id == 0) break;
        if (id == SKIP_ID) continue;
        if (flag_get(g, 0x500 + id)) continue;
        break;
    }
    j--;
    while (j > 0) { unsigned id = r->data[o + j * 2] | r->data[o + j * 2 + 1] << 8; if (id != SKIP_ID) break; j--; }
    if (tier_out) *tier_out = j;
    return j > 0 ? (unsigned)(r->data[o + j * 2] | r->data[o + j * 2 + 1] << 8) : 0;
}

static unsigned obj_trainer_id(const Game *g, int i)
{
    const Rom *r = g->world->rom;
    uint32_t s = g->map.obj[i].script;
    if ((s >> 24) != 8) return 0;
    s &= 0xFFFFFF;
    if (s + 4 >= r->size || r->data[s] != 0x5C) return 0;
    return r->data[s + 2] | r->data[s + 3] << 8;
}

/* Called by the bag when the VS Seeker is used. Returns 1 when it did something (message shown). */
int vs_seeker_use(Game *g)
{
    int i, any = 0, unfought = 0;
    uint8_t t[120];
    memset(&g->ui, 0, sizeof g->ui);
    if (g->save.vs_charge < 100) {
        char b[120];
        snprintf(b, sizeof b, DE(g, "Die Batterie ist noch nicht aufgeladen. Noch %d Schritte...", "The battery isn't charged enough. %d steps to go..."), 100 - g->save.vs_charge);
        gen3_encode(b, t, sizeof t); game_msg_show(g, t); return 1;
    }
    for (i = 0; i < g->map.nobj && i < 64; i++) {
        unsigned tid = obj_trainer_id(g, i);
        int idx, dx, dy;
        if (!tid || !g->objs[i].active || g->objs[i].removed) continue;
        dx = g->objs[i].x - g->x; dy = g->objs[i].y - g->y;
        if (dx < -7 || dx > 7 || dy < -5 || dy > 5) continue;
        idx = rematch_index(g, tid);
        if (idx < 0) continue;
        if (!flag_get(g, 0x500 + tid)) { unfought = 1; continue; }
        if (rematch_tier(g, idx, NULL) && rand() % 100 >= 30) { g->rematch[i] = 1; any = 1; }
    }
    if (any || unfought) {
        g->save.vs_charge = 0;
        game_play_se(g, 0x6A);
        if (!any) { gen3_encode(DE(g, "Keiner der Trainer will kämpfen...", "None of the TRAINERS wants a rematch..."), t, sizeof t); game_msg_show(g, t); }
        return 1;
    }
    gen3_encode(DE(g, "Hier ist kein Trainer, der kämpfen will.", "There are no TRAINERS within range."), t, sizeof t);
    game_msg_show(g, t);
    return 1;
}

/* ---- the specials --------------------------------------------------------------------------- */

static void buf_mon_species(Game *g, int id, unsigned sp) { if (id < 3) species_name(g->world, sp, g->str_var[id]); }

/* ---- size records (Route 12 fishing guru: MAGIKARP, Sevii: HERACROSS) ---------------------------------------- */
static const struct { uint16_t base; uint8_t div; uint16_t lim; } big_size[16] = {
    { 290, 1, 0 }, { 300, 1, 10 }, { 400, 2, 110 }, { 500, 4, 310 }, { 600, 20, 710 }, { 700, 50, 2710 }, { 800, 100, 7710 },
    { 900, 150, 17710 }, { 1000, 150, 32710 }, { 1100, 100, 47710 }, { 1200, 50, 57710 }, { 1300, 20, 62710 }, { 1400, 5, 64710 },
    { 1500, 2, 65210 }, { 1600, 1, 65410 }, { 1700, 1, 65510 } };

static unsigned size_hash(const Mon *m)
{
    unsigned p = m->personality & 0xFFFF;
    unsigned hi = (((m->iv[1] & 15u) ^ (m->iv[2] & 15u)) * (m->iv[0] & 15u)) ^ (p & 0xFF);
    unsigned lo = (((m->iv[4] & 15u) ^ (m->iv[5] & 15u)) * (m->iv[3] & 15u)) ^ (p >> 8);
    return ((hi << 8) + lo) & 0xFFFF;
}

static unsigned mon_size(const Game *g, unsigned species, unsigned b)
{
    uint32_t t = symo(g, "gPokedexEntries");
    unsigned nat = species_to_national(g->world, species), h = t && nat ? (unsigned)(g->world->rom->data[t + nat * 36 + 12] | g->world->rom->data[t + nat * 36 + 13] << 8) : 10, i;
    for (i = 1; i < 15; i++) if (b < big_size[i].lim) break;
    i = i < 15 ? i - 1 : 15;
    return h * (big_size[i].base + (b - big_size[i].lim) / big_size[i].div) / 10;
}

static void size_str(const Game *g, uint8_t *out, unsigned size)
{
    char t[16];
    snprintf(t, sizeof t, ui_de(g) ? "%u,%u" : "%u.%u", size / 10, size % 10);
    gen3_encode(t, out, 32);
}

static void size_record_info(Game *g, unsigned species, unsigned var)
{
    size_str(g, g->str_var[2], mon_size(g, species, g->save.vars[var - 0x4000]));
    species_name(g->world, species, g->str_var[0]);
}

static unsigned compare_size(Game *g, unsigned species, unsigned var)
{
    Mon *m;
    unsigned h, now, old;
    if (SV(0xD) >= 6 || SV(0xD) >= (unsigned)g->save.nparty) return 0;
    m = &g->save.party[SV(0xD)];
    if (m->is_egg || m->species != species) return 1;
    h = size_hash(m); now = mon_size(g, species, h); old = mon_size(g, species, g->save.vars[var - 0x4000]);
    size_str(g, g->str_var[2], old); size_str(g, g->str_var[1], now);
    if (now == old) return 4;
    if (now < old) return 2;
    g->save.vars[var - 0x4000] = (uint16_t)h;
    return 3;
}

int extra_special(Game *g, const char *nm, unsigned *ret)
{
    int k;
    *ret = 0;
#define IS(s) (!strcmp(nm, s))
    if (IS("CompareMagikarpSize")) { *ret = compare_size(g, 129, 0x4040); return 1; }
    if (IS("CompareHeracrossSize")) { *ret = compare_size(g, 214, 0x403D); return 1; }
    if (IS("GetMagikarpSizeRecordInfo")) { size_record_info(g, 129, 0x4040); return 1; }
    if (IS("GetHeracrossSizeRecordInfo")) { size_record_info(g, 214, 0x403D); return 1; }
    if (IS("InitMagikarpSizeRecord")) { g->save.vars[0x40] = 0; return 1; }
    if (IS("InitHeracrossSizeRecord")) { g->save.vars[0x3D] = 0; return 1; }
    if (IS("HasAtLeastOneBerry")) { for (k = 133; k <= 175; k++) if (bag_count(g, (unsigned)k)) { *ret = 1; return 1; } return 1; }
    if (IS("HasEnoughMonsForDoubleBattle")) {                  /* 0 two usable, 1 only one mon, 2 only one usable */
        int usable = 0;
        for (k = 0; k < g->save.nparty; k++) if (g->save.party[k].hp && !g->save.party[k].is_egg) usable++;
        *ret = usable >= 2 ? 0 : g->save.nparty < 2 ? 1 : 2;
        return 1;
    }
    if (IS("IsDodrioInParty") || IS("IsPokemonJumpSpeciesInParty")) return 1;     /* wireless minigames: not offered */
    /* move tutors */
    if (IS("ChooseMonForMoveTutor") || IS("SelectMoveTutorMon")) {
        if (SV(5) >= 15) {                                       /* Cape Brink: teaches the lead mon directly */
            int slot = SV(7) % 6;
            learn_open(g, slot, tutor_move(g->world, SV(5)), LEARN_TUTOR, 0);
        } else open_pick(g, 8, SV(5));
        return 1;
    }
    if (IS("CapeBrinkGetMoveToTeachLeadPokemon")) {
        Mon *m;
        int lead = 0, n = 0;
        for (lead = 0; lead < g->save.nparty && g->save.party[lead].is_egg; lead++) ;
        if (lead >= g->save.nparty) return 1;
        m = &g->save.party[lead];
        if (m->friendship != 255) return 1;
        if (m->species == SPECIES_VENUSAUR) SV(5) = 15; else if (m->species == SPECIES_CHARIZARD) SV(5) = 16;
        else if (m->species == SPECIES_BLASTOISE) SV(5) = 17; else return 1;
        if (flag_get(g, FLAG_TUTOR_FRENZY_PLANT + SV(5) - 15)) return 1;
        for (k = 0; k < 4; k++) if (m->moves[k]) n++;
        SV(6) = (uint16_t)n; SV(7) = (uint16_t)lead;
        move_name(g->world, tutor_move(g->world, SV(5)), g->str_var[1]);
        *ret = 1; return 1;
    }
    if (IS("HasLearnedAllMovesFromCapeBrinkTutor")) {
        if (SV(5) >= 15 && SV(5) <= 17) flag_set(g, FLAG_TUTOR_FRENZY_PLANT + SV(5) - 15, 1);
        *ret = flag_get(g, FLAG_TUTOR_FRENZY_PLANT) && flag_get(g, FLAG_TUTOR_BLAST_BURN) && flag_get(g, FLAG_TUTOR_HYDRO_CANNON);
        return 1;
    }
    /* relearner / deleter */
    if (IS("ChooseMonForMoveRelearner")) { open_pick(g, 9, 0); return 1; }
    if (IS("TeachMoveRelearnerMove")) { learn_open(g, SV(4) % 6, 0, LEARN_RELEARN, 0); return 1; }
    if (IS("IsSelectedMonEgg")) { RES = SV(4) < 6 && sel_mon(g)->is_egg; *ret = RES; return 1; }
    if (IS("GetNumMovesSelectedMonHas")) { int n = 0; for (k = 0; k < 4; k++) if (sel_mon(g)->moves[k]) n++; RES = (uint16_t)n; *ret = (unsigned)n; return 1; }
    if (IS("SelectMoveDeleterMove")) { learn_open(g, SV(4) % 6, 0, LEARN_DELETE, 0); return 1; }
    if (IS("BufferMoveDeleterNicknameAndMove")) { mon_name(g->world, sel_mon(g), g->str_var[0]); move_name(g->world, sel_mon(g)->moves[SV(5) & 3], g->str_var[1]); return 1; }
    if (IS("MoveDeleterForgetMove")) {
        Mon *m = sel_mon(g);
        int s = SV(5) & 3;
        unsigned bon = m->pp_bonus;
        for (k = s; k < 3; k++) { m->moves[k] = m->moves[k + 1]; m->pp[k] = m->pp[k + 1]; }
        m->moves[3] = 0; m->pp[3] = 0;
        { unsigned lo = bon & ((1u << (s * 2)) - 1), hi = (bon >> ((s + 1) * 2)) << (s * 2); m->pp_bonus = (uint8_t)(lo | hi); }
        return 1;
    }
    if (IS("BufferTMHMMoveName")) {
        unsigned it = SV(4);
        if (it >= ITEM_TM01 && it <= ITEM_HM08) { move_name(g->world, tm_move(g->world, (int)(it - ITEM_TM01)), g->str_var[0]); *ret = 1; }
        return 1;
    }
    /* in-game trades */
    if (IS("GetInGameTradeSpeciesInfo")) {
        uint32_t e = trade_entry(g, SV(4));
        const uint8_t *d;
        if (!e) return 1;
        d = g->world->rom->data + e;
        buf_mon_species(g, 0, d[0x38] | d[0x39] << 8);
        buf_mon_species(g, 1, d[0x0C] | d[0x0D] << 8);
        *ret = d[0x38] | d[0x39] << 8;
        return 1;
    }
    if (IS("GetTradeSpecies")) { Mon *m = &g->save.party[SV(5) % 6]; *ret = SV(5) < g->save.nparty && !m->is_egg ? m->species : 0; return 1; }
    if (IS("CreateInGameTradePokemon")) return 1;            /* built when the scene swaps the mons */
    if (IS("DoInGameTradeScene")) { trade_open(g); return 1; }
    /* Game Corner */
    if (IS("CheckAddCoins")) { *ret = RES + SV(6) <= 9999; return 1; }
    if (IS("GetRandomSlotMachineId")) { static const uint8_t idx[] = { 0, 1, 2, 2, 3, 3, 3, 4, 4, 5 }; *ret = idx[rand() % 10]; (void)idx; return 1; }
    /* Safari Zone */
    if (IS("EnterSafariMode")) {
        flag_set(g, FLAG_SYS_SAFARI_MODE, 1);
        g->save.safari_balls = 30; g->save.safari_steps = 600;
        return 1;
    }
    if (IS("ExitSafariMode")) { flag_set(g, FLAG_SYS_SAFARI_MODE, 0); g->save.safari_balls = 0; g->save.safari_steps = 0; return 1; }
    /* elevators */
    if (IS("GetElevatorFloor")) { g->save.vars[VAR_ELEVATOR_FLOOR - 0x4000] = (uint16_t)(elevator_floor(g) & 0xFF); return 1; }
    if (IS("InitElevatorFloorSelectMenuPos")) { *ret = (unsigned)(elevator_floor(g) >> 8); return 1; }
    if (IS("DrawElevatorCurrentFloorWindow")) {
        uint32_t t = symo(g, "sFloorNamePointers");
        g->floor_box = 1; g->floor_name[0] = 0xFF;
        if (t && SV(5) < 15) copy_str(g->floor_name, rom_ptr(g, rom_u32(g->world->rom, t + SV(5) * 4u)), 16);
        return 1;
    }
    if (IS("CloseElevatorCurrentFloorWindow")) { g->floor_box = 0; return 1; }
    if (IS("AnimateElevator")) {
        int n = SV(5) > SV(6) ? SV(5) - SV(6) : SV(6) - SV(5);
        if (n > 8) n = 8;
        g->shake_ax = 0; g->shake_ay = 2; g->shake_n = 8 + n * 6; g->shake_dur = 3; g->shake_t = 0;
        game_play_se(g, 0x59);
        return 1;
    }
    if (IS("ShakeScreen")) { g->shake_ax = SV(5); g->shake_ay = SV(4); g->shake_n = SV(6); g->shake_dur = SV(7) ? SV(7) : 1; g->shake_t = 0; game_play_se(g, 0x52); return 1; }
    /* Seagallop ferry */
    if (IS("DrawSeagallopDestinationMenu")) {
        uint32_t t = symo(g, "sSeagallopDestStrings");
        const uint8_t *txt[8];
        uint8_t other[24], ex[24];
        int n = 0, i, dest, cnt;
        if (!t) return 1;
        if (SV(5) == 1) { dest = SV(4) < 5 ? 5 : 4; cnt = 3; } else { dest = 0; cnt = 4; }
        for (i = 0; i < cnt; dest++) {
            if (dest == 8) dest = 0;
            if (dest == SV(4)) continue;
            txt[n++] = rom_ptr(g, rom_u32(g->world->rom, t + (uint32_t)dest * 4)); i++;
        }
        copy_str(other, rom_sym_text(g, "gText_Other"), 24); copy_str(ex, rom_sym_text(g, "gOtherText_Exit"), 24);
        txt[n++] = other; txt[n++] = ex;
        for (i = 0; i < n; i++) if (!txt[i]) return 1;
        menu_open_choice(g, 17, 0, txt, NULL, n, 1);
        return 1;
    }
    if (IS("GetSelectedSeagallopDestination")) {
        unsigned r = RES, a = SV(4);
        if (r == 127) { *ret = 127; return 1; }
        if (SV(5) == 1) {
            if (r == 3) *ret = 254; else if (r == 4) *ret = 127;          /* SEAGALLOP_MORE */
            else if (r == 0) *ret = a > 4 ? 4 : 5; else if (r == 1) *ret = a > 5 ? 5 : 6; else *ret = a > 6 ? 6 : 7;
        } else *ret = r == 4 ? 254 : r == 5 ? 127 : r >= a ? r + 1 : r;
        return 1;
    }
    if (IS("GetSeagallopNumber")) {
        unsigned a = SV(4), d = SV(6);
        if (a == 8 || d == 8) *ret = 1; else if (a == 0 || d == 0) *ret = 7; else if (a == 9 || d == 9) *ret = 10;
        else if (a == 10 || d == 10) *ret = 12; else if ((a <= 3 && a >= 1) && (d <= 3 && d >= 1)) *ret = 5; else *ret = 10;
        if ((a >= 4 && a <= 7) && (d >= 4 && d <= 7)) *ret = 11;
        return 1;
    }
    if (IS("IsPlayerLeftOfVermilionSailor")) { *ret = cur_map(g) == MAP_VERMILION_CITY && g->x < 24; return 1; }
    if (IS("DoSeagallopFerryScene")) {
        uint32_t t = symo(g, "sSeag");
        unsigned d = SV(6) < 11 ? SV(6) : 0;
        if (t) { const uint8_t *p = g->world->rom->data + t + d * 4; game_warp(g, p[0], p[1], -1, p[2], p[3]); }
        return 1;
    }
    /* VS Seeker / rematches */
    if (IS("ShouldTryRematchBattle")) {
        int idx = rematch_index(g, (unsigned)g->last_trainer);
        *ret = idx >= 0 && (g->script.talk_obj >= 0 && g->script.talk_obj < 64 && g->rematch[g->script.talk_obj] ? 1 : flag_get(g, 0x500 + (unsigned)g->last_trainer));
        return 1;
    }
    if (IS("IsTrainerReadyForRematch")) { *ret = g->script.talk_obj >= 0 && g->script.talk_obj < 64 && g->rematch[g->script.talk_obj]; return 1; }
    if (IS("GetTrainerBattleMode")) { *ret = (unsigned)g->last_trainer_mode; return 1; }
    if (IS("Script_HasTrainerBeenFought")) { *ret = flag_get(g, 0x500 + SV(4)); return 1; }
    /* party / mon helpers */
    if (IS("DoesPlayerPartyContainSpecies")) { for (k = 0; k < g->save.nparty; k++) if (!g->save.party[k].is_egg && g->save.party[k].species == SV(4)) *ret = 1; return 1; }
    if (IS("GetPartyMonSpecies")) { *ret = sel_mon(g)->is_egg ? SPECIES_EGG : sel_mon(g)->species; return 1; }
    if (IS("PlayerPartyContainsSpeciesWithPlayerID")) {
        for (k = 0; k < g->save.nparty; k++) if (g->save.party[k].species == SV(4) && (g->save.party[k].ot_id & 0xFFFF) == g->save.trainer_id) *ret = 1;
        return 1;
    }
    if (IS("IsMonOTIDNotPlayers")) { RES = (sel_mon(g)->ot_id & 0xFFFF) != g->save.trainer_id || (sel_mon(g)->ot_id >> 16) != g->save.secret_id; *ret = RES; return 1; }
    if (IS("IsMonOTNameNotPlayers")) {
        uint8_t *a = sel_mon(g)->ot_name, *b = g->save.player_name;
        copy_str(g->str_var[0], a, 8);
        for (k = 0; k < 8 && a[k] == b[k] && a[k] != 0xFF; k++) ;
        *ret = !(k == 8 || (a[k] == 0xFF && b[k] == 0xFF));
        return 1;
    }
    if (IS("NameRaterWasNicknameChanged")) {
        uint8_t nm[16];
        mon_name(g->world, sel_mon(g), nm);
        copy_str(g->str_var[0], nm, 16);
        for (k = 0; k < 16 && nm[k] == g->str_var[2][k] && nm[k] != 0xFF; k++) ;
        *ret = !(k < 16 && nm[k] == 0xFF && g->str_var[2][k] == 0xFF);
        return 1;
    }
    if (IS("GetLeadMonFriendship")) {
        int f;
        for (k = 0; k < g->save.nparty && g->save.party[k].is_egg; k++) ;
        f = k < g->save.nparty ? g->save.party[k].friendship : 0;
        *ret = f == 255 ? 6 : f >= 200 ? 5 : f >= 150 ? 4 : f >= 100 ? 3 : f >= 50 ? 2 : f > 0 ? 1 : 0;
        return 1;
    }
    if (IS("IsThereRoomInAnyBoxForMorePokemon")) { int b, s; for (b = 0; b < 14; b++) for (s = 0; s < 30; s++) if (!g->save.box[b][s].species) *ret = 1; return 1; }
    if (IS("GetPCBoxToSendMon")) { *ret = (unsigned)g->save.cur_box; return 1; }
    if (IS("ShouldShowBoxWasFullMessage")) {
        int b = -1, s;
        if (flag_get(g, FLAG_SHOWN_BOX_WAS_FULL_MESSAGE)) return 1;
        for (s = 0; s < 30; s++) if (!g->save.box[g->save.cur_box][s].species) b = 0;
        if (b == 0) return 1;
        flag_set(g, FLAG_SHOWN_BOX_WAS_FULL_MESSAGE, 1);
        *ret = 1; return 1;
    }
    if (IS("IsBadEggInParty") || IS("DoesPartyHaveEnigmaBerry") || IS("IsWirelessAdapterConnected") || IS("ValidateSavedWonderCard") ||
        IS("BufferUnionRoomPlayerName") || IS("StickerManGetBragFlags") || IS("Script_HasEnoughBerryPowder") ||
        IS("Script_GetNumFansOfPlayerInTrainerFanClub") || IS("Script_IsFanClubMemberFanOfPlayer")) return 1;
    if (IS("IsPlayerNotInTrainerTowerLobby")) { *ret = cur_map(g) != MAP_TRAINER_TOWER_LOBBY; return 1; }
    if (IS("GetUnlockedSeviiAreas")) { for (k = 0; k < 7; k++) if (flag_get(g, FLAG_WORLD_MAP_ONE_ISLAND + k)) *ret |= 1u << k; return 1; }
    /* money */
    if (IS("IsEnoughForCostInVar0x8005")) { *ret = g->save.money >= SV(5); return 1; }
    if (IS("SubtractMoneyFromVar0x8005")) { g->save.money = g->save.money >= SV(5) ? g->save.money - SV(5) : 0; return 1; }
    if (IS("OverworldWhiteOutGetMoneyLoss")) { num_str(g->str_var[0], whiteout_money_loss(g)); return 1; }
    /* Pokédex */
    if (IS("IsNationalPokedexEnabled")) { *ret = flag_get(g, FLAG_SYS_NATIONAL_DEX) && g->save.vars[VAR_NATIONAL_DEX - 0x4000] == 0x6258; return 1; }
    if (IS("EnableNationalPokedex")) { flag_set(g, FLAG_SYS_NATIONAL_DEX, 1); g->save.vars[VAR_NATIONAL_DEX - 0x4000] = 0x6258; return 1; }
    if (IS("HasAllKantoMons") || IS("HasAllMons")) {
        int all = IS("HasAllMons"), n;
        *ret = 1;
        for (n = 1; n <= (all ? 386 : 151); n++) {
            unsigned sp;
            if (n == 151 || (all && (n == 249 || n == 250 || n == 251 || n == 385 || n == 386))) continue;
            sp = national_to_species(g->world, (unsigned)n);
            if (!(g->save.caught[sp >> 3] >> (sp & 7) & 1)) { *ret = 0; break; }
        }
        return 1;
    }
    if (IS("GetProfOaksRatingMessage")) {
        static const char *nm2[] = { "PokedexRating_Text_LessThan10", "PokedexRating_Text_LessThan20", "PokedexRating_Text_LessThan30",
            "PokedexRating_Text_LessThan40", "PokedexRating_Text_LessThan50", "PokedexRating_Text_LessThan60", "PokedexRating_Text_LessThan70",
            "PokedexRating_Text_LessThan80", "PokedexRating_Text_LessThan90", "PokedexRating_Text_LessThan100", "PokedexRating_Text_LessThan110",
            "PokedexRating_Text_LessThan120", "PokedexRating_Text_LessThan130", "PokedexRating_Text_LessThan140", "PokedexRating_Text_LessThan150",
            "PokedexRating_Text_Complete" };
        unsigned c = SV(4), i = c / 10;
        const uint8_t *t;
        int mew = g->save.caught[151 >> 3] >> (151 & 7) & 1;
        RES = 0;
        if (i > 14) i = 14;
        if ((c == 150 && !mew) || c >= 151) { i = 15; RES = 1; }
        t = rom_sym_text(g, nm2[i]);
        if (t) game_msg_show(g, t);
        return 1;
    }
    if (IS("SetPostgameFlags") || IS("SetUnlockedPokedexFlags")) return 1;
    /* field */
    if (IS("SetHiddenItemFlag")) { flag_set(g, SV(4), 1); return 1; }
    if (IS("ForcePlayerOntoBike")) { if (g->save.avatar == 0) g->save.avatar = 1; g->want_music = 0x12D; return 1; }
    if (IS("ForcePlayerToStartSurfing")) { g->save.avatar = 2; return 1; }
    if (IS("GetPlayerAvatarBike")) { *ret = g->save.avatar == 1 ? 2 : 0; return 1; }
    if (IS("GetMartClerkObjectId")) { *ret = cur_map(g) == MAP_PEWTER_CITY_MART ? 3 : 1; return 1; }
    if (IS("SetVermilionTrashCans")) {
        unsigned a = (unsigned)(rand() % 15) + 1, b = a;
        if (a == 1) b += rand() % 2 ? 5 : 1;
        else if (a <= 4) { int r = rand() % 3; b += r == 0 ? 1 : r == 1 ? 5 : (unsigned)-1; }
        else if (a == 5) { int r = rand() % 2; b += r ? 5 : (unsigned)-1; }
        else if (a <= 10) { int r = rand() % 4; b += r == 0 ? 1 : r == 1 ? 5 : r == 2 ? (unsigned)-1 : (unsigned)-5; }
        else if (a == 11) { int r = rand() % 2; b += r ? (unsigned)-5 : 1; }
        else if (a <= 14) { int r = rand() % 3; b += r == 0 ? 1 : r == 1 ? (unsigned)-1 : (unsigned)-5; }
        else { int r = rand() % 2; b += r ? (unsigned)-5 : (unsigned)-1; }
        SV(4) = (uint16_t)a; SV(5) = (uint16_t)b;
        return 1;
    }
    if (IS("BufferBigGuyOrBigGirlString")) { gen3_encode(g->save.gender ? DE(g, "großes Mädchen", "big girl") : DE(g, "großer Junge", "big guy"), g->str_var[0], 32); return 1; }
    if (IS("BufferSonOrDaughterString")) { gen3_encode(g->save.gender ? DE(g, "Sohn", "son") : DE(g, "Tochter", "daughter"), g->str_var[0], 32); return 1; }
    if (IS("DrawWholeMapView") || IS("SpawnCameraObject") || IS("RemoveCameraObject") || IS("PlayTrainerEncounterMusic") ||
        IS("SetUpTrainerMovement") || IS("ResetCyclingRoadChallengeData") || IS("FinishCyclingRoadChallenge") || IS("ShowTownMap") ||
        IS("UpdateLoreleiDollCollection") || IS("InitRoamer") || IS("DoPicboxCancel") ||
        IS("SetUsedPkmnCenterQuestLogEvent") || IS("QuestLog_CutRecording") || IS("SetQuestLogEvent") || IS("DoSSAnneDepartureCutscene") ||
        IS("BeginDeoxysPuzzle") || IS("ForceRestoreDiveRelatedData")) return 1;
    if (IS("RunMassageCooldownStepCounter")) { uint16_t *v = &g->save.vars[0x4059 - 0x4000]; if (*v < 500) (*v)++; return 1; }
    if (IS("SetIcefallCaveCrackedIceMetatiles")) { field_icefall_cracked(g); return 1; }
    if (IS("DaisyMassageServices")) { Mon *m = sel_mon(g); m->friendship = (uint8_t)(m->friendship + 3 > 255 ? 255 : m->friendship + 3); g->save.vars[0x4059 - 0x4000] = 0; return 1; }
    if (IS("LeadMonHasEffortRibbon")) return 1;
    if (IS("GiveLeadMonEffortRibbon")) return 1;
    if (IS("Field_AskSaveTheGame")) { memset(&g->ui, 0, sizeof g->ui); g->ui.mode = UI_SAVE_CONFIRM; return 1; }
    /* battles started by specials */
    if (IS("StartLegendaryBattle") || IS("StartScriptedWildBattle") || IS("StartRegiBattle") || IS("StartGroudonKyogreBattle") || IS("StartSouthernIslandBattle")) {
        g->battle_kind = IS("StartLegendaryBattle") ? BK_LEGENDARY : BK_NORMAL;
        battle_start_wild(g, (unsigned)g->script.wild_species, g->script.wild_level);
        return 1;
    }
    if (IS("StartOldManTutorialBattle")) { g->battle_kind = BK_OLD_MAN; battle_start_wild(g, SPECIES_WEEDLE, 5); return 1; }
    if (IS("StartMarowakBattle")) {
        g->battle_kind = bag_count(g, ITEM_SILPH_SCOPE) ? BK_GHOST_SEEN : BK_GHOST;
        battle_start_wild(g, SPECIES_MAROWAK, 30);
        return 1;
    }
    if (IS("RockSmashWildEncounter")) { *ret = field_rock_smash_encounter(g); return 1; }
    if (IS("StartRematchBattle")) {
        int idx = rematch_index(g, (unsigned)g->last_trainer);
        unsigned tid = idx >= 0 ? rematch_tier(g, idx, NULL) : 0;
        if (g->script.talk_obj >= 0 && g->script.talk_obj < 64) g->rematch[g->script.talk_obj] = 0;
        if (tid) battle_start_trainer(g, tid, g->last_trainer_defeat, 0);
        return 1;
    }
    if (IS("EnterHallOfFame")) {
        memset(&g->ui, 0, sizeof g->ui);
        g->ui.mode = UI_TRADE; g->ui.tr_idx = -1;
        game_set_music(g, 0x15E);
        if (g->fade) g->fade_dir = -2;
        return 1;
    }
    if (IS("DoCredits")) {
        memset(&g->ui, 0, sizeof g->ui);
        g->ui.mode = UI_TRADE; g->ui.tr_idx = -2;
        return 1;
    }
#undef IS
    return 0;
}

/* FR: highest party level x 4 x a factor for the number of badges, at most all the money. */
unsigned whiteout_money_loss(const Game *g)
{
    static const uint8_t mul[9] = { 2, 4, 6, 9, 12, 16, 20, 25, 30 };
    int k, top = 1;
    unsigned loss;
    for (k = 0; k < g->save.nparty; k++) if (!g->save.party[k].is_egg && g->save.party[k].level > top) top = g->save.party[k].level;
    loss = (unsigned)top * 4u * mul[count_badges(g)];
    return loss > g->save.money ? g->save.money : loss;
}

/* script commands that live here */
void specials_play_slots(Game *g, unsigned machine) { slots_open(g, machine); }
