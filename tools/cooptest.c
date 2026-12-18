/* cooptest: four players in one world (src/coop.c): joining, the shared story, people and views, saving.
 * usage: cooptest PACK|ROM map_dir [shot_prefix [lab_save]]      (FireRed: starts on Route 1)
 * lab_save: a save in Oak's lab before the starter (tests/coop/lab.txt): three players take their starters there */
#include "../src/coop.h"
#include "../src/gfx.h"
#include "../src/gen3text.h"
#include "../src/gamedata.h"
#include "../src/battle_int.h"
#include "../src/png.h"
#include "../src/view.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { ok = 0; fprintf(stderr, "line %d: check failed: %s\n", __LINE__, #c); } } while (0)

static World w; static Game host; static Coop C;
static uint32_t fb[VIEW_MAX_W * VIEW_MAX_H], out[VIEW_MAX_W * VIEW_MAX_H * 4];
static const char *prefix;

static void frames(int n, const unsigned *b)
{
    static const unsigned none[COOP_MAX];
    int i;
    for (i = 0; i < n; i++) { coop_update(&C, b ? b : none); coop_render(&C, fb); }
}

static void press(int player, unsigned btn) { unsigned b[COOP_MAX] = { 0 }; b[player] = btn; frames(1, b); frames(6, NULL); }

static int b_moves_slot1(Game *g) { return g->save.party[g->bt.bt[0].party].moves[1] != 0; }

static void shot(const char *name)
{
    char path[512];
    if (!prefix) return;
    coop_render(&C, fb);
    gfx_present(fb, view_w, view_h, out, view_w * 2, view_h * 2);
    snprintf(path, sizeof path, "%s%s.png", prefix, name);
    png_write_rgba(path, (const uint8_t *)out, (uint32_t)view_w * 2, (uint32_t)view_h * 2);
}

/* is the picture of player i's view (split into halves or quarters) more than black? */
static int view_lit(int i)
{
    int cols = 2, rows = C.n <= 2 ? 1 : 2, sw = view_w / cols, sh = view_h / rows, x, y, lit = 0;
    coop_render(&C, fb);
    for (y = 0; y < sh; y++) for (x = 0; x < sw; x++) {
        uint32_t p = fb[(size_t)((i / cols) * sh + y) * view_w + (i % cols) * sw + x];
        if ((p & 0xFF) + ((p >> 8) & 0xFF) + ((p >> 16) & 0xFF) > 120) lit++;
    }
    return lit > sw * sh / 4;
}

/* three players in Oak's lab: player 2 takes a ball (the lab's script runs in its game), names it on a screen that
   is not black; players 1 and 3 choose their starters then; Oak's Poke Balls later reach every bag */
static int lab_test(const char *save)
{
    static Game h2;
    const char *err = "";
    int ok = 1, f, i;
    for (i = 2; i <= 4; i++) { char p[64]; snprintf(p, sizeof p, "build/coop/lab.p%d.esav", i); remove(p); }
    if (game_init(&h2, &w, 4, 1, 6, 6, &err) || save_read(&h2, save)) { fprintf(stderr, "lab: cannot load %s\n", save); return 0; }
    view_w = 240; view_h = 160;
    coop_init(&C, &h2, save);
    frames(100, NULL);
    CHECK(coop_join(&C, &err) == 1 && coop_join(&C, &err) == 2);
    for (i = 0; i < 3; i++) CHECK(C.p[i]->save.nparty == 0 && bag_count(C.p[i], 4) == 0);   /* no starter, no balls yet */
    CHECK(C.p[1]->x == 7 && C.p[1]->y == 4);                  /* next to the host, the first ball to its right */
    { unsigned b[COOP_MAX] = { 0 }; b[1] = BTN_RIGHT; frames(1, b); frames(10, NULL); }
    for (f = 0; f < 1500 && C.p[1]->ui.mode != UI_NAMING; f++) { unsigned b[COOP_MAX] = { 0 }; if ((f / 8) % 2 == 0) b[1] = BTN_A; frames(1, b); }
    CHECK(C.p[1]->ui.mode == UI_NAMING && C.p[1]->save.nparty == 1);
    frames(20, NULL);
    CHECK(view_lit(1));                                        /* the nickname screen shows (the field stays faded out) */
    shot("lab_nickname");
    press(1, BTN_START); press(1, BTN_A);
    for (f = 0; f < 1500 && !(C.setup[0] == SETUP_STARTER && C.setup[2] == SETUP_STARTER); f++) { unsigned b[COOP_MAX] = { 0 }; if ((f / 8) % 2 == 0) b[1] = BTN_A; frames(1, b); }
    CHECK(C.setup[0] == SETUP_STARTER && C.setup[2] == SETUP_STARTER);
    shot("lab_starters");
    press(0, BTN_DOWN); press(0, BTN_A); press(0, BTN_B);     /* host: GLUMANDA, no nickname */
    press(2, BTN_DOWN); press(2, BTN_DOWN); press(2, BTN_A); press(2, BTN_B);   /* player 3: SCHIGGY */
    frames(20, NULL);
    printf("  lab: p1 %u, p2 %u, p3 %u\n", C.p[0]->save.party[0].species, C.p[1]->save.party[0].species, C.p[2]->save.party[0].species);
    CHECK(C.p[0]->save.nparty == 1 && C.p[0]->save.party[0].species == 4 && C.p[0]->save.party[0].level == 5);
    CHECK(C.p[1]->save.nparty == 1 && C.p[2]->save.nparty == 1 && C.p[2]->save.party[0].species == 7);
    CHECK(C.setup[0] == SETUP_NONE && C.setup[1] == SETUP_NONE && C.setup[2] == SETUP_NONE);
    coop_end(&C);
    game_free(&h2);
    return ok;
}

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    int ok = 1, i, j, same;
    char hs[256];
    if (argc < 3) { fprintf(stderr, "usage: cooptest PACK|ROM map_dir [shot_prefix]\n"); return 2; }
    prefix = argc > 3 ? argv[3] : NULL;
    TB_MKDIR("build"); TB_MKDIR("build/coop");
    snprintf(hs, sizeof hs, "build/coop/host.esav");
    for (i = 2; i <= 4; i++) { char p[64]; snprintf(p, sizeof p, "build/coop/host.p%d.esav", i); remove(p); }
    if (tool_world(&w, &rom, argv[1], argv[2], &err) || game_init(&host, &w, 3, 19, 11, 34, &err)) { fprintf(stderr, "%s\n", err); return 1; }
    game_give_mon(&host, 4, 12);                                /* Charmander */
    view_w = 240; view_h = 160;                                /* the GBA picture: co-op zooms out from there */
    coop_init(&C, &host, hs);
    frames(10, NULL);
    host.want_save = 1; frames(1, NULL);                       /* alone: the host's save request reaches the frontend */
    CHECK(host.want_save == 1);
    host.want_save = 0;

    /* three joiners next to the host, each with a starter the others do not lead with */
    for (i = 1; i < 4; i++) CHECK(coop_join(&C, &err) == i);
    CHECK(C.n == 4);
    frames(30, NULL);
    for (i = 0; i < 4; i++) printf("  p%d: map %d.%d %d,%d script %d ui %d msg %d fade %d/%d moving %d bt %d yesno %d\n", i + 1, C.p[i]->map.group, C.p[i]->map.num, C.p[i]->x, C.p[i]->y,
                                   C.p[i]->script.active, C.p[i]->ui.mode, C.p[i]->msg.state, C.p[i]->fade, C.p[i]->fade_dir, C.p[i]->moving, C.p[i]->bt.active, C.p[i]->yesno);
    for (i = 0; i < 4; i++) C.p[i]->dbg_no_wild = 1;           /* no wild battles in the grass */
    for (i = 1; i < 4; i++) {
        CHECK(C.p[i]->map.group == 3 && C.p[i]->map.num == 19);
        CHECK(C.p[i]->save.nparty == 1 && C.p[i]->save.party[0].level == 12);
        for (j = 0; j < i; j++) CHECK(C.p[i]->x != C.p[j]->x || C.p[i]->y != C.p[j]->y);
    }
    CHECK(C.p[1]->save.party[0].species != 4 && C.p[2]->save.party[0].species != 4 && C.p[1]->save.party[0].species != C.p[2]->save.party[0].species);
    CHECK(host.nmates == 3 && host.coop_color == 1 && C.p[2]->coop_color == 3);
    CHECK(C.merged == 1);                                      /* close together: one picture */
    printf("  zoom together: %dx%d\n", view_w, view_h);
    CHECK(view_w >= 240 && view_w < 540 && view_w * 2 == view_h * 3);   /* hardly wider than the GBA picture, same shape */
    shot("merged");

    /* players 1 and 2 meet: a trade (each picks the first Pokemon), then a battle */
    {
        unsigned s1 = host.save.party[0].species, s2 = C.p[1]->save.party[0].species, money = host.save.money, exp = host.save.party[0].exp;
        int k;
        CHECK(C.p[1]->x == host.x + 1 && C.p[1]->y == host.y);
        host.facing = DIR_EAST;
        press(0, BTN_A);
        CHECK(host.ui.mode == UI_MULTI);
        shot("link_menu");
        press(0, BTN_DOWN); press(0, BTN_A);                    /* TRADE */
        CHECK(C.p[1]->ui.mode == UI_MULTI);
        press(1, BTN_A);                                        /* YES */
        CHECK(host.ui.mode == UI_PICK_MON && C.p[1]->ui.mode == UI_PICK_MON);
        press(0, BTN_A); press(1, BTN_A);
        CHECK(host.ui.mode == UI_TRADE && C.p[1]->ui.mode == UI_TRADE);
        frames(60, NULL);
        shot("trade");
        for (k = 0; k < 40 && (host.ui.mode != UI_NONE || C.p[1]->ui.mode != UI_NONE); k++) { unsigned b[COOP_MAX] = { BTN_A, BTN_A }; frames(1, b); frames(10, NULL); }
        CHECK(host.ui.mode == UI_NONE && C.p[1]->ui.mode == UI_NONE);
        CHECK(host.save.party[0].species == s2 && C.p[1]->save.party[0].species == s1);
        printf("  traded: %u <-> %u\n", s1, s2);
        exp = host.save.party[0].exp;

        host.facing = DIR_EAST;
        {
            Mon p2team = C.p[1]->save.party[0];
            Game *b = C.p[1];
            press(0, BTN_A); press(0, BTN_A);                   /* BATTLE */
            press(1, BTN_A);                                    /* YES */
            CHECK(host.bt.active && host.bt.kind == BK_LINK && host.bt.pvp == 1);
            CHECK(b->bt.active && b->bt.pvp == 2 && b->link_peer == &host);
            for (k = 0; k < 900 && (host.bt.phase != BP_MENU || b->bt.phase != BP_MENU); k++) { unsigned bb[COOP_MAX] = { (k & 1) && host.bt.phase != BP_MENU ? BTN_A : 0, (k & 1) && b->bt.phase != BP_MENU ? BTN_A : 0 }; frames(1, bb); }
            CHECK(host.bt.phase == BP_MENU && b->bt.phase == BP_MENU);
            /* each sees its own team in front: the other's mon is the foe */
            CHECK(b->bt.species[0] == host.bt.species[1] && b->bt.species[1] == host.bt.species[0] && b->bt.species[0] == p2team.species);
            shot("pvp_choose");
            press(0, BTN_A); press(0, BTN_A);                   /* FIGHT, first move */
            CHECK(host.bt.phase == BP_WAIT && host.bt.turn == 0);
            shot("pvp_wait");
            press(1, BTN_A);
            CHECK(b->bt.phase == BP_MOVES);
            press(1, b_moves_slot1(b) ? BTN_RIGHT : 0); press(1, BTN_A);   /* the second move, if it has one */
            frames(2, NULL);
            CHECK(host.bt.turn == 1 && host.bt.phase == BP_EVENTS && b->bt.phase == BP_EVENTS);
            CHECK(host.bt.bt[1].act_slot == (b_moves_slot1(b) ? 1 : 0) && host.bt.bt[1].act_target == 0);
            printf("  pvp turn 1: p1 move %d, p2 move %d\n", host.bt.bt[0].act_move, host.bt.bt[1].act_move);
            for (k = 0; k < host.bt.nev && k < b->bt.nev; k++) {                   /* the same turn, as each player reads it */
                char t1[200], t2[200];
                gen3_decode(host.bt.ev[k].text, sizeof host.bt.ev[k].text, t1, sizeof t1); gen3_decode(b->bt.ev[k].text, sizeof b->bt.ev[k].text, t2, sizeof t2);
                if (t1[0] || t2[0]) printf("    p1 \"%s\" | p2 \"%s\"\n", t1, t2);
            }
            for (k = 0; k < 20000 && (host.bt.active || b->bt.active); k++) {
                unsigned bb[COOP_MAX] = { (k % 3) == 0 && host.bt.active ? BTN_A : 0, (k % 5) == 0 && b->bt.active ? BTN_A : 0 };
                frames(1, bb);
            }
            {
                char t1[200], t2[200];                           /* the last words: one won, the other lost */
                gen3_decode(host.bt.ev[host.bt.nev - 1].text, 200, t1, sizeof t1); gen3_decode(b->bt.ev[b->bt.nev - 1].text, 200, t2, sizeof t2);
                printf("    p1 \"%s\" | p2 \"%s\"\n", t1, t2);
                CHECK(strcmp(t1, t2) != 0);
            }
            frames(120, NULL);
            CHECK(!host.bt.active && !b->bt.active && C.link == 0 && !host.link_peer && !b->link_peer);
            CHECK(host.bt.outcome + b->bt.outcome == 1);
            CHECK(b->save.nparty == 1 && b->save.party[0].species == p2team.species && b->save.party[0].hp == p2team.hp && b->save.party[0].exp == p2team.exp);
            CHECK(host.save.money == money && host.save.party[0].exp == exp && host.save.party[0].hp == host.save.party[0].maxhp);
            CHECK(!host.blackout && !b->blackout && host.map.num == 19 && b->map.num == 19);
            printf("  pvp battle: p1 outcome %d, p2 outcome %d, %d turns, %d frames\n", host.bt.outcome, b->bt.outcome, host.bt.turn, k);
        }
        /* again with two Pokemon each: player 2 switches in the first turn, the fainted ones are replaced by their players */
        {
            Game *b = C.p[1];
            int switched = 0, replaced[2] = { 0, 0 }, last[2] = { 0, 1 };
            game_give_mon(&host, 19, 14); game_give_mon(b, 16, 14);           /* Rattata, Pidgey */
            host.facing = DIR_EAST;
            press(0, BTN_A); press(0, BTN_A);
            press(1, BTN_A);
            CHECK(host.bt.active && b->bt.active);
            for (k = 0; k < 900 && (host.bt.phase != BP_MENU || b->bt.phase != BP_MENU); k++) { unsigned bb[COOP_MAX] = { (k & 1) && host.bt.phase != BP_MENU ? BTN_A : 0, (k & 1) && b->bt.phase != BP_MENU ? BTN_A : 0 }; frames(1, bb); }
            press(0, BTN_A); press(0, BTN_A);                                   /* FIGHT */
            press(1, BTN_DOWN); press(1, BTN_A);                                /* POKEMON */
            CHECK(b->bt.phase == BP_PARTY);
            press(1, BTN_DOWN); press(1, BTN_A);                                /* the second one */
            frames(2, NULL);
            CHECK(host.bt.turn == 1 && host.bt.bt[1].in && host.bt.bt[1].party == 1 && b->bt.bt[0].party == 1);
            for (k = 0; k < 30000 && (host.bt.active || b->bt.active); k++) {
                unsigned bb[COOP_MAX] = { (k % 3) == 0 && host.bt.active ? BTN_A : 0, (k % 5) == 0 && b->bt.active ? BTN_A : 0 };
                if (host.bt.active && host.bt.bt[1].in && host.bt.bt[1].party == 1) switched = 1;
                if (host.bt.phase == BP_PARTY && host.bt.forced_switch == 1) replaced[0] = 1;
                if (b->bt.phase == BP_PARTY && b->bt.forced_switch == 1) replaced[1] = 1;
                if (host.bt.active && host.bt.bt[0].in) last[0] = host.bt.bt[0].party;
                if (host.bt.active && host.bt.bt[1].in) last[1] = host.bt.bt[1].party;
                frames(1, bb);
            }
            frames(120, NULL);
            CHECK(switched && (replaced[0] || replaced[1]));
            CHECK(!host.bt.active && !b->bt.active && C.link == 0 && host.bt.outcome + b->bt.outcome == 1);
            CHECK(host.save.nparty == 2 && b->save.nparty == 2 && host.save.party[1].hp == host.save.party[1].maxhp && b->save.party[1].hp == b->save.party[1].maxhp);
            printf("  pvp 2v2: p1 outcome %d, %d turns, replacements p1 %d p2 %d, last out %d/%d\n", host.bt.outcome, host.bt.turn, replaced[0], replaced[1], last[0], last[1]);
            host.save.nparty = 1; b->save.nparty = 1;
        }
    }

    /* the story is shared, a player's own state is not */
    flag_set(C.p[2], 0x300, 1); flag_set(C.p[1], 0x05, 1);
    var_set(C.p[3], 0x4050, 7); var_set(C.p[3], 0x4001, 9);
    flag_set(&host, sys_flag(&host, SF_USE_STRENGTH), 1);
    frames(1, NULL);
    for (i = 0; i < 4; i++) { CHECK(flag_get(C.p[i], 0x300)); CHECK(var_value(C.p[i], 0x4050) == 7); }
    CHECK(!flag_get(&host, 0x05) && flag_get(C.p[1], 0x05));
    CHECK(var_value(&host, 0x4001) == 0 && var_value(C.p[3], 0x4001) == 9);
    CHECK(!flag_get(C.p[1], sys_flag(&host, SF_USE_STRENGTH)));
    flag_set(C.p[1], 0x300, 0);                                /* clearing travels too */
    frames(1, NULL);
    CHECK(!flag_get(&host, 0x300));

    /* the people of the map follow the host's game */
    for (same = 1, i = 1; i < 4; i++) same &= !memcmp(C.p[i]->objs, host.objs, sizeof host.objs);
    CHECK(same);

    /* everyone walks on their own */
    {
        int ox[4], oy[4];
        unsigned b[COOP_MAX] = { BTN_UP, BTN_UP, BTN_UP, BTN_UP };
        for (i = 0; i < 4; i++) { ox[i] = C.p[i]->x; oy[i] = C.p[i]->y; }
        frames(40, b);
        frames(20, NULL);
        for (i = 0; i < 4; i++) CHECK(C.p[i]->x != ox[i] || C.p[i]->y != oy[i]);
        printf("  walked: %d,%d %d,%d %d,%d %d,%d\n", host.x, host.y, C.p[1]->x, C.p[1]->y, C.p[2]->x, C.p[2]->y, C.p[3]->x, C.p[3]->y);
    }
    CHECK(C.merged == 1);

    /* another player is in the way: a short push is blocked, a long one passes */
    {
        unsigned b[COOP_MAX] = { 0, 0, 0, BTN_UP };
        int y0;
        game_warp(C.p[3], 3, 19, -1, host.x, host.y + 1);
        frames(60, NULL);
        y0 = C.p[3]->y;
        CHECK(C.p[3]->x == host.x && y0 == host.y + 1);
        frames(20, b);
        CHECK(C.p[3]->y == y0);
        frames(40, b);
        CHECK(C.p[3]->y < y0);
    }

    /* player 2 runs far north on the same route: the picture splits */
    game_warp(C.p[1], 3, 19, -1, 11, 6);
    frames(60, NULL);
    CHECK(C.merged == 0 && host.nmates == 3);
    CHECK(view_w == 540 && view_h == 360);                     /* split: the widest picture */
    shot("split4");

    /* back to the group: shared again */
    game_warp(C.p[1], 3, 19, -1, host.x + 1, host.y + 1);
    frames(60, NULL);
    CHECK(C.merged == 1);

    /* another map: never shared, no mates there */
    game_warp(C.p[3], 4, 0, -1, 4, 6);                         /* the player's house 1F */
    frames(60, NULL);
    CHECK(C.merged == 0 && C.p[3]->nmates == 0 && host.nmates == 2);
    shot("other_map");

    /* saving writes every player's file; a player who leaves and joins again gets their party back */
    {
        unsigned sp = C.p[3]->save.party[0].species;
        CHECK(coop_save_all(&C) == 0);
        CHECK(coop_leave(&C) == 3);
        CHECK(coop_join(&C, &err) == 3);
        frames(30, NULL);
        CHECK(C.p[3]->save.party[0].species == sp && C.p[3]->map.group == 3 && C.p[3]->map.num == 19);
    }

    /* two players: side by side */
    coop_leave(&C); coop_leave(&C);
    game_warp(C.p[1], 3, 19, -1, 11, 6);
    frames(60, NULL);
    CHECK(C.n == 2 && C.merged == 0);
    shot("split2");
    coop_end(&C);
    CHECK(C.n == 1 && host.coop_color == 0);

    /* joining with the menus: a new game (gender, own name), a starter of its choice, then its save from the list */
    {
        int k, n4;
        char nm[16];
        for (i = 2; i <= 9; i++) { char p[64]; snprintf(p, sizeof p, "build/coop/host.p%d.esav", i); remove(p); }
        flag_set(&host, sys_flag(&host, SF_POKEMON_GET), 1);
        C.menus = 1;
        CHECK(coop_join(&C, &err) == 1);
        frames(5, NULL);
        CHECK(C.setup[1] == SETUP_LIST && C.p[1]->ui.mode == UI_MULTI && C.list_n == 1);   /* no saves yet: only a new game */
        CHECK(C.merged == 0 && host.nmates == 0);              /* not in the world while it chooses */
        shot("join_list");
        press(1, BTN_A);                                       /* NEW GAME */
        CHECK(C.setup[1] == SETUP_GENDER && C.p[1]->ui.mode == UI_GENDER);
        press(1, BTN_DOWN); press(1, BTN_A);                   /* girl */
        CHECK(C.setup[1] == SETUP_NAME && C.p[1]->ui.mode == UI_NAMING && C.p[1]->save.gender == 1);
        press(1, BTN_A); press(1, BTN_RIGHT); press(1, BTN_A); /* "AB" */
        shot("join_name");
        press(1, BTN_START); press(1, BTN_A);                  /* OK: its name only, no rival's name after it */
        frames(10, NULL);
        gen3_decode(C.p[1]->save.player_name, 16, nm, sizeof nm);
        printf("  joined as %s, slot %d, setup %d, ui %d\n", nm, C.slot[1], C.setup[1], C.p[1]->ui.mode);
        CHECK(!strcmp(nm, "AB") && C.slot[1] == 2 && C.p[1]->save.nparty == 0);
        CHECK(C.setup[1] == SETUP_STARTER && C.p[1]->ui.mode == UI_MULTI);   /* no Pokemon yet: a starter of its choice */
        shot("join_starter");
        press(1, BTN_DOWN); press(1, BTN_DOWN); press(1, BTN_A);   /* SCHIGGY */
        frames(10, NULL);
        CHECK(C.p[1]->save.nparty == 1 && C.p[1]->save.party[0].species == 7 && C.p[1]->save.party[0].level == 12);
        CHECK(C.p[1]->ui.mode == UI_NICK_ASK);
        press(1, BTN_B);
        CHECK(C.p[1]->ui.mode == UI_NONE && C.setup[1] == SETUP_NONE && host.nmates == 1);
        n4 = bag_count(C.p[1], 4);

        /* an item a script gives (here: recorded as the script command does) reaches every bag; a key item taken too */
        host.coop_items[0][0] = 4; host.coop_items[0][1] = 5; host.coop_items[1][0] = 349; host.coop_items[1][1] = 1; host.ncoop_items = 2;
        bag_add(&host, 4, 5); bag_add(&host, 349, 1);
        frames(1, NULL);
        CHECK(bag_count(C.p[1], 4) == n4 + 5 && bag_count(C.p[1], 349) == 1);
        C.p[1]->coop_items[0][0] = 349; C.p[1]->coop_items[0][1] = -1; C.p[1]->ncoop_items = 1;
        bag_remove(C.p[1], 349, 1);
        frames(1, NULL);
        CHECK(bag_count(&host, 349) == 0);

        /* it leaves (saved), joins again: its save is in the list, by name */
        CHECK(coop_leave(&C) == 1);
        CHECK(coop_join(&C, &err) == 1);
        frames(5, NULL);
        CHECK(C.list_n == 2 && C.list_slot[0] == 2 && C.list_slot[1] == 0);
        press(1, BTN_A);
        frames(10, NULL);
        gen3_decode(C.p[1]->save.player_name, 16, nm, sizeof nm);
        CHECK(C.setup[1] == SETUP_NONE && !strcmp(nm, "AB") && C.p[1]->save.nparty == 1 && C.p[1]->save.party[0].species == 7);
        CHECK(C.p[1]->map.group == host.map.group && C.p[1]->map.num == host.map.num);
        /* a second joiner does not see the save the first one plays */
        CHECK(coop_join(&C, &err) == 2);
        frames(5, NULL);
        CHECK(C.list_n == 1);
        press(2, BTN_A); press(2, BTN_A);                      /* new game, boy */
        press(2, BTN_START); press(2, BTN_A);                  /* no name typed: keeps SPIEL.3 */
        frames(10, NULL);
        CHECK(C.slot[2] == 3 && C.setup[2] == SETUP_STARTER);
        press(2, BTN_A); press(2, BTN_B);
        CHECK(C.p[2]->save.nparty == 1 && C.p[2]->save.party[0].species == 1);
        for (k = 0; k < 2; k++) coop_leave(&C);
        /* player 1 plays save 2 alone (CONTINUE, then LEFT/RIGHT): a joiner's list leaves it out */
        coop_set_host_slot(&C, 2);
        CHECK(!strcmp(coop_player_save(&C, 0), "build/coop/host.p2.esav"));
        CHECK(coop_join(&C, &err) == 1);
        frames(5, NULL);
        CHECK(C.list_n == 2 && C.list_slot[0] == 3);
        coop_leave(&C);
        coop_set_host_slot(&C, 0);
        CHECK(!strcmp(coop_player_save(&C, 0), hs));
        C.menus = 0;
    }
    if (argc > 4 && !lab_test(argv[4])) ok = 0;
    printf("cooptest: %s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
