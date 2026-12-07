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
    uint8_t  nick[11];                       /* nickname, Gen-3 bytes 0xFF-terminated; empty = species name */
    uint8_t  ot_gender;
    uint32_t ot_id;                          /* trainer id | secret id << 16 (shininess) */
    uint8_t  ot_name[8];                     /* 0x00-started = not set yet (filled in when the player gets it) */
    uint16_t item;                           /* held item */
    uint8_t  friendship, ability;            /* ability: 0/1 = slot in the species' ability pair */
    uint8_t  is_egg, ball, met_level, met_loc, pokerus, pp_bonus;   /* pp_bonus: 2 bits per move (PP Up) */
} Mon;

typedef struct {
    uint8_t  base[6];                        /* hp atk def spe spa spd */
    uint8_t  types[2], catch_rate, exp_yield, growth;
    uint8_t  ev_yield[6];                    /* hp atk def spe spa spd */
    uint16_t items[2];                       /* wild held items: 50% / 5% */
    uint8_t  gender, egg_cycles, friendship, egg_groups[2], abilities[2], safari_flee;
} SpeciesData;

typedef struct { uint8_t effect, power, type, accuracy, pp, sec_chance, target; int8_t priority, flags; } MoveData;

int  species_data(const World *w, unsigned species, SpeciesData *out);
int  move_data(const World *w, unsigned move, MoveData *out);
void species_name(const World *w, unsigned species, uint8_t *out12);   /* Gen-3 bytes, 0xFF terminated */
void move_name(const World *w, unsigned move, uint8_t *out14);
/* Display name of a mon: its nickname, or the species name. */
void mon_name(const World *w, const Mon *m, uint8_t *out12);
unsigned exp_for_level(const World *w, int growth, int level);
void mon_create(const World *w, Mon *m, unsigned species, int level, uint32_t personality);
void mon_calc_stats(const World *w, Mon *m);
int  type_effect(const World *w, int atk_type, int def_type);          /* 0, 5, 10, 20 (x10) */
/* Moves learned at exactly `level` (for level-up), or all up to `level` if exact == 0. Returns count. */
int  learnset_moves(const World *w, unsigned species, int level, int exact, uint16_t *out, int max);
/* Ability id of a mon (from its species' pair). */
unsigned mon_ability(const World *w, const Mon *m);
/* 0 male, 1 female, 2 genderless */
int  mon_gender(const World *w, const Mon *m);
int  mon_is_shiny(const Mon *m);
/* Max PP of move slot k including PP Ups. */
int  mon_max_pp(const World *w, const Mon *m, int k);
/* TM/HM compatibility (tm 0..57, HMs 50..57) and tutor compatibility (0..14). */
int  mon_can_learn_tm(const World *w, unsigned species, int tm);
int  mon_can_learn_tutor(const World *w, unsigned species, int tutor);
unsigned tm_move(const World *w, int tm);        /* move taught by TM/HM index */
unsigned tutor_move(const World *w, int tutor);
/* National Pokédex number of a species index (Hoenn species are not in national order). */
unsigned species_to_national(const World *w, unsigned species);
unsigned national_to_species(const World *w, unsigned nat);
/* Relearnable level-up moves (<= level, not known). Returns count. */
int  relearnable_moves(const World *w, const Mon *m, uint16_t *out, int max);
/* Evolution target for an item (stone) or trade (item 0 = trade), 0 if none. */
unsigned evolution_by_item(const World *w, const Mon *m, unsigned item);
void ability_name(const World *w, unsigned ability, uint8_t *out14);
void type_name(const World *w, unsigned type, uint8_t *out8);
/* species_count_evo: species with evolution data (species_evolutions in gamedata.h). Egg moves and the type
   chart (attacker, defender, x10; attacker 0xFE = Foresight). */
int  species_count_evo(const World *w);
int  species_egg_moves(const World *w, unsigned species, uint16_t *out, int max);
int  type_chart(const World *w, const uint8_t (**chart)[3]);
#endif
