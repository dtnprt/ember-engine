#include "mon.h"
#include "frconst.h"
#include "gamedata.h"
#include <string.h>

#define GD(w) game_data(w)

int species_data(const World *w, unsigned s, SpeciesData *o)
{
    const GameData *d = GD(w);
    if (s == 0 || s >= (unsigned)d->nspecies) return -1;
    *o = d->species[s].d;
    return 0;
}

int move_data(const World *w, unsigned m, MoveData *o)
{
    const GameData *d = GD(w);
    if (m == 0 || m >= (unsigned)d->nmoves) return -1;
    *o = d->moves[m].d;
    return 0;
}

static void copy_name(const uint8_t *src, uint8_t *out, int len)
{
    int k;
    for (k = 0; k < len - 1 && src[k] != 0xFF; k++) out[k] = src[k];
    out[k] = 0xFF;
}
void species_name(const World *w, unsigned s, uint8_t *o)
{
    const GameData *d = GD(w);
    if (s < (unsigned)d->nspecies) copy_name(d->species[s].name, o, 12); else o[0] = 0xFF;
}
void move_name(const World *w, unsigned m, uint8_t *o)
{
    const GameData *d = GD(w);
    if (m < (unsigned)d->nmoves) copy_name(d->moves[m].name, o, 14); else o[0] = 0xFF;
}
void type_name(const World *w, unsigned t, uint8_t *o)
{
    copy_name(GD(w)->type_names[t & 31], o, 8);
}

unsigned exp_for_level(const World *w, int growth, int level)
{
    if (level < 1 || level > 100 || growth < 0 || growth > 7) return 0;
    return GD(w)->exp[growth][level];
}

int learnset_moves(const World *w, unsigned s, int level, int exact, uint16_t *out, int max)
{
    const GameData *d = GD(w);
    int n = 0, i;
    if (s == 0 || s >= (unsigned)d->nspecies) return 0;
    for (i = 0; i < d->species[s].nlearn; i++) {
        unsigned e = d->species[s].learnset[i];
        int lv = e >> 9;
        if (exact ? lv == level : lv <= level) {
            if (n < max) out[n++] = (uint16_t)(e & 0x1FF);
            else if (!exact) { memmove(out, out + 1, (size_t)(max - 1) * sizeof *out); out[max - 1] = (uint16_t)(e & 0x1FF); }
        }
    }
    return n;
}

const Evolution *species_evolutions(const World *w, unsigned s)
{
    const GameData *d = GD(w);
    return s && s < (unsigned)d->nevo ? d->species[s].evo : NULL;
}
int species_count_evo(const World *w) { return GD(w)->nevo; }

int species_egg_moves(const World *w, unsigned s, uint16_t *out, int max)
{
    const GameData *d = GD(w);
    int n = 0;
    if (s >= (unsigned)d->nspecies) return 0;
    for (; n < d->species[s].negg && n < max; n++) out[n] = d->species[s].egg_moves[n];
    return n;
}

int type_chart(const World *w, const uint8_t (**chart)[3])
{
    const GameData *d = GD(w);
    *chart = (const uint8_t (*)[3])d->chart;
    return d->chart ? d->nchart : 0;
}

void mon_calc_stats(const World *w, Mon *m)
{
    SpeciesData sd;
    int nature = (int)(m->personality % 25), up = nature / 5, down = nature % 5, k;
    int oldmax = m->maxhp;
    /* nature order: atk def spe spa spd */
    static const int slot[5] = { 1, 2, 3, 4, 5 };
    uint16_t *dst[6];
    if (species_data(w, m->species, &sd)) return;
    if (m->species < (unsigned)GD(w)->nspecies && GD(w)->species[m->species].has_battle_base)   /* Deoxys formes */
        for (k = 1; k < 6; k++) sd.base[k] = GD(w)->species[m->species].battle_base[k];
    dst[0] = &m->maxhp; dst[1] = &m->atk; dst[2] = &m->def; dst[3] = &m->spe; dst[4] = &m->spa; dst[5] = &m->spd;
    *dst[0] = (uint16_t)((2 * sd.base[0] + m->iv[0] + m->ev[0] / 4) * m->level / 100 + m->level + 10);
    for (k = 1; k < 6; k++) {
        int v = (2 * sd.base[k] + m->iv[k] + m->ev[k] / 4) * m->level / 100 + 5;
        int ni = k - 1;                                       /* index into the 5-entry nature order */
        if (up != down) { if (ni == up) v = v * 110 / 100; else if (ni == down) v = v * 90 / 100; }
        *dst[k] = (uint16_t)v;
    }
    (void)slot;
    if (oldmax && m->hp) m->hp = (uint16_t)(m->hp + m->maxhp - oldmax);
}

void mon_create(const World *w, Mon *m, unsigned species, int level, uint32_t personality)
{
    SpeciesData sd;
    int k;
    memset(m, 0, sizeof *m);
    m->nick[0] = 0xFF;
    m->species = (uint16_t)species; m->level = (uint8_t)level; m->personality = personality;
    for (k = 0; k < 6; k++) m->iv[k] = (uint8_t)((personality >> (k * 3)) & 31);
    if (species_data(w, species, &sd)) return;
    m->exp = exp_for_level(w, sd.growth, level);
    m->friendship = sd.friendship;
    m->ability = (uint8_t)(sd.abilities[1] ? personality & 1 : 0);
    m->ball = 4; m->met_level = (uint8_t)level;
    learnset_moves(w, species, level, 0, m->moves, 4);
    for (k = 0; k < 4; k++) { MoveData md; if (m->moves[k] && !move_data(w, m->moves[k], &md)) m->pp[k] = md.pp; }
    mon_calc_stats(w, m);
    m->hp = m->maxhp;
}

int type_effect(const World *w, int a, int d)
{
    const uint8_t (*c)[3];
    int n = type_chart(w, &c), i;
    for (i = 0; i < n; i++) {
        if (c[i][0] == 0xFE) continue;
        if (c[i][0] == a && c[i][1] == d) return c[i][2];
    }
    return 10;
}

void mon_name(const World *w, const Mon *m, uint8_t *out)
{
    int k;
    if (m->nick[0] == 0xFF || m->nick[0] == 0x00) { species_name(w, m->species, out); return; }
    for (k = 0; k < 10 && m->nick[k] != 0xFF; k++) out[k] = m->nick[k];
    out[k] = 0xFF;
}

unsigned mon_ability(const World *w, const Mon *m)
{
    SpeciesData sd;
    if (species_data(w, m->species, &sd)) return 0;
    return m->ability && sd.abilities[1] ? sd.abilities[1] : sd.abilities[0];
}

int mon_gender(const World *w, const Mon *m)
{
    SpeciesData sd;
    if (species_data(w, m->species, &sd)) return 2;
    if (sd.gender == 0) return 0;
    if (sd.gender == 254) return 1;
    if (sd.gender == 255) return 2;
    return (m->personality & 0xFF) < sd.gender ? 1 : 0;
}

int mon_is_shiny(const Mon *m)
{
    uint32_t x = (m->ot_id & 0xFFFF) ^ (m->ot_id >> 16) ^ (m->personality & 0xFFFF) ^ (m->personality >> 16);
    return x < 8;
}

int mon_max_pp(const World *w, const Mon *m, int k)
{
    MoveData md;
    int b = (m->pp_bonus >> (k * 2)) & 3;
    if (!m->moves[k] || move_data(w, m->moves[k], &md)) return 0;
    return md.pp + md.pp * 20 * b / 100;
}

int mon_can_learn_tm(const World *w, unsigned species, int tm)
{
    const GameData *d = GD(w);
    if (tm < 0 || tm >= 64 || species >= (unsigned)d->nspecies) return 0;
    return (d->species[species].tm[tm / 8] >> (tm % 8)) & 1;
}

int mon_can_learn_tutor(const World *w, unsigned species, int tutor)
{
    const GameData *d = GD(w);
    if (tutor < 0 || tutor >= d->ntutor || tutor >= 32 || species >= (unsigned)d->nspecies) return 0;
    return (d->species[species].tutors >> tutor) & 1;
}

unsigned tm_move(const World *w, int tm)
{
    const GameData *d = GD(w);
    return tm >= 0 && tm < d->ntm && tm < 64 ? d->tm_moves[tm] : 0;
}

unsigned tutor_move(const World *w, int tutor)
{
    const GameData *d = GD(w);
    return tutor >= 0 && tutor < d->ntutor && tutor < 32 ? d->tutor_moves[tutor] : 0;
}

unsigned species_to_national(const World *w, unsigned s)
{
    const GameData *d = GD(w);
    return s && s < (unsigned)d->nnational ? d->species[s].national : 0;
}

unsigned national_to_species(const World *w, unsigned nat)
{
    const GameData *d = GD(w);
    int s;
    if (!nat) return 0;
    for (s = 1; s < d->nnational; s++) if (d->species[s].national == nat) return (unsigned)s;
    return 0;
}

int relearnable_moves(const World *w, const Mon *m, uint16_t *out, int max)
{
    const GameData *d = GD(w);
    int n = 0, k, j, i;
    if (!m->species || m->species >= (unsigned)d->nspecies) return 0;
    for (i = 0; i < d->species[m->species].nlearn && n < max; i++) {
        unsigned e = d->species[m->species].learnset[i], mv = e & 0x1FF;
        int dup = 0;
        if ((int)(e >> 9) > m->level) continue;
        for (k = 0; k < 4; k++) if (m->moves[k] == mv) dup = 1;
        for (j = 0; j < n; j++) if (out[j] == mv) dup = 1;
        if (!dup) out[n++] = (uint16_t)mv;
    }
    return n;
}

unsigned evolution_by_item(const World *w, const Mon *m, unsigned item)
{
    const Evolution *ev = species_evolutions(w, m->species);
    int e;
    if (!ev) return 0;
    for (e = 0; e < 5; e++) {
        unsigned method = ev[e].method, param = ev[e].param, target = ev[e].target;
        if (!target) continue;
        if (item && method == 7 && param == item) return target;                  /* EVO_ITEM */
        if (!item && method == 5) return target;                                   /* EVO_TRADE */
        if (!item && method == 6 && m->item == param) return target;               /* EVO_TRADE_ITEM */
    }
    return 0;
}

void ability_name(const World *w, unsigned a, uint8_t *o)
{
    const GameData *d = GD(w);
    if (a < (unsigned)d->nabilities) copy_name(d->ability_names[a], o, 14); else o[0] = 0xFF;
}
