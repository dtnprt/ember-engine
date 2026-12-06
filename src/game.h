#ifndef GAME_H
#define GAME_H
#include "world.h"
#include "text.h"
#include "mon.h"
#include <stdint.h>

#define SCREEN_W 240
#define SCREEN_H 160

enum { BTN_UP = 1, BTN_DOWN = 2, BTN_LEFT = 4, BTN_RIGHT = 8, BTN_B = 16, BTN_A = 32 };

typedef struct {
    int      w, h, nframes;
    uint8_t *frame[9];             /* w*h 8bpp indices, 0 = transparent */
    uint32_t pal[16];
    int      loaded, ok;
} Sprite;

/* Game state that scripts read and write (a fresh "new game" save). */
typedef struct {
    uint8_t  flags[512];
    uint16_t vars[0x100];          /* VAR_0x4000.. */
    uint16_t svars[0x20];          /* special vars 0x8000..; 0x800D = VAR_RESULT */
} SaveState;

typedef struct {
    int      active;
    uint32_t pc, stack[20], data[4];
    int      sp, cmp;
    int      wait, wait_frames, wait_id, last_id;    /* what the script is blocked on */
    int      talk_obj;             /* object that started the script, -1 if none */
    int      locked, pending_trainer, wait_intro, wild_species, wild_level;
    uint32_t pending_win, after_battle_text;
} Script;

enum { MSG_IDLE, MSG_PRINT, MSG_WAIT_PARA, MSG_WAIT_SCROLL, MSG_DONE };

typedef struct {
    int      state, pos, len, x, line, timer, pause, arrow_t;
    uint8_t  buf[1024];
    uint8_t  surf[MSG_W * MSG_H];  /* palette indices: 1 background, 2 text, 3 shadow */
} Msg;

typedef struct {
    uint8_t  text[112];
    int16_t  hp[2], maxhp[2];
    uint16_t species[2];
    uint8_t  level[2];
    int      end;                 /* 1: battle over after this event */
} BtEvent;

enum { BP_INTRO, BP_MENU, BP_MOVES, BP_EVENTS, BP_END };

typedef struct {
    int      active, phase, trainer, trainer_id, outcome;     /* outcome: 0 won, 1 lost, 2 ran/other */
    Mon      foe[6];
    int      nfoe, foe_i, pl_i, cursor, move_cursor, runs;
    int8_t   stage[2][7];
    uint8_t  toxic[2];
    uint8_t  trainer_name[16];
    BtEvent  ev[48];
    int      nev, cur_ev, wait;
    int16_t  shown_hp[2];
    int16_t  hp[2], maxhp[2];
    uint16_t species[2];
    uint8_t  level[2];
    uint16_t pic_species[2];
    uint8_t  pic[2][64 * 64];
    uint32_t pal[2][16];
    uint32_t rng;
    uint32_t win_text, lose_text;                              /* trainer texts (ROM addresses) */
} Battle;

typedef struct { int facing, hidden, walk_dir, t, frames, delay, parity; uint32_t mv_pc; } ObjState;

typedef struct {
    const World *world;
    Map          map;
    int          x, y;             /* player tile */
    int          facing;           /* DIR_* */
    int          moving, step_t, step_len, parity, turn_delay, bump;
    int          just_warped;
    int          want_music;       /* song id the audio side should play (-1 = none) */
    unsigned long frame;
    Sprite       sprites[256];
    int          player_gfx;
    int          yesno, yn_cur;
    Mon          party[6];
    int          nparty;
    Battle       bt;
    SaveState    save;
    Script       script;
    Msg          msg;
    TextRes      text;
    ObjState     objs[64], pl;
    unsigned     prev_buttons, pressed, held;
    uint8_t      player_name[16], rival_name[16], str_var[3][32];
} Game;

/* script.c */
void script_start(Game *g, uint32_t addr, int talk_obj);
void script_run(Game *g);
int  flag_get(const Game *g, unsigned id);
void flag_set(Game *g, unsigned id, int v);
/* game.c: used by scripts */
void game_msg_show(Game *g, const uint8_t *text);
void game_msg_close(Game *g);
void game_warp(Game *g, int group, int num, int warp_id, int x, int y);
void game_face_player(Game *g, int obj);
void game_apply_movement(Game *g, unsigned local_id, uint32_t rom_off);
int  game_movement_busy(Game *g, unsigned local_id);

int  game_init(Game *g, const World *w, int group, int num, int x, int y, const char **err);
void game_free(Game *g);
void game_update(Game *g, unsigned buttons);
void game_render(Game *g, uint32_t *fb);       /* SCREEN_W * SCREEN_H, R in the low byte */

/* battle.c */
void battle_start_wild(Game *g, unsigned species, int level);
void battle_start_trainer(Game *g, unsigned trainer, uint32_t win_text, uint32_t lose_text);
void battle_update(Game *g, unsigned buttons);
void battle_render(Game *g, uint32_t *fb);
void game_msg_update(Game *g);
void game_give_mon(Game *g, unsigned species, int level);
#endif
