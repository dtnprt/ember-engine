/* Learning moves outside battle (TM/HM, move tutors, move relearner, level-ups from Rare Candy),
 * the move deleter's move picker, and evolution in the field (level, stones, friendship, trades). */
#include "game.h"
#include <stdio.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
enum { LS_LIST, LS_CHECK, LS_ASK, LS_FORGET, LS_MSG, LS_DONE };
enum { SONG_LEVEL_UP = 257, SONG_EVOLVED = 258, SONG_EVOLUTION = 264, SE_SELECT = 5 };

/* ---- text building ------------------------------------------------------------------- */

typedef struct { uint8_t *b; int n, max; } Tb;
static void tb_s(Tb *t, const char *s)
{
    uint8_t tmp[200];
    int l = gen3_encode(s, tmp, sizeof tmp), k;
    for (k = 0; k < l && t->n < t->max - 1; k++) t->b[t->n++] = tmp[k];
    t->b[t->n] = 0xFF;
}
static void tb_g(Tb *t, const uint8_t *s) { for (; *s != 0xFF && t->n < t->max - 1; s++) t->b[t->n++] = *s; t->b[t->n] = 0xFF; }
static void tb_mon(Game *g, Tb *t, const Mon *m) { uint8_t nm[16]; mon_name(g->world, m, nm); tb_g(t, nm); }
static void tb_move(Game *g, Tb *t, unsigned mv) { uint8_t nm[16]; move_name(g->world, mv, nm); tb_g(t, nm); }

static void set_msg(Game *g, int next_stage)
{
    g->ui.lr_stage = LS_MSG; g->ui.lr_next = next_stage; g->ui.lr_msg_t = 0;
}

/* Wrapped text in a box at the bottom of the screen. */
void ui_draw_msg(Game *g, uint32_t *fb, const uint8_t *msg)
{
    int line = 0, x = 0, k, start = 0;
    uint8_t buf[64];
    ui_box(fb, 0, 112, SCREEN_W, 48);
    for (k = 0;; k++) {
        uint8_t c = msg[k];
        int brk = c == 0xFF || c == 0xFE || c == 0xFB || c == 0xFA;
        if (!brk) x += text_glyph_width(&g->text, c);
        if (brk || x > SCREEN_W - 24) {
            int end = k, j;
            if (!brk) {                                              /* wrap at the last space */
                for (j = k; j > start && msg[j] != 0x00; j--) ;
                if (j > start) end = j;
            }
            if (end - start > 60) end = start + 60;
            memcpy(buf, msg + start, (size_t)(end - start)); buf[end - start] = 0xFF;
            if (line < 3) ui_text(g, fb, 10, 116 + line * 14, buf, UI_FG, UI_SH);
            line++; x = 0;
            if (c == 0xFF && brk) break;
            start = brk ? k + 1 : (msg[end] == 0x00 ? end + 1 : end);
            k = start - 1;
            if (msg[k + 1] == 0xFF) break;
        }
    }
}

/* ---- move learning ------------------------------------------------------------------------ */

static int is_hm_move(const World *w, unsigned mv)
{
    int k;
    for (k = 50; k < 58; k++) if (tm_move(w, k) == mv) return 1;
    return 0;
}

void learn_open(Game *g, int slot, unsigned move, int kind, unsigned item)
{
    Ui *u = &g->ui;
    int keep_mode_ret = u->ret_cursor;
    memset(u, 0, sizeof *u);
    u->ret_cursor = keep_mode_ret;
    u->mode = UI_LEARN; u->lr_slot = slot; u->lr_move = (uint16_t)move; u->lr_kind = kind; u->lr_item = (uint16_t)item;
    u->lr_stage = kind == LEARN_RELEARN ? LS_LIST : kind == LEARN_DELETE ? LS_FORGET : LS_CHECK;
    if (kind == LEARN_RELEARN) u->lr_nlist = relearnable_moves(g->world, &g->save.party[slot], u->lr_list, 32);
}

/* Level-up moves for the current level (Rare Candy, evolution): queued and taught one after another. */
static void queue_level_moves(Game *g, int slot)
{
    Ui *u = &g->ui;
    Mon *m = &g->save.party[slot];
    uint16_t nm[4];
    int n = learnset_moves(g->world, m->species, m->level, 1, nm, 4), k, s;
    for (k = 0; k < n && u->lr_nq < 8; k++) {
        int have = 0;
        for (s = 0; s < 4; s++) if (m->moves[s] == nm[k]) have = 1;
        if (!have) u->lr_queue[u->lr_nq++] = nm[k];
    }
}

static void finish_learn(Game *g)
{
    Ui *u = &g->ui;
    int ok = u->lr_ok;
    switch (u->lr_kind) {
    case LEARN_TM:
        if (ok && u->lr_item && u->lr_item < 339) bag_remove(g, u->lr_item, 1);
        break;
    case LEARN_TUTOR: g->save.svars[0xD] = (uint16_t)ok; break;
    case LEARN_RELEARN: g->save.svars[4] = (uint16_t)ok; break;
    case LEARN_DELETE: break;
    default: break;
    }
    if (u->lr_nq > 0) {                                            /* more level-up moves */
        unsigned mv = u->lr_queue[0];
        memmove(u->lr_queue, u->lr_queue + 1, sizeof u->lr_queue[0] * 7);
        u->lr_nq--;
        u->lr_move = (uint16_t)mv; u->lr_stage = LS_CHECK; u->lr_ok = 0; u->lr_cur = 0;
        return;
    }
    if (u->lr_evolve) { int s = u->lr_slot; unsigned t = u->lr_evolve; evolve_open(g, s, t, 1); return; }
    {
        int back = u->lr_back, c = u->ret_cursor;
        memset(u, 0, sizeof *u);
        u->ret_cursor = c;
        if (back) { u->mode = UI_BAG; }
    }
}

static int learn_update(Game *g)
{
    Ui *u = &g->ui;
    Mon *m = &g->save.party[u->lr_slot];
    Tb t = { u->lr_msg, 0, sizeof u->lr_msg };
    int k;
    switch (u->lr_stage) {
    case LS_LIST:
        if (g->pressed & BTN_UP && u->lr_cur > 0) { u->lr_cur--; game_play_se(g, SE_SELECT); }
        if (g->pressed & BTN_DOWN && u->lr_cur < u->lr_nlist) { u->lr_cur++; game_play_se(g, SE_SELECT); }
        if ((g->pressed & BTN_B) || ((g->pressed & BTN_A) && u->lr_cur >= u->lr_nlist)) { game_play_se(g, SE_SELECT); u->lr_ok = 0; finish_learn(g); return g->ui.mode != UI_NONE; }
        if (g->pressed & BTN_A) { game_play_se(g, SE_SELECT); u->lr_move = u->lr_list[u->lr_cur]; u->lr_stage = LS_CHECK; u->lr_cur = 0; }
        return 1;
    case LS_CHECK:
        for (k = 0; k < 4; k++) if (m->moves[k] == u->lr_move) break;
        if (k < 4) {
            tb_mon(g, &t, m); tb_s(&t, DE(g, " kennt ", " already knows ")); tb_move(g, &t, u->lr_move); tb_s(&t, DE(g, " bereits.", "."));
            u->lr_ok = 0; set_msg(g, LS_DONE); return 1;
        }
        for (k = 0; k < 4 && m->moves[k]; k++) ;
        if (k < 4) {
            m->moves[k] = u->lr_move; m->pp[k] = (uint8_t)mon_max_pp(g->world, m, k);
            tb_mon(g, &t, m); tb_s(&t, DE(g, " erlernt ", " learned ")); tb_move(g, &t, u->lr_move); tb_s(&t, "!");
            game_play_fanfare(g, SONG_LEVEL_UP);
            u->lr_ok = 1; set_msg(g, LS_DONE); return 1;
        }
        tb_mon(g, &t, m); tb_s(&t, DE(g, " möchte ", " wants to learn ")); tb_move(g, &t, u->lr_move);
        tb_s(&t, DE(g, " erlernen, kennt aber schon vier Attacken. Soll eine vergessen werden?", ", but it already knows four moves. Forget one?"));
        u->lr_stage = LS_ASK; u->lr_cur = 0;
        return 1;
    case LS_ASK:
        if (g->pressed & (BTN_UP | BTN_DOWN)) { u->lr_cur ^= 1; game_play_se(g, SE_SELECT); }
        if (g->pressed & (BTN_A | BTN_B)) {
            game_play_se(g, SE_SELECT);
            if ((g->pressed & BTN_A) && u->lr_cur == 0) { u->lr_stage = LS_FORGET; u->lr_cur = 0; return 1; }
            tb_move(g, &t, u->lr_move); tb_s(&t, DE(g, " wurde nicht erlernt.", " was not learned."));
            u->lr_ok = 0; set_msg(g, LS_DONE);
        }
        return 1;
    case LS_FORGET:
        if (g->pressed & BTN_UP && u->lr_cur > 0) { u->lr_cur--; game_play_se(g, SE_SELECT); }
        if (g->pressed & BTN_DOWN && u->lr_cur < 4) { u->lr_cur++; game_play_se(g, SE_SELECT); }
        if (u->lr_cur < 4 && !m->moves[u->lr_cur] && u->lr_kind == LEARN_DELETE) u->lr_cur = 0;
        if ((g->pressed & BTN_B) || ((g->pressed & BTN_A) && u->lr_cur == 4)) {
            game_play_se(g, SE_SELECT);
            if (u->lr_kind == LEARN_DELETE) { g->save.svars[5] = 4; u->lr_ok = 0; finish_learn(g); return 0; }
            tb_move(g, &t, u->lr_move); tb_s(&t, DE(g, " wurde nicht erlernt.", " was not learned."));
            u->lr_ok = 0; set_msg(g, LS_DONE);
            return 1;
        }
        if (g->pressed & BTN_A) {
            unsigned old = m->moves[u->lr_cur];
            game_play_se(g, SE_SELECT);
            if (u->lr_kind == LEARN_DELETE) { g->save.svars[5] = (uint16_t)u->lr_cur; u->lr_ok = 1; finish_learn(g); return 0; }
            if (is_hm_move(g->world, old)) {
                tb_s(&t, DE(g, "VM-Attacken können jetzt nicht vergessen werden.", "HM moves can't be forgotten now."));
                set_msg(g, LS_FORGET);
                return 1;
            }
            m->moves[u->lr_cur] = u->lr_move;
            m->pp_bonus = (uint8_t)(m->pp_bonus & ~(3 << (u->lr_cur * 2)));
            m->pp[u->lr_cur] = (uint8_t)mon_max_pp(g->world, m, u->lr_cur);
            tb_s(&t, DE(g, "1, 2 und... Schwupp! ", "1, 2, and... Poof! ")); tb_mon(g, &t, m);
            tb_s(&t, DE(g, " hat ", " forgot ")); tb_move(g, &t, old); tb_s(&t, DE(g, " vergessen und ", " and learned ")); tb_move(g, &t, u->lr_move);
            tb_s(&t, DE(g, " erlernt!", "!"));
            game_play_fanfare(g, SONG_LEVEL_UP);
            u->lr_ok = 1; set_msg(g, LS_DONE);
        }
        return 1;
    case LS_MSG:
        if (u->lr_msg_t < 1000) u->lr_msg_t++;
        if (u->lr_msg_t > 8 && !g->fanfare_busy && (g->pressed & (BTN_A | BTN_B))) {
            game_play_se(g, SE_SELECT);
            if (u->lr_next == LS_DONE) finish_learn(g);
            else u->lr_stage = u->lr_next;
            u->lr_cur = 0;
        }
        return g->ui.mode != UI_NONE;
    }
    return 1;
}

static void draw_moves_panel(Game *g, uint32_t *fb, const Mon *m, int cursor, int with_new, unsigned newmv)
{
    int k;
    ui_box(fb, 60, 8, 176, with_new ? 100 : 86);
    for (k = 0; k < 4; k++) {
        uint8_t nm[16];
        char t[16];
        int y = 14 + k * 18;
        if (m->moves[k]) {
            move_name(g->world, m->moves[k], nm); ui_text(g, fb, 76, y, nm, UI_FG, UI_SH);
            snprintf(t, sizeof t, "%d/%d", m->pp[k], mon_max_pp(g->world, m, k)); ui_text_s(g, fb, 186, y, t, UI_FG, UI_SH);
        } else ui_text_s(g, fb, 76, y, "-", UI_FG, UI_SH);
        if (k == cursor) ui_cursor(fb, 66, y + 5);
    }
    if (with_new) {
        uint8_t nm[16];
        move_name(g->world, newmv, nm);
        ui_text(g, fb, 76, 14 + 4 * 18, nm, 0xFF3030C0u, UI_SH);
    } else ui_text_s(g, fb, 76, 14 + 4 * 18, DE(g, "ZURÜCK", "CANCEL"), UI_FG, UI_SH);
    if (cursor == 4) ui_cursor(fb, 66, 14 + 4 * 18 + 5);
}

static void learn_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    Mon *m = &g->save.party[u->lr_slot];
    menu_draw_party(g, fb, u->lr_slot, "");
    switch (u->lr_stage) {
    case LS_LIST: {
        int top = u->lr_cur > 4 ? u->lr_cur - 4 : 0, i;
        uint8_t nm[16];
        ui_box(fb, 60, 4, 176, 100);
        for (i = 0; i < 6 && top + i <= u->lr_nlist; i++) {
            int k = top + i, y = 8 + i * 16;
            if (k == u->lr_nlist) ui_text_s(g, fb, 76, y, DE(g, "ZURÜCK", "CANCEL"), UI_FG, UI_SH);
            else { MoveData md; char t[12]; move_name(g->world, u->lr_list[k], nm); ui_text(g, fb, 76, y, nm, UI_FG, UI_SH);
                   if (!move_data(g->world, u->lr_list[k], &md)) { snprintf(t, sizeof t, DE(g, "AP %d", "PP %d"), md.pp); ui_text_s(g, fb, 186, y, t, UI_FG, UI_SH); } }
            if (k == u->lr_cur) ui_cursor(fb, 66, y + 5);
        }
        {
            uint8_t msg[96]; Tb t = { msg, 0, sizeof msg };
            tb_s(&t, DE(g, "Welche Attacke soll ", "Teach which move to ")); tb_mon(g, &t, m); tb_s(&t, DE(g, " lernen?", "?"));
            ui_draw_msg(g, fb, msg);
        }
        break; }
    case LS_ASK:
        ui_draw_msg(g, fb, u->lr_msg);
        ui_box(fb, 184, 72, 52, 38);
        ui_text_s(g, fb, 198, 76, DE(g, "JA", "YES"), UI_FG, UI_SH);
        ui_text_s(g, fb, 198, 92, DE(g, "NEIN", "NO"), UI_FG, UI_SH);
        ui_cursor(fb, 189, 81 + u->lr_cur * 16);
        break;
    case LS_FORGET: {
        uint8_t msg[96]; Tb t = { msg, 0, sizeof msg };
        draw_moves_panel(g, fb, m, u->lr_cur, u->lr_kind != LEARN_DELETE, u->lr_move);
        if (u->lr_kind == LEARN_DELETE) tb_s(&t, DE(g, "Welche Attacke soll vergessen werden?", "Which move should be forgotten?"));
        else { tb_s(&t, DE(g, "Welche Attacke soll für ", "Which move should be forgotten for ")); tb_move(g, &t, u->lr_move); tb_s(&t, DE(g, " vergessen werden?", "?")); }
        ui_draw_msg(g, fb, msg);
        break; }
    case LS_MSG: case LS_DONE: ui_draw_msg(g, fb, u->lr_msg); break;
    default: break;
    }
}

/* ---- evolution ------------------------------------------------------------------------------ */

/* Level / friendship evolution target of a party mon, 0 if none. */
unsigned evolution_by_level(Game *g, const Mon *p)
{
    const Rom *r = g->world->rom;
    uint32_t t;
    int e;
    if (symmap_lookup(g->world->sym, "gEvolutionTable", ui_de(g), &t) || !p->species || p->species > 411 || p->item == 195 || p->is_egg) return 0;
    for (e = 0; e < 5; e++) {
        uint32_t o = t + p->species * 40u + (uint32_t)e * 8;
        unsigned method = r->data[o] | r->data[o + 1] << 8, param = r->data[o + 2] | r->data[o + 3] << 8, target = r->data[o + 4] | r->data[o + 5] << 8;
        int ok = 0;
        if (!method || !target || target > 411) continue;
        switch (method) {
        case 1: ok = p->friendship >= 220; break;                     /* friendship (FR has no day/night: 2,3 never) */
        case 4: ok = p->level >= (int)param; break;
        case 8: ok = p->level >= (int)param && p->atk > p->def; break;
        case 9: ok = p->level >= (int)param && p->atk == p->def; break;
        case 10: ok = p->level >= (int)param && p->atk < p->def; break;
        case 11: ok = p->level >= (int)param && ((p->personality >> 16) % 10) <= 4; break;
        case 12: ok = p->level >= (int)param && ((p->personality >> 16) % 10) > 4; break;
        case 13: ok = p->level >= (int)param; break;                  /* Nincada -> Ninjask (+ Shedinja below) */
        case 15: ok = 0; break;                                        /* beauty: no Pokéblocks in FR */
        default: break;
        }
        if (ok) return target;
    }
    return 0;
}

void evolve_open(Game *g, int slot, unsigned target, int can_cancel)
{
    Ui *u = &g->ui;
    int c = u->ret_cursor, back = u->lr_back;
    memset(u, 0, sizeof *u);
    u->ret_cursor = c; u->lr_back = back;
    u->mode = UI_EVOLVE; u->lr_slot = slot; u->lr_evolve = target; u->lr_kind = can_cancel; u->lr_stage = 0; u->lr_msg_t = 0;
    load_mon_pic(g->world, g->save.party[slot].species, 1, u->ev_pix[0], u->ev_pal[0]);
    load_mon_pic(g->world, target, 1, u->ev_pix[1], u->ev_pal[1]);
    game_set_music(g, SONG_EVOLUTION);
}

static void do_evolve(Game *g)
{
    Ui *u = &g->ui;
    Mon *p = &g->save.party[u->lr_slot];
    int hpdiff = p->maxhp - p->hp;
    unsigned old = p->species;
    p->species = (uint16_t)u->lr_evolve;
    mon_calc_stats(g->world, p);
    p->hp = (uint16_t)(p->maxhp > hpdiff ? p->maxhp - hpdiff : 1);
    game_claim_mon(g, p);
    if (old == 290 && g->save.nparty < 6) {                           /* Nincada leaves a Shedinja behind (Gen 3: no ball needed) */
        Mon s = *p;
        s.species = 292; s.item = 0; s.nick[0] = 0xFF;
        mon_calc_stats(g->world, &s); s.hp = s.maxhp;
        game_give_mon_full(g, &s);
    }
}

static int evolve_update(Game *g)
{
    Ui *u = &g->ui;
    Mon *p = &g->save.party[u->lr_slot];
    Tb t = { u->lr_msg, 0, sizeof u->lr_msg };
    u->lr_msg_t++;
    switch (u->lr_stage) {
    case 0:                                                          /* "What? X is evolving!" */
        if (u->lr_msg_t == 1) { tb_s(&t, DE(g, "Nanu? ", "What? ")); tb_mon(g, &t, p); tb_s(&t, DE(g, " entwickelt sich!", " is evolving!")); g->cry = p->species; }
        if (u->lr_msg_t > 30 && (g->pressed & BTN_A)) { u->lr_stage = 1; u->lr_msg_t = 0; }
        return 1;
    case 1:                                                          /* flashing between the two pics */
        if (u->lr_kind && (g->pressed & BTN_B)) {
            t.n = 0; tb_s(&t, DE(g, "Hm? ", "Huh? ")); tb_mon(g, &t, p); tb_s(&t, DE(g, " hat sich nicht entwickelt!", " stopped evolving!"));
            u->lr_stage = 3; u->lr_msg_t = 0; game_set_music(g, g->map_music);
            return 1;
        }
        if (u->lr_msg_t > 200) {
            uint8_t a[16], z[16];
            mon_name(g->world, p, a);
            do_evolve(g);
            species_name(g->world, p->species, z);
            t.n = 0; tb_s(&t, DE(g, "Glückwunsch! Dein ", "Congratulations! Your ")); tb_g(&t, a);
            tb_s(&t, DE(g, " wurde zu ", " evolved into ")); tb_g(&t, z); tb_s(&t, "!");
            game_play_fanfare(g, SONG_EVOLVED); g->cry = p->species;
            u->lr_stage = 2; u->lr_msg_t = 0;
        }
        return 1;
    case 2: case 3:
        if (u->lr_msg_t > 20 && !g->fanfare_busy && (g->pressed & (BTN_A | BTN_B))) {
            int slot = u->lr_slot, evolved = u->lr_stage == 2, back = u->lr_back, c = u->ret_cursor;
            game_set_music(g, g->saved_music > 0 ? g->saved_music : g->map_music);
            memset(u, 0, sizeof *u);
            u->ret_cursor = c;
            if (evolved) {
                u->lr_back = back;
                queue_level_moves(g, slot);
                if (u->lr_nq) { u->lr_slot = slot; u->lr_kind = LEARN_LEVEL; u->lr_ok = 0; finish_learn(g); u->mode = UI_LEARN; return 1; }
            }
            if (back) u->mode = UI_BAG;
            return u->mode != UI_NONE;
        }
        return 1;
    }
    return 1;
}

static void evolve_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int x, y, which = 0;
    ui_fill(fb, 0xFF302820u);
    if (u->lr_stage == 1) {
        int t = u->lr_msg_t, period = t < 100 ? 32 - t / 4 : 8;
        which = (t / (period > 2 ? period : 2)) & 1;
    } else if (u->lr_stage == 2) which = 1;
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        uint8_t v = u->ev_pix[which][y * 64 + x];
        if (v) fb[(24 + y) * fb_stride + 88 + x] = u->lr_stage == 1 ? 0xFFF8F8F8u : u->ev_pal[which][v];
    }
    if (u->lr_msg[0] != 0xFF) ui_draw_msg(g, fb, u->lr_msg);
}

/* ---- entry points used by menus and scripts --------------------------------------------------- */

int learn_ui_update(Game *g) { return g->ui.mode == UI_EVOLVE ? evolve_update(g) : learn_update(g); }
void learn_ui_render(Game *g, uint32_t *fb) { if (g->ui.mode == UI_EVOLVE) evolve_render(g, fb); else learn_render(g, fb); }

/* TM/HM used on a party mon from the bag. */
void learn_use_tm(Game *g, int slot, unsigned item)
{
    Mon *m = &g->save.party[slot];
    int tm = (int)item - 289;
    unsigned mv = tm_move(g->world, tm);
    uint8_t msg[96];
    Tb t = { msg, 0, sizeof msg };
    if (m->is_egg || !mon_can_learn_tm(g->world, m->species, tm)) {
        tb_mon(g, &t, m); tb_s(&t, DE(g, " kann ", " can't learn ")); tb_move(g, &t, mv); tb_s(&t, DE(g, " nicht erlernen.", "."));
        memcpy(g->ui.note, msg, sizeof g->ui.note); g->ui.note[sizeof g->ui.note - 1] = 0xFF; g->ui.note_t = 120;
        return;
    }
    learn_open(g, slot, mv, LEARN_TM, item);
    g->ui.lr_back = 1;
}

/* Rare Candy and other field level-ups: level, stats, new moves, evolution. Returns 0 if it had no effect. */
int learn_level_up(Game *g, int slot)
{
    Mon *m = &g->save.party[slot];
    SpeciesData sd;
    unsigned evo;
    uint8_t msg[96]; Tb t = { msg, 0, sizeof msg };
    char buf[32];
    if (m->level >= 100 || m->is_egg || species_data(g->world, m->species, &sd)) return 0;
    m->level++;
    m->exp = exp_for_level(g->world, sd.growth, m->level);
    mon_calc_stats(g->world, m);
    m->friendship = (uint8_t)(m->friendship + (m->friendship < 100 ? 5 : m->friendship < 200 ? 3 : 2) > 255 ? 255 : m->friendship + (m->friendship < 100 ? 5 : m->friendship < 200 ? 3 : 2));
    evo = evolution_by_level(g, m);
    memset(&g->ui.lr_queue, 0, sizeof g->ui.lr_queue);
    {
        int c = g->ui.ret_cursor;
        memset(&g->ui, 0, sizeof g->ui);
        g->ui.ret_cursor = c;
    }
    g->ui.mode = UI_LEARN; g->ui.lr_slot = slot; g->ui.lr_kind = LEARN_LEVEL; g->ui.lr_back = 1; g->ui.lr_evolve = evo;
    queue_level_moves(g, slot);
    tb_mon(g, &t, m); snprintf(buf, sizeof buf, DE(g, " erreicht Lv. %d!", " grew to Lv. %d!"), m->level); tb_s(&t, buf);
    memcpy(g->ui.lr_msg, msg, sizeof msg);
    game_play_fanfare(g, SONG_LEVEL_UP);
    g->ui.lr_stage = LS_MSG; g->ui.lr_next = LS_DONE; g->ui.lr_ok = 1;
    return 1;
}

/* Evolution stone used on a party mon. */
int learn_use_stone(Game *g, int slot, unsigned item)
{
    Mon *m = &g->save.party[slot];
    unsigned target = m->is_egg ? 0 : evolution_by_item(g->world, m, item);
    if (!target) return 0;
    bag_remove(g, item, 1);
    evolve_open(g, slot, target, 0);
    g->ui.lr_back = 1;
    return 1;
}
