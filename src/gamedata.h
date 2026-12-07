#ifndef GAMEDATA_H
#define GAMEDATA_H
/* Game data tables (species, moves, types, abilities, experience, learnsets, evolutions, TM/HM and tutor
   compatibility, egg moves), decoded once from the ROM or read from a pack (data/). Ids are the Gen 3 ids;
   names are game text bytes (0xFF-terminated). Use the accessors in mon.h. */
#include "mon.h"

typedef struct { uint16_t method, param, target; } Evolution;

typedef struct {
    SpeciesData d;
    uint8_t   name[12];
    uint16_t  national;               /* national Pokédex number, 0 = none */
    uint16_t *learnset; int nlearn;   /* level << 9 | move, in game order */
    Evolution evo[5];
    uint8_t   tm[8];                  /* TM/HM compatibility bits */
    uint32_t  tutors;                 /* move tutor compatibility bits */
    uint16_t *egg_moves; int negg;
    uint8_t   has_battle_base, battle_base[6];   /* stats used in battle instead (FireRed/LeafGreen Deoxys formes) */
} SpeciesEntry;

typedef struct { MoveData d; uint8_t name[14]; } MoveEntry;

typedef struct GameData {
    int           nspecies;           /* rows of species data (FireRed: 0..440) */
    int           nevo;               /* species with evolution data (0..411) */
    int           nnational;          /* species with a Pokédex number lookup (0..411) */
    int           nmoves, nabilities, ntm, ntutor, nchart;
    SpeciesEntry *species;
    MoveEntry    *moves;
    uint8_t     (*ability_names)[14];
    uint8_t       type_names[32][8];
    uint8_t     (*chart)[3];          /* attacker, defender, x10; attacker 0xFE: Foresight separator */
    uint32_t      exp[8][101];
    uint16_t      tm_moves[64], tutor_moves[32];
} GameData;

const GameData *game_data(const World *w);
const Evolution *species_evolutions(const World *w, unsigned species);   /* 5 entries, NULL if none */     /* loaded on first use */
int  gamedata_from_rom(const World *w, GameData *d);
void gamedata_free(GameData *d);
#endif
