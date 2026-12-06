#include "mon.h"
#include <string.h>

static int tgt(const World *w) { return w->rom->profile && w->rom->profile->lang == LANG_DE; }
static int sym(const World *w, const char *n, uint32_t *o) { return symmap_lookup(w->sym, n, tgt(w), o); }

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
    m->species = (uint16_t)species; m->level = (uint8_t)level; m->personality = personality;
    for (k = 0; k < 6; k++) m->iv[k] = (uint8_t)((personality >> (k * 3)) & 31);
    if (species_data(w, species, &sd)) return;
    m->exp = exp_for_level(w, sd.growth, level);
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
