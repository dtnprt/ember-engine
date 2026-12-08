/* Menus: start menu, party, summary, bag, multichoice, shop, save, Pokédex, trainer card. */
#include "game.h"
#include "gamedata.h"
#include "gfx.h"
#include <stdio.h>
#include <string.h>

int ui_de(const Game *g) { return g->world->rom->profile && g->world->rom->profile->lang == LANG_DE; }
#define DE(g, d, e) (ui_de(g) ? (d) : (e))

static uint32_t symo(const Game *g, const char *n) { return world_asset(g->world, n); }   /* named assets */

/* ---- drawing helpers --------------------------------------------------------------- */

void ui_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c)
{
    int i, j;
    for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) if (i >= 0 && i < SCREEN_W && j >= 0 && j < SCREEN_H) fb[j * fb_stride + i] = c;
}

void ui_fill(uint32_t *fb, uint32_t c) { ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, c); }

void ui_box(uint32_t *fb, int x, int y, int w, int h)
{
    ui_rect(fb, x + 1, y, w - 2, h, 0xFF586068u);
    ui_rect(fb, x, y + 1, w, h - 2, 0xFF586068u);
    ui_rect(fb, x + 1, y + 1, w - 2, h - 2, 0xFFB8C0C8u);
    ui_rect(fb, x + 2, y + 2, w - 4, h - 4, 0xFFFFFFFFu);
}

int ui_text(Game *g, uint32_t *fb, int x, int y, const uint8_t *t, uint32_t fg, uint32_t shadow)
{
    static uint8_t surf[SCREEN_W * 16];
    int cx = 0, px, py;
    memset(surf, 0, sizeof surf);
    for (; *t != 0xFF && cx < SCREEN_W - 8; t++) {
        if (*t == 0xFD) { t++; continue; }
        if (*t == 0xFC) { t++; if (*t == 0xFF) break; t += (*t < sizeof text_ext_len ? text_ext_len[*t] : 1) - 1; continue; }
        if (*t >= 0xF7 && *t != 0xFF && *t != 0xF0 && *t != 0xF1 && *t != 0xF2 && *t != 0xF3 && *t != 0xF4 && *t != 0xF5 && *t != 0xF6) break;
        cx += text_draw_glyph(&g->text, surf, SCREEN_W, cx, 0, *t, 0, 2, 3);
    }
    for (py = 0; py < 16; py++)
        for (px = 0; px < cx && px < SCREEN_W; px++) {
            uint8_t v = surf[py * SCREEN_W + px];
            int X = x + px, Y = y + py;
            if (v && X >= 0 && X < SCREEN_W && Y >= 0 && Y < SCREEN_H) { fb[Y * fb_stride + X] = v == 2 ? fg : shadow; gfx_mark_text(&fb[Y * fb_stride + X]); }
        }
    return cx;
}

int ui_text_s(Game *g, uint32_t *fb, int x, int y, const char *s, uint32_t fg, uint32_t shadow)
{
    uint8_t t[128];
    gen3_encode(s, t, sizeof t);
    return ui_text(g, fb, x, y, t, fg, shadow);
}

int text_width(Game *g, const uint8_t *t)
{
    int w = 0;
    for (; *t != 0xFF; t++) w += text_glyph_width(&g->text, *t);
    return w;
}

void ui_cursor(uint32_t *fb, int x, int y)
{
    int i, j;
    for (i = 0; i < 6; i++) for (j = 0; j < (i < 3 ? i + 1 : 6 - i); j++) {
        int X = x + j, Y = y + i;
        if (X >= 0 && X < SCREEN_W && Y >= 0 && Y < SCREEN_H) fb[Y * fb_stride + X] = 0xFF505050u;
    }
}

/* ---- Pokémon icons ------------------------------------------------------------------ */

void ui_mon_icon(Game *g, uint32_t *fb, unsigned species, int x, int y, int frame)
{
    const Rom *r = g->world->assets;
    uint32_t tbl = symo(g, "gMonIconTable"), idx = symo(g, "gMonIconPaletteIndices"), pals = symo(g, "gMonIconPalettes"), p;
    uint32_t pal[16];
    int i, t, k, pi;
    if (!tbl || !idx || !pals || species > 439) return;
    p = rom_u32(r, tbl + species * 4);
    if ((p >> 24) != 8) return;
    p &= 0xFFFFFF;
    if (p + 1024 > r->size) return;
    pi = r->data[idx + species];
    if (pi > 2) pi = 0;
    for (i = 0; i < 16; i++) {
        unsigned c = r->data[pals + pi * 32 + i * 2] | r->data[pals + pi * 32 + i * 2 + 1] << 8;
        pal[i] = 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
    }
    p += (uint32_t)(frame & 1) * 512;
    for (t = 0; t < 16; t++)
        for (k = 0; k < 64; k++) {
            uint8_t b = r->data[p + t * 32 + k / 2];
            unsigned v = (k & 1) ? b >> 4 : b & 15;
            int X = x + (t & 3) * 8 + (k & 7), Y = y + (t >> 2) * 8 + (k >> 3);
            if (v && X >= 0 && X < SCREEN_W && Y >= 0 && Y < SCREEN_H) fb[Y * fb_stride + X] = pal[v];
        }
}

/* ---- HP bar ----------------------------------------------------------------------------- */

static void hp_bar(uint32_t *fb, int x, int y, int hp, int maxhp, int w)
{
    int fill = maxhp ? hp * w / maxhp : 0, pct = maxhp ? hp * 100 / maxhp : 0;
    if (hp > 0 && fill < 1) fill = 1;
    ui_rect(fb, x, y, w + 2, 5, 0xFF404848u);
    ui_rect(fb, x + 1, y + 1, w, 3, 0xFFD0D0D0u);
    ui_rect(fb, x + 1, y + 1, fill, 3, pct > 50 ? 0xFF60D070u : pct > 20 ? 0xFF30C8F8u : 0xFF4040E0u);
}

static const char *status_label(const Game *g, unsigned st)
{
    if (st & 7) return DE(g, "SLF", "SLP");
    if (st & 0x88) return DE(g, "GIF", "PSN");
    if (st & 0x10) return DE(g, "BRT", "BRN");
    if (st & 0x20) return DE(g, "GFR", "FRZ");
    if (st & 0x40) return DE(g, "PAR", "PAR");
    return NULL;
}

/* ---- party screen --------------------------------------------------------------------- */

void menu_draw_party(Game *g, uint32_t *fb, int cursor, const char *prompt)
{
    int i;
    ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, 0xFF706048u);
    for (i = 0; i < 18; i++) ui_rect(fb, 0, i * 9, SCREEN_W, 4, 0xFF786850u);
    for (i = 0; i < 6; i++) {
        int x = i == 0 ? 4 : 92, y = i == 0 ? 20 : 4 + (i - 1) * 24, w = i == 0 ? 84 : 144, h = i == 0 ? 56 : 22;
        Mon *m = &g->save.party[i];
        uint8_t nm[16];
        char t[24];
        uint32_t bg = i == cursor ? 0xFF98D8F8u : 0xFFE8E0D0u;
        if (i >= g->save.nparty) {
            if (i > 0) { ui_rect(fb, x, y, w, h, 0xFF605040u); ui_rect(fb, x + 1, y + 1, w - 2, h - 2, 0xFF887860u); }
            continue;
        }
        ui_rect(fb, x, y, w, h, i == cursor ? 0xFFF8F8F8u : 0xFF404040u);
        ui_rect(fb, x + 1, y + 1, w - 2, h - 2, m->hp ? bg : 0xFFB0A0E0u);
        ui_mon_icon(g, fb, m->is_egg ? 412 : m->species, i == 0 ? x + 2 : x + 1, i == 0 ? y + 4 : y - 8, (int)(g->frame / 12) & (i == cursor));
        mon_name(g->world, m, nm);
        if (m->is_egg) { ui_text(g, fb, x + 34, y + (i == 0 ? 6 : 3), nm, UI_FG, UI_SH); continue; }
        if (i == 0) {
            ui_text(g, fb, x + 34, y + 6, nm, UI_FG, UI_SH);
            snprintf(t, sizeof t, "Lv%d", m->level); ui_text_s(g, fb, x + 34, y + 20, t, UI_FG, UI_SH);
            hp_bar(fb, x + 8, y + 38, m->hp, m->maxhp, 48);
            snprintf(t, sizeof t, "%d/%d", m->hp, m->maxhp); ui_text_s(g, fb, x + 30, y + 42, t, UI_FG, UI_SH);
            if (status_label(g, m->status)) ui_text_s(g, fb, x + 4, y + 42, status_label(g, m->status), 0xFF2020C0u, UI_SH);
        } else {
            ui_text(g, fb, x + 34, y + 3, nm, UI_FG, UI_SH);
            snprintf(t, sizeof t, "Lv%d", m->level); ui_text_s(g, fb, x + 90, y + 3, t, UI_FG, UI_SH);
            hp_bar(fb, x + 34, y + 16, m->hp, m->maxhp, 48);
            snprintf(t, sizeof t, "%d/%d", m->hp, m->maxhp); ui_text_s(g, fb, x + 88, y + 10, t, UI_FG, UI_SH);
        }
    }
    {
        int cy = 132;
        ui_box(fb, 0, cy, cursor == 6 ? 160 : 176, 28);
        ui_text_s(g, fb, 8, cy + 6, prompt, UI_FG, UI_SH);
        ui_rect(fb, 180, 136, 56, 20, cursor == 6 ? 0xFFF8F8F8u : 0xFF404040u);
        ui_rect(fb, 181, 137, 54, 18, cursor == 6 ? 0xFF98D8F8u : 0xFFE8E0D0u);
        ui_text_s(g, fb, 186, 138, DE(g, "ZURÜCK", "CANCEL"), UI_FG, UI_SH);
    }
}

static void party_nav(Game *g, int *cur, int allow_cancel)
{
    int n = g->save.nparty;
    if (g->pressed & BTN_UP) { *cur = *cur == 6 ? n - 1 : *cur - 1; if (*cur < 0) *cur = allow_cancel ? 6 : n - 1; game_play_se(g, 5); }
    if (g->pressed & BTN_DOWN) { *cur = *cur == 6 ? 0 : *cur + 1; if (*cur >= n && *cur != 6) *cur = allow_cancel ? 6 : 0; game_play_se(g, 5); }
    if (g->pressed & BTN_LEFT && *cur > 0 && *cur < 6) { *cur = 0; game_play_se(g, 5); }
    if (g->pressed & BTN_RIGHT && *cur == 0 && n > 1) { *cur = 1; game_play_se(g, 5); }
}

/* ---- summary --------------------------------------------------------------------------- */

static void draw_summary(Game *g, uint32_t *fb, int slot)
{
    Mon *m = &g->save.party[slot];
    uint8_t pix[64 * 64], nm[16];
    uint32_t pal[16];
    char t[40];
    int i, y;
    SpeciesData sd;
    static const char *sdn[6] = { "KP", "ANGRIFF", "VERT.", "INIT.", "SP.-ANG.", "SP.-VERT." };
    static const char *sen[6] = { "HP", "ATTACK", "DEFENSE", "SPEED", "SP. ATK", "SP. DEF" };
    int vals[6];
    ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, 0xFFF8F0E0u);
    ui_rect(fb, 0, 0, SCREEN_W, 18, 0xFF3870D0u);
    ui_text_s(g, fb, 6, 1, DE(g, "POKéMON-INFO", "POKéMON INFO"), 0xFFFFFFFFu, 0xFF404040u);
    ui_box(fb, 4, 22, 80, 84);
    if (!load_mon_pic(g->world, m->species, 1, pix, pal)) {
        int x, yy;
        for (yy = 0; yy < 64; yy++) for (x = 0; x < 64; x++) if (pix[yy * 64 + x]) fb[(34 + yy) * fb_stride + 12 + x] = pal[pix[yy * 64 + x]];
    }
    mon_name(g->world, m, nm);
    ui_text(g, fb, 8, 108, nm, UI_FG, UI_SH);
    snprintf(t, sizeof t, "Lv%d", m->level); ui_text_s(g, fb, 8, 124, t, UI_FG, UI_SH);
    if (!species_data(g->world, m->species, &sd)) {
        int k;
        for (k = 0; k < 2; k++) {
            uint8_t ty[8];
            if (k == 1 && sd.types[1] == sd.types[0]) break;
            type_name(g->world, sd.types[k], ty);
            ui_rect(fb, 48 + k * 0, 124 + k * 16, 0, 0, 0);
            ui_text(g, fb, 44 + k * 42, 124, ty, 0xFF3060A0u, UI_SH);
        }
    }
    vals[0] = m->maxhp; vals[1] = m->atk; vals[2] = m->def; vals[3] = m->spe; vals[4] = m->spa; vals[5] = m->spd;
    ui_box(fb, 92, 22, 144, 66);
    for (i = 0; i < 6; i++) {
        y = 24 + (i % 3) * 20;
        if (i == 0) snprintf(t, sizeof t, "%d/%d", m->hp, m->maxhp); else snprintf(t, sizeof t, "%d", vals[i]);
        ui_text_s(g, fb, 96 + (i / 3) * 70, y, DE(g, sdn[i], sen[i]), 0xFF606060u, UI_SH);
        ui_text_s(g, fb, 96 + (i / 3) * 70 + (i == 0 ? 0 : 44), y + (i == 0 ? 9 : 0), t, UI_FG, UI_SH);
    }
    ui_box(fb, 92, 90, 144, 68);
    for (i = 0; i < 4; i++) {
        MoveData md;
        uint8_t mn[16];
        y = 92 + i * 16;
        if (!m->moves[i]) { ui_text_s(g, fb, 98, y, "-", UI_FG, UI_SH); continue; }
        move_name(g->world, m->moves[i], mn);
        ui_text(g, fb, 98, y, mn, UI_FG, UI_SH);
        if (!move_data(g->world, m->moves[i], &md)) { snprintf(t, sizeof t, "%d/%d", m->pp[i], mon_max_pp(g->world, m, i)); ui_text_s(g, fb, 196, y, t, UI_FG, UI_SH); }
    }
    {
        uint8_t an[16];
        ability_name(g->world, mon_ability(g->world, m), an);
        ui_text(g, fb, 8, 140, an, 0xFF306030u, UI_SH);
    }
    if (m->item) { uint8_t in[20]; item_name(g->world, m->item, in); ui_text(g, fb, 96, 4 + 0, in, 0xFFFFFFFFu, 0xFF404040u); }
    {
        uint32_t need = 0;
        if (!m->item && !species_data(g->world, m->species, &sd) && m->level < 100) need = exp_for_level(g->world, sd.growth, m->level + 1) - m->exp;
        snprintf(t, sizeof t, DE(g, "EP %u (+%u)", "EXP %u (+%u)"), m->exp, need);
        if (!m->item) ui_text_s(g, fb, 96, 4, t, 0xFFFFFFFFu, 0xFF404040u);
    }
}

/* ---- bag --------------------------------------------------------------------------------- */

int menu_bag_list(Game *g, int filter, int *out, int max)
{
    int i, n = 0, pass;
    /* order by pocket: items, balls, key items, TMs, berries */
    static const int order[5] = { 1, 3, 5, 4, 2 };
    for (pass = 0; pass < 5; pass++)
        for (i = 0; i < BAG_SLOTS && n < max; i++) {
            unsigned id = g->save.bag[i].id;
            int p;
            if (!id || !g->save.bag[i].qty) continue;
            p = item_pocket(g->world, id);
            if (p < 1 || p > 5) p = 1;
            if (p != order[pass]) continue;
            if (filter == 1 && !item_is_medicine(id)) continue;
            if (filter == 3 && !item_is_ball(id)) continue;
            if (filter == 9 && !bt_item_usable_in_battle(g, id)) continue;
            out[n++] = i;
        }
    return n;
}

void menu_draw_bag(Game *g, uint32_t *fb, int cursor, int scroll, int filter)
{
    int idx[BAG_SLOTS], n = menu_bag_list(g, filter, idx, BAG_SLOTS), i;
    char t[24];
    ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, 0xFF58A8E8u);
    for (i = 0; i < 20; i++) ui_rect(fb, 0, i * 8, SCREEN_W, 3, 0xFF60B0F0u);
    ui_box(fb, 4, 4, 84, 100);
    ui_text_s(g, fb, 14, 8, DE(g, "BEUTEL", "BAG"), UI_FG, UI_SH);
    {   /* a simple bag drawing */
        ui_rect(fb, 22, 34, 48, 50, 0xFF3050A0u); ui_rect(fb, 26, 38, 40, 42, 0xFF4878D0u); ui_rect(fb, 30, 28, 32, 8, 0xFF3050A0u);
        ui_rect(fb, 40, 52, 12, 8, 0xFFF8D040u);
    }
    ui_box(fb, 92, 4, 144, 122);
    for (i = 0; i < 7; i++) {
        int k = scroll + i, y = 10 + i * 16;
        uint8_t nm[20];
        if (k > n) break;
        if (k == n) { ui_text_s(g, fb, 104, y, DE(g, "ZURÜCK", "CLOSE BAG"), UI_FG, UI_SH); }
        else {
            ItemSlot *s = &g->save.bag[idx[k]];
            item_name(g->world, s->id, nm);
            ui_text(g, fb, 104, y, nm, UI_FG, UI_SH);
            if (item_pocket(g->world, s->id) != 2) { snprintf(t, sizeof t, "x%d", s->qty); ui_text_s(g, fb, 208, y, t, UI_FG, UI_SH); }
        }
        if (k == cursor) ui_cursor(fb, 97, y + 5);
    }
    ui_box(fb, 4, 108, 84, 48);
    snprintf(t, sizeof t, "%u$", g->save.money);
    ui_text_s(g, fb, 10, 112, DE(g, "GELD", "MONEY"), UI_FG, UI_SH);
    ui_text_s(g, fb, 10, 130, t, UI_FG, UI_SH);
}

static int bag_nav(Game *g, int filter)
{
    int idx[BAG_SLOTS], n = menu_bag_list(g, filter, idx, BAG_SLOTS);
    Ui *u = &g->ui;
    if (g->pressed & BTN_UP && u->cursor > 0) { u->cursor--; game_play_se(g, 5); }
    if (g->pressed & BTN_DOWN && u->cursor < n) { u->cursor++; game_play_se(g, 5); }
    if (u->cursor < u->scroll) u->scroll = u->cursor;
    if (u->cursor >= u->scroll + 7) u->scroll = u->cursor - 6;
    if (u->cursor > n) u->cursor = n;
    return n;
}

/* ---- start menu --------------------------------------------------------------------------- */

enum { SM_DEX, SM_MON, SM_BAG, SM_CARD, SM_SAVE, SM_EXIT, SM_OPTION };

static int start_items(Game *g, int *out)
{
    int n = 0;
    if (flag_get(g, sys_flag(g, SF_POKEDEX_GET))) out[n++] = SM_DEX;
    if (g->save.nparty || flag_get(g, sys_flag(g, SF_POKEMON_GET))) out[n++] = SM_MON;
    out[n++] = SM_BAG; out[n++] = SM_CARD; out[n++] = SM_SAVE; out[n++] = SM_OPTION; out[n++] = SM_EXIT;
    return n;
}

void menu_open_options(Game *g)
{
    Ui *u = &g->ui;
    if (u->mode != UI_NONE && u->mode != UI_START) return;
    u->ret_mode = u->mode; u->mode = UI_OPTIONS; u->cursor = 0; u->scroll = 0;
}

void menu_open_start(Game *g)
{
    Ui *u = &g->ui;
    int keep = u->ret_cursor;
    memset(u, 0, sizeof *u);
    u->mode = UI_START; u->cursor = keep;
}

static void close_ui(Game *g) { int c = g->ui.ret_cursor; memset(&g->ui, 0, sizeof g->ui); g->ui.ret_cursor = c; }

void menu_open_multichoice(Game *g, int x, int y, unsigned list, int deflt, int can_cancel)
{
    Ui *u = &g->ui;
    char key[32];
    int n, i;
    memset(u, 0, sizeof *u);
    snprintf(key, sizeof key, "multichoice/%u", list);
    n = list < 0x10000 ? game_text_count(g->world, key) : 0;
    if (n < 1 || n > 32) { g->save.svars[0xD] = 127; return; }
    for (i = 0; i < n; i++) u->items[i] = 0x02000000u | list << 8 | (uint32_t)i;   /* text i of the multichoice list */
    u->ncount = n; u->mode = UI_MULTI; u->cursor = deflt < n ? deflt : 0; u->qty = can_cancel;
    u->x = x * 8; u->y = y * 8;
    {
        int w = 0;
        for (i = 0; i < n; i++) {
            const uint8_t *t = game_text(g->world, key, i);
            if (t) { int tw = text_width(g, t); if (tw > w) w = tw; }
        }
        u->w = w + 24;
        if (u->x + u->w > SCREEN_W) u->x = SCREEN_W - u->w;
        if (u->y + n * 16 + 8 > SCREEN_H) u->y = SCREEN_H - n * 16 - 8;
    }
}

void menu_open_choice(Game *g, int x, int y, const uint8_t *const *texts, const uint8_t *results, int n, int can_cancel)
{
    Ui *u = &g->ui;
    int i, k, w = 0;
    memset(u, 0, sizeof *u);
    if (n > 8) n = 8;
    for (i = 0; i < n; i++) {
        int tw;
        for (k = 0; k < 23 && texts[i][k] != 0xFF; k++) u->ctext[i][k] = texts[i][k];
        u->ctext[i][k] = 0xFF;
        u->items[i] = 0x01000000u | (uint32_t)i;
        u->res[i] = results ? results[i] : (uint8_t)i;
        tw = text_width(g, u->ctext[i]); if (tw > w) w = tw;
    }
    u->use_res = 1; u->ncount = n; u->mode = UI_MULTI; u->qty = can_cancel;
    u->x = x; u->y = y; u->w = w + 24;
    if (u->x + u->w > SCREEN_W) u->x = SCREEN_W - u->w;
}

void menu_open_shop(Game *g, uint32_t list)
{
    const Rom *r = g->world->code;
    Ui *u = &g->ui;
    uint32_t o = list & 0xFFFFFF;
    int n = 0;
    memset(u, 0, sizeof *u);
    while (o + 2 <= r->size && n < 31) {
        unsigned id = r->data[o] | r->data[o + 1] << 8;
        if (!id) break;
        u->items[n++] = id; o += 2;
    }
    u->ncount = n; u->mode = UI_SHOP; u->sel = 0; u->from = 0;   /* from: 0 top menu (buy/sell/quit), 1 buy list, 2 sell list */
}

static void note(Game *g, const char *s) { gen3_encode(s, g->ui.note, sizeof g->ui.note); g->ui.note_t = 90; }
static void note3(Game *g, const uint8_t *t) { int k; for (k = 0; k < 95 && t[k] != 0xFF; k++) g->ui.note[k] = t[k]; g->ui.note[k] = 0xFF; g->ui.note_t = 120; }

static void use_field_item(Game *g, unsigned id)
{
    Ui *u = &g->ui;
    if (field_use_key_item(g, id)) return;
    if (item_is_medicine(id) || (id >= 63 && id <= 71 && id != 68)) {        /* medicine, vitamins, PP Up/Max */
        u->pending_item = (uint16_t)id; u->mode = UI_PICK_MON; u->cursor = 0; u->purpose = 1;
        return;
    }
    if (id >= 289 && id <= 346) { u->pending_item = (uint16_t)id; u->mode = UI_PICK_MON; u->cursor = 0; u->purpose = 4; return; }
    if (id >= 93 && id <= 98) { u->pending_item = (uint16_t)id; u->mode = UI_PICK_MON; u->cursor = 0; u->purpose = 5; return; }
    if (id == 68) { u->pending_item = (uint16_t)id; u->mode = UI_PICK_MON; u->cursor = 0; u->purpose = 6; return; }
    if (id == 86 || id == 83 || id == 84) {
        g->repel_steps = id == 86 ? 100 : id == 83 ? 200 : 250;
        bag_remove(g, id, 1);
        note(g, DE(g, "SCHUTZ wurde eingesetzt.", "You used a REPEL."));
        close_ui(g);
        return;
    }
    note(g, DE(g, "Das kann hier nicht benutzt werden.", "You can't use that here."));
}

int menu_update(Game *g)
{
    Ui *u = &g->ui;
    const Rom *r = g->world->rom;
    switch (u->mode) {
    case UI_NONE: return 0;
    case UI_NAMING: case UI_GENDER: case UI_NICK_ASK: return naming_update(g);
    case UI_PC: case UI_PC_ITEMS: return pc_update(g);
    case UI_FLY: return field_update_ui(g);
    case UI_LEARN: case UI_EVOLVE: return learn_ui_update(g);
    case UI_HATCH: return hatch_update(g);
    case UI_TRADE: case UI_SLOTS: case UI_CLOCK: case UI_STARTER: return specials_ui_update(g);
    case UI_OPTIONS:
        if (g->pressed & BTN_UP) { u->cursor = (u->cursor + GO_COUNT - 1) % GO_COUNT; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { u->cursor = (u->cursor + 1) % GO_COUNT; game_play_se(g, 5); }
        if (g->pressed & (BTN_LEFT | BTN_RIGHT | BTN_A)) { gfx_opt_step(u->cursor, (g->pressed & BTN_LEFT) ? -1 : 1); game_play_se(g, 5); }
        if (u->cursor < u->scroll) u->scroll = u->cursor;
        if (u->cursor >= u->scroll + 7) u->scroll = u->cursor - 6;
        if (g->pressed & (BTN_B | BTN_START)) {
            game_play_se(g, 5);
            if (u->ret_mode == UI_START) { u->mode = UI_START; u->cursor = u->ret_cursor; }
            else close_ui(g);
        }
        return 1;
    case UI_START: {
        int it[8], n = start_items(g, it);
        if (u->cursor >= n) u->cursor = n - 1;
        if (g->pressed & BTN_UP) { u->cursor = (u->cursor + n - 1) % n; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { u->cursor = (u->cursor + 1) % n; game_play_se(g, 5); }
        if (g->pressed & (BTN_B | BTN_START)) { u->ret_cursor = u->cursor; close_ui(g); g->ui.ret_cursor = u->ret_cursor; return 0; }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            u->ret_cursor = u->cursor;
            switch (it[u->cursor]) {
            case SM_DEX: u->mode = UI_DEX; u->scroll = 0; u->cursor = 0; break;
            case SM_MON: if (g->save.nparty) { u->mode = UI_PARTY; u->cursor = 0; u->sel = -1; } break;
            case SM_BAG: u->mode = UI_BAG; u->cursor = 0; u->scroll = 0; break;
            case SM_CARD: u->mode = UI_TRAINER_CARD; break;
            case SM_SAVE: u->mode = UI_SAVE_CONFIRM; u->sel = 0; break;
            case SM_OPTION: menu_open_options(g); break;
            default: close_ui(g); break;
            }
        }
        return 1; }
    case UI_PARTY: case UI_PICK_MON:
        party_nav(g, &u->cursor, 1);
        if (g->pressed & BTN_B) {
            game_play_se(g, 5);
            if (u->mode == UI_PICK_MON && (u->purpose == 2 || u->purpose == 9)) { g->save.svars[4] = 0xFF; close_ui(g); return 0; }
            if (u->mode == UI_PICK_MON && u->purpose == 8) { g->save.svars[0xD] = 0; close_ui(g); return 0; }
            if (u->sel >= 0 && u->mode == UI_PARTY && u->sel != -1) { u->sel = -1; return 1; }
            if (u->mode == UI_PICK_MON && u->purpose != 3) { u->mode = UI_BAG; return 1; }
            u->mode = UI_START; u->cursor = u->ret_cursor; return 1;
        }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (u->cursor == 6) {
                if (u->mode == UI_PICK_MON && (u->purpose == 2 || u->purpose == 9)) { g->save.svars[4] = 0xFF; close_ui(g); return 0; }
                if (u->mode == UI_PICK_MON && u->purpose == 8) { g->save.svars[0xD] = 0; close_ui(g); return 0; }
                if (u->mode == UI_PICK_MON) { u->mode = UI_BAG; return 1; }
                u->mode = UI_START; u->cursor = u->ret_cursor; return 1;
            }
            if (u->mode == UI_PICK_MON) {
                if (u->purpose == 3) {                                 /* Softboiled / Milk Drink */
                    Mon *src = &g->save.party[u->from], *dst = &g->save.party[u->cursor];
                    int amt = src->maxhp / 5;
                    if (u->cursor == u->from || !dst->hp || dst->hp >= dst->maxhp) { note(g, DE(g, "Das hätte keine Wirkung.", "It won't have any effect.")); return 1; }
                    if (amt > dst->maxhp - dst->hp) amt = dst->maxhp - dst->hp;
                    src->hp = (uint16_t)(src->hp - amt); dst->hp = (uint16_t)(dst->hp + amt);
                    game_play_se(g, 1); u->mode = UI_PARTY;
                    return 1;
                }
                if (u->purpose == 2) { g->save.svars[4] = (uint16_t)u->cursor; close_ui(g); return 0; }
                if (u->purpose == 9) {                                 /* move relearner: slot + number of moves to relearn */
                    uint16_t tmp[32];
                    g->save.svars[4] = (uint16_t)u->cursor;
                    g->save.svars[5] = (uint16_t)(g->save.party[u->cursor].is_egg ? 0 : relearnable_moves(g->world, &g->save.party[u->cursor], tmp, 32));
                    close_ui(g); return 0;
                }
                if (u->purpose == 8) {                                 /* move tutor */
                    Mon *m = &g->save.party[u->cursor];
                    unsigned tut = u->pending_item, mv = tutor_move(g->world, (int)tut);
                    if (m->is_egg || !mon_can_learn_tutor(g->world, m->species, (int)tut)) {
                        uint8_t nm[16], mn[16], t[96]; int n;
                        mon_name(g->world, m, nm); move_name(g->world, mv, mn);
                        n = 0; { int k = 0; while (nm[k] != 0xFF && n < 40) t[n++] = nm[k++]; }
                        n += gen3_encode(DE(g, " kann ", " can't learn "), t + n, 20) ;
                        { int k = 0; while (mn[k] != 0xFF && n < 80) t[n++] = mn[k++]; }
                        gen3_encode(DE(g, " nicht erlernen.", "."), t + n, 20);
                        note3(g, t);
                        return 1;
                    }
                    learn_open(g, u->cursor, mv, LEARN_TUTOR, 0);
                    return 1;
                }
                if (g->save.party[u->cursor].is_egg && u->purpose >= 4) { game_play_se(g, 7); return 1; }
                if (u->purpose == 4) { learn_use_tm(g, u->cursor, u->pending_item); return 1; }
                if (u->purpose == 5) { if (!learn_use_stone(g, u->cursor, u->pending_item)) note(g, DE(g, "Das hätte keine Wirkung.", "It won't have any effect.")); return 1; }
                if (u->purpose == 6) {
                    if (learn_level_up(g, u->cursor)) bag_remove(g, 68, 1);
                    else note(g, DE(g, "Das hätte keine Wirkung.", "It won't have any effect."));
                    return 1;
                }
                {
                    uint8_t msg[96];
                    if (item_use_on_mon(g, u->pending_item, &g->save.party[u->cursor], msg)) {
                        bag_remove(g, u->pending_item, 1); note3(g, msg); game_play_se(g, 1);
                        if (!bag_count(g, u->pending_item)) { u->mode = UI_BAG; }
                    } else note(g, DE(g, "Das hätte keine Wirkung.", "It won't have any effect."));
                }
                return 1;
            }
            if (u->sel >= 0 && u->sel != u->cursor && u->sel < g->save.nparty) {     /* finish a switch */
                Mon t = g->save.party[u->sel];
                g->save.party[u->sel] = g->save.party[u->cursor]; g->save.party[u->cursor] = t;
                u->sel = -1;
                return 1;
            }
            u->mode = UI_PARTY_ACTION; u->from = u->cursor; u->qty = 0;
        }
        return 1;
    case UI_PARTY_ACTION: {
        uint16_t fm[4];
        int nf = field_moves_of(g, &g->save.party[u->from], fm), sel;
        if (g->pressed & BTN_UP && u->qty > 0) { u->qty--; game_play_se(g, 5); }
        if (g->save.party[u->from].is_egg) nf = 0;
        if (u->sel == 100) {                                            /* ITEM: give / take */
            Mon *m = &g->save.party[u->from];
            if (g->pressed & (BTN_UP | BTN_DOWN)) { u->scroll = u->scroll ? 0 : 1; game_play_se(g, 5); }
            if (g->pressed & BTN_B) { u->sel = -1; game_play_se(g, 5); return 1; }
            if (g->pressed & BTN_A) {
                game_play_se(g, 5);
                if (u->scroll == 0) { u->mode = UI_BAG; u->purpose = 7; u->cursor = 0; u->scroll = 0; u->sel = -1; return 1; }
                if (!m->item) note(g, DE(g, "Es trägt kein Item.", "It isn't holding anything."));
                else if (bag_add(g, m->item, 1)) note(g, DE(g, "Der BEUTEL ist voll.", "The BAG is full."));
                else { uint8_t nm[20], msg[96]; int k = 0, j; item_name(g->world, m->item, nm);
                       for (j = 0; nm[j] != 0xFF; j++) msg[k++] = nm[j];
                       gen3_encode(DE(g, " wurde in den BEUTEL gepackt.", " was put in the BAG."), msg + k, 96 - k);
                       note3(g, msg); m->item = 0; }
                u->sel = -1;
            }
            return 1;
        }
        if (g->pressed & BTN_DOWN && u->qty < nf + 3) { u->qty++; game_play_se(g, 5); }
        if (g->pressed & BTN_B) { u->mode = UI_PARTY; game_play_se(g, 5); }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (u->qty < nf) { field_use_move(g, u->from, fm[u->qty]); return g->ui.mode != UI_NONE; }
            sel = u->qty - nf;
            if (sel == 0) { u->mode = UI_SUMMARY; u->sel = u->from; }
            else if (sel == 1) { u->mode = UI_PARTY; u->sel = u->from; }
            else if (sel == 2) { if (g->save.party[u->from].is_egg) game_play_se(g, 7); else { u->sel = 100; u->scroll = 0; } }
            else u->mode = UI_PARTY;
        }
        return 1; }
    case UI_SUMMARY:
        if (g->pressed & (BTN_A | BTN_B)) { u->mode = UI_PARTY; u->sel = -1; game_play_se(g, 5); }
        if (g->pressed & BTN_UP && u->from > 0) { u->from--; }
        if (g->pressed & BTN_DOWN && u->from + 1 < g->save.nparty) { u->from++; }
        u->cursor = u->from;
        return 1;
    case UI_BAG: {
        int idx[BAG_SLOTS], n = bag_nav(g, 0);
        menu_bag_list(g, 0, idx, BAG_SLOTS);
        if (u->purpose == 7) {                                        /* choosing an item to give to party[from] */
            if ((g->pressed & BTN_B) || ((g->pressed & BTN_A) && u->cursor >= n)) { u->mode = UI_PARTY; u->purpose = 0; u->cursor = u->from; game_play_se(g, 5); return 1; }
            if (g->pressed & BTN_A) {
                unsigned id = g->save.bag[idx[u->cursor]].id;
                Mon *m = &g->save.party[u->from];
                game_play_se(g, 5);
                if (item_pocket(g->world, id) == 2) { note(g, DE(g, "Das kann nicht getragen werden.", "That can't be held.")); return 1; }
                bag_remove(g, id, 1);
                if (m->item) bag_add(g, m->item, 1);
                m->item = (uint16_t)id;
                u->mode = UI_PARTY; u->purpose = 0; u->cursor = u->from;
                { uint8_t nm[20], msg[96]; int k = 0, j; mon_name(g->world, m, nm); for (j = 0; nm[j] != 0xFF; j++) msg[k++] = nm[j];
                  gen3_encode(DE(g, " trägt jetzt ", " is now holding "), msg + k, 96 - k); while (msg[k] != 0xFF) k++;
                  item_name(g->world, id, nm); for (j = 0; nm[j] != 0xFF && k < 94; j++) msg[k++] = nm[j]; msg[k++] = 0xAB; msg[k] = 0xFF; note3(g, msg); }
            }
            return 1;
        }
        if (g->pressed & BTN_B) { u->mode = UI_START; u->cursor = u->ret_cursor; game_play_se(g, 5); return 1; }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (u->cursor >= n) { u->mode = UI_START; u->cursor = u->ret_cursor; return 1; }
            u->pending_item = g->save.bag[idx[u->cursor]].id;
            u->mode = UI_BAG_ACTION; u->qty = 0;
        }
        return 1; }
    case UI_BAG_ACTION:
        if (g->pressed & BTN_UP && u->qty > 0) { u->qty--; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN && u->qty < 2) { u->qty++; game_play_se(g, 5); }
        if (g->pressed & BTN_B) { u->mode = UI_BAG; game_play_se(g, 5); }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (u->qty == 0) { u->mode = UI_BAG; use_field_item(g, u->pending_item); }
            else if (u->qty == 1) {
                if (item_pocket(g->world, u->pending_item) == 2) note(g, DE(g, "Das ist zu wichtig!", "That's too important to toss!"));
                else bag_remove(g, u->pending_item, 1);
                u->mode = UI_BAG;
            } else u->mode = UI_BAG;
        }
        return 1;
    case UI_DEX:
        if (g->pressed & BTN_UP && u->cursor > 1) u->cursor--;
        if (g->pressed & BTN_DOWN && u->cursor < 386) u->cursor++;
        if (g->pressed & BTN_LEFT) u->cursor = u->cursor > 8 ? u->cursor - 8 : 1;
        if (g->pressed & BTN_RIGHT) u->cursor = u->cursor + 8 < 386 ? u->cursor + 8 : 386;
        if (!u->cursor) u->cursor = 1;
        if (u->cursor < u->scroll + 1) u->scroll = u->cursor - 1;
        if (u->cursor > u->scroll + 8) u->scroll = u->cursor - 8;
        if (g->pressed & BTN_B) { u->mode = UI_START; u->cursor = u->ret_cursor; game_play_se(g, 5); }
        return 1;
    case UI_TRAINER_CARD:
        if (g->pressed & (BTN_A | BTN_B)) { u->mode = UI_START; u->cursor = u->ret_cursor; game_play_se(g, 5); }
        return 1;
    case UI_SAVE_CONFIRM:
        if (g->pressed & BTN_UP) u->sel = 0;
        if (g->pressed & BTN_DOWN) u->sel = 1;
        if (g->pressed & (BTN_A | BTN_B)) {
            if ((g->pressed & BTN_A) && u->sel == 0) {
                g->want_save = 1;
                game_play_se(g, 48);
                note(g, DE(g, "Spiel gespeichert.", "Game saved."));
            }
            close_ui(g);
        }
        return 1;
    case UI_MULTI:
        if (g->msg.state == MSG_PRINT) return 1;
        if (g->pressed & BTN_UP) { u->cursor = (u->cursor + u->ncount - 1) % u->ncount; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { u->cursor = (u->cursor + 1) % u->ncount; game_play_se(g, 5); }
        if (g->pressed & BTN_A) { g->save.svars[u->res_var ? u->res_var : 0xD] = (uint16_t)(u->use_res ? u->res[u->cursor] : u->cursor); close_ui(g); game_play_se(g, 5); g->pressed = 0; }
        else if ((g->pressed & BTN_B) && u->qty) { g->save.svars[u->res_var ? u->res_var : 0xD] = (uint16_t)(u->use_res && u->res_cancel ? u->res_cancel : 127); close_ui(g); game_play_se(g, 5); g->pressed = 0; }
        return 1;
    case UI_SHOP:
        if (u->from == 0) {
            if (g->pressed & BTN_UP && u->sel > 0) { u->sel--; game_play_se(g, 5); }
            if (g->pressed & BTN_DOWN && u->sel < 2) { u->sel++; game_play_se(g, 5); }
            if (g->pressed & BTN_B) { close_ui(g); game_play_se(g, 5); g->pressed = 0; return 0; }
            if (g->pressed & BTN_A) {
                game_play_se(g, 5);
                if (u->sel == 0) { u->from = 1; u->cursor = 0; u->scroll = 0; }
                else if (u->sel == 1) { u->from = 2; u->cursor = 0; u->scroll = 0; }
                else { close_ui(g); g->pressed = 0; return 0; }
            }
            return 1;
        }
        if (u->from == 1) {
            int n = u->ncount;
            if (g->pressed & BTN_UP && u->cursor > 0) { u->cursor--; game_play_se(g, 5); }
            if (g->pressed & BTN_DOWN && u->cursor < n) { u->cursor++; game_play_se(g, 5); }
            if (u->cursor < u->scroll) u->scroll = u->cursor;
            if (u->cursor >= u->scroll + 6) u->scroll = u->cursor - 5;
            if (g->pressed & BTN_B || ((g->pressed & BTN_A) && u->cursor == n)) { u->from = 0; game_play_se(g, 5); return 1; }
            if (g->pressed & BTN_A) {
                unsigned price = item_price(g->world, u->items[u->cursor]);
                game_play_se(g, 5);
                if (price > g->save.money) note(g, DE(g, "Du hast nicht genug Geld.", "You don't have enough money."));
                else { u->mode = UI_SHOP_QTY; u->qty = 1; u->pending_item = (uint16_t)u->items[u->cursor]; }
            }
            return 1;
        }
        {   /* sell */
            int idx[BAG_SLOTS], n = bag_nav(g, 0);
            menu_bag_list(g, 0, idx, BAG_SLOTS);
            if (g->pressed & BTN_B || ((g->pressed & BTN_A) && u->cursor >= n)) { u->from = 0; game_play_se(g, 5); return 1; }
            if (g->pressed & BTN_A) {
                unsigned id = g->save.bag[idx[u->cursor]].id;
                game_play_se(g, 5);
                if (item_pocket(g->world, id) == 2 || !item_price(g->world, id)) note(g, DE(g, "Das kann ich nicht kaufen.", "I can't buy that."));
                else { u->mode = UI_SHOP_QTY; u->qty = 1; u->pending_item = (uint16_t)id; }
            }
            return 1;
        }
    case UI_SHOP_QTY: {
        unsigned price = item_price(g->world, u->pending_item);
        int max = u->from == 1 ? (price ? (int)(g->save.money / price) : 99) : bag_count(g, u->pending_item);
        if (max > 99) max = 99;
        if (g->pressed & BTN_UP) u->qty = u->qty < max ? u->qty + 1 : 1;
        if (g->pressed & BTN_DOWN) u->qty = u->qty > 1 ? u->qty - 1 : max;
        if (g->pressed & BTN_RIGHT) u->qty = u->qty + 10 <= max ? u->qty + 10 : max;
        if (g->pressed & BTN_LEFT) u->qty = u->qty > 10 ? u->qty - 10 : 1;
        if (g->pressed & BTN_B) { u->mode = UI_SHOP; game_play_se(g, 5); }
        if (g->pressed & BTN_A && max > 0) {
            if (u->from == 1) {
                if (!bag_add(g, u->pending_item, u->qty)) {
                    g->save.money -= price * (unsigned)u->qty;
                    if (u->pending_item == 4 && u->qty >= 10) bag_add(g, 12, 1);   /* Premier Ball bonus */
                    note(g, DE(g, "Vielen Dank!", "Here you are! Thank you!"));
                    game_play_se(g, 88);
                }
            } else {
                if (!bag_remove(g, u->pending_item, u->qty)) { g->save.money += price / 2 * (unsigned)u->qty; game_play_se(g, 88); }
                u->cursor = 0;
            }
            if (g->save.money > 999999) g->save.money = 999999;
            u->mode = UI_SHOP;
        }
        return 1; }
    }
    (void)r;
    return 1;
}

/* ---- rendering -------------------------------------------------------------------------------- */

static void draw_dex(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int seen = 0, caught = 0, i;
    char t[40];
    for (i = 1; i < 440; i++) {
        if (g->save.seen[i >> 3] >> (i & 7) & 1) seen++;
        if (g->save.caught[i >> 3] >> (i & 7) & 1) caught++;
    }
    ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, 0xFF3040C8u);
    ui_box(fb, 4, 4, 232, 152);
    snprintf(t, sizeof t, DE(g, "GESEHEN %d   GEFANGEN %d", "SEEN %d   OWN %d"), seen, caught);
    ui_text_s(g, fb, 12, 8, t, UI_FG, UI_SH);
    for (i = 0; i < 8; i++) {
        int sp = u->scroll + 1 + i, y = 26 + i * 16;
        uint8_t nm[16];
        int s = g->save.seen[sp >> 3] >> (sp & 7) & 1, c = g->save.caught[sp >> 3] >> (sp & 7) & 1;
        snprintf(t, sizeof t, "%03d", sp);
        ui_text_s(g, fb, 20, y, t, UI_FG, UI_SH);
        if (s || c) { species_name(g->world, (unsigned)sp, nm); ui_text(g, fb, 56, y, nm, UI_FG, UI_SH); }
        else ui_text_s(g, fb, 56, y, "----------", UI_FG, UI_SH);
        if (c) ui_rect(fb, 150, y + 4, 6, 6, 0xFF2020D0u);
        if (sp == u->cursor) ui_cursor(fb, 12, y + 5);
    }
}

static void draw_card(Game *g, uint32_t *fb)
{
    char t[48];
    int b, seen = 0, i;
    for (i = 1; i < 440; i++) if (g->save.caught[i >> 3] >> (i & 7) & 1) seen++;
    ui_rect(fb, 0, 0, SCREEN_W, SCREEN_H, 0xFF5878A0u);
    ui_box(fb, 8, 8, 224, 144);
    ui_rect(fb, 10, 10, 220, 20, 0xFFD8B070u);
    ui_text_s(g, fb, 16, 12, DE(g, "TRAINERPASS", "TRAINER CARD"), 0xFFFFFFFFu, 0xFF404040u);
    snprintf(t, sizeof t, "ID Nr. %05u", g->save.trainer_id); ui_text_s(g, fb, 140, 12, t, 0xFFFFFFFFu, 0xFF404040u);
    ui_text_s(g, fb, 20, 38, "NAME:", UI_FG, UI_SH); ui_text(g, fb, 80, 38, g->save.player_name, UI_FG, UI_SH);
    snprintf(t, sizeof t, "%u$", g->save.money);
    ui_text_s(g, fb, 20, 58, DE(g, "GELD:", "MONEY:"), UI_FG, UI_SH); ui_text_s(g, fb, 80, 58, t, UI_FG, UI_SH);
    snprintf(t, sizeof t, "%d", seen);
    ui_text_s(g, fb, 20, 78, "POKéDEX:", UI_FG, UI_SH); ui_text_s(g, fb, 80, 78, t, UI_FG, UI_SH);
    snprintf(t, sizeof t, "%u:%02u", g->save.play_frames / 216000u, g->save.play_frames / 3600u % 60u);
    ui_text_s(g, fb, 20, 98, DE(g, "ZEIT:", "TIME:"), UI_FG, UI_SH); ui_text_s(g, fb, 80, 98, t, UI_FG, UI_SH);
    ui_text_s(g, fb, 20, 122, DE(g, "ORDEN:", "BADGES:"), UI_FG, UI_SH);
    for (b = 0; b < 8; b++) {
        int on = flag_get(g, field_badge_flag(g, b + 1));
        ui_rect(fb, 84 + b * 17, 122, 13, 13, on ? 0xFF30C8F8u : 0xFF909090u);
        ui_rect(fb, 87 + b * 17, 125, 7, 7, on ? 0xFF60F0F8u : 0xFFB0B0B0u);
    }
}

void menu_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    switch (u->mode) {
    case UI_NAMING: case UI_GENDER: case UI_NICK_ASK: naming_render(g, fb); break;
    case UI_PC: case UI_PC_ITEMS: pc_render(g, fb); break;
    case UI_FLY: field_render_ui(g, fb); break;
    case UI_LEARN: case UI_EVOLVE: learn_ui_render(g, fb); break;
    case UI_HATCH: hatch_render(g, fb); break;
    case UI_TRADE: case UI_SLOTS: case UI_CLOCK: case UI_STARTER: specials_ui_render(g, fb); break;
    case UI_OPTIONS: {
        int i, de = ui_de(g);
        ui_fill(fb, 0xFF483828u);
        ui_box(fb, 4, 2, 232, 26);
        ui_text_s(g, fb, 14, 7, de ? "OPTIONEN: BILD" : "OPTIONS: PICTURE", UI_FG, UI_SH);
        ui_box(fb, 4, 30, 232, 128);
        for (i = 0; i < 7 && u->scroll + i < GO_COUNT; i++) {
            int o = u->scroll + i, y = 35 + i * 17;
            ui_text_s(g, fb, 20, y, gfx_opt_name(o, de), UI_FG, UI_SH);
            ui_text_s(g, fb, 150, y, gfx_opt_value(o, de), gfx_opt[o] ? 0xFFC06030u : UI_FG, UI_SH);
        }
        ui_cursor(fb, 10, 40 + (u->cursor - u->scroll) * 17);
        if (u->scroll > 0) ui_text_s(g, fb, 222, 30, "^", UI_FG, UI_SH);
        if (u->scroll + 7 < GO_COUNT) ui_text_s(g, fb, 222, 140, "v", UI_FG, UI_SH);
        break; }
    case UI_START: {
        static const char *dn[7] = { "POKéDEX", "POKéMON", "BEUTEL", "", "SICHERN", "ENDE", "OPTIONEN" };
        static const char *en[7] = { "POKéDEX", "POKéMON", "BAG", "", "SAVE", "EXIT", "OPTION" };
        int it[8], n = start_items(g, it), i;
        ui_box(fb, 150, 2, 88, n * 16 + 10);
        for (i = 0; i < n; i++) {
            if (it[i] == SM_CARD) ui_text(g, fb, 166, 7 + i * 16, g->save.player_name, UI_FG, UI_SH);
            else ui_text_s(g, fb, 166, 7 + i * 16, DE(g, dn[it[i]], en[it[i]]), UI_FG, UI_SH);
        }
        ui_cursor(fb, 157, 12 + u->cursor * 16);
        break; }
    case UI_PARTY: menu_draw_party(g, fb, u->cursor, u->sel >= 0 ? DE(g, "Wohin verschieben?", "Move to where?") : DE(g, "Wähle ein POKéMON.", "Choose a POKéMON.")); break;
    case UI_PICK_MON: menu_draw_party(g, fb, u->cursor, u->purpose == 8 ? DE(g, "Wem beibringen?", "Teach which POKéMON?") : u->purpose == 1 ? DE(g, "Für welches POKéMON?", "Use on which POKéMON?") : DE(g, "Wähle ein POKéMON.", "Choose a POKéMON.")); break;
    case UI_PARTY_ACTION: {
        static const char *dn[4] = { "BERICHT", "TAUSCHEN", "ITEM", "ZURÜCK" }, *en[4] = { "SUMMARY", "SWITCH", "ITEM", "CANCEL" };
        uint16_t fm[4];
        int i, nf = g->save.party[u->from].is_egg ? 0 : field_moves_of(g, &g->save.party[u->from], fm), y0 = 136 - (nf + 4) * 16;
        menu_draw_party(g, fb, u->from, DE(g, "Was tun?", "Do what?"));
        ui_box(fb, 148, y0, 88, (nf + 4) * 16 + 8);
        for (i = 0; i < nf; i++) { uint8_t mn[16]; move_name(g->world, fm[i], mn); ui_text(g, fb, 162, y0 + 4 + i * 16, mn, 0xFFC06030u, UI_SH); }
        for (i = 0; i < 4; i++) ui_text_s(g, fb, 162, y0 + 4 + (nf + i) * 16, DE(g, dn[i], en[i]), UI_FG, UI_SH);
        ui_cursor(fb, 153, y0 + 9 + u->qty * 16);
        if (u->sel == 100) {
            ui_box(fb, 72, 96, 72, 40);
            ui_text_s(g, fb, 86, 100, DE(g, "GEBEN", "GIVE"), UI_FG, UI_SH);
            ui_text_s(g, fb, 86, 116, DE(g, "NEHMEN", "TAKE"), UI_FG, UI_SH);
            ui_cursor(fb, 77, 105 + u->scroll * 16);
        }
        break; }
    case UI_SUMMARY: draw_summary(g, fb, u->from); break;
    case UI_BAG: menu_draw_bag(g, fb, u->cursor, u->scroll, 0); break;
    case UI_BAG_ACTION: {
        static const char *dn[3] = { "BENUTZEN", "WEGWERFEN", "ZURÜCK" }, *en[3] = { "USE", "TOSS", "CANCEL" };
        int i;
        menu_draw_bag(g, fb, u->cursor, u->scroll, 0);
        ui_box(fb, 140, 92, 96, 56);
        for (i = 0; i < 3; i++) ui_text_s(g, fb, 154, 96 + i * 16, DE(g, dn[i], en[i]), UI_FG, UI_SH);
        ui_cursor(fb, 145, 101 + u->qty * 16);
        break; }
    case UI_DEX: draw_dex(g, fb); break;
    case UI_TRAINER_CARD: draw_card(g, fb); break;
    case UI_SAVE_CONFIRM:
        ui_box(fb, 4, 116, 232, 40);
        ui_text_s(g, fb, 12, 120, DE(g, "Möchtest du das Spiel sichern?", "Would you like to save the game?"), UI_FG, UI_SH);
        ui_box(fb, 176, 70, 56, 40);
        ui_text_s(g, fb, 192, 74, DE(g, "JA", "YES"), UI_FG, UI_SH);
        ui_text_s(g, fb, 192, 90, DE(g, "NEIN", "NO"), UI_FG, UI_SH);
        ui_cursor(fb, 182, 78 + u->sel * 16);
        break;
    case UI_MULTI: {
        int i;
        ui_box(fb, u->x, u->y, u->w, u->ncount * 16 + 8);
        for (i = 0; i < u->ncount; i++) {
            uint32_t t = u->items[i];
            if ((t >> 24) == 2) {
                char key[32];
                const uint8_t *txt;
                snprintf(key, sizeof key, "multichoice/%u", (unsigned)(t >> 8 & 0xFFFF));
                if ((txt = game_text(g->world, key, (int)(t & 0xFF)))) ui_text(g, fb, u->x + 16, u->y + 4 + i * 16, txt, UI_FG, UI_SH);
            }
            else if ((t >> 24) == 1 && (t & 7) == (t & 0xFFFFFF)) ui_text(g, fb, u->x + 16, u->y + 4 + i * 16, u->ctext[t & 7], UI_FG, UI_SH);
        }
        ui_cursor(fb, u->x + 6, u->y + 9 + u->cursor * 16);
        break; }
    case UI_SHOP: case UI_SHOP_QTY: {
        char t[32];
        ui_box(fb, 0, 0, 96, 32);
        snprintf(t, sizeof t, "%u$", g->save.money);
        ui_text_s(g, fb, 6, 2, DE(g, "GELD", "MONEY"), UI_FG, UI_SH);
        ui_text_s(g, fb, 40, 16, t, UI_FG, UI_SH);
        if (u->from == 0) {
            static const char *dn[3] = { "KAUFEN", "VERKAUFEN", "TSCHÜSS" }, *en[3] = { "BUY", "SELL", "SEE YA!" };
            int i;
            ui_box(fb, 0, 36, 96, 56);
            for (i = 0; i < 3; i++) ui_text_s(g, fb, 16, 40 + i * 16, DE(g, dn[i], en[i]), UI_FG, UI_SH);
            ui_cursor(fb, 6, 45 + u->sel * 16);
        } else if (u->from == 1) {
            int i;
            ui_box(fb, 96, 0, 144, 104);
            for (i = 0; i < 6; i++) {
                int k = u->scroll + i, y = 4 + i * 16;
                uint8_t nm[20];
                if (k > u->ncount) break;
                if (k == u->ncount) ui_text_s(g, fb, 110, y, DE(g, "ZURÜCK", "CANCEL"), UI_FG, UI_SH);
                else {
                    item_name(g->world, u->items[k], nm);
                    ui_text(g, fb, 110, y, nm, UI_FG, UI_SH);
                    snprintf(t, sizeof t, "%u$", item_price(g->world, u->items[k]));
                    ui_text_s(g, fb, 196, y, t, UI_FG, UI_SH);
                }
                if (k == u->cursor) ui_cursor(fb, 101, y + 5);
            }
        } else menu_draw_bag(g, fb, u->cursor, u->scroll, 0);
        if (u->mode == UI_SHOP_QTY) {
            unsigned price = item_price(g->world, u->pending_item);
            if (u->from == 2) price /= 2;
            ui_box(fb, 120, 108, 116, 32);
            snprintf(t, sizeof t, "x%02d   %u$", u->qty, price * (unsigned)u->qty);
            ui_text_s(g, fb, 128, 116, t, UI_FG, UI_SH);
        }
        break; }
    default: break;
    }
}
