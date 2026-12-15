/* Battle screen: playing the event list, the player's action menus (singles and doubles), Safari menu,
 * party / bag / target selection, in-battle move learning and post-battle evolution, and drawing. */
#include "game.h"
#include "battle_int.h"
#include "frconst.h"
#include "bstrings.h"
#include "lz77.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- pictures --------------------------------------------------------------------------------------- */

static void decode_pal(const uint8_t *raw, uint32_t *pal)
{
    int i;
    for (i = 0; i < 16; i++) {
        unsigned c = raw[i * 2] | raw[i * 2 + 1] << 8;
        pal[i] = 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
    }
}

static void decode_64(const uint8_t *raw, uint8_t *pix)
{
    int t, px;
    for (t = 0; t < 64; t++)
        for (px = 0; px < 64; px++) {
            int tx = t & 7, ty = t >> 3, x = px & 7, y = px >> 3;
            uint8_t v = raw[t * 32 + (y * 8 + x) / 2];
            pix[(ty * 8 + y) * 64 + tx * 8 + x] = (x & 1) ? v >> 4 : v & 15;
        }
}

/* Loads a 64x64 picture + palette given table entries {ptr,...} (8 bytes each). */
int load_pic_tables(const World *w, uint32_t pic_tbl, uint32_t pal_tbl, unsigned idx, uint8_t *pix, uint32_t *pal)
{
    const Rom *r = w->assets;
    uint32_t o;
    size_t n;
    uint8_t *raw;
    memset(pix, 0, 64 * 64);
    if (!pic_tbl || !pal_tbl) return -1;
    o = rom_u32(r, pic_tbl + idx * 8);
    if ((o >> 24) != 8 || (o & 0xFFFFFF) >= r->size) return -1;
    o &= 0xFFFFFF;
    if (r->data[o] == 0x10) {
        raw = lz77_decompress(r->data + o, r->size - o, &n);
        if (!raw || n < 2048) { free(raw); return -1; }
        decode_64(raw, pix);
        free(raw);
    } else if (o + 2048 <= r->size) decode_64(r->data + o, pix);
    o = rom_u32(r, pal_tbl + idx * 8);
    if ((o >> 24) != 8 || (o & 0xFFFFFF) >= r->size) return -1;
    o &= 0xFFFFFF;
    if (r->data[o] == 0x10) {
        raw = lz77_decompress(r->data + o, r->size - o, &n);
        if (raw && n >= 32) decode_pal(raw, pal);
        free(raw);
    } else if (o + 32 <= r->size) decode_pal(r->data + o, pal);
    return 0;
}

int load_mon_pic(const World *w, unsigned species, int front, uint8_t *pix, uint32_t *pal)
{
    uint32_t pt = world_asset(w, front ? "gMonFrontPicTable" : "gMonBackPicTable");
    uint32_t pa = world_asset(w, "gMonPaletteTable");
    return load_pic_tables(w, pt, pa, species, pix, pal);
}

/* ---- events -------------------------------------------------------------------------------------------- */

static void enter_choice(Game *g);

static void begin_event(Game *g)
{
    Battle *b = &g->bt;
    BtEvent *e = &b->ev[b->cur_ev];
    int s;
    for (s = 0; s < 4; s++) {
        if (e->present[s] && e->species[s] && e->species[s] != b->pic_species[s]) bt_load_pic(g, s, e->species[s]);
        if (e->species[s] != b->species[s] || !b->present[s]) b->shown_hp[s] = e->hp[s];   /* a new mon came out */
        b->hp[s] = e->hp[s]; b->maxhp[s] = e->maxhp[s] ? e->maxhp[s] : 1; b->species[s] = e->species[s];
        b->level[s] = e->level[s]; b->status[s] = e->status[s]; b->present[s] = e->present[s];
        if (b->shown_hp[s] > b->maxhp[s]) b->shown_hp[s] = b->maxhp[s];
    }
    if (e->ball >= 0) b->hidden_foe = 1;
    if (e->ball == -2) b->hidden_foe = 0;
    if (e->cry) g->cry = e->cry;
    if (e->sound) game_play_se(g, e->sound);
    if (e->hit >= 0) { b->hit_b = e->hit; b->hit_t = 24; }
    if (e->music && !(e->music & 0x10000)) {                     /* 0x10000: player vs player, the other side's music */
        int m = e->music & 0xFFFF;
        if (m == 257 || m == 258 || m == 264) game_play_fanfare(g, m);
        else g->want_music = m;
    }
    b->ball_t = 0;
    if (e->learn_slot > 0) {
        learn_open(g, e->learn_slot - 1, e->learn_move, LEARN_LEVEL, 0);
        b->phase = BP_LEARN;
        g->msg.state = MSG_IDLE;
        return;
    }
    if (e->text[0] != 0xFF) game_msg_show(g, e->text); else g->msg.state = MSG_DONE;
    b->wait = 0;
}

static int hp_settled(Game *g) { int s; for (s = 0; s < 4; s++) if (g->bt.shown_hp[s] != g->bt.hp[s]) return 0; return 1; }

static void start_events(Game *g) { Battle *b = &g->bt; b->phase = BP_EVENTS; b->cur_ev = -1; g->msg.state = MSG_IDLE; }

/* ---- action choice ---------------------------------------------------------------------------------------- */

static int locked_in(Game *g, int at)
{
    Battler *x = &g->bt.bt[at];
    return x->charge_move || x->lock || x->uproar || (x->rollout && x->rollout < 5) || x->bide || x->recharge;
}

static void prompt(Game *g)
{
    Battle *b = &g->bt;
    uint8_t t[96], nm[16];
    int k, x = 0, line = 0, n = 0;
    char tmp[40];
    memset(g->msg.surf, 1, sizeof g->msg.surf);
    if (b->kind == BK_SAFARI) {
        n = 0; snprintf(tmp, sizeof tmp, "%s", TX(g, "Was wird\n", "What will\n"));
        { int l = gen3_encode(tmp, t, sizeof t); n = l; }
        { int l; uint8_t q[40]; l = gen3_encode(TX(g, " tun?", " do?"), q, sizeof q);
          int j; for (j = 0; g->save.player_name[j] != 0xFF && j < 8; j++) t[n++] = g->save.player_name[j];
          memcpy(t + n, q, (size_t)l); n += l; }
    } else {
        int l = gen3_encode(TX(g, "Was soll\n", "What will\n"), t, sizeof t), j;
        n = l;
        mon_name(g->world, bmon(g, b->cur_b), nm);
        for (j = 0; nm[j] != 0xFF && j < 11; j++) t[n++] = nm[j];
        l = gen3_encode(TX(g, " tun?", " do?"), t + n, sizeof t - (size_t)n); n += l;
    }
    t[n] = 0xFF;
    for (k = 0; t[k] != 0xFF; k++) {
        if (t[k] == 0xFE) { line++; x = 0; continue; }
        x += text_draw_glyph(&g->text, g->msg.surf, MSG_W, x, line * 16, t[k], 1, 2, 3);
    }
    g->msg.state = MSG_DONE;
}

/* next player battler that needs an action, from `from`; -1 when all are chosen */
static int next_chooser(Game *g, int from)
{
    Battle *b = &g->bt;
    int i;
    for (i = from; i < 4; i += 2) {
        if (!b_alive(g, i)) { b->bt[i].action = ACT_NONE; continue; }
        if (locked_in(g, i)) { b->bt[i].action = ACT_MOVE; b->bt[i].act_move = b->bt[i].lock_move; continue; }
        return i;
        if (!b->dbl) break;
    }
    return -1;
}

/* ---- player vs player: each side chooses, the challenger's game plays the step when both have ---------- */

static void wait_msg(Game *g)
{
    uint8_t t[96];
    const uint8_t *nm = g->link_peer ? g->link_peer->save.player_name : NULL;
    int n = gen3_encode(TX(g, "Warte auf ", "Waiting for "), t, sizeof t), j, k, x = 0;
    for (j = 0; nm && nm[j] != 0xFF && j < 10; j++) t[n++] = nm[j];
    n += gen3_encode("...", t + n, sizeof t - (size_t)n);
    t[n] = 0xFF;
    memset(g->msg.surf, 1, sizeof g->msg.surf);
    for (k = 0; t[k] != 0xFF; k++) x += text_draw_glyph(&g->text, g->msg.surf, MSG_W, x, 0, t[k], 1, 2, 3);
    g->msg.state = MSG_DONE;
}

/* this side is done (actions in bt[0] / bt[2], replacements in pvp_pick): hand them over and wait */
static void pvp_submit(Game *g)
{
    Battle *b = &g->bt;
    int s;
    b->pvp_wait = 1; b->phase = BP_WAIT;
    wait_msg(g);
    if (b->pvp == 2 && g->link_peer) {
        Battle *a = &g->link_peer->bt;
        for (s = 0; s < 4; s += 2) {
            Battler *x = &b->bt[s], *y = &a->bt[s ^ 1];
            y->action = x->action; y->act_move = x->act_move; y->act_slot = x->act_slot; y->act_item = x->act_item;
            y->act_switch = x->act_switch; y->act_target = x->act_target >= 0 ? x->act_target ^ 1 : x->act_target;
            if (b->pvp_pick[s] >= 0) a->pvp_pick[s ^ 1] = b->pvp_pick[s];
        }
    }
}

/* both sides have chosen: play the step (a Baton Pass replacement, replacements, or a turn) and show it on both */
static void pvp_commit(Game *g)
{
    Battle *b = &g->bt;
    Game *p = g->link_peer;
    int i, any = 0;
    b->pvp_wait = p->bt.pvp_wait = 0;
    if (b->baton_pending >= 0) {
        int c = b->pvp_pick[b->baton_pending];
        if (c < 0) c = b->bt[b->baton_pending].party;
        bt_resume_turn(g, c);
    } else {
        for (i = 0; i < 4; i++) if (b->need_replace[i]) any = 1;
        if (any) {
            b->nev = 0; b->cur_ev = -1;
            for (i = 0; i < 4; i++) {
                if (b->need_replace[i] && b->pvp_pick[i] >= 0) bt_replace_fainted(g, i, b->pvp_pick[i]);
                b->need_replace[i] = 0;
            }
            bt_after_replacements(g);
        } else bt_run_turn(g);
    }
    for (i = 0; i < 4; i++) b->pvp_pick[i] = -1;
    bt_pvp_mirror(p, g);
    start_events(g); start_events(p);
}

static void go_turn(Game *g)
{
    if (g->bt.pvp) { pvp_submit(g); return; }
    bt_run_turn(g);
    start_events(g);
}

static void choose_from(Game *g, int from)
{
    Battle *b = &g->bt;
    int c = (b->kind == BK_SAFARI || b->kind == BK_OLD_MAN || b->kind == BK_WALLY) ? (from == 0 ? 0 : -1) : next_chooser(g, from);
    if (!b->dbl && from > 0) c = -1;
    if (c < 0) { go_turn(g); return; }
    b->cur_b = c;
    if (b->kind == BK_OLD_MAN) { b->bt[0].action = ACT_ITEM; go_turn(g); return; }
    if (b->kind == BK_WALLY) {                                    /* WallyHandleActions: TACKLE, then a POKé BALL */
        Battler *x = &b->bt[0];
        if (b->turn == 0) { x->action = ACT_MOVE; x->act_slot = 0; x->act_move = b_moves(g, 0)[0]; x->act_target = 1; }
        else x->action = ACT_ITEM;
        go_turn(g); return;
    }
    b->phase = BP_MENU; b->cursor = 0;
    prompt(g);
}

static int slot_taken(Game *g, int k);
static int first_pickable(Game *g)
{
    int k;
    for (k = 0; k < g->save.nparty; k++) { Mon *m = &g->save.party[k]; if (m->hp && !m->is_egg && !slot_taken(g, k)) return k; }
    return 0;
}

static void enter_choice(Game *g)
{
    Battle *b = &g->bt;
    int i;
    if (b->pvp) {                                                 /* only this side's battlers; the other player chooses its own */
        int any = 0;
        if (b->baton_pending >= 0) {
            if ((b->baton_pending & 1) || b->pvp_pick[b->baton_pending] >= 0) { pvp_submit(g); return; }
            b->phase = BP_PARTY; b->forced_switch = 2; b->cur_b = b->baton_pending; b->sub_cursor = first_pickable(g); b->move_cursor = 0; return;
        }
        for (i = 0; i < 4; i++) if (b->need_replace[i]) any = 1;
        if (any) {
            for (i = 0; i < 4; i += 2) if (b->need_replace[i] && b->pvp_pick[i] < 0) { b->phase = BP_PARTY; b->forced_switch = 1; b->cur_b = i; b->sub_cursor = first_pickable(g); b->move_cursor = 0; return; }
            pvp_submit(g); return;
        }
        for (i = 0; i < 4; i += 2) b->bt[i].action = ACT_NONE;
        choose_from(g, 0);
        return;
    }
    if (b->baton_pending >= 0) { b->phase = BP_PARTY; b->forced_switch = 2; b->cur_b = b->baton_pending; b->sub_cursor = first_pickable(g); b->move_cursor = 0; return; }
    for (i = 0; i < 4; i += 2) if (b->need_replace[i]) { b->phase = BP_PARTY; b->forced_switch = 1; b->cur_b = i; b->sub_cursor = first_pickable(g); b->move_cursor = 0; return; }
    for (i = 0; i < 4; i++) b->bt[i].action = ACT_NONE;
    choose_from(g, 0);
}

static void after_choice(Game *g)
{
    Battle *b = &g->bt;
    game_msg_close(g);
    choose_from(g, b->cur_b + 2);
}

static void set_move(Game *g, int slot, int target)
{
    Battler *x = &g->bt.bt[g->bt.cur_b];
    x->action = ACT_MOVE; x->act_slot = slot; x->act_move = slot >= 0 ? b_moves(g, g->bt.cur_b)[slot] : MOVE_STRUGGLE; x->act_target = target;
    after_choice(g);
}

/* show a one-off message, then come back to the move list */
static void flash_msg(Game *g)
{
    Battle *b = &g->bt;
    b->pending_menu = BP_MOVES;
    b->cur_ev = 0;
    b->phase = BP_EVENTS;
    begin_event(g);
}

static int target_list(Game *g, int *out)
{
    int n = 0, at = g->bt.cur_b, k;
    static const int order[4] = { 1, 3, 2, 0 };
    for (k = 0; k < 4; k++) { int t = order[k]; if (t != at && b_alive(g, t)) out[n++] = t; }
    return n;
}

/* ---- update -------------------------------------------------------------------------------------------- */

static void bmenu_update(Game *g)
{
    Battle *b = &g->bt;
    if (g->pressed & BTN_LEFT && (b->cursor & 1)) { b->cursor &= ~1; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_RIGHT && !(b->cursor & 1)) { b->cursor |= 1; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_UP && (b->cursor & 2)) { b->cursor &= ~2; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_DOWN && !(b->cursor & 2)) { b->cursor |= 2; game_play_se(g, SE_SELECT); }
    if ((g->pressed & BTN_B) && b->dbl && b->cur_b == 2 && b->kind != BK_SAFARI) {
        int f = next_chooser(g, 0);
        if (f == 0) { game_play_se(g, SE_SELECT); b->cur_b = 0; b->bt[0].action = ACT_NONE; b->cursor = 0; prompt(g); }
        return;
    }
    if (!(g->pressed & BTN_A)) return;
    game_play_se(g, SE_SELECT);
    if (b->kind == BK_SAFARI) {
        static const int acts[4] = { ACT_SAFARI_BALL, ACT_SAFARI_BAIT, ACT_SAFARI_ROCK, ACT_SAFARI_GO };
        b->bt[0].action = acts[b->cursor];
        go_turn(g);
        return;
    }
    switch (b->cursor) {
    case 0: {
        Battler *x = &b->bt[b->cur_b];
        int k;
        if (!any_move_usable(g, b->cur_b)) { set_move(g, -1, -1); return; }
        if (x->encore_t) { for (k = 0; k < 4; k++) if (b_moves(g, b->cur_b)[k] == x->encore_move) { set_move(g, k, bt_default_target(g, b->cur_b, x->encore_move)); return; } }
        b->phase = BP_MOVES;
        if (!b_moves(g, b->cur_b)[b->move_cursor]) b->move_cursor = 0;
        break; }
    case 1:
        if (b->kind == BK_LINK) {                          /* co-op battles: no items, as in link battles */
            b->nev = 0;
            bt_msg(g, STRINGID_ITEMSCANTBEUSEDNOW);
            b->pending_menu = BP_MENU; b->cur_ev = 0; b->phase = BP_EVENTS; begin_event(g);
            break;
        }
        b->phase = BP_BAG; b->sub_cursor = 0; b->move_cursor = 0; break;
    case 2: b->phase = BP_PARTY; b->forced_switch = 0; b->sub_cursor = b->bt[b->cur_b].party; b->move_cursor = 0; break;
    default:
        if (b->dbl && b->cur_b == 2) { b->bt[2].action = ACT_NONE; after_choice(g); break; }
        b->bt[b->cur_b].action = ACT_RUN;
        if (b->trainer) {                                  /* no message turn: show it and return to the menu */
            b->nev = 0;
            bt_msg(g, 225);
            b->pending_menu = BP_MENU; b->cur_ev = 0; b->phase = BP_EVENTS; begin_event(g);
            break;
        }
        go_turn(g);
        break;
    }
}

static void moves_update(Game *g)
{
    Battle *b = &g->bt;
    uint16_t *mv = b_moves(g, b->cur_b);
    int c0 = b->move_cursor;
    if (g->pressed & BTN_LEFT) b->move_cursor &= ~1;
    if (g->pressed & BTN_RIGHT) b->move_cursor |= 1;
    if (g->pressed & BTN_UP) b->move_cursor &= ~2;
    if (g->pressed & BTN_DOWN) b->move_cursor |= 2;
    if (!mv[b->move_cursor]) b->move_cursor = c0;
    if (c0 != b->move_cursor) game_play_se(g, SE_SELECT);
    if (g->pressed & BTN_B) { game_play_se(g, SE_SELECT); b->phase = BP_MENU; prompt(g); return; }
    if (g->pressed & BTN_A) {
        int c = b->move_cursor;
        game_play_se(g, SE_SELECT);
        if (!move_usable(g, b->cur_b, c, 1)) { b->nev = 0; move_usable(g, b->cur_b, c, 0); if (b->nev) flash_msg(g); return; }
        if (bt_needs_target(g, b->cur_b, mv[c])) { b->phase = BP_TARGET; b->sub_cursor = 0; return; }
        set_move(g, c, bt_default_target(g, b->cur_b, mv[c]));
    }
}

static void target_update(Game *g)
{
    Battle *b = &g->bt;
    int tl[4], n = target_list(g, tl);
    if (g->pressed & (BTN_UP | BTN_LEFT) && b->sub_cursor > 0) { b->sub_cursor--; game_play_se(g, SE_SELECT); }
    if (g->pressed & (BTN_DOWN | BTN_RIGHT) && b->sub_cursor < n - 1) { b->sub_cursor++; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_B) { game_play_se(g, SE_SELECT); b->phase = BP_MOVES; return; }
    if ((g->pressed & BTN_A) && n) { game_play_se(g, SE_SELECT); set_move(g, b->move_cursor, tl[b->sub_cursor]); }
}

static int slot_taken(Game *g, int k)
{
    Battle *b = &g->bt;
    int i;
    for (i = 0; i < 4; i += 2) {
        if (b->bt[i].in && b->bt[i].party == k && bmon(g, i)->hp) return 1;
        if (i != b->cur_b && b->bt[i].action == ACT_SWITCH && b->bt[i].act_switch == k) return 1;
        if (b->pvp && i != b->cur_b && b->pvp_pick[i] == k) return 1;
    }
    return 0;
}

static void party_update(Game *g)
{
    Battle *b = &g->bt;
    int c = b->sub_cursor, n = g->save.nparty, from_bag = b->move_cursor == 100, forced = b->forced_switch;
    if (g->pressed & BTN_UP) { c = c == 6 ? n - 1 : c - 1; if (c < 0) c = forced ? n - 1 : 6; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_DOWN) { c = c == 6 ? 0 : c + 1; if (c >= n && c != 6) c = forced ? 0 : 6; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_LEFT && c > 0 && c < 6) { c = 0; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_RIGHT && c == 0 && n > 1) { c = 1; game_play_se(g, SE_SELECT); }
    b->sub_cursor = c;
    if (((g->pressed & BTN_B) || ((g->pressed & BTN_A) && c == 6)) && !forced) {
        game_play_se(g, SE_SELECT);
        if (from_bag) { b->phase = BP_BAG; b->move_cursor = 0; b->sub_cursor = 0; } else { b->phase = BP_MENU; prompt(g); }
        return;
    }
    if (!(g->pressed & BTN_A) || c >= n) return;
    game_play_se(g, SE_SELECT);
    if (from_bag) {
        Battler *x = &b->bt[b->cur_b];
        uint8_t msg[96];
        Mon tmp = g->save.party[c];
        b->move_cursor = 0;
        if (!item_use_on_mon(g, (unsigned)b->bag_item, &tmp, msg)) {             /* dry run */
            b->nev = 0; bt_say(g, "Das hätte keine Wirkung.", "It won't have any effect.");
            b->pending_menu = BP_MENU; b->cur_ev = 0; b->phase = BP_EVENTS; begin_event(g);
            return;
        }
        x->action = ACT_ITEM; x->act_item = b->bag_item; x->act_slot = c;
        after_choice(g);
        return;
    }
    {
        Mon *m = &g->save.party[c];
        if (!m->hp || m->is_egg || slot_taken(g, c)) { game_play_se(g, 7); return; }
    }
    if (b->pvp && forced) {                                    /* player vs player: note it, the step runs when both have chosen */
        b->pvp_pick[b->cur_b] = c;
        b->forced_switch = 0;
        enter_choice(g);
        return;
    }
    if (forced == 2) { b->forced_switch = 0; bt_resume_turn(g, c); start_events(g); return; }
    if (forced == 1) {
        int i, more = 0;
        b->nev = 0; b->cur_ev = -1;
        bt_replace_fainted(g, b->cur_b, c);
        for (i = 0; i < 4; i += 2) if (b->need_replace[i]) more = 1;
        if (more) {                                           /* the other position: pick right away */
            for (i = 0; i < 4; i += 2) if (b->need_replace[i]) b->cur_b = i;
            b->sub_cursor = 0;
            if (player_reserve(g) == 0) { for (i = 0; i < 4; i++) b->need_replace[i] = 0; more = 0; }
            else { b->sub_cursor = first_pickable(g); return; }
        }
        b->forced_switch = 0;
        bt_after_replacements(g);
        start_events(g);
        return;
    }
    if (!can_switch_out(g, b->cur_b, 1)) {
        b->nev = 0;
        bt_say(g, "Austausch nicht möglich!", "It can't be switched out!");
        b->pending_menu = BP_MENU; b->cur_ev = 0; b->phase = BP_EVENTS; begin_event(g);
        return;
    }
    b->bt[b->cur_b].action = ACT_SWITCH; b->bt[b->cur_b].act_switch = c;
    after_choice(g);
}

static void bag_update(Game *g)
{
    Battle *b = &g->bt;
    int idx[BAG_SLOTS], n = menu_bag_list(g, 9, idx, BAG_SLOTS);
    if (g->pressed & BTN_UP && b->sub_cursor > 0) { b->sub_cursor--; game_play_se(g, SE_SELECT); }
    if (g->pressed & BTN_DOWN && b->sub_cursor < n) { b->sub_cursor++; game_play_se(g, SE_SELECT); }
    if (b->sub_cursor < b->move_cursor) b->move_cursor = b->sub_cursor;
    if (b->sub_cursor >= b->move_cursor + 7) b->move_cursor = b->sub_cursor - 6;
    if (g->pressed & BTN_B || ((g->pressed & BTN_A) && b->sub_cursor >= n)) { game_play_se(g, SE_SELECT); b->move_cursor = 0; b->phase = BP_MENU; prompt(g); return; }
    if (g->pressed & BTN_A) {
        unsigned item = g->save.bag[idx[b->sub_cursor]].id;
        Battler *x = &b->bt[b->cur_b];
        game_play_se(g, SE_SELECT);
        b->move_cursor = 0;
        if (item_is_ball(item)) {
            if (b->dbl && b->trainer == 0) {}
            x->action = ACT_ITEM; x->act_item = (int)item; x->act_slot = -1;
            after_choice(g);
        } else if (item_is_medicine(item)) { b->bag_item = (int)item; b->move_cursor = 100; b->phase = BP_PARTY; b->forced_switch = 0; b->sub_cursor = x->party; }
        else { x->action = ACT_ITEM; x->act_item = (int)item; x->act_slot = x->party; after_choice(g); }
    }
}

static void evolve_next(Game *g)
{
    Battle *b = &g->bt;
    int k;
    if (b->outcome != 1) for (k = 0; k < g->save.nparty; k++) {
        unsigned t;
        if (!b->leveled[k] || !g->save.party[k].hp) continue;
        b->leveled[k] = 0;
        t = evolution_by_level(g, &g->save.party[k]);
        if (t) { evolve_open(g, k, t, 1); b->phase = BP_EVOLVE; return; }
    }
    bt_finish(g);
}

void battle_update(Game *g, unsigned buttons)
{
    Battle *b = &g->bt;
    int s;
    g->frame++;
    g->save.play_frames++;
    g->pressed = buttons & ~g->prev_buttons; g->prev_buttons = buttons; g->held = buttons;
    b->ball_t++;
    if (b->hit_t > 0) b->hit_t--;
    for (s = 0; s < 4; s++) {                                   /* HP bar animation */
        int step = b->maxhp[s] > 96 ? (b->maxhp[s] + 47) / 48 : 1;
        if (b->shown_hp[s] > b->hp[s]) b->shown_hp[s] = (int16_t)(b->shown_hp[s] - b->hp[s] < step ? b->hp[s] : b->shown_hp[s] - step);
        else if (b->shown_hp[s] < b->hp[s]) b->shown_hp[s] = (int16_t)(b->hp[s] - b->shown_hp[s] < step ? b->hp[s] : b->shown_hp[s] + step);
    }
    if (b->pvp == 1 && b->pvp_wait && g->link_peer && g->link_peer->bt.pvp_wait) pvp_commit(g);
    switch (b->phase) {
    case BP_WAIT: break;
    case BP_EVENTS:
        if (b->cur_ev < 0 || g->msg.state == MSG_IDLE) {
            b->cur_ev++;
            if (b->cur_ev >= b->nev) {
                if (b->pending_menu) { int pm = b->pending_menu; b->pending_menu = 0; b->phase = pm; if (pm == BP_MENU) prompt(g); else game_msg_close(g); break; }
                if (b->nev && b->ev[b->nev - 1].end) { b->phase = BP_END; b->wait = 0; break; }
                enter_choice(g); break;
            }
            begin_event(g);
            break;
        }
        game_msg_update(g);
        if (g->msg.state == MSG_DONE && hp_settled(g)) {
            BtEvent *e = &b->ev[b->cur_ev];
            int auto_adv = e->text[0] == 0xFF || e->ball >= 0;
            if (auto_adv ? ++b->wait > (e->ball >= 0 ? 40 : 6) : ((g->pressed & (BTN_A | BTN_B)) || ++b->wait > 150)) {
                if (!auto_adv) game_play_se(g, SE_SELECT);
                if (e->end && b->cur_ev == b->nev - 1) { b->phase = BP_END; b->wait = 0; }
                else g->msg.state = MSG_IDLE;
            }
        }
        break;
    case BP_MENU: bmenu_update(g); break;
    case BP_MOVES: moves_update(g); break;
    case BP_TARGET: target_update(g); break;
    case BP_PARTY: party_update(g); break;
    case BP_BAG: bag_update(g); break;
    case BP_LEARN:
        if (!learn_ui_update(g) || g->ui.mode == UI_NONE) { g->ui.mode = UI_NONE; b->phase = BP_EVENTS; g->msg.state = MSG_IDLE; }
        break;
    case BP_EVOLVE:
        if (!learn_ui_update(g) || g->ui.mode == UI_NONE) { g->ui.mode = UI_NONE; evolve_next(g); }
        break;
    case BP_END:
        if (++b->wait > 4) evolve_next(g);
        break;
    }
}

/* ---- rendering ------------------------------------------------------------------------------------------- */

static void draw_pic64(uint32_t *fb, const uint8_t *pix, const uint32_t *pal, int x, int y)
{
    int i, j;
    for (j = 0; j < 64; j++) for (i = 0; i < 64; i++) {
        uint8_t v = pix[j * 64 + i];
        if (v && x + i >= 0 && x + i < SCREEN_W && y + j >= 0 && y + j < SCREEN_H) fb[(y + j) * fb_stride + x + i] = pal[v];
    }
}

static void draw_ball(uint32_t *fb, int cx, int cy, int caught)
{
    int i, j;
    for (j = -6; j <= 6; j++) for (i = -6; i <= 6; i++) {
        int d = i * i + j * j, X = cx + i, Y = cy + j;
        uint32_t c;
        if (d > 36 || X < 0 || X >= SCREEN_W || Y < 0 || Y >= SCREEN_H) continue;
        c = d > 25 ? 0xFF303030u : j < -1 ? 0xFF3030E0u : j > 1 ? 0xFFF8F8F8u : 0xFF303030u;
        if (j >= -1 && j <= 1 && i >= -2 && i <= 2) c = caught ? 0xFF80F0F8u : 0xFFF8F8F8u;
        fb[Y * fb_stride + X] = c;
    }
}

static void healthbox(Game *g, uint32_t *fb, int pos, int x, int y, int compact)
{
    Battle *b = &g->bt;
    uint8_t nm[16];
    char tmp[16];
    int w = 48, fill, pct, side = pos & 1, bw = side || compact ? 104 : 112, bh = side ? 30 : compact ? 30 : 40, st = b->status[pos];
    uint32_t col;
    Mon *m = bmon(g, pos);
    mon_name(g->world, m, nm);
    if (b->kind == BK_GHOST && side) gen3_encode(ui_de(g) ? "GEIST" : "GHOST", nm, sizeof nm);
    snprintf(tmp, sizeof tmp, "Lv%d", b->level[pos]);
    ui_rect(fb, x, y, bw, bh, 0xFF404838u);
    ui_rect(fb, x + 1, y + 1, bw - 2, bh - 2, 0xFFD8F0F8u);
    ui_rect(fb, x + 3, y + 3, bw - 6, bh - 6, 0xFFF8F8F0u);
    ui_text(g, fb, x + 6, y + 2, nm, 0xFF404040u, 0xFFD0D0C8u);
    if (b->kind != BK_GHOST || !side) ui_text_s(g, fb, x + (bw == 112 ? 78 : 70), y + 2, tmp, 0xFF404040u, 0xFFD0D0C8u);
    pct = b->maxhp[pos] ? b->shown_hp[pos] * 100 / b->maxhp[pos] : 0;
    fill = b->maxhp[pos] ? b->shown_hp[pos] * w / b->maxhp[pos] : 0;
    if (b->shown_hp[pos] > 0 && fill < 1) fill = 1;
    col = pct > 50 ? 0xFF58D870u : pct > 20 ? 0xFF30C8F8u : 0xFF4848F0u;
    ui_text_s(g, fb, x + 14, y + 14, TX(g, "KP", "HP"), 0xFF3080F0u, 0xFFD0D0C8u);
    ui_rect(fb, x + 32, y + 19, w + 2, 6, 0xFF404848u);
    ui_rect(fb, x + 33, y + 20, w, 4, 0xFFD0D0D0u);
    ui_rect(fb, x + 33, y + 20, fill, 4, col);
    if (!side && !compact) {
        snprintf(tmp, sizeof tmp, "%d/%d", b->shown_hp[pos], b->maxhp[pos]);
        ui_text_s(g, fb, x + 50, y + 24, tmp, 0xFF404040u, 0xFFD0D0C8u);
    }
    if (st) {
        const char *s = (st & 7) ? TX(g, "SLF", "SLP") : (st & 0x88) ? TX(g, "GIF", "PSN") : (st & 0x10) ? TX(g, "BRT", "BRN") :
                        (st & 0x20) ? TX(g, "GFR", "FRZ") : "PAR";
        ui_text_s(g, fb, x + 86, y + 14, s, 0xFF3040D0u, 0xFFD0D0C8u);
    }
}

void battle_render(Game *g, uint32_t *fb)
{
    Battle *b = &g->bt;
    int i, j, tp = 0, k, intro, dbl = b->dbl;
    static const int px[4] = { 24, 150, 24, 150 }, py[4] = { 48, 6, 48, 6 };
    static const int dpx[4] = { 4, 124, 60, 172 }, dpy[4] = { 50, 4, 56, 12 };
    if ((b->phase == BP_LEARN || b->phase == BP_EVOLVE) && g->ui.mode != UI_NONE) {
        if (b->phase == BP_EVOLVE || g->ui.mode == UI_EVOLVE) { learn_ui_render(g, fb); return; }
    }
    if (b->phase == BP_PARTY) {
        menu_draw_party(g, fb, b->sub_cursor, b->forced_switch ? TX(g, "Wähle das nächste POKéMON.", "Choose the next POKéMON.") :
                        b->move_cursor == 100 ? TX(g, "Für welches POKéMON?", "Use on which POKéMON?") : TX(g, "Wähle ein POKéMON.", "Choose a POKéMON."));
        return;
    }
    if (b->phase == BP_BAG) { menu_draw_bag(g, fb, b->sub_cursor, b->move_cursor, 9); return; }
    if (b->cur_ev >= 0 && b->cur_ev < b->nev && b->phase == BP_EVENTS) tp = b->ev[b->cur_ev].trainer_pic;
    if (b->phase == BP_END && b->nev) tp = b->ev[b->nev - 1].trainer_pic;
    intro = b->turn == 0 && b->phase == BP_EVENTS && !b->present[0] && !b->present[2];
    for (j = 0; j < SCREEN_H; j++) {
        uint32_t c = j < 50 ? 0xFFF8F0E0u : 0xFFC8ECB8u;
        for (i = 0; i < SCREEN_W; i++) fb[j * fb_stride + i] = c;
    }
    for (k = 0; k < 4; k++) ui_rect(fb, 0, 50 + k * 10, SCREEN_W, 2, 0xFFD8F0C8u);
    for (j = 0; j < 14; j++) for (i = 0; i < 100; i++) {          /* platforms */
        int dx = i - 50, dy = j - 7;
        if (dx * dx * 49 + dy * dy * 2500 <= 2500 * 49) fb[(58 + j) * fb_stride + 132 + i] = dy < 0 ? 0xFF90D088u : 0xFF70B068u;
    }
    for (j = 0; j < 16; j++) for (i = 0; i < 120; i++) {
        int dx = i - 60, dy = j - 8;
        if (dx * dx * 64 + dy * dy * 3600 <= 3600 * 64 && 100 + j < SCREEN_H) fb[(100 + j) * fb_stride + i] = dy < 0 ? 0xFF90D088u : 0xFF70B068u;
    }
    /* foes */
    if (tp == 1 && b->trainer && b->tpic_ok) draw_pic64(fb, b->tpic, b->tpal, 150, 6);
    else if (!b->hidden_foe) {
        for (k = dbl ? 3 : 1; k >= 1; k -= 2) {
            if (!b->present[k] || (b->shown_hp[k] <= 0 && b->hp[k] <= 0)) continue;
            if (b->hit_t > 0 && b->hit_b == k && ((b->hit_t >> 2) & 1)) continue;
            draw_pic64(fb, b->pic[k], b->pal[k], dbl ? dpx[k] : px[k], dbl ? dpy[k] : py[k]);
        }
    }
    if (b->hidden_foe) {
        int bl = (b->cur_ev >= 0 && b->cur_ev < b->nev) ? b->ev[b->cur_ev].ball : 4, off = 0;
        if (bl >= 1 && bl <= 3 && b->ball_t < 24) off = ((b->ball_t / 6) & 1) ? 3 : -3;
        draw_ball(fb, 182 + off, 60, bl == 4 || b->outcome == 3);
        if (dbl && b->present[3] && b->hp[3] > 0) draw_pic64(fb, b->pic[3], b->pal[3], dpx[3], dpy[3]);
    }
    /* player side */
    if ((intro || b->kind == BK_SAFARI || b->kind == BK_OLD_MAN) && b->ppic_ok) draw_pic64(fb, b->ppic, b->ppal, 24, 48);
    else for (k = dbl ? 2 : 0; k >= 0; k -= 2) {
        if (!b->present[k] || (b->shown_hp[k] <= 0 && b->hp[k] <= 0)) continue;
        if (b->hit_t > 0 && b->hit_b == k && ((b->hit_t >> 2) & 1)) continue;
        draw_pic64(fb, b->pic[k], b->pal[k], dbl ? dpx[k] : px[k], dbl ? dpy[k] : py[k]);
    }
    /* health boxes */
    if (tp != 1 && !(b->hidden_foe && b->outcome == 3)) {
        if (dbl) { for (k = 1; k < 4; k += 2) if (b->present[k] && (b->hp[k] > 0 || b->shown_hp[k] > 0)) healthbox(g, fb, k, 4, k == 1 ? 4 : 36, 1); }
        else if (b->present[1]) healthbox(g, fb, 1, 6, 10, 0);
    }
    if (!intro && b->kind != BK_SAFARI && b->kind != BK_OLD_MAN) {
        if (dbl) { for (k = 0; k < 4; k += 2) if (b->present[k] && (b->hp[k] > 0 || b->shown_hp[k] > 0)) healthbox(g, fb, k, 132, k == 0 ? 50 : 80, 1); }
        else if (b->present[0]) healthbox(g, fb, 0, 124, 72, 0);
    }
    if (b->kind == BK_SAFARI) {
        char tmp[32];
        ui_box(fb, 132, 76, 104, 24);
        snprintf(tmp, sizeof tmp, TX(g, "SAFARIBÄLLE %d", "SAFARI BALLS %d"), g->save.safari_balls);
        ui_text_s(g, fb, 138, 80, tmp, UI_FG, UI_SH);
    }
    if (b->phase == BP_MOVES) {
        uint16_t *mv = b_moves(g, b->cur_b);
        uint8_t *pp = b_pp(g, b->cur_b);
        ui_box(fb, 0, 112, 160, 48);
        for (k = 0; k < 4; k++) {
            uint8_t nm[16];
            int x = 14 + (k & 1) * 74, y = 117 + (k >> 1) * 18;
            if (mv[k]) { move_name(g->world, mv[k], nm); ui_text(g, fb, x, y, nm, UI_FG, UI_SH); }
            else ui_text_s(g, fb, x, y, "-", UI_FG, UI_SH);
            if (k == b->move_cursor) ui_cursor(fb, x - 8, y + 5);
        }
        ui_box(fb, 160, 112, 80, 48);
        {
            char tmp[24];
            MoveData md;
            int c = b->move_cursor;
            Mon *m = bmon(g, b->cur_b);
            if (mv[c] && !bmove(g, mv[c], &md)) {
                int mx = b->bt[b->cur_b].transformed || (b->bt[b->cur_b].mimicked & (1 << c)) ? 5 : mon_max_pp(g->world, m, c);
                snprintf(tmp, sizeof tmp, TX(g, "AP %d/%d", "PP %d/%d"), pp[c], mx);
                ui_text_s(g, fb, 168, 117, tmp, pp[c] ? UI_FG : 0xFF3030E0u, UI_SH);
                {
                    uint8_t ty[8];
                    type_name(g->world, md.type, ty);
                    ui_text_s(g, fb, 168, 135, TX(g, "TYP/", "TYPE/"), UI_FG, UI_SH);
                    ui_text(g, fb, 198, 135, ty, UI_FG, UI_SH);
                }
            }
        }
        return;
    }
    if (b->phase == BP_TARGET) {
        int tl[4], n = target_list(g, tl);
        ui_box(fb, 0, 112, SCREEN_W, 48);
        for (k = 0; k < n; k++) {
            uint8_t nm[40]; int l = bt_name(g, tl[k], nm, 0, 40), x = 14 + (k & 1) * 116, y = 117 + (k >> 1) * 18;
            nm[l] = 0xFF;
            ui_text(g, fb, x, y, nm, UI_FG, UI_SH);
            if (k == b->sub_cursor) ui_cursor(fb, x - 8, y + 5);
        }
        return;
    }
    if (b->phase == BP_LEARN && g->ui.mode != UI_NONE) { learn_ui_render(g, fb); return; }
    if (g->msg.state != MSG_IDLE) text_draw_dialogue(&g->text, fb, g->msg.surf, g->msg.state == MSG_PRINT || b->phase == BP_MENU || b->phase == BP_WAIT ? 0 : 2 + ((g->msg.arrow_t >> 4) & 1));
    if (b->phase == BP_MENU) {
        static const char *dn[4] = { "KAMPF", "BEUTEL", "POKéMON", "FLUCHT" }, *en[4] = { "FIGHT", "BAG", "POKéMON", "RUN" };
        static const char *sdn[4] = { "BALL", "KÖDER", "STEIN", "FLUCHT" }, *sen[4] = { "BALL", "BAIT", "ROCK", "RUN" };
        ui_box(fb, 120, 112, 120, 48);
        for (k = 0; k < 4; k++) {
            int x = 134 + (k & 1) * 52, y = 118 + (k >> 1) * 18;
            const char *s = b->kind == BK_SAFARI ? (ui_de(g) ? sdn[k] : sen[k]) : (ui_de(g) ? dn[k] : en[k]);
            if (k == 3 && b->dbl && b->cur_b == 2 && b->kind != BK_SAFARI) s = TX(g, "ZURÜCK", "CANCEL");
            ui_text_s(g, fb, x, y, s, UI_FG, UI_SH);
            if (k == b->cursor) ui_cursor(fb, x - 9, y + 5);
        }
    }
}
