/* Day cares (Route 5: one mon; Four Island: two mons, breeding), eggs and hatching, and the per-step
 * field counters (friendship from walking, poison damage in the field). Follows FR's daycare.c. */
#include "game.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
enum { SP_DITTO = 132, SP_NIDORAN_F = 29, SP_NIDORAN_M = 32, SP_ILLUMISE = 387, SP_VOLBEAT = 386, SP_WYNAUT = 360,
       SP_WOBBUFFET = 202, SP_AZURILL = 350, SP_MARILL = 183, SP_EGG = 412 };
enum { EGG_GROUP_UNDISCOVERED = 15, EGG_GROUP_DITTO = 13 };
#define EGG_GENDER_MALE 0x8000

static uint32_t symo(const Game *g, const char *n) { uint32_t o; return symmap_lookup(g->world->sym, n, ui_de(g), &o) ? 0 : o; }
static unsigned rnd16(void) { return (unsigned)(rand() & 0xFFFF); }

/* ---- eggs ----------------------------------------------------------------------------- */

void egg_make(Game *g, Mon *m)
{
    SpeciesData sd;
    static const char *dn = "EI", *en = "EGG";
    m->is_egg = 1;
    m->level = 5;
    m->ball = 4; m->met_level = 0;
    m->friendship = species_data(g->world, m->species, &sd) ? 20 : sd.egg_cycles;   /* eggs count cycles in friendship */
    gen3_encode(DE(g, dn, en), m->nick, sizeof m->nick);
    m->item = 0;
}

static unsigned egg_species_of(Game *g, unsigned species)
{
    const Rom *r = g->world->rom;
    uint32_t t = symo(g, "gEvolutionTable");
    int i;
    unsigned j, k;
    if (!t) return species;
    for (i = 0; i < 5; i++) {
        int found = 0;
        for (j = 1; j < 412 && !found; j++)
            for (k = 0; k < 5; k++) {
                uint32_t o = t + j * 40 + k * 8 + 4;
                if ((unsigned)(r->data[o] | r->data[o + 1] << 8) == species) { species = j; found = 1; break; }
            }
        if (!found) break;
    }
    return species;
}

static int egg_moves(Game *g, unsigned species, uint16_t *out)
{
    const Rom *r = g->world->rom;
    uint32_t t = symo(g, "gEggMoves"), o;
    int n = 0, i;
    if (!t) return 0;
    for (i = 0; i < 1500; i++) {
        unsigned v = r->data[t + (uint32_t)i * 2] | r->data[t + (uint32_t)i * 2 + 1] << 8;
        if (v == 0xFFFF) return 0;
        if (v == species + 20000) break;
    }
    if (i >= 1500) return 0;
    for (o = t + (uint32_t)(i + 1) * 2; n < 10; o += 2) {
        unsigned v = r->data[o] | r->data[o + 1] << 8;
        if (v > 20000 || v == 0xFFFF) break;
        out[n++] = (uint16_t)v;
    }
    return n;
}

static void give_move(Game *g, Mon *m, unsigned mv)
{
    int k;
    for (k = 0; k < 4; k++) if (m->moves[k] == mv) return;
    for (k = 0; k < 4; k++) if (!m->moves[k]) { m->moves[k] = (uint16_t)mv; m->pp[k] = (uint8_t)mon_max_pp(g->world, m, k); return; }
    memmove(m->moves, m->moves + 1, sizeof m->moves[0] * 3); memmove(m->pp, m->pp + 1, 3);
    m->moves[3] = (uint16_t)mv; m->pp[3] = (uint8_t)mon_max_pp(g->world, m, 3);
}

static void build_egg_moves(Game *g, Mon *egg, const Mon *father, const Mon *mother)
{
    uint16_t em[10], lv[64], shared[4];
    int nem = egg_moves(g, egg->species, em), nlv = learnset_moves(g->world, egg->species, 100, 0, lv, 64), ns = 0, i, j;
    for (i = 0; i < 4 && father->moves[i]; i++)
        for (j = 0; j < nem; j++) if (father->moves[i] == em[j]) { give_move(g, egg, em[j]); break; }
    for (i = 0; i < 4; i++) {
        if (!father->moves[i]) continue;
        for (j = 0; j < 58; j++) if (father->moves[i] == tm_move(g->world, j) && mon_can_learn_tm(g->world, egg->species, j)) give_move(g, egg, father->moves[i]);
    }
    for (i = 0; i < 4 && father->moves[i]; i++)
        for (j = 0; j < 4; j++) if (father->moves[i] == mother->moves[j] && ns < 4) shared[ns++] = father->moves[i];
    for (i = 0; i < ns; i++)
        for (j = 0; j < nlv; j++) if (shared[i] == lv[j]) { give_move(g, egg, shared[i]); break; }
}

static int compat_score(Game *g)
{
    Mon *a = &g->save.daycare[0], *b = &g->save.daycare[1];
    SpeciesData sa, sb;
    int ga, gb;
    if (!a->species || !b->species || species_data(g->world, a->species, &sa) || species_data(g->world, b->species, &sb)) return 0;
    if (sa.egg_groups[0] == EGG_GROUP_UNDISCOVERED || sb.egg_groups[0] == EGG_GROUP_UNDISCOVERED) return 0;
    if (sa.egg_groups[0] == EGG_GROUP_DITTO && sb.egg_groups[0] == EGG_GROUP_DITTO) return 0;
    if (sa.egg_groups[0] == EGG_GROUP_DITTO || sb.egg_groups[0] == EGG_GROUP_DITTO) return a->ot_id == b->ot_id ? 20 : 50;
    ga = mon_gender(g->world, a); gb = mon_gender(g->world, b);
    if (ga == gb || ga == 2 || gb == 2) return 0;
    if (sa.egg_groups[0] != sb.egg_groups[0] && sa.egg_groups[0] != sb.egg_groups[1] &&
        sa.egg_groups[1] != sb.egg_groups[0] && sa.egg_groups[1] != sb.egg_groups[1]) return 0;
    if (a->species == b->species) return a->ot_id == b->ot_id ? 50 : 70;
    return a->ot_id != b->ot_id ? 50 : 20;
}

static void give_daycare_egg(Game *g)
{
    Mon *dc = g->save.daycare, egg;
    int mother = 0, father = 1, i;
    unsigned sp;
    uint32_t pers;
    for (i = 0; i < 2; i++) {
        if (dc[i].species == SP_DITTO) { mother = i ^ 1; father = i; }
        else if (mon_gender(g->world, &dc[i]) == 1) { mother = i; father = i ^ 1; }
    }
    sp = egg_species_of(g, dc[mother].species);
    if (sp == SP_NIDORAN_F && (g->save.offspring & EGG_GENDER_MALE)) sp = SP_NIDORAN_M;
    if (sp == SP_ILLUMISE && (g->save.offspring & EGG_GENDER_MALE)) sp = SP_VOLBEAT;
    if (dc[father].species == SP_DITTO && mon_gender(g->world, &dc[mother]) != 1) { int t = mother; mother = father; father = t; }
    if (sp == SP_WYNAUT && dc[0].item != 221 && dc[1].item != 221) sp = SP_WOBBUFFET;
    if (sp == SP_AZURILL && dc[0].item != 220 && dc[1].item != 220) sp = SP_MARILL;
    pers = g->save.offspring | (uint32_t)rnd16() << 16;
    mon_create(g->world, &egg, sp, 5, pers);
    for (i = 0; i < 6; i++) egg.iv[i] = (uint8_t)(rand() & 31);
    {
        int avail[6] = {0, 1, 2, 3, 4, 5}, na = 6;
        for (i = 0; i < 3; i++) {
            int pick = rand() % na, st = avail[pick], parent = rand() & 1;
            egg.iv[st] = dc[parent].iv[st];
            avail[pick] = avail[--na];
        }
    }
    mon_calc_stats(g->world, &egg); egg.hp = egg.maxhp;
    build_egg_moves(g, &egg, &dc[father], &dc[mother]);
    egg_make(g, &egg);
    game_give_mon_full(g, &egg);
    g->save.offspring = 0; g->save.dc_step_counter = 0;
}

/* ---- deposit / withdraw ------------------------------------------------------------------- */

static void remove_party_slot(Game *g, int slot)
{
    if (slot < 0 || slot >= g->save.nparty) return;
    memmove(&g->save.party[slot], &g->save.party[slot + 1], sizeof g->save.party[0] * (size_t)(g->save.nparty - slot - 1));
    g->save.nparty--;
    memset(&g->save.party[g->save.nparty], 0, sizeof g->save.party[0]);
}

static void store(Game *g, int slot, Mon *dst, uint32_t *steps)
{
    int k;
    if (slot < 0 || slot >= g->save.nparty) return;
    *dst = g->save.party[slot];
    for (k = 0; k < 4; k++) dst->pp[k] = (uint8_t)mon_max_pp(g->world, dst, k);
    *steps = 0;
    remove_party_slot(g, slot);
}

static int level_after(Game *g, const Mon *m, uint32_t steps)
{
    SpeciesData sd;
    int lv = m->level;
    uint32_t exp = m->exp + steps;
    if (species_data(g->world, m->species, &sd)) return lv;
    while (lv < 100 && exp >= exp_for_level(g->world, sd.growth, lv + 1)) lv++;
    return lv;
}

static void buf_name(Game *g, int var, const Mon *m) { mon_name(g->world, m, g->str_var[var]); }
static void buf_num(Game *g, int var, unsigned v) { char t[12]; snprintf(t, sizeof t, "%u", v); gen3_encode(t, g->str_var[var], sizeof g->str_var[var]); }

static unsigned take(Game *g, Mon *src, uint32_t *steps)
{
    Mon m = *src;
    unsigned sp = m.species;
    buf_name(g, 0, &m);
    if (m.level < 100) {
        SpeciesData sd;
        m.exp += *steps;
        if (!species_data(g->world, m.species, &sd)) {
            uint32_t cap = exp_for_level(g->world, sd.growth, 100);
            if (m.exp > cap) m.exp = cap;
            while (m.level < 100 && m.exp >= exp_for_level(g->world, sd.growth, m.level + 1)) {
                uint16_t nm[4];
                int n, k;
                m.level++;
                n = learnset_moves(g->world, m.species, m.level, 1, nm, 4);
                for (k = 0; k < n; k++) give_move(g, &m, nm[k]);     /* full moveset: the first move is dropped */
            }
        }
        mon_calc_stats(g->world, &m);
        m.hp = m.maxhp;
    }
    if (g->save.nparty < 6) g->save.party[g->save.nparty++] = m;
    memset(src, 0, sizeof *src); *steps = 0;
    return sp;
}

static int daycare_count(Game *g) { return (g->save.daycare[0].species != 0) + (g->save.daycare[1].species != 0); }

/* Handles day care specials; returns 1 if `name` was one of them. */
int daycare_special(Game *g, const char *nm, unsigned *ret)
{
    SaveState *s = &g->save;
    *ret = 0;
    if (!strcmp(nm, "StoreSelectedPokemonInDaycare")) {
        int slot = s->daycare[0].species ? 1 : 0;
        store(g, s->svars[4], &s->daycare[slot], &s->dc_steps[slot]);
        return 1;
    }
    if (!strcmp(nm, "PutMonInRoute5Daycare")) { store(g, s->svars[4], &s->route5, &s->route5_steps); return 1; }
    if (!strcmp(nm, "IsThereMonInRoute5Daycare")) { *ret = s->route5.species != 0; return 1; }
    if (!strcmp(nm, "GetNumLevelsGainedForRoute5DaycareMon")) {
        *ret = (unsigned)(level_after(g, &s->route5, s->route5_steps) - s->route5.level);
        buf_name(g, 0, &s->route5); buf_num(g, 1, *ret);
        return 1;
    }
    if (!strcmp(nm, "GetCostToWithdrawRoute5DaycareMon")) {
        unsigned cost = 100 + 100 * (unsigned)(level_after(g, &s->route5, s->route5_steps) - s->route5.level);
        buf_name(g, 0, &s->route5); buf_num(g, 1, cost);
        s->svars[5] = (uint16_t)cost;
        return 1;
    }
    if (!strcmp(nm, "TakePokemonFromRoute5Daycare")) { *ret = take(g, &s->route5, &s->route5_steps); return 1; }
    if (!strcmp(nm, "GetDaycareState")) {
        int n = daycare_count(g);
        *ret = s->offspring ? 1 : n ? (unsigned)n + 1 : 0;
        return 1;
    }
    if (!strcmp(nm, "GetDaycareMonNicknames")) {
        if (s->daycare[0].species) { buf_name(g, 0, &s->daycare[0]); memcpy(g->str_var[2], s->daycare[0].ot_name, 8); g->str_var[2][7] = 0xFF; }
        if (s->daycare[1].species) buf_name(g, 1, &s->daycare[1]);
        return 1;
    }
    if (!strcmp(nm, "GetSelectedMonNicknameAndSpecies")) {
        Mon *m = &s->party[s->svars[4] % 6];
        buf_name(g, 0, m); *ret = m->species;
        return 1;
    }
    if (!strcmp(nm, "GetNumLevelsGainedFromDaycare")) {
        int i = s->svars[4] & 1;
        if (s->daycare[i].species) { *ret = (unsigned)(level_after(g, &s->daycare[i], s->dc_steps[i]) - s->daycare[i].level); buf_name(g, 0, &s->daycare[i]); buf_num(g, 1, *ret); }
        return 1;
    }
    if (!strcmp(nm, "GetDaycareCost")) {
        int i = s->svars[4] & 1;
        unsigned cost = 100 + 100 * (unsigned)(level_after(g, &s->daycare[i], s->dc_steps[i]) - s->daycare[i].level);
        buf_name(g, 0, &s->daycare[i]); buf_num(g, 1, cost);
        s->svars[5] = (uint16_t)cost;
        return 1;
    }
    if (!strcmp(nm, "TakePokemonFromDaycare")) {
        int i = s->svars[4] & 1;
        *ret = take(g, &s->daycare[i], &s->dc_steps[i]);
        if (!s->daycare[0].species && s->daycare[1].species) {
            s->daycare[0] = s->daycare[1]; s->dc_steps[0] = s->dc_steps[1];
            memset(&s->daycare[1], 0, sizeof s->daycare[1]); s->dc_steps[1] = 0;
        }
        return 1;
    }
    if (!strcmp(nm, "SetDaycareCompatibilityString")) {
        static const char *dn[4] = { "Die beiden scheinen sich gut zu verstehen.", "Die beiden scheinen sich zu vertragen.",
                                     "Die beiden scheinen sich nicht sehr zu mögen.", "Die beiden spielen lieber mit anderen POKéMON." };
        static const char *en[4] = { "The two seem to get along very well.", "The two seem to get along.",
                                     "The two don't seem to like each other much.", "The two prefer to play with other POKéMON than each other." };
        int c = compat_score(g), w = c >= 70 ? 0 : c >= 50 ? 1 : c >= 20 ? 2 : 3;
        gen3_encode(DE(g, dn[w], en[w]), g->str_var4, sizeof g->str_var4);
        return 1;
    }
    if (!strcmp(nm, "GiveEggFromDaycare")) { give_daycare_egg(g); return 1; }
    if (!strcmp(nm, "RejectEggFromDayCare")) { s->offspring = 0; s->dc_step_counter = 0; return 1; }
    if (!strcmp(nm, "ShowDaycareLevelMenu")) {
        uint8_t txt[3][24], res[3] = { 0, 1, 2 };
        const uint8_t *tp[3];
        int i, n = 0;
        for (i = 0; i < 2; i++) {
            char lv[12]; int k = 0, j;
            uint8_t nmb[16];
            mon_name(g->world, &s->daycare[i], nmb);
            for (j = 0; nmb[j] != 0xFF && k < 12; j++) txt[n][k++] = nmb[j];
            snprintf(lv, sizeof lv, " Lv%d", level_after(g, &s->daycare[i], s->dc_steps[i]));
            gen3_encode(lv, txt[n] + k, (int)sizeof txt[n] - k);
            tp[n] = txt[n]; res[n] = (uint8_t)i; n++;
        }
        gen3_encode(DE(g, "ZURÜCK", "EXIT"), txt[n], sizeof txt[n]); tp[n] = txt[n]; n++;
        res[n - 1] = 2;
        menu_open_choice(g, 120, 40, tp, res, n, 1);
        g->ui.res_cancel = 2;
        return 1;
    }
    if (!strcmp(nm, "EggHatch")) { hatch_open(g, s->svars[4]); return 1; }
    return 0;
}

/* ---- per-step counters ---------------------------------------------------------------------- */

static uint32_t script_sym(const Game *g, const char *n) { uint32_t o = symo(g, n); return o ? 0x08000000u | o : 0; }

/* Called after every step the player takes (not on forced movement). Returns 1 if a script/screen started. */
int daycare_step(Game *g)
{
    SaveState *s = &g->save;
    int i;
    s->happy_steps = (uint16_t)((s->happy_steps + 1) % 128);
    if (!s->happy_steps)
        for (i = 0; i < s->nparty; i++) {
            Mon *m = &s->party[i];
            int d = 1;
            if (m->is_egg || !m->species) continue;
            if (m->item == 184) d = d * 3 / 2 ? 2 : 1;               /* Soothe Bell */
            if (m->friendship < 255) m->friendship = (uint8_t)(m->friendship + d > 255 ? 255 : m->friendship + d);
        }
    s->poison_steps = (uint16_t)((s->poison_steps + 1) % 5);
    if (!s->poison_steps) {
        int hurt = 0, fainted = -1, alive = 0;
        for (i = 0; i < s->nparty; i++) {
            Mon *m = &s->party[i];
            if (m->is_egg || !m->hp || !(m->status & 0x88)) continue;
            m->hp--; hurt = 1;
            if (!m->hp) { m->status = 0; fainted = i; }
        }
        for (i = 0; i < s->nparty; i++) if (s->party[i].hp && !s->party[i].is_egg) alive++;
        if (hurt) g->poison_flash = 8;
        if (fainted >= 0) {
            uint8_t msg[96]; int n = 0, k; uint8_t nm[16];
            mon_name(g->world, &s->party[fainted], nm);
            for (k = 0; nm[k] != 0xFF; k++) msg[n++] = nm[k];
            gen3_encode(DE(g, " wurde durch Gift besiegt!", " fainted from poison!"), msg + n, 96 - n);
            if (!alive) {
                uint8_t m2[96]; int l = 0;
                memcpy(m2, msg, sizeof m2);
                while (m2[l] != 0xFF) l++;
                m2[l++] = 0xFB;
                gen3_encode(DE(g, "Du hast keine kampffähigen POKéMON mehr! ... ... Du fällst in Ohnmacht!", "You have no more usable POKéMON! ... ... You whited out!"), m2 + l, 96 - l);
                game_msg_show(g, m2);
                g->blackout_after_msg = 1;
            } else game_msg_show(g, msg);
            return 1;
        }
    }
    if (s->route5.species) s->route5_steps++;
    {
        int n = 0;
        for (i = 0; i < 2; i++) if (s->daycare[i].species) { s->dc_steps[i]++; n++; }
        if (!s->offspring && n == 2 && (s->dc_steps[1] & 0xFF) == 0xFF) {
            int c = compat_score(g);
            if (c > (int)(rnd16() * 100u / 0xFFFF)) { s->offspring = (rnd16() % 0xFFFE) + 1; flag_set(g, 0x86, 1); }
        }
    }
    if (++s->dc_step_counter >= 255) {
        s->dc_step_counter = 0;
        for (i = 0; i < s->nparty; i++) {
            Mon *m = &s->party[i];
            if (!m->is_egg) continue;
            if (m->friendship) {
                int dec = 1, k;
                for (k = 0; k < s->nparty; k++) {                     /* Flame Body / Magma Armor halve hatching time */
                    unsigned ab = s->party[k].is_egg ? 0 : mon_ability(g->world, &s->party[k]);
                    if (ab == 49 || ab == 40) dec = 2;
                }
                m->friendship = (uint8_t)(m->friendship > dec ? m->friendship - dec : 0);
            } else {
                uint32_t sc = script_sym(g, "EventScript_EggHatch");
                s->svars[4] = (uint16_t)i;
                if (sc) { script_start(g, sc, -1); return g->script.active; }
                hatch_open(g, i);
                return 1;
            }
        }
    }
    return 0;
}

/* ---- hatching screen -------------------------------------------------------------------------- */

void hatch_open(Game *g, int slot)
{
    Ui *u = &g->ui;
    memset(u, 0, sizeof *u);
    if (slot < 0 || slot >= g->save.nparty) return;
    u->mode = UI_HATCH; u->lr_slot = slot; u->lr_stage = 0; u->lr_msg_t = 0;
    load_mon_pic(g->world, SP_EGG, 1, u->ev_pix[0], u->ev_pal[0]);
    load_mon_pic(g->world, g->save.party[slot].species, 1, u->ev_pix[1], u->ev_pal[1]);
    game_set_music(g, 264);
}

int hatch_update(Game *g)
{
    Ui *u = &g->ui;
    Mon *m = &g->save.party[u->lr_slot];
    u->lr_msg_t++;
    if (u->lr_stage == 0 && u->lr_msg_t > 150) {
        int k;
        m->is_egg = 0; m->nick[0] = 0xFF; m->friendship = 120; m->met_level = 0; m->ball = 4;
        m->ot_name[0] = 0;
        game_claim_mon(g, m);
        mon_calc_stats(g->world, m); m->hp = m->maxhp;
        for (k = 0; k < 4; k++) m->pp[k] = (uint8_t)mon_max_pp(g->world, m, k);
        {
            uint8_t nm[16]; int n = 0, j;
            mon_name(g->world, m, nm);
            for (j = 0; nm[j] != 0xFF; j++) u->lr_msg[n++] = nm[j];
            gen3_encode(DE(g, " ist aus dem EI geschlüpft!", " hatched from the EGG!"), u->lr_msg + n, (int)sizeof u->lr_msg - n);
        }
        game_play_fanfare(g, 258); g->cry = m->species;
        u->lr_stage = 1; u->lr_msg_t = 0;
    } else if (u->lr_stage == 1 && u->lr_msg_t > 20 && !g->fanfare_busy && (g->pressed & (BTN_A | BTN_B))) {
        game_set_music(g, g->map_music);
        memset(u, 0, sizeof *u);
        nick_ask_open(g, m);
    }
    return 1;
}

void hatch_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int x, y, which = u->lr_stage ? 1 : 0, shake = 0;
    ui_fill(fb, 0xFF88C8A0u);
    if (!u->lr_stage && u->lr_msg_t > 40) shake = ((u->lr_msg_t / 4) & 1) ? 2 : -2;
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        uint8_t v = u->ev_pix[which][y * 64 + x];
        if (v) fb[(36 + y) * fb_stride + 88 + x + shake] = (!which && u->lr_msg_t > 140) ? 0xFFF8F8F8u : u->ev_pal[which][v];
    }
    if (u->lr_stage) {
        ui_box(fb, 0, 112, SCREEN_W, 48);
        ui_text(g, fb, 10, 118, u->lr_msg, UI_FG, UI_SH);
    }
}
