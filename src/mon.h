#ifndef MON_H
#define MON_H
#include "world.h"
#include <stdint.h>

/* A party member. Stats follow the Gen-3 formulas; data comes from the ROM tables. */
typedef struct {
    uint16_t species, moves[4];
    uint8_t  pp[4], level, status;           /* status: 0 ok, bit0-2 sleep turns, 0x08 poison, 0x10 burn, 0x20 freeze, 0x40 paralysis, 0x80 toxic */
    uint16_t hp, maxhp, atk, def, spe, spa, spd;
    uint32_t exp, personality;
    uint8_t  iv[6], ev[6];                   /* hp atk def spe spa spd */
} Mon;

typedef struct {
    uint8_t  base[6];                        /* hp atk def spe spa spd */
    uint8_t  types[2], catch_rate, exp_yield, growth;
} SpeciesData;

typedef struct { uint8_t effect, power, type, accuracy, pp, sec_chance, target; int8_t priority, flags; } MoveData;

int  species_data(const World *w, unsigned species, SpeciesData *out);
int  move_data(const World *w, unsigned move, MoveData *out);
void species_name(const World *w, unsigned species, uint8_t *out12);   /* Gen-3 bytes, 0xFF terminated */
void move_name(const World *w, unsigned move, uint8_t *out14);
unsigned exp_for_level(const World *w, int growth, int level);
void mon_create(const World *w, Mon *m, unsigned species, int level, uint32_t personality);
void mon_calc_stats(const World *w, Mon *m);
int  type_effect(const World *w, int atk_type, int def_type);          /* 0, 5, 10, 20 (x10) */
/* Moves learned at exactly `level` (for level-up), or all up to `level` if exact == 0. Returns count. */
int  learnset_moves(const World *w, unsigned species, int level, int exact, uint16_t *out, int max);
#endif
