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

/* Bag pockets (engine ids, FireRed numbering; Hoenn pockets are mapped onto them) */
enum { POCKET_ITEMS = 1, POCKET_KEY_ITEMS, POCKET_POKE_BALLS, POCKET_TM_CASE, POCKET_BERRY_POUCH };

typedef struct {
    uint8_t  name[14];
    uint16_t price;
    uint8_t  hold, hold_param, pocket;
    uint8_t *desc; int ndesc;         /* description text (game text bytes incl. 0xFF), may be NULL */
} ItemEntry;

typedef struct {
    uint8_t  name[13];
    uint8_t  money;                   /* prize money factor */
    uint8_t  rival;                   /* battles carry the player's chosen rival name */
    uint16_t battle_music, victory_music;   /* song ids, 0 = the default */
} TrainerClassEntry;

typedef struct { uint16_t species, item, moves[4], level, iv; } TrainerMon;

typedef struct {
    uint8_t    cls, music, pic, dbl, nparty;
    uint8_t    name[12];
    uint8_t    custom_moves, held_items;
    uint16_t   items[4];
    uint32_t   ai_flags;
    TrainerMon party[6];
} TrainerEntry;

typedef struct { uint8_t min, max; uint16_t species; } WildSlot;
typedef struct { uint8_t rate, n; WildSlot slot[12]; } WildArea;    /* n = 0: none */
enum { WILD_LAND, WILD_WATER, WILD_ROCK, WILD_FISH, WILD_KINDS };
typedef struct { int8_t group, num; WildArea area[WILD_KINDS]; } WildEntry;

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
    int           nitems, nclasses, ntrainers, nwild;
    ItemEntry    *items;
    TrainerClassEntry *classes;
    TrainerEntry *trainers;
    WildEntry    *wild;                /* in game order; the first entry of a map counts */
} GameData;

const GameData *game_data(const World *w);
const Evolution *species_evolutions(const World *w, unsigned species);   /* 5 entries, NULL if none */
const ItemEntry *item_entry(const World *w, unsigned item);              /* NULL if out of range */
const TrainerEntry *trainer_entry(const World *w, unsigned id);
const TrainerClassEntry *trainer_class_entry(const World *w, unsigned cls);
const WildArea *wild_area(const World *w, int group, int num, int kind); /* NULL if the map has none */     /* loaded on first use */
int  gamedata_from_rom(const World *w, GameData *d);
void gamedata_free(GameData *d);
#endif
