/* Turn-based battle (Gen-3 rules, simplified): wild and trainer battles, 1 vs 1. */
#include "game.h"
#include "lz77.h"
#include "gen3text.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

enum { ST_ATK, ST_DEF, ST_SPE, ST_SPA, ST_SPD, ST_ACC, ST_EVA };
enum { S_SLP = 7, S_PSN = 0x08, S_BRN = 0x10, S_FRZ = 0x20, S_PAR = 0x40, S_TOX = 0x80 };

static int de(const Game *g) { return g->world->rom->profile && g->world->rom->profile->lang == LANG_DE; }
#define TX(g, d, e) (de(g) ? (d) : (e))

static int rnd(Battle *b, int n)
{
    b->rng = b->rng * 1103515245u + 12345u;
    return n > 0 ? (int)((b->rng >> 16) % (unsigned)n) : 0;
}

static Mon *pl(Game *g) { return &g->party[g->bt.pl_i]; }
static Mon *foe(Game *g) { return &g->bt.foe[g->bt.foe_i]; }
static Mon *mon_of(Game *g, int side) { return side == 0 ? pl(g) : foe(g); }

/* ---- pictures --------------------------------------------------------------------- */

static int load_pic(Game *g, int side, unsigned species)
{
    const World *w = g->world;
    const Rom *r = w->rom;
    int tgt = r->profile && r->profile->lang == LANG_DE;
    uint32_t pt, pal, o;
    size_t n;
    uint8_t *raw;
    int i, t, px;
    Battle *b = &g->bt;
    if (symmap_lookup(w->sym, side ? "gMonFrontPicTable" : "gMonBackPicTable", tgt, &pt) ||
        symmap_lookup(w->sym, "gMonPaletteTable", tgt, &pal)) return -1;
    memset(b->pic[side], 0, sizeof b->pic[side]);
    b->pic_species[side] = (uint16_t)species;
    o = rom_u32(r, pt + species * 8);
    if ((o >> 24) != 8) return -1;
    raw = lz77_decompress(r->data + (o & 0xFFFFFF), r->size - (o & 0xFFFFFF), &n);
    if (raw && n >= 2048)
        for (t = 0; t < 64; t++)
            for (px = 0; px < 64; px++) {
                int tx = t & 7, ty = t >> 3, x = px & 7, y = px >> 3;
                uint8_t v = raw[t * 32 + (y * 8 + x) / 2];
                v = (x & 1) ? v >> 4 : v & 15;
                b->pic[side][(ty * 8 + y) * 64 + tx * 8 + x] = v;
            }
    free(raw);
    o = rom_u32(r, pal + species * 8);
    if ((o >> 24) == 8) {
        raw = lz77_decompress(r->data + (o & 0xFFFFFF), r->size - (o & 0xFFFFFF), &n);
        if (raw && n >= 32)
            for (i = 0; i < 16; i++) {
                unsigned c = raw[i * 2] | raw[i * 2 + 1] << 8;
                b->pal[side][i] = 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
            }
        free(raw);
    }
    return 0;
}

/* ---- messages --------------------------------------------------------------------- */

static void cat(uint8_t *out, int *n, const char *s)
{
    uint8_t tmp[128];
    int l = gen3_encode(s, tmp, sizeof tmp);
    if (*n + l > 100) return;
    memcpy(out + *n, tmp, (size_t)l);
    *n += l;
}
static void cat3(uint8_t *out, int *n, const uint8_t *t)
{
    for (; *t != 0xFF && *n < 100; t++) out[(*n)++] = *t;
}

/* Name with side prefix ("Gegnerisches X" / "Foe X"). */
static void side_name(Game *g, int side, uint8_t *out)
{
    int n = 0;
    uint8_t nm[16];
    species_name(g->world, mon_of(g, side)->species, nm);
    if (side == 1) cat(out, &n, g->bt.trainer ? TX(g, "Gegnerisches ", "Foe ") : TX(g, "Wildes ", "Wild "));
    cat3(out, &n, nm);
    out[n] = 0xFF;
}

/* Template tokens: {A} actor, {T} target, {M} move, {N} number, {S} stat, {P} trainer name. */
static void fmt(Game *g, uint8_t *out, const char *tmpl, int actor, int target, unsigned move, int num, const char *stat)
{
    int n = 0;
    uint8_t nm[24];
    char buf[24], lit[160];
    while (*tmpl) {
        if (*tmpl == '{' && tmpl[2] == '}') {
            char k = tmpl[1];
            if (k == 'A') { side_name(g, actor, nm); cat3(out, &n, nm); }
            else if (k == 'T') { side_name(g, target, nm); cat3(out, &n, nm); }
            else if (k == 'M') { move_name(g->world, move, nm); cat3(out, &n, nm); }
            else if (k == 'N') { snprintf(buf, sizeof buf, "%d", num); cat(out, &n, buf); }
            else if (k == 'S') cat(out, &n, stat ? stat : "");
            else if (k == 'P') cat3(out, &n, g->bt.trainer_name);
            tmpl += 3;
        } else {
            int l = 0;
            while (*tmpl && !(*tmpl == '{' && tmpl[2] == '}') && l < (int)sizeof lit - 1) lit[l++] = *tmpl++;
            lit[l] = 0;
            cat(out, &n, lit);
        }
    }
    out[n] = 0xFF;
}

static BtEvent *push(Game *g, const char *tmpl, int actor, int target, unsigned move, int num, const char *stat)
{
    Battle *b = &g->bt;
    BtEvent *e;
    int s;
    if (b->nev >= 47) return &b->ev[46];
    e = &b->ev[b->nev++];
    memset(e, 0, sizeof *e);
    fmt(g, e->text, tmpl, actor, target, move, num, stat);
    for (s = 0; s < 2; s++) {
        Mon *m = mon_of(g, s);
        e->hp[s] = (int16_t)m->hp; e->maxhp[s] = (int16_t)m->maxhp; e->species[s] = m->species; e->level[s] = m->level;
    }
    return e;
}
#define PUSH(g, d, e, a, t, mv, n, st) push(g, TX(g, d, e), a, t, mv, n, st)

static void snapshot_last(Game *g)
{
    Battle *b = &g->bt;
    BtEvent *e;
    int s;
    if (!b->nev) return;
    e = &b->ev[b->nev - 1];
    for (s = 0; s < 2; s++) {
        Mon *m = mon_of(g, s);
        e->hp[s] = (int16_t)m->hp; e->maxhp[s] = (int16_t)m->maxhp; e->species[s] = m->species; e->level[s] = m->level;
    }
}

/* ---- combat ------------------------------------------------------------------------ */

static int stat_mul(int v, int stage)
{
    return stage >= 0 ? v * (2 + stage) / 2 : v * 2 / (2 - stage);
}
static int acc_mul(int v, int stage)
{
    return stage >= 0 ? v * (3 + stage) / 3 : v * 3 / (3 - stage);
}

static const char *stat_name(Game *g, int s)
{
    static const char *dn[7] = { "Angriff", "Verteidigung", "Initiative", "Spezial-Angriff", "Spezial-Abwehr", "Genauigkeit", "Fluchtwert" };
    static const char *en[7] = { "Attack", "Defense", "Speed", "Sp. Atk", "Sp. Def", "Accuracy", "Evasiveness" };
    return de(g) ? dn[s] : en[s];
}

static void change_stage(Game *g, int side, int stat, int delta, int actor)
{
    Battle *b = &g->bt;
    int8_t *s = &b->stage[side][stat];
    int nv = *s + delta;
    (void)actor;
    if (nv > 6) nv = 6;
    if (nv < -6) nv = -6;
    if (nv == *s) {
        BtEvent *e = PUSH(g, "{S} von {T} kann nicht weiter ", "{T}'s {S} won't go any ", side, side, 0, 0, stat_name(g, stat));
        int n = 0;
        while (e->text[n] != 0xFF) n++;
        cat(e->text, &n, delta > 0 ? TX(g, "steigen", "higher") : TX(g, "sinken", "lower")); cat(e->text, &n, "!"); e->text[n] = 0xFF;
        return;
    }
    *s = (int8_t)nv;
    {
        const char *w = delta >= 2 ? TX(g, "stark gestiegen", "rose sharply") : delta > 0 ? TX(g, "gestiegen", "rose") :
                        delta <= -2 ? TX(g, "stark gesunken", "fell harshly") : TX(g, "gesunken", "fell");
        BtEvent *e = PUSH(g, "{S} von {T} ist ", "{T}'s {S} ", side, side, 0, 0, stat_name(g, stat));
        int n = 0;
        while (e->text[n] != 0xFF) n++;
        cat(e->text, &n, w); cat(e->text, &n, "!"); e->text[n] = 0xFF;
    }
}

static int can_status(const Mon *m) { return m->hp && !(m->status & 0xFF); }

static void inflict(Game *g, int side, int status)
{
    Mon *m = mon_of(g, side);
    SpeciesData sd;
    if (!can_status(m)) {
        PUSH(g, "Es hat keine Wirkung auf {T}...", "It doesn't affect {T}...", side, side, 0, 0, NULL);
        return;
    }
    species_data(g->world, m->species, &sd);
    if ((status == S_PSN || status == S_TOX) && (sd.types[0] == 3 || sd.types[1] == 3 || sd.types[0] == 8 || sd.types[1] == 8)) {
        PUSH(g, "Es hat keine Wirkung auf {T}...", "It doesn't affect {T}...", side, side, 0, 0, NULL);
        return;
    }
    if (status == S_SLP) m->status = (uint8_t)(1 + rnd(&g->bt, 4));
    else m->status = (uint8_t)status;
    if (status == S_TOX) g->bt.toxic[side] = 0;
    switch (status) {
    case S_PSN: case S_TOX: PUSH(g, "{T} wurde vergiftet!", "{T} was poisoned!", side, side, 0, 0, NULL); break;
    case S_BRN: PUSH(g, "{T} wurde verbrannt!", "{T} was burned!", side, side, 0, 0, NULL); break;
    case S_FRZ: PUSH(g, "{T} ist eingefroren!", "{T} was frozen solid!", side, side, 0, 0, NULL); break;
    case S_PAR: PUSH(g, "{T} ist paralysiert! Es kann kaum angreifen!", "{T} is paralyzed! It may be unable to move!", side, side, 0, 0, NULL); break;
    default: PUSH(g, "{T} ist eingeschlafen!", "{T} fell asleep!", side, side, 0, 0, NULL); break;
    }
}

static int is_physical(int type) { return type < 9; }

static int calc_damage(Game *g, int as, unsigned move, const MoveData *md, int *crit, int *eff_out)
{
    Battle *b = &g->bt;
    Mon *a = mon_of(g, as), *d = mon_of(g, as ^ 1);
    SpeciesData sa, sdf;
    int phys = is_physical(md->type), atk, def, dmg, eff, e1, e2;
    (void)move;
    species_data(g->world, a->species, &sa); species_data(g->world, d->species, &sdf);
    atk = stat_mul(phys ? a->atk : a->spa, b->stage[as][phys ? ST_ATK : ST_SPA]);
    def = stat_mul(phys ? d->def : d->spd, b->stage[as ^ 1][phys ? ST_DEF : ST_SPD]);
    if (def < 1) def = 1;
    *crit = md->effect == 43 ? rnd(b, 4) == 0 : rnd(b, 16) == 0;
    dmg = (2 * a->level / 5 + 2) * md->power * atk / def / 50 + 2;
    if (phys && (a->status & S_BRN)) dmg /= 2;
    if (*crit) dmg *= 2;
    if (md->type == sa.types[0] || md->type == sa.types[1]) dmg = dmg * 3 / 2;
    e1 = type_effect(g->world, md->type, sdf.types[0]);
    e2 = sdf.types[1] != sdf.types[0] ? type_effect(g->world, md->type, sdf.types[1]) : 10;
    eff = e1 * e2;                                          /* 100 = normal */
    dmg = dmg * eff / 100;
    dmg = dmg * (85 + rnd(b, 16)) / 100;
    if (dmg < 1 && eff > 0) dmg = 1;
    *eff_out = eff;
    return dmg;
}

static void damage_mon(Mon *m, int dmg)
{
    m->hp = (uint16_t)(dmg >= m->hp ? 0 : m->hp - dmg);
}

static void use_move(Game *g, int as, int slot)
{
    Battle *b = &g->bt;
    Mon *a = mon_of(g, as), *d = mon_of(g, as ^ 1);
    MoveData md;
    unsigned move = slot == 4 ? 165 : a->moves[slot];
    int hits = 1, h, crit, eff, dmg, acc;
    if (!move || move_data(g->world, move, &md)) return;
    if (slot < 4 && a->pp[slot]) a->pp[slot]--;
    PUSH(g, "{A} setzt {M} ein!", "{A} used {M}!", as, as ^ 1, move, 0, NULL);
    /* accuracy */
    acc = md.accuracy;
    if (acc && md.effect != 17) {
        acc = acc_mul(acc, b->stage[as][ST_ACC]);
        acc = acc * 3 / (3 + (b->stage[as ^ 1][ST_EVA] > 0 ? b->stage[as ^ 1][ST_EVA] : 0));
        if (b->stage[as ^ 1][ST_EVA] < 0) acc = acc * (3 - b->stage[as ^ 1][ST_EVA]) / 3;
        if (rnd(b, 100) >= acc) { PUSH(g, "Die Attacke von {A} ging daneben!", "{A}'s attack missed!", as, as ^ 1, move, 0, NULL); return; }
    }
    if (md.power == 0) {
        int e = md.effect;
        if (e >= 10 && e <= 16) change_stage(g, as, e - 10, 1, as);
        else if (e >= 50 && e <= 56) change_stage(g, as, e - 50, 2, as);
        else if (e >= 18 && e <= 24) change_stage(g, as ^ 1, e - 18, -1, as);
        else if (e >= 58 && e <= 64) change_stage(g, as ^ 1, e - 58, -2, as);
        else if (e == 1) inflict(g, as ^ 1, S_SLP);
        else if (e == 66) inflict(g, as ^ 1, S_PSN);
        else if (e == 33) inflict(g, as ^ 1, S_TOX);
        else if (e == 67) inflict(g, as ^ 1, S_PAR);
        else if (e == 32) {
            int heal = a->maxhp / 2;
            if (a->hp == a->maxhp) PUSH(g, "Aber es schlug fehl!", "But it failed!", as, as, move, 0, NULL);
            else { a->hp = (uint16_t)(a->hp + heal > a->maxhp ? a->maxhp : a->hp + heal); PUSH(g, "{A} erholt sich!", "{A} regained health!", as, as, move, 0, NULL); }
        } else PUSH(g, "Aber es schlug fehl!", "But it failed!", as, as, move, 0, NULL);
        return;
    }
    if (md.effect == 29) { hits = 2 + rnd(b, 4); if (hits > 3 && rnd(b, 2)) hits -= 1; }
    else if (md.effect == 44 || md.effect == 77) hits = 2;
    for (h = 0; h < hits && d->hp; h++) {
        dmg = calc_damage(g, as, move, &md, &crit, &eff);
        if (eff == 0) { PUSH(g, "Es hat keine Wirkung auf {T}...", "It doesn't affect {T}...", as, as ^ 1, move, 0, NULL); return; }
        if (md.effect == 41) dmg = 40;                      /* Dragon Rage */
        else if (md.effect == 87) dmg = a->level;           /* Seismic Toss style */
        damage_mon(d, dmg);
        { BtEvent *e = PUSH(g, "", "", as, as ^ 1, move, 0, NULL); (void)e; }
        if (crit && dmg) PUSH(g, "Ein Volltreffer!", "A critical hit!", as, as ^ 1, move, 0, NULL);
        if (eff > 100) PUSH(g, "Das war sehr effektiv!", "It's super effective!", as, as ^ 1, move, 0, NULL);
        else if (eff < 100) PUSH(g, "Das war nicht sehr effektiv...", "It's not very effective...", as, as ^ 1, move, 0, NULL);
        if (md.effect == 3 && dmg) {                        /* absorb */
            int heal = dmg / 2 > 0 ? dmg / 2 : 1;
            a->hp = (uint16_t)(a->hp + heal > a->maxhp ? a->maxhp : a->hp + heal);
            PUSH(g, "{T} wurde Energie entzogen!", "{T} had its energy drained!", as, as ^ 1, move, 0, NULL);
        }
        if (md.effect == 48 && dmg) {
            damage_mon(a, dmg / 4 > 0 ? dmg / 4 : 1);
            PUSH(g, "{A} wurde durch den Rückstoß verletzt!", "{A} is hit with recoil!", as, as, move, 0, NULL);
        }
        if (md.effect == 7) { a->hp = 0; snapshot_last(g); }
    }
    if (hits > 1) PUSH(g, "Die Attacke traf {N}-mal!", "Hit {N} time(s)!", as, as ^ 1, move, hits, NULL);
    if (d->hp && md.sec_chance == 0 && (md.effect == 2 || md.effect == 4 || md.effect == 5 || md.effect == 6)) md.sec_chance = 10;
    if (d->hp && rnd(b, 100) < md.sec_chance) {
        int e = md.effect;
        if (e == 2) inflict(g, as ^ 1, S_PSN);
        else if (e == 4) inflict(g, as ^ 1, S_BRN);
        else if (e == 5) inflict(g, as ^ 1, S_FRZ);
        else if (e == 6) inflict(g, as ^ 1, S_PAR);
        else if (e >= 68 && e <= 74) change_stage(g, as ^ 1, e - 68, -1, as);
    }
}

static int pick_foe_move(Game *g)
{
    Mon *m = foe(g);
    int k, ok[4], n = 0;
    for (k = 0; k < 4; k++) if (m->moves[k] && m->pp[k]) ok[n++] = k;
    return n ? ok[rnd(&g->bt, n)] : 4;
}

/* Returns 1 if the mon can act this turn (handles sleep/freeze/paralysis). */
static int can_act(Game *g, int side)
{
    Mon *m = mon_of(g, side);
    if (m->status & 7) {
        m->status = (uint8_t)((m->status & ~7) | ((m->status & 7) - 1));
        if (m->status & 7) { PUSH(g, "{A} schläft tief und fest.", "{A} is fast asleep.", side, side, 0, 0, NULL); return 0; }
        PUSH(g, "{A} ist aufgewacht!", "{A} woke up!", side, side, 0, 0, NULL);
    }
    if (m->status & S_FRZ) {
        if (rnd(&g->bt, 5) == 0) { m->status &= (uint8_t)~S_FRZ; PUSH(g, "{A} ist aufgetaut!", "{A} thawed out!", side, side, 0, 0, NULL); }
        else { PUSH(g, "{A} ist eingefroren.", "{A} is frozen solid!", side, side, 0, 0, NULL); return 0; }
    }
    if ((m->status & S_PAR) && rnd(&g->bt, 4) == 0) {
        PUSH(g, "{A} ist paralysiert und kann sich nicht bewegen!", "{A} is paralyzed! It can't move!", side, side, 0, 0, NULL);
        return 0;
    }
    return 1;
}

static void end_of_turn(Game *g, int side)
{
    Mon *m = mon_of(g, side);
    int d;
    if (!m->hp) return;
    if (m->status & (S_PSN | S_TOX)) {
        d = m->maxhp / 8;
        if (m->status & S_TOX) { if (g->bt.toxic[side] < 15) g->bt.toxic[side]++; d = m->maxhp * g->bt.toxic[side] / 16; }
        if (d < 1) d = 1;
        damage_mon(m, d);
        PUSH(g, "{A} wird durch Gift geschädigt!", "{A} is hurt by poison!", side, side, 0, 0, NULL);
    } else if (m->status & S_BRN) {
        d = m->maxhp / 8; if (d < 1) d = 1;
        damage_mon(m, d);
        PUSH(g, "{A} wird durch die Verbrennung geschädigt!", "{A} is hurt by its burn!", side, side, 0, 0, NULL);
    }
}

/* ---- experience / progression --------------------------------------------------------- */

static void award_exp(Game *g)
{
    Battle *b = &g->bt;
    Mon *p = pl(g), *f = foe(g);
    SpeciesData fs, ps;
    int gain, lv;
    if (!p->hp) return;
    species_data(g->world, f->species, &fs); species_data(g->world, p->species, &ps);
    gain = fs.exp_yield * f->level / 7;
    if (b->trainer) gain = gain * 3 / 2;
    if (gain < 1) gain = 1;
    p->exp += (uint32_t)gain;
    PUSH(g, "{A} erhält {N} EP!", "{A} gained {N} Exp. Points!", 0, 0, 0, gain, NULL);
    while (p->level < 100 && p->exp >= exp_for_level(g->world, ps.growth, p->level + 1)) {
        uint16_t nm[4];
        int k, n;
        p->level++;
        mon_calc_stats(g->world, p);
        p->hp = (uint16_t)(p->hp + 0);
        lv = p->level;
        PUSH(g, "{A} erreicht Lv. {N}!", "{A} grew to Lv. {N}!", 0, 0, 0, lv, NULL);
        n = learnset_moves(g->world, p->species, lv, 1, nm, 4);
        for (k = 0; k < n; k++) {
            int s, have = 0;
            MoveData md;
            for (s = 0; s < 4; s++) if (p->moves[s] == nm[k]) have = 1;
            if (have) continue;
            for (s = 0; s < 4 && p->moves[s]; s++) ;
            if (s < 4 && !move_data(g->world, nm[k], &md)) {
                p->moves[s] = nm[k]; p->pp[s] = md.pp;
                PUSH(g, "{A} hat {M} gelernt!", "{A} learned {M}!", 0, 0, nm[k], 0, NULL);
            }
        }
    }
}

/* ---- turn ---------------------------------------------------------------------------- */

static void after_faint(Game *g)
{
    Battle *b = &g->bt;
    if (!foe(g)->hp) {
        PUSH(g, "{T} wurde besiegt!", "{T} fainted!", 1, 1, 0, 0, NULL);
        award_exp(g);
        if (b->foe_i + 1 < b->nfoe) {
            b->foe_i++;
            if (b->trainer) {
                PUSH(g, "{P} schickt {T} in den Kampf!", "{P} sends out {T}!", 1, 1, 0, 0, NULL);
                memset(b->stage[1], 0, sizeof b->stage[1]);
            }
            return;
        }
        b->outcome = 0;
        if (b->trainer) PUSH(g, "Du hast gegen {P} gewonnen!", "You defeated {P}!", 1, 1, 0, 0, NULL);
        b->ev[b->nev - 1].end = 1;
        return;
    }
    if (!pl(g)->hp) {
        int k, next = -1;
        PUSH(g, "{A} wurde besiegt!", "{A} fainted!", 0, 0, 0, 0, NULL);
        for (k = 0; k < g->nparty; k++) if (g->party[k].hp) { next = k; break; }
        if (next < 0) {
            b->outcome = 1;
            PUSH(g, "Du hast keine einsatzfähigen POKéMON mehr!", "You have no more POKéMON that can fight!", 0, 0, 0, 0, NULL);
            b->ev[b->nev - 1].end = 1;
        } else {
            b->pl_i = next;
            memset(b->stage[0], 0, sizeof b->stage[0]);
            PUSH(g, "Los! {A}!", "Go! {A}!", 0, 0, 0, 0, NULL);
        }
    }
}

static void run_turn(Game *g, int pslot)
{
    Battle *b = &g->bt;
    int fslot = pick_foe_move(g), order[2], pspe, fspe, pp = 0, fp = 0, k;
    MoveData md;
    b->nev = 0; b->cur_ev = 0;
    pspe = stat_mul(pl(g)->spe, b->stage[0][ST_SPE]); if (pl(g)->status & S_PAR) pspe /= 4;
    fspe = stat_mul(foe(g)->spe, b->stage[1][ST_SPE]); if (foe(g)->status & S_PAR) fspe /= 4;
    if (pslot >= 0 && pslot < 4 && !move_data(g->world, pl(g)->moves[pslot], &md)) pp = md.priority;
    if (fslot >= 0 && fslot < 4 && !move_data(g->world, foe(g)->moves[fslot], &md)) fp = md.priority;
    if (pp != fp) order[0] = pp > fp ? 0 : 1;
    else if (pspe != fspe) order[0] = pspe > fspe ? 0 : 1;
    else order[0] = rnd(b, 2);
    order[1] = order[0] ^ 1;
    for (k = 0; k < 2; k++) {
        int s = order[k], slot = s == 0 ? pslot : fslot;
        if (!mon_of(g, s)->hp || !mon_of(g, s ^ 1)->hp) continue;
        if (slot < 0) {
            if (s == 1) { PUSH(g, "{A} hat keine Attacken mehr!", "{A} has no moves left!", s, s, 0, 0, NULL); }
            continue;
        }
        if (!can_act(g, s)) continue;
        use_move(g, s, slot);
        if (!foe(g)->hp || !pl(g)->hp) break;
    }
    if (pl(g)->hp && foe(g)->hp) {
        end_of_turn(g, order[0]);
        end_of_turn(g, order[1]);
    }
    after_faint(g);
    if (!b->nev) PUSH(g, "...", "...", 0, 0, 0, 0, NULL);
}

/* ---- setup ---------------------------------------------------------------------------- */

static void common_start(Game *g)
{
    Battle *b = &g->bt;
    int k;
    b->active = 1; b->phase = BP_INTRO; b->cursor = 0; b->move_cursor = 0; b->runs = 0;
    b->rng = b->rng * 22695477u + (uint32_t)g->frame + 1;
    memset(b->stage, 0, sizeof b->stage);
    b->pl_i = 0;
    for (k = 0; k < g->nparty; k++) if (g->party[k].hp) { b->pl_i = k; break; }
    b->foe_i = 0; b->nev = 0; b->cur_ev = 0; b->wait = 0; b->outcome = 2;
    load_pic(g, 0, pl(g)->species);
    load_pic(g, 1, foe(g)->species);
    b->hp[0] = b->shown_hp[0] = (int16_t)pl(g)->hp; b->maxhp[0] = (int16_t)pl(g)->maxhp;
    b->hp[1] = b->shown_hp[1] = (int16_t)foe(g)->hp; b->maxhp[1] = (int16_t)foe(g)->maxhp;
    b->species[0] = pl(g)->species; b->species[1] = foe(g)->species;
    b->level[0] = pl(g)->level; b->level[1] = foe(g)->level;
    if (b->trainer) {
        PUSH(g, "{P} will kämpfen!", "{P} would like to battle!", 1, 1, 0, 0, NULL);
        PUSH(g, "{P} schickt {T} in den Kampf!", "{P} sends out {T}!", 1, 1, 0, 0, NULL);
    } else PUSH(g, "Ein wildes {T} erscheint!", "A wild {T} appeared!", 1, 1, 0, 0, NULL);
    PUSH(g, "Los! {A}!", "Go! {A}!", 0, 0, 0, 0, NULL);
    b->phase = BP_EVENTS;
    b->cur_ev = -1; b->wait = 0;
}

void battle_start_wild(Game *g, unsigned species, int level)
{
    Battle *b = &g->bt;
    memset(b->trainer_name, 0xFF, sizeof b->trainer_name);
    b->trainer = 0; b->nfoe = 1;
    mon_create(g->world, &b->foe[0], species, level, (uint32_t)rand() * 2654435761u);
    if (!g->nparty) return;
    common_start(g);
}

void battle_start_trainer(Game *g, unsigned tid, uint32_t win_text, uint32_t lose_text)
{
    Battle *b = &g->bt;
    const Rom *r = g->world->rom;
    uint32_t t, o, party;
    int k, flags, n;
    if (!g->nparty || symmap_lookup(g->world->sym, "gTrainers", r->profile && r->profile->lang == LANG_DE, &t)) return;
    o = t + tid * 40;
    if (o + 40 > r->size) return;
    flags = r->data[o]; n = r->data[o + 0x20];
    party = rom_u32(r, o + 0x24);
    if ((party >> 24) != 8 || n < 1) return;
    party &= 0xFFFFFF;
    memset(b->trainer_name, 0xFF, sizeof b->trainer_name);
    for (k = 0; k < 11 && r->data[o + 4 + k] != 0xFF; k++) b->trainer_name[k] = r->data[o + 4 + k];
    b->trainer = 1; b->trainer_id = (int)tid; b->nfoe = n > 6 ? 6 : n;
    b->win_text = win_text; b->lose_text = lose_text;
    for (k = 0; k < b->nfoe; k++) {
        int stride = (flags & 1) ? 16 : 8, mo = (flags & 2) ? 8 : 6, m;
        uint32_t e = party + (uint32_t)k * (uint32_t)stride;
        unsigned iv = r->data[e] | r->data[e + 1] << 8, lvl = r->data[e + 2], sp = r->data[e + 4] | r->data[e + 5] << 8;
        mon_create(g->world, &b->foe[k], sp, (int)lvl, tid * 7919u + (uint32_t)k * 104729u);
        (void)iv;
        if (flags & 1) {
            MoveData md;
            memset(b->foe[k].moves, 0, sizeof b->foe[k].moves);
            for (m = 0; m < 4; m++) {
                unsigned mv = r->data[e + mo + m * 2] | r->data[e + mo + m * 2 + 1] << 8;
                b->foe[k].moves[m] = (uint16_t)mv;
                b->foe[k].pp[m] = (mv && !move_data(g->world, mv, &md)) ? md.pp : 0;
            }
        }
    }
    common_start(g);
}

/* ---- update --------------------------------------------------------------------------- */

static void finish(Game *g)
{
    Battle *b = &g->bt;
    b->active = 0;
    g->save.svars[0xD] = (uint16_t)b->outcome;
    game_msg_close(g);
}

static int try_run(Game *g)
{
    Battle *b = &g->bt;
    int ps = pl(g)->spe, fs = foe(g)->spe, f;
    b->nev = 0; b->cur_ev = 0;
    if (b->trainer) { PUSH(g, "Du kannst nicht vor einem Trainerkampf fliehen!", "No! There's no running from a Trainer battle!", 0, 0, 0, 0, NULL); return 0; }
    b->runs++;
    f = fs ? ps * 128 / fs + 30 * b->runs : 256;
    if (ps >= fs || (f & 0xFF) > rnd(b, 256) || f > 255) {
        PUSH(g, "Du bist entkommen!", "Got away safely!", 0, 0, 0, 0, NULL);
        b->ev[b->nev - 1].end = 1; b->outcome = 2;
        return 1;
    }
    PUSH(g, "Flucht nicht möglich!", "Can't escape!", 0, 0, 0, 0, NULL);
    return 0;
}

static void enter_menu(Game *g)
{
    Battle *b = &g->bt;
    b->phase = BP_MENU;
    {
        uint8_t t[80];
        fmt(g, t, TX(g, "Was soll\n{A} tun?", "What will\n{A} do?"), 0, 0, 0, 0, NULL);
        game_msg_show(g, t);
    }
}

static void begin_event(Game *g)
{
    Battle *b = &g->bt;
    BtEvent *e = &b->ev[b->cur_ev];
    int s;
    for (s = 0; s < 2; s++) {
        if (e->species[s] != b->pic_species[s] && e->species[s]) load_pic(g, s, e->species[s]);
        b->hp[s] = e->hp[s]; b->maxhp[s] = e->maxhp[s]; b->species[s] = e->species[s]; b->level[s] = e->level[s];
        if (b->shown_hp[s] > b->maxhp[s]) b->shown_hp[s] = b->maxhp[s];
    }
    if (e->text[0] != 0xFF) game_msg_show(g, e->text); else g->msg.state = MSG_DONE;
    b->wait = 0;
}

void battle_update(Game *g, unsigned buttons)
{
    Battle *b = &g->bt;
    int s;
    g->frame++;
    g->pressed = buttons & ~g->prev_buttons; g->prev_buttons = buttons; g->held = buttons;
    for (s = 0; s < 2; s++) {                                   /* HP bar animation */
        int step = b->maxhp[s] > 100 ? 2 : 1;
        if (b->shown_hp[s] > b->hp[s]) b->shown_hp[s] = (int16_t)(b->shown_hp[s] - b->hp[s] < step ? b->hp[s] : b->shown_hp[s] - step);
        else if (b->shown_hp[s] < b->hp[s]) b->shown_hp[s] = (int16_t)(b->hp[s] - b->shown_hp[s] < step ? b->hp[s] : b->shown_hp[s] + step);
    }
    switch (b->phase) {
    case BP_EVENTS:
        if (b->cur_ev < 0 || g->msg.state == MSG_IDLE) {
            b->cur_ev++;
            if (b->cur_ev >= b->nev) { enter_menu(g); break; }
            begin_event(g);
            break;
        }
        game_msg_update(g);
        if (g->msg.state == MSG_DONE && b->shown_hp[0] == b->hp[0] && b->shown_hp[1] == b->hp[1]) {
            if (++b->wait > 36 || (g->pressed & (BTN_A | BTN_B))) {
                if (b->ev[b->cur_ev].end) { b->phase = BP_END; b->wait = 0; }
                else g->msg.state = MSG_IDLE;
            }
        }
        break;
    case BP_MENU:
        game_msg_update(g);
        if (g->pressed & BTN_LEFT) b->cursor &= ~1;
        if (g->pressed & BTN_RIGHT) b->cursor |= 1;
        if (g->pressed & BTN_UP) b->cursor &= ~2;
        if (g->pressed & BTN_DOWN) b->cursor |= 2;
        if (g->pressed & BTN_A) {
            if (b->cursor == 0) { b->phase = BP_MOVES; b->move_cursor = 0; g->msg.state = MSG_IDLE; }
            else if (b->cursor == 3) { try_run(g); b->phase = BP_EVENTS; b->cur_ev = -1; if (b->ev[b->nev - 1].end) b->outcome = 2; }
            else {
                b->nev = 0; b->cur_ev = -1;
                PUSH(g, "Das geht noch nicht.", "Not available yet.", 0, 0, 0, 0, NULL);
                b->phase = BP_EVENTS;
            }
        }
        break;
    case BP_MOVES: {
        Mon *m = pl(g);
        if (g->pressed & BTN_LEFT) b->move_cursor &= ~1;
        if (g->pressed & BTN_RIGHT) b->move_cursor |= 1;
        if (g->pressed & BTN_UP) b->move_cursor &= ~2;
        if (g->pressed & BTN_DOWN) b->move_cursor |= 2;
        if (g->pressed & BTN_B) { enter_menu(g); break; }
        if (g->pressed & BTN_A) {
            int c = b->move_cursor, any = 0, k;
            for (k = 0; k < 4; k++) if (m->moves[k] && m->pp[k]) any = 1;
            if (m->moves[c] && m->pp[c]) { run_turn(g, c); b->phase = BP_EVENTS; b->cur_ev = -1; g->msg.state = MSG_IDLE; }
            else if (!any) { run_turn(g, 4); b->phase = BP_EVENTS; b->cur_ev = -1; g->msg.state = MSG_IDLE; }
        }
        break; }
    case BP_END:
        if (++b->wait > 4) finish(g);
        break;
    }
}

/* ---- rendering ------------------------------------------------------------------------- */

static void text_at(Game *g, uint32_t *fb, int x, int y, const uint8_t *t, uint32_t col, uint32_t shadow)
{
    uint8_t surf[160 * MSG_H];
    int cx = 0, px, py;
    memset(surf, 0, sizeof surf);
    for (; *t != 0xFF && cx < 140; t++) cx += text_draw_glyph(&g->text, surf, 160, cx, 0, *t, 0, 2, 3);
    for (py = 0; py < 16; py++)
        for (px = 0; px < 160; px++) {
            uint8_t v = surf[py * 160 + px];
            int X = x + px, Y = y + py;
            if (v && X >= 0 && X < 240 && Y >= 0 && Y < 160) fb[Y * 240 + X] = v == 2 ? col : shadow;
        }
}

static void rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c)
{
    int i, j;
    for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) if (i >= 0 && i < 240 && j >= 0 && j < 160) fb[j * 240 + i] = c;
}

static void box(uint32_t *fb, int x, int y, int w, int h)
{
    rect(fb, x, y, w, h, 0xFF404040); rect(fb, x + 1, y + 1, w - 2, h - 2, 0xFFF8F8F8);
}

static void draw_pic(const Battle *b, uint32_t *fb, int side, int x, int y)
{
    int i, j;
    for (j = 0; j < 64; j++) for (i = 0; i < 64; i++) {
        uint8_t v = b->pic[side][j * 64 + i];
        if (v && x + i >= 0 && x + i < 240 && y + j >= 0 && y + j < 160) fb[(y + j) * 240 + x + i] = b->pal[side][v];
    }
}

static void healthbox(Game *g, uint32_t *fb, int side, int x, int y)
{
    Battle *b = &g->bt;
    uint8_t nm[16], lv[16];
    char tmp[16];
    int w = 48, fill, pct;
    uint32_t col;
    species_name(g->world, b->species[side], nm);
    snprintf(tmp, sizeof tmp, "Lv%d", b->level[side]);
    gen3_encode(tmp, lv, sizeof lv);
    box(fb, x, y, side ? 104 : 112, side ? 28 : 40);
    text_at(g, fb, x + 5, y + 1, nm, 0xFF303030, 0xFFB0B0B0);
    text_at(g, fb, x + (side ? 66 : 74), y + 1, lv, 0xFF303030, 0xFFB0B0B0);
    pct = b->maxhp[side] ? b->shown_hp[side] * 100 / b->maxhp[side] : 0;
    fill = b->maxhp[side] ? b->shown_hp[side] * w / b->maxhp[side] : 0;
    if (b->shown_hp[side] > 0 && fill < 1) fill = 1;
    col = pct > 50 ? 0xFF58C858 : pct > 20 ? 0xFFF8C830 : 0xFFE04040;
    rect(fb, x + 30, y + 18, w + 2, 6, 0xFF404040);
    rect(fb, x + 31, y + 19, w, 4, 0xFFC8C8C8);
    rect(fb, x + 31, y + 19, fill, 4, col);
    if (!side) {
        uint8_t hp[24];
        snprintf(tmp, sizeof tmp, "%d/%d", b->shown_hp[0], b->maxhp[0]);
        gen3_encode(tmp, hp, sizeof hp);
        text_at(g, fb, x + 46, y + 24, hp, 0xFF303030, 0xFFB0B0B0);
    }
}

void battle_render(Game *g, uint32_t *fb)
{
    Battle *b = &g->bt;
    int i, j;
    for (j = 0; j < 160; j++) for (i = 0; i < 240; i++) fb[j * 240 + i] = j < 74 ? 0xFFE8F4F8 : j < 112 ? 0xFF98D080 : 0xFF98D080;
    rect(fb, 140, 62, 84, 6, 0xFF78B068);
    rect(fb, 12, 96, 92, 6, 0xFF78B068);
    if (b->shown_hp[1] > 0 || b->hp[1] > 0) draw_pic(b, fb, 1, 144, 4);
    if (b->shown_hp[0] > 0 || b->hp[0] > 0) draw_pic(b, fb, 0, 24, 44);
    healthbox(g, fb, 1, 6, 8);
    healthbox(g, fb, 0, 124, 72);
    if (b->phase == BP_MOVES) {
        Mon *m = pl(g);
        int k;
        box(fb, 0, 112, 240, 48);
        for (k = 0; k < 4; k++) {
            uint8_t nm[16];
            int x = 12 + (k & 1) * 72, y = 117 + (k >> 1) * 20;
            if (m->moves[k]) { move_name(g->world, m->moves[k], nm); text_at(g, fb, x, y, nm, 0xFF303030, 0xFFB0B0B0); }
            if (k == b->move_cursor) rect(fb, x - 8, y + 5, 4, 5, 0xFFD02020);
        }
        {
            char tmp[24];
            uint8_t t[32];
            MoveData md;
            int c = b->move_cursor;
            if (m->moves[c] && !move_data(g->world, m->moves[c], &md)) {
                snprintf(tmp, sizeof tmp, "AP %d/%d", m->pp[c], md.pp);
                gen3_encode(tmp, t, sizeof t);
                text_at(g, fb, 170, 117, t, 0xFF303030, 0xFFB0B0B0);
            }
        }
        return;
    }
    if (g->msg.state != MSG_IDLE) text_draw_dialogue(&g->text, fb, g->msg.surf, g->msg.state == MSG_PRINT ? 0 : 2 + ((g->msg.arrow_t >> 4) & 1));
    if (b->phase == BP_MENU) {
        static const char *dn[4] = { "KAMPF", "BEUTEL", "POKéMON", "FLUCHT" }, *en[4] = { "FIGHT", "BAG", "POKéMON", "RUN" };
        int k;
        box(fb, 112, 112, 128, 48);
        for (k = 0; k < 4; k++) {
            uint8_t t[16];
            int x = 128 + (k & 1) * 56, y = 117 + (k >> 1) * 20;
            gen3_encode(de(g) ? dn[k] : en[k], t, sizeof t);
            text_at(g, fb, x, y, t, 0xFF303030, 0xFFB0B0B0);
            if (k == b->cursor) rect(fb, x - 8, y + 5, 4, 5, 0xFFD02020);
        }
    }
}
