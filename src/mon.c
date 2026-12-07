#include "mon.h"
#include "frconst.h"
#include <string.h>

static int sym(const World *w, const char *n, uint32_t *o) { return symmap_lookup(w->sym, n, o); }

int species_data(const World *w, unsigned s, SpeciesData *o)
{
    uint32_t t, a;
    const uint8_t *d;
    if (s == 0 || s > 440 || sym(w, "gSpeciesInfo", &t)) return -1;
    a = t + s * 28;
    if (a + 28 > w->rom->size) return -1;
    d = w->rom->data + a;
    o->base[0] = d[0]; o->base[1] = d[1]; o->base[2] = d[2]; o->base[3] = d[3]; o->base[4] = d[4]; o->base[5] = d[5];
    o->types[0] = d[6]; o->types[1] = d[7]; o->catch_rate = d[8]; o->exp_yield = d[9]; o->growth = d[0x13];
    {
        unsigned ev = d[10] | d[11] << 8;
        int k;
        for (k = 0; k < 6; k++) o->ev_yield[k] = (uint8_t)((ev >> (k * 2)) & 3);
    }
    o->items[0] = (uint16_t)(d[12] | d[13] << 8); o->items[1] = (uint16_t)(d[14] | d[15] << 8);
    o->gender = d[16]; o->egg_cycles = d[17]; o->friendship = d[18];
    o->egg_groups[0] = d[20]; o->egg_groups[1] = d[21]; o->abilities[0] = d[22]; o->abilities[1] = d[23]; o->safari_flee = d[24];
    return 0;
}

int move_data(const World *w, unsigned m, MoveData *o)
{
    uint32_t t;
    const uint8_t *d;
    if (m == 0 || m > 354 || sym(w, "gBattleMoves", &t) || t + m * 12 + 12 > w->rom->size) return -1;
    d = w->rom->data + t + m * 12;
    o->effect = d[0]; o->power = d[1]; o->type = d[2]; o->accuracy = d[3]; o->pp = d[4];
    o->sec_chance = d[5]; o->target = d[6]; o->priority = (int8_t)d[7]; o->flags = (int8_t)d[8];
    return 0;
}

static void get_name(const World *w, const char *tbl, unsigned i, int stride, uint8_t *out, int len)
{
    uint32_t t;
    int k;
    out[0] = 0xFF;
    if (sym(w, tbl, &t) || t + (i + 1) * stride > w->rom->size) return;
    for (k = 0; k < len - 1 && w->rom->data[t + i * stride + k] != 0xFF; k++) out[k] = w->rom->data[t + i * stride + k];
    out[k] = 0xFF;
}
void species_name(const World *w, unsigned s, uint8_t *o) { get_name(w, "gSpeciesNames", s, 11, o, 12); }
void move_name(const World *w, unsigned m, uint8_t *o) { get_name(w, "gMoveNames", m, 13, o, 14); }

unsigned exp_for_level(const World *w, int growth, int level)
{
    uint32_t t;
    if (level < 1 || level > 100 || growth < 0 || growth > 7 || sym(w, "gExperienceTables", &t)) return 0;
    return rom_u32(w->rom, t + (growth * 101 + level) * 4);
}

int learnset_moves(const World *w, unsigned s, int level, int exact, uint16_t *out, int max)
{
    uint32_t t, p, o;
    int n = 0;
    if (s == 0 || s > 440 || sym(w, "gLevelUpLearnsets", &t)) return 0;
    p = rom_u32(w->rom, t + s * 4);
    if ((p >> 24) != 8) return 0;
    for (o = p & 0xFFFFFF; o + 2 <= w->rom->size; o += 2) {
        unsigned e = w->rom->data[o] | w->rom->data[o + 1] << 8;
        int lv = e >> 9;
        if (e == 0xFFFF) break;
        if (exact ? lv == level : lv <= level) {
            if (n < max) out[n++] = (uint16_t)(e & 0x1FF);
            else if (!exact) { memmove(out, out + 1, (size_t)(max - 1) * sizeof *out); out[max - 1] = (uint16_t)(e & 0x1FF); }
        }
    }
    return n;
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
    if (m->species == SPECIES_DEOXYS) {                       /* FireRed: Attack Forme, LeafGreen: Defense Forme */
        static const uint8_t atk[6] = { 50, 180, 20, 150, 180, 20 }, def[6] = { 50, 70, 160, 90, 70, 160 };
        const uint8_t *f = w->rom->profile && w->rom->profile->game == GAME_LEAFGREEN ? def : atk;
        for (k = 1; k < 6; k++) sd.base[k] = f[k];
    }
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
    uint32_t t, o;
    if (sym(w, "gTypeEffectiveness", &t)) return 10;
    for (o = t; o + 3 <= w->rom->size && w->rom->data[o] != 0xFF; o += 3) {
        if (w->rom->data[o] == 0xFE) continue;
        if (w->rom->data[o] == a && w->rom->data[o + 1] == d) return w->rom->data[o + 2];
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

static uint32_t symv(const World *w, const char *n) { uint32_t o; return sym(w, n, &o) ? 0 : o; }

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
    uint32_t t = symv(w, "sTMHMLearnsets");
    if (!t || tm < 0 || tm >= 64 || species > 440) return 0;
    return (w->rom->data[t + species * 8 + (unsigned)tm / 8] >> (tm % 8)) & 1;
}

int mon_can_learn_tutor(const World *w, unsigned species, int tutor)
{
    uint32_t t = symv(w, "sTutorLearnsets");
    unsigned v;
    if (tutor == 15) return species == 3;                 /* Frenzy Plant: Venusaur */
    if (tutor == 16) return species == 6;                 /* Blast Burn: Charizard */
    if (tutor == 17) return species == 9;                 /* Hydro Cannon: Blastoise */
    if (!t || tutor < 0 || tutor >= 15 || species > 440) return 0;
    v = w->rom->data[t + species * 2] | w->rom->data[t + species * 2 + 1] << 8;
    return (v >> tutor) & 1;
}

unsigned tm_move(const World *w, int tm)
{
    uint32_t t = symv(w, "sTMHMMoves");
    if (!t || tm < 0 || tm >= 58) return 0;
    return w->rom->data[t + (unsigned)tm * 2] | w->rom->data[t + (unsigned)tm * 2 + 1] << 8;
}

unsigned tutor_move(const World *w, int tutor)
{
    uint32_t t = symv(w, "sTutorMoves");
    if (tutor == 15) return 338;
    if (tutor == 16) return 307;
    if (tutor == 17) return 308;
    if (!t || tutor < 0 || tutor >= 15) return 0;
    return w->rom->data[t + (unsigned)tutor * 2] | w->rom->data[t + (unsigned)tutor * 2 + 1] << 8;
}

unsigned species_to_national(const World *w, unsigned s)
{
    uint32_t t = symv(w, "sSpeciesToNationalPokedexNum");
    if (!s || s > 411) return 0;
    if (!t) return s <= 251 ? s : 0;
    return w->rom->data[t + (s - 1) * 2] | w->rom->data[t + (s - 1) * 2 + 1] << 8;
}

unsigned national_to_species(const World *w, unsigned nat)
{
    unsigned s;
    if (nat <= 251) return nat;
    for (s = 252; s <= 411; s++) if (species_to_national(w, s) == nat) return s;
    return 0;
}

int relearnable_moves(const World *w, const Mon *m, uint16_t *out, int max)
{
    uint32_t t, p, o;
    int n = 0, k, j;
    if (!m->species || m->species > 440 || sym(w, "gLevelUpLearnsets", &t)) return 0;
    p = rom_u32(w->rom, t + m->species * 4);
    if ((p >> 24) != 8) return 0;
    for (o = p & 0xFFFFFF; o + 2 <= w->rom->size && n < max; o += 2) {
        unsigned e = w->rom->data[o] | w->rom->data[o + 1] << 8, mv = e & 0x1FF;
        int dup = 0;
        if (e == 0xFFFF) break;
        if ((int)(e >> 9) > m->level) continue;
        for (k = 0; k < 4; k++) if (m->moves[k] == mv) dup = 1;
        for (j = 0; j < n; j++) if (out[j] == mv) dup = 1;
        if (!dup) out[n++] = (uint16_t)mv;
    }
    return n;
}

unsigned evolution_by_item(const World *w, const Mon *m, unsigned item)
{
    uint32_t t = symv(w, "gEvolutionTable");
    int e;
    if (!t || !m->species || m->species > 411) return 0;
    for (e = 0; e < 5; e++) {
        uint32_t o = t + m->species * 40u + (uint32_t)e * 8;
        unsigned method = w->rom->data[o] | w->rom->data[o + 1] << 8, param = w->rom->data[o + 2] | w->rom->data[o + 3] << 8;
        unsigned target = w->rom->data[o + 4] | w->rom->data[o + 5] << 8;
        if (!target) continue;
        if (item && method == 7 && param == item) return target;                  /* EVO_ITEM */
        if (!item && method == 5) return target;                                   /* EVO_TRADE */
        if (!item && method == 6 && m->item == param) return target;               /* EVO_TRADE_ITEM */
    }
    return 0;
}

void ability_name(const World *w, unsigned a, uint8_t *o)
{
    uint32_t t = symv(w, "gAbilityNames");
    int k;
    o[0] = 0xFF;
    if (!t || a > 77) return;
    for (k = 0; k < 13 && w->rom->data[t + a * 13 + (unsigned)k] != 0xFF; k++) o[k] = w->rom->data[t + a * 13 + (unsigned)k];
    o[k] = 0xFF;
}
