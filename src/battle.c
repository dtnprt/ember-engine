/* Gen-3 battle engine following FR's battle_script_commands.c / battle_util.c / pokemon.c:
 * single and double battles, all move effects, abilities, held items, weather, trainer AI (by the
 * trainer's AI flags), experience / EVs, catching, Safari Zone, ghost and tutorial battles.
 * Battle texts are the ROM's own (gBattleStringsTable) with the placeholders expanded here.
 * The player's input and the drawing live in battle_ui.c. */
#include "game.h"
#include "gamedata.h"
#include "battle_int.h"
#include "frconst.h"
#include "bstrings.h"
#include "lz77.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* ---- small helpers ---------------------------------------------------------------------------- */


int rnd(Battle *b, int n)
{
    b->rng = b->rng * 1103515245u + 24691u;
    return n > 0 ? (int)((b->rng >> 16) % (unsigned)n) : 0;
}

int side_of(int b) { return b & 1; }

Mon *party_mon(Game *g, int side, int i) { return side == 0 ? &g->save.party[i] : &g->bt.foe[i]; }
int party_count(Game *g, int side) { return side == 0 ? g->save.nparty : g->bt.nfoe; }
Mon *bmon(Game *g, int b) { return party_mon(g, side_of(b), g->bt.bt[b].party); }
int b_in(Game *g, int b) { return b >= 0 && b < 4 && g->bt.bt[b].in; }
int b_alive(Game *g, int b) { return b_in(g, b) && bmon(g, b)->hp > 0; }
int nbattlers(Game *g) { return g->bt.dbl ? 4 : 2; }

/* the opposing battler a single-target move hits when no target was chosen */
static int foe_of(Game *g, int b)
{
    int o = b ^ 1;
    if (b_alive(g, o)) return o;
    if (g->bt.dbl && b_alive(g, o ^ 2)) return o ^ 2;
    return o;
}

uint16_t item_hold(Game *g, unsigned item, int *param)
{
    const ItemEntry *e = item ? item_entry(g->world, item) : NULL;
    if (param) *param = e ? e->hold_param : 0;
    return e ? e->hold : 0;
}
static int hold(Game *g, int b, int *param)
{
    Mon *m = bmon(g, b);
    return item_hold(g, m->item, param);
}

static int abil(Game *g, int b) { return b_in(g, b) ? g->bt.bt[b].ability : 0; }
static int ability_on_field(Game *g, int a)
{
    int i;
    for (i = 0; i < 4; i++) if (b_alive(g, i) && g->bt.bt[i].ability == a) return i + 1;
    return 0;
}
static int weather_ok(Game *g) { return !ability_on_field(g, ABILITY_CLOUD_NINE) && !ability_on_field(g, ABILITY_AIR_LOCK); }
static int weather(Game *g) { return weather_ok(g) ? g->bt.weather : 0; }

static int has_type(Game *g, int b, int t) { return g->bt.bt[b].type[0] == t || g->bt.bt[b].type[1] == t; }

static int stat_of(Game *g, int b, int st)        /* raw stat (no stages): 1 atk 2 def 3 spe 4 spa 5 spd */
{
    Battler *x = &g->bt.bt[b];
    Mon *m = bmon(g, b);
    if (x->transformed) return x->tf_stats[st - 1];
    switch (st) { case 1: return m->atk; case 2: return m->def; case 3: return m->spe; case 4: return m->spa; default: return m->spd; }
}

static const uint8_t stage_ratio[13][2] = { {10,40},{10,35},{10,30},{10,25},{10,20},{10,15},{10,10},{15,10},{20,10},{25,10},{30,10},{35,10},{40,10} };
static int apply_stage(int v, int stage) { stage += 6; if (stage < 0) stage = 0; if (stage > 12) stage = 12; return v * stage_ratio[stage][0] / stage_ratio[stage][1]; }

int bt_speed(Game *g, int b)
{
    Battle *bb = &g->bt;
    Mon *m = bmon(g, b);
    int s = apply_stage(stat_of(g, b, 3), bb->bt[b].stg[STAT_SPEED]), w = weather(g), p;
    if ((abil(g, b) == ABILITY_SWIFT_SWIM && w == 1) || (abil(g, b) == ABILITY_CHLOROPHYLL && w == 2)) s *= 2;
    if (hold(g, b, &p) == HOLD_EFFECT_MACHO_BRACE) s /= 2;
    if (m->status & STATUS1_PARALYSIS) s /= 4;
    if (side_of(b) == 0 && flag_get(g, sys_flag(g, SF_BADGE01 + 2)) && !bb->kind) s = s * 110 / 100;
    return s;
}

/* ---- move data -------------------------------------------------------------------------------- */

int bmove(Game *g, unsigned mv, MoveData *md)
{
    if (move_data(g->world, mv, md)) { memset(md, 0, sizeof *md); return -1; }
    return 0;
}
static int move_eff(Game *g, unsigned mv) { MoveData md; return bmove(g, mv, &md) ? 0 : md.effect; }

/* moves of a battler (transform / mimic aware) */
uint16_t *b_moves(Game *g, int b) { Battler *x = &g->bt.bt[b]; return x->transformed ? x->tf_moves : bmon(g, b)->moves; }
uint8_t *b_pp(Game *g, int b) { Battler *x = &g->bt.bt[b]; return x->transformed ? x->tf_pp : bmon(g, b)->pp; }

/* ---- battle texts ----------------------------------------------------------------------------- */

static struct { int atk, def, eff, scr, act; uint16_t move, last_move, item; int ab; uint8_t buf[3][48]; } C;

static void ctx(int atk, int def) { memset(&C, 0, sizeof C); C.atk = atk; C.def = def; C.eff = def; C.scr = atk; C.act = atk; C.buf[0][0] = C.buf[1][0] = C.buf[2][0] = 0xFF; }

static int cpy(uint8_t *d, int n, int max, const uint8_t *s) { while (s && *s != 0xFF && n < max - 1) d[n++] = *s++; return n; }
static int cpys(uint8_t *d, int n, int max, const char *s) { uint8_t t[96]; gen3_encode(s, t, sizeof t); return cpy(d, n, max, t); }
static const uint8_t *rom_ptr(Game *g, uint32_t w) { const Rom *r = g->world->code; return (w >> 24) == 8 && (w & 0xFFFFFF) < r->size ? r->data + (w & 0xFFFFFF) : NULL; }

/* player vs player: texts are written a second time as the other player reads them (its side is the foe here) */
static int POV;
#define PVP_OTHER 0x10000                    /* BtEvent.music: plays for the other player only */
#define PVP_SELF  0x20000                    /* ... for this player only */

/* nickname with the wild / foe marker: DE appends " (Wild)" / " (Gegner)", EN prefixes "Wild " / "Foe " */
int bt_name(Game *g, int b, uint8_t *d, int n, int max)
{
    uint8_t nm[16];
    Mon *m = bmon(g, b);
    int foe = side_of(b) ^ POV;
    mon_name(g->world, m, nm);
    if (g->bt.kind == BK_GHOST && side_of(b)) { gen3_encode(ui_de(g) ? "GEIST" : "GHOST", nm, sizeof nm); }
    if (foe && !ui_de(g)) n = cpys(d, n, max, g->bt.trainer ? "Foe " : "Wild ");
    n = cpy(d, n, max, nm);
    if (foe && ui_de(g)) n = cpys(d, n, max, g->bt.trainer ? " (Gegner)" : " (Wild)");
    return n;
}

static int expand(Game *g, const uint8_t *s, uint8_t *d, int max)
{
    Battle *b = &g->bt;
    int n = 0;
    uint8_t t[64];
    while (s && *s != 0xFF && n < max - 1) {
        uint8_t c = *s++;
        if (c == 0xFC) {                            /* text control codes: keep the ones the printer knows */
            static const uint8_t fcargs[0x19] = { 0, 1, 1, 1, 3, 1, 1, 0, 1, 0, 0, 2, 1, 1, 1, 0, 2, 1, 1, 1, 1, 0, 0, 0, 0 };
            uint8_t k = *s++;
            if (k < 0x19) s += fcargs[k];
            continue;
        }
        if (c != 0xFD) { d[n++] = c; continue; }
        c = *s++;
        switch (c) {
        case 0x00: n = cpy(d, n, max, C.buf[0]); break;
        case 0x01: n = cpy(d, n, max, C.buf[1]); break;
        case 0x30: n = cpy(d, n, max, C.buf[2]); break;
        case 0x02: case 0x03: case 0x04: n = cpy(d, n, max, g->str_var[c - 2]); break;
        case 0x05: case 0x07: mon_name(g->world, bmon(g, (c == 0x05 ? 0 : 2) ^ POV), t); n = cpy(d, n, max, t); break;
        case 0x06: case 0x08: case 0x0A: case 0x0C: mon_name(g->world, bmon(g, (c == 0x06 || c == 0x0A ? 1 : 3) ^ POV), t);
            if (b->kind == BK_GHOST) gen3_encode(ui_de(g) ? "GEIST" : "GHOST", t, sizeof t);
            n = cpy(d, n, max, t); break;
        case 0x09: case 0x0B: mon_name(g->world, bmon(g, (c == 0x09 ? 0 : 2) ^ POV), t); n = cpy(d, n, max, t); break;
        case 0x0D: n = bt_name(g, C.atk & 1, d, n, max); break;
        case 0x0E: n = bt_name(g, C.atk ^ 2, d, n, max); break;
        case 0x0F: n = bt_name(g, C.atk, d, n, max); break;
        case 0x10: n = bt_name(g, C.def, d, n, max); break;
        case 0x11: n = bt_name(g, C.eff, d, n, max); break;
        case 0x12: n = bt_name(g, C.act, d, n, max); break;
        case 0x13: n = bt_name(g, C.scr, d, n, max); break;
        case 0x14: move_name(g->world, C.move, t); n = cpy(d, n, max, t); break;
        case 0x15: move_name(g->world, C.last_move ? C.last_move : C.move, t); n = cpy(d, n, max, t); break;
        case 0x16: item_name(g->world, C.item, t); n = cpy(d, n, max, t); break;
        case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: {
            int who = c == 0x18 ? C.atk : c == 0x19 ? C.def : c == 0x1A ? C.scr : c == 0x1B ? C.eff : -1;
            ability_name(g->world, who >= 0 ? g->bt.bt[who].ability : (unsigned)C.ab, t); n = cpy(d, n, max, t); break; }
        case 0x1C: if (b->tclass_name[0] == 0xFF) { if (*s == 0x00) s++; } else n = cpy(d, n, max, b->tclass_name); break;
        case 0x1D: case 0x20: case 0x21: case 0x22: n = cpy(d, n, max, POV ? g->save.player_name : b->tname); break;
        case 0x1E: case 0x1F: case 0x23: n = cpy(d, n, max, POV ? b->tname : g->save.player_name); break;
        case 0x24: case 0x2E: { const uint8_t *p = rom_ptr(g, b->defeat_text); n = cpy(d, n, max, p); break; }
        case 0x25: case 0x2F: { const uint8_t *p = rom_ptr(g, b->win_text); n = cpy(d, n, max, p); break; }
        case 0x27: if (rom_family(g->world->rom) != FAM_FRLG) { n = cpys(d, n, max, flag_get(g, rom_family(g->world->rom) == FAM_E ? 0x8AB : 0x84B) ? (ui_de(g) ? "LANETTES" : "LANETTE's") : (ui_de(g) ? "JEMANDES" : "SOMEONE's")); break; }
            n = cpys(d, n, max, flag_get(g, 0x2B4) ? (ui_de(g) ? "BILLs" : "BILL's") : (ui_de(g) ? "JEMANDES" : "SOMEONE's")); break;
        case 0x28: case 0x2A: case 0x2C: n = cpys(d, n, max, side_of(C.atk) ^ POV ? (ui_de(g) ? "Gegner" : "Foe") : (ui_de(g) ? "Anwender" : "Ally")); break;
        case 0x29: case 0x2B: case 0x2D: n = cpys(d, n, max, side_of(C.def) ^ POV ? (ui_de(g) ? "Gegner" : "Foe") : (ui_de(g) ? "Anwender" : "Ally")); break;
        default: break;
        }
    }
    while (n > 0 && (d[n - 1] == 0xFA || d[n - 1] == 0xFB || d[n - 1] == 0xFE)) n--;     /* no empty last page */
    d[n] = 0xFF;
    return n;
}

/* snapshot of the field for the event (HP bars, pics) */
static void snap(Game *g, BtEvent *e)
{
    int i;
    for (i = 0; i < 4; i++) {
        e->present[i] = (uint8_t)g->bt.bt[i].in;
        if (g->bt.bt[i].in) {
            Mon *m = bmon(g, i);
            e->hp[i] = (int16_t)m->hp; e->maxhp[i] = (int16_t)m->maxhp; e->level[i] = m->level; e->status[i] = m->status;
            e->species[i] = g->bt.bt[i].transformed ? g->bt.bt[i].tf_species : m->species;
        } else { e->hp[i] = 0; e->maxhp[i] = 1; e->species[i] = 0; e->level[i] = 0; e->status[i] = 0; }
    }
}

BtEvent *bt_event(Game *g)
{
    Battle *b = &g->bt;
    BtEvent *e;
    if (b->nev >= 95) { e = &b->ev[94]; snap(g, e); return e; }
    e = &b->ev[b->nev++];
    memset(e, 0, sizeof *e);
    e->ball = -1; e->hit = -1; e->sendout = -1;
    e->text[0] = 0xFF; e->text2[0] = 0xFF;
    snap(g, e);
    return e;
}

/* the text as the other player reads it */
static void expand2(Game *g, const uint8_t *s, BtEvent *e) { if (g->bt.pvp == 1 && s) { POV = 1; expand(g, s, e->text2, sizeof e->text2); POV = 0; } }

BtEvent *bt_msg(Game *g, int id)
{
    const uint8_t *s = game_text(g->world, "battle", id);
    BtEvent *e = bt_event(g);
    if (s) expand(g, s, e->text, sizeof e->text);
    expand2(g, s, e);
    return e;
}

/* player vs player: what the other player reads instead (a message id) */
static void alt_msg(Game *g, BtEvent *e, int id) { expand2(g, game_text(g->world, "battle", id), e); }

static void say_raw(Game *g, const char *de, const char *en, uint8_t *raw);

/* free text with the same placeholders: {A} attacker, {D} defender, {S} scr battler, {M} move, {I} item, {P} trainer, {R} player, {0} buf0 */
BtEvent *bt_say(Game *g, const char *de, const char *en)
{
    BtEvent *e = bt_event(g);
    uint8_t raw[200];
    say_raw(g, de, en, raw);
    expand(g, raw, e->text, sizeof e->text);
    expand2(g, raw, e);
    return e;
}

/* player vs player: what the other player reads instead (free text) */
static void alt_say(Game *g, BtEvent *e, const char *de, const char *en) { uint8_t raw[200]; say_raw(g, de, en, raw); expand2(g, raw, e); }

static void say_raw(Game *g, const char *de, const char *en, uint8_t *raw)
{
    const char *s = ui_de(g) ? de : en;
    int n = 0;
    while (*s && n < 190) {
        if (*s == '{' && s[1] && s[2] == '}') {
            static const char k[] = "ADSMIPR0";
            static const uint8_t code[] = { 0x0F, 0x10, 0x13, 0x14, 0x16, 0x1D, 0x23, 0x00 };
            const char *f = strchr(k, s[1]);
            if (s[1] == 'P') { raw[n++] = 0xFD; raw[n++] = 0x1C; raw[n++] = 0x00; raw[n++] = 0xFD; raw[n++] = 0x1D; }
            else if (f) { raw[n++] = 0xFD; raw[n++] = code[f - k]; }
            s += 3;
        } else {
            char lit[200]; int l = 0;
            uint8_t enc[200]; int el;
            while (*s && !(*s == '{' && s[1] && s[2] == '}') && l < 190) lit[l++] = *s++;
            lit[l] = 0;
            el = gen3_encode(lit, enc, sizeof enc);
            if (n + el > 190) el = 190 - n;
            memcpy(raw + n, enc, (size_t)el); n += el;
        }
    }
    raw[n] = 0xFF;
}

static void buf_text(int i, const uint8_t *s) { int n = cpy(C.buf[i], 0, 48, s); C.buf[i][n] = 0xFF; }
static void buf_str(Game *g, int i, const char *s) { (void)g; gen3_encode(s, C.buf[i], 48); }
static void buf_num(Game *g, int i, int v) { char t[16]; snprintf(t, sizeof t, "%d", v); buf_str(g, i, t); }
static void buf_move(Game *g, int i, unsigned mv) { move_name(g->world, mv, C.buf[i]); }
static void buf_stat(Game *g, int i, int st)
{
    const uint8_t *s = game_text(g->world, "stat_names", st);
    if (s) buf_text(i, s);
}
static void buf_type(Game *g, int i, int ty)
{
    uint8_t s[8];
    type_name(g->world, (unsigned)ty, s);
    buf_text(i, s);
}
static void buf_status_name(Game *g, int i, const char *de, const char *en) { buf_str(g, i, ui_de(g) ? de : en); }

/* ---- stat stages --------------------------------------------------------------------------------- */

/* Change a stat stage of `t`. `by` is the battler causing it (-1 none); self = the user raises/lowers its own.
 * quiet: no failure message (secondary effects). Returns 1 if it changed. */
static int stat_change(Game *g, int t, int stat, int delta, int by, int quiet)
{
    Battle *b = &g->bt;
    Battler *x = &b->bt[t];
    int nv, self = by == t;
    if (!b_alive(g, t)) return 0;
    if (delta < 0 && !self) {
        if (b->side[side_of(t)].mist && by >= 0) { if (!quiet) { ctx(by, t); C.scr = t; bt_msg(g, STRINGID_PKMNPROTECTEDBYMIST); } return 0; }
        if (x->sub_hp && by >= 0 && quiet) return 0;
        if (abil(g, t) == ABILITY_CLEAR_BODY || abil(g, t) == ABILITY_WHITE_SMOKE ||
            (abil(g, t) == ABILITY_KEEN_EYE && stat == STAT_ACC) || (abil(g, t) == ABILITY_HYPER_CUTTER && stat == STAT_ATK)) {
            if (!quiet) {
                ctx(by, t); C.scr = t;
                if (abil(g, t) == ABILITY_KEEN_EYE || abil(g, t) == ABILITY_HYPER_CUTTER) { buf_stat(g, 0, stat); bt_msg(g, STRINGID_PKMNSXPREVENTSYLOSS); }
                else bt_msg(g, STRINGID_PKMNPREVENTSSTATLOSSWITH);
            }
            return 0;
        }
    }
    nv = x->stg[stat] + delta;
    if (nv > 6) nv = 6;
    if (nv < -6) nv = -6;
    if (nv == x->stg[stat]) {
        if (!quiet) {
            ctx(t, t); buf_stat(g, 0, stat);
            bt_msg(g, delta > 0 ? STRINGID_STATSWONTINCREASE : STRINGID_STATSWONTDECREASE);
        }
        return 0;
    }
    x->stg[stat] = (int8_t)nv;
    ctx(t, t); buf_stat(g, 0, stat);
    {
        int sid = delta >= 2 ? STRINGID_STATSHARPLY : delta > 0 ? STRINGID_STATROSE : delta <= -2 ? STRINGID_STATHARSHLY : STRINGID_STATFELL;
        const uint8_t *s = game_text(g->world, "battle", sid);
        if (s) buf_text(1, s);
    }
    bt_msg(g, delta > 0 ? STRINGID_ATTACKERSSTATROSE : STRINGID_ATTACKERSSTATFELL);
    return 1;
}

/* ---- major status -------------------------------------------------------------------------------- */

enum { ST_SLEEP = 1, ST_POISON, ST_BURN, ST_FREEZE, ST_PARALYSIS, ST_TOXIC };

static int uproar_on(Game *g) { int i; for (i = 0; i < 4; i++) if (b_alive(g, i) && g->bt.bt[i].uproar) return 1; return 0; }

/* can `t` get status `st`? reason messages when primary */
static int status_blocked(Game *g, int by, int t, int st, int primary)
{
    Battle *b = &g->bt;
    Mon *m = bmon(g, t);
    int a = abil(g, t), sid = 0;
    if (!b_alive(g, t)) return 1;
    ctx(by, t); C.eff = t;
    if (m->status) {
        if (primary) {
            sid = (m->status & STATUS1_SLEEP) && st == ST_SLEEP ? STRINGID_PKMNALREADYASLEEP :
                  (m->status & STATUS1_PSN_ANY) && (st == ST_POISON || st == ST_TOXIC) ? STRINGID_PKMNALREADYPOISONED :
                  (m->status & STATUS1_PARALYSIS) && st == ST_PARALYSIS ? STRINGID_PKMNISALREADYPARALYZED :
                  (m->status & STATUS1_BURN) && st == ST_BURN ? STRINGID_PKMNALREADYHASBURN : STRINGID_BUTITFAILED;
            bt_msg(g, sid);
        }
        return 1;
    }
    if (by >= 0 && by != t && b->side[side_of(t)].safeguard) { if (primary) bt_msg(g, STRINGID_PKMNUSEDSAFEGUARD); return 1; }
    switch (st) {
    case ST_SLEEP:
        if (uproar_on(g)) { if (primary) bt_msg(g, STRINGID_PKMNCANTSLEEPINUPROAR); return 1; }
        if (a == ABILITY_INSOMNIA || a == ABILITY_VITAL_SPIRIT) { if (primary) bt_msg(g, STRINGID_PKMNSTAYEDAWAKEUSING); return 1; }
        break;
    case ST_POISON: case ST_TOXIC:
        if (has_type(g, t, TYPE_POISON) || has_type(g, t, TYPE_STEEL)) { if (primary) bt_msg(g, STRINGID_ITDOESNTAFFECT); return 1; }
        if (a == ABILITY_IMMUNITY) { if (primary) bt_msg(g, STRINGID_PKMNPREVENTSPOISONINGWITH); return 1; }
        break;
    case ST_BURN:
        if (has_type(g, t, TYPE_FIRE)) { if (primary) bt_msg(g, STRINGID_ITDOESNTAFFECT); return 1; }
        if (a == ABILITY_WATER_VEIL) { if (primary) bt_msg(g, STRINGID_PKMNSXPREVENTSBURNS); return 1; }
        break;
    case ST_FREEZE:
        if (has_type(g, t, TYPE_ICE) || weather(g) == 2 || a == ABILITY_MAGMA_ARMOR) return 1;
        break;
    case ST_PARALYSIS:
        if (a == ABILITY_LIMBER) { if (primary) bt_msg(g, STRINGID_PKMNPREVENTSPARALYSISWITH); return 1; }
        break;
    }
    return 0;
}

static void synchronize(Game *g, int t, int by, int st);

/* apply a status; returns 1 if it took */
static int give_status(Game *g, int by, int t, int st, int primary)
{
    Battle *b = &g->bt;
    Mon *m = bmon(g, t);
    if (status_blocked(g, by, t, st, primary)) return 0;
    ctx(by, t); C.eff = t;
    switch (st) {
    case ST_SLEEP: m->status = (uint8_t)(rnd(b, 4) + 2); b->bt[t].nightmare = 0; bt_msg(g, STRINGID_PKMNFELLASLEEP); break;
    case ST_POISON: m->status = STATUS1_POISON; bt_msg(g, STRINGID_PKMNWASPOISONED); break;
    case ST_TOXIC: m->status = STATUS1_TOXIC_POISON; b->bt[t].toxic = 0; bt_msg(g, STRINGID_PKMNBADLYPOISONED); break;
    case ST_BURN: m->status = STATUS1_BURN; bt_msg(g, STRINGID_PKMNWASBURNED); break;
    case ST_FREEZE: m->status = STATUS1_FREEZE; bt_msg(g, STRINGID_PKMNWASFROZEN); break;
    case ST_PARALYSIS: m->status = STATUS1_PARALYSIS; bt_msg(g, STRINGID_PKMNWASPARALYZED); break;
    }
    if (by >= 0 && by != t && (st == ST_POISON || st == ST_TOXIC || st == ST_BURN || st == ST_PARALYSIS)) synchronize(g, t, by, st);
    return 1;
}

static void synchronize(Game *g, int t, int by, int st)
{
    if (abil(g, t) != ABILITY_SYNCHRONIZE || !b_alive(g, by)) return;
    if (st == ST_TOXIC) st = ST_POISON;
    if (status_blocked(g, t, by, st, 0)) return;
    ctx(by, t); C.scr = t; C.eff = by;
    {
        Mon *m = bmon(g, by);
        m->status = st == ST_POISON ? STATUS1_POISON : st == ST_BURN ? STATUS1_BURN : STATUS1_PARALYSIS;
        bt_msg(g, st == ST_POISON ? STRINGID_PKMNPOISONEDBY : st == ST_BURN ? STRINGID_PKMNBURNEDBY : STRINGID_PKMNWASPARALYZEDBY);
    }
}

static int confuse(Game *g, int by, int t, int primary)
{
    Battle *b = &g->bt;
    ctx(by, t); C.eff = t;
    if (!b_alive(g, t)) return 0;
    if (b->bt[t].conf) { if (primary) bt_msg(g, STRINGID_PKMNALREADYCONFUSED); return 0; }
    if (abil(g, t) == ABILITY_OWN_TEMPO) { if (primary) bt_msg(g, STRINGID_PKMNPREVENTSCONFUSIONWITH); return 0; }
    if (by >= 0 && by != t && b->side[side_of(t)].safeguard) { if (primary) bt_msg(g, STRINGID_PKMNUSEDSAFEGUARD); return 0; }
    b->bt[t].conf = (uint8_t)(rnd(b, 4) + 2);
    bt_msg(g, STRINGID_PKMNWASCONFUSED);
    return 1;
}

/* ---- damage ------------------------------------------------------------------------------------- */

static int is_physical(int type) { return type < TYPE_MYSTERY; }

static const uint8_t hold_type[17][2] = {
    { HOLD_EFFECT_BUG_POWER, TYPE_BUG }, { HOLD_EFFECT_STEEL_POWER, TYPE_STEEL }, { HOLD_EFFECT_GROUND_POWER, TYPE_GROUND },
    { HOLD_EFFECT_ROCK_POWER, TYPE_ROCK }, { HOLD_EFFECT_GRASS_POWER, TYPE_GRASS }, { HOLD_EFFECT_DARK_POWER, TYPE_DARK },
    { HOLD_EFFECT_FIGHTING_POWER, TYPE_FIGHTING }, { HOLD_EFFECT_ELECTRIC_POWER, TYPE_ELECTRIC }, { HOLD_EFFECT_WATER_POWER, TYPE_WATER },
    { HOLD_EFFECT_FLYING_POWER, TYPE_FLYING }, { HOLD_EFFECT_POISON_POWER, TYPE_POISON }, { HOLD_EFFECT_ICE_POWER, TYPE_ICE },
    { HOLD_EFFECT_GHOST_POWER, TYPE_GHOST }, { HOLD_EFFECT_PSYCHIC_POWER, TYPE_PSYCHIC }, { HOLD_EFFECT_FIRE_POWER, TYPE_FIRE },
    { HOLD_EFFECT_DRAGON_POWER, TYPE_DRAGON }, { HOLD_EFFECT_NORMAL_POWER, TYPE_NORMAL } };

static int alive_on_side(Game *g, int side) { int n = 0, i; for (i = side; i < 4; i += 2) if (b_alive(g, i)) n++; return n; }
static int badge_boost(Game *g, int b, int badge) { return side_of(b) == 0 && flag_get(g, sys_flag(g, SF_BADGE01 + badge - 1)) && g->bt.kind != BK_OLD_MAN && g->bt.kind != BK_LINK; }

/* FR CalculateBaseDamage */
static int base_damage(Game *g, int at, int df, unsigned move, int power, int type, int crit, int explosion)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[at], *D = &b->bt[df];
    Mon *am = bmon(g, at), *dm = bmon(g, df);
    int atk = stat_of(g, at, 1), def = stat_of(g, df, 2), spa = stat_of(g, at, 4), spd = stat_of(g, df, 5);
    int ahe, ahp, dhe, dhp, i, dmg, helper, w = weather(g);
    unsigned asp = A->transformed ? A->tf_species : am->species, dsp = D->transformed ? D->tf_species : dm->species;
    ahe = hold(g, at, &ahp); dhe = hold(g, df, &dhp);
    if (A->ability == ABILITY_HUGE_POWER || A->ability == ABILITY_PURE_POWER) atk *= 2;
    if (badge_boost(g, at, 1)) atk = 110 * atk / 100;
    if (badge_boost(g, df, 5)) def = 110 * def / 100;
    if (badge_boost(g, at, 7)) spa = 110 * spa / 100;
    if (badge_boost(g, df, 7)) spd = 110 * spd / 100;
    for (i = 0; i < 17; i++) if (ahe == hold_type[i][0] && type == hold_type[i][1]) {
        if (is_physical(type)) atk = atk * (ahp + 100) / 100; else spa = spa * (ahp + 100) / 100;
        break;
    }
    if (ahe == HOLD_EFFECT_CHOICE_BAND) atk = 150 * atk / 100;
    if (ahe == HOLD_EFFECT_SOUL_DEW && (asp == SPECIES_LATIAS || asp == SPECIES_LATIOS)) spa = 150 * spa / 100;
    if (dhe == HOLD_EFFECT_SOUL_DEW && (dsp == SPECIES_LATIAS || dsp == SPECIES_LATIOS)) spd = 150 * spd / 100;
    if (ahe == HOLD_EFFECT_DEEP_SEA_TOOTH && asp == SPECIES_CLAMPERL) spa *= 2;
    if (dhe == HOLD_EFFECT_DEEP_SEA_SCALE && dsp == SPECIES_CLAMPERL) spd *= 2;
    if (ahe == HOLD_EFFECT_LIGHT_BALL && asp == SPECIES_PIKACHU) spa *= 2;
    if (dhe == HOLD_EFFECT_METAL_POWDER && dsp == SPECIES_DITTO) def *= 2;
    if (ahe == HOLD_EFFECT_THICK_CLUB && (asp == SPECIES_CUBONE || asp == SPECIES_MAROWAK)) atk *= 2;
    if (D->ability == ABILITY_THICK_FAT && (type == TYPE_FIRE || type == TYPE_ICE)) spa /= 2;
    if (A->ability == ABILITY_HUSTLE) atk = 150 * atk / 100;
    if (A->ability == ABILITY_PLUS && ability_on_field(g, ABILITY_MINUS)) spa = 150 * spa / 100;
    if (A->ability == ABILITY_MINUS && ability_on_field(g, ABILITY_PLUS)) spa = 150 * spa / 100;
    if (A->ability == ABILITY_GUTS && am->status) atk = 150 * atk / 100;
    if (D->ability == ABILITY_MARVEL_SCALE && dm->status) def = 150 * def / 100;
    { int k, mud = 0, water = 0; for (k = 0; k < 4; k++) if (b_alive(g, k)) { mud |= b->bt[k].mud_sport; water |= b->bt[k].water_sport; }
      if (type == TYPE_ELECTRIC && mud) power /= 2;
      if (type == TYPE_FIRE && water) power /= 2; }
    if (am->hp <= am->maxhp / 3) {
        if ((type == TYPE_GRASS && A->ability == ABILITY_OVERGROW) || (type == TYPE_FIRE && A->ability == ABILITY_BLAZE) ||
            (type == TYPE_WATER && A->ability == ABILITY_TORRENT) || (type == TYPE_BUG && A->ability == ABILITY_SWARM)) power = 150 * power / 100;
    }
    if (explosion) def /= 2;
    if (type == TYPE_MYSTERY) return 2;
    if (is_physical(type)) {
        dmg = crit && A->stg[STAT_ATK] <= 0 ? atk : apply_stage(atk, A->stg[STAT_ATK]);
        dmg = dmg * power * (2 * am->level / 5 + 2);
        helper = crit && D->stg[STAT_DEF] >= 0 ? def : apply_stage(def, D->stg[STAT_DEF]);
        if (helper < 1) helper = 1;
        dmg = dmg / helper / 50;
        if ((am->status & STATUS1_BURN) && A->ability != ABILITY_GUTS) dmg /= 2;
        if (b->side[side_of(df)].reflect && !crit) dmg = b->dbl && alive_on_side(g, side_of(df)) == 2 ? 2 * (dmg / 3) : dmg / 2;
        { MoveData md; bmove(g, move, &md); if (b->dbl && md.target == MT_BOTH && alive_on_side(g, side_of(df)) == 2) dmg /= 2; }
        if (dmg == 0) dmg = 1;
    } else {
        dmg = crit && A->stg[STAT_SPATK] <= 0 ? spa : apply_stage(spa, A->stg[STAT_SPATK]);
        dmg = dmg * power * (2 * am->level / 5 + 2);
        helper = crit && D->stg[STAT_SPDEF] >= 0 ? spd : apply_stage(spd, D->stg[STAT_SPDEF]);
        if (helper < 1) helper = 1;
        dmg = dmg / helper / 50;
        if (b->side[side_of(df)].light_screen && !crit) dmg = b->dbl && alive_on_side(g, side_of(df)) == 2 ? 2 * (dmg / 3) : dmg / 2;
        { MoveData md; bmove(g, move, &md); if (b->dbl && md.target == MT_BOTH && alive_on_side(g, side_of(df)) == 2) dmg /= 2; }
        if (w == 1) { if (type == TYPE_FIRE) dmg /= 2; else if (type == TYPE_WATER) dmg = 15 * dmg / 10; }
        if (w && w != 2 && move == MOVE_SOLAR_BEAM) dmg /= 2;
        if (w == 2) { if (type == TYPE_FIRE) dmg = 15 * dmg / 10; else if (type == TYPE_WATER) dmg /= 2; }
        if (A->flash_fire && type == TYPE_FIRE) dmg = 15 * dmg / 10;
    }
    return dmg + 2;
}

/* type chart: returns the multiplier x10 per entry applied in order (FR typecalc); flags: 1 no effect, 2 super, 4 not very */
static int type_mod(Game *g, int df, int type, int dmg, int *flags)
{
    const uint8_t (*chart)[3];
    int nchart = type_chart(g->world, &chart), o;
    Battler *D = &g->bt.bt[df];
    *flags = 0;
    if (!nchart) return dmg;
    for (o = 0; o < nchart; o++) {
        int a = chart[o][0], d = chart[o][1], m = chart[o][2], k;
        if (a == 0xFE) { if (D->foresight) break; continue; }
        if (a != type) continue;
        for (k = 0; k < 2; k++) {
            if (k == 1 && D->type[1] == D->type[0]) break;
            if (d != D->type[k]) continue;
            dmg = dmg * m / 10;
            if (dmg == 0 && m) dmg = 1;
            if (m == 0) *flags |= 1;
            else if (m == 5) { if (*flags & 2) *flags &= ~2; else *flags |= 4; }
            else if (m == 20) { if (*flags & 4) *flags &= ~4; else *flags |= 2; }
        }
    }
    return dmg;
}

/* effectiveness x10 of type vs the battler (100 normal) — for the AI */
static int type_eff(Game *g, int df, int type) { int f; int v = type_mod(g, df, type, 1000, &f); return f & 1 ? 0 : v / 10; }

static void hidden_power(Mon *m, int *type, int *power)
{
    int tb = 0, pb = 0, k;
    static const int order[6] = { 0, 1, 2, 3, 4, 5 };   /* hp atk def spe spa spd */
    for (k = 0; k < 6; k++) { tb |= (m->iv[order[k]] & 1) << k; pb |= ((m->iv[order[k]] >> 1) & 1) << k; }
    *type = tb * 15 / 63 + 1;
    if (*type >= TYPE_MYSTERY) (*type)++;
    *power = pb * 40 / 63 + 30;
}

/* ---- held items that trigger on their own (berries, herbs) --------------------------------------- */

static void consume_item(Game *g, int b)
{
    Mon *m = bmon(g, b);
    g->bt.used_held[side_of(b)][g->bt.bt[b].party] = m->item;
    m->item = 0;
}

static void heal_hp(Game *g, int b, int amt) { Mon *m = bmon(g, b); if (amt < 1) amt = 1; m->hp = (uint16_t)(m->hp + amt > m->maxhp ? m->maxhp : m->hp + amt); }
static int hurt(Game *g, int b, int amt) { Mon *m = bmon(g, b); if (amt < 1) amt = 1; if (amt > m->hp) amt = m->hp; m->hp = (uint16_t)(m->hp - amt); return amt; }

/* flavour the nature dislikes: spicy atk, sour def, sweet spe, dry spa, bitter spd */
static int dislikes(const Mon *m, int flavor)
{
    static const int flavor_stat[5] = { 0, 3, 2, 4, 1 };
    int n = (int)(m->personality % 25);
    return n / 5 != n % 5 && flavor_stat[flavor] == n % 5;
}

/* Check the held item of `b` after an HP or status change. move_turn: during the attacker's move (stat berries wait). */
static int item_check(Game *g, int b, int move_turn)
{
    Battle *bb = &g->bt;
    Mon *m;
    int he, p, i;
    if (!b_alive(g, b)) return 0;
    m = bmon(g, b);
    if (!m->item) return 0;
    he = hold(g, b, &p);
    ctx(b, b); C.scr = b; C.item = m->item;
    switch (he) {
    case HOLD_EFFECT_RESTORE_HP:
        if (m->hp <= m->maxhp / 2 && !move_turn) { heal_hp(g, b, p); bt_msg(g, STRINGID_PKMNSITEMRESTOREDHEALTH); consume_item(g, b); return 1; }
        break;
    case HOLD_EFFECT_CONFUSE_SPICY: case HOLD_EFFECT_CONFUSE_DRY: case HOLD_EFFECT_CONFUSE_SWEET: case HOLD_EFFECT_CONFUSE_BITTER: case HOLD_EFFECT_CONFUSE_SOUR:
        if (m->hp <= m->maxhp / 2 && !move_turn) {
            int fl = he - HOLD_EFFECT_CONFUSE_SPICY;
            heal_hp(g, b, m->maxhp / (p ? p : 8));
            bt_msg(g, STRINGID_PKMNSITEMRESTOREDHEALTH);
            consume_item(g, b);
            if (dislikes(m, fl)) {
                static const char *de[5] = { "scharf", "trocken", "süß", "bitter", "sauer" }, *en[5] = { "spicy", "dry", "sweet", "bitter", "sour" };
                char t[80];
                snprintf(t, sizeof t, ui_de(g) ? "Für {S} war das zu %s!" : "For {S}, the item was too %s!", ui_de(g) ? de[fl] : en[fl]);
                ctx(b, b); C.scr = b; bt_say(g, t, t);
                if (!bb->bt[b].conf && abil(g, b) != ABILITY_OWN_TEMPO) { bb->bt[b].conf = (uint8_t)(rnd(bb, 4) + 2); ctx(b, b); C.eff = b; bt_msg(g, STRINGID_PKMNWASCONFUSED); }
            }
            return 1;
        }
        break;
    case HOLD_EFFECT_ATTACK_UP: case HOLD_EFFECT_DEFENSE_UP: case HOLD_EFFECT_SPEED_UP: case HOLD_EFFECT_SP_ATTACK_UP: case HOLD_EFFECT_SP_DEFENSE_UP: {
        int st = he - HOLD_EFFECT_ATTACK_UP + 1;
        if (m->hp <= m->maxhp / (p ? p : 4) && !move_turn && bb->bt[b].stg[st] < 6) {
            consume_item(g, b);
            bb->bt[b].stg[st]++;
            ctx(b, b); C.scr = b; C.item = (uint16_t)bb->used_held[side_of(b)][bb->bt[b].party];
            buf_stat(g, 0, st);
            { const uint8_t *s = game_text(g->world, "battle", STRINGID_STATROSE); if (s) buf_text(1, s); }
            bt_msg(g, STRINGID_USINGITEMSTATOFPKMNROSE);
            return 1;
        }
        break; }
    case HOLD_EFFECT_CRITICAL_UP:
        if (m->hp <= m->maxhp / (p ? p : 4) && !move_turn && !(bb->bt[b].st2 & BS2_FOCUS_ENERGY)) {
            bb->bt[b].st2 |= BS2_FOCUS_ENERGY; consume_item(g, b);
            ctx(b, b); C.scr = b; C.item = bb->used_held[side_of(b)][bb->bt[b].party];
            bt_msg(g, STRINGID_PKMNUSEDXTOGETPUMPED); return 1;
        }
        break;
    case HOLD_EFFECT_RANDOM_STAT_UP:
        if (m->hp <= m->maxhp / (p ? p : 4) && !move_turn) {
            for (i = 1; i <= 5; i++) if (bb->bt[b].stg[i] < 6) break;
            if (i <= 5) {
                do i = rnd(bb, 5) + 1; while (bb->bt[b].stg[i] >= 6);
                consume_item(g, b);
                bb->bt[b].stg[i] = (int8_t)(bb->bt[b].stg[i] + 2 > 6 ? 6 : bb->bt[b].stg[i] + 2);
                ctx(b, b); C.scr = b; C.item = bb->used_held[side_of(b)][bb->bt[b].party];
                buf_stat(g, 0, i);
                { const uint8_t *s = game_text(g->world, "battle", STRINGID_STATSHARPLY); if (s) buf_text(1, s); }
                bt_msg(g, STRINGID_USINGITEMSTATOFPKMNROSE);
                return 1;
            }
        }
        break;
    case HOLD_EFFECT_CURE_PAR: if (m->status & STATUS1_PARALYSIS) { m->status = 0; bt_msg(g, STRINGID_PKMNSITEMCUREDPARALYSIS); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_PSN: if (m->status & STATUS1_PSN_ANY) { m->status = 0; bt_msg(g, STRINGID_PKMNSITEMCUREDPOISON); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_BRN: if (m->status & STATUS1_BURN) { m->status = 0; bt_msg(g, STRINGID_PKMNSITEMHEALEDBURN); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_FRZ: if (m->status & STATUS1_FREEZE) { m->status = 0; bt_msg(g, STRINGID_PKMNSITEMDEFROSTEDIT); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_SLP: if (m->status & STATUS1_SLEEP) { m->status = 0; bb->bt[b].nightmare = 0; bt_msg(g, STRINGID_PKMNSITEMWOKEIT); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_CONFUSION: if (bb->bt[b].conf) { bb->bt[b].conf = 0; bt_msg(g, STRINGID_PKMNSITEMSNAPPEDOUT); consume_item(g, b); return 1; } break;
    case HOLD_EFFECT_CURE_STATUS:
        if (m->status || bb->bt[b].conf) {
            int cf = bb->bt[b].conf && !m->status;
            m->status = 0; bb->bt[b].conf = 0; bb->bt[b].nightmare = 0;
            if (cf) bt_msg(g, STRINGID_PKMNSITEMSNAPPEDOUT); else bt_msg(g, STRINGID_PKMNSITEMNORMALIZEDSTATUS);
            consume_item(g, b); return 1;
        }
        break;
    case HOLD_EFFECT_CURE_ATTRACT:
        if (bb->bt[b].attract_to >= 0) { bb->bt[b].attract_to = -1; buf_status_name(g, 0, "Liebe", "love"); bt_msg(g, STRINGID_PKMNSITEMCUREDPROBLEM); consume_item(g, b); return 1; }
        break;
    case HOLD_EFFECT_RESTORE_STATS:
        for (i = 1; i < 8; i++) if (bb->bt[b].stg[i] < 0) break;
        if (i < 8) { for (i = 1; i < 8; i++) if (bb->bt[b].stg[i] < 0) bb->bt[b].stg[i] = 0; bt_msg(g, STRINGID_PKMNSITEMRESTOREDSTATUS); consume_item(g, b); return 1; }
        break;
    case HOLD_EFFECT_RESTORE_PP: {
        uint16_t *mv = b_moves(g, b); uint8_t *pp = b_pp(g, b);
        for (i = 0; i < 4; i++) if (mv[i] && pp[i] == 0) break;
        if (i < 4 && !move_turn) {
            int mx = bb->bt[b].transformed ? 5 : mon_max_pp(g->world, m, i);
            pp[i] = (uint8_t)(pp[i] + p > mx ? mx : pp[i] + p);
            buf_move(g, 0, mv[i]);
            bt_msg(g, STRINGID_PKMNSITEMRESTOREDPP); consume_item(g, b); return 1;
        }
        break; }
    default: break;
    }
    return 0;
}

/* ---- entering the field --------------------------------------------------------------------------- */

static void set_types(Game *g, int b)
{
    SpeciesData sd;
    Mon *m = bmon(g, b);
    if (species_data(g->world, m->species, &sd)) return;
    g->bt.bt[b].type[0] = sd.types[0]; g->bt.bt[b].type[1] = sd.types[1];
    g->bt.bt[b].ability = (uint8_t)mon_ability(g->world, m);
}

static void mark_seen(Game *g, unsigned sp) { if (sp && sp < 440) g->save.seen[sp >> 3] |= (uint8_t)(1 << (sp & 7)); }

/* Put party mon `slot` into position b. baton: keep what Baton Pass passes on. */
void bt_place(Game *g, int b, int slot, int baton)
{
    Battle *bb = &g->bt;
    Battler *x = &bb->bt[b], keep = *x;
    memset(x, 0, sizeof *x);
    x->in = 1; x->party = slot;
    x->wrap_by = x->seeded_by = x->attract_to = x->mean_look_by = x->lockon_on = x->bide_target = -1;
    if (baton) {
        memcpy(x->stg, keep.stg, sizeof x->stg);
        x->conf = keep.conf; x->st2 = keep.st2 & (BS2_FOCUS_ENERGY | BS2_SUBSTITUTE | BS2_ESCAPE_PREVENTION);
        x->sub_hp = keep.sub_hp; x->seeded_by = keep.seeded_by; x->curse = keep.curse; x->perish = keep.perish;
        x->mean_look_by = keep.mean_look_by; x->lockon = keep.lockon; x->lockon_on = keep.lockon_on; x->ingrain = keep.ingrain;
    }
    set_types(g, b);
    if (side_of(b) == 0) { int k; for (k = 0; k < bb->nfoe; k++) bb->participated[k][slot] = 1; bb->participated_any[slot] = 1; }
    else mark_seen(g, bmon(g, b)->species);
    /* everyone on the field has now seen the newcomer: player mons participate against it */
    if (side_of(b) == 1) { int k; for (k = 0; k < 4; k += 2) if (b_alive(g, k)) bb->participated[slot][bb->bt[k].party] = 1; }
}

static int trace_target(Game *g, int b)
{
    int a = b ^ 1, c = b ^ 3, ok_a = b_alive(g, a) && g->bt.bt[a].ability, ok_c = g->bt.dbl && b_alive(g, c) && g->bt.bt[c].ability;
    if (ok_a && ok_c) return rnd(&g->bt, 2) ? a : c;
    return ok_a ? a : ok_c ? c : -1;
}

static void forecast(Game *g, int b)
{
    Battler *x = &g->bt.bt[b];
    int t = TYPE_NORMAL, w = weather(g);
    if (abil(g, b) != ABILITY_FORECAST || bmon(g, b)->species != SPECIES_CASTFORM || !b_alive(g, b)) return;
    if (w == 1) t = TYPE_WATER; else if (w == 2) t = TYPE_FIRE; else if (w == 4) t = TYPE_ICE;
    if (x->type[0] == t && x->type[1] == t) return;
    x->type[0] = x->type[1] = (uint8_t)t;
    ctx(b, b); C.scr = b; bt_msg(g, STRINGID_PKMNTRANSFORMED);
}

static void set_weather(Game *g, int w, int turns) { g->bt.weather = w; g->bt.weather_t = turns; { int i; for (i = 0; i < 4; i++) forecast(g, i); } }

/* entry effects of the battler that just came in: spikes, then abilities */
void bt_entry(Game *g, int b)
{
    Battle *bb = &g->bt;
    Mon *m = bmon(g, b);
    int a;
    if (!b_alive(g, b)) return;
    if (bb->side[side_of(b)].spikes && !has_type(g, b, TYPE_FLYING) && abil(g, b) != ABILITY_LEVITATE) {
        static const int div[4] = { 0, 8, 6, 4 };
        hurt(g, b, m->maxhp / div[bb->side[side_of(b)].spikes]);
        ctx(b, b); C.scr = b;
        bt_msg(g, STRINGID_PKMNHURTBYSPIKES)->hit = b;
        if (!m->hp) return;
    }
    a = abil(g, b);
    ctx(b, b); C.scr = b;
    switch (a) {
    case ABILITY_DRIZZLE: if (bb->weather != 1) { set_weather(g, 1, 0); bt_msg(g, STRINGID_PKMNMADEITRAIN); } break;
    case ABILITY_DROUGHT: if (bb->weather != 2) { set_weather(g, 2, 0); bt_msg(g, STRINGID_PKMNSXINTENSIFIEDSUN); } break;
    case ABILITY_SAND_STREAM: if (bb->weather != 3) { set_weather(g, 3, 0); bt_msg(g, STRINGID_PKMNSXWHIPPEDUPSANDSTORM); } break;
    case ABILITY_INTIMIDATE: {
        int t;
        for (t = b ^ 1; t < 4; t += 2) {
            if (!b_alive(g, t)) continue;
            ctx(b, t); C.scr = b;
            if (bb->bt[t].sub_hp) continue;
            if (abil(g, t) == ABILITY_CLEAR_BODY || abil(g, t) == ABILITY_WHITE_SMOKE || abil(g, t) == ABILITY_HYPER_CUTTER) {
                C.ab = abil(g, t); C.scr = t; bt_msg(g, STRINGID_PKMNPREVENTSSTATLOSSWITH); continue;
            }
            if (bb->bt[t].stg[STAT_ATK] > -6) { bb->bt[t].stg[STAT_ATK]--; ctx(b, t); C.scr = b; bt_msg(g, STRINGID_PKMNCUTSATTACKWITH); }
        }
        break; }
    case ABILITY_TRACE: {
        int t = trace_target(g, b);
        if (t >= 0 && bb->bt[t].ability != ABILITY_TRACE) {
            uint8_t an[16];
            bb->bt[b].ability = bb->bt[t].ability;
            ctx(b, t); C.scr = b;
            ability_name(g->world, bb->bt[t].ability, an); buf_text(1, an);
            { uint8_t nm[40]; int n = bt_name(g, t, nm, 0, 40); nm[n] = 0xFF; buf_text(0, nm); }
            bt_msg(g, STRINGID_PKMNTRACED);
        }
        break; }
    case ABILITY_FORECAST: forecast(g, b); break;
    default: break;
    }
    item_check(g, b, 0);
}

/* ---- move execution ----------------------------------------------------------------------------- */

typedef struct {
    int      at;                    /* attacker */
    unsigned mv;                    /* move being executed */
    MoveData md;
    int      type, power, crit, eff_flags, dmg, hits, missed, any_hit, explosion, calling;
    int      pp_slot;               /* slot the PP was taken from (-1 none) */
} MoveCtx;

static const uint16_t sound_moves[] = { MOVE_GROWL, MOVE_ROAR, MOVE_SING, MOVE_SUPERSONIC, MOVE_SCREECH, MOVE_SNORE, MOVE_UPROAR,
                                        MOVE_METAL_SOUND, MOVE_GRASS_WHISTLE, MOVE_HYPER_VOICE, MOVE_PERISH_SONG, MOVE_HEAL_BELL, 0 };
static int in_list(const uint16_t *l, unsigned mv) { for (; *l; l++) if (*l == mv) return 1; return 0; }

static const uint16_t no_metronome[] = { MOVE_METRONOME, MOVE_STRUGGLE, MOVE_SKETCH, MOVE_MIMIC, MOVE_COUNTER, MOVE_MIRROR_COAT, MOVE_PROTECT,
    MOVE_DETECT, MOVE_ENDURE, MOVE_DESTINY_BOND, MOVE_SLEEP_TALK, MOVE_THIEF, MOVE_FOLLOW_ME, MOVE_SNATCH, MOVE_HELPING_HAND, MOVE_COVET,
    MOVE_TRICK, MOVE_FOCUS_PUNCH, 0 };
static const uint16_t no_assist[] = { MOVE_ASSIST, MOVE_COUNTER, MOVE_COVET, MOVE_DETECT, MOVE_ENDURE, MOVE_FOLLOW_ME, MOVE_HELPING_HAND,
    MOVE_METRONOME, MOVE_MIMIC, MOVE_MIRROR_COAT, MOVE_MIRROR_MOVE, MOVE_PROTECT, MOVE_SKETCH, MOVE_SLEEP_TALK, MOVE_SNATCH, MOVE_STRUGGLE,
    MOVE_THIEF, MOVE_TRICK, MOVE_FOCUS_PUNCH, MOVE_DESTINY_BOND, 0 };
static const uint16_t no_sleep_talk[] = { MOVE_ASSIST, MOVE_BIDE, MOVE_FOCUS_PUNCH, MOVE_UPROAR, MOVE_SLEEP_TALK, MOVE_METRONOME, MOVE_MIRROR_MOVE,
    MOVE_MIMIC, MOVE_SKETCH, MOVE_RAZOR_WIND, MOVE_SKY_ATTACK, MOVE_SKULL_BASH, MOVE_SOLAR_BEAM, MOVE_FLY, MOVE_DIG, MOVE_DIVE, MOVE_BOUNCE, 0 };
static const uint16_t no_encore[] = { MOVE_TRANSFORM, MOVE_MIMIC, MOVE_SKETCH, MOVE_MIRROR_MOVE, MOVE_ENCORE, MOVE_STRUGGLE, 0 };

static int is_two_turn(int eff)
{
    return eff == EFFECT_RAZOR_WIND || eff == EFFECT_SKY_ATTACK || eff == EFFECT_SKULL_BASH || eff == EFFECT_SOLAR_BEAM || eff == EFFECT_SEMI_INVULNERABLE;
}

static int msg_eff(Game *g, MoveCtx *m, int t)
{
    BtEvent *e;
    if (m->crit) { ctx(m->at, t); bt_msg(g, STRINGID_CRITICALHIT); }
    if (m->eff_flags & 2) { ctx(m->at, t); e = bt_msg(g, STRINGID_SUPEREFFECTIVE); (void)e; return SE_SUPER; }
    if (m->eff_flags & 4) { ctx(m->at, t); bt_msg(g, STRINGID_NOTVERYEFFECTIVE); return SE_NOT_EFF; }
    return SE_EFF;
}

/* damage dealt directly to HP (passes the substitute); returns HP lost */
static int deal(Game *g, MoveCtx *m, int t, int dmg)
{
    Battle *b = &g->bt;
    Battler *D = &b->bt[t];
    Mon *dm = bmon(g, t);
    int he, p, lost;
    if (dmg < 1) dmg = 1;
    if (D->sub_hp && m->at != t && m->mv != MOVE_STRUGGLE) {
        int took = dmg > D->sub_hp ? D->sub_hp : dmg;
        D->sub_hp -= took;
        ctx(m->at, t); bt_msg(g, STRINGID_SUBSTITUTEDAMAGED)->hit = t;
        if (D->sub_hp <= 0) { D->sub_hp = 0; D->st2 &= ~BS2_SUBSTITUTE; ctx(m->at, t); bt_msg(g, STRINGID_PKMNSUBSTITUTEFADED); }
        m->dmg = took;
        return -took;                                                  /* negative: substitute took it */
    }
    he = hold(g, t, &p);
    if (dmg >= dm->hp) {
        int keep = 0;
        if (m->md.effect == EFFECT_FALSE_SWIPE) keep = 1;
        else if (D->endure) { keep = 2; }
        else if (he == HOLD_EFFECT_FOCUS_BAND && rnd(b, 100) < p) keep = 3;
        if (keep) dmg = dm->hp - 1;
        lost = hurt(g, t, dmg);
        bt_event(g)->hit = t;
        if (keep == 2) { ctx(m->at, t); bt_msg(g, STRINGID_PKMNENDUREDHIT); }
        if (keep == 3) { ctx(m->at, t); C.item = dm->item; bt_msg(g, STRINGID_PKMNHUNGONWITHX); }
    } else { lost = hurt(g, t, dmg); bt_event(g)->hit = t; }
    m->dmg = lost;
    D->last_dmg = lost; D->turn_dmg += lost;
    if (is_physical(m->type)) { D->phys_dmg = lost; D->phys_by = m->at; } else { D->spec_dmg = lost; D->spec_by = m->at; }
    if (D->bide) D->bide_dmg += lost, D->bide_target = (int8_t)m->at;
    if (D->rage && dm->hp && D->stg[STAT_ATK] < 6) { D->stg[STAT_ATK]++; ctx(t, t); bt_msg(g, STRINGID_PKMNRAGEBUILDING); }
    return lost;
}

static int accuracy_hits(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[m->at], *D = &b->bt[t];
    int acc = m->md.accuracy, stage, he, p, w = weather(g), eff = m->md.effect;
    if (t == m->at) return 1;
    if (A->lockon && A->lockon_on == t) return 1;
    if (D->semi) {
        int ok = (D->semi == 1 && (m->mv == MOVE_GUST || m->mv == MOVE_TWISTER || m->mv == MOVE_THUNDER || m->mv == MOVE_SKY_UPPERCUT)) ||
                 (D->semi == 2 && (m->mv == MOVE_EARTHQUAKE || m->mv == MOVE_MAGNITUDE)) ||
                 (D->semi == 3 && (m->mv == MOVE_SURF || m->mv == MOVE_WHIRLPOOL));
        if (!ok) return 0;
    }
    if (w == 1 && eff == EFFECT_THUNDER) return 1;
    if (eff == EFFECT_ALWAYS_HIT || eff == EFFECT_VITAL_THROW || acc == 0) return 1;
    if (eff == EFFECT_OHKO) return 1;                                 /* handled by the effect */
    stage = A->stg[STAT_ACC] - (D->foresight && D->stg[STAT_EVASION] > 0 ? 0 : D->stg[STAT_EVASION]);
    if (stage < -6) stage = -6;
    if (stage > 6) stage = 6;
    {
        static const uint8_t acc_ratio[13][2] = { {33,100},{36,100},{43,100},{50,100},{60,100},{75,100},{1,1},{133,100},{166,100},{2,1},{233,100},{133,50},{3,1} };
        acc = acc * acc_ratio[stage + 6][0] / acc_ratio[stage + 6][1];
    }
    if (A->ability == ABILITY_COMPOUND_EYES) acc = acc * 130 / 100;
    if (w == 3 && D->ability == ABILITY_SAND_VEIL) acc = acc * 80 / 100;
    if (A->ability == ABILITY_HUSTLE && is_physical(m->type)) acc = acc * 80 / 100;
    he = hold(g, t, &p);
    if (he == HOLD_EFFECT_EVASION_UP) acc = acc * (100 - p) / 100;
    return rnd(b, 100) + 1 <= acc;
}

static int crit_roll(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[m->at];
    static const int odds[5] = { 16, 8, 4, 3, 2 };
    int st = 0, p, he = hold(g, m->at, &p), e = m->md.effect, sp = bmon(g, m->at)->species;
    if (abil(g, t) == ABILITY_BATTLE_ARMOR || abil(g, t) == ABILITY_SHELL_ARMOR) return 0;
    if (b->kind == BK_OLD_MAN || b->kind == BK_FIRST || b->kind == BK_WALLY) return 0;
    if (A->st2 & BS2_FOCUS_ENERGY) st += 2;
    if (e == EFFECT_HIGH_CRITICAL || e == EFFECT_SKY_ATTACK || e == EFFECT_BLAZE_KICK || e == EFFECT_POISON_TAIL) st++;
    if (he == HOLD_EFFECT_SCOPE_LENS) st++;
    if (he == HOLD_EFFECT_LUCKY_PUNCH && sp == SPECIES_CHANSEY) st += 2;
    if (he == HOLD_EFFECT_STICK && sp == SPECIES_FARFETCHD) st += 2;
    if (st > 4) st = 4;
    return rnd(b, odds[st]) == 0;
}

static unsigned dex_weight(Game *g, unsigned species)
{
    unsigned nat = species_to_national(g->world, species);
    const DexEntry *e = nat ? dex_entry(g->world, nat) : NULL;
    return e ? e->weight : 500;
}

/* power of the move after its own modifiers */
static int move_power(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[m->at], *D = &b->bt[t];
    Mon *am = bmon(g, m->at), *dm = bmon(g, t);
    int pw = m->md.power, e = m->md.effect;
    switch (e) {
    case EFFECT_FLAIL: {
        int r = 48 * am->hp / (am->maxhp ? am->maxhp : 1);
        pw = r <= 1 ? 200 : r <= 4 ? 150 : r <= 9 ? 100 : r <= 16 ? 80 : r <= 32 ? 40 : 20;
        break; }
    case EFFECT_RETURN: pw = 10 * am->friendship / 25; break;
    case EFFECT_FRUSTRATION: pw = 10 * (255 - am->friendship) / 25; break;
    case EFFECT_ERUPTION: pw = 150 * am->hp / (am->maxhp ? am->maxhp : 1); if (!pw) pw = 1; break;
    case EFFECT_LOW_KICK: { unsigned w = dex_weight(g, D->transformed ? D->tf_species : dm->species);
        pw = w < 100 ? 20 : w < 250 ? 40 : w < 500 ? 60 : w < 1000 ? 80 : w < 2000 ? 100 : 120; break; }
    case EFFECT_FACADE: if (am->status & (STATUS1_PSN_ANY | STATUS1_BURN | STATUS1_PARALYSIS)) pw *= 2; break;
    case EFFECT_SMELLINGSALT: if (dm->status & STATUS1_PARALYSIS) pw *= 2; break;
    case EFFECT_REVENGE: if (A->turn_dmg && (A->phys_by == t || A->spec_by == t)) pw *= 2; break;
    case EFFECT_ROLLOUT: { int k; for (k = 0; k < 5 - A->rollout && k < 5; k++) pw *= 2; if (A->curled) pw *= 2; break; }
    case EFFECT_FURY_CUTTER: { int k; for (k = 1; k < A->fury; k++) pw *= 2; if (pw > 160) pw = 160; break; }
    case EFFECT_SPIT_UP: pw = 100 * A->stockpile; break;
    case EFFECT_FLINCH_MINIMIZE_HIT: if (D->minimized) pw *= 2; break;
    case EFFECT_GUST: case EFFECT_TWISTER: if (D->semi == 1) pw *= 2; break;
    case EFFECT_EARTHQUAKE: if (D->semi == 2) pw *= 2; break;
    case EFFECT_PURSUIT: if (D->action == ACT_SWITCH && !D->moved) pw *= 2; break;
    case EFFECT_WEATHER_BALL: if (weather(g)) pw *= 2; break;
    default: break;
    }
    if ((m->mv == MOVE_SURF || m->mv == MOVE_WHIRLPOOL) && D->semi == 3) pw *= 2;
    if (A->helping) pw = pw * 15 / 10;
    if (A->charge && m->type == TYPE_ELECTRIC) pw *= 2;
    return pw;
}

/* immunity by ability; returns 1 if the move was absorbed (message shown) */
static int ability_blocks(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    Mon *dm = bmon(g, t);
    int a = abil(g, t);
    if (t == m->at) return 0;
    if (a == ABILITY_SOUNDPROOF && in_list(sound_moves, m->mv)) { ctx(m->at, t); C.scr = t; C.move = (uint16_t)m->mv; bt_msg(g, STRINGID_PKMNSXBLOCKSY); return 1; }
    if (m->md.power == 0 && m->md.effect != EFFECT_THUNDER) {
        /* status moves: only Volt Absorb / Water Absorb style abilities matter for typed status moves (Thunder Wave vs Volt Absorb) */
        if (a == ABILITY_VOLT_ABSORB && m->type == TYPE_ELECTRIC && m->md.effect == EFFECT_PARALYZE) goto absorb;
        return 0;
    }
    if (a == ABILITY_LEVITATE && m->type == TYPE_GROUND) { ctx(m->at, t); C.scr = t; bt_msg(g, STRINGID_PKMNMAKESGROUNDMISS); return 1; }
    if ((a == ABILITY_VOLT_ABSORB && m->type == TYPE_ELECTRIC) || (a == ABILITY_WATER_ABSORB && m->type == TYPE_WATER)) {
    absorb:
        ctx(m->at, t); C.scr = t; C.move = (uint16_t)m->mv;
        if (dm->hp >= dm->maxhp) bt_msg(g, STRINGID_PKMNSXMADEYUSELESS);
        else { heal_hp(g, t, dm->maxhp / 4); bt_msg(g, STRINGID_PKMNRESTOREDHPUSING); }
        return 1;
    }
    if (a == ABILITY_FLASH_FIRE && m->type == TYPE_FIRE && !(dm->status & STATUS1_FREEZE)) {
        ctx(m->at, t); C.scr = t; C.move = (uint16_t)m->mv;
        if (!b->bt[t].flash_fire) { b->bt[t].flash_fire = 1; bt_msg(g, STRINGID_PKMNRAISEDFIREPOWERWITH); }
        else bt_msg(g, STRINGID_PKMNSXMADEYINEFFECTIVE);
        return 1;
    }
    return 0;
}

static void contact_effects(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    int a = abil(g, t), at = m->at;
    if (!(m->md.flags & MF_CONTACT) || !b_alive(g, at) || at == t || b->bt[t].sub_hp) return;
    switch (a) {
    case ABILITY_ROUGH_SKIN:
        hurt(g, at, bmon(g, at)->maxhp / 16);
        ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNHURTSWITH)->hit = at;
        break;
    case ABILITY_STATIC: case ABILITY_POISON_POINT: case ABILITY_FLAME_BODY:
        if (rnd(b, 3) == 0) {
            int st = a == ABILITY_STATIC ? ST_PARALYSIS : a == ABILITY_POISON_POINT ? ST_POISON : ST_BURN;
            if (!status_blocked(g, t, at, st, 0)) {
                Mon *am = bmon(g, at);
                am->status = st == ST_PARALYSIS ? STATUS1_PARALYSIS : st == ST_POISON ? STATUS1_POISON : STATUS1_BURN;
                ctx(at, t); C.scr = t; C.eff = at;
                bt_msg(g, st == ST_PARALYSIS ? STRINGID_PKMNWASPARALYZEDBY : st == ST_POISON ? STRINGID_PKMNPOISONEDBY : STRINGID_PKMNBURNEDBY);
                synchronize(g, at, t, st);
            }
        }
        break;
    case ABILITY_EFFECT_SPORE:
        if (rnd(b, 10) == 0) {
            int st = rnd(b, 3) == 0 ? ST_SLEEP : rnd(b, 2) ? ST_POISON : ST_PARALYSIS;
            if (!status_blocked(g, t, at, st, 0)) {
                Mon *am = bmon(g, at);
                ctx(at, t); C.scr = t; C.eff = at;
                if (st == ST_SLEEP) { am->status = (uint8_t)(rnd(b, 4) + 2); bt_msg(g, STRINGID_PKMNFELLASLEEP); }
                else if (st == ST_POISON) { am->status = STATUS1_POISON; bt_msg(g, STRINGID_PKMNPOISONEDBY); }
                else { am->status = STATUS1_PARALYSIS; bt_msg(g, STRINGID_PKMNWASPARALYZEDBY); }
            }
        }
        break;
    case ABILITY_CUTE_CHARM:
        if (rnd(b, 3) == 0 && b->bt[at].attract_to < 0 && abil(g, at) != ABILITY_OBLIVIOUS) {
            int ga = mon_gender(g->world, bmon(g, at)), gd = mon_gender(g->world, bmon(g, t));
            if (ga != 2 && gd != 2 && ga != gd) { b->bt[at].attract_to = (int8_t)t; ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNSXINFATUATEDY); }
        }
        break;
    default: break;
    }
}

static int faint_check_one(Game *g, int t, int at);

/* secondary effect of a damaging move on target t (or the attacker). primary: always (100% moves) */
static void secondary(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    int e = m->md.effect, at = m->at, ch = m->md.sec_chance, he, p;
    Mon *dm = bmon(g, t);
    if (abil(g, at) == ABILITY_SERENE_GRACE) ch *= 2;
    /* effects on the target need it alive, without substitute, and no Shield Dust */
    {
        int tgt_ok = b_alive(g, t) && !b->bt[t].sub_hp && abil(g, t) != ABILITY_SHIELD_DUST;
        int roll = ch == 0 || rnd(b, 100) < ch;
        switch (e) {
        case EFFECT_POISON_HIT: case EFFECT_POISON_TAIL: if (tgt_ok && roll) give_status(g, at, t, ST_POISON, 0); break;
        case EFFECT_POISON_FANG: if (tgt_ok && roll) give_status(g, at, t, ST_TOXIC, 0); break;
        case EFFECT_TWINEEDLE: break;                                            /* per hit */
        case EFFECT_BURN_HIT: case EFFECT_BLAZE_KICK: if (tgt_ok && roll) give_status(g, at, t, ST_BURN, 0); break;
        case EFFECT_FREEZE_HIT: if (tgt_ok && roll) give_status(g, at, t, ST_FREEZE, 0); break;
        case EFFECT_PARALYZE_HIT: case EFFECT_THUNDER: if (tgt_ok && roll) give_status(g, at, t, ST_PARALYSIS, 0); break;
        case EFFECT_SECRET_POWER: if (tgt_ok && roll) give_status(g, at, t, ST_PARALYSIS, 0); break;
        case EFFECT_TRI_ATTACK: if (tgt_ok && roll) { int r = rnd(b, 3); give_status(g, at, t, r == 0 ? ST_BURN : r == 1 ? ST_FREEZE : ST_PARALYSIS, 0); } break;
        case EFFECT_FLINCH_HIT: case EFFECT_FLINCH_MINIMIZE_HIT: case EFFECT_TWISTER: case EFFECT_SKY_ATTACK:
            if (tgt_ok && roll && abil(g, t) != ABILITY_INNER_FOCUS) b->bt[t].flinch = 1;
            break;
        case EFFECT_CONFUSE_HIT: if (tgt_ok && roll) confuse(g, at, t, 0); break;
        case EFFECT_ATTACK_DOWN_HIT: case EFFECT_DEFENSE_DOWN_HIT: case EFFECT_SPEED_DOWN_HIT: case EFFECT_SPECIAL_ATTACK_DOWN_HIT:
        case EFFECT_SPECIAL_DEFENSE_DOWN_HIT: case EFFECT_ACCURACY_DOWN_HIT: case EFFECT_EVASION_DOWN_HIT:
            if (tgt_ok && roll) stat_change(g, t, e - EFFECT_ATTACK_DOWN_HIT + 1, -1, at, 1);
            break;
        case EFFECT_THAW_HIT: break;
        default: break;
        }
        /* thawing a frozen target with a fire move */
        if (b_alive(g, t) && (dm->status & STATUS1_FREEZE) && m->type == TYPE_FIRE && m->dmg) { dm->status = 0; ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNWASDEFROSTED); }
        /* effects on the attacker */
        if (b_alive(g, at)) switch (e) {
        case EFFECT_DEFENSE_UP_HIT: if (roll) stat_change(g, at, STAT_DEF, 1, at, 1); break;
        case EFFECT_ATTACK_UP_HIT: if (roll) stat_change(g, at, STAT_ATK, 1, at, 1); break;
        case EFFECT_ALL_STATS_UP_HIT: if (roll) { int s; for (s = 1; s <= 5; s++) stat_change(g, at, s, 1, at, 1); } break;
        case EFFECT_SUPERPOWER: stat_change(g, at, STAT_ATK, -1, at, 1); stat_change(g, at, STAT_DEF, -1, at, 1); break;
        case EFFECT_OVERHEAT: stat_change(g, at, STAT_SPATK, -2, at, 1); break;
        default: break;
        }
    }
    /* King's Rock */
    he = hold(g, at, &p);
    if (he == HOLD_EFFECT_FLINCH && (m->md.flags & MF_KINGS_ROCK) && b_alive(g, t) && !b->bt[t].sub_hp && rnd(b, 100) < p && abil(g, t) != ABILITY_INNER_FOCUS)
        b->bt[t].flinch = 1;
}

/* one strike of a damaging move against t; returns 0 if it missed / had no effect */
static int strike(Game *g, MoveCtx *m, int t, int fixed)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[m->at];
    int dmg, pw, f, flags = 0;
    Mon *am = bmon(g, m->at), *dm = bmon(g, t);
    m->crit = 0; m->eff_flags = 0;
    /* immunity check also applies to fixed-damage moves */
    type_mod(g, t, m->type, 100, &flags);
    if (m->type == TYPE_MYSTERY) flags = 0;
    if ((flags & 1) && !(b->bt[t].foresight && (m->type == TYPE_NORMAL || m->type == TYPE_FIGHTING))) {
        ctx(m->at, t); bt_msg(g, STRINGID_ITDOESNTAFFECT); return 0;
    }
    if (abil(g, t) == ABILITY_WONDER_GUARD && !(flags & 2) && m->type != TYPE_MYSTERY && m->mv != MOVE_STRUGGLE && fixed < 0 && m->md.power) {
        ctx(m->at, t); C.scr = t; bt_msg(g, STRINGID_AVOIDEDDAMAGE); return 0;
    }
    if (fixed >= 0) {
        dmg = fixed;
    } else {
        pw = move_power(g, m, t);
        m->crit = crit_roll(g, m, t);
        dmg = base_damage(g, m->at, t, m->mv, pw, m->type, m->crit, m->explosion);
        if (m->crit) dmg *= 2;
        if (m->mv == MOVE_STRUGGLE) { /* typeless */ }
        else {
            if (has_type(g, m->at, m->type)) dmg = dmg * 15 / 10;
            dmg = type_mod(g, t, m->type, dmg, &f);
            m->eff_flags = f;
        }
        dmg = dmg * (100 - rnd(b, 16)) / 100;
        if (dmg < 1) dmg = 1;
        if (m->mv == MOVE_STRUGGLE) m->eff_flags = 0;
    }
    (void)am; (void)dm; (void)A;
    {
        int lost = deal(g, m, t, dmg);
        BtEvent *e = &b->ev[b->nev - 1];
        e->sound = fixed >= 0 ? SE_EFF : (m->eff_flags & 2) ? SE_SUPER : (m->eff_flags & 4) ? SE_NOT_EFF : SE_EFF;
        if (lost >= 0) msg_eff(g, m, t); else m->dmg = 0;
        b->bt[t].last_hit_move = (uint16_t)m->mv;
    }
    return 1;
}

/* ---- targets -------------------------------------------------------------------------------------- */

static int redirect(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    int fs = side_of(m->at) ^ 1, k;
    if (m->md.target != MT_SELECTED && m->md.target != MT_RANDOM && m->md.target != MT_DEPENDS) return t;
    if (side_of(t) != side_of(m->at) && b->side[fs].follow_me && b_alive(g, b->side[fs].follow_by)) return b->side[fs].follow_by;
    if (b->dbl && m->type == TYPE_ELECTRIC)
        for (k = 0; k < 4; k++) if (k != m->at && b_alive(g, k) && abil(g, k) == ABILITY_LIGHTNING_ROD && k != t) return k;
    return t;
}

static int collect_targets(Game *g, MoveCtx *m, int sel, int *out)
{
    Battle *b = &g->bt;
    int n = 0, k, at = m->at;
    switch (m->md.target) {
    case MT_USER: case MT_USER_OR_SEL: out[n++] = at; break;
    case MT_BOTH:
        for (k = at ^ 1; k < 4; k += 2) if (b_alive(g, k)) out[n++] = k;
        if (!b->dbl) { n = 0; out[n++] = at ^ 1; }
        break;
    case MT_FOES_ALLY:
        for (k = 0; k < 4; k++) if (k != at && b_alive(g, k)) out[n++] = k;
        break;
    case MT_OPP_FIELD: out[n++] = foe_of(g, at); break;
    case MT_RANDOM: {
        int c[2], nc = 0;
        for (k = at ^ 1; k < 4; k += 2) if (b_alive(g, k)) c[nc++] = k;
        out[n++] = redirect(g, m, nc ? c[rnd(b, nc)] : at ^ 1);
        break; }
    default:
        if (sel < 0 || sel > 3 || sel == at || !b_alive(g, sel)) {
            if (sel >= 0 && sel < 4 && sel != at && side_of(sel) == side_of(at) && b->dbl) sel = foe_of(g, at);   /* fainted ally */
            else sel = foe_of(g, at);
        }
        out[n++] = redirect(g, m, sel);
        break;
    }
    return n;
}

int bt_needs_target(Game *g, int b, unsigned move)
{
    (void)b;
    MoveData md;
    if (!g->bt.dbl || bmove(g, move, &md)) return 0;
    return md.target == MT_SELECTED;
}
int bt_default_target(Game *g, int b, unsigned move) { (void)move; return foe_of(g, b); }

/* ---- fainting --------------------------------------------------------------------------------------- */

static void award_exp(Game *g, int foe_battler);

static int faint_check_one(Game *g, int t, int at)
{
    Battle *b = &g->bt;
    Battler *D = &b->bt[t];
    BtEvent *e;
    if (!b_in(g, t) || bmon(g, t)->hp || D->moved == 2) return 0;
    D->moved = 2;                                                     /* fainted marker for this turn */
    ctx(t, t);
    e = bt_msg(g, STRINGID_TARGETFAINTED); e->sound = SE_FAINT; e->cry = 0;
    if (side_of(t) == 0) {
        Mon *m = bmon(g, t);
        m->friendship = (uint8_t)(m->friendship > 0 ? m->friendship - 1 : 0);
        { int k; for (k = 0; k < 6; k++) b->participated[k][D->party] = 0; }
    } else award_exp(g, t);
    /* Destiny Bond / Grudge of the fainted mon */
    if (at >= 0 && at != t && b_alive(g, at) && side_of(at) != side_of(t)) {
        if (D->destiny) {
            hurt(g, at, bmon(g, at)->hp);
            ctx(at, t); bt_msg(g, STRINGID_PKMNTOOKFOE);
            faint_check_one(g, at, -1);
        }
        if (D->grudge && b->bt[at].last_move) {
            uint16_t *mv = b_moves(g, at); uint8_t *pp = b_pp(g, at); int k;
            for (k = 0; k < 4; k++) if (mv[k] == b->bt[at].last_move) { pp[k] = 0; ctx(at, t); buf_move(g, 0, mv[k]); bt_msg(g, STRINGID_PKMNLOSTPPGRUDGE); }
        }
    }
    return 1;
}

static void faint_checks(Game *g, int at)
{
    int k;
    for (k = 0; k < 4; k++) if (k != at) faint_check_one(g, k, at);
    if (at >= 0) faint_check_one(g, at, -1);
}

/* side has a mon left that can fight */
int side_can_fight(Game *g, int side)
{
    int k, n = party_count(g, side);
    for (k = 0; k < n; k++) { Mon *m = party_mon(g, side, k); if (m->hp && !m->is_egg && m->species) return 1; }
    return 0;
}

static int battle_over(Game *g) { return g->bt.outcome >= 0 || !side_can_fight(g, 0) || !side_can_fight(g, 1); }

/* ---- switching out ------------------------------------------------------------------------------------ */

static void unmimic(Game *g, int b)
{
    Battler *x = &g->bt.bt[b];
    Mon *m = bmon(g, b);
    int k;
    if (x->transformed) return;
    for (k = 0; k < 4; k++) if (x->mimicked & (1 << k)) { m->moves[k] = x->mimic_move[k]; m->pp[k] = x->tf_pp[k]; }
    x->mimicked = 0;
}

/* battler leaves the field (switch, faint, battle end) */
void bt_leave(Game *g, int b)
{
    Battle *bb = &g->bt;
    int k;
    if (!bb->bt[b].in) return;
    unmimic(g, b);
    if (abil(g, b) == ABILITY_NATURAL_CURE && bmon(g, b)->hp) bmon(g, b)->status = 0;
    for (k = 0; k < 4; k++) {
        Battler *o = &bb->bt[k];
        if (k == b) continue;
        if (o->wrap_by == b) { o->wrap = 0; o->wrap_by = -1; }
        if (o->seeded_by == b) { /* keeps sapping for the position */ }
        if (o->attract_to == b) o->attract_to = -1;
        if (o->mean_look_by == b) o->mean_look_by = -1;
        if (o->lockon_on == b) { o->lockon = 0; o->lockon_on = -1; }
    }
    if (bb->side[side_of(b)].follow_by == b) bb->side[side_of(b)].follow_me = 0;
}

/* ---- the move itself ------------------------------------------------------------------------------------ */

static void execute_move(Game *g, int at, unsigned mv, int sel, int calling);

static void used_msg(Game *g, int at, unsigned mv)
{
    ctx(at, at); C.move = (uint16_t)mv;
    bt_say(g, "{A} setzt {M} ein!", "{A} used {M}!");
}

static void fail(Game *g, int at) { ctx(at, at); bt_msg(g, STRINGID_BUTITFAILED); }

static unsigned random_callable(Game *g, int at, const uint16_t *ban, int from_party)
{
    Battle *b = &g->bt;
    uint16_t c[24]; int n = 0, k, j;
    if (from_party) {
        int side = side_of(at), np = party_count(g, side);
        for (k = 0; k < np; k++) {
            Mon *m = party_mon(g, side, k);
            if (k == b->bt[at].party || !m->species || m->is_egg) continue;
            for (j = 0; j < 4; j++) if (m->moves[j] && !in_list(ban, m->moves[j]) && n < 24) c[n++] = m->moves[j];
        }
        return n ? c[rnd(b, n)] : 0;
    }
    for (k = 0; k < 400; k++) {
        unsigned mv = (unsigned)rnd(b, 354) + 1;
        if (!in_list(ban, mv)) return mv;
    }
    return MOVE_TACKLE;
}

static void heal_frac(Game *g, int t, int num, int den, int sid_ok)
{
    Mon *m = bmon(g, t);
    ctx(t, t);
    if (m->hp >= m->maxhp) { bt_msg(g, STRINGID_PKMNHPFULL); return; }
    heal_hp(g, t, m->maxhp * num / den);
    bt_msg(g, sid_ok);
}

static int stat_effect_index(int e, int *delta)
{
    if (e >= EFFECT_ATTACK_UP && e <= EFFECT_EVASION_UP) { *delta = 1; return e - EFFECT_ATTACK_UP + 1; }
    if (e >= EFFECT_ATTACK_DOWN && e <= EFFECT_EVASION_DOWN) { *delta = -1; return e - EFFECT_ATTACK_DOWN + 1; }
    if (e >= EFFECT_ATTACK_UP_2 && e <= EFFECT_EVASION_UP_2) { *delta = 2; return e - EFFECT_ATTACK_UP_2 + 1; }
    if (e >= EFFECT_ATTACK_DOWN_2 && e <= EFFECT_EVASION_DOWN_2) { *delta = -2; return e - EFFECT_ATTACK_DOWN_2 + 1; }
    return 0;
}

static int is_damaging(const MoveData *md)
{
    switch (md->effect) {
    case EFFECT_LEVEL_DAMAGE: case EFFECT_SONICBOOM: case EFFECT_DRAGON_RAGE: case EFFECT_PSYWAVE: case EFFECT_SUPER_FANG:
    case EFFECT_COUNTER: case EFFECT_MIRROR_COAT: case EFFECT_ENDEAVOR: case EFFECT_OHKO: case EFFECT_PRESENT: case EFFECT_BEAT_UP:
        return 1;
    case EFFECT_BIDE: case EFFECT_FUTURE_SIGHT: return 0;
    }
    return md->power > 0;
}

/* Fixed damage, or -1 for normal damage calculation. -2: the move fails. */
static int fixed_damage(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    Mon *am = bmon(g, m->at), *dm = bmon(g, t);
    Battler *A = &b->bt[m->at];
    switch (m->md.effect) {
    case EFFECT_SONICBOOM: return 20;
    case EFFECT_DRAGON_RAGE: return 40;
    case EFFECT_LEVEL_DAMAGE: return am->level;
    case EFFECT_PSYWAVE: { int d = am->level * (rnd(b, 11) * 10 + 50) / 100; return d < 1 ? 1 : d; }
    case EFFECT_SUPER_FANG: return dm->hp / 2 ? dm->hp / 2 : 1;
    case EFFECT_ENDEAVOR: return dm->hp > am->hp ? dm->hp - am->hp : -2;
    case EFFECT_COUNTER: return A->phys_dmg && A->phys_by >= 0 && side_of(A->phys_by) != side_of(m->at) ? A->phys_dmg * 2 : -2;
    case EFFECT_MIRROR_COAT: return A->spec_dmg && A->spec_by >= 0 && side_of(A->spec_by) != side_of(m->at) ? A->spec_dmg * 2 : -2;
    default: return -1;
    }
}

static void steal_item(Game *g, int at, int t, int knock)
{
    Battle *b = &g->bt;
    Mon *am = bmon(g, at), *dm = bmon(g, t);
    if (!b_alive(g, at) || !dm->item || b->bt[t].sub_hp) return;
    if (abil(g, t) == ABILITY_STICKY_HOLD) { ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNSXMADEYINEFFECTIVE); return; }
    if (item_hold(g, dm->item, NULL) == 0 && dm->item >= 121 && dm->item <= 132) return;     /* mail */
    if (knock) {
        ctx(at, t); C.item = dm->item; bt_msg(g, STRINGID_PKMNKNOCKEDOFF);
        b->used_held[side_of(t)][b->bt[t].party] = 0;
        dm->item = 0;                                     /* FR: knocked-off items come back after battle */
        b->used_held[side_of(t)][b->bt[t].party] = 0;
        return;
    }
    if (am->item || (b->trainer && side_of(at) == 1)) return;
    if (side_of(at) == 0 && b->trainer == 0 && 0) return;
    am->item = dm->item; dm->item = 0;
    ctx(at, t); C.item = am->item; bt_msg(g, STRINGID_PKMNSTOLEITEM);
}

static void do_status_move(Game *g, MoveCtx *m, int t);

static void execute_move(Game *g, int at, unsigned mv, int sel, int calling)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[at];
    Mon *am = bmon(g, at);
    MoveCtx m;
    int tg[4], nt, k, e, total = 0, hit_any = 0;
    memset(&m, 0, sizeof m);
    m.at = at; m.mv = mv; m.calling = calling;
    if (bmove(g, mv, &m.md)) return;
    e = m.md.effect;
    m.type = m.md.type;
    if (e == EFFECT_HIDDEN_POWER) hidden_power(am, &m.type, &m.power), m.md.power = (uint8_t)m.power;
    if (e == EFFECT_WEATHER_BALL) { int w = weather(g); m.type = w == 1 ? TYPE_WATER : w == 2 ? TYPE_FIRE : w == 3 ? TYPE_ROCK : w == 4 ? TYPE_ICE : TYPE_NORMAL; }
    if (mv == MOVE_STRUGGLE) m.type = TYPE_MYSTERY + 100;                  /* typeless: no STAB, no effectiveness */
    A->last_move = (uint16_t)mv;
    if (side_of(at) == 0 && 0) return;

    /* Damp stops Explosion / Selfdestruct */
    if (e == EFFECT_EXPLOSION) {
        int d = ability_on_field(g, ABILITY_DAMP);
        if (d) { ctx(at, d - 1); C.scr = d - 1; C.move = (uint16_t)mv; bt_msg(g, STRINGID_PKMNPREVENTSUSAGE); return; }
    }

    /* two-turn moves: charge turn */
    if (is_two_turn(e) && A->charge_move != mv) {
        if (!(e == EFFECT_SOLAR_BEAM && weather(g) == 2)) {
            int sid = e == EFFECT_RAZOR_WIND ? STRINGID_PKMNWHIPPEDWHIRLWIND : e == EFFECT_SOLAR_BEAM ? STRINGID_PKMNTOOKSUNLIGHT :
                      e == EFFECT_SKULL_BASH ? STRINGID_PKMNLOWEREDHEAD : e == EFFECT_SKY_ATTACK ? STRINGID_PKMNISGLOWING :
                      mv == MOVE_DIG ? STRINGID_PKMNDUGHOLE : mv == MOVE_DIVE ? STRINGID_PKMNHIDUNDERWATER : mv == MOVE_BOUNCE ? STRINGID_PKMNSPRANGUP : STRINGID_PKMNFLEWHIGH;
            A->charge_move = (uint16_t)mv;
            A->act_target = sel;
            if (e == EFFECT_SEMI_INVULNERABLE) A->semi = (uint8_t)(mv == MOVE_DIG ? 2 : mv == MOVE_DIVE ? 3 : 1);
            ctx(at, at); bt_msg(g, sid);
            if (e == EFFECT_SKULL_BASH) stat_change(g, at, STAT_DEF, 1, at, 1);
            return;
        }
    }
    if (A->charge_move == mv) { A->charge_move = 0; A->semi = 0; }

    /* Snatch */
    if (m.md.flags & MF_SNATCH) {
        for (k = 0; k < 4; k++) if (k != at && b_alive(g, k) && b->bt[k].snatch) {
            b->bt[k].snatch = 0;
            ctx(k, k); C.scr = at; bt_msg(g, STRINGID_PKMNSNATCHEDMOVE);
            execute_move(g, k, mv, at, 1);
            return;
        }
    }

    if (e == EFFECT_EXPLOSION) { hurt(g, at, am->hp); m.explosion = 1; }

    nt = collect_targets(g, &m, sel, tg);

    /* moves that do not deal damage */
    if (!is_damaging(&m.md)) {
        int t = tg[0];
        if (m.md.target == MT_BOTH || m.md.target == MT_FOES_ALLY) {
            for (k = 0; k < nt; k++) do_status_move(g, &m, tg[k]);
        } else do_status_move(g, &m, t);
        faint_checks(g, at);
        return;
    }

    /* Magnitude roll / Present */
    if (e == EFFECT_MAGNITUDE) {
        int r = rnd(b, 100), mag;
        static const int pw[7] = { 10, 30, 50, 70, 90, 110, 150 };
        mag = r < 5 ? 4 : r < 15 ? 5 : r < 35 ? 6 : r < 65 ? 7 : r < 85 ? 8 : r < 95 ? 9 : 10;
        m.md.power = (uint8_t)pw[mag - 4];
        ctx(at, at); buf_num(g, 0, mag); bt_msg(g, STRINGID_MAGNITUDESTRENGTH);
    }
    if (e == EFFECT_BRICK_BREAK) {
        BtSide *s = &b->side[side_of(tg[0])];
        if (s->reflect || s->light_screen) { s->reflect = s->light_screen = 0; ctx(at, tg[0]); bt_msg(g, STRINGID_THEWALLSHATTERED); }
    }

    for (k = 0; k < nt; k++) {
        int t = tg[k], hits = 1, h, fixed, landed = 0;
        Battler *D = &b->bt[t];
        if (!b_alive(g, t) && t != at) {
            if (nt == 1) { ctx(at, t); bt_msg(g, STRINGID_BUTITFAILED); }
            continue;
        }
        if ((m.md.flags & MF_PROTECT) && D->protect && t != at) { ctx(at, t); bt_msg(g, STRINGID_PKMNPROTECTEDITSELF); continue; }
        if (e == EFFECT_DREAM_EATER && (!(bmon(g, t)->status & STATUS1_SLEEP) || D->sub_hp)) { ctx(at, t); bt_msg(g, STRINGID_PKMNWASNTAFFECTED); continue; }
        if (e == EFFECT_FAKE_OUT && A->turn_in > 1) { fail(g, at); continue; }
        if (e == EFFECT_SNORE && !(am->status & STATUS1_SLEEP)) { fail(g, at); continue; }
        if (e == EFFECT_SPIT_UP && !A->stockpile) { ctx(at, at); bt_msg(g, STRINGID_FAILEDTOSPITUP); continue; }
        if (!accuracy_hits(g, &m, t)) {
            ctx(at, t);
            bt_msg(g, D->semi || nt > 1 ? STRINGID_PKMNAVOIDEDATTACK : STRINGID_ATTACKMISSED);
            if (e == EFFECT_RECOIL_IF_MISS && b_alive(g, at)) {
                int d = base_damage(g, at, t, mv, m.md.power, m.type, 0, 0) / 2, f;
                d = type_mod(g, t, m.type, d, &f);
                if (d > am->maxhp / 2) d = am->maxhp / 2;
                hurt(g, at, d);
                ctx(at, at); bt_msg(g, STRINGID_PKMNCRASHED)->hit = at;
            }
            if (e == EFFECT_ROLLOUT) A->rollout = 0;
            if (e == EFFECT_FURY_CUTTER) A->fury = 0;
            continue;
        }
        if (ability_blocks(g, &m, t)) continue;
        if (e == EFFECT_OHKO) {
            Mon *dm = bmon(g, t);
            int f;
            type_mod(g, t, m.type, 100, &f);
            if (f & 1) { ctx(at, t); bt_msg(g, STRINGID_ITDOESNTAFFECT); continue; }
            if (abil(g, t) == ABILITY_STURDY) { ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNPROTECTEDBY); continue; }
            if (dm->level > am->level || rnd(b, 100) >= m.md.accuracy + am->level - dm->level) {
                ctx(at, t); bt_msg(g, dm->level > am->level ? STRINGID_PKMNUNAFFECTED : STRINGID_ATTACKMISSED); continue;
            }
            deal(g, &m, t, dm->hp);
            ctx(at, t); bt_msg(g, STRINGID_ONEHITKO);
            hit_any = 1;
            continue;
        }
        if (e == EFFECT_PRESENT) {
            int r = rnd(b, 10);
            if (r < 2) {
                Mon *dm = bmon(g, t);
                ctx(at, t);
                if (dm->hp >= dm->maxhp) { bt_msg(g, STRINGID_PKMNHPFULL); continue; }
                heal_hp(g, t, dm->maxhp / 4); ctx(t, t); bt_msg(g, STRINGID_PKMNREGAINEDHEALTH); continue;
            }
            m.md.power = (uint8_t)(r < 6 ? 40 : r < 9 ? 80 : 120);
        }
        fixed = fixed_damage(g, &m, t);
        if (fixed == -2) { fail(g, at); continue; }
        if (e == EFFECT_MULTI_HIT) { int r = rnd(b, 8); hits = r < 3 ? 2 : r < 6 ? 3 : r == 6 ? 4 : 5; }
        else if (e == EFFECT_DOUBLE_HIT || e == EFFECT_TWINEEDLE) hits = 2;
        else if (e == EFFECT_TRIPLE_KICK) hits = 3;
        if (e == EFFECT_BEAT_UP) {
            int side = side_of(at), np = party_count(g, side), j;
            SpeciesData ds; species_data(g->world, bmon(g, t)->species, &ds);
            for (j = 0; j < np && b_alive(g, t); j++) {
                Mon *pm = party_mon(g, side, j);
                SpeciesData ps;
                int d;
                if (!pm->hp || pm->status || pm->is_egg || species_data(g->world, pm->species, &ps)) continue;
                { uint8_t nm[16]; mon_name(g->world, pm, nm); ctx(at, t); buf_text(0, nm); bt_msg(g, STRINGID_PKMNATTACK); }
                d = (2 * pm->level / 5 + 2) * 10 * ps.base[1] / (ds.base[2] ? ds.base[2] : 1) / 50 + 2;
                d = d * (100 - rnd(b, 16)) / 100;
                if (strike(g, &m, t, d)) landed++;
                total += m.dmg;
            }
            if (!landed) fail(g, at);
            hit_any |= landed > 0;
            continue;
        }
        for (h = 0; h < hits && b_alive(g, t); h++) {
            if (e == EFFECT_TRIPLE_KICK) { m.md.power = (uint8_t)(10 * (h + 1)); if (h && !accuracy_hits(g, &m, t)) break; }
            if (!strike(g, &m, t, fixed)) { if (!h) landed = -1; break; }
            landed++;
            total += m.dmg;
            if (e == EFFECT_TWINEEDLE && b_alive(g, t) && !D->sub_hp && rnd(b, 100) < m.md.sec_chance * (abil(g, at) == ABILITY_SERENE_GRACE ? 2 : 1))
                give_status(g, at, t, ST_POISON, 0);
            if (m.dmg && h + 1 < hits) contact_effects(g, &m, t);
            if (!b_alive(g, at)) { h++; break; }
        }
        if (landed <= 0) { if (e == EFFECT_ROLLOUT) A->rollout = 0; continue; }
        hit_any = 1;
        if (hits > 1) { ctx(at, t); buf_num(g, 0, h); bt_msg(g, STRINGID_HITXTIMES); }
        if (m.dmg || m.any_hit || 1) {
            if (D->rage && 0) {}
            secondary(g, &m, t);
            contact_effects(g, &m, t);
            if (e == EFFECT_THIEF) steal_item(g, at, t, 0);
            if (e == EFFECT_KNOCK_OFF) steal_item(g, at, t, 1);
            if (e == EFFECT_SMELLINGSALT && b_alive(g, t) && (bmon(g, t)->status & STATUS1_PARALYSIS)) { bmon(g, t)->status = 0; ctx(at, t); bt_msg(g, STRINGID_PKMNHEALEDPARALYSIS); }
            if (e == EFFECT_TRAP && b_alive(g, t) && !D->sub_hp && !D->wrap) {
                D->wrap = (uint8_t)(rnd(b, 4) + 3); D->wrap_by = (int8_t)at; D->wrap_move = (uint16_t)mv;
                ctx(at, t);
                bt_msg(g, mv == MOVE_BIND ? STRINGID_PKMNSQUEEZEDBYBIND : mv == MOVE_WHIRLPOOL ? STRINGID_PKMNTRAPPEDINVORTEX :
                          mv == MOVE_CLAMP ? STRINGID_PKMNCLAMPED : mv == MOVE_SAND_TOMB ? STRINGID_PKMNTRAPPEDBYSANDTOMB :
                          mv == MOVE_FIRE_SPIN ? STRINGID_PKMNTRAPPEDINVORTEX : STRINGID_PKMNWRAPPEDBY);
            }
            if ((e == EFFECT_ABSORB || e == EFFECT_DREAM_EATER) && b_alive(g, at) && m.dmg > 0) {
                int d = total / 2 ? total / 2 : 1;
                ctx(at, t);
                if (abil(g, t) == ABILITY_LIQUID_OOZE) { hurt(g, at, d); bt_msg(g, STRINGID_ITSUCKEDLIQUIDOOZE)->hit = at; }
                else { heal_hp(g, at, d); bt_msg(g, e == EFFECT_DREAM_EATER ? STRINGID_PKMNDREAMEATEN : STRINGID_PKMNENERGYDRAINED); }
            }
            if (e == EFFECT_PAY_DAY && side_of(at) == 0) { b->pay_day += 5 * am->level; ctx(at, t); bt_msg(g, STRINGID_COINSSCATTERED); }
            item_check(g, t, 1);
        }
    }

    /* after all targets */
    if (hit_any && b_alive(g, at)) {
        int he, p;
        if ((e == EFFECT_RECOIL || e == EFFECT_DOUBLE_EDGE || mv == MOVE_STRUGGLE) && total > 0 && (abil(g, at) != ABILITY_ROCK_HEAD || mv == MOVE_STRUGGLE)) {
            int d = e == EFFECT_DOUBLE_EDGE ? total / 3 : total / 4;
            if (mv == MOVE_STRUGGLE) d = total / 4;
            hurt(g, at, d ? d : 1);
            ctx(at, at); bt_msg(g, STRINGID_PKMNHITWITHRECOIL)->hit = at;
        }
        if (e == EFFECT_RAPID_SPIN) {
            BtSide *s = &b->side[side_of(at)];
            if (A->wrap) { ctx(at, A->wrap_by >= 0 ? A->wrap_by : at); buf_move(g, 0, A->wrap_move); bt_msg(g, STRINGID_PKMNGOTFREE); A->wrap = 0; A->wrap_by = -1; }
            if (A->seeded_by >= 0) { A->seeded_by = -1; ctx(at, at); bt_msg(g, STRINGID_PKMNSHEDLEECHSEED); }
            if (s->spikes) { s->spikes = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNBLEWAWAYSPIKES); }
        }
        if (e == EFFECT_RECHARGE) A->recharge = 2;
        if (e == EFFECT_RAMPAGE && !A->lock) { A->lock = (uint8_t)(rnd(b, 2) + 2); A->lock_move = (uint16_t)mv; }
        if (e == EFFECT_UPROAR && !A->uproar) { A->uproar = (uint8_t)(rnd(b, 4) + 2); A->lock_move = (uint16_t)mv; ctx(at, at); bt_msg(g, STRINGID_PKMNCAUSEDUPROAR); }
        if (e == EFFECT_SPIT_UP) { A->stg[STAT_DEF] = (int8_t)(A->stg[STAT_DEF]); A->stockpile = 0; }
        he = hold(g, at, &p);
        if (he == HOLD_EFFECT_SHELL_BELL && total > 0 && am->hp < am->maxhp) {
            heal_hp(g, at, total / p ? total / p : 1);
            ctx(at, at); C.item = am->item; C.scr = at; bt_msg(g, STRINGID_PKMNSITEMRESTOREDHPALITTLE);
        }
        item_check(g, at, 1);
    }
    if (e == EFFECT_ROLLOUT) {
        if (!hit_any) A->rollout = 0;
        else { if (!A->rollout) { A->rollout = 5; A->lock_move = (uint16_t)mv; } A->rollout--; }
    }
    if (e == EFFECT_FURY_CUTTER) { if (hit_any) { if (A->fury < 5) A->fury++; } else A->fury = 0; }
    if (e == EFFECT_RAMPAGE && !hit_any && A->lock) A->lock = 0;
    faint_checks(g, at);
}

/* ---- status moves ---------------------------------------------------------------------------------- */

static int blocked_by_sub(Game *g, MoveCtx *m, int t)
{
    if (t != m->at && g->bt.bt[t].sub_hp) { fail(g, m->at); return 1; }
    return 0;
}

/* common checks for a move aimed at another battler: protect, magic coat, accuracy */
static int status_hits(Game *g, MoveCtx *m, int *t)
{
    Battle *b = &g->bt;
    Battler *D = &b->bt[*t];
    if (*t == m->at) return 1;
    if (!b_alive(g, *t)) { fail(g, m->at); return 0; }
    if ((m->md.flags & MF_PROTECT) && D->protect) { ctx(m->at, *t); bt_msg(g, STRINGID_PKMNPROTECTEDITSELF); return 0; }
    if ((m->md.flags & MF_MAGIC_COAT) && D->magic_coat && !m->calling) {
        int o = m->at;
        D->magic_coat = 0;
        ctx(*t, o); C.scr = *t; C.move = (uint16_t)m->mv; bt_msg(g, STRINGID_PKMNMOVEBOUNCED);
        m->at = *t; *t = o;
        m->calling = 1;
        return 2;
    }
    if (!accuracy_hits(g, m, *t)) { ctx(m->at, *t); bt_msg(g, STRINGID_ATTACKMISSED); return 0; }
    if (ability_blocks(g, m, *t)) return 0;
    return 1;
}

static void do_status_move(Game *g, MoveCtx *m, int t)
{
    Battle *b = &g->bt;
    int at = m->at, e = m->md.effect, st, delta, k;
    Battler *A, *D;
    Mon *am, *dm;
    if (m->md.target != MT_USER && m->md.target != MT_OPP_FIELD && e != EFFECT_PERISH_SONG && e != EFFECT_HAZE && e != EFFECT_HEAL_BELL &&
        e != EFFECT_TEETER_DANCE && e != EFFECT_RAIN_DANCE && e != EFFECT_SUNNY_DAY && e != EFFECT_SANDSTORM && e != EFFECT_HAIL &&
        e != EFFECT_COUNTER && e != EFFECT_MIRROR_COAT && e != EFFECT_HELPING_HAND && e != EFFECT_FUTURE_SIGHT && e != EFFECT_BIDE) {
        int r = status_hits(g, m, &t);
        if (!r) return;
        at = m->at;
    }
    A = &b->bt[at]; D = &b->bt[t]; am = bmon(g, at); dm = bmon(g, t);
    if ((st = stat_effect_index(e, &delta))) {
        if (delta > 0) stat_change(g, at, st, delta, at, 0);
        else if (!blocked_by_sub(g, m, t)) stat_change(g, t, st, delta, at, 0);
        return;
    }
    switch (e) {
    case EFFECT_SLEEP: if (!blocked_by_sub(g, m, t)) give_status(g, at, t, ST_SLEEP, 1); break;
    case EFFECT_POISON: if (!blocked_by_sub(g, m, t)) give_status(g, at, t, ST_POISON, 1); break;
    case EFFECT_TOXIC: if (!blocked_by_sub(g, m, t)) give_status(g, at, t, ST_TOXIC, 1); break;
    case EFFECT_WILL_O_WISP: if (!blocked_by_sub(g, m, t)) give_status(g, at, t, ST_BURN, 1); break;
    case EFFECT_PARALYZE: {
        int f;
        if (m->mv == MOVE_THUNDER_WAVE) { type_mod(g, t, m->type, 100, &f); if (f & 1) { ctx(at, t); bt_msg(g, STRINGID_ITDOESNTAFFECT); break; } }
        if (!blocked_by_sub(g, m, t)) give_status(g, at, t, ST_PARALYSIS, 1);
        break; }
    case EFFECT_CONFUSE: if (!blocked_by_sub(g, m, t)) confuse(g, at, t, 1); break;
    case EFFECT_SWAGGER: case EFFECT_FLATTER:
        if (blocked_by_sub(g, m, t)) break;
        stat_change(g, t, e == EFFECT_SWAGGER ? STAT_ATK : STAT_SPATK, e == EFFECT_SWAGGER ? 2 : 1, at, 0);
        confuse(g, at, t, 1);
        break;
    case EFFECT_TEETER_DANCE:
        if (t == at || !b_alive(g, t)) break;
        if (D->protect) { ctx(at, t); bt_msg(g, STRINGID_PKMNPROTECTEDITSELF); break; }
        if (D->sub_hp || !accuracy_hits(g, m, t)) { ctx(at, t); bt_msg(g, STRINGID_ATTACKMISSED); break; }
        confuse(g, at, t, 1);
        break;
    case EFFECT_ATTRACT: {
        int ga = mon_gender(g->world, am), gd = mon_gender(g->world, dm);
        if (ga == 2 || gd == 2 || ga == gd || D->attract_to >= 0) { fail(g, at); break; }
        if (abil(g, t) == ABILITY_OBLIVIOUS) { ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNPREVENTSROMANCEWITH); break; }
        D->attract_to = (int8_t)at; ctx(at, t); bt_msg(g, STRINGID_PKMNFELLINLOVE);
        break; }
    case EFFECT_YAWN:
        if (blocked_by_sub(g, m, t)) break;
        if (D->yawn || dm->status || b->side[side_of(t)].safeguard || abil(g, t) == ABILITY_INSOMNIA || abil(g, t) == ABILITY_VITAL_SPIRIT) { fail(g, at); break; }
        D->yawn = 2; ctx(at, t); bt_msg(g, STRINGID_PKMNWASMADEDROWSY);
        break;
    case EFFECT_NIGHTMARE:
        if (blocked_by_sub(g, m, t)) break;
        if (!(dm->status & STATUS1_SLEEP) || D->nightmare) { fail(g, at); break; }
        D->nightmare = 1; ctx(at, t); bt_msg(g, STRINGID_PKMNFELLINTONIGHTMARE);
        break;
    case EFFECT_LEECH_SEED:
        if (D->seeded_by >= 0 || D->sub_hp) { fail(g, at); break; }
        if (has_type(g, t, TYPE_GRASS)) { ctx(at, t); bt_msg(g, STRINGID_PKMNEVADEDATTACK); break; }
        D->seeded_by = (int8_t)at; ctx(at, t); bt_msg(g, STRINGID_PKMNSEEDED);
        break;
    case EFFECT_CURSE:
        if (has_type(g, at, TYPE_GHOST)) {
            t = foe_of(g, at); D = &b->bt[t];
            if (D->curse || D->sub_hp || !b_alive(g, t)) { fail(g, at); break; }
            D->curse = 1;
            hurt(g, at, am->maxhp / 2 ? am->maxhp / 2 : 1);
            ctx(at, t); bt_msg(g, STRINGID_PKMNLAIDCURSE)->hit = at;
        } else {
            if (A->stg[STAT_ATK] >= 6 && A->stg[STAT_DEF] >= 6) { fail(g, at); break; }
            stat_change(g, at, STAT_SPEED, -1, at, 1);
            stat_change(g, at, STAT_ATK, 1, at, 1);
            stat_change(g, at, STAT_DEF, 1, at, 1);
        }
        break;
    case EFFECT_MEAN_LOOK:
        if (D->mean_look_by >= 0 || D->sub_hp) { fail(g, at); break; }
        D->mean_look_by = (int8_t)at; ctx(at, t); bt_msg(g, STRINGID_TARGETCANTESCAPENOW);
        break;
    case EFFECT_DISABLE: {
        uint16_t *mv = b_moves(g, t); uint8_t *pp = b_pp(g, t);
        for (k = 0; k < 4; k++) if (mv[k] && mv[k] == D->last_move && pp[k]) break;
        if (D->disable_t || k == 4 || D->last_move == MOVE_STRUGGLE) { fail(g, at); break; }
        D->disable_move = mv[k]; D->disable_t = (uint8_t)(rnd(b, 4) + 2);
        ctx(at, t); buf_move(g, 0, mv[k]); bt_msg(g, STRINGID_PKMNMOVEWASDISABLED);
        break; }
    case EFFECT_ENCORE: {
        uint16_t *mv = b_moves(g, t); uint8_t *pp = b_pp(g, t);
        for (k = 0; k < 4; k++) if (mv[k] && mv[k] == D->last_move) break;
        if (D->encore_t || k == 4 || in_list(no_encore, D->last_move) || !pp[k]) { fail(g, at); break; }
        D->encore_move = mv[k]; D->encore_t = (uint8_t)(rnd(b, 5) + 3);
        ctx(at, t); bt_msg(g, STRINGID_PKMNGOTENCORE);
        break; }
    case EFFECT_TAUNT: if (D->taunt) { fail(g, at); break; } D->taunt = 2; ctx(at, t); bt_msg(g, STRINGID_PKMNFELLFORTAUNT); break;
    case EFFECT_TORMENT: if (D->torment) { fail(g, at); break; } D->torment = 1; ctx(at, t); bt_msg(g, STRINGID_PKMNSUBJECTEDTOTORMENT); break;
    case EFFECT_SPITE: {
        uint16_t *mv = b_moves(g, t); uint8_t *pp = b_pp(g, t);
        for (k = 0; k < 4; k++) if (mv[k] && mv[k] == D->last_move && pp[k]) break;
        if (k == 4) { fail(g, at); break; }
        { int r = rnd(b, 4) + 2; if (r > pp[k]) r = pp[k]; pp[k] = (uint8_t)(pp[k] - r);
          ctx(at, t); buf_move(g, 0, mv[k]); buf_num(g, 1, r); bt_msg(g, STRINGID_PKMNREDUCEDPP); }
        break; }
    case EFFECT_FORESIGHT: D->foresight = 1; ctx(at, t); bt_msg(g, STRINGID_PKMNIDENTIFIED); break;
    case EFFECT_LOCK_ON: A->lockon = 2; A->lockon_on = (int8_t)t; ctx(at, t); bt_msg(g, STRINGID_PKMNTOOKAIM); break;
    case EFFECT_PERISH_SONG: {
        int any = 0;
        for (k = 0; k < 4; k++) if (b_alive(g, k) && !b->bt[k].perish && abil(g, k) != ABILITY_SOUNDPROOF) { b->bt[k].perish = 4; any = 1; }
        if (!any) { fail(g, at); break; }
        ctx(at, at); bt_msg(g, STRINGID_FAINTINTHREE);
        break; }
    case EFFECT_ROAR: {
        int side = side_of(t), np = party_count(g, side), c[6], nc = 0;
        if (abil(g, t) == ABILITY_SUCTION_CUPS) { ctx(at, t); C.scr = t; bt_msg(g, STRINGID_PKMNANCHORSITSELFWITH); break; }
        if (D->ingrain) { ctx(at, t); bt_msg(g, STRINGID_PKMNANCHOREDITSELF); break; }
        if (!b->trainer) {                                    /* wild battle: ends it */
            if (am->level < dm->level && side_of(at) == 0) { fail(g, at); break; }
            ctx(at, t); bt_msg(g, side_of(t) == 1 ? STRINGID_PKMNFLEDFROMBATTLE : STRINGID_PKMNFLEDFROMBATTLE);
            b->outcome = side_of(t) == 1 ? 2 : 4;
            break;
        }
        for (k = 0; k < np; k++) {
            Mon *pm = party_mon(g, side, k);
            if (!pm->hp || pm->is_egg || !pm->species) continue;
            if (k == b->bt[side].party || (b->dbl && k == b->bt[side | 2].party)) continue;
            c[nc++] = k;
        }
        if (!nc) { fail(g, at); break; }
        bt_leave(g, t);
        bt_place(g, t, c[rnd(b, nc)], 0);
        ctx(t, t); C.scr = t;
        { BtEvent *ev = bt_msg(g, STRINGID_PKMNWASDRAGGEDOUT); ev->cry = bmon(g, t)->species; ev->sendout = t; }
        bt_entry(g, t);
        break; }
    case EFFECT_TRANSFORM: {
        Mon *src = dm;
        Battler *S = D;
        if (A->transformed || D->transformed || D->semi) { fail(g, at); break; }
        unmimic(g, at);
        A->transformed = 1;
        A->tf_species = S->transformed ? S->tf_species : src->species;
        for (k = 0; k < 5; k++) A->tf_stats[k] = (uint16_t)stat_of(g, t, k + 1);
        { uint16_t *sm = b_moves(g, t); for (k = 0; k < 4; k++) { A->tf_moves[k] = sm[k]; A->tf_pp[k] = sm[k] ? 5 : 0; } }
        memcpy(A->stg, S->stg, sizeof A->stg);
        A->type[0] = S->type[0]; A->type[1] = S->type[1]; A->ability = S->ability;
        ctx(at, t); species_name(g->world, A->tf_species, C.buf[0]); bt_msg(g, STRINGID_PKMNTRANSFORMEDINTO);
        break; }
    case EFFECT_MIMIC: {
        uint16_t *mv = b_moves(g, at), lm = D->last_move;
        for (k = 0; k < 4; k++) if (mv[k] == m->mv) break;
        if (!lm || lm == MOVE_MIMIC || lm == MOVE_STRUGGLE || lm == MOVE_TRANSFORM || lm == MOVE_SKETCH || k == 4) { fail(g, at); break; }
        { int j; for (j = 0; j < 4; j++) if (mv[j] == lm) break; if (j < 4) { fail(g, at); break; } }
        if (!A->transformed) { A->mimic_move[k] = am->moves[k]; A->tf_pp[k] = am->pp[k]; A->mimicked |= (uint8_t)(1 << k); }
        b_moves(g, at)[k] = lm; b_pp(g, at)[k] = 5;
        ctx(at, t); buf_move(g, 0, lm); bt_msg(g, STRINGID_PKMNLEARNEDMOVE2);
        break; }
    case EFFECT_SKETCH: {
        uint16_t lm = D->last_move, *mv = b_moves(g, at);
        for (k = 0; k < 4; k++) if (mv[k] == MOVE_SKETCH) break;
        if (!lm || lm == MOVE_STRUGGLE || lm == MOVE_SKETCH || k == 4 || A->transformed) { fail(g, at); break; }
        { int j; for (j = 0; j < 4; j++) if (mv[j] == lm) break; if (j < 4) { fail(g, at); break; } }
        { MoveData md; bmove(g, lm, &md); mv[k] = lm; b_pp(g, at)[k] = md.pp; }
        ctx(at, t); buf_move(g, 0, lm); bt_msg(g, STRINGID_PKMNSKETCHEDMOVE);
        break; }
    case EFFECT_CONVERSION: {
        uint16_t *mv = b_moves(g, at); int c[4], nc = 0;
        for (k = 0; k < 4; k++) if (mv[k] && mv[k] != MOVE_CONVERSION) { MoveData md; bmove(g, mv[k], &md);
            if (md.type != TYPE_MYSTERY && !has_type(g, at, md.type)) c[nc++] = md.type; }
        if (!nc) { fail(g, at); break; }
        A->type[0] = A->type[1] = (uint8_t)c[rnd(b, nc)];
        ctx(at, at); buf_type(g, 0, A->type[0]); bt_msg(g, STRINGID_PKMNCHANGEDTYPE);
        break; }
    case EFFECT_CONVERSION_2: {
        MoveData md; int c[18], nc = 0, ty;
        if (!D->last_hit_move || bmove(g, D->last_hit_move, &md) || md.type == TYPE_MYSTERY) { fail(g, at); break; }
        if (!A->last_hit_move) { fail(g, at); break; }
        bmove(g, A->last_hit_move, &md);
        for (ty = 0; ty < 18; ty++) {
            int f, saved0 = A->type[0], saved1 = A->type[1];
            if (ty == TYPE_MYSTERY || has_type(g, at, ty)) continue;
            A->type[0] = A->type[1] = (uint8_t)ty;
            type_mod(g, at, md.type, 100, &f);
            A->type[0] = (uint8_t)saved0; A->type[1] = (uint8_t)saved1;
            if ((f & 1) || (f & 4)) c[nc++] = ty;
        }
        if (!nc) { fail(g, at); break; }
        A->type[0] = A->type[1] = (uint8_t)c[rnd(b, nc)];
        ctx(at, at); buf_type(g, 0, A->type[0]); bt_msg(g, STRINGID_PKMNCHANGEDTYPE);
        break; }
    case EFFECT_CAMOUFLAGE:
        if (has_type(g, at, TYPE_NORMAL) && A->type[0] == A->type[1]) { fail(g, at); break; }
        A->type[0] = A->type[1] = TYPE_NORMAL; ctx(at, at); buf_type(g, 0, TYPE_NORMAL); bt_msg(g, STRINGID_PKMNCHANGEDTYPE);
        break;
    case EFFECT_PAIN_SPLIT: {
        int avg;
        if (D->sub_hp) { fail(g, at); break; }
        avg = (am->hp + dm->hp) / 2;
        am->hp = (uint16_t)(avg > am->maxhp ? am->maxhp : avg); dm->hp = (uint16_t)(avg > dm->maxhp ? dm->maxhp : avg);
        ctx(at, t); bt_msg(g, STRINGID_SHAREDPAIN);
        break; }
    case EFFECT_PSYCH_UP: memcpy(A->stg, D->stg, sizeof A->stg); ctx(at, t); bt_msg(g, STRINGID_PKMNCOPIEDSTATCHANGES); break;
    case EFFECT_HAZE: for (k = 0; k < 4; k++) memset(b->bt[k].stg, 0, sizeof b->bt[k].stg); ctx(at, at); bt_msg(g, STRINGID_STATCHANGESGONE); break;
    case EFFECT_MIST: { BtSide *s = &b->side[side_of(at)]; if (s->mist) { fail(g, at); break; } s->mist = 5; ctx(at, at); bt_msg(g, STRINGID_PKMNSHROUDEDINMIST); break; }
    case EFFECT_FOCUS_ENERGY: if (A->st2 & BS2_FOCUS_ENERGY) { fail(g, at); break; } A->st2 |= BS2_FOCUS_ENERGY; ctx(at, at); bt_msg(g, STRINGID_PKMNGETTINGPUMPED); break;
    case EFFECT_REFLECT: case EFFECT_LIGHT_SCREEN: {
        BtSide *s = &b->side[side_of(at)];
        uint8_t *f = e == EFFECT_REFLECT ? &s->reflect : &s->light_screen;
        if (*f) { fail(g, at); break; }
        *f = 5; ctx(at, at);
        bt_msg(g, e == EFFECT_REFLECT ? (b->dbl && alive_on_side(g, side_of(at)) == 2 ? STRINGID_PKMNRAISEDDEFALITTLE : STRINGID_PKMNRAISEDDEF)
                                      : (b->dbl && alive_on_side(g, side_of(at)) == 2 ? STRINGID_PKMNRAISEDSPDEFALITTLE : STRINGID_PKMNRAISEDSPDEF));
        break; }
    case EFFECT_SAFEGUARD: { BtSide *s = &b->side[side_of(at)]; if (s->safeguard) { fail(g, at); break; } s->safeguard = 5; ctx(at, at); bt_msg(g, STRINGID_PKMNCOVEREDBYVEIL); break; }
    case EFFECT_SPIKES: { BtSide *s = &b->side[side_of(at) ^ 1]; if (s->spikes >= 3) { fail(g, at); break; } s->spikes++; ctx(at, at ^ 1); bt_msg(g, STRINGID_SPIKESSCATTERED); break; }
    case EFFECT_SUBSTITUTE:
        if (A->sub_hp) { ctx(at, at); bt_msg(g, STRINGID_PKMNHASSUBSTITUTE); break; }
        if (am->hp <= am->maxhp / 4) { ctx(at, at); bt_msg(g, STRINGID_TOOWEAKFORSUBSTITUTE); break; }
        A->sub_hp = am->maxhp / 4 ? am->maxhp / 4 : 1; hurt(g, at, A->sub_hp); A->st2 |= BS2_SUBSTITUTE; A->wrap = 0;
        ctx(at, at); bt_msg(g, STRINGID_PKMNMADESUBSTITUTE);
        break;
    case EFFECT_PROTECT: case EFFECT_ENDURE: {
        static const int odds[4] = { 1, 2, 4, 8 };
        int last = 1;
        for (k = 0; k < 4; k++) if (k != at && b_alive(g, k) && !b->bt[k].moved) last = 0;
        if (last || rnd(b, odds[A->protect_n > 3 ? 3 : A->protect_n]) != 0) { A->protect_n = 0; fail(g, at); break; }
        A->protect_n++;
        if (e == EFFECT_PROTECT) { A->protect = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNPROTECTEDITSELF2); }
        else { A->endure = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNBRACEDITSELF); }
        return; }
    case EFFECT_REST:
        if (am->hp >= am->maxhp) { ctx(at, at); bt_msg(g, STRINGID_PKMNHPFULL); break; }
        if (uproar_on(g) || abil(g, at) == ABILITY_INSOMNIA || abil(g, at) == ABILITY_VITAL_SPIRIT) { fail(g, at); break; }
        ctx(at, at); bt_msg(g, am->status ? STRINGID_PKMNSLEPTHEALTHY : STRINGID_PKMNWENTTOSLEEP);
        am->status = 3; am->hp = am->maxhp; A->nightmare = 0;
        bt_event(g);
        break;
    case EFFECT_RESTORE_HP: case EFFECT_SOFTBOILED: heal_frac(g, at, 1, 2, STRINGID_PKMNREGAINEDHEALTH); break;
    case EFFECT_MORNING_SUN: case EFFECT_SYNTHESIS: case EFFECT_MOONLIGHT: {
        int w = weather(g);
        if (w == 2) heal_frac(g, at, 2, 3, STRINGID_PKMNREGAINEDHEALTH);
        else if (w) heal_frac(g, at, 1, 4, STRINGID_PKMNREGAINEDHEALTH);
        else heal_frac(g, at, 1, 2, STRINGID_PKMNREGAINEDHEALTH);
        break; }
    case EFFECT_SWALLOW: {
        static const int den[4] = { 0, 4, 2, 1 };
        if (!A->stockpile) { ctx(at, at); bt_msg(g, STRINGID_FAILEDTOSWALLOW); break; }
        heal_frac(g, at, 1, den[A->stockpile], STRINGID_PKMNREGAINEDHEALTH);
        A->stockpile = 0;
        break; }
    case EFFECT_STOCKPILE:
        if (A->stockpile >= 3) { ctx(at, at); bt_msg(g, STRINGID_PKMNCANTSTOCKPILE); break; }
        A->stockpile++; ctx(at, at); buf_num(g, 0, A->stockpile); bt_msg(g, STRINGID_PKMNSTOCKPILED);
        break;
    case EFFECT_HEAL_BELL: {
        int side = side_of(at), np = party_count(g, side);
        ctx(at, at); bt_msg(g, m->mv == MOVE_AROMATHERAPY ? STRINGID_SOOTHINGAROMA : STRINGID_BELLCHIMED);
        for (k = 0; k < np; k++) {
            Mon *pm = party_mon(g, side, k);
            int onfield = (k == b->bt[side].party && b->bt[side].in) || (b->dbl && k == b->bt[side | 2].party && b->bt[side | 2].in);
            if (m->mv == MOVE_HEAL_BELL && onfield) { int who = k == b->bt[side].party ? side : side | 2; if (abil(g, who) == ABILITY_SOUNDPROOF) continue; }
            pm->status = 0;
        }
        for (k = side; k < 4; k += 2) b->bt[k].nightmare = 0;
        break; }
    case EFFECT_BELLY_DRUM:
        if (am->hp <= am->maxhp / 2 || A->stg[STAT_ATK] >= 6) { fail(g, at); break; }
        hurt(g, at, am->maxhp / 2); A->stg[STAT_ATK] = 6;
        ctx(at, at); bt_msg(g, STRINGID_PKMNCUTHPMAXEDATTACK)->hit = at;
        break;
    case EFFECT_COSMIC_POWER: stat_change(g, at, STAT_DEF, 1, at, 0); stat_change(g, at, STAT_SPDEF, 1, at, 0); break;
    case EFFECT_BULK_UP: stat_change(g, at, STAT_ATK, 1, at, 0); stat_change(g, at, STAT_DEF, 1, at, 0); break;
    case EFFECT_CALM_MIND: stat_change(g, at, STAT_SPATK, 1, at, 0); stat_change(g, at, STAT_SPDEF, 1, at, 0); break;
    case EFFECT_DRAGON_DANCE: stat_change(g, at, STAT_ATK, 1, at, 0); stat_change(g, at, STAT_SPEED, 1, at, 0); break;
    case EFFECT_TICKLE:
        if (blocked_by_sub(g, m, t)) break;
        stat_change(g, t, STAT_ATK, -1, at, 0); stat_change(g, t, STAT_DEF, -1, at, 0);
        break;
    case EFFECT_MEMENTO:
        if (!b_alive(g, t) || D->sub_hp) { hurt(g, at, am->hp); break; }
        stat_change(g, t, STAT_ATK, -2, at, 0); stat_change(g, t, STAT_SPATK, -2, at, 0);
        hurt(g, at, am->hp);
        break;
    case EFFECT_DEFENSE_CURL: A->curled = 1; stat_change(g, at, STAT_DEF, 1, at, 0); break;
    case EFFECT_MINIMIZE: A->minimized = 1; stat_change(g, at, STAT_EVASION, 1, at, 0); break;
    case EFFECT_CHARGE: A->charge = 2; ctx(at, at); bt_msg(g, STRINGID_PKMNCHARGINGPOWER); break;
    case EFFECT_HELPING_HAND: {
        int p = at ^ 2;
        if (!b->dbl || !b_alive(g, p) || b->bt[p].moved) { fail(g, at); break; }
        b->bt[p].helping = 1; ctx(at, p); bt_msg(g, STRINGID_PKMNREADYTOHELP);
        break; }
    case EFFECT_FOLLOW_ME:
        if (!b->dbl) { fail(g, at); break; }
        b->side[side_of(at)].follow_me = 1; b->side[side_of(at)].follow_by = (int8_t)at;
        ctx(at, at); bt_msg(g, STRINGID_PKMNCENTERATTENTION);
        break;
    case EFFECT_MAGIC_COAT: A->magic_coat = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNSHROUDEDITSELF); break;
    case EFFECT_SNATCH: A->snatch = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNWAITSFORTARGET); break;
    case EFFECT_IMPRISON: {
        int any = 0, j, o;
        uint16_t *mv = b_moves(g, at);
        for (o = at ^ 1; o < 4; o += 2) if (b_alive(g, o)) { uint16_t *om = b_moves(g, o);
            for (k = 0; k < 4; k++) for (j = 0; j < 4; j++) if (mv[k] && mv[k] == om[j]) any = 1; }
        if (A->imprison || !any) { fail(g, at); break; }
        A->imprison = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNSEALEDOPPONENTMOVE);
        break; }
    case EFFECT_GRUDGE: A->grudge = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNWANTSGRUDGE); break;
    case EFFECT_DESTINY_BOND: A->destiny = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNTRYINGTOTAKEFOE); break;
    case EFFECT_INGRAIN: if (A->ingrain) { fail(g, at); break; } A->ingrain = 1; ctx(at, at); bt_msg(g, STRINGID_PKMNPLANTEDROOTS); break;
    case EFFECT_WISH: {
        BtSide *s = &b->side[side_of(at)]; int pos = at >> 1;
        if (s->wish_turns[pos]) { fail(g, at); break; }
        s->wish_turns[pos] = 2; s->wish_hp[pos] = am->maxhp / 2;
        ctx(at, at); bt_say(g, "{A} äußert einen Wunsch!", "{A} made a wish!");
        break; }
    case EFFECT_FUTURE_SIGHT: {
        BtSide *s = &b->side[side_of(t)]; int pos = t >> 1;
        if (s->fs_turns[pos]) { fail(g, at); break; }
        if (side_of(t) == side_of(at)) { t = foe_of(g, at); s = &b->side[side_of(t)]; pos = t >> 1; }
        s->fs_turns[pos] = 3; s->fs_by[pos] = at; s->fs_move[pos] = (uint16_t)m->mv;
        {   /* damage is fixed now (Gen 3), typeless */
            int d = base_damage(g, at, t, m->mv, m->md.power, TYPE_MYSTERY + 1, 0, 0);
            s->fs_dmg[pos] = d * (100 - rnd(b, 16)) / 100;
        }
        ctx(at, t); bt_msg(g, m->mv == MOVE_DOOM_DESIRE ? STRINGID_PKMNCHOSEXASDESTINY : STRINGID_PKMNFORESAWATTACK);
        break; }
    case EFFECT_BIDE:
        if (!A->bide) { A->bide = 2; A->bide_dmg = 0; A->lock_move = (uint16_t)m->mv; ctx(at, at); bt_msg(g, STRINGID_PKMNSTORINGENERGY); }
        break;
    case EFFECT_REFRESH:
        if (!(am->status & (STATUS1_PSN_ANY | STATUS1_BURN | STATUS1_PARALYSIS))) { fail(g, at); break; }
        am->status = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNSTATUSNORMAL);
        break;
    case EFFECT_RECYCLE: {
        uint16_t *u = &b->used_held[side_of(at)][A->party];
        if (am->item || !*u) { fail(g, at); break; }
        am->item = *u; *u = 0; ctx(at, at); C.item = am->item; bt_say(g, "{A} fand {I}!", "{A} found one {I}!");
        break; }
    case EFFECT_TRICK: {
        uint16_t x;
        if ((!am->item && !dm->item) || D->sub_hp || abil(g, t) == ABILITY_STICKY_HOLD || (b->trainer == 0 && 0)) { fail(g, at); break; }
        if ((am->item >= 121 && am->item <= 132) || (dm->item >= 121 && dm->item <= 132)) { fail(g, at); break; }
        x = am->item; am->item = dm->item; dm->item = x;
        ctx(at, t); bt_msg(g, STRINGID_PKMNSWITCHEDITEMS);
        if (am->item) { ctx(at, t); buf_text(0, (uint8_t[]){0xFF}); item_name(g->world, am->item, C.buf[0]); bt_msg(g, STRINGID_PKMNOBTAINEDX); }
        if (dm->item) { ctx(at, t); item_name(g->world, dm->item, C.buf[1]); bt_msg(g, STRINGID_PKMNOBTAINEDX2); }
        A->choice_move = 0; D->choice_move = 0;
        break; }
    case EFFECT_ROLE_PLAY:
        if (!D->ability || D->ability == ABILITY_WONDER_GUARD || D->ability == A->ability) { fail(g, at); break; }
        A->ability = D->ability; ctx(at, t); bt_msg(g, STRINGID_PKMNCOPIEDFOE);
        break;
    case EFFECT_SKILL_SWAP: {
        uint8_t x;
        if (A->ability == ABILITY_WONDER_GUARD || D->ability == ABILITY_WONDER_GUARD) { fail(g, at); break; }
        x = A->ability; A->ability = D->ability; D->ability = x;
        ctx(at, t); bt_msg(g, STRINGID_PKMNSWAPPEDABILITIES);
        break; }
    case EFFECT_MUD_SPORT: if (A->mud_sport) { fail(g, at); break; } A->mud_sport = 1; ctx(at, at); bt_msg(g, STRINGID_ELECTRICITYWEAKENED); break;
    case EFFECT_WATER_SPORT: if (A->water_sport) { fail(g, at); break; } A->water_sport = 1; ctx(at, at); bt_msg(g, STRINGID_FIREWEAKENED); break;
    case EFFECT_RAIN_DANCE: case EFFECT_SUNNY_DAY: case EFFECT_SANDSTORM: case EFFECT_HAIL: {
        int w = e == EFFECT_RAIN_DANCE ? 1 : e == EFFECT_SUNNY_DAY ? 2 : e == EFFECT_SANDSTORM ? 3 : 4, he, p;
        if (b->weather == w) { fail(g, at); break; }
        set_weather(g, w, 5);
        he = hold(g, at, &p); (void)he;
        ctx(at, at); bt_msg(g, w == 1 ? STRINGID_STARTEDTORAIN : w == 2 ? STRINGID_SUNLIGHTGOTBRIGHT : w == 3 ? STRINGID_SANDSTORMBREWED : STRINGID_STARTEDHAIL);
        break; }
    case EFFECT_SPLASH: ctx(at, at); bt_msg(g, STRINGID_BUTNOTHINGHAPPENED); break;
    case EFFECT_TELEPORT:
        if (b->trainer) { fail(g, at); break; }
        if (!can_switch_out(g, at, 1)) { fail(g, at); break; }
        ctx(at, at); bt_msg(g, STRINGID_PKMNFLEDFROMBATTLE);
        b->outcome = side_of(at) == 0 ? 2 : 4;
        break;
    case EFFECT_BATON_PASS: {
        int side = side_of(at), np = party_count(g, side), any = 0;
        for (k = 0; k < np; k++) { Mon *pm = party_mon(g, side, k);
            if (pm->hp && !pm->is_egg && pm->species && k != b->bt[side].party && !(b->dbl && k == b->bt[side | 2].party)) any = 1; }
        if (!any) { fail(g, at); break; }
        A->act_switch = -2;                                  /* the turn loop asks for / picks the replacement */
        break; }
    case EFFECT_METRONOME: { unsigned mv = random_callable(g, at, no_metronome, 0); used_msg(g, at, mv); execute_move(g, at, mv, -1, 1); return; }
    case EFFECT_ASSIST: { unsigned mv = random_callable(g, at, no_assist, 1); if (!mv) { fail(g, at); break; } used_msg(g, at, mv); execute_move(g, at, mv, -1, 1); return; }
    case EFFECT_MIRROR_MOVE: {
        unsigned mv = A->last_hit_move;
        MoveData md;
        if (!mv || bmove(g, mv, &md) || !(md.flags & MF_MIRROR)) { ctx(at, at); bt_msg(g, STRINGID_MIRRORMOVEFAILED); break; }
        used_msg(g, at, mv); execute_move(g, at, mv, -1, 1);
        return; }
    case EFFECT_SLEEP_TALK: {
        uint16_t *mv = b_moves(g, at), c[4]; int nc = 0;
        if (!(am->status & STATUS1_SLEEP)) { fail(g, at); break; }
        for (k = 0; k < 4; k++) if (mv[k] && !in_list(no_sleep_talk, mv[k])) c[nc++] = mv[k];
        if (!nc) { fail(g, at); break; }
        { unsigned x = c[rnd(b, nc)]; used_msg(g, at, x); execute_move(g, at, x, -1, 1); }
        return; }
    case EFFECT_NATURE_POWER: {
        ctx(at, at); buf_move(g, 0, MOVE_SWIFT); C.move = (uint16_t)m->mv; bt_msg(g, STRINGID_NATUREPOWERTURNEDINTO);
        used_msg(g, at, MOVE_SWIFT); execute_move(g, at, MOVE_SWIFT, -1, 1);
        return; }
    case EFFECT_COUNTER: case EFFECT_MIRROR_COAT: break;
    default:
        ctx(at, at); bt_msg(g, STRINGID_BUTNOTHINGHAPPENED);
        break;
    }
}

/* ---- choosing moves -------------------------------------------------------------------------------- */

static int imprisoned(Game *g, int b, unsigned mv)
{
    int o, k;
    for (o = b ^ 1; o < 4; o += 2) if (b_alive(g, o) && g->bt.bt[o].imprison) { uint16_t *om = b_moves(g, o); for (k = 0; k < 4; k++) if (om[k] == mv) return 1; }
    return 0;
}

/* can battler b pick the move in slot? quiet = no message */
int move_usable(Game *g, int b, int slot, int quiet)
{
    Battler *x = &g->bt.bt[b];
    uint16_t mv = b_moves(g, b)[slot];
    int sid = 0;
    if (!mv) return 0;
    if (!b_pp(g, b)[slot]) sid = STRINGID_NOPPLEFT;
    else if (x->disable_t && mv == x->disable_move) sid = STRINGID_PKMNMOVEISDISABLED;
    else if (x->torment && mv == x->last_move && mv != MOVE_STRUGGLE) sid = STRINGID_PKMNCANTUSEMOVETORMENT;
    else if (x->taunt) { MoveData md; bmove(g, mv, &md); if (!md.power) sid = STRINGID_PKMNCANTUSEMOVETAUNT; }
    if (!sid && imprisoned(g, b, mv)) sid = STRINGID_PKMNCANTUSEMOVESEALED;
    if (!sid && x->choice_move && mv != x->choice_move && item_hold(g, bmon(g, b)->item, NULL) == HOLD_EFFECT_CHOICE_BAND) {
        int k; for (k = 0; k < 4; k++) if (b_moves(g, b)[k] == x->choice_move) break;
        if (k < 4) sid = STRINGID_ITEMALLOWSONLYYMOVE;
    }
    if (!sid && x->encore_t && mv != x->encore_move) sid = -1;
    if (sid && !quiet && sid > 0) {
        ctx(b, b); C.move = mv; C.item = bmon(g, b)->item; buf_move(g, 1, x->choice_move);
        if (sid == STRINGID_ITEMALLOWSONLYYMOVE) { C.move = x->choice_move; }
        bt_msg(g, sid);
    }
    return !sid;
}

int any_move_usable(Game *g, int b) { int k; for (k = 0; k < 4; k++) if (move_usable(g, b, k, 1)) return 1; return 0; }

/* trapped? (switch / run) */
int can_switch_out(Game *g, int b, int quiet)
{
    Battle *bb = &g->bt;
    Battler *x = &bb->bt[b];
    int o;
    (void)quiet;
    if (x->wrap || x->mean_look_by >= 0 || x->ingrain) return 0;
    for (o = b ^ 1; o < 4; o += 2) {
        if (!b_alive(g, o)) continue;
        if (abil(g, o) == ABILITY_SHADOW_TAG) return 0;
        if (abil(g, o) == ABILITY_ARENA_TRAP && !has_type(g, b, TYPE_FLYING) && abil(g, b) != ABILITY_LEVITATE) return 0;
        if (abil(g, o) == ABILITY_MAGNET_PULL && has_type(g, b, TYPE_STEEL)) return 0;
    }
    return 1;
}

/* ---- pre-move checks --------------------------------------------------------------------------------- */

static int obedience_level(Game *g)
{
    if (flag_get(g, sys_flag(g, SF_BADGE01 + 7))) return 255;
    if (flag_get(g, sys_flag(g, SF_BADGE01 + 5))) return 70;
    if (flag_get(g, sys_flag(g, SF_BADGE01 + 3))) return 50;
    if (flag_get(g, sys_flag(g, SF_BADGE01 + 1))) return 30;
    return 10;
}

/* returns 1 if the battler can execute its move this turn */
static int can_act(Game *g, int at, unsigned *mv)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[at];
    Mon *am = bmon(g, at);
    if (A->recharge) { A->recharge = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNMUSTRECHARGE); return 0; }
    if (am->status & STATUS1_SLEEP) {
        int dec = abil(g, at) == ABILITY_EARLY_BIRD ? 2 : 1;
        if (uproar_on(g)) { am->status = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNWOKEUPINUPROAR); }
        else if ((am->status & STATUS1_SLEEP) <= dec) { am->status = 0; A->nightmare = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNWOKEUP); }
        else {
            am->status = (uint8_t)(am->status - dec);
            ctx(at, at); bt_msg(g, STRINGID_PKMNFASTASLEEP);
            if (move_eff(g, *mv) != EFFECT_SNORE && move_eff(g, *mv) != EFFECT_SLEEP_TALK) { A->lock = 0; A->uproar = 0; A->rollout = 0; A->charge_move = 0; A->semi = 0; return 0; }
        }
    }
    if (am->status & STATUS1_FREEZE) {
        if (rnd(b, 5) == 0 || move_eff(g, *mv) == EFFECT_THAW_HIT) { am->status = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNWASDEFROSTED); }
        else { ctx(at, at); bt_msg(g, STRINGID_PKMNISFROZEN); return 0; }
    }
    if (abil(g, at) == ABILITY_TRUANT) {
        A->truant ^= 1;
        if (!A->truant) { ctx(at, at); C.scr = at; bt_msg(g, STRINGID_PKMNLOAFING); return 0; }
    }
    if (A->flinch) { A->flinch = 0; ctx(at, at); bt_msg(g, STRINGID_PKMNFLINCHED); A->lock = 0; return 0; }
    if (A->disable_t && *mv == A->disable_move) { ctx(at, at); C.move = (uint16_t)*mv; bt_msg(g, STRINGID_PKMNMOVEISDISABLED); return 0; }
    if (A->taunt) { MoveData md; bmove(g, *mv, &md); if (!md.power && *mv != MOVE_STRUGGLE) { ctx(at, at); C.move = (uint16_t)*mv; bt_msg(g, STRINGID_PKMNCANTUSEMOVETAUNT); return 0; } }
    if (imprisoned(g, at, *mv)) { ctx(at, at); C.move = (uint16_t)*mv; bt_msg(g, STRINGID_PKMNCANTUSEMOVESEALED); return 0; }
    if (A->conf) {
        A->conf--;
        if (!A->conf) { ctx(at, at); bt_msg(g, STRINGID_PKMNHEALEDCONFUSION); }
        else {
            ctx(at, at); bt_msg(g, STRINGID_PKMNISCONFUSED);
            if (rnd(b, 2)) {
                int d = base_damage(g, at, at, MOVE_POUND, 40, TYPE_MYSTERY - 1, 0, 0);
                {   /* typeless 40-power physical hit on itself */
                    int atk = apply_stage(stat_of(g, at, 1), A->stg[STAT_ATK]), def = apply_stage(stat_of(g, at, 2), A->stg[STAT_DEF]);
                    d = atk * 40 * (2 * am->level / 5 + 2) / (def ? def : 1) / 50;
                    if ((am->status & STATUS1_BURN) && abil(g, at) != ABILITY_GUTS) d /= 2;
                    d += 2;
                }
                if (A->sub_hp) { ctx(at, at); bt_msg(g, STRINGID_ITHURTCONFUSION); }
                else { hurt(g, at, d); ctx(at, at); bt_msg(g, STRINGID_ITHURTCONFUSION)->hit = at; }
                A->lock = 0; A->rollout = 0; A->charge_move = 0; A->semi = 0;
                faint_checks(g, -1);
                return 0;
            }
        }
    }
    if ((am->status & STATUS1_PARALYSIS) && rnd(b, 4) == 0) {
        ctx(at, at); bt_msg(g, STRINGID_PKMNISPARALYZED);
        A->lock = 0; A->rollout = 0; A->charge_move = 0; A->semi = 0;
        return 0;
    }
    if (A->attract_to >= 0) {
        if (!b_alive(g, A->attract_to)) A->attract_to = -1;
        else {
            ctx(at, at); C.scr = A->attract_to; bt_msg(g, STRINGID_PKMNINLOVE);
            if (rnd(b, 2)) { ctx(at, at); bt_msg(g, STRINGID_PKMNIMMOBILIZEDBYLOVE); A->lock = 0; return 0; }
        }
    }
    if (A->bide) {
        A->bide--;
        if (A->bide) { ctx(at, at); bt_msg(g, STRINGID_PKMNSTORINGENERGY); return 0; }
        ctx(at, at); bt_msg(g, STRINGID_PKMNUNLEASHEDENERGY);
        if (!A->bide_dmg || A->bide_target < 0 || !b_alive(g, A->bide_target)) { fail(g, at); return 0; }
        {
            MoveCtx m; memset(&m, 0, sizeof m);
            m.at = at; m.mv = MOVE_BIDE; bmove(g, MOVE_BIDE, &m.md); m.type = TYPE_MYSTERY + 100;
            if (!b->bt[A->bide_target].semi && !b->bt[A->bide_target].protect) { deal(g, &m, A->bide_target, A->bide_dmg * 2); faint_checks(g, at); }
            else { ctx(at, A->bide_target); bt_msg(g, STRINGID_ATTACKMISSED); }
        }
        return 0;
    }
    /* disobedience of traded mons */
    if (side_of(at) == 0 && b->kind == BK_NORMAL && am->ot_id != (g->save.trainer_id | (uint32_t)g->save.secret_id << 16)) {
        int lim = obedience_level(g), r;
        if (am->level > lim) {
            r = rnd(b, 256);
            if ((am->level + lim) * r / 256 >= lim) {
                static const int sid[4] = { STRINGID_PKMNLOAFING, STRINGID_PKMNWONTOBEY, STRINGID_PKMNTURNEDAWAY, STRINGID_PKMNPRETENDNOTNOTICE };
                ctx(at, at); C.scr = at; bt_msg(g, sid[rnd(b, 4)]);
                return 0;
            }
        }
    }
    return 1;
}

/* ---- the turn ------------------------------------------------------------------------------------------- */

static int prio_of(Game *g, int b)
{
    Battler *x = &g->bt.bt[b];
    MoveData md;
    if (x->action != ACT_MOVE) return 10;
    if (bmove(g, (unsigned)x->act_move, &md)) return 0;
    return md.priority;
}

static int order_of(Game *g, int *ord)
{
    Battle *b = &g->bt;
    int n = 0, i, j, qc[4] = { 0 }, sp[4], pr[4], rr[4];
    for (i = 0; i < 4; i++) {
        int p;
        if (!b_alive(g, i) || b->bt[i].action == ACT_NONE) continue;
        ord[n++] = i;
        sp[i] = bt_speed(g, i); pr[i] = prio_of(g, i); rr[i] = rnd(b, 1000);
        if (hold(g, i, &p) == HOLD_EFFECT_QUICK_CLAW && rnd(b, 100) < p) qc[i] = 1;
    }
    for (i = 1; i < n; i++) for (j = i; j > 0; j--) {
        int a = ord[j - 1], c = ord[j], swap;
        if (pr[a] != pr[c]) swap = pr[c] > pr[a];
        else if (qc[a] != qc[c]) swap = qc[c] > qc[a];
        else if (sp[a] != sp[c]) swap = sp[c] > sp[a];
        else swap = rr[c] > rr[a];
        if (!swap) break;
        ord[j - 1] = c; ord[j] = a;
    }
    return n;
}

/* send out party mon `slot` at position b with messages */
static void send_out(Game *g, int b, int slot, int baton)
{
    Battle *bb = &g->bt;
    BtEvent *e;
    bt_place(g, b, slot, baton);
    ctx(b, b);
    if (side_of(b) == 0) { e = bt_say(g, "Los, {A}!", "Go! {A}!"); alt_say(g, e, "{P} setzt {A} ein!", "{P} sent out {A}!"); }
    else if (bb->trainer) { e = bt_say(g, "{P} setzt {A} ein!", "{P} sent out {A}!"); alt_say(g, e, "Los, {A}!", "Go! {A}!"); }
    else e = bt_event(g);
    e->cry = bmon(g, b)->species; e->sendout = b;
}

static void withdraw(Game *g, int b)
{
    BtEvent *e;
    ctx(b, b);
    if (side_of(b) == 0) { e = bt_say(g, "{A}, komm zurück!", "{A}, come back!"); alt_say(g, e, "{P} ruft {A} zurück!", "{P} withdrew {A}!"); }
    else { e = bt_say(g, "{P} ruft {A} zurück!", "{P} withdrew {A}!"); alt_say(g, e, "{A}, komm zurück!", "{A}, come back!"); }
    bt_leave(g, b);
    g->bt.bt[b].in = 0;
    snap(g, e);
    snap(g, bt_event(g));
}

static int pick_ai_switch(Game *g, int b);

static void do_switch(Game *g, int b, int slot, int baton)
{
    withdraw(g, b);
    send_out(g, b, slot, baton);
    bt_entry(g, b);
}

static void do_pursuit_before_switch(Game *g, int t)
{
    Battle *b = &g->bt;
    int o;
    for (o = t ^ 1; o < 4; o += 2) {
        Battler *x = &b->bt[o];
        if (!b_alive(g, o) || x->moved || x->action != ACT_MOVE || move_eff(g, (unsigned)x->act_move) != EFFECT_PURSUIT) continue;
        x->moved = 1;
        if (!can_act(g, o, (unsigned *)&x->act_move)) continue;
        { uint8_t *pp = b_pp(g, o); if (x->act_slot >= 0 && x->act_slot < 4 && pp[x->act_slot]) pp[x->act_slot]--; }
        used_msg(g, o, (unsigned)x->act_move);
        execute_move(g, o, (unsigned)x->act_move, t, 0);
        if (!b_alive(g, t)) return;
    }
}

int bt_use_item(Game *g, int user, unsigned item, int slot);
static void try_run_action(Game *g, int b);
static void safari_action(Game *g, int act);
void bt_throw_ball(Game *g, unsigned ball);

static void take_pp(Game *g, int at, int slot, unsigned mv, int target)
{
    uint8_t *pp = b_pp(g, at);
    int n = 1, o;
    if (slot < 0 || slot > 3 || b_moves(g, at)[slot] != mv) return;
    (void)target;
    for (o = at ^ 1; o < 4; o += 2) if (b_alive(g, o) && abil(g, o) == ABILITY_PRESSURE) n++;
    if (n > 2) n = 2;
    pp[slot] = (uint8_t)(pp[slot] > n ? pp[slot] - n : 0);
}

static void run_move_action(Game *g, int at)
{
    Battle *b = &g->bt;
    Battler *A;
    if (at < 0 || at > 3) return;
    A = &b->bt[at];
    unsigned mv = (unsigned)A->act_move;
    int locked = 0;
    /* forced continuation */
    if (A->charge_move) { mv = A->charge_move; locked = 1; }
    else if (A->lock) { mv = A->lock_move; locked = 1; }
    else if (A->uproar) { mv = A->lock_move; locked = 1; }
    else if (A->rollout && A->rollout < 5) { mv = A->lock_move; locked = 1; }
    else if (A->bide) { mv = MOVE_BIDE; locked = 1; }
    else if (A->encore_t && A->act_move != MOVE_STRUGGLE) { mv = A->encore_move; }
    if (b->kind == BK_GHOST) { ctx(at, at); bt_msg(g, side_of(at) ? STRINGID_GHOSTGETOUTGETOUT : STRINGID_MONTOOSCAREDTOMOVE); return; }
    if (!can_act(g, at, &mv)) { A->focus = 0; return; }
    if (A->bide == 0 && mv == MOVE_BIDE && locked) return;
    if (mv == MOVE_FOCUS_PUNCH && A->turn_dmg) { ctx(at, at); bt_msg(g, STRINGID_PKMNLOSTFOCUS); return; }
    if (!locked && mv != MOVE_STRUGGLE) {
        int k; uint16_t *mvs = b_moves(g, at);
        for (k = 0; k < 4; k++) if (mvs[k] == mv) break;
        if (k == 4 || !b_pp(g, at)[k]) { ctx(at, at); bt_msg(g, STRINGID_BUTNOPPLEFT); return; }
        take_pp(g, at, k, mv, A->act_target);
        if (item_hold(g, bmon(g, at)->item, NULL) == HOLD_EFFECT_CHOICE_BAND && !A->choice_move) A->choice_move = (uint16_t)mv;
    }
    if (mv == MOVE_STRUGGLE && !locked) { ctx(at, at); bt_msg(g, STRINGID_PKMNHASNOMOVESLEFT); }
    if (A->uproar && locked) { ctx(at, at); bt_msg(g, STRINGID_PKMNMAKINGUPROAR); }
    used_msg(g, at, mv);
    A->rage = mv == MOVE_RAGE;
    execute_move(g, at, mv, A->act_target, 0);
    if (A->lock && b_alive(g, at) && locked == 1 && mv == A->lock_move && move_eff(g, mv) == EFFECT_RAMPAGE) {
        A->lock--;
        if (!A->lock && b_alive(g, at)) { ctx(at, at); bt_msg(g, STRINGID_PKMNFATIGUECONFUSION); if (abil(g, at) != ABILITY_OWN_TEMPO && !A->conf) A->conf = (uint8_t)(rnd(b, 4) + 2); }
    }
    /* Baton Pass replacement */
    if (A->act_switch == -2 && b_alive(g, at)) {
        A->act_switch = -1;
        if (side_of(at) == 0 || b->pvp) { b->baton_pending = at; }
        else { int s = pick_ai_switch(g, at); if (s >= 0) { bt_leave(g, at); send_out(g, at, s, 1); bt_entry(g, at); } }
    }
}

static void end_of_turn(Game *g);
static void ai_choose(Game *g, int b);
static void foe_replacements(Game *g);
static int finish_check(Game *g);

/* Play out the turn. Player actions are in bt[0] / bt[2]; the AI picks for the foes here. */
void bt_run_turn(Game *g)
{
    Battle *b = &g->bt;
    int ord[4], n, i, k;
    b->nev = 0; b->cur_ev = -1;
    b->turn++;
    if (b->kind == BK_SAFARI) { safari_action(g, b->bt[0].action); finish_check(g); return; }
    if (b->kind == BK_OLD_MAN || (b->kind == BK_WALLY && b->turn > 1)) { bt_throw_ball(g, ITEM_POKE_BALL); finish_check(g); return; }
    if (b->bt[0].action == ACT_ITEM && !b_alive(g, 0) && b->dbl) { bt_use_item(g, 0, (unsigned)b->bt[0].act_item, b->bt[0].act_slot); }
    if (!b->pvp) for (i = 1; i < 4; i += 2) if (b_alive(g, i)) ai_choose(g, i);
    for (i = 0; i < 4; i++) {
        Battler *x = &b->bt[i];
        x->moved = 0; x->protect = 0; x->endure = 0; x->helping = 0; x->magic_coat = 0; x->snatch = 0; x->flinch = 0;
        x->turn_dmg = 0; x->phys_dmg = 0; x->spec_dmg = 0; x->phys_by = -1; x->spec_by = -1; x->focus = 0;
        if (b_alive(g, i)) x->turn_in++;
        if (x->action == ACT_MOVE && x->act_move != MOVE_PROTECT && x->act_move != MOVE_DETECT && x->act_move != MOVE_ENDURE) x->protect_n = 0;
        if (!b_alive(g, i)) x->action = ACT_NONE;
    }
    b->side[0].follow_me = b->side[1].follow_me = 0;
    b->baton_pending = -1;
    /* Focus Punch warns first */
    for (i = 0; i < 4; i++) if (b_alive(g, i) && b->bt[i].action == ACT_MOVE && b->bt[i].act_move == MOVE_FOCUS_PUNCH && !b->bt[i].lock && !b->bt[i].charge_move) {
        b->bt[i].focus = 1; ctx(i, i); bt_msg(g, STRINGID_PKMNTIGHTENINGFOCUS);
    }
    n = order_of(g, ord);
    for (k = 0; k < n; k++) {
        int at = ord[k];
        Battler *A = &b->bt[at];
        if (battle_over(g)) break;
        if (!b_alive(g, at) || A->moved) continue;
        A->moved = 1;
        switch (A->action) {
        case ACT_SWITCH:
            do_pursuit_before_switch(g, at);
            if (b_alive(g, at)) do_switch(g, at, A->act_switch, 0);
            break;
        case ACT_ITEM: bt_use_item(g, at, (unsigned)A->act_item, A->act_slot); break;
        case ACT_RUN: try_run_action(g, at); break;
        case ACT_SAFARI_BALL: case ACT_SAFARI_BAIT: case ACT_SAFARI_ROCK: case ACT_SAFARI_GO: safari_action(g, A->action); break;
        case ACT_MOVE: run_move_action(g, at); break;
        default: break;
        }
        if (b->baton_pending >= 0) break;                    /* the player picks the Baton Pass target first */
    }
    if (b->baton_pending >= 0) { b->resume_k = k + 1; memcpy(b->resume_ord, ord, sizeof ord); b->resume_n = n; return; }
    if (!battle_over(g)) end_of_turn(g);
    finish_check(g);
}

/* the player chose the Baton Pass replacement: continue the turn */
void bt_resume_turn(Game *g, int slot)
{
    Battle *b = &g->bt;
    int k, at = b->baton_pending;
    b->nev = 0; b->cur_ev = -1;
    b->baton_pending = -1;
    if (at >= 0) { bt_leave(g, at); send_out(g, at, slot, 1); bt_entry(g, at); }
    for (k = b->resume_k; k < b->resume_n; k++) {
        int a = b->resume_ord[k];
        Battler *A = &b->bt[a];
        if (battle_over(g)) break;
        if (!b_alive(g, a) || A->moved) continue;
        A->moved = 1;
        if (A->action == ACT_MOVE) run_move_action(g, a);
        else if (A->action == ACT_SWITCH) { do_pursuit_before_switch(g, a); if (b_alive(g, a)) do_switch(g, a, A->act_switch, 0); }
        else if (A->action == ACT_ITEM) bt_use_item(g, a, (unsigned)A->act_item, A->act_slot);
        if (b->baton_pending >= 0) { b->resume_k = k + 1; return; }
    }
    if (!battle_over(g)) end_of_turn(g);
    finish_check(g);
}

/* ---- end of turn ---------------------------------------------------------------------------------------- */

static void end_of_turn(Game *g)
{
    Battle *b = &g->bt;
    int ord[4], n = 0, i, k, w;
    for (i = 0; i < 4; i++) if (b_alive(g, i)) ord[n++] = i;
    for (i = 1; i < n; i++) for (k = i; k > 0 && bt_speed(g, ord[k]) > bt_speed(g, ord[k - 1]); k--) { int t = ord[k]; ord[k] = ord[k - 1]; ord[k - 1] = t; }

    /* weather */
    if (b->weather) {
        int ended = 0;
        if (b->weather_t && --b->weather_t == 0) ended = 1;
        ctx(0, 0);
        if (ended) {
            bt_msg(g, b->weather == 1 ? STRINGID_RAINSTOPPED : b->weather == 2 ? STRINGID_SUNLIGHTFADED : b->weather == 3 ? STRINGID_SANDSTORMSUBSIDED : STRINGID_HAILSTOPPED);
            set_weather(g, 0, 0);
        } else bt_msg(g, b->weather == 1 ? STRINGID_RAINCONTINUES : b->weather == 2 ? STRINGID_SUNLIGHTSTRONG : b->weather == 3 ? STRINGID_SANDSTORMRAGES : STRINGID_HAILCONTINUES);
    }
    w = weather(g);
    for (k = 0; k < n; k++) {
        int x = ord[k];
        Mon *m = bmon(g, x);
        if (!b_alive(g, x)) continue;
        if (w == 3 && !has_type(g, x, TYPE_ROCK) && !has_type(g, x, TYPE_GROUND) && !has_type(g, x, TYPE_STEEL) && abil(g, x) != ABILITY_SAND_VEIL && !b->bt[x].semi) {
            hurt(g, x, m->maxhp / 16); ctx(x, x); bt_msg(g, STRINGID_PKMNBUFFETEDBYSANDSTORM)->hit = x;
        }
        if (w == 4 && !has_type(g, x, TYPE_ICE) && !b->bt[x].semi) { hurt(g, x, m->maxhp / 16); ctx(x, x); bt_msg(g, STRINGID_PKMNPELTEDBYHAIL)->hit = x; }
        if (w == 1 && abil(g, x) == ABILITY_RAIN_DISH && m->hp < m->maxhp) { heal_hp(g, x, m->maxhp / 16); ctx(x, x); C.scr = x; bt_msg(g, STRINGID_PKMNSXRESTOREDHPALITTLE2); }
    }
    faint_checks(g, -1);

    /* Future Sight / Wish */
    for (i = 0; i < 4; i++) {
        BtSide *s = &b->side[side_of(i)];
        int pos = i >> 1;
        if (s->fs_turns[pos] && --s->fs_turns[pos] == 0 && b_alive(g, i)) {
            MoveCtx m; memset(&m, 0, sizeof m);
            m.at = s->fs_by[pos]; m.mv = s->fs_move[pos]; bmove(g, m.mv, &m.md); m.type = TYPE_MYSTERY + 100;
            ctx(i, i); buf_move(g, 0, m.mv); C.def = i; bt_msg(g, STRINGID_PKMNTOOKATTACK);
            if (b->bt[i].protect) {} 
            deal(g, &m, i, s->fs_dmg[pos]);
            faint_checks(g, -1);
        }
        if (s->wish_turns[pos] && --s->wish_turns[pos] == 0 && b_alive(g, i)) {
            Mon *m = bmon(g, i);
            if (m->hp < m->maxhp) { heal_hp(g, i, s->wish_hp[pos]); ctx(i, i); mon_name(g->world, m, C.buf[0]); bt_msg(g, STRINGID_PKMNWISHCAMETRUE); }
        }
    }

    for (k = 0; k < n; k++) {
        int x = ord[k], he, p;
        Battler *X = &b->bt[x];
        Mon *m = bmon(g, x);
        if (!b_alive(g, x)) continue;
        if (X->ingrain && m->hp < m->maxhp) { heal_hp(g, x, m->maxhp / 16); ctx(x, x); bt_msg(g, STRINGID_PKMNABSORBEDNUTRIENTS); }
        he = hold(g, x, &p);
        if (he == HOLD_EFFECT_LEFTOVERS && m->hp < m->maxhp) { heal_hp(g, x, m->maxhp / 16); ctx(x, x); C.scr = x; C.item = m->item; bt_msg(g, STRINGID_PKMNSITEMRESTOREDHPALITTLE); }
        if (X->seeded_by >= 0 && b_alive(g, X->seeded_by ^ 0)) {
            int src = X->seeded_by, d;
            if (!b_alive(g, src)) { int alt = src ^ 2; src = b->dbl && b_alive(g, alt) ? alt : -1; }
            if (src >= 0) {
                d = hurt(g, x, m->maxhp / 8);
                ctx(x, src); bt_msg(g, STRINGID_PKMNSAPPEDBYLEECHSEED)->hit = x;
                if (abil(g, x) == ABILITY_LIQUID_OOZE) { hurt(g, src, d); ctx(src, x); bt_msg(g, STRINGID_ITSUCKEDLIQUIDOOZE)->hit = src; }
                else heal_hp(g, src, d);
                bt_event(g);
                if (faint_check_one(g, x, -1)) continue;
                faint_check_one(g, src, -1);
            }
        }
        if (!b_alive(g, x)) continue;
        if (m->status & STATUS1_POISON) { hurt(g, x, m->maxhp / 8); ctx(x, x); bt_msg(g, STRINGID_PKMNHURTBYPOISON)->hit = x; }
        else if (m->status & STATUS1_TOXIC_POISON) { int d = m->maxhp / 16 ? m->maxhp / 16 : 1; if (X->toxic < 15) X->toxic++; hurt(g, x, d * X->toxic); ctx(x, x); bt_msg(g, STRINGID_PKMNHURTBYPOISON)->hit = x; }
        if (m->status & STATUS1_BURN) { hurt(g, x, m->maxhp / 8); ctx(x, x); bt_msg(g, STRINGID_PKMNHURTBYBURN)->hit = x; }
        if (faint_check_one(g, x, -1)) continue;
        if (X->nightmare) {
            if (m->status & STATUS1_SLEEP) { hurt(g, x, m->maxhp / 4); ctx(x, x); bt_msg(g, STRINGID_PKMNLOCKEDINNIGHTMARE)->hit = x; }
            else X->nightmare = 0;
        }
        if (X->curse) { hurt(g, x, m->maxhp / 4); ctx(x, x); bt_msg(g, STRINGID_PKMNAFFLICTEDBYCURSE)->hit = x; }
        if (faint_check_one(g, x, -1)) continue;
        if (X->wrap) {
            X->wrap--;
            ctx(x, x); buf_move(g, 0, X->wrap_move);
            if (X->wrap) { hurt(g, x, m->maxhp / 16); bt_msg(g, STRINGID_PKMNHURTBY)->hit = x; }
            else { bt_msg(g, STRINGID_PKMNFREEDFROM); X->wrap_by = -1; }
            if (faint_check_one(g, x, -1)) continue;
        }
        if (X->uproar) {
            for (i = 0; i < 4; i++) if (b_alive(g, i) && (bmon(g, i)->status & STATUS1_SLEEP) && abil(g, i) != ABILITY_SOUNDPROOF) {
                bmon(g, i)->status = 0; b->bt[i].nightmare = 0; ctx(i, i); bt_msg(g, STRINGID_PKMNWOKEUPINUPROAR);
            }
            if (--X->uproar == 0) { ctx(x, x); bt_msg(g, STRINGID_PKMNCALMEDDOWN); }
        }
        if (X->disable_t && --X->disable_t == 0) { ctx(x, x); bt_msg(g, STRINGID_PKMNMOVEDISABLEDNOMORE); }
        if (X->encore_t) {
            int j; uint16_t *mv = b_moves(g, x);
            for (j = 0; j < 4; j++) if (mv[j] == X->encore_move) break;
            if (--X->encore_t == 0 || j == 4 || !b_pp(g, x)[j]) { X->encore_t = 0; ctx(x, x); bt_msg(g, STRINGID_PKMNENCOREENDED); }
        }
        if (X->lockon) X->lockon--;
        if (X->charge) X->charge--;
        if (X->taunt) X->taunt--;
        if (X->yawn && --X->yawn == 0 && !m->status && !uproar_on(g) && !b->side[side_of(x)].safeguard &&
            abil(g, x) != ABILITY_INSOMNIA && abil(g, x) != ABILITY_VITAL_SPIRIT) {
            m->status = (uint8_t)(rnd(b, 4) + 2); ctx(x, x); C.eff = x; bt_msg(g, STRINGID_PKMNFELLASLEEP);
        }
        if (abil(g, x) == ABILITY_SHED_SKIN && m->status && rnd(b, 3) == 0) {
            const char *dn = (m->status & STATUS1_SLEEP) ? "Schlaf" : (m->status & STATUS1_PSN_ANY) ? "Gift" : (m->status & STATUS1_BURN) ? "Verbrennung" : (m->status & STATUS1_FREEZE) ? "Eis" : "Paralyse";
            const char *en = (m->status & STATUS1_SLEEP) ? "sleep" : (m->status & STATUS1_PSN_ANY) ? "poison" : (m->status & STATUS1_BURN) ? "burn" : (m->status & STATUS1_FREEZE) ? "ice" : "paralysis";
            m->status = 0; ctx(x, x); C.scr = x; buf_status_name(g, 0, dn, en); bt_msg(g, STRINGID_PKMNSXCUREDITSYPROBLEM);
        }
        if (abil(g, x) == ABILITY_SPEED_BOOST && X->stg[STAT_SPEED] < 6 && X->turn_in > 1) { X->stg[STAT_SPEED]++; ctx(x, x); C.scr = x; bt_msg(g, STRINGID_PKMNRAISEDSPEED); }
        item_check(g, x, 0);
    }
    /* Perish Song */
    for (k = 0; k < n; k++) {
        int x = ord[k];
        Battler *X = &b->bt[x];
        if (!b_alive(g, x) || !X->perish) continue;
        X->perish--;
        ctx(x, x); buf_num(g, 0, X->perish); bt_msg(g, STRINGID_PKMNPERISHCOUNTFELL);
        if (!X->perish) { hurt(g, x, bmon(g, x)->hp); faint_check_one(g, x, -1); }
    }
    /* side conditions */
    for (i = 0; i < 2; i++) {
        BtSide *s = &b->side[i];
        int who = b_alive(g, i) ? i : (i | 2);
        if (s->reflect && --s->reflect == 0) { ctx(who, who); buf_move(g, 0, MOVE_REFLECT); bt_msg(g, STRINGID_PKMNSXWOREOFF); }
        if (s->light_screen && --s->light_screen == 0) { ctx(who, who); buf_move(g, 0, MOVE_LIGHT_SCREEN); bt_msg(g, STRINGID_PKMNSXWOREOFF); }
        if (s->mist && --s->mist == 0) { ctx(who, who); buf_move(g, 0, MOVE_MIST); bt_msg(g, STRINGID_PKMNSXWOREOFF); }
        if (s->safeguard && --s->safeguard == 0) { ctx(who, who); buf_move(g, 0, MOVE_SAFEGUARD); bt_msg(g, STRINGID_PKMNSAFEGUARDEXPIRED); }
    }
    faint_checks(g, -1);
}

/* ---- experience ------------------------------------------------------------------------------------------ */

static void level_up_moves(Game *g, int slot)
{
    Battle *b = &g->bt;
    Mon *p = &g->save.party[slot];
    uint16_t nm[4];
    int k, n = learnset_moves(g->world, p->species, p->level, 1, nm, 4);
    for (k = 0; k < n; k++) {
        int s, have = 0;
        MoveData md;
        for (s = 0; s < 4; s++) if (p->moves[s] == nm[k]) have = 1;
        if (have || move_data(g->world, nm[k], &md)) continue;
        for (s = 0; s < 4 && p->moves[s]; s++) ;
        if (s < 4) {
            p->moves[s] = nm[k]; p->pp[s] = md.pp;
            ctx(0, 0); mon_name(g->world, p, C.buf[0]); buf_move(g, 1, nm[k]);
            bt_msg(g, STRINGID_PKMNLEARNEDMOVE)->music = 0;
            /* the battler on the field knows it right away (moves live in the party mon) */
        } else {
            BtEvent *e = bt_event(g);
            e->learn_slot = slot + 1; e->learn_move = nm[k];
        }
    }
    (void)b;
}

static void give_exp(Game *g, int slot, int gain, int boosted)
{
    Battle *b = &g->bt;
    Mon *p = &g->save.party[slot];
    SpeciesData ps;
    BtEvent *e;
    if (!p->hp || p->level >= 100 || p->is_egg || species_data(g->world, p->species, &ps)) return;
    p->exp += (uint32_t)gain;
    ctx(0, 0); mon_name(g->world, p, C.buf[0]);
    buf_str(g, 1, boosted ? TX(g, " zusätzlich", " a boosted") : "");
    buf_num(g, 2, gain);
    e = bt_msg(g, STRINGID_PKMNGAINEDEXP);
    e->sound = SE_EXP;
    while (p->level < 100 && p->exp >= exp_for_level(g->world, ps.growth, p->level + 1)) {
        int oldmax = p->maxhp, k, on_field = -1, fr = p->friendship;
        p->level++;
        mon_calc_stats(g->world, p);
        if (p->hp) p->hp = (uint16_t)(p->hp + (p->maxhp - oldmax));
        fr += fr < 100 ? 5 : fr < 200 ? 3 : 2;
        p->friendship = (uint8_t)(fr > 255 ? 255 : fr);
        b->leveled[slot] = 1;
        for (k = 0; k < 4; k += 2) if (b->bt[k].in && b->bt[k].party == slot) on_field = k;
        if (on_field >= 0 && b->bt[on_field].transformed == 0) { /* stats come from the mon */ }
        ctx(0, 0); mon_name(g->world, p, C.buf[0]); buf_num(g, 1, p->level);
        e = bt_msg(g, STRINGID_PKMNGREWTOLV);
        e->music = 257;
        level_up_moves(g, slot);
    }
}

static void give_evs(Game *g, Mon *p, const SpeciesData *fs)
{
    int k, total = 0, mul = 1, he = item_hold(g, p->item, NULL);
    for (k = 0; k < 6; k++) total += p->ev[k];
    if (he == HOLD_EFFECT_MACHO_BRACE) mul *= 2;
    if (p->pokerus & 0x0F) mul *= 2;
    for (k = 0; k < 6; k++) {
        int add = fs->ev_yield[k] * mul;
        if (total + add > 510) add = 510 - total;
        if (p->ev[k] + add > 255) add = 255 - p->ev[k];
        if (add <= 0) continue;
        p->ev[k] = (uint8_t)(p->ev[k] + add); total += add;
    }
}

static void award_exp(Game *g, int fb)
{
    Battle *b = &g->bt;
    Mon *f = bmon(g, fb);
    SpeciesData fs;
    int k, np = 0, ns = 0, base, fslot = b->bt[fb].party;
    uint32_t me = g->save.trainer_id | (uint32_t)g->save.secret_id << 16;
    if (b->kind == BK_OLD_MAN || b->kind == BK_SAFARI || b->kind == BK_LINK || species_data(g->world, f->species, &fs)) return;
    for (k = 0; k < g->save.nparty; k++) {
        Mon *p = &g->save.party[k];
        if (!p->hp || p->is_egg) continue;
        if (b->participated[fslot][k]) np++;
        if (item_hold(g, p->item, NULL) == HOLD_EFFECT_EXP_SHARE) ns++;
    }
    if (!np) return;
    base = fs.exp_yield * f->level / 7;
    for (k = 0; k < g->save.nparty; k++) {
        Mon *p = &g->save.party[k];
        int gain = 0, share = item_hold(g, p->item, NULL) == HOLD_EFFECT_EXP_SHARE, boosted = 0;
        if (!p->hp || p->is_egg) continue;
        if (b->participated[fslot][k]) gain += ns ? (base / 2) / np : base / np;
        if (share) gain += (base / 2) / ns;
        if (!b->participated[fslot][k] && !share) continue;
        if (!gain) gain = 1;
        give_evs(g, p, &fs);
        if (item_hold(g, p->item, NULL) == HOLD_EFFECT_LUCKY_EGG) gain = gain * 150 / 100;
        if (b->trainer) gain = gain * 150 / 100;
        if (p->ot_id != me) { gain = gain * 150 / 100; boosted = 1; }
        if (p->level < 100) give_exp(g, k, gain, boosted);
    }
}

/* ---- catching ----------------------------------------------------------------------------------------- */

void bt_throw_ball(Game *g, unsigned ball)
{
    Battle *b = &g->bt;
    int t = b_alive(g, 1) ? 1 : 3, shakes, k;
    Mon *f = bmon(g, t);
    SpeciesData sd;
    BtEvent *e;
    double a, mul = 1.0;
    ctx(0, t); C.item = (uint16_t)ball;
    e = b->kind == BK_OLD_MAN || b->kind == BK_WALLY ? bt_msg(g, STRINGID_OLDMANUSEDITEM) : bt_msg(g, STRINGID_PLAYERUSEDITEM);
    e->sound = SE_BALL_THROW;
    if (b->kind != BK_OLD_MAN && b->kind != BK_WALLY) bag_remove(g, ball, 1);
    if (b->trainer) { bt_msg(g, STRINGID_TRAINERBLOCKEDBALL); bt_msg(g, STRINGID_DONTBEATHIEF); return; }
    if (b->kind == BK_GHOST || b->kind == BK_GHOST_SEEN) { bt_msg(g, STRINGID_ITDODGEDBALL); return; }
    species_data(g->world, f->species, &sd);
    if (b->kind == BK_SAFARI) sd.catch_rate = (uint8_t)(b->safari_catch * 1275 / 100 > 255 ? 255 : b->safari_catch * 1275 / 100);
    switch (ball) {
    case ITEM_ULTRA_BALL: mul = 2.0; break;
    case ITEM_GREAT_BALL: case ITEM_SAFARI_BALL: mul = 1.5; break;
    case ITEM_NET_BALL: mul = (has_type(g, t, TYPE_WATER) || has_type(g, t, TYPE_BUG)) ? 3.0 : 1.0; break;
    case ITEM_DIVE_BALL: mul = g->save.avatar == 2 ? 3.5 : 1.0; break;
    case ITEM_NEST_BALL: mul = f->level < 30 ? (40 - f->level) / 10.0 : 1.0; break;
    case ITEM_REPEAT_BALL: mul = (g->save.caught[f->species >> 3] >> (f->species & 7) & 1) ? 3.0 : 1.0; break;
    case ITEM_TIMER_BALL: mul = (b->turn + 10) / 10.0; if (mul > 4) mul = 4; break;
    default: break;
    }
    a = (3.0 * f->maxhp - 2.0 * f->hp) * sd.catch_rate * mul / (3.0 * f->maxhp);
    if (f->status & (STATUS1_SLEEP | STATUS1_FREEZE)) a *= 2; else if (f->status) a *= 1.5;
    if (ball == ITEM_MASTER_BALL || a >= 255 || b->kind == BK_OLD_MAN || b->kind == BK_WALLY) shakes = 4;
    else {
        double bb = 1048560.0 / sqrt(sqrt(16711680.0 / (a > 1 ? a : 1)));
        for (shakes = 0; shakes < 4 && rnd(b, 65536) < bb; shakes++) ;
    }
    for (k = 0; k < (shakes > 3 ? 3 : shakes) + 1; k++) { e = bt_event(g); e->ball = k; e->sound = k ? SE_BALL_BOUNCE : SE_BALL_OPEN; }
    if (shakes == 4) {
        ctx(0, t);
        e = bt_msg(g, STRINGID_GOTCHAPKMNCAUGHT2); e->ball = 4; e->music = 322; e->sound = SE_BALL_CLICK;
        b->outcome = 3;
        if (b->kind == BK_OLD_MAN || b->kind == BK_WALLY) return;   /* the old man's / Wally's catch */
        {
            Mon c = *f;
            int slot, wasnew = !(g->save.caught[c.species >> 3] >> (c.species & 7) & 1);
            c.status = 0; c.ball = (uint8_t)ball;
            if (ball == ITEM_LUXURY_BALL) c.friendship = 200;
            game_claim_mon(g, &c);
            if (wasnew && flag_get(g, sys_flag(g, SF_POKEDEX_GET))) { ctx(0, t); bt_msg(g, STRINGID_PKMNDATAADDEDTODEX)->ball = 4; }
            slot = game_give_mon_full(g, &c);
            if (slot >= 0) g->nick_mon = &g->save.party[slot];
            else {
                int box = box_store(g, &c);
                if (box >= 0) {
                    g->nick_mon = g->last_boxed;
                    mon_name(g->world, &c, g->str_var[2]);
                    { char tb[24]; snprintf(tb, sizeof tb, ui_de(g) ? "BOX %d" : "BOX %d", box + 1); gen3_encode(tb, g->str_var[1], 16); }
                    ctx(0, t); bt_msg(g, flag_get(g, rom_family(g->world->rom) == FAM_RS ? 0x84B : rom_family(g->world->rom) == FAM_E ? 0x8AB : 0x2B4) ? STRINGID_PKMNTRANSFERREDBILLSPC : STRINGID_PKMNTRANSFERREDSOMEONESPC)->ball = 4;
                } else { ctx(0, t); bt_msg(g, STRINGID_BOXISFULL)->ball = 4; }
            }
        }
        return;
    }
    ctx(0, t);
    e = bt_msg(g, STRINGID_PKMNBROKEFREE + (shakes > 3 ? 3 : shakes));
    e->ball = -2;
}

/* ---- items in battle -------------------------------------------------------------------------------- */

int bt_item_usable_in_battle(Game *g, unsigned item)
{
    (void)g;
    if (item_is_ball(item) || item_is_medicine(item)) return 1;
    return (item >= ITEM_GUARD_SPEC && item <= ITEM_X_SPECIAL) || item == ITEM_POKE_DOLL || item == ITEM_FLUFFY_TAIL || item == ITEM_POKE_FLUTE;
}

/* the player (user = battler choosing) uses an item; slot = party slot for medicine */
int bt_use_item(Game *g, int user, unsigned item, int slot)
{
    Battle *b = &g->bt;
    uint8_t msg[96];
    BtEvent *e;
    if (side_of(user) == 1) {                         /* trainer AI item */
        Mon *m = bmon(g, user);
        ctx(user, user); C.item = (uint16_t)item;
        bt_msg(g, STRINGID_TRAINER1USEDITEM)->sound = SE_USE_ITEM;
        if (item >= ITEM_X_ATTACK && item <= ITEM_X_SPECIAL) {
            static const int st[] = { STAT_ATK, STAT_DEF, STAT_SPEED, STAT_ACC, STAT_SPATK };
            int which = (int)(item - ITEM_X_ATTACK);
            if (which >= 0 && which < 5) stat_change(g, user, st[which], 1, user, 0);
        } else if (item == ITEM_GUARD_SPEC) { b->side[1].mist = 5; ctx(user, user); bt_msg(g, STRINGID_PKMNSHROUDEDINMIST); }
        else if (item == ITEM_DIRE_HIT) { b->bt[user].st2 |= BS2_FOCUS_ENERGY; ctx(user, user); bt_msg(g, STRINGID_PKMNGETTINGPUMPED); }
        else {
            int before = m->hp;
            item_use_on_mon(g, item, m, msg);
            if (m->hp > before) { ctx(user, user); bt_msg(g, STRINGID_PKMNREGAINEDHEALTH); }
            else { ctx(user, user); bt_msg(g, STRINGID_PKMNSTATUSNORMAL); b->bt[user].conf = 0; }
        }
        return 1;
    }
    if (item_is_ball(item)) { bt_throw_ball(g, item); return 1; }
    if (item == ITEM_POKE_DOLL || item == ITEM_FLUFFY_TAIL) {
        bag_remove(g, item, 1);
        ctx(user, user); C.item = (uint16_t)item; bt_msg(g, STRINGID_PLAYERUSEDITEM)->sound = SE_USE_ITEM;
        e = bt_msg(g, STRINGID_GOTAWAYSAFELY); e->sound = SE_FLEE;
        b->outcome = 2;
        return 1;
    }
    if (item >= ITEM_GUARD_SPEC && item <= ITEM_X_SPECIAL) {
        bag_remove(g, item, 1);
        ctx(user, user); C.item = (uint16_t)item; bt_msg(g, STRINGID_PLAYERUSEDITEM)->sound = SE_USE_ITEM;
        if (item == ITEM_GUARD_SPEC) { b->side[0].mist = 5; ctx(user, user); bt_msg(g, STRINGID_PKMNSHROUDEDINMIST); }
        else if (item == ITEM_DIRE_HIT) { b->bt[user].st2 |= BS2_FOCUS_ENERGY; ctx(user, user); bt_msg(g, STRINGID_PKMNGETTINGPUMPED); }
        else {
            static const int st[] = { STAT_ATK, STAT_DEF, STAT_SPEED, STAT_ACC, STAT_SPATK };
            int which = (int)(item - ITEM_X_ATTACK);
            if (which >= 0 && which < 5) stat_change(g, user, st[which], 1, user, 0);
        }
        return 1;
    }
    if (slot >= 0 && slot < g->save.nparty) {
        Mon *m = &g->save.party[slot];
        int k, field = -1;
        for (k = 0; k < 4; k += 2) if (b->bt[k].in && b->bt[k].party == slot) field = k;
        if (item_use_on_mon(g, item, m, msg)) {
            bag_remove(g, item, 1);
            ctx(user, user); C.item = (uint16_t)item;
            bt_msg(g, STRINGID_PLAYERUSEDITEM)->sound = SE_USE_ITEM;
            e = bt_event(g); memcpy(e->text, msg, 96); e->text[95] = 0xFF;
            if (field >= 0 && !m->status) { b->bt[field].nightmare = 0; }
            if (field >= 0 && (item == ITEM_FULL_HEAL || item == ITEM_FULL_RESTORE)) b->bt[field].conf = 0;
            if (field >= 0 && m->hp && !b->bt[field].in) bt_place(g, field, slot, 0);
            return 1;
        }
    }
    return 0;
}

/* ---- running ------------------------------------------------------------------------------------------ */

static void try_run_action(Game *g, int at)
{
    Battle *b = &g->bt;
    int o = foe_of(g, at), ps = bt_speed(g, at), fs = bt_speed(g, o), odds;
    BtEvent *e;
    if (b->trainer) { ctx(at, at); bt_msg(g, STRINGID_NORUNNINGFROMTRAINERS); return; }
    if (hold(g, at, NULL) == HOLD_EFFECT_CAN_ALWAYS_RUN) { ctx(at, at); C.item = bmon(g, at)->item; e = bt_msg(g, STRINGID_PKMNFLEDUSINGITS); e->sound = SE_FLEE; b->outcome = 2; return; }
    if (abil(g, at) == ABILITY_RUN_AWAY) { ctx(at, at); C.scr = at; e = bt_msg(g, STRINGID_PKMNFLEDUSING); e->sound = SE_FLEE; b->outcome = 2; return; }
    if ((!can_switch_out(g, at, 1) && b->kind != BK_GHOST) || b->kind == BK_FIRST) { ctx(at, at); bt_msg(g, STRINGID_CANTESCAPE); return; }
    b->runs++;
    odds = fs ? ps * 128 / fs + 30 * b->runs : 256;
    if (ps >= fs || odds > 255 || rnd(b, 256) < odds || b->kind == BK_GHOST) {
        e = bt_msg(g, STRINGID_GOTAWAYSAFELY); e->sound = SE_FLEE; b->outcome = 2;
        return;
    }
    bt_msg(g, STRINGID_CANTESCAPE);
}

/* ---- Safari Zone ---------------------------------------------------------------------------------------- */

static void safari_action(Game *g, int act)
{
    Battle *b = &g->bt;
    BtEvent *e;
    ctx(0, 1);
    switch (act) {
    case ACT_SAFARI_BALL:
        if (g->save.safari_balls > 0) g->save.safari_balls--;
        bt_throw_ball(g, ITEM_SAFARI_BALL);
        if (b->outcome < 0 && g->save.safari_balls <= 0) { ctx(0, 1); bt_msg(g, STRINGID_OUTOFSAFARIBALLS); b->outcome = 5; }
        break;
    case ACT_SAFARI_BAIT:
        bt_msg(g, STRINGID_THREWBAIT);
        b->safari_bait += rnd(b, 5) + 2; b->safari_rock = 0;
        b->safari_catch /= 2; if (b->safari_catch < 3) b->safari_catch = 3;
        b->safari_flee /= 2; if (b->safari_flee < 1) b->safari_flee = 1;
        break;
    case ACT_SAFARI_ROCK:
        bt_msg(g, STRINGID_THREWROCK);
        b->safari_rock += rnd(b, 5) + 2; b->safari_bait = 0;
        b->safari_catch *= 2; if (b->safari_catch > 20) b->safari_catch = 20;
        b->safari_flee *= 2; if (b->safari_flee > 20) b->safari_flee = 20;
        break;
    case ACT_SAFARI_GO:
        e = bt_msg(g, STRINGID_GOTAWAYSAFELY); e->sound = SE_FLEE; b->outcome = 2;
        return;
    }
    if (b->outcome >= 0) return;
    /* the wild mon's reaction */
    ctx(0, 1);
    if (b->safari_bait) { b->safari_bait--; bt_msg(g, STRINGID_PKMNEATING); }
    else if (b->safari_rock) { b->safari_rock--; bt_msg(g, STRINGID_PKMNANGRY); }
    else bt_msg(g, STRINGID_PKMNWATCHINGCAREFULLY);
    if (rnd(b, 100) < b->safari_flee * 5) {
        mon_name(g->world, bmon(g, 1), C.buf[0]);
        e = bt_msg(g, STRINGID_WILDPKMNFLED); e->sound = SE_FLEE; b->outcome = 4;
    }
}

/* ---- trainer AI ------------------------------------------------------------------------------------------ */

/* rough damage estimate (no randomness) for the AI */
static int est_damage(Game *g, int at, int t, unsigned mv)
{
    MoveCtx m;
    int d, f, fx;
    memset(&m, 0, sizeof m);
    m.at = at; m.mv = mv;
    if (bmove(g, mv, &m.md) || !is_damaging(&m.md)) return 0;
    m.type = m.md.type;
    if (m.md.effect == EFFECT_HIDDEN_POWER) hidden_power(bmon(g, at), &m.type, &m.power), m.md.power = (uint8_t)m.power;
    fx = fixed_damage(g, &m, t);
    type_mod(g, t, m.type, 100, &f);
    if (f & 1) return 0;
    if (fx == -2) return 0;
    if (fx >= 0) return fx;
    if (m.md.effect == EFFECT_OHKO) return bmon(g, at)->level >= bmon(g, t)->level ? bmon(g, t)->hp : 0;
    {
        uint32_t saved = g->bt.rng;
        d = base_damage(g, at, t, mv, move_power(g, &m, t), m.type, 0, 0);
        g->bt.rng = saved;
    }
    if (has_type(g, at, m.type)) d = d * 15 / 10;
    d = type_mod(g, t, m.type, d, &f);
    if (m.md.effect == EFFECT_MULTI_HIT) d *= 3;
    if (m.md.effect == EFFECT_DOUBLE_HIT || m.md.effect == EFFECT_TWINEEDLE) d *= 2;
    if ((abil(g, t) == ABILITY_LEVITATE && m.type == TYPE_GROUND) || (abil(g, t) == ABILITY_VOLT_ABSORB && m.type == TYPE_ELECTRIC) ||
        (abil(g, t) == ABILITY_WATER_ABSORB && m.type == TYPE_WATER) || (abil(g, t) == ABILITY_FLASH_FIRE && m.type == TYPE_FIRE) ||
        (abil(g, t) == ABILITY_WONDER_GUARD && !(f & 2))) return 0;
    return d;
}

static int ai_score(Game *g, int at, int t, unsigned mv, int flags)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[at], *D = &b->bt[t];
    Mon *am = bmon(g, at), *dm = bmon(g, t);
    MoveData md;
    int s = 100, e, dmg, st, delta;
    if (bmove(g, mv, &md)) return 0;
    e = md.effect;
    dmg = est_damage(g, at, t, mv);
    if (flags & AI_SCRIPT_CHECK_BAD_MOVE) {
        if (is_damaging(&md) && !dmg && e != EFFECT_PRESENT) s -= 10;
        if (abil(g, t) == ABILITY_SOUNDPROOF && in_list(sound_moves, mv)) s -= 10;
        switch (e) {
        case EFFECT_SLEEP: case EFFECT_YAWN: if (dm->status || abil(g, t) == ABILITY_INSOMNIA || abil(g, t) == ABILITY_VITAL_SPIRIT || D->yawn) s -= 10; break;
        case EFFECT_POISON: case EFFECT_TOXIC: if (dm->status || has_type(g, t, TYPE_POISON) || has_type(g, t, TYPE_STEEL) || abil(g, t) == ABILITY_IMMUNITY) s -= 10; break;
        case EFFECT_PARALYZE: { int f; type_mod(g, t, md.type, 100, &f); if (dm->status || abil(g, t) == ABILITY_LIMBER || (mv == MOVE_THUNDER_WAVE && (f & 1))) s -= 10; break; }
        case EFFECT_WILL_O_WISP: if (dm->status || has_type(g, t, TYPE_FIRE) || abil(g, t) == ABILITY_WATER_VEIL) s -= 10; break;
        case EFFECT_CONFUSE: case EFFECT_SWAGGER: case EFFECT_FLATTER: if (D->conf || abil(g, t) == ABILITY_OWN_TEMPO) s -= 5; break;
        case EFFECT_LEECH_SEED: if (D->seeded_by >= 0 || has_type(g, t, TYPE_GRASS)) s -= 10; break;
        case EFFECT_REFLECT: if (b->side[side_of(at)].reflect) s -= 10; break;
        case EFFECT_LIGHT_SCREEN: if (b->side[side_of(at)].light_screen) s -= 10; break;
        case EFFECT_SAFEGUARD: if (b->side[side_of(at)].safeguard) s -= 10; break;
        case EFFECT_MIST: if (b->side[side_of(at)].mist) s -= 10; break;
        case EFFECT_SPIKES: if (b->side[side_of(t)].spikes >= 3) s -= 10; break;
        case EFFECT_SUBSTITUTE: if (A->sub_hp || am->hp <= am->maxhp / 4) s -= 10; break;
        case EFFECT_FOCUS_ENERGY: if (A->st2 & BS2_FOCUS_ENERGY) s -= 10; break;
        case EFFECT_RESTORE_HP: case EFFECT_SOFTBOILED: case EFFECT_MORNING_SUN: case EFFECT_SYNTHESIS: case EFFECT_MOONLIGHT: case EFFECT_REST:
            if (am->hp >= am->maxhp) s -= 8;
            break;
        case EFFECT_DREAM_EATER: case EFFECT_NIGHTMARE: if (!(dm->status & STATUS1_SLEEP)) s -= 8; break;
        case EFFECT_OHKO: if (dm->level > am->level || abil(g, t) == ABILITY_STURDY) s -= 10; break;
        case EFFECT_RAIN_DANCE: if (b->weather == 1) s -= 8; break;
        case EFFECT_SUNNY_DAY: if (b->weather == 2) s -= 8; break;
        case EFFECT_SANDSTORM: if (b->weather == 3) s -= 8; break;
        case EFFECT_HAIL: if (b->weather == 4) s -= 8; break;
        case EFFECT_EXPLOSION: { int k, left = 0; for (k = 0; k < b->nfoe; k++) if (b->foe[k].hp) left++; if (left <= 1 && side_of(at) == 1) s -= 10; break; }
        case EFFECT_ATTRACT: { int ga = mon_gender(g->world, am), gd = mon_gender(g->world, dm); if (ga == 2 || gd == 2 || ga == gd || D->attract_to >= 0 || abil(g, t) == ABILITY_OBLIVIOUS) s -= 10; break; }
        case EFFECT_MEAN_LOOK: if (D->mean_look_by >= 0) s -= 10; break;
        case EFFECT_CURSE: break;
        case EFFECT_DISABLE: if (D->disable_t || !D->last_move) s -= 8; break;
        case EFFECT_ENCORE: if (D->encore_t || !D->last_move) s -= 8; break;
        case EFFECT_TAUNT: if (D->taunt) s -= 1; break;
        case EFFECT_FAKE_OUT: if (A->turn_in > 1) s -= 10; break;
        case EFFECT_SNORE: case EFFECT_SLEEP_TALK: if (!(am->status & STATUS1_SLEEP)) s -= 10; break;
        case EFFECT_SPIT_UP: case EFFECT_SWALLOW: if (!A->stockpile) s -= 10; break;
        case EFFECT_STOCKPILE: if (A->stockpile >= 3) s -= 10; break;
        case EFFECT_BELLY_DRUM: if (am->hp <= am->maxhp / 2) s -= 10; break;
        case EFFECT_HAZE: break;
        case EFFECT_ROAR: if (!b->trainer) s -= 5; break;
        case EFFECT_FUTURE_SIGHT: if (b->side[side_of(t)].fs_turns[t >> 1]) s -= 10; break;
        case EFFECT_HELPING_HAND: case EFFECT_FOLLOW_ME: if (!b->dbl) s -= 10; break;
        case EFFECT_TELEPORT: s -= 10; break;
        case EFFECT_COUNTER: case EFFECT_MIRROR_COAT: break;
        default: break;
        }
        if ((st = stat_effect_index(e, &delta))) {
            if (delta > 0 && A->stg[st] >= 6) s -= 10;
            if (delta < 0 && (D->stg[st] <= -6 || abil(g, t) == ABILITY_CLEAR_BODY || abil(g, t) == ABILITY_WHITE_SMOKE || b->side[side_of(t)].mist)) s -= 10;
        }
        if (md.power == 0 && D->sub_hp && md.target != MT_USER && md.target != MT_OPP_FIELD) s -= 8;
    }
    if (flags & AI_SCRIPT_TRY_TO_FAINT) {
        if (dmg >= dm->hp && dmg) { s += 4; if (md.priority > 0) s += 2; }
        else if (is_damaging(&md)) {
            uint16_t *mvs = b_moves(g, at); int k, best = 0;
            for (k = 0; k < 4; k++) if (mvs[k]) { int d = est_damage(g, at, t, mvs[k]); if (d > best) best = d; }
            if (dmg < best && rnd(b, 3) != 0) s -= 1;
        }
    }
    if (flags & AI_SCRIPT_CHECK_VIABILITY) {
        int f, eff;
        type_mod(g, t, md.type, 100, &f);
        eff = type_eff(g, t, md.type);
        if (is_damaging(&md) && eff >= 200 && rnd(b, 3) != 0) s += 1;
        if (is_damaging(&md) && eff > 0 && eff < 100) s -= 1;
        if ((e == EFFECT_RESTORE_HP || e == EFFECT_SOFTBOILED || e == EFFECT_MORNING_SUN || e == EFFECT_SYNTHESIS || e == EFFECT_MOONLIGHT)) {
            if (am->hp < am->maxhp / 3) s += 2; else if (am->hp > am->maxhp * 4 / 5) s -= 3;
        }
        if (e == EFFECT_REST && am->hp < am->maxhp / 2) s += 1;
        if ((st = stat_effect_index(e, &delta)) && delta > 0 && am->hp < am->maxhp / 2) s -= 2;
        if (e == EFFECT_EXPLOSION && am->hp > am->maxhp * 7 / 10) s -= 2;
        if ((e == EFFECT_SLEEP || e == EFFECT_PARALYZE || e == EFFECT_TOXIC || e == EFFECT_WILL_O_WISP) && !dm->status && rnd(b, 3)) s += 1;
        if (e == EFFECT_RECHARGE && dmg < dm->hp) s -= 1;
        (void)f;
    }
    if ((flags & AI_SCRIPT_SETUP_FIRST_TURN) && A->turn_in <= 1 && md.power == 0 && rnd(b, 10) < 7) s += 2;
    if ((flags & AI_SCRIPT_RISKY) && (e == EFFECT_OHKO || e == EFFECT_EXPLOSION || e == EFFECT_RECOIL) && rnd(b, 2)) s += 2;
    if ((flags & AI_SCRIPT_PREFER_STRONGEST_MOVE) && is_damaging(&md)) {
        uint16_t *mvs = b_moves(g, at); int k, best = 0;
        for (k = 0; k < 4; k++) if (mvs[k]) { int d = est_damage(g, at, t, mvs[k]); if (d > best) best = d; }
        if (dmg >= best) s += 2;
    }
    if ((flags & AI_SCRIPT_HP_AWARE) && md.power == 0 && am->hp < am->maxhp / 3 && e != EFFECT_RESTORE_HP && e != EFFECT_SOFTBOILED) s -= 2;
    if (b->dbl && (md.target == MT_FOES_ALLY) && b_alive(g, at ^ 2)) {
        int f; type_mod(g, at ^ 2, md.type, 100, &f);
        if (!(f & 1) && !(abil(g, at ^ 2) == ABILITY_LEVITATE && md.type == TYPE_GROUND)) s -= 3;
    }
    return s;
}

/* trainer item use (FR AI_TrySwitchOrUseItem, simplified) */
static int ai_item(Game *g, int at)
{
    Battle *b = &g->bt;
    Mon *m = bmon(g, at);
    int k;
    if (!b->trainer || side_of(at) != 1) return 0;
    for (k = 0; k < 4; k++) {
        unsigned it = b->trainer_items[k];
        int use = 0;
        if (!it) continue;
        switch (it) {
        case ITEM_FULL_RESTORE: use = m->hp < m->maxhp / 4 || (m->hp < m->maxhp && m->status && m->hp < m->maxhp / 2); break;
        case ITEM_HYPER_POTION: case ITEM_SUPER_POTION: case ITEM_POTION: case ITEM_MAX_POTION: case ITEM_FRESH_WATER: case ITEM_SODA_POP: case ITEM_LEMONADE:
            use = m->hp < m->maxhp / 4 && m->hp > 0; break;
        case ITEM_FULL_HEAL: use = m->status || b->bt[at].conf; break;
        case ITEM_PARALYZE_HEAL: use = (m->status & STATUS1_PARALYSIS) != 0; break;
        case ITEM_ANTIDOTE: use = (m->status & STATUS1_PSN_ANY) != 0; break;
        case ITEM_BURN_HEAL: use = (m->status & STATUS1_BURN) != 0; break;
        case ITEM_ICE_HEAL: use = (m->status & STATUS1_FREEZE) != 0; break;
        case ITEM_AWAKENING: use = (m->status & STATUS1_SLEEP) != 0; break;
        case ITEM_X_ATTACK: case ITEM_X_DEFEND: case ITEM_X_SPEED: case ITEM_X_ACCURACY: case ITEM_X_SPECIAL: case ITEM_DIRE_HIT:
            use = b->bt[at].turn_in == 0 && rnd(b, 2); break;
        case ITEM_GUARD_SPEC: use = b->bt[at].turn_in == 0 && !b->side[1].mist && rnd(b, 2); break;
        default: break;
        }
        if (use) {
            Battler *x = &b->bt[at];
            x->action = ACT_ITEM; x->act_item = (int)it; x->act_slot = x->party;
            b->trainer_items[k] = 0;
            return 1;
        }
    }
    return 0;
}

static int matchup(Game *g, Mon *m, int vs)
{
    SpeciesData sd;
    int k, best = 0;
    MoveData md;
    if (species_data(g->world, m->species, &sd)) return 0;
    for (k = 0; k < 4; k++) if (m->moves[k] && !bmove(g, m->moves[k], &md) && md.power) {
        int e = type_eff(g, vs, md.type) * (md.type == sd.types[0] || md.type == sd.types[1] ? 15 : 10);
        if (e > best) best = e;
    }
    return best;
}

/* best party mon for the AI to send in; -1 none */
static int pick_ai_switch(Game *g, int at)
{
    Battle *b = &g->bt;
    int side = side_of(at), np = party_count(g, side), k, best = -1, bs = -1, vs = foe_of(g, at);
    for (k = 0; k < np; k++) {
        Mon *m = party_mon(g, side, k);
        int sc;
        if (!m->hp || m->is_egg || !m->species) continue;
        if ((b->bt[side].in && b->bt[side].party == k) || (b->dbl && b->bt[side | 2].in && b->bt[side | 2].party == k)) continue;
        if (!b->trainer || (b->ai_flags & AI_SCRIPT_CHECK_VIABILITY) == 0) return k;   /* simple trainers: party order */
        sc = matchup(g, m, vs);
        if (sc > bs) { bs = sc; best = k; }
    }
    return best;
}

static void ai_choose(Game *g, int at)
{
    Battle *b = &g->bt;
    Battler *A = &b->bt[at];
    uint16_t *mv = b_moves(g, at);
    int k, t, best = -1000, bk[16], bt[16], nb = 0, flags = b->trainer ? b->ai_flags : 0;
    A->action = ACT_MOVE; A->act_switch = -1;
    if (A->charge_move || A->lock || A->uproar || (A->rollout && A->rollout < 5) || A->bide || A->recharge) { A->act_move = mv[0]; A->act_slot = 0; A->act_target = A->act_target >= 0 ? A->act_target : foe_of(g, at); return; }
    if (ai_item(g, at)) return;
    /* hopeless matchups / Perish Song: switch out */
    if (b->trainer && (flags & AI_SCRIPT_CHECK_VIABILITY) && can_switch_out(g, at, 1)) {
        int s = -1;
        if (A->perish == 1) s = pick_ai_switch(g, at);
        if (s >= 0) { A->action = ACT_SWITCH; A->act_switch = s; return; }
    }
    if (!any_move_usable(g, at)) { A->act_move = MOVE_STRUGGLE; A->act_slot = -1; A->act_target = foe_of(g, at); return; }
    if (!b->trainer || !flags) {                          /* wild: random usable move */
        int c[4], n = 0;
        for (k = 0; k < 4; k++) if (move_usable(g, at, k, 1)) c[n++] = k;
        k = c[rnd(b, n)];
        A->act_move = mv[k]; A->act_slot = k;
        A->act_target = foe_of(g, at);
        if (b->dbl) { int o = (at ^ 1) ^ (rnd(b, 2) ? 2 : 0); if (b_alive(g, o)) A->act_target = o; }
        if (A->encore_t) { for (k = 0; k < 4; k++) if (mv[k] == A->encore_move) { A->act_move = mv[k]; A->act_slot = k; } }
        return;
    }
    for (k = 0; k < 4; k++) {
        if (!move_usable(g, at, k, 1)) continue;
        for (t = at ^ 1; t < 4; t += 2) {
            int sc;
            if (!b_alive(g, t)) continue;
            sc = ai_score(g, at, t, mv[k], flags);
            if (sc > best) { best = sc; nb = 0; }
            if (sc == best && nb < 16) { bk[nb] = k; bt[nb] = t; nb++; }
            if (!b->dbl) break;
        }
    }
    if (!nb) { A->act_move = MOVE_STRUGGLE; A->act_slot = -1; A->act_target = foe_of(g, at); return; }
    k = rnd(b, nb);
    A->act_slot = bk[k]; A->act_move = mv[bk[k]]; A->act_target = bt[k];
    if (A->encore_t) { for (k = 0; k < 4; k++) if (mv[k] == A->encore_move) { A->act_move = mv[k]; A->act_slot = k; } }
    {
        MoveData md; bmove(g, (unsigned)A->act_move, &md);
        if (md.target == MT_USER || md.target == MT_USER_OR_SEL) A->act_target = at;
    }
}

/* ---- replacements and the end ---------------------------------------------------------------------------- */

static int mon_on_field(Game *g, int side, int k)
{
    Battle *b = &g->bt;
    return (b->bt[side].in && b->bt[side].party == k) || (b->dbl && b->bt[side | 2].in && b->bt[side | 2].party == k);
}

/* replacements available for the player (not on the field, alive) */
int player_reserve(Game *g) { return side_reserve(g, 0); }
int side_reserve(Game *g, int side)
{
    int k, n = 0;
    for (k = 0; k < party_count(g, side); k++) { Mon *m = party_mon(g, side, k); if (m->hp && !m->is_egg && m->species && !mon_on_field(g, side, k)) n++; }
    return n;
}

static void foe_replacements(Game *g)
{
    Battle *b = &g->bt;
    int i, s, sent[4] = { 0 };
    for (i = 1; i < 4; i += 2) {
        if (!b->bt[i].in || bmon(g, i)->hp) { if (!b->dbl && i == 3) break; continue; }
        s = pick_ai_switch(g, i);
        bt_leave(g, i);
        b->bt[i].in = 0;
        if (s >= 0) { send_out(g, i, s, 0); sent[i] = 1; }
        if (!b->dbl) break;
    }
    for (i = 1; i < 4; i += 2) if (sent[i]) bt_entry(g, i);
}

static void victory(Game *g)
{
    Battle *b = &g->bt;
    BtEvent *e;
    b->outcome = 0;
    if (b->kind == BK_LINK) {                                            /* co-op: no prize money */
        ctx(0, 1);
        e = bt_msg(g, STRINGID_PLAYERDEFEATEDTRAINER1);
        alt_msg(g, e, STRINGID_PLAYERLOSTAGAINSTENEMYTRAINER);
        e->music = (b->pvp ? PVP_SELF : 0) | (rom_family(g->world->rom) == FAM_FRLG ? 310 : 412);   /* MUS_VICTORY_TRAINER */
        e->trainer_pic = 1;
    } else if (b->trainer) {
        unsigned money = 0;
        const TrainerClassEntry *tc = trainer_class_entry(g->world, (unsigned)b->trainer_class);
        int last = b->foe[b->nfoe - 1].level, value = tc->money, k;
        money = (unsigned)(4 * last * value * (b->dbl ? 2 : 1));
        for (k = 0; k < g->save.nparty; k++) if (item_hold(g, g->save.party[k].item, NULL) == HOLD_EFFECT_DOUBLE_PRIZE && b->participated_any[k]) { money *= 2; break; }
        ctx(0, 1);
        e = bt_msg(g, STRINGID_PLAYERDEFEATEDTRAINER1);
        e->music = tc->victory_music;
        e->trainer_pic = 1;
        if (b->defeat_text) bt_msg(g, STRINGID_TRAINER1LOSETEXT)->trainer_pic = 1;
        g->save.money += money;
        if (g->save.money > 999999) g->save.money = 999999;
        ctx(0, 1); buf_num(g, 0, (int)money);
        bt_msg(g, STRINGID_PLAYERGOTMONEY)->trainer_pic = 1;
    } else if (b->nev) b->ev[b->nev - 1].music = 311;
    else bt_event(g)->music = 311;
    if (b->pay_day) {
        g->save.money += (unsigned)b->pay_day;
        if (g->save.money > 999999) g->save.money = 999999;
        ctx(0, 1); buf_num(g, 0, b->pay_day); bt_msg(g, STRINGID_PLAYERPICKEDUPMONEY);
    }
}

static void defeat(Game *g)
{
    Battle *b = &g->bt;
    b->outcome = 1;
    ctx(0, 1);
    if (b->early_rival && b->win_text) { bt_msg(g, STRINGID_TRAINER1WINTEXT)->trainer_pic = 1; return; }
    buf_num(g, 0, (int)whiteout_money_loss(g));
    if (b->kind == BK_LINK) {
        BtEvent *e = bt_msg(g, STRINGID_PLAYERLOSTAGAINSTENEMYTRAINER);
        alt_msg(g, e, STRINGID_PLAYERDEFEATEDTRAINER1);
        if (b->pvp) { e->music = PVP_OTHER | (rom_family(g->world->rom) == FAM_FRLG ? 310 : 412); e->trainer_pic = 1; }   /* the other side's victory */
    } else if (b->trainer) bt_msg(g, STRINGID_PLAYERLOSTAGAINSTENEMYTRAINER), bt_msg(g, STRINGID_PLAYERPAIDPRIZEMONEY);
    else { bt_msg(g, STRINGID_PLAYERWHITEOUT); bt_msg(g, STRINGID_PLAYERWHITEOUT2); }
    if (!b->no_blackout) g->blackout = 1;
}

/* After a turn: end of battle, or replacements. Returns 1 if the battle is over. */
static int finish_check(Game *g)
{
    Battle *b = &g->bt;
    int i;
    if (b->outcome < 0) {
        if (!side_can_fight(g, 1)) victory(g);
        else if (!side_can_fight(g, 0)) defeat(g);
    }
    if (b->outcome >= 0) { if (!b->nev) bt_event(g); b->ev[b->nev - 1].end = 1; return 1; }
    if (b->pvp) {                                        /* player vs player: both sides pick their replacements */
        for (i = 0; i < nbattlers(g); i++) {
            b->need_replace[i] = 0;
            if (b->bt[i].in && !bmon(g, i)->hp) { bt_leave(g, i); b->bt[i].in = 0; if (side_reserve(g, side_of(i)) > 0) b->need_replace[i] = 1; }
        }
        for (i = 0; i < 2; i++) if (b->dbl && b->need_replace[i] && b->need_replace[i | 2] && side_reserve(g, i) < 2) b->need_replace[i | 2] = 0;
        if (!b->nev) bt_event(g);
        return 0;
    }
    foe_replacements(g);
    for (i = 0; i < 4; i += 2) {
        b->need_replace[i] = 0;
        if (b->bt[i].in && !bmon(g, i)->hp) {
            bt_leave(g, i); b->bt[i].in = 0;
            if (player_reserve(g) > 0) b->need_replace[i] = 1;
        }
        if (!b->dbl) break;
    }
    /* doubles: only as many replacements as there are mons */
    if (b->need_replace[0] && b->need_replace[2] && player_reserve(g) < 2) b->need_replace[2] = 0;
    if (!b->nev) bt_event(g);
    return 0;
}

/* The player picked a replacement for position b */
void bt_replace_fainted(Game *g, int b, int slot)
{
    g->bt.need_replace[b] = 0;
    send_out(g, b, slot, 0);
}
void bt_after_replacements(Game *g) { int i; for (i = 0; i < 4; i += g->bt.pvp ? 1 : 2) if (b_alive(g, i) && g->bt.bt[i].turn_in == 0) bt_entry(g, i); finish_check(g); }

/* ---- starting ---------------------------------------------------------------------------------------- */

void bt_load_pic(Game *g, int b, unsigned species)
{
    Battle *bb = &g->bt;
    bb->pic_species[b] = (uint16_t)species;
    load_mon_pic(g->world, species, side_of(b), bb->pic[b], bb->pal[b]);
}

static void wild_item(Game *g, Mon *m)
{
    SpeciesData sd;
    int r;
    if (species_data(g->world, m->species, &sd)) return;
    if (sd.items[0] && sd.items[0] == sd.items[1]) { m->item = sd.items[0]; return; }
    r = rnd(&g->bt, 100);
    if (r < 45) return;
    if (r < 95) m->item = sd.items[0];
    else m->item = sd.items[1];
}

static int first_alive(Game *g, int side, int skip)
{
    int k, n = party_count(g, side);
    for (k = 0; k < n; k++) { Mon *m = party_mon(g, side, k); if (m->hp && !m->is_egg && m->species && k != skip) return k; }
    return -1;
}

static void common_start(Game *g)
{
    Battle *b = &g->bt;
    int k, p0, p2 = -1, f0, f2 = -1;
    BtEvent *e;
    b->active = 1; b->phase = BP_EVENTS; b->cursor = 0; b->move_cursor = 0; b->runs = 0; b->turn = 0;
    b->rng = b->rng * 22695477u + (uint32_t)g->frame + (uint32_t)g->rng_seed + 1;
    memset(b->bt, 0, sizeof b->bt); memset(b->side, 0, sizeof b->side);
    for (k = 0; k < 4; k++) b->bt[k].wrap_by = b->bt[k].seeded_by = b->bt[k].attract_to = b->bt[k].mean_look_by = b->bt[k].lockon_on = b->bt[k].bide_target = -1;
    b->side[0].follow_by = b->side[1].follow_by = -1;
    b->weather = 0; b->weather_t = 0;
    memset(b->participated, 0, sizeof b->participated); memset(b->participated_any, 0, sizeof b->participated_any);
    memset(b->leveled, 0, sizeof b->leveled); memset(b->used_held, 0, sizeof b->used_held); memset(b->need_replace, 0, sizeof b->need_replace);
    b->nlearn = 0; b->forced_switch = 0; b->hidden_foe = 0; b->sub_cursor = 0; b->pay_day = 0; b->baton_pending = -1;
    b->nev = 0; b->cur_ev = -1; b->wait = 0; b->outcome = -1; b->cur_b = 0;
    b->kind = g->battle_kind; g->battle_kind = BK_NORMAL;
    b->pvp = g->link_peer && b->kind == BK_LINK; b->pvp_wait = 0; for (k = 0; k < 4; k++) b->pvp_pick[k] = -1;
    if (b->kind == BK_SAFARI) {
        SpeciesData sd; species_data(g->world, b->foe[0].species, &sd);
        b->safari_catch = sd.catch_rate * 100 / 1275; b->safari_flee = sd.safari_flee * 100 / 1275;
        b->safari_bait = b->safari_rock = 0;
    }
    if (b->dbl && (first_alive(g, 0, -1) < 0 || first_alive(g, 0, first_alive(g, 0, -1)) < 0)) b->dbl = 0;
    p0 = first_alive(g, 0, -1); if (p0 < 0) p0 = 0;
    if (b->dbl) p2 = first_alive(g, 0, p0);
    f0 = first_alive(g, 1, -1); if (f0 < 0) f0 = 0;
    if (b->dbl) { f2 = first_alive(g, 1, f0); if (f2 < 0) b->dbl = 0; }
    b->ppic_ok = !load_pic_tables(g->world, world_asset(g->world, "gTrainerBackPicTable"), world_asset(g->world, "gTrainerBackPicPaletteTable"),
                                  b->kind == BK_OLD_MAN || b->kind == BK_WALLY ? 2u : g->save.gender ? 1u : 0u, b->ppic, b->ppal);
    b->prev_music = g->want_music;
    /* foes appear */
    bt_place(g, 1, f0, 0);
    if (b->dbl) bt_place(g, 3, f2, 0);
    if (b->kind != BK_OLD_MAN) b->bt[0].in = 0;
    ctx(0, 1);
    if (b->trainer) {
        e = bt_say(g, "{P} möchte kämpfen!", "{P} would like to battle!");
        e->trainer_pic = 1;
        b->bt[1].in = 0; if (b->dbl) b->bt[3].in = 0;
        snap(g, e);
        bt_place(g, 1, f0, 0);
        if (b->dbl) bt_place(g, 3, f2, 0);
        ctx(1, 1);
        if (b->dbl) { C.def = 3; e = bt_say(g, "{P} setzt {A} und {D} ein!", "{P} sent out {A} and {D}!"); e->sendout = 3; alt_say(g, e, "Los, {A} und {D}!", "Go! {A} and {D}!"); }
        else { e = bt_say(g, "{P} setzt {A} ein!", "{P} sent out {A}!"); e->sendout = 1; alt_say(g, e, "Los, {A}!", "Go! {A}!"); }
        e->cry = bmon(g, 1)->species; e->trainer_pic = 2;
    } else if (b->kind == BK_GHOST) {
        e = bt_say(g, "Der GEIST erscheint!", "The GHOST appeared!"); e->trainer_pic = 2;
        ctx(1, 1); bt_say(g, "Verflixt! Der GEIST kann nicht identifiziert werden!", "Darn! The GHOST can't be ID'd!");
    } else if (b->kind == BK_GHOST_SEEN) {
        e = bt_say(g, "Der GEIST erscheint!", "The GHOST appeared!"); e->trainer_pic = 2;
        bt_msg(g, STRINGID_SILPHSCOPEUNVEILED); bt_msg(g, STRINGID_GHOSTWASMAROWAK);
    } else {
        e = bt_event(g);
        {
            uint8_t nm[16]; char pre[48]; int n = 0;
            mon_name(g->world, bmon(g, 1), nm);
            snprintf(pre, sizeof pre, "%s", ui_de(g) ? "Ein wildes " : "Wild ");
            n = cpys(e->text, n, 190, pre); n = cpy(e->text, n, 190, nm); n = cpys(e->text, n, 190, ui_de(g) ? " erscheint!" : " appeared!");
            e->text[n] = 0xFF;
        }
        e->cry = bmon(g, 1)->species; e->trainer_pic = 2; e->sendout = 1;
    }
    if (b->kind == BK_OLD_MAN || b->kind == BK_SAFARI) {
        b->bt[0].in = 0;
    } else {
        bt_place(g, 0, p0, 0);
        if (b->dbl && p2 >= 0) bt_place(g, 2, p2, 0);
        ctx(0, 0);
        if (b->dbl && p2 >= 0) { C.def = 2; e = bt_say(g, "Los, {A} und {D}!", "Go! {A} and {D}!"); e->sendout = 2; alt_say(g, e, "{P} setzt {A} und {D} ein!", "{P} sent out {A} and {D}!"); }
        else { e = bt_say(g, "Los, {A}!", "Go! {A}!"); e->sendout = 0; alt_say(g, e, "{P} setzt {A} ein!", "{P} sent out {A}!"); }
        e->cry = bmon(g, 0)->species;
    }
    for (k = 0; k < 4; k++) if (b_alive(g, k)) bt_load_pic(g, k, bmon(g, k)->species);
    {   /* entry effects by speed */
        int ord[4], n = 0, i, j;
        for (i = 0; i < 4; i++) if (b_alive(g, i)) ord[n++] = i;
        for (i = 1; i < n; i++) for (j = i; j > 0 && bt_speed(g, ord[j]) > bt_speed(g, ord[j - 1]); j--) { int t = ord[j]; ord[j] = ord[j - 1]; ord[j - 1] = t; }
        for (i = 0; i < n; i++) bt_entry(g, ord[i]);
    }
    for (k = 0; k < 4; k++) { b->shown_hp[k] = b->hp[k] = 0; b->maxhp[k] = 1; b->species[k] = 0; b->present[k] = 0; }
    g->want_music = b->music;
    g->fade = 16; g->fade_dir = -2;
}

void battle_start_wild(Game *g, unsigned species, int level)
{
    Battle *b = &g->bt;
    memset(b->trainer_name, 0xFF, sizeof b->trainer_name);
    memset(b->tclass_name, 0xFF, sizeof b->tclass_name); memset(b->tname, 0xFF, sizeof b->tname);
    b->trainer = 0; b->nfoe = 1; b->early_rival = 0; b->defeat_text = 0; b->win_text = 0; b->no_blackout = 0; b->dbl = 0;
    b->trainer_class = 0; b->ai_flags = 0; memset(b->trainer_items, 0, sizeof b->trainer_items);
    b->rng ^= (uint32_t)rand();
    mon_create(g->world, &b->foe[0], species, level, b->rng * 2654435761u + (uint32_t)g->frame);
    if (flag_get(g, sys_flag(g, SF_SAFARI_MODE)) && g->battle_kind == BK_NORMAL) g->battle_kind = BK_SAFARI;
    if (g->battle_kind != BK_OLD_MAN && g->battle_kind != BK_WALLY && g->battle_kind != BK_GHOST && g->battle_kind != BK_GHOST_SEEN) wild_item(g, &b->foe[0]);
    b->music = g->battle_kind == BK_LEGENDARY ? (species == SPECIES_MEWTWO ? 340 : species == SPECIES_DEOXYS ? 339 : 341) : 298;
    if (rom_family(g->world->rom) != FAM_FRLG) b->music = rom_family(g->world->rom) == FAM_E ? 474 : 457;   /* MUS_VS_WILD (Hoenn legendaries: M7) */
    b->no_blackout = g->battle_kind == BK_FIRST;                        /* CB2_EndFirstBattle goes back to the script */
    if (!g->save.nparty) return;
    common_start(g);
}

void battle_start_trainers(Game *g, unsigned tid, unsigned tid2, uint32_t defeat_text, uint32_t win_text)
{
    Battle *b = &g->bt;
    const TrainerEntry *te = trainer_entry(g->world, tid);
    const TrainerClassEntry *tc;
    int k, c, ntot;
    if (!g->save.nparty || !te || !te->nparty) return;
    tc = trainer_class_entry(g->world, te->cls);
    b->trainer_class = te->cls;
    b->dbl = te->dbl;
    b->ai_flags = (int)te->ai_flags;
    for (k = 0; k < 4; k++) b->trainer_items[k] = te->items[k];
    memset(b->trainer_name, 0xFF, sizeof b->trainer_name);
    memset(b->tclass_name, 0xFF, sizeof b->tclass_name); memset(b->tname, 0xFF, sizeof b->tname);
    c = 0;
    if (!tc->rival) {                                                    /* class + name; rivals by name only */
        while (c < 12 && tc->name[c] != 0xFF) { b->trainer_name[c] = b->tclass_name[c] = tc->name[c]; c++; }
        b->trainer_name[c++] = 0x00;
    }
    {
        int nn = 0;
        /* rivals and the champion always carry the player's chosen rival name (battle_message.c: by trainer
           class; the German ROM stores "BJÖRN" there, not the {RIVAL} placeholder) */
        if ((te->name[0] == 0xFD && te->name[1] == 0x06) || tc->rival) {
            for (k = 0; g->save.rival_name[k] != 0xFF && c < 23 && k < 8; k++) { b->trainer_name[c++] = g->save.rival_name[k]; b->tname[nn++] = g->save.rival_name[k]; }
        } else
            for (k = 0; k < 11 && te->name[k] != 0xFF && c < 23; k++) { b->trainer_name[c++] = te->name[k]; b->tname[nn++] = te->name[k]; }
        b->tname[nn] = 0xFF;
    }
    b->trainer_name[c] = 0xFF;
    b->trainer = 1; b->trainer_id = (int)tid; b->nfoe = ntot = te->nparty;
    b->defeat_text = defeat_text; b->win_text = win_text; b->early_rival = 0; b->no_blackout = 0;
    b->music = tc->battle_music;
    b->tpic_ok = !load_pic_tables(g->world, world_asset(g->world, "gTrainerFrontPicTable"), world_asset(g->world, "gTrainerFrontPicPaletteTable"),
                                  te->pic, b->tpic, b->tpal);
    if (tid2) {                                                          /* two opponents (Emerald's multi battles): one party, a double battle */
        const TrainerEntry *t2 = trainer_entry(g->world, tid2);
        if (t2) { b->dbl = 1; ntot = b->nfoe + t2->nparty > 6 ? 6 : b->nfoe + t2->nparty; flag_set(g, 0x500 + tid2, 1); }
    }
    for (k = 0; k < ntot; k++) {
        const TrainerEntry *tt = k < b->nfoe ? te : trainer_entry(g->world, tid2);
        const TrainerMon *tm = &tt->party[k < b->nfoe ? k : k - b->nfoe];
        Mon *f = &b->foe[k];
        int m;
        mon_create(g->world, f, tm->species, (int)tm->level, tid * 7919u + (uint32_t)k * 104729u);
        { int q; for (q = 0; q < 6; q++) f->iv[q] = (uint8_t)(tm->iv * 31 / 255); mon_calc_stats(g->world, f); f->hp = f->maxhp; }
        if (tt->held_items) f->item = tm->item;
        if (tt->custom_moves && (tm->moves[0] | tm->moves[1] | tm->moves[2] | tm->moves[3])) {   /* per member: one without moves keeps its own */
            MoveData md;
            memset(f->moves, 0, sizeof f->moves);
            for (m = 0; m < 4; m++) {
                unsigned mv = tm->moves[m];
                f->moves[m] = (uint16_t)mv;
                f->pp[m] = (mv && !move_data(g->world, mv, &md)) ? md.pp : 0;
            }
        }
    }
    b->nfoe = ntot;
    if (g->battle_kind == BK_SAFARI) g->battle_kind = BK_NORMAL;
    common_start(g);
}

void battle_start_link(Game *g, const Mon *party, int n, const uint8_t *name, int gender)
{
    Battle *b = &g->bt;
    int fam = rom_family(g->world->rom), k;
    unsigned pic = fam == FAM_FRLG ? 135u : fam == FAM_RS ? 0u : 71u;   /* Red / Brendan; +1 Leaf / May */
    if (!g->save.nparty || n < 1) return;
    if (n > 6) n = 6;
    b->trainer_class = 0; b->dbl = 0; b->ai_flags = 7;                   /* check bad moves, try to KO, check viability */
    memset(b->trainer_items, 0, sizeof b->trainer_items);
    memset(b->trainer_name, 0xFF, sizeof b->trainer_name);
    memset(b->tclass_name, 0xFF, sizeof b->tclass_name); memset(b->tname, 0xFF, sizeof b->tname);
    for (k = 0; k < 10 && name[k] != 0xFF; k++) b->trainer_name[k] = b->tname[k] = name[k];
    b->trainer = 1; b->trainer_id = 0; b->nfoe = n;
    b->defeat_text = b->win_text = 0; b->early_rival = 0; b->no_blackout = 1;
    b->music = fam == FAM_FRLG ? 297 : fam == FAM_RS ? 459 : 476;       /* MUS_VS_TRAINER */
    b->tpic_ok = !load_pic_tables(g->world, world_asset(g->world, "gTrainerFrontPicTable"), world_asset(g->world, "gTrainerFrontPicPaletteTable"),
                                  pic + (gender ? 1u : 0u), b->tpic, b->tpal);
    for (k = 0; k < n; k++) b->foe[k] = party[k];
    g->battle_kind = BK_LINK;
    common_start(g);
}

/* ---- player vs player ----------------------------------------------------------------------------------- */

static int8_t flip8(int8_t v) { return v >= 0 ? (int8_t)(v ^ 1) : v; }
static int flipi(int v) { return v >= 0 ? v ^ 1 : v; }

/* dst's view of the battle src runs: the sides swapped (dst's team is side 0), the events as dst reads them.
 * dst's party is the copy src fights against; the display state (pics, shown HP) stays dst's own. */
void bt_pvp_mirror(Game *dst, Game *src)
{
    Battle *s = &src->bt, *d = &dst->bt;
    int k, i;
    d->active = s->active; d->trainer = 1; d->trainer_id = 0; d->kind = s->kind; d->dbl = s->dbl;
    d->outcome = s->outcome == 0 ? 1 : s->outcome == 1 ? 0 : s->outcome;
    memcpy(d->foe, src->save.party, sizeof d->foe); d->nfoe = src->save.nparty;
    memcpy(dst->save.party, s->foe, sizeof s->foe); dst->save.nparty = s->nfoe;
    for (k = 0; k < 4; k++) {
        Battler *x = &d->bt[k];
        *x = s->bt[k ^ 1];
        x->wrap_by = flip8(x->wrap_by); x->seeded_by = flip8(x->seeded_by); x->attract_to = flip8(x->attract_to);
        x->mean_look_by = flip8(x->mean_look_by); x->lockon_on = flip8(x->lockon_on); x->bide_target = flip8(x->bide_target);
        x->phys_by = flipi(x->phys_by); x->spec_by = flipi(x->spec_by); x->act_target = flipi(x->act_target);
        d->need_replace[k] = s->need_replace[k ^ 1];
        d->pvp_pick[k] = -1;
    }
    for (i = 0; i < 2; i++) {
        d->side[i] = s->side[i ^ 1];
        d->side[i].follow_by = flip8(d->side[i].follow_by);
        for (k = 0; k < 2; k++) d->side[i].fs_by[k] = flipi(d->side[i].fs_by[k]);
        memcpy(d->used_held[i], s->used_held[i ^ 1], sizeof d->used_held[i]);
    }
    d->weather = s->weather; d->weather_t = s->weather_t; d->turn = s->turn; d->first_turn_done = s->first_turn_done;
    d->baton_pending = flipi(s->baton_pending);
    d->nev = s->nev; d->cur_ev = -1;
    for (i = 0; i < s->nev; i++) {
        const BtEvent *e = &s->ev[i];
        BtEvent *f = &d->ev[i];
        *f = *e;
        for (k = 0; k < 4; k++) {
            f->hp[k] = e->hp[k ^ 1]; f->maxhp[k] = e->maxhp[k ^ 1]; f->species[k] = e->species[k ^ 1];
            f->level[k] = e->level[k ^ 1]; f->status[k] = e->status[k ^ 1]; f->present[k] = e->present[k ^ 1];
        }
        if (e->text2[0] != 0xFF) memcpy(f->text, e->text2, sizeof f->text);
        f->text2[0] = 0xFF;
        f->hit = flipi(e->hit); f->sendout = flipi(e->sendout);
        f->learn_slot = 0;
        f->music = e->music & PVP_OTHER ? e->music & 0xFFFF : e->music & PVP_SELF ? 0 : e->music;
    }
}

void battle_start_pvp(Game *a, Game *b)
{
    Battle *d = &b->bt;
    int fam = rom_family(a->world->rom), k;
    unsigned pic = fam == FAM_FRLG ? 135u : fam == FAM_RS ? 0u : 71u;
    if (!a->save.nparty || !b->save.nparty) return;
    a->link_peer = b; b->link_peer = a;
    battle_start_link(a, b->save.party, b->save.nparty, b->save.player_name, b->save.gender);
    if (!a->bt.active) { a->link_peer = b->link_peer = NULL; return; }
    /* b's own record of the battle: a as the trainer, its display state fresh */
    d->phase = BP_EVENTS; d->cursor = d->move_cursor = d->sub_cursor = 0; d->wait = 0; d->forced_switch = 0; d->pending_menu = 0;
    d->runs = 0; d->cur_b = 0; d->bag_item = 0; d->nlearn = 0; d->pay_day = 0; d->hidden_foe = 0; d->hit_t = 0; d->ball_t = 0;
    d->trainer_class = 0; d->ai_flags = 0; memset(d->trainer_items, 0, sizeof d->trainer_items);
    memset(d->leveled, 0, sizeof d->leveled); memset(d->participated, 0, sizeof d->participated); memset(d->participated_any, 0, sizeof d->participated_any);
    memset(d->trainer_name, 0xFF, sizeof d->trainer_name);
    memset(d->tclass_name, 0xFF, sizeof d->tclass_name); memset(d->tname, 0xFF, sizeof d->tname);
    for (k = 0; k < 10 && a->save.player_name[k] != 0xFF; k++) d->trainer_name[k] = d->tname[k] = a->save.player_name[k];
    d->defeat_text = d->win_text = 0; d->early_rival = 0; d->no_blackout = 1; d->music = a->bt.music;
    d->tpic_ok = !load_pic_tables(b->world, world_asset(b->world, "gTrainerFrontPicTable"), world_asset(b->world, "gTrainerFrontPicPaletteTable"),
                                  pic + (a->save.gender ? 1u : 0u), d->tpic, d->tpal);
    d->ppic_ok = !load_pic_tables(b->world, world_asset(b->world, "gTrainerBackPicTable"), world_asset(b->world, "gTrainerBackPicPaletteTable"),
                                  b->save.gender ? 1u : 0u, d->ppic, d->ppal);
    for (k = 0; k < 4; k++) { d->shown_hp[k] = d->hp[k] = 0; d->maxhp[k] = 1; d->species[k] = 0; d->present[k] = 0; d->pic_species[k] = 0; }
    d->prev_music = b->want_music;
    d->pvp = 2; d->pvp_wait = 0;
    bt_pvp_mirror(b, a);
    b->want_music = d->music;
    b->fade = 16; b->fade_dir = -2;
}

void battle_start_trainer(Game *g, unsigned tid, uint32_t defeat_text, uint32_t win_text)
{
    battle_start_trainers(g, tid, 0, defeat_text, win_text);
}

/* ---- the end --------------------------------------------------------------------------------------------- */

static void pickup(Game *g)
{
    static const struct { uint16_t item; uint8_t chance; } items[] = {
        { ITEM_ORAN_BERRY, 15 }, { ITEM_CHERI_BERRY, 25 }, { ITEM_CHESTO_BERRY, 35 }, { ITEM_PECHA_BERRY, 45 }, { ITEM_RAWST_BERRY, 55 },
        { ITEM_ASPEAR_BERRY, 65 }, { ITEM_PERSIM_BERRY, 75 }, { ITEM_TM10, 80 }, { ITEM_PP_UP, 85 }, { ITEM_RARE_CANDY, 90 },
        { ITEM_NUGGET, 95 }, { ITEM_SPELON_BERRY, 96 }, { ITEM_PAMTRE_BERRY, 97 }, { ITEM_WATMEL_BERRY, 98 }, { ITEM_DURIN_BERRY, 99 }, { ITEM_BELUE_BERRY, 100 } };
    int k, j;
    for (k = 0; k < g->save.nparty; k++) {
        Mon *m = &g->save.party[k];
        if (m->is_egg || m->item || mon_ability(g->world, m) != ABILITY_PICKUP || rnd(&g->bt, 10)) continue;
        { int r = rnd(&g->bt, 100); for (j = 0; j < 15 && items[j].chance <= r; j++) ; m->item = items[j].item; }
    }
}

void bt_finish(Game *g)
{
    Battle *b = &g->bt;
    int k;
    for (k = 0; k < 4; k++) { if (b->bt[k].in) { bt_leave(g, k); } }
    for (k = 0; k < 4; k += 2) if (b->bt[k].in) unmimic(g, k);
    /* items used up by the player's mons stay gone; knocked-off / stolen states are kept as they are */
    if (b->outcome != 1) pickup(g);
    b->active = 0;
    /* VAR_RESULT stays as the script left it (Mauville: Wally's yes/no); GetBattleOutcome reads b->outcome */
    game_msg_close(g);
    g->want_music = g->saved_music > 0 ? g->saved_music : g->map_music;
    g->fade = 16; g->fade_dir = -1;
}
