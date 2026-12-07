/* Title screen as in the original: a light sweep over the box-art Pokémon, grey reveal with flashes, border and
 * copyright sliding in, then the logo with flames (LeafGreen: leaves and streaks), the shine across the logo and a
 * blinking PRESS START.
 * After 2700 frames without input the intro starts again. Own implementation on ppu.c / scene.c. */
#include "title.h"
#include "scene.h"
#include "symmap.h"
#include "world.h"
#include <stdlib.h>
#include <string.h>

enum { T_INIT, T_FLASH, T_FADEIN, T_RUN, T_RESTART, T_CRY, T_OUT };
enum { SH_FLAME, SH_BLANKFLAME, SH_BLANK, SH_SLASH, SH_COUNT };
enum { P_FLAME, P_SLASH };                         /* sprite palette slots */

typedef struct { int on, coef, target, delta, delay, timer; uint32_t mask; uint16_t col; } Gradual;

typedef struct {
    Game *g;
    Scene sc;
    int scene, state, d2, timer_frames, blank_made;
    uint8_t *sheet[SH_COUNT]; size_t sheet_len[SH_COUNT];
    uint16_t bgpal[16], monpal[16];
    Gradual gr;
    int slide_on, sl_state, sl_d1, sl_d2, sl_d3;
    int blink_on, bk_t, bk_on, bk_end, bk_signal;
    int flames_on, fl_state, fl_timer, fl_delay, fl_off; uint32_t fl_seed;
    SceneSpr *slash;
    int bgx[4];
    int result;
} Title;

static Title T;

static uint32_t sym(const char *n)
{
    uint32_t o = 0;
    return symmap_lookup(T.g->world->sym, n, &o) ? 0 : o;
}
static void pal(int index, const char *n, int count) { uint32_t o = sym(n); if (o) ppu_pal(&T.sc.ppu, index, T.g->world->rom, o, count); }
static void bg_load(int bg, const char *tiles, const char *map)
{
    Ppu *p = &T.sc.ppu;
    uint32_t t = sym(tiles), m = sym(map);
    if (t) ppu_bg_tiles(p, bg, T.g->world->rom, t, 1);
    memset(p->bg[bg].map, 0, sizeof p->bg[bg].map);
    if (m) ppu_bg_map(p, bg, T.g->world->rom, m, 1, 0);
}
static void read_pal(const char *n, uint16_t *out)
{
    uint32_t o = sym(n);
    const Rom *r = T.g->world->rom;
    int i;
    for (i = 0; i < 16; i++) out[i] = o && o + i * 2 + 1 < r->size ? (uint16_t)((r->data[o + i * 2] | r->data[o + i * 2 + 1] << 8) & 0x7FFF) : 0;
}

#define PAL_BG   0x0000FFFFu
#define RGB(r, g, b) ((uint16_t)((r) | (g) << 5 | (b) << 10))

/* ---- BlendPalettesGradually ------------------------------------------------------------------------- */
static void gradual(uint32_t mask, int delay, int coef, int target, uint16_t col)
{
    Gradual *g = &T.gr;
    g->on = 1; g->coef = coef; g->target = target; g->mask = mask; g->col = col; g->timer = 0;
    if (delay >= 0) { g->delay = delay; g->delta = 1; } else { g->delay = 0; g->delta = -delay + 1; }
    if (target < coef) g->delta = -g->delta;
}
static void gradual_step(void)
{
    Gradual *g = &T.gr;
    if (!g->on) return;
    if (++g->timer > g->delay) {
        g->timer = 0;
        ppu_blend_pals(&T.sc.ppu, g->mask, g->coef, g->col);
        if (g->coef == g->target) { g->on = 0; return; }
        g->coef += g->delta;
        if ((g->delta >= 0 && g->coef >= g->target) || (g->delta < 0 && g->coef <= g->target)) g->coef = g->target;
    }
}

/* ---- the light sweep (scanline brightness on BG1) --------------------------------------------------------- */
static void sweep(int y)
{
    Ppu *p = &T.sc.ppu;
    int i;
    if (y >= 0 && y < PPU_H) p->line_evy[y] = 16;
    for (i = 0; i < 16; i++) {
        if (y + i >= 0 && y + i < PPU_H) p->line_evy[y + i] = (uint8_t)(15 - i);
        if (y - i >= 0 && y - i < PPU_H) p->line_evy[y - i] = (uint8_t)(15 - i);
    }
    for (i = y + 16; i < PPU_H; i++) if (i >= 0) p->line_evy[i] = 0;
    for (i = y - 16; i >= 0; i--) if (i < PPU_H) p->line_evy[i] = 0;
}

/* ---- sprites ---------------------------------------------------------------------------------------------- */
static const SceneFrame a_flame[] = { {0, 3}, {4, 6}, {8, 6}, {12, 6}, {16, 6}, {20, 6}, {24, 6}, {28, 6}, {32, 6}, {36, 6}, {ANIM_END, 0} };
static const SceneFrame *const anims_flame[] = { a_flame };
static const uint8_t flame_x[] = { 4, 16, 26, 32, 48, 200, 216, 224, 232, 60, 76, 92, 108, 128, 144, 0 };

static void cb_flame(Scene *s, SceneSpr *sp)
{
    (void)s;
    sp->d[0] -= sp->d[1];
    sp->x = sp->d[0] >> 4;
    if (sp->x < -8) { scene_kill(sp); return; }
    sp->d[2] += sp->d[3];
    sp->y = sp->d[2] >> 4;
    if (sp->y < 16 || sp->y > 200 || sp->anim_ended) { scene_kill(sp); return; }
}
static void flame(int x, int y, int xs, int ys, int real)
{
    SceneSpr *sp = scene_spr(&T.sc, T.sheet[real ? SH_FLAME : SH_BLANKFLAME], 16, 16, x, y, 0, P_FLAME, 3);
    if (!sp) return;
    sp->anims = anims_flame; scene_anim(sp, 0);
    sp->d[0] = x * 16; sp->d[1] = xs; sp->d[2] = y * 16; sp->d[3] = ys;
    sp->fn = cb_flame;
}
/* LeafGreen: leaves fly in from the right, four streaks cycle through fixed heights */
static const SceneFrame a_leaf[] = { {0, 8}, {4, 8}, {8, 8}, {12, 8}, {16, 8}, {20, 8}, {24, 8}, {28, 8}, {32, 8}, {36, 8}, {40, 8}, {ANIM_JUMP, 0} };
static const SceneFrame *const anims_leaf[] = { a_leaf };
static const int16_t streak_y[] = { 40, 80, 110, 60, 90, 70, 100, 50 };
static int leafgreen(void) { return T.g->world->rom->profile && T.g->world->rom->profile->game == GAME_LEAFGREEN; }

static void cb_leaf(Scene *s, SceneSpr *sp)
{
    (void)s;
    sp->d[0] -= sp->d[1];
    sp->x = sp->d[0] >> 4;
    if (sp->x < -8) { scene_kill(sp); return; }
    sp->d[2] += sp->d[3];
    sp->y = sp->d[2] >> 4;
    if (sp->y < 16 || sp->y > 200) scene_kill(sp);
}
static void cb_streak(Scene *s, SceneSpr *sp)
{
    (void)s;
    sp->x -= 7;
    if (sp->x < -16) {
        sp->x = PPU_W + 16;
        if (++sp->d[7] >= (int)(sizeof streak_y / sizeof streak_y[0])) sp->d[7] = 0;
        sp->y = streak_y[sp->d[7]];
    }
}
static unsigned trand(void);
static void leaves_step(void)
{
    int i, r, xs, ys, y;
    SceneSpr *sp;
    if (T.fl_state == 0) {
        for (i = 0; i < 4; i++)
            if ((sp = scene_spr(&T.sc, T.sheet[SH_BLANKFLAME], 32, 16, PPU_W + 16 + 40 * i, streak_y[i], 0xFF, P_FLAME, 3))) {
                sp->d[7] = i; sp->fn = cb_streak;
            }
        T.fl_seed = 30840; T.fl_state = 1;
        return;
    }
    if (++T.fl_timer < T.fl_delay) return;
    T.fl_timer = 0;
    T.fl_delay = (int)(trand() % 6) + 6;
    r = (int)(trand() % 30);
    xs = r < 6 ? 16 : r < 12 ? 24 : 48;
    ys = (int)(trand() % 4) - 2;
    y = (int)(trand() % 88) + 32;
    if ((sp = scene_spr(&T.sc, T.sheet[SH_FLAME], 16, 16, PPU_W, y, 0, P_FLAME, 3))) {
        sp->anims = anims_leaf; scene_anim(sp, 0);
        sp->d[0] = PPU_W * 16; sp->d[1] = xs; sp->d[2] = y * 16; sp->d[3] = ys;
        sp->fn = cb_leaf;
    }
}
static unsigned trand(void) { T.fl_seed = 1103515245u * T.fl_seed + 24691u; return T.fl_seed >> 16; }
static void flames_step(void)
{
    int x, y, xs, ys, i;
    if (!T.flames_on) return;
    if (leafgreen()) { leaves_step(); return; }
    if (T.fl_state == 0) { T.fl_seed = 30840; T.fl_state = 1; return; }
    if (++T.fl_timer < T.fl_delay) return;
    T.fl_timer = 0;
    trand();
    T.fl_delay = 18;
    xs = (int)(trand() % 4) - 2;
    ys = (int)(trand() % 8) - 16;
    y = (int)(trand() % 3) + 116;
    x = (int)(trand() % PPU_W);
    flame(x, y, xs, ys, (trand() % 16) < 8 ? 0 : 1);
    for (i = 0; i < 15; i++) {
        flame(T.fl_off + flame_x[i], y, xs, ys, 1);
        xs = (int)(trand() % 4) - 2;
        ys = (int)(trand() % 8) - 16;
    }
    if (++T.fl_off > 3) T.fl_off = 0;
}

static void cb_slash(Scene *s, SceneSpr *sp)
{
    (void)s;
    switch (sp->d[0]) {
    case 0:
        if (sp->d[2]) { sp->invisible = 1; sp->d[0] = 2; }
        if (--sp->d[1] == 0) { sp->invisible = 0; sp->d[0] = 1; }
        break;
    case 1:
        sp->x += 9;
        if (sp->x == 67) sp->y -= 7;
        if (sp->x == 148) sp->y += 7;
        if (sp->x > PPU_W + 32) {
            sp->invisible = 1;
            if (sp->d[2]) sp->d[0] = 2;
            else { sp->x = -32; sp->d[1] = 540; sp->d[0] = 0; }
        }
        break;
    }
}
static int slash_active(void) { return T.slash && T.slash->d[0] != 2; }
static void slash_off(void) { if (T.slash) T.slash->d[2] = 1; }

static void blank_sprite(void)
{
    SceneSpr *sp = scene_spr(&T.sc, T.sheet[SH_BLANK], 32, 64, 24, 144, 0, P_SLASH, 0);
    (void)sp;
    T.blank_made = 1;
}

/* ---- tasks ------------------------------------------------------------------------------------------------- */
static void slide_step(void)
{
    Ppu *p = &T.sc.ppu;
    if (!T.slide_on) return;
    switch (T.sl_state) {
    case 0:
        p->win_on[0] = 1; p->winin[0] = L_ALL; p->winout = L_BG0 | L_BG1 | L_BG2 | L_OBJ | L_FX;
        p->win_t[0] = 0; p->win_b[0] = PPU_H; p->win_l[0] = 0; p->win_r[0] = 0;
        ppu_blend_pals(p, 1u << 14, 0, PPU_BLACK);
        T.sl_state++;
        break;
    case 1:
        T.sl_d1 += 24 << 4; T.sl_d2 = T.sl_d1 >> 4;
        if (T.sl_d2 >= PPU_W) { T.sl_d2 = PPU_W; T.sl_state++; }
        p->win_r[0] = T.sl_d2;
        break;
    case 2: if (++T.sl_d3 >= 10) { T.sl_d3 = 0; T.sl_state++; } break;
    case 3:
        p->winout = L_BG0 | L_BG1 | L_BG3 | L_OBJ | L_FX;
        p->win_l[0] = PPU_W; p->win_r[0] = PPU_W;
        T.bgx[2] = -0xF000;
        ppu_blend_pals(p, 1u << 15, 0, PPU_BLACK);
        T.sl_d1 = 10 * 24 << 4;
        T.sl_state++;
        break;
    case 4:
        T.sl_d1 -= 24 << 4; T.sl_d2 = T.sl_d1 >> 4;
        if (T.sl_d2 <= 0) { T.sl_d2 = 0; T.sl_state++; }
        T.bgx[2] = -T.sl_d2 * 256;
        p->win_l[0] = T.sl_d2; p->win_r[0] = PPU_W;
        break;
    case 5: p->win_on[0] = 0; T.slide_on = 0; break;
    }
}

static void blink_step(void)
{
    Ppu *p = &T.sc.ppu;
    int i, period;
    if (!T.blink_on) return;
    if (T.bk_signal && p->fade_active) T.bk_end = 1;
    if (T.bk_end && !p->fade_active) { T.blink_on = 0; return; }
    period = T.bk_on ? 30 : 60;
    if (++T.bk_t >= period) {
        T.bk_t = 0; T.bk_on ^= 1;
        for (i = 0; i < 5; i++) ppu_set_col(p, 15 * 16 + 1 + i, T.bk_on ? T.bgpal[6] : T.bgpal[1 + i]);
        if (T.bk_end) ppu_blend_pals(p, 1u << 15, p->fade_cur, p->fade_col);
    }
}

static void load_main_pals(void)
{
    Ppu *p = &T.sc.ppu;
    T.slide_on = 0; T.gr.on = 0; p->fade_active = 0;
    pal(0, "gGraphics_TitleScreen_GameTitleLogoPals", 13 * 16);
    pal(13 * 16, "gGraphics_TitleScreen_BoxArtMonPals", 16);
    pal(15 * 16, "gGraphics_TitleScreen_BackgroundPals", 16);
    pal(14 * 16, "gGraphics_TitleScreen_BackgroundPals", 16);
    memset(T.bgx, 0, sizeof T.bgx);
    p->win_on[0] = p->win_on[1] = 0; p->objwin_on = 0;
    p->bg[0].on = p->bg[1].on = p->bg[2].on = p->bg[3].on = 1;
}

static void set_scene(int s) { T.scene = s; T.state = 0; }

static void run_regs(void)
{
    Ppu *p = &T.sc.ppu;
    p->objwin_on = 1;
    p->winout = L_BG0 | L_BG1 | L_BG2 | L_BG3 | L_OBJ;
    p->winobj = L_ALL;
    p->bld = BLD_LIGHT; p->t1 = L_BG0; p->t2 = 0; p->evy = 13;
}

static void step(unsigned pressed, unsigned held)
{
    Ppu *p = &T.sc.ppu;
    (void)held;
    if ((pressed & (BTN_A | BTN_B | BTN_START)) && T.scene != T_RUN && T.scene != T_RESTART && T.scene != T_CRY && T.scene != T_OUT) {
        p->line_evy_on = 0; p->bld = BLD_NONE; p->evy = 0;
        load_main_pals();
        if (T.blank_made) pal(256 + P_SLASH * 16, "gTitleScreen_Slash_Pal", 16);
        else blank_sprite();
        set_scene(T_RUN);
    }
    switch (T.scene) {
    case T_INIT:
        p->bg[0].on = 0; p->bg[1].on = p->bg[2].on = p->bg[3].on = 1;
        memset(p->line_evy, 0, sizeof p->line_evy);
        p->line_evy_on = 1;
        set_scene(T_FLASH);
        break;
    case T_FLASH:
        switch (T.state) {
        case 0: p->bld = BLD_LIGHT; p->t1 = L_BG1; p->evy = 0; T.d2 = 128; sweep(T.d2); T.state++; break;
        case 1: T.d2 -= 4; sweep(T.d2); if (T.d2 < 0) { p->line_evy_on = 0; T.state++; } break;
        case 2: p->bld = BLD_NONE; p->evy = 0; set_scene(T_FADEIN); break;
        }
        break;
    case T_FADEIN:
        switch (T.state) {
        case 0: T.d2 = 0; T.state++; break;
        case 1:
            if (++T.d2 > 10) { ppu_gray(p, 13 * 16, 16); ppu_fade(p, 1u << 13, 9, 16, 0, PPU_BLACK); T.state++; }
            break;
        case 2: if (!ppu_fading(p)) { T.d2 = 0; T.state++; } break;
        case 3:
            if (++T.d2 > 36) {
                T.slide_on = 1; T.sl_state = T.sl_d1 = T.sl_d2 = T.sl_d3 = 0;
                gradual(1u << 13, -4, 1, 16, RGB(30, 30, 31));
                T.d2 = 0; T.state++;
            }
            break;
        case 4: if (!T.gr.on) { gradual(1u << 13, -4, 15, 0, RGB(30, 30, 31)); T.state++; } break;
        case 5: if (++T.d2 > 20) { T.d2 = 0; gradual(1u << 13, -4, 1, 16, RGB(30, 30, 31)); T.state++; } break;
        case 6: if (!T.gr.on) { gradual(1u << 13, -4, 15, 0, RGB(30, 30, 31)); T.state++; } break;
        case 7: if (++T.d2 > 20) { T.d2 = 0; gradual(1u << 13, -3, 0, 16, RGB(30, 30, 31)); T.state++; } break;
        case 8:
            if (!T.gr.on) {
                uint32_t mask = (PAL_BG & ~(1u << 13) & ~(1u << 14) & ~(1u << 15)) | (0x10000u << P_SLASH);
                blank_sprite();
                ppu_blend_pals(p, mask, 16, RGB(30, 30, 31));
                ppu_fade(p, mask, 1, 16, 0, RGB(30, 30, 31));
                p->bg[0].on = 1;
                ppu_pal_raw(p, 13 * 16, T.monpal, 16);
                ppu_blend_pals(p, 1u << 13, 16, RGB(30, 30, 31));
                gradual(1u << 13, 1, 15, 0, RGB(30, 30, 31));
                T.state++;
            }
            break;
        case 9: if (!T.gr.on && !ppu_fading(p)) set_scene(T_RUN); break;
        }
        break;
    case T_RUN:
        if (T.state == 0) {
            T.blink_on = 1; T.bk_t = T.bk_on = T.bk_end = T.bk_signal = 0;
            T.flames_on = 1; T.fl_state = 0; T.fl_timer = 0; T.fl_delay = 0; T.fl_off = 0;
            run_regs();
            T.slash = scene_spr(&T.sc, T.sheet[SH_SLASH], 64, 64, -32, 27, 1, P_SLASH, 0);
            if (T.slash) { T.slash->fn = cb_slash; T.slash->d[1] = 540; T.slash->win = 1; }
            T.state++;
        }
        if (pressed & (BTN_A | BTN_START)) set_scene(T_CRY);
        else if (T.timer_frames >= 2700) set_scene(T_RESTART);
        break;
    case T_RESTART:
        switch (T.state) {
        case 0: slash_off(); T.state++; break;
        case 1:
            if (!ppu_fading(p) && !slash_active()) {
                game_set_music(T.g, 0);
                ppu_fade(p, 0xFFFFFFFFu, 3, 0, 16, PPU_BLACK);
                T.bk_signal = 1;
                T.state++;
            }
            break;
        case 2: if (!ppu_fading(p)) { T.d2 = 0; T.state++; } break;
        case 3: if (++T.d2 >= 20) { T.result = 2; set_scene(T_OUT); } break;
        }
        break;
    case T_CRY:
        switch (T.state) {
        case 0:
            if (!ppu_fading(p)) {
                T.g->cry = T.g->world->rom->profile && T.g->world->rom->profile->game == GAME_LEAFGREEN ? 3 : 6;
                slash_off(); T.d2 = 0; T.state++;
            }
            break;
        case 1:
            if (T.d2 < 90) T.d2++;
            else if (!slash_active()) {
                ppu_fade(p, 0x0FFFFFFFu, 0, 0, 16, PPU_WHITE);
                T.bk_signal = 1;
                game_set_music(T.g, 0);
                T.state++;
            }
            break;
        case 2: if (!ppu_fading(p)) { T.result = 1; set_scene(T_OUT); } break;
        }
        break;
    }
}

/* ---- public ---------------------------------------------------------------------------------------------- */
void title_start(Game *g)
{
    static const char *sheets[SH_COUNT] = { "sFlames_Gfx", "sBlankFlames_Gfx", "gTitleScreen_BlankSprite_Tiles", "sSlash_Gfx" };
    static const char *lg_sheets[SH_COUNT] = { "sLeaves_Gfx", "sStreak_Gfx", "gTitleScreen_BlankSprite_Tiles", "sSlash_Gfx" };
    Ppu *p;
    int i;
    title_end();
    memset(&T, 0, sizeof T);
    T.g = g;
    scene_init(&T.sc, g->world->rom, 0);
    p = &T.sc.ppu;
    for (i = 0; i < SH_COUNT; i++) T.sheet[i] = ppu_lz(g->world->rom, sym((leafgreen() ? lg_sheets : sheets)[i]), &T.sheet_len[i]);
    read_pal("gGraphics_TitleScreen_BackgroundPals", T.bgpal);
    read_pal("gGraphics_TitleScreen_BoxArtMonPals", T.monpal);
    p->bg[0].bpp8 = 1; p->bg[0].prio = 0;
    p->bg[1].prio = 1; p->bg[2].prio = 2; p->bg[3].prio = 3;
    pal(0, "gGraphics_TitleScreen_GameTitleLogoPals", 13 * 16);
    bg_load(0, "gGraphics_TitleScreen_GameTitleLogoTiles", "gGraphics_TitleScreen_GameTitleLogoMap");
    pal(13 * 16, "gGraphics_TitleScreen_BoxArtMonPals", 16);
    bg_load(1, "gGraphics_TitleScreen_BoxArtMonTiles", "gGraphics_TitleScreen_BoxArtMonMap");
    pal(15 * 16, "gGraphics_TitleScreen_BackgroundPals", 16);
    bg_load(2, "gGraphics_TitleScreen_CopyrightPressStartTiles", "gGraphics_TitleScreen_CopyrightPressStartMap");
    pal(14 * 16, "gGraphics_TitleScreen_BackgroundPals", 16);
    bg_load(3, "sBorderBgTiles", "sBorderBgMap");
    pal(256 + P_FLAME * 16, leafgreen() ? "sLeaves_Pal" : "sFlames_Pal", 16);
    pal(256 + P_SLASH * 16, "gTitleScreen_Slash_Pal", 16);
    p->winout = L_ALL;
    ppu_blend_pals(p, PAL_BG, 16, PPU_BLACK);
    game_set_music(g, 278);                                /* MUS_TITLE */
    set_scene(T_INIT);
}

void title_end(void)
{
    int i;
    for (i = 0; i < SH_COUNT; i++) { free(T.sheet[i]); T.sheet[i] = NULL; }
    if (T.g) scene_free(&T.sc);
    T.g = NULL;
}

int title_update(Game *g, unsigned pressed, unsigned held)
{
    int i;
    (void)g;
    if (!T.g) return 1;
    if (T.scene == T_OUT) return T.result;
    T.timer_frames++;
    step(pressed, held);
    if (T.scene == T_OUT) return T.result;
    gradual_step();
    slide_step();
    blink_step();
    flames_step();
    scene_update(&T.sc);
    ppu_step(&T.sc.ppu);
    for (i = 0; i < 4; i++) T.sc.ppu.bg[i].hofs = T.bgx[i] >> 8;
    return 0;
}

void title_render(Game *g, uint32_t *fb, int w, int h, int stride)
{
    int y, x0 = (w - PPU_W) / 2, y0 = (h - PPU_H) / 2;
    uint32_t edge;
    (void)g;
    if (!T.g) return;
    scene_build(&T.sc);
    edge = 0xFF000000u;
    for (y = 0; y < h; y++) { int x; for (x = 0; x < w; x++) fb[(size_t)y * stride + x] = edge; }
    ppu_render(&T.sc.ppu, fb + (size_t)y0 * stride + x0, stride);
}
