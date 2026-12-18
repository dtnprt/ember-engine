/* Co-op multiplayer on one device: up to four players in one shared world.
 *
 * Every player is a Game of its own on the same World: own map, position, party, bag, money, battles,
 * menus and save file. Player 1 is the host: the story runs on its save, and the joiners take the host's
 * story flags and variables when they join. After every frame the players' flags and variables are merged
 * (a change by any player reaches all), except the ones that belong to one player (temporary flags and
 * variables, Safari Zone, Strength, Flash, Cycling Road).
 *
 * Players on the same map share its people: the objects of one player (the one running a script there,
 * else the lowest number) are copied to the others that are not running a script. Each game draws the
 * other players on its map with a coloured marker, and its people walk round them.
 *
 * The picture: one view per player (two side by side, three or four in quadrants), separated by lines.
 * When all players are on the same map and fit into one picture, the lines go away and one shared view
 * follows the group; it splits again only when they move too far apart.
 *
 * Joining (menus = 1): the new player first chooses on its own view one of the joiners' saves that nobody else
 * is playing, or a new game (boy/girl, its own name). A player without a Pokemon once the story has handed out
 * the first one (the host took a starter, or one joined later) chooses one of the three starters. Items a
 * script gives or takes (gifts, item balls, Oak's Poke Balls, key items) reach every player's bag. */
#ifndef COOP_H
#define COOP_H
#include "game.h"

#define COOP_MAX 4

typedef struct {
    int      n;                         /* players (1 = single player) */
    Game    *p[COOP_MAX];               /* p[0] = the host (owned by the frontend), the others allocated here */
    char     save_path[COOP_MAX][1100]; /* each player's file (the host's: the base file or a joiner's save played alone) */
    char     base[1100];                /* the main save: the joiners' files are named after it */
    uint8_t  flags[512], mask[512];     /* last merged flags; mask: bits shared by all players */
    uint16_t vars[0x100];
    int      merged, cam_x, cam_y;      /* one shared view, its camera (top-left pixel) */
    int      was_merged;                /* the last frame showed the shared view */
    int      base_w, base_h;            /* the player's own picture size (the zoom starts there) */
    int      zoom;                      /* current picture width x16: base_w*16 (together) .. the widest (apart, split) */
    /* two players meeting: battle or trade (LINK_*), a = who asked, b = the partner */
    int      link, link_a, link_b, link_kind, link_t;
    Mon      link_party[2][6];          /* a's and b's parties before a battle (restored after it) */
    int      link_nparty[2];
    /* joining: menus = 1 lets a new player choose its save (or start a new one with its own name) on its own view;
       menus = 0 (tools, --coop) loads the player's numbered save or makes one at once */
    int      menus;
    int      setup[COOP_MAX];           /* SETUP_*: the player is still choosing (not in the world yet) */
    int      slot[COOP_MAX];            /* the number of the player's save file (".p<slot>.esav", 2..COOP_SLOTS+1) */
    uint8_t  list_slot[8];              /* the save menu's entries: slot numbers, 0 = a new game */
    int      list_n;
} Coop;

#define COOP_SLOTS 8                    /* save files for the joiners: <host>.p2.esav .. <host>.p9.esav */
enum { SETUP_NONE, SETUP_LIST, SETUP_GENDER, SETUP_NAME, SETUP_STARTER };

/* host_save: the host's save file; the joiners' files are named after it (".p2.esav", ...) */
void coop_init(Coop *c, Game *host, const char *host_save);
int  coop_join(Coop *c, const char **err);          /* adds a player next to the host; returns its index or -1 */
int  coop_slot_path(const Coop *c, int slot, char *out, size_t n);   /* the file of save slot 2.. (0 = ok) */
void coop_set_host_slot(Coop *c, int slot);          /* player 1 plays the main save (0) or a joiner's save (2..) */
int  coop_leave(Coop *c);                           /* saves and removes the last joiner; returns the new count */
void coop_update(Coop *c, const unsigned *buttons); /* one frame of every player (buttons[i] for player i) */
void coop_render(Coop *c, uint32_t *fb);            /* sets view_w x view_h (the zoom) while n > 1 */
int  coop_save_all(Coop *c);                        /* a player asked to save: all players' files; 0 = ok */
void coop_end(Coop *c);                             /* saves and removes all joiners */
const char *coop_player_save(const Coop *c, int i);
#endif
