/* Boot sequence: copyright screen, Game Freak logo with shooting star, and the fight scene (Nidorino vs.
 * Gengar), as in the original. Graphics come from the ROM; timing and motion follow the original scenes.
 * Own implementation on top of ppu.c / scene.c. */
#include "intro.h"
#include "scene.h"
#include "symmap.h"
#include "world.h"
#include <stdlib.h>
#include <string.h>

enum { S_COPYRIGHT, S_GF_OPEN, S_GF_STAR, S_GF_NAME, S_GF_LOGO, S_SCENE1, S_SCENE2, S_SCENE3_IN, S_SCENE3_FIGHT,
       S_EXIT, S_DONE };
enum { SH_STAR, SH_SPARK_S, SH_SPARK_B, SH_GF_LOGO, SH_PRESENTS, SH_NIDO3, SH_GENGAR2, SH_NIDO2, SH_GRASS3,
       SH_GENGAR3, SH_SWIPE, SH_DUST, SH_COUNT };
static const char *sheet_sym[SH_COUNT] = { "sStar_Gfx", "sSparklesSmall_Gfx", "sSparklesBig_Gfx", "sGameFreakLogo_Gfx",
    "sPresents_Gfx", "sScene3_Nidorino_Gfx", "sScene2_Gengar_Gfx", "sScene2_Nidorino_Gfx", "sScene3_Grass_Gfx",
    "sScene3_GengarStatic_Gfx", "sScene3_Swipe_Gfx", "sScene3_RecoilDust_Gfx" };

/* sprite palettes: Game Freak scene and fight scene */
enum { PS_STAR, PS_SPARKLES, PS_GF };
enum { PF_GENGAR, PF_NIDORINO, PF_GRASS, PF_SWIPE, PF_DUST };

typedef struct {
    Game *g;
    Scene sc;
    int stage, state, timer;
    uint8_t *sheet[SH_COUNT]; size_t sheet_len[SH_COUNT];
    uint8_t *gf_text, *gf_logo; size_t gf_text_len, gf_logo_len;
    uint8_t win[18 * 9 * 32];                     /* the Game Freak text window (4bpp tiles) */
    int bgx[4], bgy[4];                           /* 8.8 scroll positions */
    /* tasks of the original, as flags and counters */
    int blend_on, bl_a, bl_b, bl_aend, bl_bend, bl_da, bl_db, bl_steps, bl_which;
    int sm_on, sm_idx, sm_loops, sm_timer;        /* small name sparkles */
    int bg_on, bg_timer, bg_idx, bg_n;            /* big name sparkles */
    int grass_on, grass_t, grass_f, grass_exit, grass_scroll;
    int zoom_on, zoom_t, zoom_f;
    int forest_on, mons_on;
    int bounce_on, bounce_paused, bounce_t, bounce_s;
    int enter_on, enter_speed, enter_moves;
    int scroll_on, scroll_slow;
    int atk_on, atk_state, atk_timer, atk_sin, atk_base, atk_frame, atk_my, atk_mx, atk_landed;
    int ymod;
    SceneSpr *nido, *gengar[4], *logo;
    uint32_t rng;
} Intro;

static Intro I;
static int de(void) { return ui_de(I.g); }

static uint32_t sym(const char *n)
{
    uint32_t o = 0;
    return symmap_lookup(I.g->world->sym, n, de() || I.g->world->rom->hack, &o) ? 0 : o;
}
static const Rom *rom(void) { return I.g->world->rom; }
static void pal(int index, const char *n, int count) { uint32_t o = sym(n); if (o) ppu_pal(&I.sc.ppu, index, rom(), o, count); }
static void bg_load(int bg, const char *tiles, const char *map)
{
    Ppu *p = &I.sc.ppu;
    uint32_t t = sym(tiles), m = sym(map);
    if (t) ppu_bg_tiles(p, bg, rom(), t, 1);
    memset(p->bg[bg].map, 0, sizeof p->bg[bg].map);
    if (m) ppu_bg_map(p, bg, rom(), m, 1, 0);
}
static void bg_set(int bg, int on, int prio, int size)
{
    PpuBg *b = &I.sc.ppu.bg[bg];
    b->on = on; b->prio = prio; b->size = size; b->hofs = b->vofs = 0;
    I.bgx[bg] = I.bgy[bg] = 0;
}
static void reset_bg_pos(void) { int i; for (i = 0; i < 4; i++) I.bgx[i] = I.bgy[i] = 0; }

#define ALL_BUT_0 0xFFFFFFFEu
#define ALL       0xFFFFFFFFu

/* ---- blend task (StartBlendTask) ------------------------------------------------------------------- */
static void blend_start(int a0, int b0, int a1, int b1, int steps)
{
    I.blend_on = 1; I.bl_a = a0 << 8; I.bl_b = b0 << 8; I.bl_aend = a1; I.bl_bend = b1;
    I.bl_da = (a1 - a0) * 256 / steps; I.bl_db = (b1 - b0) * 256 / steps; I.bl_steps = steps; I.bl_which = 0;
    I.sc.ppu.eva = a0; I.sc.ppu.evb = b0;
}
static void blend_step(void)
{
    if (!I.blend_on) return;
    if (I.bl_steps) {
        if (!I.bl_which) { I.bl_a += I.bl_da; I.bl_which = 1; }
        else {
            if (--I.bl_steps) I.bl_b += I.bl_db;
            else { I.bl_a = I.bl_aend << 8; I.bl_b = I.bl_bend << 8; }
            I.bl_which = 0;
        }
        I.sc.ppu.eva = I.bl_a >> 8; I.sc.ppu.evb = I.bl_b >> 8;
    } else I.blend_on = 0;
}

/* ---- Game Freak scene ------------------------------------------------------------------------------- */
static const SceneFrame a_spark_loop[] = { {0, 4}, {1, 4}, {2, 4}, {3, 4}, {ANIM_JUMP, 0} };
static const SceneFrame a_spark_once[] = { {0, 4}, {1, 4}, {2, 4}, {3, 4}, {ANIM_END, 0} };
static const SceneFrame *const anims_spark_s[] = { a_spark_loop, a_spark_once };
static const SceneFrame a_spark_big[] = { {0, 8}, {16, 8}, {32, 8}, {48, 8}, {ANIM_END, 0} };
static const SceneFrame *const anims_spark_b[] = { a_spark_big };
static const int name_xy[9][2] = { {72, 80}, {136, 74}, {168, 80}, {120, 80}, {104, 86}, {88, 74}, {184, 74}, {56, 86}, {152, 86} };

static void cb_spark_star(Scene *s, SceneSpr *sp)
{
    (void)s;
    sp->d[0] += sp->d[2]; sp->d[1] += sp->d[3];
    sp->d[5] += ++sp->d[4];
    sp->d[7]++;
    sp->x = (uint16_t)sp->d[0] >> 5; sp->y = sp->d[1] >> 5;
    if (sp->d[7] > 90) {
        sp->invisible = !sp->invisible;
        if (sp->d[7] > 120) { scene_kill(sp); return; }
    }
    if (sp->y + sp->y2 < 0 || sp->y + sp->y2 > PPU_H) scene_kill(sp);
}

static void star_sparkle(int x, int y, unsigned rnd)
{
    int xm = (int)(rnd & 7) + 2, ym = I.ymod;
    SceneSpr *sp;
    if (++I.ymod > 3) I.ymod = -3;
    x += xm; y += ym;
    if (x <= 0 || x >= PPU_W) return;
    sp = scene_spr(&I.sc, I.sheet[SH_SPARK_S], 8, 8, x, y, 1, PS_SPARKLES, 2);
    if (!sp) return;
    sp->anims = anims_spark_s; scene_anim(sp, 0);
    sp->fn = cb_spark_star;
    sp->d[0] = x << 5; sp->d[1] = y << 5; sp->d[2] = xm; sp->d[3] = ym;
}

static void cb_star(Scene *s, SceneSpr *sp)
{
    sp->d[0] -= 96; sp->d[1] += 16; sp->d[4] += 48;
    sp->x = sp->d[0] >> 4; sp->y = sp->d[1] >> 4;
    sp->y2 = scene_sin(s, (sp->d[4] >> 4) + 64) >> 5;
    sp->d[5]++;
    if (sp->d[5] % 8) {
        I.rng = 1103515245u * I.rng + 24691u;
        star_sparkle(sp->x, sp->y + sp->y2, I.rng >> 16);
    }
    if (sp->x < -8) scene_kill(sp);
}

static void cb_spark_name(Scene *s, SceneSpr *sp)
{
    (void)s;
    if (sp->d[2]) {
        sp->d[2]--; sp->d[1]++;
        sp->y = sp->d[1] >> 4;
        if (sp->y > 86) { sp->y = 74; sp->d[1] = 74 << 4; }
        if (sp->anim_ended) {
            if (sp->d[0] == 0) { sp->x += 26; if (sp->x > 188) { sp->x = 376 - sp->x; sp->d[0] = 1; } }
            else { sp->x -= 26; if (sp->x < 52) { sp->x = 104 - sp->x; sp->d[0] = 0; } }
            scene_anim(sp, 1);
        }
    } else {
        if (sp->d[3]) { scene_kill(sp); return; }
        if (sp->anim_ended) scene_anim(sp, 0);
        sp->d[1] += 4;
        sp->y = sp->d[1] >> 4;
        if (++sp->d[4] > 50) scene_kill(sp);
    }
}
static void cb_spark_big(Scene *s, SceneSpr *sp) { (void)s; if (sp->anim_ended) scene_kill(sp); }

static void sparkle_tasks(void)
{
    if (I.sm_on && ++I.sm_timer > 6) {
        SceneSpr *sp;
        I.sm_timer = 0;
        sp = scene_spr(&I.sc, I.sheet[SH_SPARK_S], 8, 8, name_xy[I.sm_idx][0], name_xy[I.sm_idx][1], 2, PS_SPARKLES, 2);
        if (sp) {
            sp->anims = anims_spark_s; scene_anim(sp, 1); sp->fn = cb_spark_name;
            sp->d[1] = name_xy[I.sm_idx][1] << 4; sp->d[2] = 120; sp->d[3] = I.sm_loops < 0 ? 1 : I.sm_loops;
        }
        if (++I.sm_idx >= 9) { if (++I.sm_loops > 1) I.sm_on = 0; else I.sm_idx = 0; }
    }
    if (I.bg_on) {
        if (I.bg_timer == 0) {
            int i = I.bg_idx;
            SceneSpr *sp;
            I.bg_idx += 4;
            if (I.bg_idx >= 9) I.bg_idx -= 9;
            sp = scene_spr(&I.sc, I.sheet[SH_SPARK_B], 32, 32, name_xy[i][0], name_xy[i][1], 3, PS_SPARKLES, 2);
            if (sp) { sp->anims = anims_spark_b; scene_anim(sp, 0); sp->fn = cb_spark_big; }
            if (++I.bg_n >= 9) I.bg_on = 0;
        }
        if (++I.bg_timer > 9) I.bg_timer = 0;
    }
}

/* blits a 4bpp tiled bitmap (w x h pixels) into the text window, skipping colour 0 */
static void win_blit(const uint8_t *src, size_t srclen, int dx, int dy, int w, int h)
{
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            size_t so = (size_t)((y >> 3) * (w >> 3) + (x >> 3)) * 32 + (y & 7) * 4 + ((x & 7) >> 1);
            int v, X = dx + x, Y = dy + y;
            size_t d;
            if (so >= srclen) continue;
            v = (src[so] >> ((x & 1) * 4)) & 15;
            if (!v || X < 0 || Y < 0 || X >= 18 * 8 || Y >= 9 * 8) continue;
            d = (size_t)((Y >> 3) * 18 + (X >> 3)) * 32 + (Y & 7) * 4 + ((X & 7) >> 1);
            I.win[d] = (uint8_t)((I.win[d] & ((X & 1) ? 0x0F : 0xF0)) | v << ((X & 1) * 4));
        }
}
static void win_upload(void)
{
    uint8_t t[(1 + 18 * 9) * 32];
    memset(t, 0, 32);
    memcpy(t + 32, I.win, sizeof I.win);
    ppu_bg_tiles_raw(&I.sc.ppu, 2, t, sizeof t);
}

static void gf_setup(void)
{
    Ppu *p = &I.sc.ppu;
    int x, y;
    ppu_reset(p);
    p->winout = L_ALL;
    pal(0, "sGameFreakBg_Pal", 16);
    bg_load(3, "sGameFreakBg_Gfx", "sGameFreakBg_Map");
    pal(13 * 16, "sGameFreakLogo_Pal", 16);
    bg_set(3, 0, 3, 0); bg_set(2, 0, 2, 0);
    memset(I.win, 0, sizeof I.win);
    win_blit(I.gf_text, I.gf_text_len, 0, 40, 144, 16);
    win_upload();
    memset(p->bg[2].map, 0, sizeof p->bg[2].map);
    for (y = 0; y < 9; y++) for (x = 0; x < 18; x++) ppu_put_map(p, 2, 6 + x, 4 + y, (uint16_t)((1 + y * 18 + x) | 13 << 12));
    ppu_blend_pals(p, ALL, 16, PPU_BLACK);
}

/* ---- fight scene sprites ------------------------------------------------------------------------------ */
static const SceneFrame a_n_normal[] = { {0, 1}, {ANIM_END, 0} }, a_n_cry[] = { {64, 1}, {ANIM_END, 0} },
    a_n_crouch[] = { {128, 1}, {ANIM_END, 0} }, a_n_hop[] = { {192, 1}, {ANIM_END, 0} }, a_n_attack[] = { {256, 1}, {ANIM_END, 0} };
static const SceneFrame *const anims_nido[] = { a_n_normal, a_n_cry, a_n_crouch, a_n_hop, a_n_attack };
enum { N_NORMAL, N_CRY, N_CROUCH, N_HOP, N_ATTACK };
static const SceneFrame a_g0[] = { {0, 0}, {ANIM_END, 0} }, a_g1[] = { {64, 0}, {ANIM_END, 0} },
    a_g2[] = { {96, 0}, {ANIM_END, 0} }, a_g3[] = { {160, 0}, {ANIM_END, 0} };
static const SceneFrame *const anims_gengar[] = { a_g0, a_g1, a_g2, a_g3 };
static const SceneFrame a_swipe_top[] = { {0, 8}, {32, 4}, {ANIM_END, 0} }, a_swipe_bot[] = { {64, 8}, {72, 4}, {ANIM_END, 0} };
static const SceneFrame *const anims_swipe[] = { a_swipe_top, a_swipe_bot };
static const SceneFrame a_dust[] = { {0, 10}, {4, 10}, {8, 10}, {12, 8}, {ANIM_END, 0} };
static const SceneFrame *const anims_dust[] = { a_dust };

static int nido_jump_mult, nido_jump_div, nido_delay, nido_return;

static void cb_idle(Scene *s, SceneSpr *sp) { (void)s; (void)sp; }

static void cb_nido_enter(Scene *s, SceneSpr *sp)
{
    (void)s;
    if (++sp->d[4] >= 40 && sp->d[1] > 1) sp->d[1]--;
    sp->d[0] += sp->d[1];
    sp->x = sp->d[0] >> 4;
    if (sp->x >= sp->d[3]) { sp->x = sp->d[3]; sp->fn = NULL; }
}

static void cb_nido_cry(Scene *s, SceneSpr *sp)
{
    (void)s;
    switch (sp->d[0]) {
    case 0: if (++sp->d[1] > 8) { scene_anim(sp, N_CRY); sp->y2 = 0; sp->d[0]++; } break;
    case 1: I.g->cry = 33; sp->d[1] = 0; sp->d[0]++; break;          /* SPECIES_NIDORINO */
    case 2:
        if (++sp->d[2] > 1) { sp->d[2] = 0; sp->y2 = sp->y2 == 0; }
        if (++sp->d[1] > 48) { scene_anim(sp, N_NORMAL); sp->y2 = 0; sp->fn = NULL; }
        break;
    }
}

static void cb_nido_hop(Scene *s, SceneSpr *sp)
{
    switch (sp->d[0]) {
    case 0: if (++sp->d[6] > 4) { scene_anim(sp, N_HOP); sp->d[6] = 0; sp->d[0]++; } break;
    case 1:
        if (--sp->d[1]) {
            sp->d[2] += sp->d[3]; sp->d[4] += sp->d[5];
            sp->x2 = sp->d[2] >> 4;
            sp->y2 = -(scene_sin(s, sp->d[4] >> 4) >> sp->d[7]);
        } else {
            sp->x2 = (int16_t)((uint16_t)sp->d[2] >> 4); sp->y2 = 0;
            scene_anim(sp, N_CROUCH);
            if (sp->d[7] == 5) sp->fn = NULL;
            else { sp->d[6] = 0; sp->d[0]++; }
        }
        break;
    case 2: if (++sp->d[6] > 4) { scene_anim(sp, N_NORMAL); sp->fn = NULL; } break;
    }
}
static void nido_hop(SceneSpr *sp, int time, int tx, int shift)
{
    memset(sp->d, 0, sizeof sp->d);
    sp->d[1] = time; sp->d[2] = sp->x2 * 16; sp->d[3] = (tx * 16) / time; sp->d[5] = 0x800 / time; sp->d[7] = shift;
    scene_anim(sp, N_CROUCH);
    sp->fn = cb_nido_hop;
}

static void cb_dust(Scene *s, SceneSpr *sp)
{
    (void)s;
    if (sp->d[0] == 0) { sp->d[1] = sp->x * 16; sp->d[2] = sp->y * 16; sp->d[0]++; }
    sp->d[1] -= sp->d[3]; sp->d[2] += sp->d[4];
    sp->x = sp->d[1] >> 4; sp->y = sp->d[2] >> 4;
    if (sp->anim_ended) { scene_kill(sp); return; }
    if (++sp->d[7] > 1) { sp->d[7] = 0; sp->invisible ^= 1; }
}
static void dust(int x, int y, int16_t seed)
{
    int i;
    for (i = 0; i < 2; i++) {
        SceneSpr *sp = scene_spr(&I.sc, I.sheet[SH_DUST], 16, 16, x - 22, y + 24, 10, PF_DUST, 1);
        if (sp) {
            sp->anims = anims_dust; scene_anim(sp, 0); sp->fn = cb_dust;
            sp->d[3] = seed % 13 + 8; sp->d[4] = seed % 3; sp->d[7] = i;
        }
        seed = (int16_t)((unsigned)seed * 1103515245u);
    }
}

static void cb_nido_recoil(Scene *s, SceneSpr *sp)
{
    switch (sp->d[0]) {
    case 0: if (++sp->d[1] > 4) { scene_anim(sp, N_HOP); sp->d[0]++; } break;
    case 1:
        sp->d[2] += sp->d[7]; sp->d[3] += 8;
        sp->x2 = sp->d[2] >> 4;
        sp->y2 = -((scene_sin(s, sp->d[3]) * nido_jump_mult) >> nido_jump_div);
        if (++sp->d[5] > nido_delay) { sp->d[5] = 0; sp->d[7]--; }
        if (++sp->d[4] > 15) { scene_anim(sp, N_CROUCH); sp->d[1] = 0; sp->d[6] = 0x4757; sp->d[7] = 28; sp->d[0]++; }
        break;
    case 2:
        sp->d[2] += sp->d[7];
        sp->x2 = sp->d[2] >> 4;
        if (++sp->d[1] > 6) { dust(sp->x + sp->x2, sp->y + sp->y2, (int16_t)sp->d[6]); sp->d[6] = (int16_t)((unsigned)sp->d[6] * 1103515245u); }
        if (sp->d[1] > 12) { scene_anim(sp, N_NORMAL); sp->d[1] = 0; sp->d[0]++; }
        break;
    case 3: if (++sp->d[1] > 16) nido_hop(sp, nido_return, -sp->x2, 4); break;
    }
}

static void cb_nido_attack(Scene *s, SceneSpr *sp)
{
    switch (sp->d[0]) {
    case 0:
        if (++sp->d[1] & 1) { if (++sp->d[2] & 1) sp->x2++; else sp->x2--; }
        if (sp->d[1] > 17) { sp->d[1] = 0; sp->d[0]++; }
        break;
    case 1: if (++sp->d[1] >= nido_delay) { scene_anim(sp, N_ATTACK); sp->d[1] = 0; sp->d[2] = 0; sp->d[0]++; } break;
    case 2:
        sp->d[1] += sp->d[7];
        sp->x2 = -(sp->d[1] >> 4);
        sp->y2 = -((scene_sin(s, sp->d[1] >> 4) * nido_jump_mult) >> nido_jump_div);
        if (sp->d[7] > 12) sp->d[7]--;
        if ((sp->d[1] >> 4) > 63) sp->fn = NULL;
        break;
    }
}

static void cb_grass(Scene *s, SceneSpr *sp)
{
    (void)s;
    switch (sp->d[0]) {
    case 0: sp->d[1] = sp->x << 5; sp->d[2] = 160; sp->d[0]++; /* fallthrough */
    case 1: sp->d[1] -= sp->d[2]; sp->x = sp->d[1] >> 5; if (sp->x <= 52) { I.scroll_slow = 1; sp->d[0]++; } break;
    case 2: sp->d[1] -= 32; sp->x = sp->d[1] >> 5; if (sp->x <= -32) scene_kill(sp); break;
    }
}

static void cb_swipe(Scene *s, SceneSpr *sp) { (void)s; sp->invisible ^= 1; if (sp->anim_ended) scene_kill(sp); }

static void gengar_frame(int frame, int xs, int ys, int xbase)
{
    I.bgy[0] = (frame << 15) + 0x1F000;
    I.bgx[0] = xbase - xs * 256;
    I.bgy[0] -= ys * 256;
}

static void fight_tasks(void)
{
    if (I.bounce_on && !I.bounce_paused && ++I.bounce_t >= 30) {
        I.bounce_t = 0; I.bounce_s ^= 1;
        I.bgy[0] = (I.bounce_s << 15) + 0x1F000;
    }
    if (I.enter_on) {
        if (++I.enter_moves >= 40 && I.enter_speed > 16) I.enter_speed -= 16;
        I.bgx[0] += I.enter_speed;
        if (I.bgx[0] >= 0x8000) I.sc.ppu.win_on[0] = 0;
        if (I.bgx[0] >= 0xEF00) { I.bgx[0] = 0xEF00; I.enter_on = 0; }
    }
    if (I.scroll_on) I.bgx[1] -= I.scroll_slow ? 0x20 : 0x400;
    if (I.atk_on) {
        int done = 0;
        switch (I.atk_state) {
        case 0: I.atk_frame = 2; I.atk_timer = 0; I.atk_my = 6; I.atk_mx = 32; I.atk_state++; break;
        case 1: I.atk_sin -= 2; if (++I.atk_timer > 15) { I.atk_timer = 0; I.atk_state++; } break;
        case 2:
            if (++I.atk_timer == 14) I.atk_landed = 1;
            if (I.atk_timer > 15) { I.atk_timer = 0; I.atk_state++; }
            break;
        case 3:
            I.atk_sin += 8;
            if (++I.atk_timer == 4) {
                SceneSpr *a = scene_spr(&I.sc, I.sheet[SH_SWIPE], 32, 64, 132, 78, 6, PF_SWIPE, 1);
                SceneSpr *b = scene_spr(&I.sc, I.sheet[SH_SWIPE], 32, 16, 132, 118, 6, PF_SWIPE, 1);
                if (a) { a->anims = anims_swipe; scene_anim(a, 0); a->fn = cb_swipe; }
                if (b) { b->anims = anims_swipe; scene_anim(b, 1); b->fn = cb_swipe; }
                I.atk_my = 32; I.atk_mx = 48; I.atk_frame = 3;
            }
            if (I.atk_timer > 7) { I.atk_timer = 0; I.atk_state++; }
            break;
        case 4:
            I.atk_sin -= 8;
            if (++I.atk_timer > 3) { I.atk_frame = 0; I.atk_sin = 64; I.atk_timer = 0; I.atk_state++; }
            break;
        case 5: I.atk_on = 0; done = 1; break;
        }
        if (!done) {
            int xs = -((scene_sin(&I.sc, I.atk_sin + 64) * I.atk_mx) >> 8);
            int ys = I.atk_my - ((scene_sin(&I.sc, I.atk_sin) * I.atk_my) >> 8);
            gengar_frame(I.atk_frame, xs, ys, I.atk_base);
        }
    }
}

static void scene1_tasks(void)
{
    if (I.grass_on) {
        if (++I.grass_t > 5) { I.grass_t = 0; if (++I.grass_f >= 3) I.grass_f = 0; I.bgy[0] = I.grass_f << 15; }
        if (I.grass_exit) { I.grass_scroll += 0x120; I.bgy[0] -= I.grass_scroll; }
    }
    if (I.zoom_on && ++I.zoom_t > 3) { I.zoom_t = 0; if (I.zoom_f < 2) I.zoom_f++; I.bgy[1] = I.zoom_f << 15; }
    if (I.forest_on) { I.bgx[3] -= 0xE0; I.bgx[0] += 0x110; }
    if (I.mons_on) { I.bgy[2] += 0x20; I.bgy[1] -= 0x24; }
}

static void load_fight_palettes(void)
{
    Ppu *p = &I.sc.ppu;
    pal(256 + PF_GENGAR * 16, "sGengar_Pal", 16);
    pal(256 + PF_NIDORINO * 16, "sNidorino_Pal", 16);
    pal(256 + PF_GRASS * 16, "sScene3_Grass_Pal", 16);
    pal(256 + PF_SWIPE * 16, "sScene3_Swipe_Pal", 16);
    pal(256 + PF_DUST * 16, "sScene3_RecoilDust_Pal", 16);
    (void)p;
}

static void set_stage(int st) { I.stage = st; I.state = 0; I.timer = 0; }

/* ---- the stages ---------------------------------------------------------------------------------------------- */
static void stage_step(unsigned pressed)
{
    Ppu *p = &I.sc.ppu;
    if (I.stage >= S_GF_OPEN && I.stage < S_EXIT && (pressed & (BTN_A | BTN_START | BTN_SELECT))) set_stage(S_EXIT);
    switch (I.stage) {
    case S_COPYRIGHT:
        if (I.state == 0) {
            ppu_reset(p);
            pal(0, "sCopyright_Pal", 16);
            bg_load(0, "sCopyright_Gfx", "sCopyright_Map");
            bg_set(0, 1, 0, 0);
            ppu_fade(p, ALL, 0, 16, 0, PPU_WHITE);
        }
        if (I.state == 140) ppu_fade(p, ALL, 0, 0, 16, PPU_BLACK);
        if (I.state > 140 && !ppu_fading(p)) { set_stage(S_GF_OPEN); return; }
        I.state++;
        break;
    case S_GF_OPEN:
        switch (I.state) {
        case 0:
            gf_setup();
            p->win_on[1] = 1; p->winin[1] = L_ALL; p->winout = 0;
            p->win_l[1] = 0; p->win_r[1] = PPU_W; p->win_t[1] = p->win_b[1] = 0;
            I.timer = 0; I.state++;
            break;
        case 1: p->bg[3].on = 1; ppu_blend_pals(p, ALL, 0, PPU_BLACK); I.state++; break;
        case 2:
            I.timer += 8;
            if (I.timer >= 48) I.timer = 48;
            p->win_t[1] = PPU_H / 2 - I.timer; p->win_b[1] = PPU_H / 2 + I.timer;
            if (I.timer == 48) set_stage(S_GF_STAR);
            break;
        }
        break;
    case S_GF_STAR:
        switch (I.state) {
        case 0: {
            SceneSpr *st;
            game_play_se(I.g, 321);                       /* MUS_GAME_FREAK */
            pal(256 + PS_STAR * 16, "sStar_Pal", 16);
            pal(256 + PS_SPARKLES * 16, "sSparkles_Pal", 16);
            pal(256 + PS_GF * 16, "sGameFreakLogo_Pal", 16);
            I.rng = 354128453u;
            st = scene_spr(&I.sc, I.sheet[SH_STAR], 16, 16, 248, 55, 0, PS_STAR, 2);
            if (st) { st->fn = cb_star; st->d[0] = 248 << 4; st->d[1] = 55 << 4; }
            I.timer = 0; I.state++;
            break;
        }
        case 1: if (++I.timer == 30) { I.sm_on = 1; I.sm_idx = I.sm_loops = I.sm_timer = 0; I.timer = 0; I.state++; } break;
        case 2: if (++I.timer == 90) set_stage(S_GF_NAME); break;
        }
        break;
    case S_GF_NAME:
        switch (I.state) {
        case 0: I.bg_on = 1; I.bg_timer = I.bg_idx = I.bg_n = 0; I.timer = 0; I.state++; break;
        case 1: if (++I.timer >= 40) I.state++; break;
        case 2: p->bld = BLD_ALPHA; p->t1 = L_BG2; p->t2 = L_ALL; blend_start(0, 16, 16, 0, 48); I.state++; break;
        case 3: p->bg[2].on = 1; I.state++; break;
        case 4: if (!I.blend_on) { p->bld = BLD_NONE; p->t1 = 0; I.timer = 0; I.state++; } break;
        case 5: if (++I.timer > 50) set_stage(S_GF_LOGO); break;
        }
        break;
    case S_GF_LOGO:
        switch (I.state) {
        case 0: p->bld = BLD_ALPHA; p->t1 = L_OBJ; p->t2 = L_ALL; blend_start(0, 16, 16, 0, 16); I.state++; break;
        case 1: I.logo = scene_spr(&I.sc, I.sheet[SH_GF_LOGO], 32, 64, 120, 70, 4, PS_GF, 3); I.state++; break;
        case 2:
            if (!I.blend_on) {
                win_blit(I.gf_logo, I.gf_logo_len, 0x38, 0x06, 0x20, 0x40);
                win_blit(I.gf_text, I.gf_text_len, 0, 0x28, 0x90, 0x10);
                win_upload();
                I.state++;
            }
            break;
        case 3: {
            int i;
            scene_kill(I.logo); I.logo = NULL;
            for (i = 0; i < 2 && I.sheet[SH_PRESENTS]; i++) {
                SceneSpr *sp = scene_spr(&I.sc, I.sheet[SH_PRESENTS], 32, 8, 104 + 32 * i, 108, 5, PS_GF, 3);
                if (sp) sp->tile = i * 4;
            }
            I.timer = 0; I.state++;
            break;
        }
        case 4: if (++I.timer > 90) { p->t1 |= L_BG2; blend_start(16, 0, 0, 16, 20); I.state++; } break;
        case 5: if (!I.blend_on) { p->bg[2].on = 0; I.state++; } break;
        case 6: scene_kill_all(&I.sc); I.timer = 0; I.state++; break;
        case 7: if (++I.timer > 20) { p->bld = BLD_NONE; p->t1 = 0; set_stage(S_SCENE1); } break;
        }
        break;
    case S_SCENE1:
        switch (I.state) {
        case 0:
            pal(1 * 16, "sScene1_Grass_Pal", 16);
            pal(2 * 16, "sScene1_Bg_Pal", 16);
            ppu_blend_pals(p, 1 << 1 | 1 << 2, 16, PPU_WHITE);
            bg_set(0, 0, 0, 2); bg_set(1, 1, 0, 2); p->bg[2].on = p->bg[3].on = 0;
            bg_load(1, "sScene1_Bg_Gfx", "sScene1_Bg_Map");
            load_fight_palettes();
            I.state++;
            break;
        case 1:
            bg_load(0, "sScene1_Grass_Gfx", "sScene1_Grass_Map");
            reset_bg_pos(); I.state++;
            break;
        case 2:
            p->bg[0].on = 1;
            I.grass_on = 1; I.grass_t = I.grass_f = I.grass_exit = I.grass_scroll = 0;
            ppu_fade(p, 1 << 1 | 1 << 2, -2, 16, 0, PPU_WHITE);
            I.state++;
            break;
        case 3: if (!ppu_fading(p)) { game_set_music(I.g, 277); I.timer = 0; I.state++; } break;   /* MUS_INTRO_FIGHT */
        case 4:
            if (++I.timer == 20) { I.zoom_on = 1; I.zoom_t = I.zoom_f = 0; I.grass_exit = 1; }
            if (I.timer >= 30) {
                ppu_blend_pals(p, ALL_BUT_0, 16, PPU_WHITE);
                I.grass_on = I.zoom_on = 0;
                set_stage(S_SCENE2);
            }
            break;
        }
        break;
    case S_SCENE2:
        switch (I.state) {
        case 0:
            bg_set(3, 1, 3, 2); bg_set(0, 0, 0, 0); bg_set(2, 0, 2, 0); bg_set(1, 0, 1, 0);
            bg_load(3, "sScene2_Bg_Gfx", "sScene2_Bg_Map");
            I.state++;
            break;
        case 1:
            pal(1 * 16, "sScene2_Bg_Pal", 48);
            pal(5 * 16, "sGengar_Pal", 16);
            pal(6 * 16, "sScene2_NidorinoClose_Pal", 16);
            bg_load(0, "sScene2_Plants_Gfx", "sScene2_Plants_Map");
            bg_load(1, "sScene2_NidorinoClose_Gfx", "sScene2_NidorinoClose_Map");
            bg_load(2, "sScene2_GengarClose_Gfx", "sScene2_GengarClose_Map");
            reset_bg_pos();
            p->bg[0].on = 1; p->bg[1].on = 0; p->bg[2].on = 0;
            I.bgy[2] = 0x1CE00; I.bgy[1] = 0x2800;
            I.forest_on = 1;
            {
                SceneSpr *n = scene_spr(&I.sc, I.sheet[SH_NIDO2], 64, 64, 168, 80, 11, PF_NIDORINO, 1);
                SceneSpr *g = scene_spr(&I.sc, I.sheet[SH_GENGAR2], 64, 64, 72, 80, 12, PF_GENGAR, 1);
                (void)n; (void)g;
            }
            ppu_blend_pals(p, ALL_BUT_0, 16, PPU_WHITE);
            I.state++;
            break;
        case 2: ppu_fade(p, ALL_BUT_0, -2, 16, 0, PPU_WHITE); I.state++; break;
        case 3: if (!ppu_fading(p)) { I.timer = 0; I.state++; } break;
        case 4:
            if (++I.timer >= 60) {
                I.timer = 0; I.forest_on = 0;
                scene_kill_all(&I.sc);
                I.mons_on = 1;
                I.bgy[3] = 0x10000;
                p->bg[0].on = 0; p->bg[3].on = 1; p->bg[1].on = 1; p->bg[2].on = 1;
                I.state++;
            }
            break;
        case 5: I.timer = 0; I.state++; break;
        case 6: if (++I.timer >= 60) { I.mons_on = 0; set_stage(S_SCENE3_IN); } break;
        }
        break;
    case S_SCENE3_IN:
        switch (I.state) {
        case 0:
            pal(1 * 16, "sScene3_Bg_Pal", 32);
            pal(5 * 16, "sGengar_Pal", 16);
            ppu_blend_pals(p, ALL_BUT_0, 16, PPU_WHITE);
            bg_set(1, 1, 1, 0); bg_set(0, 0, 0, 2); p->bg[2].on = p->bg[3].on = 0;
            bg_load(1, "sScene3_Bg_Gfx", "sScene3_Bg_Map");
            reset_bg_pos();
            p->win_on[0] = 1; p->winin[0] = L_BG1 | L_OBJ;
            p->win_l[0] = 0; p->win_r[0] = PPU_W / 2; p->win_t[0] = 32; p->win_b[0] = PPU_H - 32;
            I.state++;
            break;
        case 1:
            bg_load(0, "sScene3_GengarAnim_Gfx", "sScene3_GengarAnim_Map");
            I.bgx[0] = 0x1800; I.bgy[0] = 0x1F000;
            I.state++;
            break;
        case 2:
            ppu_blend_pals(p, ALL_BUT_0, 0, PPU_WHITE);
            p->bg[0].on = 1;
            I.bounce_on = 1; I.bounce_paused = 0; I.bounce_t = I.bounce_s = 0;
            I.nido = scene_spr(&I.sc, I.sheet[SH_NIDO3], 64, 64, 0, 100, 9, PF_NIDORINO, 1);
            if (I.nido) {
                I.nido->anims = anims_nido; scene_anim(I.nido, N_NORMAL);
                I.nido->affine = 1; I.nido->dbl = 1;
                I.nido->d[0] = 0; I.nido->d[1] = (180 << 4) / 52; I.nido->d[3] = 180; I.nido->d[4] = 0;
                I.nido->fn = cb_nido_enter;
            }
            I.enter_on = 1; I.enter_speed = 0x400; I.enter_moves = 0;
            I.scroll_on = 1; I.scroll_slow = 0;
            I.timer = 0; I.state++;
            break;
        case 3:
            if (++I.timer == 16) {
                SceneSpr *gr = scene_spr(&I.sc, I.sheet[SH_GRASS3], 64, 32, 296, 112, 7, PF_GRASS, 0);
                if (gr) gr->fn = cb_grass;
            }
            if (I.nido && I.nido->fn != cb_nido_enter && !I.enter_on) set_stage(S_SCENE3_FIGHT);
            break;
        }
        break;
    case S_SCENE3_FIGHT: {
        SceneSpr *n = I.nido;
        int busy = n && n->fn && n->fn != cb_idle;
        if (!n) { set_stage(S_EXIT); break; }
        switch (I.state) {
        case 0: I.timer = 0; I.state++; break;
        case 1:
            if (++I.timer > 30) {
                scene_anim(n, N_CROUCH); n->d[0] = n->d[1] = n->d[2] = 0; n->y2 = 3; n->fn = cb_nido_cry;
                I.state++;
            }
            break;
        case 2: if (!busy) { I.timer = 0; I.state++; } break;
        case 3:
            if (++I.timer > 30) {
                I.bounce_paused = 1;
                I.atk_landed = 0; I.atk_on = 1; I.atk_state = 0; I.atk_sin = 64; I.atk_base = I.bgx[0];
                I.timer = 0; I.state++;
            }
            break;
        case 4:
            if (I.atk_landed) {
                nido_return = 16; nido_jump_mult = 3; nido_jump_div = 5; nido_delay = 0;
                scene_anim(n, N_CROUCH);
                memset(n->d, 0, sizeof n->d); n->d[7] = 40; n->fn = cb_nido_recoil;
                I.state++;
            }
            break;
        case 5: if (!busy) { I.bounce_paused = 0; I.timer = 0; I.state++; } break;
        case 6: if (++I.timer > 16) { nido_hop(n, 8, 12, 5); I.state++; } break;
        case 7: if (!busy) { nido_hop(n, 8, 12, 5); I.state++; } break;
        case 8: if (!busy) { I.timer = 0; I.state++; } break;
        case 9:
            if (++I.timer > 20) {
                memset(n->d, 0, sizeof n->d);
                n->x += n->x2; n->x2 = 0;
                nido_delay = 40; nido_jump_mult = 3; nido_jump_div = 4;
                n->d[7] = 36; scene_anim(n, N_CROUCH); n->fn = cb_nido_attack;
                I.timer = 0; I.state++;
            }
            break;
        case 10:
            if (!I.bounce_s) {
                int i;
                I.bounce_paused = 1;
                for (i = 0; i < 4; i++) {
                    int w = (i & 1) ? 32 : 64;
                    SceneSpr *g = scene_spr(&I.sc, I.sheet[SH_GENGAR3], w, 64, (i & 1) * 48 + 49, (i / 2) * 64 + 72, 8, PF_GENGAR, 1);
                    I.gengar[i] = g;
                    if (g) { g->anims = anims_gengar; scene_anim(g, i); g->affine = 1; g->dbl = 1; }
                }
                I.state++;
            }
            break;
        case 11: p->bg[0].on = 0; I.timer = 0; I.state++; break;
        case 12:
            if (++I.timer == 48) ppu_fade(p, 1 << 1 | 1 << 2, 2, 0, 16, PPU_WHITE);
            if (I.timer > 120) {
                static const int anchor[4][2] = { {63, 63}, {0, 63}, {63, 0}, {0, 0} };
                int i;
                n->x += n->x2; n->y += n->y2; n->x2 = n->y2 = 0;
                n->ax = 0; n->ay = 42; n->anchored = 1; n->fn = cb_idle; scene_zoom(n, 32, 8);
                for (i = 0; i < 4; i++) if (I.gengar[i]) {
                    SceneSpr *g = I.gengar[i];
                    g->ax = anchor[i][0]; g->ay = anchor[i][1]; g->anchored = 1; g->fn = cb_idle; scene_zoom(g, 32, 8);
                }
                I.state++; I.timer = 0;
            }
            break;
        case 13:
            if (++I.timer > 8) {
                int i;
                for (i = 16; i < 48; i++) p->pal[i] = PPU_WHITE;
                ppu_fade(p, ALL_BUT_0, -2, 0, 16, PPU_BLACK);
                I.state++;
            }
            break;
        case 14: if (!ppu_fading(p)) { I.timer = 0; I.state++; } break;
        case 15: if (++I.timer > 60) set_stage(S_EXIT); break;
        }
        break;
    }
    case S_EXIT:
        memset(p->pal, 0, sizeof p->pal); memset(p->shown, 0, sizeof p->shown);
        p->fade_active = 0;
        scene_kill_all(&I.sc);
        set_stage(S_DONE);
        break;
    }
}

/* ---- public ---------------------------------------------------------------------------------------------- */
void intro_start(Game *g)
{
    int i;
    intro_end();
    memset(&I, 0, sizeof I);
    I.g = g;
    scene_init(&I.sc, g->world->rom, sym("gSineTable"));
    for (i = 0; i < SH_COUNT; i++) I.sheet[i] = ppu_lz(g->world->rom, sym(sheet_sym[i]), &I.sheet_len[i]);
    I.gf_text = ppu_lz(g->world->rom, sym("sGameFreakText_Gfx"), &I.gf_text_len);
    I.gf_logo = ppu_lz(g->world->rom, sym("sGameFreakLogo_Gfx"), &I.gf_logo_len);
    I.ymod = 0;
    set_stage(S_COPYRIGHT);
}

void intro_end(void)
{
    int i;
    for (i = 0; i < SH_COUNT; i++) { free(I.sheet[i]); I.sheet[i] = NULL; }
    free(I.gf_text); free(I.gf_logo); I.gf_text = I.gf_logo = NULL;
    if (I.g) scene_free(&I.sc);
    I.g = NULL;
}

int intro_update(Game *g, unsigned pressed)
{
    int i;
    if (!I.g) return 0;
    (void)g;
    stage_step(pressed);
    if (I.stage == S_DONE) return 0;
    sparkle_tasks();
    scene1_tasks();
    fight_tasks();
    blend_step();
    scene_update(&I.sc);
    ppu_step(&I.sc.ppu);
    for (i = 0; i < 4; i++) { I.sc.ppu.bg[i].hofs = I.bgx[i] >> 8; I.sc.ppu.bg[i].vofs = I.bgy[i] >> 8; }
    return 1;
}

void intro_render(Game *g, uint32_t *fb, int w, int h, int stride)
{
    int y, x0 = (w - PPU_W) / 2, y0 = (h - PPU_H) / 2;
    (void)g;
    for (y = 0; y < h; y++) { int x; for (x = 0; x < w; x++) fb[(size_t)y * stride + x] = 0xFF000000u; }
    if (!I.g) return;
    scene_build(&I.sc);
    ppu_render(&I.sc.ppu, fb + (size_t)y0 * stride + x0, stride);
}
