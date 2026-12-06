/* PCs: the PC main menu, Pokémon storage (14 boxes of 30) and the player's item storage. */
#include "game.h"
#include <stdio.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
#define BOX_COLS 6
#define BOX_ROWS 5

static uint32_t symo(const Game *g, const char *n)
{
    uint32_t o;
    int tg = g->world->rom->profile && g->world->rom->profile->lang == LANG_DE;
    return symmap_lookup(g->world->sym, n, tg, &o) ? 0 : o;
}

/* copy a ROM string, expanding {PLAYER} */
static void rom_text(Game *g, const char *sym, uint8_t *out, int max, const char *fallback)
{
    uint32_t o = symo(g, sym);
    const Rom *r = g->world->rom;
    int n = 0, k;
    if (!o) { gen3_encode(fallback, out, max); return; }
    while (o < r->size && r->data[o] != 0xFF && n < max - 1) {
        if (r->data[o] == 0xFD && o + 1 < r->size) {
            if (r->data[o + 1] == 1) for (k = 0; g->save.player_name[k] != 0xFF && n < max - 1; k++) out[n++] = g->save.player_name[k];
            o += 2; continue;
        }
        out[n++] = r->data[o++];
    }
    out[n] = 0xFF;
}

static void box_name(Game *g, int b, uint8_t *out)
{
    if (g->save.box_names[b][0] != 0xFF && g->save.box_names[b][0] != 0) {
        int k;
        for (k = 0; k < 8 && g->save.box_names[b][k] != 0xFF; k++) out[k] = g->save.box_names[b][k];
        out[k] = 0xFF;
    } else {
        char t[16];
        snprintf(t, sizeof t, "BOX %d", b + 1);
        gen3_encode(t, out, 16);
    }
}

int box_store(Game *g, const Mon *m)
{
    int b, s, k, j;
    for (j = 0; j < 14; j++) {
        b = (g->save.cur_box + j) % 14;
        for (s = 0; s < 30; s++)
            if (!g->save.box[b][s].species) {
                Mon c = *m;
                game_claim_mon(g, &c);
                c.hp = c.maxhp; c.status = 0;                     /* the PC heals */
                for (k = 0; k < 4; k++) if (c.moves[k]) c.pp[k] = (uint8_t)mon_max_pp(g->world, &c, k);
                g->save.box[b][s] = c;
                g->last_boxed = &g->save.box[b][s];
                return b;
            }
    }
    return -1;
}

/* ---- main menu ---------------------------------------------------------------- */

void pc_open_menu(Game *g)
{
    uint8_t t[5][24]; const uint8_t *tp[5]; uint8_t res[5];
    int n = 0;
    if (flag_get(g, 0x844)) rom_text(g, "gText_BillSPc", t[n], 24, "BILLS PC");          /* FLAG_SYS_NOT_SOMEONES_PC */
    else rom_text(g, "gText_SomeoneSPc", t[n], 24, "JEMANDES PC");
    res[n++] = 0;
    rom_text(g, "gText_SPc", t[n], 24, "PC"); res[n++] = 1;
    if (flag_get(g, 0x829)) { rom_text(g, "gText_ProfOakSPc", t[n], 24, "PROF. EICHS PC"); res[n++] = 2; }
    if (flag_get(g, 0x82C)) { rom_text(g, "gText_HallOfFame_2", t[n], 24, "RUHMESHALLE"); res[n++] = 3; }  /* FLAG_SYS_GAME_CLEAR */
    rom_text(g, "gText_LogOff", t[n], 24, "AUSLOGGEN"); res[n++] = 4;
    { int k; for (k = 0; k < n; k++) tp[k] = t[k]; }
    menu_open_choice(g, 0, 0, tp, res, n, 1);
}

void pc_open_storage(Game *g)
{
    memset(&g->ui, 0, sizeof g->ui);
    g->ui.mode = UI_PC; g->ui.pc_box = g->save.cur_box; g->ui.pc_side = 0; g->ui.cursor = 0;
}

void pc_open_items(Game *g)
{
    memset(&g->ui, 0, sizeof g->ui);
    g->ui.mode = UI_PC_ITEMS; g->ui.sel = 0; g->ui.cursor = 0;
}

/* ---- storage -------------------------------------------------------------------- */

static Mon *slot_mon(Game *g, int side, int idx)
{
    if (side == 1) return idx < g->save.nparty ? &g->save.party[idx] : NULL;
    return g->save.box[g->ui.pc_box][idx].species ? &g->save.box[g->ui.pc_box][idx] : NULL;
}

static int alive_in_party_except(Game *g, int skip)
{
    int k, c = 0;
    for (k = 0; k < g->save.nparty; k++) if (k != skip && g->save.party[k].hp) c++;
    return c;
}

static void party_remove(Game *g, int idx)
{
    int k;
    for (k = idx; k + 1 < g->save.nparty; k++) g->save.party[k] = g->save.party[k + 1];
    g->save.nparty--;
    memset(&g->save.party[g->save.nparty], 0, sizeof(Mon));
}

static void note(Game *g, const char *s) { gen3_encode(s, g->ui.note, sizeof g->ui.note); g->ui.note_t = 90; }

static void storage_pick(Game *g)
{
    Ui *u = &g->ui;
    Mon *m;
    if (u->pc_side == 2) return;                                   /* box header */
    m = slot_mon(g, u->pc_side, u->cursor);
    if (!u->pc_has_held) {
        if (!m) return;
        if (u->pc_side == 1 && alive_in_party_except(g, u->cursor) == 0) { note(g, DE(g, "Das ist dein letztes POKéMON!", "That's your last POKéMON!")); return; }
        u->pc_held = *m; u->pc_has_held = 1;
        if (u->pc_side == 1) { u->pc_held_from = 1000 + u->cursor; party_remove(g, u->cursor); }
        else { u->pc_held_from = u->pc_box * 100 + u->cursor; memset(m, 0, sizeof *m); }
        game_play_se(g, 5);
        return;
    }
    /* drop / swap */
    if (u->pc_side == 1) {
        if (m) { Mon t = *m; *m = u->pc_held; u->pc_held = t; }
        else if (g->save.nparty < 6) { g->save.party[g->save.nparty++] = u->pc_held; u->pc_has_held = 0; }
    } else {
        Mon *dst = &g->save.box[u->pc_box][u->cursor];
        if (dst->species) { Mon t = *dst; *dst = u->pc_held; u->pc_held = t; }
        else {
            Mon c = u->pc_held;
            c.hp = c.maxhp; c.status = 0;
            *dst = c; u->pc_has_held = 0;
        }
    }
    game_play_se(g, 5);
}

static void storage_cancel_held(Game *g)
{
    Ui *u = &g->ui;
    if (!u->pc_has_held) return;
    if (u->pc_held_from >= 1000 && g->save.nparty < 6) g->save.party[g->save.nparty++] = u->pc_held;
    else if (u->pc_held_from < 1000) {
        Mon *d = &g->save.box[u->pc_held_from / 100][u->pc_held_from % 100];
        if (!d->species) *d = u->pc_held; else box_store(g, &u->pc_held);
    } else box_store(g, &u->pc_held);
    u->pc_has_held = 0;
}

static int storage_update(Game *g)
{
    Ui *u = &g->ui;
    if (u->qty) {                                                  /* release confirmation */
        if (g->pressed & BTN_A) {
            Mon *m = slot_mon(g, u->pc_side, u->cursor);
            if (m) {
                if (u->pc_side == 1) party_remove(g, u->cursor); else memset(m, 0, sizeof *m);
                note(g, DE(g, "Das POKéMON wurde freigelassen.", "The POKéMON was released."));
            }
            u->qty = 0;
        } else if (g->pressed & BTN_B) u->qty = 0;
        return 1;
    }
    if (u->pc_side == 2) {                                         /* header: change box */
        if (g->pressed & BTN_LEFT) { u->pc_box = (u->pc_box + 13) % 14; game_play_se(g, 5); }
        if (g->pressed & BTN_RIGHT) { u->pc_box = (u->pc_box + 1) % 14; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { u->pc_side = 0; u->cursor = 0; }
        if ((g->pressed & BTN_A) && !u->pc_has_held) { g->save.cur_box = u->pc_box; naming_open(g, 3, g->save.box_names[u->pc_box], 8, 0); g->ui.name_next = 2; return 1; }
    } else if (u->pc_side == 0) {
        int r = u->cursor / BOX_COLS, c = u->cursor % BOX_COLS;
        if (g->pressed & BTN_LEFT) { if (c == 0) { u->pc_side = 1; u->cursor = r > 5 ? 5 : r; } else c--; }
        if (g->pressed & BTN_RIGHT) { if (c < BOX_COLS - 1) c++; }
        if (g->pressed & BTN_UP) { if (r == 0) u->pc_side = 2; else r--; }
        if (g->pressed & BTN_DOWN) { if (r < BOX_ROWS - 1) r++; }
        if (u->pc_side == 0) u->cursor = r * BOX_COLS + c;
    } else {
        if (g->pressed & BTN_UP && u->cursor > 0) u->cursor--;
        if (g->pressed & BTN_DOWN && u->cursor < 5) u->cursor++;
        if (g->pressed & BTN_RIGHT) { u->pc_side = 0; u->cursor = (u->cursor < BOX_ROWS ? u->cursor : BOX_ROWS - 1) * BOX_COLS; }
    }
    if (g->pressed & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT)) game_play_se(g, 5);
    if (g->pressed & BTN_A) storage_pick(g);
    if ((g->pressed & BTN_SELECT) && !u->pc_has_held && u->pc_side != 2 && slot_mon(g, u->pc_side, u->cursor)) {
        if (u->pc_side == 1 && alive_in_party_except(g, u->cursor) == 0) note(g, DE(g, "Das ist dein letztes POKéMON!", "That's your last POKéMON!"));
        else u->qty = 1;
    }
    if (g->pressed & BTN_B) {
        game_play_se(g, 5);
        if (u->pc_has_held) storage_cancel_held(g);
        else { g->save.cur_box = u->pc_box; memset(u, 0, sizeof *u); return 0; }
    }
    return 1;
}

static void storage_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int i, r, c;
    uint8_t nm[16];
    const Mon *hover;
    ui_fill(fb, 0xFFB8D8A8u);
    /* party panel */
    ui_box(fb, 2, 22, 84, 102);
    ui_text_s(g, fb, 8, 4, DE(g, "TEAM", "PARTY"), UI_FG, UI_SH);
    for (i = 0; i < 6; i++) {
        int x = 6 + (i & 1) * 40, y = 26 + (i >> 1) * 32;
        if (i < g->save.nparty) ui_mon_icon(g, fb, g->save.party[i].species, x, y - 4, (int)(g->frame / 12) & 1 & (u->pc_side == 1 && u->cursor == i));
        if (u->pc_side == 1 && u->cursor == i) ui_rect(fb, x + 4, y + 26, 24, 2, 0xFF4040E0u);
    }
    /* box */
    box_name(g, u->pc_box, nm);
    ui_box(fb, 92, 2, 146, 18);
    ui_text_s(g, fb, 98, 4, "<", UI_FG, UI_SH);
    ui_text(g, fb, 140, 4, nm, UI_FG, UI_SH);
    ui_text_s(g, fb, 226, 4, ">", UI_FG, UI_SH);
    if (u->pc_side == 2) ui_rect(fb, 120, 18, 90, 2, 0xFF4040E0u);
    ui_rect(fb, 92, 22, 146, 122, 0xFF587848u);
    ui_rect(fb, 93, 23, 144, 120, 0xFFD0E8C0u);
    for (r = 0; r < BOX_ROWS; r++)
        for (c = 0; c < BOX_COLS; c++) {
            const Mon *m = &g->save.box[u->pc_box][r * BOX_COLS + c];
            int x = 93 + c * 24, y = 23 + r * 24, sel = u->pc_side == 0 && u->cursor == r * BOX_COLS + c;
            if (m->species) ui_mon_icon(g, fb, m->species, x - 4, y - 6, (int)(g->frame / 12) & 1 & sel);
            if (sel) ui_rect(fb, x + 2, y + 21, 20, 2, 0xFF4040E0u);
        }
    /* held mon follows the cursor */
    if (u->pc_has_held) {
        int x, y;
        if (u->pc_side == 1) { x = 6 + (u->cursor & 1) * 40; y = 26 + (u->cursor >> 1) * 32 - 18; }
        else if (u->pc_side == 0) { x = 93 + (u->cursor % BOX_COLS) * 24 - 4; y = 23 + (u->cursor / BOX_COLS) * 24 - 20; }
        else { x = 150; y = 4; }
        ui_mon_icon(g, fb, u->pc_held.species, x, y, 0);
    }
    /* info */
    hover = u->pc_has_held ? &u->pc_held : (u->pc_side == 2 ? NULL : slot_mon(g, u->pc_side, u->cursor));
    ui_box(fb, 2, 126, 88, 32);
    if (hover) {
        char t[16];
        mon_name(g->world, hover, nm);
        ui_text(g, fb, 8, 128, nm, UI_FG, UI_SH);
        snprintf(t, sizeof t, "Lv%d", hover->level);
        ui_text_s(g, fb, 8, 142, t, UI_FG, UI_SH);
    }
    ui_text_s(g, fb, 96, 146, u->qty ? DE(g, "Freilassen? A:Ja B:Nein", "Release? A:Yes B:No")
                                    : DE(g, "A:Nehmen SEL:Freil.", "A:Move SEL:Release"), UI_FG, UI_SH);
}

/* ---- item storage ---------------------------------------------------------------- */

static int pc_item_count(Game *g) { int n = 0; while (n < 30 && g->save.pc_items[n].id) n++; return n; }

static void pc_item_add(Game *g, unsigned id, int q)
{
    int k;
    for (k = 0; k < 30; k++) if (g->save.pc_items[k].id == id) { g->save.pc_items[k].qty = (uint16_t)(g->save.pc_items[k].qty + q > 999 ? 999 : g->save.pc_items[k].qty + q); return; }
    for (k = 0; k < 30; k++) if (!g->save.pc_items[k].id) { g->save.pc_items[k].id = (uint16_t)id; g->save.pc_items[k].qty = (uint16_t)q; return; }
}

static int items_update(Game *g)
{
    Ui *u = &g->ui;
    int idx[BAG_SLOTS], n = u->sel == 0 ? pc_item_count(g) : menu_bag_list(g, 0, idx, BAG_SLOTS);
    if (g->pressed & (BTN_LEFT | BTN_RIGHT)) { u->sel ^= 1; u->cursor = 0; u->scroll = 0; game_play_se(g, 5); return 1; }
    if (g->pressed & BTN_UP && u->cursor > 0) { u->cursor--; game_play_se(g, 5); }
    if (g->pressed & BTN_DOWN && u->cursor < n) { u->cursor++; game_play_se(g, 5); }
    if (u->cursor < u->scroll) u->scroll = u->cursor;
    if (u->cursor >= u->scroll + 7) u->scroll = u->cursor - 6;
    if (g->pressed & BTN_B || ((g->pressed & BTN_A) && u->cursor == n)) { game_play_se(g, 5); memset(u, 0, sizeof *u); return 0; }
    if (g->pressed & BTN_A) {
        if (u->sel == 0) {
            ItemSlot *s = &g->save.pc_items[u->cursor];
            if (bag_add(g, s->id, 1) == 0) {
                game_play_se(g, 5);
                if (--s->qty == 0) { int k; for (k = u->cursor; k < 29; k++) g->save.pc_items[k] = g->save.pc_items[k + 1]; memset(&g->save.pc_items[29], 0, sizeof(ItemSlot)); }
            } else note(g, DE(g, "Kein Platz im BEUTEL.", "No room in the BAG."));
        } else {
            ItemSlot *s = &g->save.bag[idx[u->cursor]];
            if (item_pocket(g->world, s->id) == 2) note(g, DE(g, "Das kann nicht abgelegt werden.", "That can't be stored."));
            else if (pc_item_count(g) >= 30 && !bag_count(g, s->id)) note(g, DE(g, "Der PC ist voll.", "The PC is full."));
            else { unsigned id = s->id; pc_item_add(g, id, 1); bag_remove(g, id, 1); game_play_se(g, 5); }
        }
    }
    return 1;
}

static void items_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int idx[BAG_SLOTS], n = u->sel == 0 ? pc_item_count(g) : menu_bag_list(g, 0, idx, BAG_SLOTS), i;
    ui_fill(fb, 0xFF90A8C8u);
    ui_box(fb, 4, 4, SCREEN_W - 8, 22);
    ui_text_s(g, fb, 20, 8, DE(g, "NEHMEN", "WITHDRAW"), u->sel == 0 ? 0xFF4040E0u : UI_FG, UI_SH);
    ui_text_s(g, fb, 130, 8, DE(g, "ABLEGEN", "DEPOSIT"), u->sel == 1 ? 0xFF4040E0u : UI_FG, UI_SH);
    ui_box(fb, 4, 30, SCREEN_W - 8, 126);
    for (i = 0; i < 7 && u->scroll + i <= n; i++) {
        int k = u->scroll + i, y = 36 + i * 16;
        if (k == n) ui_text_s(g, fb, 24, y, DE(g, "ZURÜCK", "CANCEL"), UI_FG, UI_SH);
        else {
            const ItemSlot *s = u->sel == 0 ? &g->save.pc_items[k] : &g->save.bag[idx[k]];
            uint8_t nm[16]; char q[12];
            item_name(g->world, s->id, nm);
            ui_text(g, fb, 24, y, nm, UI_FG, UI_SH);
            snprintf(q, sizeof q, "x%d", s->qty);
            ui_text_s(g, fb, 190, y, q, UI_FG, UI_SH);
        }
        if (k == u->cursor) ui_cursor(fb, 12, y + 5);
    }
}

int pc_update(Game *g) { return g->ui.mode == UI_PC ? storage_update(g) : items_update(g); }
void pc_render(Game *g, uint32_t *fb) { if (g->ui.mode == UI_PC) storage_render(g, fb); else items_render(g, fb); }
