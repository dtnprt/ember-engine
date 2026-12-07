/* Game data tables: decoded from the ROM (this file) or read from a pack (pack.c). */
#include "gamedata.h"
#include "pack.h"
#include <stdlib.h>
#include <string.h>

static uint32_t symv(const World *w, const char *a, const char *b)   /* a table by its FireRed or Ruby name */
{
    uint32_t o;
    if (!symmap_lookup(w->sym, a, &o)) return o;
    if (b && !symmap_lookup(w->sym, b, &o)) return o;
    return 0;
}

static unsigned u16at(const Rom *r, uint32_t o) { return o + 2 <= r->size ? (unsigned)(r->data[o] | r->data[o + 1] << 8) : 0; }

static void name_at(const Rom *r, uint32_t t, unsigned i, unsigned stride, uint8_t *out, int len)
{
    int k;
    out[0] = 0xFF;
    if (!t || t + (i + 1) * stride > r->size) return;
    for (k = 0; k < len - 1 && r->data[t + i * stride + (unsigned)k] != 0xFF; k++) out[k] = r->data[t + i * stride + (unsigned)k];
    out[k] = 0xFF;
}

int gamedata_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    uint32_t info = symv(w, "gSpeciesInfo", "gBaseStats"), moves = symv(w, "gBattleMoves", NULL);
    uint32_t snames = symv(w, "gSpeciesNames", NULL), mnames = symv(w, "gMoveNames", NULL), t, o;
    unsigned s, k;
    memset(d, 0, sizeof *d);
    d->nspecies = 441; d->nevo = 412; d->nnational = 412; d->nmoves = 355; d->nabilities = 78; d->ntm = 58;
    d->species = calloc((size_t)d->nspecies, sizeof *d->species);
    d->moves = calloc((size_t)d->nmoves, sizeof *d->moves);
    d->ability_names = calloc((size_t)d->nabilities, sizeof *d->ability_names);
    if (!d->species || !d->moves || !d->ability_names) return -1;
    for (s = 0; s < (unsigned)d->nspecies; s++) {
        SpeciesEntry *e = &d->species[s];
        SpeciesData *o2 = &e->d;
        const uint8_t *p;
        name_at(r, snames, s, 11, e->name, 12);
        if (info && info + s * 28 + 28 <= r->size) {
            unsigned ev;
            p = r->data + info + s * 28;
            for (k = 0; k < 6; k++) o2->base[k] = p[k];
            o2->types[0] = p[6]; o2->types[1] = p[7]; o2->catch_rate = p[8]; o2->exp_yield = p[9]; o2->growth = p[0x13];
            ev = p[10] | p[11] << 8;
            for (k = 0; k < 6; k++) o2->ev_yield[k] = (uint8_t)((ev >> (k * 2)) & 3);
            o2->items[0] = (uint16_t)(p[12] | p[13] << 8); o2->items[1] = (uint16_t)(p[14] | p[15] << 8);
            o2->gender = p[16]; o2->egg_cycles = p[17]; o2->friendship = p[18];
            o2->egg_groups[0] = p[20]; o2->egg_groups[1] = p[21]; o2->abilities[0] = p[22]; o2->abilities[1] = p[23]; o2->safari_flee = p[24];
        }
        if ((t = symv(w, "gLevelUpLearnsets", NULL)) != 0) {
            uint32_t ptr = t + s * 4 + 4 <= r->size ? rom_u32(r, t + s * 4) : 0;
            if ((ptr >> 24) == 8) {
                uint16_t tmp[128];
                int n = 0;
                for (o = ptr & 0xFFFFFF; o + 2 <= r->size && n < 128; o += 2) {
                    unsigned v = u16at(r, o);
                    if (v == 0xFFFF) break;
                    tmp[n++] = (uint16_t)v;
                }
                if (n && (e->learnset = malloc((size_t)n * sizeof *tmp))) { memcpy(e->learnset, tmp, (size_t)n * sizeof *tmp); e->nlearn = n; }
            }
        }
        if (s < (unsigned)d->nevo && (t = symv(w, "gEvolutionTable", NULL)) != 0)
            for (k = 0; k < 5; k++) {
                o = t + s * 40u + k * 8;
                e->evo[k].method = (uint16_t)u16at(r, o); e->evo[k].param = (uint16_t)u16at(r, o + 2); e->evo[k].target = (uint16_t)u16at(r, o + 4);
            }
        if ((t = symv(w, "sTMHMLearnsets", "gTMHMLearnsets")) != 0 && t + s * 8 + 8 <= r->size) memcpy(e->tm, r->data + t + s * 8, 8);
        if ((t = symv(w, "sTutorLearnsets", NULL)) != 0) e->tutors = u16at(r, t + s * 2);
        if (s && s < (unsigned)d->nnational) {
            t = symv(w, "sSpeciesToNationalPokedexNum", "gSpeciesToNationalPokedexNum");
            e->national = (uint16_t)(t ? u16at(r, t + (s - 1) * 2) : s <= 251 ? s : 0);
        }
    }
    if ((t = symv(w, "gEggMoves", NULL)) != 0) {                /* species + 20000, its moves, ..., 0xFFFF */
        int i = 0;
        while (i < 1500) {
            unsigned v = u16at(r, t + (uint32_t)i * 2), sp, n = 0;
            uint16_t tmp[10];
            if (v == 0xFFFF || v <= 20000) break;
            sp = v - 20000;
            for (i++; i < 1500; i++) {
                unsigned m = u16at(r, t + (uint32_t)i * 2);
                if (m > 20000 || m == 0xFFFF) break;
                if (n < 10) tmp[n++] = (uint16_t)m;
            }
            if (sp < (unsigned)d->nspecies && !d->species[sp].egg_moves && n && (d->species[sp].egg_moves = malloc(n * sizeof *tmp))) {
                memcpy(d->species[sp].egg_moves, tmp, n * sizeof *tmp); d->species[sp].negg = (int)n;
            }
        }
    }
    if (r->profile && (r->profile->game == GAME_FIRERED || r->profile->game == GAME_LEAFGREEN) && d->nspecies > 410) {
        /* Deoxys: Attack Forme in FireRed, Defense Forme in LeafGreen (battle stats) */
        static const uint8_t atk[6] = { 50, 180, 20, 150, 180, 20 }, def[6] = { 50, 70, 160, 90, 70, 160 };
        SpeciesEntry *e = &d->species[410];
        memcpy(e->battle_base, r->profile->game == GAME_LEAFGREEN ? def : atk, 6);
        e->battle_base[0] = e->d.base[0];
        e->has_battle_base = 1;
    }
    for (k = 0; k < (unsigned)d->nmoves; k++) {
        MoveEntry *m = &d->moves[k];
        name_at(r, mnames, k, 13, m->name, 14);
        if (moves && moves + k * 12 + 12 <= r->size) {
            const uint8_t *p = r->data + moves + k * 12;
            m->d.effect = p[0]; m->d.power = p[1]; m->d.type = p[2]; m->d.accuracy = p[3]; m->d.pp = p[4];
            m->d.sec_chance = p[5]; m->d.target = p[6]; m->d.priority = (int8_t)p[7]; m->d.flags = (int8_t)p[8];
        }
    }
    t = symv(w, "gAbilityNames", NULL);
    for (k = 0; k < (unsigned)d->nabilities; k++) name_at(r, t, k, 13, d->ability_names[k], 14);
    t = symv(w, "gTypeNames", NULL);
    for (k = 0; k < 32; k++) name_at(r, t, k, 7, d->type_names[k], 8);
    if ((t = symv(w, "gTypeEffectiveness", NULL)) != 0) {
        for (o = t; o + 3 <= r->size && r->data[o] != 0xFF; o += 3) d->nchart++;
        if ((d->chart = malloc((size_t)(d->nchart + 1) * 3))) memcpy(d->chart, r->data + t, (size_t)d->nchart * 3);
    }
    if ((t = symv(w, "gExperienceTables", NULL)) != 0)
        for (s = 0; s < 8; s++) for (k = 0; k < 101; k++) d->exp[s][k] = t + (s * 101 + k) * 4 + 4 <= r->size ? rom_u32(r, t + (s * 101 + k) * 4) : 0;
    if ((t = symv(w, "sTMHMMoves", "TMHMMoves")) != 0) for (k = 0; k < 58; k++) d->tm_moves[k] = (uint16_t)u16at(r, t + k * 2);
    if ((t = symv(w, "sTutorMoves", NULL)) != 0) {
        for (k = 0; k < 15; k++) d->tutor_moves[k] = (uint16_t)u16at(r, t + k * 2);
        /* FireRed/LeafGreen: the starters' ultimate moves (Frenzy Plant, Blast Burn, Hydro Cannon) */
        d->tutor_moves[15] = 338; d->tutor_moves[16] = 307; d->tutor_moves[17] = 308;
        if (d->nspecies > 9) { d->species[3].tutors |= 1u << 15; d->species[6].tutors |= 1u << 16; d->species[9].tutors |= 1u << 17; }
        d->ntutor = 18;
    }
    return 0;
}

void gamedata_free(GameData *d)
{
    int s;
    if (!d) return;
    for (s = 0; s < d->nspecies && d->species; s++) { free(d->species[s].learnset); free(d->species[s].egg_moves); }
    free(d->species); free(d->moves); free(d->ability_names); free(d->chart);
    memset(d, 0, sizeof *d);
}

const GameData *game_data(const World *w)
{
    static GameData empty;
    World *mw = (World *)w;                                    /* loaded lazily into the world */
    if (!w->data) {
        GameData *d = calloc(1, sizeof *d);
        if (!d) return &empty;
        if (w->pack ? pack_gamedata(w->pack, d) : gamedata_from_rom(w, d)) { gamedata_free(d); free(d); return &empty; }
        mw->data = d;
    }
    return w->data;
}
