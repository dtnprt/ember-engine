#ifndef GAME_H
#define GAME_H
#include "world.h"
#include "text.h"
#include "mon.h"
#include <stdint.h>

#define SCREEN_W 240
#define SCREEN_H 160

enum { BTN_UP = 1, BTN_DOWN = 2, BTN_LEFT = 4, BTN_RIGHT = 8, BTN_B = 16, BTN_A = 32, BTN_START = 64, BTN_SELECT = 128 };


typedef struct { uint16_t id, qty; } ItemSlot;
#define BAG_SLOTS 96

/* Everything that goes into a save file. */
typedef struct {
    uint8_t  flags[512];
    uint16_t vars[0x100];          /* VAR_0x4000.. */
    uint16_t svars[0x20];          /* special vars 0x8000..; 0x800D = VAR_RESULT (not persistent) */
    Mon      party[6];
    int      nparty;
    ItemSlot bag[BAG_SLOTS];
    uint32_t money;
    uint8_t  player_name[16], rival_name[16];
    int      gender;               /* 0 boy, 1 girl */
    int      respawn_group, respawn_num, respawn_x, respawn_y;   /* last Pokémon Center / home */
    uint8_t  seen[56], caught[56]; /* Pokédex bits (national order = species index here) */
    uint32_t play_frames;
    uint16_t trainer_id, secret_id;
    Mon      box[14][30];          /* PC storage, empty slot = species 0 */
    int      cur_box;
    ItemSlot pc_items[30];         /* the player's PC */
    uint8_t  box_names[14][9];
    int      escape_group, escape_num, escape_x, escape_y;   /* Dig / Escape Rope target (-1 none) */
    int      avatar;               /* 0 walking, 1 bike, 2 surfing, 3 under water (Dive) */
    /* day cares */
    Mon      daycare[2], route5;
    uint32_t dc_steps[2], route5_steps;
    uint16_t offspring;            /* pending egg personality (0 none) */
    uint8_t  dc_step_counter;
    uint16_t happy_steps, poison_steps;
    uint16_t coins;
    /* Safari Zone */
    int      safari_balls, safari_steps;
    uint32_t game_stats[64];
    int      dyn_group, dyn_num, dyn_warp, dyn_x, dyn_y;   /* dynamic warp (elevators, etc.) */
    int      vs_charge;                                    /* VS Seeker: steps charged (100 = ready) */
    /* added later: older saves end before this (save_read fills it with zeros) */
    int32_t  clock_ofs;                                    /* Hoenn clock: game minutes = host local minutes + clock_ofs */
    int32_t  clock_set;                                    /* the wall clock was set (StartWallClock) */
    int32_t  divers;                                       /* "Divers" chosen at the start: gender is only the figure (and the
                                                              story it follows); the engine's own texts about the player are neutral */
} SaveState;

typedef struct {
    int      active;
    uint32_t pc, stack[20], data[4];
    int      sp, cmp;
    int      wait, wait_frames, wait_id, last_id;    /* what the script is blocked on */
    int      talk_obj;             /* object that started the script, -1 if none */
    int      locked, pending_trainer, wait_intro, wild_species, wild_level, post_end;
    uint32_t pending_win, after_battle_text, post_battle, beaten_script;
    uint32_t vaddr;
} Script;

enum { MSG_IDLE, MSG_PRINT, MSG_WAIT_PARA, MSG_WAIT_SCROLL, MSG_DONE };

typedef struct {
    int      state, pos, len, x, line, timer, pause, arrow_t, sign;
    uint8_t  buf[1024];
    uint8_t  surf[MSG_W * MSG_H];  /* palette indices: 1 background, 2 text, 3 shadow */
} Msg;

typedef struct {
    uint8_t  text[200];
    int16_t  hp[4], maxhp[4];
    uint16_t species[4];
    uint8_t  level[4], status[4], present[4];
    int      end;                 /* 1: battle over after this event */
    int      sound;               /* SE to play when shown (0 none) */
    int      ball;                /* catch animation: shakes (0..3), 4 = caught, -1 none, -2 broke free */
    int      trainer_pic;         /* 1 show the trainer pic, 2 mon sent out */
    int      cry, music;
    int      hit;                 /* battler that flashes (got hit), -1 none */
    int      wait;                /* frames to hold an event without text */
    int      learn_slot;          /* >0: party slot+1 that wants to learn learn_move (UI asks) */
    uint16_t learn_move;
    int      sendout;             /* battler that was just sent out (pic slides in), -1 none */
    uint8_t  text2[200];          /* player vs player: the text as the other side reads it (0xFF: same as text) */
} BtEvent;

enum { BP_INTRO, BP_MENU, BP_MOVES, BP_EVENTS, BP_END, BP_PARTY, BP_BAG, BP_LEARN, BP_PARTY_ACT, BP_TARGET, BP_SAFARI, BP_EVOLVE, BP_WAIT };

/* One of the (up to) four battle positions: 0 player left, 1 foe left, 2 player right, 3 foe right. */
typedef struct {
    int      in, party;                 /* on the field; index into its side's party */
    int8_t   stg[8];                    /* stat stages, FR order: -, ATK, DEF, SPEED, SPATK, SPDEF, ACC, EVASION */
    uint8_t  type[2], ability;
    uint32_t st2;                       /* volatile flags (BS2_*) */
    uint8_t  conf, wrap, lock, uproar, disable_t, encore_t, taunt, perish, yawn, lockon, stockpile, rollout, fury,
             protect_n, toxic, sleep_t, truant, charge, bide, focus, recharge, semi, flinch, endure, protect,
             helping, magic_coat, snatch, destiny, grudge, minimized, curled, rage, nightmare, curse, ingrain,
             foresight, flash_fire, mud_sport, water_sport, imprison, torment, charged, moved, transformed, roost;
    int8_t   wrap_by, seeded_by, attract_to, mean_look_by, lockon_on, bide_target;
    uint16_t wrap_move, lock_move, disable_move, encore_move, last_move, last_landed, choice_move, charge_move,
             mimic_move[4], tf_species, tf_stats[5], tf_moves[4], last_hit_move;
    uint8_t  tf_pp[4], mimicked;
    int      sub_hp, bide_dmg, last_dmg, phys_dmg, phys_by, spec_dmg, spec_by, turn_dmg;
    int      action, act_move, act_slot, act_target, act_item, act_switch;   /* chosen action this turn */
    int      turn_in;                   /* turns on the field (Fake Out) */
    uint8_t  tf_ability;
} Battler;

typedef struct {
    uint8_t  reflect, light_screen, mist, safeguard, spikes, follow_me;
    int8_t   follow_by;
    uint8_t  fs_turns[2], wish_turns[2];
    int      fs_dmg[2], fs_by[2], wish_hp[2];
    uint16_t fs_move[2];
} BtSide;

typedef struct {
    int      active, phase, trainer, trainer_id, outcome;     /* outcome: -1 ongoing, 0 won, 1 lost, 2 ran, 3 caught, 4 foe fled / safari over */
    int      dbl, kind;                                       /* double battle; BK_* */
    Mon      foe[6];
    int      nfoe;
    Battler  bt[4];
    BtSide   side[2];
    int      weather, weather_t;                              /* 0 none, 1 rain, 2 sun, 3 sand, 4 hail; turns left (0 = permanent) */
    int      cur_b;                                           /* battler choosing an action */
    int      cursor, move_cursor, sub_cursor, runs, turn, wait;
    uint8_t  trainer_name[24], tclass_name[14], tname[14];
    BtEvent  ev[96];
    int      nev, cur_ev;
    int16_t  shown_hp[4];
    int16_t  hp[4], maxhp[4];
    uint16_t species[4];
    uint8_t  level[4], status[4], present[4];
    uint16_t pic_species[4];
    uint8_t  pic[4][64 * 64];
    uint32_t pal[4][16];
    uint32_t rng;
    uint32_t win_text, defeat_text;                           /* trainer texts (ROM addresses) */
    int      forced_switch, ball_t, hidden_foe, hit_t, hit_b;
    uint8_t  participated[6][6];                              /* [foe party][player party] */
    uint8_t  participated_any[6];                             /* player party mon was on the field (Amulet Coin) */
    int      music, prev_music, no_blackout, early_rival;
    int      trainer_class, trainer_pic, ai_flags;
    uint16_t trainer_items[4];
    uint8_t  tpic[64 * 64], ppic[64 * 64]; uint32_t tpal[16], ppal[16]; int tpic_ok, ppic_ok;
    int      learn_q[8][2], nlearn;                           /* pending (party slot, move) */
    int      leveled[6];
    int      pay_day, safari_bait, safari_rock, safari_catch, safari_flee;
    uint16_t last_item, used_held[2][6];                      /* used_held: Recycle */
    int      money_mul;                                       /* Amulet Coin */
    int      switch_queue[4], nswitch;                        /* fainted player battlers waiting for a replacement */
    int      pending_menu;
    int      first_turn_done;
    int      baton_pending, resume_k, resume_n, resume_ord[4];
    int      need_replace[4];                                 /* player positions waiting for a replacement */
    int      bag_item;                                        /* item picked in the bag, waiting for a target */
    /* player vs player (co-op): the challenger's game runs the battle (pvp 1); the partner's game (pvp 2) holds a
     * mirrored copy (its own side is side 0) that is refreshed after every step, and only chooses */
    int      pvp, pvp_wait;                                   /* pvp_wait: this side has chosen, waiting for the other */
    int      pvp_pick[4];                                     /* replacements picked (party slot), -1 none */
} Battle;

typedef struct {
    int facing, hidden, walk_dir, t, frames, delay, parity;
    uint32_t mv_pc;
    int x, y, active, removed, mv_type, timer, jump;            /* x,y: current position (templates keep the "perm" one) */
    int spr_x, spr_y;                                           /* sprite offset in pixels (the moving boxes in Hoenn's truck) */
} ObjState;

/* Generic list menu used by the start menu, bag, party, shop, multichoice. */
enum { UI_NONE, UI_START, UI_PARTY, UI_BAG, UI_SUMMARY, UI_MULTI, UI_SHOP, UI_SHOP_QTY, UI_PARTY_ACTION, UI_BAG_ACTION,
       UI_SAVE_CONFIRM, UI_DEX, UI_PICK_MON, UI_TRAINER_CARD, UI_NAMING, UI_GENDER, UI_NICK_ASK, UI_PC, UI_PC_ITEMS, UI_FLY,
       UI_LEARN, UI_EVOLVE, UI_HATCH, UI_TRADE, UI_SLOTS, UI_OPTIONS, UI_CLOCK, UI_STARTER };
enum { BK_NORMAL, BK_LEGENDARY, BK_OLD_MAN, BK_GHOST, BK_GHOST_SEEN, BK_SAFARI, BK_FIRST, BK_WALLY, BK_LINK };   /* BK_LINK: against another co-op player's team (coop.c) */   /* BK_WALLY: Wally's catching tutorial      BK_FIRST: Hoenn's first battle */
enum { LEARN_TM, LEARN_TUTOR, LEARN_RELEARN, LEARN_DELETE, LEARN_LEVEL };

typedef struct {
    int      mode, cursor, scroll, sel, qty, from, ret_mode, ret_cursor;
    int      ncount;
    uint32_t items[32];            /* multichoice texts (0x02000000 | list << 8 | k) or shop item ids */
    int      x, y, w;              /* multichoice box placement */
    int      purpose;              /* what the party picker is for */
    uint16_t pending_item;
    uint8_t  note[96];             /* one-line message shown at the bottom */
    int      note_t;
    /* naming screen */
    uint8_t  name_buf[12], *name_target;
    int      name_max, name_kind, name_page, name_next;   /* kind: 0 player, 1 rival, 2 mon, 3 box; next: chained screen after OK */
    unsigned name_species;
    /* PC */
    int      pc_box, pc_held_from;   /* pc_held_from: -1 none, else box*100+slot (party: 1000+slot) */
    Mon      pc_held;
    int      pc_has_held, pc_side;
    /* custom choice menus: items[i] = 0x01000000 | k refers to ctext[k]; res maps cursor -> VAR_RESULT */
    uint8_t  ctext[8][24], res[32];
    int      use_res, res_var, res_cancel;      /* res_var: special var index the choice goes to (0 = VAR_RESULT) */
    /* move learning / evolution (learn.c) */
    int      lr_slot, lr_kind, lr_stage, lr_next, lr_ok, lr_cur, lr_msg_t, lr_back, lr_nlist, lr_nq;
    uint16_t lr_move, lr_item, lr_list[32], lr_queue[8];
    unsigned lr_evolve;
    uint8_t  lr_msg[200];
    uint8_t  ev_pix[2][64 * 64]; uint32_t ev_pal[2][16];
    /* slot machine, in-game trade (specials.c) */
    int      sl_pos[3], sl_stopped, sl_bet, sl_bias, sl_win, sl_t, sl_machine, sl_spin;
    int      tr_slot, tr_idx;
} Ui;

/* co-op: another player on the same map, as the rendering game sees it (src/coop.c) */
typedef struct { int x, y, px, py, facing, walking, parity, gfx, color; } CoopMate;

typedef struct Game {
    const World *world;
    Map          map;
    int          x, y;             /* player tile */
    int          facing;           /* DIR_* */
    int          moving, step_t, step_len, parity, turn_delay, bump, jumping;
    int          just_warped;
    int          want_music;       /* song id the audio side should play (-1 = none) */
    int          map_music;        /* the map's default song (savebgm can override) */
    int          saved_music;
    int          sfx[8], nsfx;     /* SE requests for the audio side this frame */
    int          fanfare, fanfare_busy;
    int          cry;              /* species whose cry was requested (0 none) */
    unsigned long frame;
    Sprite       sprites[256];
    int          player_gfx;
    int          yesno, yn_cur;
    Battle       bt;
    int          in_battle;                  /* battle ran last frame (field reload on return) */
    int          step_cb;                    /* setstepcallback: 4 = Icefall Cave ice */
    int      weather_now, weather_next;                        /* field: setweather/doweather (-1 = the map's weather) */
    int          flash_level;                /* dark caves: 0 lit .. max (Ruby 4, FireRed 7), see field_flash_radius */
    int          dive_group, dive_num, dive_x, dive_y, dive_set;   /* setdivewarp (ON_DIVE_WARP scripts) and the dive under way */
    int          hole_group, hole_num;       /* setholewarp: where warphole MAP_UNDEFINED drops the player */
    SaveState    save;
    Script       script;
    Msg          msg;
    TextRes      text;
    ObjState     objs[64], pl;
    unsigned     prev_buttons, pressed, held;
    uint8_t      str_var[3][32];
    Ui           ui;
    int          fade, fade_dir;   /* 0..16 screen fade to black */
    int          monpic, monpic_x, monpic_y;   /* showmonpic */
    uint8_t      monpic_pix[64 * 64]; uint32_t monpic_pal[16];
    int          steps_since_battle, last_behavior, encounter_buff, repel_steps;
    int          sight_obj, sight_state, sight_t; /* trainer that spotted the player */
    int          want_save;        /* frontend should write the save file */
    struct { int active, x, y, step, timer, closing, done, large, gfx; } door;   /* gfx: index into doors */
    DoorGfx     *doors; int ndoors, doors_loaded;
    unsigned     tile_anim[2];          /* the tile animation counters of the primary and secondary tileset */
    int          door_seq;
    int          elev;             /* player elevation (Gen-3 collision layers) */
    int          spin_dir, waterfall, hop;      /* forced movement */
    int          fish_state, fish_t, fish_rod;         /* player walking through a door: 1 opening, 2 entering, 3 exit opening, 4 stepping out, 5 closing */
    Mon         *nick_mon;         /* ask for a nickname for this mon once the battle is over */
    Mon         *last_boxed;
    int          blackout, blackout_after_msg, poison_flash;
    uint8_t      str_var4[200];    /* gStringVar4 */
    int          coin_box, money_box, floor_box;     /* little info windows opened by scripts */
    uint8_t      floor_name[16];
    uint8_t      rematch[64];      /* objects on this map that want a rematch (VS Seeker) */
    int          last_trainer, last_trainer_mode;
    uint32_t     last_trainer_defeat;
    int          battle_kind;      /* BK_*: set right before starting a special battle */
    int          shake_t, shake_n, shake_dur, shake_ax, shake_ay, shake_dx, shake_dy;   /* ShakeScreen / elevator */
    int          rng_seed;
    int          truck, truck_t, truck_d[3];   /* Hoenn: truck ride of a new game (field.c); truck 1 waits for the field */
    int          pan_x, pan_y;     /* SetCameraPanning */
    int          dbg_view, dbg_noclip, dbg_no_wild;   /* developer tools (src/debug.c) */
    /* co-op (src/coop.c): the other players on this map (drawn, and NPCs walk round them), a marker colour
       above this player (0 = single player), and a camera the co-op view sets (top-left pixel of the view) */
    CoopMate     mates[3];
    int          nmates, coop_color, mate_push;   /* mate_push: frames spent walking into another player */
    struct Game *link_peer;        /* player vs player battle: the other player's game */
    int          coop_talk;        /* A pressed facing another player: its colour (coop.c answers) */
    int          cam_fixed, cam_x, cam_y;
    int          coop_items[8][2], ncoop_items;   /* co-op: items a script gave (+) or took (-) this frame, for the others */
} Game;

/* script.c */
void script_start(Game *g, uint32_t addr, int talk_obj);
void script_run(Game *g);
unsigned var_value(Game *g, unsigned id);
void var_set(Game *g, unsigned id, unsigned v);
int  script_cmd_find(const char *name, const char **sizes);
void script_set_family(int fam);                               /* command table of FAM_FRLG / FAM_RS */
const char *script_cmd_name(int op, const char **sizes);       /* NULL past the table */
const char *script_special_name(unsigned id);
int  script_special_find(const char *name);
int  script_cond(Game *g, int cond);                           /* goto_if condition against the last compare */
int  flag_get(const Game *g, unsigned id);
void flag_set(Game *g, unsigned id, int v);
/* game.c: used by scripts */
void game_msg_show(Game *g, const uint8_t *text);
void game_msg_close(Game *g);
void game_warp(Game *g, int group, int num, int warp_id, int x, int y);
void game_face_player(Game *g, int obj);
void game_apply_movement(Game *g, unsigned local_id, uint32_t rom_off);
int  game_movement_busy(Game *g, unsigned local_id);
int  game_obj_index(Game *g, unsigned local_id);
unsigned game_obj_gfx(const Game *g, int i);
void game_remove_object(Game *g, unsigned local_id);
void game_add_object(Game *g, unsigned local_id);
void game_play_se(Game *g, int se);
void game_play_fanfare(Game *g, int song);
void game_set_music(Game *g, int song);
void game_respawn(Game *g);
int  game_door_start(Game *g, int x, int y, int closing);
unsigned game_behavior_at(const Game *g, int x, int y);
int  game_object_at(const Game *g, int x, int y);
int  game_tile_blocked(const Game *g, int x, int y);
int  game_interact(Game *g);
long game_clock_minutes(const Game *g);           /* Hoenn clock: local minutes since day 0 (specials.c) */
/* field.c: surfing, bike, field moves, strength, currents/spin tiles, flash, fly, fishing, escape */
int  field_surfable(unsigned behavior);
int  field_try_move(Game *g, int dir);          /* 1 if handled (moved, blocked or special action) */
void field_boulder_landed(Game *g, int i);
void field_icefall_cracked(Game *g);     /* a pushed boulder stopped (holes) */
void field_soot_ice_redraw(Game *g);     /* RS: SetSootopolisGymCrackedIceMetatiles */
int  field_forced_dir(Game *g);                 /* direction of a forced step this frame, 0 none */
void field_arrived(Game *g);                    /* after each step: elevation, spin state */
int  field_truck_update(Game *g);              /* 1 while the truck ride holds the controls */
void specials_field_update(Game *g);           /* Hoenn PC blink and the like */
uint32_t field_water_script(Game *g);
uint32_t field_dive_script(Game *g, int emerge);   /* A on deep water / B under water: the Dive prompt, or 0 */           /* script when pressing A at water, 0 none */
void field_effect(Game *g, int id);             /* dofieldeffect */
int  field_flash_radius(const Game *g);       /* pixels of light around the player, 0 = no darkness */
void field_default_flash(Game *g);           /* SetDefaultFlashLevel: on entering a map */
/* system flags that FireRed/LeafGreen and Ruby/Sapphire number differently */
enum { SF_POKEMON_GET, SF_POKEDEX_GET, SF_SAFARI_MODE, SF_GAME_CLEAR, SF_NATIONAL_DEX, SF_USE_STRENGTH, SF_USE_FLASH, SF_BADGE01 };
unsigned sys_flag(const Game *g, int sf);
void game_flag_changed(Game *g, unsigned flag);
extern int script_quiet;
void game_run_map_script(Game *g, int type);     /* run a map script of the current map now (MAP_SCRIPT_ON_DIVE_WARP) */
int  game_preview_map(const Game *g, int grp, int num, Map *out);   /* the map after its ON_LOAD scripts */       /* setflag/clearflag: objects out of view follow their flag */
/* object graphics the engine treats specially: FireRed cut tree 95, rock 96, boulder 97, item ball 92; Ruby 82 86 87 59 */
enum { OG_TREE, OG_ROCK, OG_BOULDER, OG_ITEM_BALL };
unsigned field_gfx(const Game *g, int og);           /* SF_BADGE01 + n - 1: FLAG_BADGE0n_GET */
#define field_sys_flag(g, which) sys_flag(g, (which) ? SF_USE_FLASH : SF_USE_STRENGTH)
#define field_badge_flag(g, n) sys_flag(g, SF_BADGE01 + (n) - 1)
void field_map_loaded(Game *g, int warped, int prev_group, int prev_num, int prev_x, int prev_y);
void field_before_warp(Game *g, int new_type);
void field_render_dark(Game *g, uint32_t *fb, int px, int py);
int  field_moves_of(Game *g, const Mon *m, uint16_t *out);   /* field moves the mon knows */
void field_use_move(Game *g, int slot, unsigned move);
int  field_use_key_item(Game *g, unsigned item);  /* bike, rods, escape rope, town map; 1 if used */
void field_update_fishing(Game *g);
int  field_update_ui(Game *g);
void field_render_ui(Game *g, uint32_t *fb);
int  field_outdoors(const Game *g);
int  field_weather(const Game *g);
int  field_map_is_dark(const Game *g);
int  field_player_gfx(const Game *g);   /* 0 if the tile has a door animation */

/* a game pack as the world: game_open_pack opens it (stub: a ROM without data that carries the game profile);
   mods load after it; game_boot_pack then runs the pack's Ember-Only scripts and assembles its scripts, sound
   and assets. 0 on success, else -1 and *err. */
int  game_open_pack(World *w, Rom *stub, const char *pack_path, const char **err);
int  game_boot_pack(World *w, const char **err);
int  game_init(Game *g, const World *w, int group, int num, int x, int y, const char **err);
void game_new(Game *g);                         /* new game: player's room, fresh flags */
void game_free(Game *g);
void game_update(Game *g, unsigned buttons);
void game_render(Game *g, uint32_t *fb);       /* SCREEN_W * SCREEN_H, R in the low byte */
void game_player_pixel(const Game *g, int *px, int *py, int *walking, int *parity);   /* the player's sprite spot (map pixels) */
int  game_full_screen_ui(const Game *g);        /* a full-screen menu (party, bag, PC, ...) is open */
void game_give_mon(Game *g, unsigned species, int level);
int  game_give_mon_full(Game *g, const Mon *m);  /* party, returns slot or -1 when full */
void specials_trade_mon(Game *g, int slot, const Mon *incoming);   /* co-op: the trade scene with this Pokémon */
void game_claim_mon(Game *g, Mon *m);            /* set OT to the player if unset, Pokédex */
void game_msg_update(Game *g);
void game_reload_map(Game *g);

/* battle.c */
void battle_start_wild(Game *g, unsigned species, int level);
void battle_start_trainer(Game *g, unsigned trainer, uint32_t defeat_text, uint32_t win_text);
void battle_start_trainers(Game *g, unsigned trainer, unsigned trainer2, uint32_t defeat_text, uint32_t win_text);
/* co-op: a battle against another player's team played by the AI (battle_start_pvp: that player chooses); no experience, no prize money, no white-out */
void battle_start_link(Game *g, const Mon *party, int n, const uint8_t *name, int gender);
/* co-op: a battle between two players, each choosing for its own team; a runs it, b gets a mirrored view.
 * Both parties are only changed in the battle (the caller restores them afterwards). */
void battle_start_pvp(Game *a, Game *b);
void battle_update(Game *g, unsigned buttons);
void battle_render(Game *g, uint32_t *fb);
int  bt_item_usable_in_battle(Game *g, unsigned item);

/* items.c */
int  bag_count(const Game *g, unsigned item);
int  bag_add(Game *g, unsigned item, int qty);     /* 0 ok, -1 no room */
int  bag_remove(Game *g, unsigned item, int qty);  /* 0 ok, -1 not enough */
void item_name(const World *w, unsigned item, uint8_t *out16);
unsigned item_price(const World *w, unsigned item);
int  item_pocket(const World *w, unsigned item);   /* 1 items, 2 key, 3 balls, 4 TM/HM, 5 berries */
/* Use a healing item on a party mon outside/inside battle. Returns 1 if it had an effect; msg gets text. */
int  item_use_on_mon(Game *g, unsigned item, Mon *m, uint8_t *msg);
int  item_is_ball(unsigned item);
int  item_is_medicine(unsigned item);

/* menu.c */
void menu_open_options(Game *g);
void menu_open_start(Game *g);
void menu_open_multichoice(Game *g, int x, int y, unsigned list, int deflt, int can_cancel);
void menu_open_shop(Game *g, uint32_t list_off);
void menu_open_choice(Game *g, int x, int y, const uint8_t *const *texts, const uint8_t *results, int n, int can_cancel);
void ui_mon_icon(Game *g, uint32_t *fb, unsigned species, int x, int y, int frame);
/* naming.c */
void naming_open(Game *g, int kind, uint8_t *target, int max, unsigned species);
void naming_open_new_game(Game *g);
void nick_ask_open(Game *g, Mon *m);
int  naming_update(Game *g);
void naming_render(Game *g, uint32_t *fb);
/* learn.c: move learning outside battle, evolution in the field */
void learn_open(Game *g, int slot, unsigned move, int kind, unsigned item);
void learn_use_tm(Game *g, int slot, unsigned item);
int  learn_level_up(Game *g, int slot);
int  learn_use_stone(Game *g, int slot, unsigned item);
void evolve_open(Game *g, int slot, unsigned target, int can_cancel);
unsigned evolution_by_level(Game *g, const Mon *p);
int  learn_ui_update(Game *g);
void learn_ui_render(Game *g, uint32_t *fb);
/* daycare.c */
void egg_make(Game *g, Mon *m);
int  daycare_special(Game *g, const char *name, unsigned *ret);
int  daycare_step(Game *g);                     /* after each step: friendship, poison, day care, eggs */
void hatch_open(Game *g, int slot);
/* specials.c: move tutors, trades, Game Corner, Safari Zone, elevators, ferry and other script specials */
int  extra_special(Game *g, const char *name, unsigned *ret);
int  specials_ui_update(Game *g);
void specials_ui_render(Game *g, uint32_t *fb);
void specials_render_overlay(Game *g, uint32_t *fb);
int  safari_step(Game *g);                      /* 1 if a script was started */
int  vs_seeker_use(Game *g);
unsigned whiteout_money_loss(const Game *g);
void specials_play_slots(Game *g, unsigned machine);
int  field_rock_smash_encounter(Game *g);       /* field.c: 1 if a battle started */
int  text_width(Game *g, const uint8_t *t);
void ui_draw_msg(Game *g, uint32_t *fb, const uint8_t *msg);
int  hatch_update(Game *g);
void hatch_render(Game *g, uint32_t *fb);
/* pc.c */
int  box_store(Game *g, const Mon *m);          /* returns box index, -1 if all boxes are full */
void pc_open_menu(Game *g);                     /* special CreatePCMenu */
void pc_open_storage(Game *g);
void pc_open_items(Game *g);
int  pc_update(Game *g);
void pc_render(Game *g, uint32_t *fb);
int  menu_update(Game *g);                      /* returns 1 while a menu is open */
void menu_render(Game *g, uint32_t *fb);
/* Battle-side screens share the party / bag drawing. */
void menu_draw_party(Game *g, uint32_t *fb, int cursor, const char *prompt);
void menu_draw_bag(Game *g, uint32_t *fb, int cursor, int scroll, int pocket_filter);
int  menu_bag_list(Game *g, int pocket_filter, int *out_idx, int max);

/* ui helpers (menu.c) */
void ui_box(uint32_t *fb, int x, int y, int w, int h);
extern const uint8_t text_ext_len[25];   /* bytes of a 0xFC control code, the code byte included */
int  ui_text(Game *g, uint32_t *fb, int x, int y, const uint8_t *t, uint32_t fg, uint32_t shadow);
int  ui_text_s(Game *g, uint32_t *fb, int x, int y, const char *s, uint32_t fg, uint32_t shadow);
void ui_cursor(uint32_t *fb, int x, int y);
void ui_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t c);
void ui_fill(uint32_t *fb, uint32_t c);          /* the whole 240x160 UI window */
int  ui_de(const Game *g);
#define UI_FG 0xFF505050u
#define UI_SH 0xFFD0D0C8u

/* save.c */
int  save_write(const Game *g, const char *path);
int  save_read(Game *g, const char *path);       /* game must be initialised (world set) */
int  save_peek(const char *path, SaveState *out); /* only the SaveState (no warp); 0 = ok */

/* Shared pics (battle.c) */
int  load_mon_pic(const World *w, unsigned species, int front, uint8_t *pix64, uint32_t *pal16);
#endif
