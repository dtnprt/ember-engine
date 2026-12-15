/* Internal interface between the battle engine (battle.c) and its UI (battle_ui.c). */
#ifndef BATTLE_INT_H
#define BATTLE_INT_H
#include "game.h"

#define STATUS1_SLEEP        0x07
#define STATUS1_POISON       0x08
#define STATUS1_BURN         0x10
#define STATUS1_FREEZE       0x20
#define STATUS1_PARALYSIS    0x40
#define STATUS1_TOXIC_POISON 0x80
#define STATUS1_PSN_ANY      (STATUS1_POISON | STATUS1_TOXIC_POISON)

/* volatile flags in Battler.st2 */
enum {
    BS2_FOCUS_ENERGY = 1 << 0, BS2_SUBSTITUTE = 1 << 1, BS2_ESCAPE_PREVENTION = 1 << 2, BS2_DEFENSE_CURL = 1 << 3,
    BS2_MULTIPLETURNS = 1 << 4, BS2_TRANSFORMED = 1 << 5, BS2_RECHARGE = 1 << 6, BS2_UPROAR = 1 << 7
};

/* move flags (gBattleMoves.flags) and targets */
#define MF_CONTACT     0x01
#define MF_PROTECT     0x02
#define MF_MAGIC_COAT  0x04
#define MF_SNATCH      0x08
#define MF_MIRROR      0x10
#define MF_KINGS_ROCK  0x20
#define MT_SELECTED    0x00
#define MT_DEPENDS     0x01
#define MT_USER_OR_SEL 0x02
#define MT_RANDOM      0x04
#define MT_BOTH        0x08
#define MT_USER        0x10
#define MT_FOES_ALLY   0x20
#define MT_OPP_FIELD   0x40

#define AI_SCRIPT_CHECK_BAD_MOVE        (1 << 0)
#define AI_SCRIPT_CHECK_VIABILITY       (1 << 1)
#define AI_SCRIPT_TRY_TO_FAINT          (1 << 2)
#define AI_SCRIPT_SETUP_FIRST_TURN      (1 << 3)
#define AI_SCRIPT_RISKY                 (1 << 4)
#define AI_SCRIPT_PREFER_STRONGEST_MOVE (1 << 5)
#define AI_SCRIPT_PREFER_BATON_PASS     (1 << 6)
#define AI_SCRIPT_DOUBLE_BATTLE         (1 << 7)
#define AI_SCRIPT_HP_AWARE              (1 << 8)

enum { ACT_NONE, ACT_MOVE, ACT_ITEM, ACT_SWITCH, ACT_RUN, ACT_SAFARI_BALL, ACT_SAFARI_BAIT, ACT_SAFARI_ROCK, ACT_SAFARI_GO };

enum { SE_SELECT = 5, SE_NOT_EFF = 12, SE_EFF = 13, SE_SUPER = 14, SE_FAINT = 16, SE_FLEE = 17, SE_EXP = 27,
       SE_BALL_THROW = 54, SE_BALL_BOUNCE = 49, SE_BALL_OPEN = 15, SE_USE_ITEM = 1, SE_BALL_CLICK = 247 };

#define TX(g, d, e) (ui_de(g) ? (d) : (e))

/* battle.c */
int      rnd(Battle *b, int n);
int      side_of(int b);
Mon     *party_mon(Game *g, int side, int i);
int      party_count(Game *g, int side);
Mon     *bmon(Game *g, int b);
int      b_in(Game *g, int b);
int      b_alive(Game *g, int b);
int      nbattlers(Game *g);
uint16_t item_hold(Game *g, unsigned item, int *param);
int      bmove(Game *g, unsigned mv, MoveData *md);
uint16_t *b_moves(Game *g, int b);
uint8_t  *b_pp(Game *g, int b);
int      bt_speed(Game *g, int b);
int      bt_name(Game *g, int b, uint8_t *d, int n, int max);
BtEvent *bt_event(Game *g);
BtEvent *bt_msg(Game *g, int id);
BtEvent *bt_say(Game *g, const char *de, const char *en);
int      move_usable(Game *g, int b, int slot, int quiet);   /* 1 if the move in slot can be chosen */
int      any_move_usable(Game *g, int b);
int      can_switch_out(Game *g, int b, int quiet);
void     bt_run_turn(Game *g);                               /* all actions chosen: play the turn */
void     bt_replace_fainted(Game *g, int b, int slot);       /* player picked a replacement */
void     bt_after_replacements(Game *g);
int      bt_needs_target(Game *g, int b, unsigned move);
int      bt_default_target(Game *g, int b, unsigned move);
int      bt_item_usable_in_battle(Game *g, unsigned item);
void     bt_finish(Game *g);
void     bt_resume_turn(Game *g, int slot);
int      bt_use_item(Game *g, int user, unsigned item, int slot);
void     bt_throw_ball(Game *g, unsigned ball);
int      player_reserve(Game *g);
int      side_reserve(Game *g, int side);                     /* mons that can still come in */
void     bt_pvp_mirror(Game *dst, Game *src);                 /* player vs player: dst's view of src's battle */
int      side_can_fight(Game *g, int side);
void     bt_place(Game *g, int b, int slot, int baton);
void     bt_entry(Game *g, int b);
void     bt_leave(Game *g, int b);
int      load_pic_tables(const World *w, uint32_t pic_tbl, uint32_t pal_tbl, unsigned idx, uint8_t *pix, uint32_t *pal);
void     bt_load_pic(Game *g, int b, unsigned species);
#endif
