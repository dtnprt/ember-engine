/* Hoenn new game: Prof. Birch's speech as in Ruby/Sapphire (main_menu.c, Task_NewGameSpeech1..33).
 * The floor shadow on BG1 slides and fades by palette steps, Birch, Azurill and the two trainer pictures
 * fade in and out by alpha blending, then gender (Brendan/May slide in from the right), a name from the
 * presets or the naming screen, "So it's ...?", and the player shrinks away into the new game.
 * Graphics, texts and names come from the pack; own implementation on ppu.c. */
#include "birch.h"
#include "ppu.h"
#include "text.h"
#include "view.h"
#include "battle_int.h"
#include <stdlib.h>
#include <string.h>

enum { SP_BIRCH, SP_AZURILL, SP_BRENDAN, SP_MAY, SP_N };
enum { M_NONE, M_GENDER, M_NAMES, M_YESNO, M_FIGURE };
enum { SPECIES_AZURILL_RS = 350, MUS_ROUTE122 = 374 };
#define DE(g, d, e) (ui_de(g) ? (d) : (e))

typedef void (*Task)(void);
typedef struct { int on, x, y, blend, scale; uint8_t sheet[64 * 32]; } Spr;

static struct {
    Game *g;
    Ppu p;
    Task task;
    unsigned pressed;
    Spr s[SP_N];
    int bghofs, timer, trainer, gender_sel, menu, cursor, msg_on, naming, frame, shrink_y, shrink_t;
    int figure;                                                   /* Divers: choosing the figure (the same slide-in) */
    int sf_on, sf_dir, sf_eva, sf_int, sf_cnt, sf_done;           /* sprite fade (Task_SpriteFadeIn/Out) */
    int bf_on, bf_dir, bf_lvl, bf_delay, bf_int, bf_cnt;          /* floor shadow fade (HandleFloorShadowFade*) */
    int az_t;                                                     /* Azurill comes out */
    int wait_a;                                                   /* gSystemText_NewPara: wait for A */
} B;

static const Rom *rom(void) { return B.g->world->assets; }
static uint32_t sym(const char *n) { return world_asset(B.g->world, n); }
static const uint8_t *text(const char *n)
{
    static const uint8_t empty[1] = { 0xFF };
    uint32_t o = sym(n);
    return o && o < rom()->size ? rom()->data + o : empty;
}
static void se(int id) { game_play_se(B.g, id); }

/* ---- pictures ------------------------------------------------------------------------------------------ */
static void pic_to_sprite(Spr *s, int palslot, const uint8_t *pix, const uint32_t *pal)
{
    uint16_t c[16];
    int k, x, y;
    memset(s->sheet, 0, sizeof s->sheet);
    for (y = 0; y < 64; y++) for (x = 0; x < 64; x++) {
        int t = (y / 8) * 8 + x / 8, o = t * 32 + (y % 8) * 4 + (x % 8) / 2;
        s->sheet[o] |= (uint8_t)((pix[y * 64 + x] & 15) << ((x & 1) * 4));
    }
    for (k = 0; k < 16; k++) c[k] = (uint16_t)(((pal[k] >> 3) & 31) | ((pal[k] >> 11) & 31) << 5 | ((pal[k] >> 19) & 31) << 10);
    ppu_pal_raw(&B.p, 256 + palslot * 16, c, 16);
}
static void load_sprites(void)
{
    const World *w = B.g->world;
    uint8_t pix[64 * 64]; uint32_t pal[16];
    uint32_t o = sym("gSpriteImage_839DC14");
    int k;
    if (o && o + 2048 <= rom()->size) memcpy(B.s[SP_BIRCH].sheet, rom()->data + o, 2048);
    if ((o = sym("gBirchPalette")) != 0) ppu_pal(&B.p, 256, rom(), o, 16);
    if (!load_mon_pic(w, SPECIES_AZURILL_RS, 1, pix, pal)) pic_to_sprite(&B.s[SP_AZURILL], 1, pix, pal);
    for (k = 0; k < 2; k++)                                      /* CreateTrainerSprite(0/1): Brendan, May */
        if (!load_pic_tables(w, sym("gTrainerFrontPicTable"), sym("gTrainerFrontPicPaletteTable"), (unsigned)k, pix, pal))
            pic_to_sprite(&B.s[SP_BRENDAN + k], 2 + k, pix, pal);
    for (k = 0; k < SP_N; k++) B.s[k].scale = 256;
}

/* ---- fades --------------------------------------------------------------------------------------------- */
static void sprite_fade(int in, int interval)                    /* StartSpriteFadeIn / StartSpriteFadeOut */
{
    B.sf_on = 1; B.sf_dir = in ? 1 : -1; B.sf_eva = in ? 0 : 16; B.sf_int = interval; B.sf_cnt = interval; B.sf_done = 0;
}
static void bg_fade(int in, int interval)                        /* StartBackgroundFadeIn / Out */
{
    B.bf_on = 1; B.bf_dir = in ? -1 : 1; B.bf_lvl = in ? 8 : 0; B.bf_delay = 8; B.bf_int = interval; B.bf_cnt = interval;
}
static void shadow_pal(int lvl)
{
    uint32_t o = sym("gUnknown_081E795C");
    if (o) ppu_pal(&B.p, 1, rom(), o + (uint32_t)lvl * 2, 8);
}
static void fades_step(void)
{
    if (B.sf_on) {
        if (B.sf_eva == (B.sf_dir > 0 ? 16 : 0)) { B.sf_on = 0; B.sf_done = 1; }
        else if (B.sf_cnt) B.sf_cnt--;
        else { B.sf_cnt = B.sf_int; B.sf_eva += B.sf_dir; }
    }
    if (B.bf_on) {
        if (B.bf_delay) B.bf_delay--;
        else if (B.bf_lvl == (B.bf_dir > 0 ? 8 : 0)) B.bf_on = 0;
        else if (B.bf_cnt) B.bf_cnt--;
        else { B.bf_cnt = B.bf_int; B.bf_lvl += B.bf_dir; shadow_pal(B.bf_lvl); }
    }
}

/* ---- text ---------------------------------------------------------------------------------------------- */
static void say(const uint8_t *t) { B.msg_on = 1; game_msg_show(B.g, t); }
static int said(void)                                             /* BirchSpeechUpdateWindowText */
{
    return B.msg_on && (B.g->msg.state == MSG_DONE || B.g->msg.state == MSG_IDLE);
}
static void name_preset(int i, uint8_t *out)                     /* gMale/FemalePresetNames: NEW NAME, 4 names */
{
    static const char *boy[] = { "gBirchText_NewName", "gDefaultBoyName1", "gDefaultBoyName2", "gDefaultBoyName3", "gDefaultBoyName4" };
    static const char *girl[] = { "gBirchText_NewName", "gDefaultGirlName1", "gDefaultGirlName2", "gDefaultGirlName3", "gDefaultGirlName4" };
    const uint8_t *t = text(B.g->save.gender ? girl[i] : boy[i]);
    int k;
    for (k = 0; k < 15 && t[k] != 0xFF; k++) out[k] = t[k];
    out[k] = 0xFF;
}
static void set_preset_name(int i)                               /* SetPresetPlayerName: 7 characters */
{
    uint8_t n[16];
    int k;
    name_preset(i, n);
    for (k = 0; k < 7 && n[k] != 0xFF; k++) B.g->save.player_name[k] = n[k];
    for (; k < 8; k++) B.g->save.player_name[k] = 0xFF;
}
static int menu_input(int n, int wrap)                           /* index, -1 nothing, -2 B */
{
    if (B.pressed & BTN_UP) { if (B.cursor > 0) B.cursor--; else if (wrap) B.cursor = n - 1; else return -1; se(SE_SELECT); }
    else if (B.pressed & BTN_DOWN) { if (B.cursor < n - 1) B.cursor++; else if (wrap) B.cursor = 0; else return -1; se(SE_SELECT); }
    else if (B.pressed & BTN_A) return B.cursor;
    else if (B.pressed & BTN_B) return -2;
    return -1;
}

/* ---- the speech ---------------------------------------------------------------------------------------- */
static void t1(void); static void t2(void); static void t3(void); static void t4(void); static void t5(void);
static void t6(void); static void t7(void); static void t8(void); static void t9(void); static void t10(void);
static void t11(void); static void t12(void); static void t13(void); static void t14(void); static void t15(void);
static void t16(void); static void t17(void); static void t18(void); static void t19(void); static void t20(void);
static void t21(void); static void t22(void); static void t_naming(void); static void t23(void); static void t24(void);
static void t25(void); static void t26(void); static void t27(void); static void t28(void); static void t29(void);
static void t30(void); static void t31(void); static void t32(void); static void t33(void); static void t_done(void);

static void t1(void) { B.timer = 216; B.task = t2; }             /* 3.6 s of the empty floor */
static void t2(void)
{
    if (B.timer) { B.timer--; return; }
    B.s[SP_BIRCH].on = 1; B.s[SP_BIRCH].x = 136; B.s[SP_BIRCH].y = 60; B.s[SP_BIRCH].blend = 1;
    sprite_fade(1, 10); bg_fade(1, 20);
    B.timer = 80; B.task = t3;
}
static void t3(void)
{
    if (!B.sf_done) return;
    B.s[SP_BIRCH].blend = 0;
    if (B.timer) { B.timer--; return; }
    say(text("gBirchSpeech_Welcome")); B.task = t4;
}
static void t4(void) { if (!ppu_fading(&B.p) && said()) { say(text("gBirchSpeech_ThisIsPokemon")); B.task = t5; } }
static void t5(void) { if (said()) B.task = t6; }
static void t6(void)
{
    Spr *a = &B.s[SP_AZURILL];
    a->on = 1; a->x = 104; a->y = 72; B.az_t = 0;                /* CreatePokeballSprite: it pops out of a ball */
    B.timer = 0; B.task = t7;
}
static void t7(void)
{
    if (B.timer == 32) B.g->cry = SPECIES_AZURILL_RS;
    if (B.timer > 95) { B.wait_a = 1; B.task = t8; }
    if (B.timer < 16384) B.timer++;
}
static void t8(void)
{
    if (B.wait_a) { if (B.pressed & (BTN_A | BTN_B)) { B.wait_a = 0; } return; }
    say(text("gBirchSpeech_WorldInhabitedByPokemon")); B.task = t9;
}
static void t9(void) { if (said()) { say(text("gBirchSpeech_AndYouAre")); B.task = t10; } }
static void t10(void)
{
    if (!said()) return;
    B.s[SP_BIRCH].blend = B.s[SP_AZURILL].blend = 1;
    sprite_fade(0, 2); bg_fade(0, 1);
    B.timer = 64; B.task = t11;
}
static void t11(void)                                             /* the floor slides to the right */
{
    if (B.bghofs != -60) { B.bghofs -= 2; return; }
    B.task = t12;
}
static void t12(void)
{
    Spr *s;
    if (!B.sf_done) return;
    B.s[SP_BIRCH].on = B.s[SP_AZURILL].on = 0;
    if (B.timer) { B.timer--; return; }
    s = &B.s[SP_BRENDAN];
    s->on = 1; s->x = 180; s->y = 60; s->blend = 1;
    B.trainer = SP_BRENDAN; B.gender_sel = 0;
    sprite_fade(1, 2); bg_fade(1, 1);
    B.task = t13;
}
static void t13(void) { if (B.sf_done) { B.s[B.trainer].blend = 0; B.task = t14; } }
static void t14(void) { B.menu = M_NONE; say(text("gBirchSpeech_AreYouBoyOrGirl")); B.task = t15; }
static void t15(void) { if (said()) { B.menu = M_GENDER; B.cursor = B.gender_sel; B.figure = 0; B.task = t16; } }
static void t16f(void);
static void t16(void)                                             /* gender menu: BOY, GIRL, DIVERS */
{
    int r = menu_input(3, 0);
    if (r == 2) {                                                 /* Divers: then the figure */
        static uint8_t q[96];
        se(SE_SELECT);
        B.g->save.divers = 1;
        gen3_encode(DE(B.g, "Welche Figur möchtest du sein?", "Which figure do you want to be?"), q, sizeof q);
        say(q);
        B.menu = M_FIGURE; B.cursor = B.gender_sel; B.figure = 1; B.task = t16f;
        return;
    }
    if (r >= 0) {
        se(SE_SELECT);
        B.g->save.gender = r; B.g->save.divers = 0;
        B.menu = M_NONE; B.task = t19;
        return;
    }
    if (B.cursor < 2 && B.cursor != B.gender_sel) {                               /* the other one slides in */
        B.gender_sel = B.cursor;
        B.s[B.trainer].blend = 1;
        sprite_fade(0, 0);
        B.task = t17;
    }
}
static void t16f(void)                                            /* Divers: FIGURE 1 / 2, the figure slides in as in the gender menu */
{
    int r;
    if (!said()) return;
    r = menu_input(2, 0);
    if (r == -2) { se(SE_SELECT); B.g->save.divers = 0; B.figure = 0; B.task = t14; return; }
    if (r >= 0) {
        se(SE_SELECT);
        B.g->save.gender = r;
        B.menu = M_NONE; B.figure = 0; B.task = t19;
        return;
    }
    if (B.cursor != B.gender_sel) {
        B.gender_sel = B.cursor;
        B.s[B.trainer].blend = 1;
        sprite_fade(0, 0);
        B.task = t17;
    }
}
static void t17(void)
{
    Spr *s = &B.s[B.trainer];
    if (!B.sf_done) { s->x += 4; return; }
    s->on = 0;
    B.trainer = B.gender_sel ? SP_MAY : SP_BRENDAN;
    s = &B.s[B.trainer];
    s->x = 240; s->y = 60; s->on = 1; s->blend = 1;
    sprite_fade(1, 0);
    B.task = t18;
}
static void t18(void)
{
    Spr *s = &B.s[B.trainer];
    if (s->x > 180) { s->x -= 4; return; }
    s->x = 180;
    if (B.sf_done) { s->blend = 0; B.task = B.figure ? t16f : t16; }
}
static void t19(void) { say(text("gBirchSpeech_WhatsYourName")); B.task = t20; }
static void t20(void) { if (said()) { B.menu = M_NAMES; B.cursor = 0; B.task = t21; } }
static void t21(void)                                             /* name menu */
{
    int r = menu_input(5, 1);
    if (r >= 1) { se(SE_SELECT); B.menu = M_NONE; set_preset_name(r); B.task = t23; }
    else if (r == 0) { se(SE_SELECT); ppu_fade(&B.p, 0xFFFFFFFFu, 0, 0, 16, 0); B.task = t22; }
    else if (r == -2) { se(SE_SELECT); B.menu = M_NONE; B.task = t14; }
}
static void t22(void)
{
    if (ppu_fading(&B.p)) return;
    set_preset_name(1);
    B.msg_on = 0; game_msg_close(B.g);
    naming_open(B.g, 0, B.g->save.player_name, 7, 0);
    B.naming = 1; B.task = t_naming;
}
static void t_naming(void)
{
    if (naming_update(B.g) && B.g->ui.mode != UI_NONE) return;
    memset(&B.g->ui, 0, sizeof B.g->ui);
    B.naming = 0;
    if (B.g->save.player_name[0] == 0xFF) set_preset_name(1);
    ppu_fade(&B.p, 0xFFFFFFFFu, 0, 16, 0, 0);                    /* CB_ContinueNewGameSpeechPart2 */
    B.task = t23;
}
static void t23(void) { B.menu = M_NONE; say(text("gBirchSpeech_SoItsPlayer")); B.task = t24; }
static void t24(void) { if (said()) { B.menu = M_YESNO; B.cursor = 0; B.task = t25; } }
static void t25(void)
{
    int r = menu_input(2, 0);
    if (r == 0) {
        se(SE_SELECT); B.menu = M_NONE;
        B.s[B.trainer].blend = 1;
        sprite_fade(0, 2); bg_fade(0, 1);
        B.task = t26;
    } else if (r == 1 || r == -2) { se(SE_SELECT); B.menu = M_NONE; B.task = t14; }
}
static void t26(void) { if (B.bghofs) { B.bghofs += 2; return; } B.task = t27; }
static void t27(void)
{
    if (!B.sf_done) return;
    B.s[SP_BRENDAN].on = B.s[SP_MAY].on = 0;
    B.s[SP_BIRCH].on = 1; B.s[SP_BIRCH].x = 136; B.s[SP_BIRCH].y = 64; B.s[SP_BIRCH].blend = 1;
    B.s[SP_AZURILL].on = 1; B.s[SP_AZURILL].x = 104; B.s[SP_AZURILL].y = 72; B.s[SP_AZURILL].blend = 1;
    sprite_fade(1, 2); bg_fade(1, 1);
    say(text("gBirchSpeech_AhOkayYouArePlayer"));
    B.task = t28;
}
static void t28(void)
{
    if (!B.sf_done) return;
    B.s[SP_BIRCH].blend = B.s[SP_AZURILL].blend = 0;
    if (!said()) return;
    B.s[SP_BIRCH].blend = B.s[SP_AZURILL].blend = 1;
    sprite_fade(0, 2); bg_fade(0, 1);
    B.timer = 64; B.task = t29;
}
static void t29(void)
{
    Spr *s;
    if (!B.sf_done) return;
    B.s[SP_BIRCH].on = B.s[SP_AZURILL].on = 0;
    if (B.timer) { B.timer--; return; }
    B.trainer = B.g->save.gender ? SP_MAY : SP_BRENDAN;
    s = &B.s[B.trainer];
    s->x = 120; s->y = 60; s->on = 1; s->blend = 1;
    sprite_fade(1, 2); bg_fade(1, 1);
    say(text("gBirchSpeech_AreYouReady"));
    B.task = t30;
}
static void t30(void)
{
    if (!B.sf_done) return;
    B.s[B.trainer].blend = 0;
    if (!said()) return;
    B.shrink_t = 0; B.shrink_y = 0;                               /* gSpriteAffineAnimTable_81E79AC + ShrinkPlayerSprite */
    ppu_fade(&B.p, 0x0000FFFFu, 0, 0, 16, 0);
    game_set_music(B.g, 0);                                       /* FadeOutBGM(4) */
    B.msg_on = 0; game_msg_close(B.g);
    B.task = t31;
}
static void t31(void) { if (B.shrink_t >= 48) B.task = t32; }
static void t32(void)
{
    if (ppu_fading(&B.p)) return;
    B.p.bg[1].on = 0;
    ppu_fade(&B.p, 0xFFFF0000u, 0, 0, 16, 0x7FFF);
    B.task = t33;
}
static void t33(void) { if (!ppu_fading(&B.p)) B.task = t_done; }
static void t_done(void) { }

/* ---- drawing ------------------------------------------------------------------------------------------- */
static void draw_arrow(uint32_t *fb, int x, int y)
{
    int i, j, b = (B.frame >> 3) & 1;
    for (i = 0; i < 4; i++) for (j = 0; j < 7 - 2 * i; j++) {
        int X = x + i + j, Y = y + i + b;
        if (X >= 0 && X < PPU_W && Y >= 0 && Y < PPU_H) fb[Y * fb_stride + X] = UI_FG;
    }
}
static void draw_msg(uint32_t *fb)                               /* Menu_DrawStdWindowFrame(2, 13, 27, 18), text at (3, 14) */
{
    const Msg *m = &B.g->msg;
    int x, y;
    ui_box(fb, 16, 104, 208, 48);
    for (y = 0; y < MSG_H && 112 + y < 150; y++)
        for (x = 0; x < 196 && x < MSG_W; x++) {
            uint8_t c = m->surf[y * MSG_W + x];
            if (c == 2) fb[(112 + y) * fb_stride + 24 + x] = UI_FG;
            else if (c == 3) fb[(112 + y) * fb_stride + 24 + x] = UI_SH;
        }
    if (m->state == MSG_WAIT_PARA || m->state == MSG_WAIT_SCROLL || B.wait_a) draw_arrow(fb, 208, 140);
}
static void draw_menu(uint32_t *fb)
{
    int i;
    uint8_t n[16];
    if (B.menu == M_GENDER) {                                     /* CreateGenderMenu(2, 4), and DIVERS */
        ui_box(fb, 16, 32, 64, 64);
        ui_text(B.g, fb, 32, 41, text("gBirchText_Boy"), UI_FG, UI_SH);
        ui_text(B.g, fb, 32, 57, text("gBirchText_Girl"), UI_FG, UI_SH);
        ui_text_s(B.g, fb, 32, 73, DE(B.g, "DIVERS", "OTHER"), UI_FG, UI_SH);
        ui_cursor(fb, 22, 45 + B.cursor * 16);
    } else if (B.menu == M_FIGURE) {
        ui_box(fb, 16, 32, 72, 48);
        ui_text_s(B.g, fb, 32, 41, DE(B.g, "FIGUR 1", "FIGURE 1"), UI_FG, UI_SH);
        ui_text_s(B.g, fb, 32, 57, DE(B.g, "FIGUR 2", "FIGURE 2"), UI_FG, UI_SH);
        ui_cursor(fb, 22, 45 + B.cursor * 16);
    } else if (B.menu == M_NAMES) {                               /* CreateNameMenu(2, 1) */
        ui_box(fb, 16, 8, 88, 96);
        for (i = 0; i < 5; i++) { name_preset(i, n); ui_text(B.g, fb, 32, 17 + i * 16, n, UI_FG, UI_SH); }
        ui_cursor(fb, 22, 21 + B.cursor * 16);
    } else if (B.menu == M_YESNO) {                               /* DisplayYesNoMenu(2, 1) */
        ui_box(fb, 16, 8, 56, 48);
        ui_text_s(B.g, fb, 32, 17, DE(B.g, "JA", "YES"), UI_FG, UI_SH);
        ui_text_s(B.g, fb, 32, 33, DE(B.g, "NEIN", "NO"), UI_FG, UI_SH);
        ui_cursor(fb, 22, 21 + B.cursor * 16);
    }
}
static void build_objs(void)
{
    int k, o = 0;
    memset(B.p.obj, 0, sizeof B.p.obj);
    for (k = 0; k < SP_N; k++) {
        static const int order[SP_N] = { SP_AZURILL, SP_BIRCH, SP_BRENDAN, SP_MAY };   /* Azurill in front of Birch */
        Spr *s = &B.s[order[k]];
        PpuObj *ob;
        int sc = s->scale;
        if (!s->on) continue;
        if (order[k] == SP_AZURILL && B.az_t < 16) sc = 16 + B.az_t * 15;
        ob = ppu_obj(&B.p, o++);
        ob->on = 1; ob->prio = 0; ob->w = ob->h = 64; ob->sheet = s->sheet; ob->tile = 0;
        ob->pal = order[k] == SP_BIRCH ? 0 : order[k] == SP_AZURILL ? 1 : order[k] == SP_BRENDAN ? 2 : 3;
        ob->x = s->x - 32; ob->y = s->y - 32 + (order[k] == B.trainer ? B.shrink_y : 0);
        ob->blend = s->blend;
        if (sc != 256) ppu_obj_scale(ob, sc, sc);
    }
    B.p.bld = BLD_ALPHA; B.p.t1 = L_OBJ; B.p.t2 = L_BG1;
    B.p.eva = B.sf_eva; B.p.evb = 16 - B.sf_eva;
}

/* ---- public -------------------------------------------------------------------------------------------- */
void birch_start(Game *g)
{
    Ppu *p = &B.p;
    uint32_t o;
    birch_end();
    memset(&B, 0, sizeof B);
    B.g = g;
    ppu_reset(p);
    if ((o = sym("gBirchIntroShadowGfx")) != 0) ppu_bg_tiles(p, 1, rom(), o, 1);
    if ((o = sym("gUnknown_081E7834")) != 0) ppu_bg_map(p, 1, rom(), o, 1, 0);
    if ((o = sym("gUnknown_081E764C")) != 0) ppu_pal(p, 0, rom(), o, 32);
    shadow_pal(8);
    p->bg[1].on = 1; p->bg[1].prio = 3;
    load_sprites();
    B.sf_eva = 16;
    ppu_blend_pals(p, 0xFFFFFFFFu, 16, 0);
    ppu_fade(p, 0xFFFFFFFFu, 0, 16, 0, 0);
    g->save.gender = 0;
    game_set_music(g, MUS_ROUTE122);
    B.task = t1;
}

int birch_update(Game *g, unsigned pressed, unsigned held)
{
    if (!B.g) return 0;
    (void)g;
    B.pressed = pressed;
    B.g->pressed = pressed; B.g->held = held;
    if (B.msg_on) game_msg_update(B.g);
    B.task();
    if (B.task == t_done) return 0;
    fades_step();
    if (B.s[SP_AZURILL].on && B.az_t < 16) B.az_t++;
    if (B.task == t31 || B.task == t32 || B.task == t33) {
        if (B.shrink_t < 48) { B.shrink_t++; B.s[B.trainer].scale = 256 - 2 * B.shrink_t; }
        B.shrink_y = B.shrink_t * 3 / 4;
    }
    B.p.bg[1].hofs = B.bghofs;
    ppu_step(&B.p);
    B.frame++;
    return 1;
}

void birch_render(Game *g, uint32_t *fb, int w, int h, int stride)
{
    int y, x0 = (w - PPU_W) / 2, y0 = (h - PPU_H) / 2, s;
    for (y = 0; y < h; y++) { int x; for (x = 0; x < w; x++) fb[(size_t)y * stride + x] = 0xFF000000u; }
    if (!B.g) return;
    s = fb_stride; fb_stride = stride;
    if (B.naming) naming_render(g, fb + (size_t)y0 * stride + x0);
    else {
        build_objs();
        ppu_render(&B.p, fb + (size_t)y0 * stride + x0, stride);
        if (B.msg_on) draw_msg(fb + (size_t)y0 * stride + x0);
        draw_menu(fb + (size_t)y0 * stride + x0);
    }
    fb_stride = s;
}

void birch_end(void)
{
    if (!B.g) return;
    game_msg_close(B.g);
    ppu_free(&B.p);
    memset(&B, 0, sizeof B);
}

int birch_menu(void) { return B.menu; }
