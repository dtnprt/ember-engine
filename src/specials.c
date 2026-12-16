/* Script specials that are not part of the day care: move tutors (incl. Cape Brink), move relearner and
 * deleter, in-game trades, Game Corner (coins, slot machine), Safari Zone, elevators, the Seagallop ferry,
 * the VS Seeker and rematches, Hall of Fame, credits and assorted small helpers. Follows FR's sources;
 * all data (trades, texts, tables) is read from the ROM. */
#include "game.h"
#include "gamedata.h"
#include "frconst.h"
#include "mapids.h"
#include "ppu.h"
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
#define SV(n) (g->save.svars[(n) & 0x1F])
#define RES SV(0xD)

static const uint8_t *rom_sym_text(const Game *g, const char *n) { return game_text(g->world, n, 0); }
static void copy_str(uint8_t *dst, const uint8_t *src, int max)
{
    int k;
    for (k = 0; k < max - 1 && src && src[k] != 0xFF; k++) dst[k] = src[k];
    dst[k] = 0xFF;
}
static void num_str(uint8_t *dst, unsigned v) { char b[16]; snprintf(b, sizeof b, "%u", v); gen3_encode(b, dst, 16); }
static int cur_map(const Game *g) { return g->map.group << 8 | g->map.num; }
static Mon *sel_mon(Game *g) { return &g->save.party[SV(4) % 6]; }
static int count_badges(const Game *g) { int i, n = 0; for (i = 0; i < 8; i++) n += flag_get(g, sys_flag(g, SF_BADGE01 + i)); return n; }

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


static void trade_make_mon(Game *g, Mon *m, unsigned idx, int level)
{
    const TradeEntry *d = trade_data(g->world, idx);
    int k;
    unsigned sp;
    if (!d) return;
    sp = d->species;
    mon_create(g->world, m, sp, level, d->personality);
    for (k = 0; k < 6; k++) m->iv[k] = d->ivs[k];
    { SpeciesData sd; m->ability = (uint8_t)(d->second_ability && !species_data(g->world, sp, &sd) && sd.abilities[1] ? 1 : 0); }
    m->ot_id = d->ot_id;
    copy_str(m->nick, d->nick, 11);
    copy_str(m->ot_name, d->ot_name, 8);
    m->ot_gender = d->ot_gender;
    m->item = d->item;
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
    const TradeEntry *e = trade_data(g->world, idx);
    if (!e || slot >= g->save.nparty) return;
    memset(u, 0, sizeof *u);
    u->mode = UI_TRADE; u->tr_slot = slot; u->tr_idx = (int)idx;
    load_mon_pic(g->world, g->save.party[slot].species, 1, u->ev_pix[0], u->ev_pal[0]);
    load_mon_pic(g->world, e->species, 1, u->ev_pix[1], u->ev_pal[1]);
    game_set_music(g, 0x13A);      /* MUS_EVOLUTION as trade music stand-in */
}

/* co-op: the same scene with another player's Pokémon (tr_idx -3, the incoming one in pc_held) */
void specials_trade_mon(Game *g, int slot, const Mon *incoming)
{
    Ui *u = &g->ui;
    if (slot < 0 || slot >= g->save.nparty) return;
    memset(u, 0, sizeof *u);
    u->mode = UI_TRADE; u->tr_slot = slot; u->tr_idx = -3; u->pc_held = *incoming;
    load_mon_pic(g->world, g->save.party[slot].species, 1, u->ev_pix[0], u->ev_pal[0]);
    load_mon_pic(g->world, incoming->species, 1, u->ev_pix[1], u->ev_pal[1]);
    game_set_music(g, 0x13A);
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
            if (u->tr_idx == -3) m = u->pc_held;                   /* co-op: the other player's Pokémon */
            else trade_make_mon(g, &m, (unsigned)u->tr_idx, p->level);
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
        flag_set(g, sys_flag(g, SF_GAME_CLEAR), 1);
        g->save.game_stats[10]++;
        if (rom_family(g->world->rom) == FAM_RS) {                 /* RS GameClear: the credits follow at once */
            g->want_save = 1;
            u->mode = UI_TRADE; u->tr_idx = -2;
            return 1;
        }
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
static int credits_pages(const Game *g) { return game_text_count(g->world, "credits") / 2; }

static int credits_update(Game *g)
{
    Ui *u = &g->ui;
    u->lr_msg_t++;
    if (u->lr_msg_t > 180 || (g->pressed & BTN_A && u->lr_msg_t > 20)) { u->lr_stage++; u->lr_msg_t = 0; }
    if (u->lr_stage >= credits_pages(g) + 1) {
        memset(u, 0, sizeof *u);
        if (rom_family(g->world->rom) == FAM_RS) {                 /* back home: the respawn point set before GameClear */
            g->script.active = 0;
            game_warp(g, g->save.respawn_group, g->save.respawn_num, -1, g->save.respawn_x, g->save.respawn_y);
            game_set_music(g, g->map_music);
            return 0;
        }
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
    ui_fill(fb, 0xFF000000u);
    if (u->lr_stage < credits_pages(g)) {
        const uint8_t *ti = game_text(g->world, "credits", u->lr_stage * 2);
        const uint8_t *nm = game_text(g->world, "credits", u->lr_stage * 2 + 1);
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

/* ---- Hoenn wall clock (wallclock.c): StartWallClock sets the time, ScrSpecial_ViewWallClock shows it --------
   The face is BG3, the hands are rotated 64x64 sprites over it, the AM/PM disc a sprite behind it. The time set
   is kept as an offset from the host's local clock (RtcInitLocalTimeOffset). */
static struct { int set, h, m, period, dir, speed, mang, hang, ind[2], ask, cursor, closing, loaded; } CLK;
static Ppu clk_ppu;
static uint8_t *clk_sheet;

static long host_minutes(void)
{
    time_t t = time(NULL);
    struct tm *l = localtime(&t);
    long sec = l ? l->tm_hour * 3600L + l->tm_min * 60L + l->tm_sec : 0;
    return (long)((t - sec) / 86400) * 1440L + sec / 60;
}

long game_clock_minutes(const Game *g) { return host_minutes() + g->save.clock_ofs; }

static int clk_sin(const Game *g, int a)                              /* Sin2: the game's degree table, 4096 = 1 */
{
    uint32_t off = world_asset(g->world, "gSineDegreeTable");
    const Rom *r = g->world->assets;
    int v, m = ((a % 360) + 360) % 360;
    if (!off || off + 360 > r->size) return 0;
    v = (int16_t)(r->data[off + (m % 180) * 2] | r->data[off + (m % 180) * 2 + 1] << 8);
    return (m / 180) & 1 ? -v : v;
}

static void clk_from_rtc(Game *g)
{
    long t = game_clock_minutes(g) % 1440;
    if (t < 0) t += 1440;
    CLK.h = (int)(t / 60); CLK.m = (int)(t % 60);
    CLK.mang = CLK.m * 6; CLK.hang = (CLK.h % 12) * 30 + (CLK.m / 10) * 5;
    CLK.period = CLK.h <= 11 ? 0 : 1;
}

static void clock_open(Game *g, int set)
{
    const World *w = g->world;
    uint32_t gfx = world_asset(w, "gMiscClock_Gfx"), map = world_asset(w, set ? "gUnknown_08E954B0" : "gUnknown_08E95774");
    uint32_t pal = world_asset(w, SV(4) ? "gMiscClockFemale_Pal" : "gMiscClockMale_Pal"), opal = world_asset(w, "gMiscClockMale_Pal");
    uint32_t spr = world_asset(w, "ClockGfx_Misc");
    size_t n;
    memset(&CLK, 0, sizeof CLK);
    ppu_free(&clk_ppu); ppu_reset(&clk_ppu);
    free(clk_sheet); clk_sheet = NULL;
    if (gfx && map && pal && spr) {
        ppu_bg_tiles(&clk_ppu, 3, w->assets, gfx, 1);
        ppu_bg_map(&clk_ppu, 3, w->assets, map, 1, 0);
        clk_ppu.bg[3].on = 1; clk_ppu.bg[3].prio = 1;
        ppu_pal(&clk_ppu, 0, w->assets, pal, 16);
        ppu_pal(&clk_ppu, 256, w->assets, opal, 16);
        clk_sheet = ppu_lz(w->assets, spr, &n);
        CLK.loaded = clk_sheet != NULL;
    }
    CLK.set = set;
    if (set) { CLK.h = 10; CLK.m = 0; CLK.period = 0; CLK.mang = 0; CLK.hang = 300; CLK.ind[0] = 45; CLK.ind[1] = 90; }
    else { clk_from_rtc(g); CLK.ind[0] = CLK.period ? 90 : 45; CLK.ind[1] = CLK.period ? 135 : 90; }
    memset(&g->ui, 0, sizeof g->ui);
    game_msg_close(g);                                               /* the field (and its text window) is rebuilt after */
    g->ui.mode = UI_CLOCK;
    g->fade = 16; g->fade_dir = -1;                                  /* BeginNormalPaletteFade(16 -> 0) */
}

static int clk_new_angle(int a, int dir, int speed)                 /* CalcNewMinHandAngle */
{
    int d = speed > 60 ? 6 : speed > 30 ? 3 : speed > 10 ? 2 : 1;
    if (dir == 1) return a ? a - d : 360 - d;
    if (dir == 2) return a < 360 - d ? a + d : 0;
    return a;
}

static void clk_advance(int dir)                                    /* AdvanceClock + UpdateClockPeriod */
{
    if (dir == 1) {
        if (CLK.m > 0) { CLK.m--; return; }
        CLK.m = 59; CLK.h = CLK.h > 0 ? CLK.h - 1 : 23;
        if (CLK.h == 11) CLK.period = 0; else if (CLK.h == 23) CLK.period = 1;
    } else if (dir == 2) {
        if (CLK.m < 59) { CLK.m++; return; }
        CLK.m = 0; CLK.h = CLK.h < 23 ? CLK.h + 1 : 0;
        if (CLK.h == 0) CLK.period = 0; else if (CLK.h == 12) CLK.period = 1;
    }
}

static int clock_update(Game *g)
{
    if (CLK.closing) {
        if (g->fade < 16) return 1;
        memset(&g->ui, 0, sizeof g->ui);
        ppu_free(&clk_ppu); free(clk_sheet); clk_sheet = NULL;
        g->fade = 16; g->fade_dir = -1;                              /* back on the field: fade in */
        return 1;
    }
    if (g->fade_dir) return 1;                                       /* Task_SetClock1 / Task_ViewClock1 */
    if (CLK.set) {
        if (CLK.ask) {                                               /* Task_SetClock4 */
            if ((g->pressed & BTN_UP) && CLK.cursor) { CLK.cursor = 0; game_play_se(g, 5); }
            if ((g->pressed & BTN_DOWN) && !CLK.cursor) { CLK.cursor = 1; game_play_se(g, 5); }
            if ((g->pressed & BTN_A) && !CLK.cursor) {
                game_play_se(g, 5);
                g->save.clock_ofs = (int32_t)(CLK.h * 60 + CLK.m - host_minutes());   /* RtcInitLocalTimeOffset */
                g->save.clock_set = 1;
                CLK.closing = 1; g->fade_dir = 1;
            } else if (g->pressed & (BTN_A | BTN_B)) { game_play_se(g, 5); CLK.ask = 0; }
        } else if (CLK.mang % 6) {
            CLK.mang = clk_new_angle(CLK.mang, CLK.dir, CLK.speed);
        } else {                                                     /* Task_SetClock2 */
            CLK.mang = CLK.m * 6; CLK.hang = (CLK.h % 12) * 30 + (CLK.m / 10) * 5;
            if (g->pressed & BTN_A) { CLK.ask = 1; CLK.cursor = 0; }
            else {
                CLK.dir = (g->held & BTN_LEFT) ? 1 : 0;
                if (g->held & BTN_RIGHT) CLK.dir = 2;
                if (CLK.dir) {
                    if (CLK.speed < 0xFF) CLK.speed++;
                    CLK.mang = clk_new_angle(CLK.mang, CLK.dir, CLK.speed);
                    clk_advance(CLK.dir);
                } else CLK.speed = 0;
            }
        }
    } else {
        clk_from_rtc(g);
        if (g->pressed & (BTN_A | BTN_B)) { CLK.closing = 1; g->fade_dir = 1; }
    }
    /* SpriteCB_AMIndicator / SpriteCB_PMIndicator */
    if (CLK.period) {
        if (CLK.ind[0] >= 60 && CLK.ind[0] < 90) CLK.ind[0] += 5;
        if (CLK.ind[0] < 60) CLK.ind[0]++;
        if (CLK.ind[1] >= 105 && CLK.ind[1] < 135) CLK.ind[1] += 5;
        if (CLK.ind[1] < 105) CLK.ind[1]++;
    } else {
        if (CLK.ind[0] > 45 && CLK.ind[0] <= 75) CLK.ind[0] -= 5;
        if (CLK.ind[0] > 75) CLK.ind[0]--;
        if (CLK.ind[1] > 90 && CLK.ind[1] <= 120) CLK.ind[1] -= 5;
        if (CLK.ind[1] > 120) CLK.ind[1]--;
    }
    return 1;
}

/* sClockHandCoords: where each angle puts the centre of a hand sprite, relative to the clock's centre */
static void clk_hand_pos(const Game *g, int a, int *x, int *y)
{
    uint32_t off = world_asset(g->world, "sClockHandCoords");
    const Rom *r = g->world->assets;
    *x = *y = 0;
    if (!off || a < 0 || a >= 360 || off + 720 > r->size) return;
    *x = (int8_t)r->data[off + a * 2]; *y = (int8_t)r->data[off + a * 2 + 1];
}

static const uint8_t *asset_text(const Game *g, const char *n)
{
    uint32_t off = world_asset(g->world, n);
    return off && off < g->world->assets->size ? g->world->assets->data + off : NULL;
}

static void clock_render(Game *g, uint32_t *fb)
{
    Ppu *p = &clk_ppu;
    int k, o = 0;
    memset(p->obj, 0, sizeof p->obj);
    if (CLK.loaded) {
        int ang[2] = { CLK.mang, CLK.hang };
        for (k = 0; k < 2; k++) {                                    /* minute hand (tile 0), hour hand (tile 64) */
            PpuObj *ob = ppu_obj(p, o++);
            int s = clk_sin(g, ang[k]) / 16, c = clk_sin(g, ang[k] + 90) / 16, hx, hy;
            clk_hand_pos(g, ang[k], &hx, &hy);
            ob->on = 1; ob->prio = 1; ob->pal = 0; ob->w = ob->h = 64; ob->sheet = clk_sheet; ob->tile = k ? 64 : 0;
            ob->x = 120 + hx - 32; ob->y = 80 + hy - 32;
            ob->affine = 1; ob->pa = c; ob->pb = s; ob->pc = -s; ob->pd = c;
        }
        for (k = 0; k < 2; k++) {                                    /* AM (tile 132) and PM (tile 128) behind the face */
            PpuObj *ob = ppu_obj(p, o++);
            ob->on = 1; ob->prio = 2; ob->pal = 0; ob->w = ob->h = 16; ob->sheet = clk_sheet; ob->tile = k ? 128 : 132;
            ob->x = 120 + clk_sin(g, CLK.ind[k] + 90) * 30 / 4096 - 8; ob->y = 80 + clk_sin(g, CLK.ind[k]) * 30 / 4096 - 8;
        }
    }
    ppu_step(p);
    ppu_render(p, fb, fb_stride);
    if (CLK.ask) {                                                   /* Task_SetClock3 */
        const uint8_t *q = asset_text(g, "gOtherText_CorrectTimePrompt");
        ui_box(fb, 16, 128, 208, 32);
        if (q) ui_text(g, fb, 24, 136, q, UI_FG, UI_SH);
        ui_box(fb, 184, 64, 56, 48);
        ui_text_s(g, fb, 200, 72, DE(g, "JA", "YES"), UI_FG, UI_SH);
        ui_text_s(g, fb, 200, 88, DE(g, "NEIN", "NO"), UI_FG, UI_SH);
        ui_cursor(fb, 190, 76 + CLK.cursor * 16);
    }
}

/* ---- Hoenn: small field specials (field_specials.c, tv.c) ------------------------------------------------------ */
static struct { int on, t, n, x, y; unsigned tile[2]; } PCB;          /* DoPCTurnOnEffect: five blinks, 6 frames apart */

static void pc_tiles(Game *g, unsigned *on, unsigned *off, int *x, int *y)
{
    static const unsigned tiles[3][2] = { { 0x005, 0x004 }, { 0x27F, 0x25A }, { 0x27E, 0x259 } };   /* Building, Brendan's, May's */
    unsigned k = g->save.svars[4] < 3 ? g->save.svars[4] : 0;
    *on = tiles[k][0]; *off = tiles[k][1];
    *x = g->x + (g->facing == DIR_WEST ? -1 : g->facing == DIR_EAST ? 1 : 0);
    *y = g->y + (g->facing == DIR_SOUTH ? 0 : -1);
}
static void set_mt(Game *g, int x, int y, unsigned mt)
{
    if (x >= 0 && y >= 0 && x < g->map.w && y < g->map.h) {
        uint16_t *c = &g->map.grid[y * g->map.w + x];
        *c = (uint16_t)((*c & 0xF000) | (mt & 0x3FF) | 0xC00);
    }
}
void specials_field_update(Game *g)
{
    if (!PCB.on || ++PCB.t < 6) return;
    PCB.t = 0;
    set_mt(g, PCB.x, PCB.y, PCB.tile[PCB.n & 1]);
    if (++PCB.n == 5) PCB.on = 0;
}
static void copy_asset_str(Game *g, const char *n, uint8_t *out)
{
    const uint8_t *t = asset_text(g, n);
    int k = 0;
    if (t) while (k < 31 && t[k] != 0xFF) { out[k] = t[k]; k++; }
    out[k] = 0xFF;
}

/* ---- Hoenn: Mauville gym, the electric barriers (field_specials.c: MauvilleGymSpecial1..3) ---------------------
   The floor switches sit at 0,9 / 8,11 / 4,15 (Emerald: four, 0,15 / 4,12 / 3,9 / 8,9); a switch flips every beam of the puzzle area (x 0..8, y 5..16):
   on beams block (collision), off beams don't, the poles light up with them. */
static void put_mt(Game *g, int x, int y, unsigned mt, int solid)
{
    if (x >= 0 && y >= 0 && x < g->map.w && y < g->map.h) {
        uint16_t *c = &g->map.grid[y * g->map.w + x];
        *c = (uint16_t)((*c & 0xF000) | (mt & 0x3FF) | (solid ? 0xC00 : 0));
    }
}
static unsigned mt_at(const Game *g, int x, int y)
{
    return x >= 0 && y >= 0 && x < g->map.w && y < g->map.h ? g->map.grid[y * g->map.w + x] & 0x3FFu : 0;
}
/* Petalburg gym: the sliding doors of room VAR_0x8004 (SetPetalburgGymDoorTiles); the slide is instant here */
static void petalburg_gym_doors(Game *g, unsigned room, unsigned mt)
{
    static const uint8_t door[9][4] = { {0}, {1, 104, 7, 104}, {1, 78, 7, 78}, {1, 91, 7, 91}, {7, 39, 0, 0},
                                        {1, 52, 7, 52}, {1, 65, 0, 0}, {7, 13, 0, 0}, {1, 26, 0, 0} };
    static const uint8_t two[9] = { 0, 1, 1, 1, 0, 1, 0, 0, 0 };
    int i;
    if (room < 1 || room > 8) return;
    for (i = 0; i <= two[room]; i++) {
        put_mt(g, door[room][i * 2], door[room][i * 2 + 1], mt, 1);
        put_mt(g, door[room][i * 2], door[room][i * 2 + 1] + 1, mt + 8, 1);
    }
}

static void mauville_gym(Game *g, int which)
{
    static const uint8_t sw_rs[3][2] = { { 0, 9 }, { 8, 11 }, { 4, 15 } };
    static const uint8_t sw_e[4][2] = { { 0, 15 }, { 4, 12 }, { 3, 9 }, { 8, 9 } };   /* Emerald: four switches */
    int em = rom_family(g->world->rom) == FAM_E, nsw = em ? 4 : 3;
    const uint8_t (*sw)[2] = em ? sw_e : sw_rs;
    /* from, to, solid: MauvilleGymSpecial2 (toggle) */
    static const uint16_t flip[][3] = {
        { 0x220, 0x230, 0 }, { 0x221, 0x231, 0 }, { 0x228, 0x238, 0 }, { 0x229, 0x239, 0 },
        { 0x230, 0x220, 0 }, { 0x231, 0x221, 0 }, { 0x238, 0x228, 1 }, { 0x239, 0x229, 1 },
        { 0x222, 0x232, 0 }, { 0x223, 0x233, 0 }, { 0x22A, 0x23A, 0 }, { 0x22B, 0x23B, 0 },
        { 0x232, 0x222, 0 }, { 0x233, 0x223, 0 }, { 0x23A, 0x22A, 1 }, { 0x23B, 0x22B, 1 },
        { 0x240, 0x242, 1 }, { 0x248, 0x21A, 0 }, { 0x241, 0x243, 1 }, { 0x249, 0x21A, 0 },
        { 0x242, 0x240, 1 }, { 0x243, 0x241, 1 }, { 0x251, 0x250, 1 }, { 0x250, 0x251, 0 } };
    /* MauvilleGymSpecial3: everything off */
    static const uint16_t off[][3] = {
        { 0x220, 0x230, 0 }, { 0x221, 0x231, 0 }, { 0x228, 0x238, 0 }, { 0x229, 0x239, 0 },
        { 0x222, 0x232, 0 }, { 0x223, 0x233, 0 }, { 0x22A, 0x23A, 0 }, { 0x22B, 0x23B, 0 },
        { 0x240, 0x242, 1 }, { 0x241, 0x243, 1 }, { 0x248, 0x21A, 0 }, { 0x249, 0x21A, 0 }, { 0x250, 0x251, 0 } };
    int i, x, y, k;
    if (which == 1) {
        for (i = 0; i < nsw; i++) put_mt(g, sw[i][0], sw[i][1], i == g->save.svars[4] ? 0x206 : 0x205, 0);
        return;
    }
    if (which == 3) for (i = 0; i < nsw; i++) put_mt(g, sw[i][0], sw[i][1], 0x206, 0);
    for (y = 5; y < 17; y++)
        for (x = 0; x < 9; x++) {
            unsigned m = mt_at(g, x, y);
            if (which == 2) {
                if (m == 0x21A) { put_mt(g, x, y, mt_at(g, x, y - 1) == 0x240 ? 0x248 : 0x249, 1); continue; }
                for (k = 0; k < (int)(sizeof flip / sizeof *flip); k++) if (flip[k][0] == m) { put_mt(g, x, y, flip[k][1], flip[k][2]); break; }
            } else {
                for (k = 0; k < (int)(sizeof off / sizeof *off); k++) if (off[k][0] == m) { put_mt(g, x, y, off[k][1], off[k][2]); break; }
            }
        }
}

/* ---- Hoenn: Wally's catching tutorial (field_specials.c, load_save.c, battle_setup.c) ---------------------- */
static Mon party_backup[6];
static int nparty_backup;

/* ---- Hoenn: choosing the starter in Birch's bag (starter_choose.c, ScrSpecial_ChooseStarter) ------------------
   Bag and grass backgrounds, three bobbing Poké Balls with a pointing hand, a darkened label with the category and
   name; A zooms the Pokémon out of its ball in a white circle, "Do you choose this POKéMON?". Then the starter
   joins at level 5 and the first battle starts (CB2_GiveStarter). */
enum { SPECIES_POOCHYENA_RS = 286, VAR_STARTER_MON_RS = 0x4023 };
static struct { int sel, stage, hand_t, ball_t, zoom, cx, cy, cs, ms, cursor, closing, loaded; } ST;
static Ppu st_ppu;
static uint8_t *st_arrow, *st_circle, st_mon[64 * 32];

static const uint8_t *asset_bytes(const Game *g, const char *n, size_t need)
{
    uint32_t off = world_asset(g->world, n);
    return off && off + need <= g->world->assets->size ? g->world->assets->data + off : NULL;
}
static unsigned starter_species(const Game *g, int k)
{
    const uint8_t *t = asset_bytes(g, "sStarterMons", 6);
    return t ? (unsigned)(t[k * 2] | t[k * 2 + 1] << 8) : 0;
}
static void st_xy(const Game *g, const char *tab, int k, int *x, int *y)
{
    const uint8_t *t = asset_bytes(g, tab, 8);
    *x = t ? t[k * 2] : 0; *y = t ? t[k * 2 + 1] : 0;
}
static int st_sin(const Game *g, int i, int amp)                    /* Sin(index, amplitude): gSineTable, 256 = 1 */
{
    const uint8_t *t = asset_bytes(g, "gSineTable", 512);
    return t ? amp * (int16_t)(t[(i & 255) * 2] | t[(i & 255) * 2 + 1] << 8) / 256 : 0;
}

static void starter_open(Game *g)
{
    const World *w = g->world;
    size_t n;
    uint32_t help = world_asset(w, "gBirchHelpGfx"), bag = world_asset(w, "gBirchBagTilemap"), grass = world_asset(w, "gBirchGrassTilemap");
    uint32_t pal = world_asset(w, "gBirchBagGrassPal"), apal = world_asset(w, "gBirchBallarrow_Pal"), cpal = world_asset(w, "gBirchCircle_Pal");
    uint32_t arrow = world_asset(w, "gBirchBallarrow_Gfx"), circle = world_asset(w, "gBirchCircle_Gfx");
    memset(&ST, 0, sizeof ST);
    ppu_free(&st_ppu); ppu_reset(&st_ppu);
    free(st_arrow); free(st_circle); st_arrow = st_circle = NULL;
    if (help && bag && grass && pal && apal && cpal && arrow && circle) {
        ppu_bg_tiles(&st_ppu, 2, w->assets, help, 1); ppu_bg_map(&st_ppu, 2, w->assets, bag, 1, 0);
        ppu_bg_tiles(&st_ppu, 3, w->assets, help, 1); ppu_bg_map(&st_ppu, 3, w->assets, grass, 1, 0);
        st_ppu.bg[2].on = st_ppu.bg[3].on = 1; st_ppu.bg[2].prio = 2; st_ppu.bg[3].prio = 3;
        ppu_pal(&st_ppu, 0, w->assets, pal, 32);
        ppu_pal(&st_ppu, 256, w->assets, apal, 16); ppu_pal(&st_ppu, 272, w->assets, cpal, 16);
        st_arrow = ppu_lz(w->assets, arrow, &n); st_circle = ppu_lz(w->assets, circle, &n);
        ST.loaded = st_arrow && st_circle;
    }
    ST.sel = 1;
    memset(&g->ui, 0, sizeof g->ui);
    game_msg_close(g);
    g->ui.mode = UI_STARTER;
    g->fade = 16; g->fade_dir = -1;
}

static void starter_pick_anim(Game *g)                               /* A: the Pokémon comes out in its circle */
{
    uint8_t pix[64 * 64]; uint32_t pal[16];
    uint16_t p15[16];
    int k, x, y;
    memset(st_mon, 0, sizeof st_mon);
    if (!load_mon_pic(g->world, starter_species(g, ST.sel), 1, pix, pal)) {
        for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {          /* 8bpp picture -> 4bpp 1D sprite tiles */
            int t = (y / 8) * 8 + x / 8, o = t * 32 + (y % 8) * 4 + (x % 8) / 2;
            st_mon[o] |= (uint8_t)((pix[y * 64 + x] & 15) << ((x & 1) * 4));
        }
        for (k = 0; k < 16; k++) p15[k] = (uint16_t)(((pal[k] >> 3) & 31) | ((pal[k] >> 11) & 31) << 5 | ((pal[k] >> 19) & 31) << 10);
        ppu_pal_raw(&st_ppu, 288, p15, 16);
    }
    st_xy(g, "gStarterChoose_PokeballCoords", ST.sel, &ST.cx, &ST.cy);
    ST.cs = 20; ST.ms = 16; ST.zoom = 0;
    ST.stage = 1;
}

static int starter_update(Game *g)
{
    if (ST.closing) {
        unsigned sp = starter_species(g, ST.sel);
        memset(&g->ui, 0, sizeof g->ui);
        ppu_free(&st_ppu); free(st_arrow); free(st_circle); st_arrow = st_circle = NULL;
        g->save.svars[0xD] = (uint16_t)ST.sel;                       /* VAR_RESULT */
        var_set(g, VAR_STARTER_MON_RS, (unsigned)ST.sel);            /* CB2_GiveStarter */
        game_give_mon(g, sp, 5);
        g->battle_kind = BK_FIRST;                                   /* CB2_StartFirstBattle: Poochyena, level 2 */
        battle_start_wild(g, SPECIES_POOCHYENA_RS, 2);
        g->fade = 0; g->fade_dir = 0;
        return 1;
    }
    if (g->fade_dir) return 1;
    ST.hand_t = (ST.hand_t + 4) & 255; ST.ball_t++;
    switch (ST.stage) {
    case 0:                                                          /* Task_StarterChoose2 */
        if (g->pressed & BTN_A) starter_pick_anim(g);
        else if ((g->pressed & BTN_LEFT) && ST.sel > 0) { ST.sel--; ST.ball_t = 0; }
        else if ((g->pressed & BTN_RIGHT) && ST.sel < 2) { ST.sel++; ST.ball_t = 0; }
        break;
    case 1:                                                          /* zoom and move to the top centre (Task_StarterChoose3) */
        if (ST.zoom < 15) { ST.zoom++; ST.cs += 20; ST.ms += 16; }
        ST.cx += ST.cx > 120 ? -4 : ST.cx < 120 ? 4 : 0;
        ST.cy += ST.cy > 64 ? -2 : ST.cy < 64 ? 2 : 0;
        if (ST.zoom == 15 && ST.cx == 120 && ST.cy == 64) {          /* Task_StarterChoose4 */
            g->cry = (int)starter_species(g, ST.sel);
            ST.stage = 2; ST.cursor = 0;
        }
        break;
    case 2:                                                          /* Task_StarterChoose5 */
        if ((g->pressed & BTN_UP) && ST.cursor) { ST.cursor = 0; game_play_se(g, 5); }
        if ((g->pressed & BTN_DOWN) && !ST.cursor) { ST.cursor = 1; game_play_se(g, 5); }
        if ((g->pressed & BTN_A) && !ST.cursor) { game_play_se(g, 5); ST.closing = 1; }
        else if (g->pressed & (BTN_A | BTN_B)) { game_play_se(g, 5); ST.stage = 0; }
        break;
    }
    return 1;
}

static void ui_text_lines(Game *g, uint32_t *fb, int x, int y, const uint8_t *t)   /* 0xFE: next line */
{
    uint8_t line[96];
    int n = 0;
    for (;; t++) {
        if (*t == 0xFE || *t == 0xFF || n == 95) { line[n] = 0xFF; ui_text(g, fb, x, y, line, UI_FG, UI_SH); if (*t == 0xFF || n == 95) return; y += 16; n = 0; }
        else line[n++] = *t;
    }
}

static void starter_render(Game *g, uint32_t *fb)
{
    Ppu *p = &st_ppu;
    int k, o = 0, x, y, lx, ly;
    const uint8_t *t;
    memset(p->obj, 0, sizeof p->obj);
    p->win_on[0] = 0; p->bld = BLD_NONE;
    if (ST.loaded) {
        if (ST.stage >= 1) {                                         /* the Pokémon (in front) and its circle */
            PpuObj *m = ppu_obj(p, o++), *c = ppu_obj(p, o++);
            m->on = 1; m->prio = 0; m->pal = 2; m->w = m->h = 64; m->sheet = st_mon; m->tile = 0;
            m->x = ST.cx - 32; m->y = ST.cy - 32; ppu_obj_scale(m, ST.ms, ST.ms);
            c->on = 1; c->prio = 1; c->pal = 1; c->w = c->h = 64; c->sheet = st_circle; c->tile = 0;
            c->dbl = 1; c->x = ST.cx - 64; c->y = ST.cy - 64; ppu_obj_scale(c, ST.cs, ST.cs);
        }
        {                                                            /* the hand (sub_810A62C) */
            PpuObj *h = ppu_obj(p, o++);
            st_xy(g, "gUnknown_083F76E4", ST.sel, &x, &y);
            h->on = 1; h->prio = 1; h->pal = 0; h->w = h->h = 32; h->sheet = st_arrow; h->tile = 48;
            h->x = x - 16; h->y = y + st_sin(g, ST.hand_t, 8) - 16;
        }
        for (k = 0; k < 3; k++) {                                    /* the balls; the chosen one wobbles (gSpriteAnim_83F76FC) */
            static const int seq[17][2] = { {16,4},{0,4},{32,4},{0,4},{16,4},{0,4},{32,4},{0,4},{0,32},{16,8},{0,8},{32,8},{0,8},{16,8},{0,8},{32,8},{0,8} };
            PpuObj *b = ppu_obj(p, o++);
            int tile = 0;
            if (k == ST.sel) { int i, tt = ST.ball_t % 128; for (i = 0; i < 17; i++) { if (tt < seq[i][1]) { tile = seq[i][0]; break; } tt -= seq[i][1]; } }
            st_xy(g, "gStarterChoose_PokeballCoords", k, &x, &y);
            b->on = 1; b->prio = 1; b->pal = 0; b->w = b->h = 32; b->sheet = st_arrow; b->tile = tile;
            b->x = x - 16; b->y = y - 16;
        }
        if (ST.stage == 0) {                                         /* label window: everything but BG0 darkened (BLDY 7) */
            st_xy(g, "gStarterChoose_LabelCoords", ST.sel, &lx, &ly);
            p->win_on[0] = 1; p->win_l[0] = lx * 8 + 4; p->win_r[0] = (lx + 13) * 8 + 4; p->win_t[0] = ly * 8; p->win_b[0] = (ly + 4) * 8;
            p->winin[0] = 0x3F; p->winout = 0x1F;
            p->bld = BLD_DARK; p->t1 = 0x3E; p->evy = 7;
        }
    }
    ppu_step(p);
    ppu_render(p, fb, fb_stride);
    if (ST.stage == 0) {
        const DexEntry *de = dex_entry(g->world, species_to_national(g->world, starter_species(g, ST.sel)));
        uint8_t nm[16], cat[32];
        int n = 0;
        st_xy(g, "gStarterChoose_LabelCoords", ST.sel, &lx, &ly);
        if (de) { for (; n < 12 && de->category[n] != 0xFF; n++) cat[n] = de->category[n]; }
        if (!ui_de(g) && (t = asset_text(g, "gOtherText_Poke"))) { cat[n++] = 0; while (*t != 0xFF && n < 30) cat[n++] = *t++; }
        cat[n] = 0xFF;
        species_name(g->world, starter_species(g, ST.sel), nm);
        x = lx * 8 + (112 - text_width(g, cat)) / 2;
        ui_text(g, fb, x, ly * 8 + 1, cat, 0xFFF8F8F8u, 0xFF606060u);
        x = lx * 8 + (112 - text_width(g, nm)) / 2;
        ui_text(g, fb, x, (ly + 2) * 8 + 1, nm, 0xFFF8F8F8u, 0xFF606060u);
    }
    if (ST.stage != 1) {                                             /* the text window (2,14)-(27,19) */
        t = asset_text(g, ST.stage == 2 ? "gOtherText_DoYouChoosePoke" : "gOtherText_BirchInTrouble");
        ui_box(fb, 16, 112, 208, 48);
        if (t) ui_text_lines(g, fb, 24, 120, t);
    }
    if (ST.stage == 2) {                                             /* DisplayYesNoMenu(21, 7) */
        ui_box(fb, 168, 56, 56, 48);
        ui_text_s(g, fb, 184, 64, DE(g, "JA", "YES"), UI_FG, UI_SH);
        ui_text_s(g, fb, 184, 80, DE(g, "NEIN", "NO"), UI_FG, UI_SH);
        ui_cursor(fb, 174, 68 + ST.cursor * 16);
    }
}

/* UI_TRADE also hosts the Hall of Fame (tr_idx = -1) and the credits (tr_idx = -2). */
int specials_ui_update(Game *g)
{
    if (g->ui.mode == UI_SLOTS) return slots_update(g);
    if (g->ui.mode == UI_CLOCK) return clock_update(g);
    if (g->ui.mode == UI_STARTER) return starter_update(g);
    if (g->ui.tr_idx == -1) return hof_update(g);
    if (g->ui.tr_idx == -2) return credits_update(g);
    return trade_update(g);
}

void specials_ui_render(Game *g, uint32_t *fb)
{
    if (g->ui.mode == UI_SLOTS) { slots_render(g, fb); return; }
    if (g->ui.mode == UI_CLOCK) { clock_render(g, fb); return; }
    if (g->ui.mode == UI_STARTER) { starter_render(g, fb); return; }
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

static uint32_t script_sym(const Game *g, const char *n) { return world_script(g->world, n); }

int safari_step(Game *g)
{
    if (!flag_get(g, sys_flag(g, SF_SAFARI_MODE))) return 0;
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
    const RematchEntry *e;
    int i;
    for (i = 0; (e = rematch_data(g->world, i)) != NULL; i++) if (e->trainers[0] == tid) return i;
    return -1;
}

static unsigned rematch_tier(const Game *g, int idx, int *tier_out)
{
    const RematchEntry *e = rematch_data(g->world, idx);
    int j;
    if (!e) { if (tier_out) *tier_out = 0; return 0; }
    for (j = 1; j < 6; j++) {
        unsigned id = e->trainers[j];
        if (id == 0) break;
        if (id == SKIP_ID) continue;
        if (flag_get(g, 0x500 + id)) continue;
        break;
    }
    j--;
    while (j > 0) { if (e->trainers[j] != SKIP_ID) break; j--; }
    if (tier_out) *tier_out = j;
    return j > 0 ? e->trainers[j] : 0;
}

static unsigned obj_trainer_id(const Game *g, int i)
{
    const Rom *r = g->world->code;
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
    unsigned nat = species_to_national(g->world, species), i;
    const DexEntry *de = nat ? dex_entry(g->world, nat) : NULL;
    unsigned h = de ? de->height : 10;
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
    if (IS("ScrSpecial_RockSmashWildEncounter")) { g->save.svars[0xD] = (uint16_t)field_rock_smash_encounter(g); *ret = g->save.svars[0xD]; return 1; }   /* sets VAR_RESULT itself */
    if (IS("TryUpdateRusturfTunnelState")) {                     /* a rock in Rusturf Tunnel smashed: Wanda's boyfriend gets through */
        *ret = 0;
        if (!flag_get(g, 199) && g->map.group == 24 && g->map.num == 4) {
            if (flag_get(g, 931)) { var_set(g, 0x409A, 4); *ret = 1; }
            else if (flag_get(g, 932)) { var_set(g, 0x409A, 5); *ret = 1; }
        }
        return 1;
    }
    if (IS("GabbyAndTyGetBattleNum")) { *ret = 0; return 1; }   /* TV: Gabby and Ty have not filmed a battle yet (M7) */
    if (IS("CableCarWarp")) { *ret = 0; return 1; }              /* CableCar below picks the station from VAR_0x8004 */
    if (IS("CableCar")) {                                        /* the ride itself (cable_car.c) is a scene: M6; warp now */
        int down = g->save.svars[4] != 0;                        /* 0: up to Mt. Chimney, 1: down to Route 112 */
        game_warp(g, 19, down ? 0 : 1, -1, 6, 4);                /* MAP_ROUTE112_CABLE_CAR_STATION 0x1300 / MAP_MT_CHIMNEY_CABLE_CAR_STATION 0x1301 */
        *ret = 0; return 1;
    }
    if (IS("PetalburgGymOpenDoorsInstantly") || IS("PetalburgGymSlideOpenDoors")) { petalburg_gym_doors(g, g->save.svars[4], 0x21C); *ret = 0; return 1; }
    if (IS("SetRoute119Weather") || IS("SetRoute123Weather")) { *ret = 0; return 1; }   /* the map's own weather already cycles (field_weather) */
    if (IS("UpdateCyclingRoadState")) {                       /* left the Cycling Road challenge: drop its state */
        if (rom_family(g->world->rom) != FAM_FRLG && (var_value(g, 0x40A9) == 2 || var_value(g, 0x40A9) == 3)) var_set(g, 0x40A9, 0);
        *ret = 0; return 1;
    }
    if (IS("MauvilleGymSpecial1")) { mauville_gym(g, 1); *ret = 0; return 1; }
    if (IS("MauvilleGymSpecial2")) { mauville_gym(g, 2); *ret = 0; return 1; }
    if (IS("MauvilleGymSpecial3")) { mauville_gym(g, 3); *ret = 0; return 1; }
    if (IS("SavePlayerParty")) { memcpy(party_backup, g->save.party, sizeof party_backup); nparty_backup = g->save.nparty; *ret = 0; return 1; }
    if (IS("LoadPlayerParty")) { memcpy(g->save.party, party_backup, sizeof party_backup); g->save.nparty = nparty_backup; *ret = 0; return 1; }
    if (IS("PutZigzagoonInPlayerParty")) {                       /* Norman's ZIGZAGOON, level 7, TACKLE only */
        Mon *m = &g->save.party[0];
        MoveData md;
        mon_create(g->world, m, 288, 7, 0x20);
        m->ability = 1;
        memset(m->moves, 0, sizeof m->moves); memset(m->pp, 0, sizeof m->pp);
        m->moves[0] = 33; if (!move_data(g->world, 33, &md)) m->pp[0] = md.pp;
        *ret = 0; return 1;
    }
    if (IS("ScrSpecial_StartWallyTutorialBattle")) { g->battle_kind = BK_WALLY; battle_start_wild(g, 392, 5); *ret = 0; return 1; }   /* a male RALTS */
    if (IS("InitBirchState")) { var_set(g, 0x4049, 0); *ret = 0; return 1; }   /* VAR_BIRCH_STATE */
    if (IS("GetPlayerBigGuyGirlString")) { if (g->save.divers) gen3_encode(DE(g, "großes Kind", "big kid"), g->str_var[0], 32); else copy_asset_str(g, g->save.gender ? "gOtherText_BigGirl" : "gOtherText_BigGuy", g->str_var[0]); *ret = 0; return 1; }
    if (IS("GetRivalSonDaughterString")) { copy_asset_str(g, g->save.gender ? "gOtherText_Son" : "gOtherText_Daughter", g->str_var[0]); *ret = 0; return 1; }
    if (IS("DoPCTurnOnEffect")) { unsigned on, off; pc_tiles(g, &on, &off, &PCB.x, &PCB.y); PCB.tile[0] = on; PCB.tile[1] = off; PCB.on = 1; PCB.t = 0; PCB.n = 0; *ret = 0; return 1; }
    if (IS("DoPCTurnOffEffect")) { unsigned on, off; int x, y; pc_tiles(g, &on, &off, &x, &y); PCB.on = 0; set_mt(g, x, y, off); *ret = 0; return 1; }
    if (IS("TurnOffTVScreen")) {
        int x, y;
        for (y = 0; y < g->map.h; y++) for (x = 0; x < g->map.w; x++) if (game_behavior_at(g, x, y) == 0x86) set_mt(g, x, y, 0x002);
        *ret = 0; return 1;
    }
    if (IS("ScrSpecial_ChooseStarter")) { starter_open(g); return 1; }
    /* Emerald's Match Call tutorial in Rustboro: the start menu with POKéNAV picked (its index 3), then the
       PokéNav, closed at once (no PokéNav screens yet) */
    if (IS("ScriptMenu_CreateStartMenuForPokenavTutorial")) { g->save.svars[0xD] = 3; *ret = 3; return 1; }
    if (IS("OpenPokenavForTutorial")) { *ret = 0; return 1; }
    if (IS("StartWallClock")) { clock_open(g, 1); return 1; }
    if (IS("ScrSpecial_ViewWallClock")) { clock_open(g, 0); return 1; }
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
        const TradeEntry *d = trade_data(g->world, SV(4));
        if (!d) return 1;
        buf_mon_species(g, 0, d->wanted);
        buf_mon_species(g, 1, d->species);
        *ret = d->wanted;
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
        flag_set(g, sys_flag(g, SF_SAFARI_MODE), 1);
        g->save.safari_balls = 30; g->save.safari_steps = 600;
        return 1;
    }
    if (IS("ExitSafariMode")) { flag_set(g, sys_flag(g, SF_SAFARI_MODE), 0); g->save.safari_balls = 0; g->save.safari_steps = 0; return 1; }
    /* elevators */
    if (IS("GetElevatorFloor")) { g->save.vars[VAR_ELEVATOR_FLOOR - 0x4000] = (uint16_t)(elevator_floor(g) & 0xFF); return 1; }
    if (IS("InitElevatorFloorSelectMenuPos")) { *ret = (unsigned)(elevator_floor(g) >> 8); return 1; }
    if (IS("DrawElevatorCurrentFloorWindow")) {
        const uint8_t *t = game_text(g->world, "elevator_floors", SV(5));
        g->floor_box = 1; g->floor_name[0] = 0xFF;
        if (t) copy_str(g->floor_name, t, 16);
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
    if (IS("ShakeCamera")) { g->shake_ax = SV(5); g->shake_ay = SV(4); g->shake_n = 8; g->shake_dur = 5; g->shake_t = 0; game_play_se(g, 0x52); return 1; }   /* RS: 8 swings, 5 frames each */
    if (IS("WaitWeather")) return 1;                                     /* weather changes at once */
    if (IS("sub_80818A4") || IS("sub_80818FC")) return 1;                /* RS: the orb's flash (TODO: the screen effect) */
    if (IS("ShakeScreen")) { g->shake_ax = SV(5); g->shake_ay = SV(4); g->shake_n = SV(6); g->shake_dur = SV(7) ? SV(7) : 1; g->shake_t = 0; game_play_se(g, 0x52); return 1; }
    /* Seagallop ferry */
    if (IS("DrawSeagallopDestinationMenu")) {
        const uint8_t *txt[8];
        uint8_t other[24], ex[24];
        int n = 0, i, dest, cnt;
        if (!game_text_count(g->world, "seagallop_destinations")) return 1;
        if (SV(5) == 1) { dest = SV(4) < 5 ? 5 : 4; cnt = 3; } else { dest = 0; cnt = 4; }
        for (i = 0; i < cnt; dest++) {
            if (dest == 8) dest = 0;
            if (dest == SV(4)) continue;
            txt[n++] = game_text(g->world, "seagallop_destinations", dest); i++;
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
        uint32_t t = world_asset(g->world, "sSeag");
        unsigned d = SV(6) < 11 ? SV(6) : 0;
        if (t && t + d * 4 + 4 <= g->world->assets->size) { const uint8_t *p = g->world->assets->data + t + d * 4; game_warp(g, p[0], p[1], -1, p[2], p[3]); }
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
    if (IS("BufferBigGuyOrBigGirlString")) { gen3_encode(g->save.divers ? DE(g, "großes Kind", "big kid") : g->save.gender ? DE(g, "großes Mädchen", "big girl") : DE(g, "großer Junge", "big guy"), g->str_var[0], 32); return 1; }
    if (IS("BufferSonOrDaughterString")) { gen3_encode(g->save.gender ? DE(g, "Sohn", "son") : DE(g, "Tochter", "daughter"), g->str_var[0], 32); return 1; }
    if (IS("DrawWholeMapView") || IS("SpawnCameraObject") || IS("RemoveCameraObject") || IS("PlayTrainerEncounterMusic") ||
        IS("SetUpTrainerMovement") || IS("ResetCyclingRoadChallengeData") || IS("FinishCyclingRoadChallenge") || IS("ShowTownMap") ||
        IS("UpdateLoreleiDollCollection") || IS("InitRoamer") || IS("DoPicboxCancel") ||
        IS("SetUsedPkmnCenterQuestLogEvent") || IS("QuestLog_CutRecording") || IS("SetQuestLogEvent") || IS("DoSSAnneDepartureCutscene") ||
        IS("BeginDeoxysPuzzle") || IS("ForceRestoreDiveRelatedData")) return 1;
    if (IS("RunMassageCooldownStepCounter")) { uint16_t *v = &g->save.vars[0x4059 - 0x4000]; if (*v < 500) (*v)++; return 1; }
    if (IS("SetIcefallCaveCrackedIceMetatiles")) { field_icefall_cracked(g); return 1; }
    if (IS("SetSootopolisGymCrackedIceMetatiles")) { field_soot_ice_redraw(g); return 1; }
    if (IS("DaisyMassageServices")) { Mon *m = sel_mon(g); m->friendship = (uint8_t)(m->friendship + 3 > 255 ? 255 : m->friendship + 3); g->save.vars[0x4059 - 0x4000] = 0; return 1; }
    if (IS("LeadMonHasEffortRibbon")) return 1;
    if (IS("GiveLeadMonEffortRibbon")) return 1;
    if (IS("Field_AskSaveTheGame")) { memset(&g->ui, 0, sizeof g->ui); g->ui.mode = UI_SAVE_CONFIRM; return 1; }
    /* battles started by specials */
    if (IS("StartLegendaryBattle") || IS("StartScriptedWildBattle") || IS("StartRegiBattle") || IS("StartGroudonKyogreBattle") || IS("StartSouthernIslandBattle") ||
        IS("ScrSpecial_StartGroudonKyogreBattle") || IS("ScrSpecial_StartRegiBattle") || IS("ScrSpecial_StartRayquazaBattle") || IS("ScrSpecial_StartSouthernIslandBattle")) {
        g->battle_kind = IS("StartLegendaryBattle") ? BK_LEGENDARY : BK_NORMAL;
        battle_start_wild(g, (unsigned)g->script.wild_species, g->script.wild_level);
        return 1;
    }
    if (IS("StorePlayerCoordsInVars")) { g->save.svars[4] = (uint16_t)g->x; g->save.svars[5] = (uint16_t)g->y; *ret = 0; return 1; }
    /* Emerald's Space Center: Steven's multi battle against Maxie and Tabitha; played here as a double battle with
       the player's own party (no partner yet) */
    if (IS("ChooseHalfPartyForBattle")) { g->save.svars[0xD] = 1; *ret = 1; return 1; }
    if (IS("ReducePlayerPartyToSelectedMons")) { *ret = 0; return 1; }
    if (IS("DoSpecialTrainerBattle") && g->save.svars[4] == 8) {         /* SPECIAL_BATTLE_STEVEN */
        g->last_trainer_mode = 3;                                        /* the script goes on after the battle */
        battle_start_trainers(g, 734, 514, 0, 0);                        /* TRAINER_MAXIE_MOSSDEEP, TRAINER_TABITHA_MOSSDEEP */
        *ret = 0; return 1;
    }
    if (IS("CallFrontierUtilFunc")) {                                    /* SAVE_PARTY follows a special battle: B_OUTCOME into VAR_RESULT */
        if (g->save.svars[4] == 6) g->save.svars[0xD] = g->bt.outcome == 0 ? 1 : 2;
        *ret = 0; return 1;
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
    if (IS("EnterHallOfFame") || IS("GameClear")) {                       /* RS GameClear: Hall of Fame, then credits */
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
