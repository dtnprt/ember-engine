/* New game scene as in the original: controls guide (3 pages), Pikachu introduction (3 pages) and
 * Prof. Oak's speech with Nidoran♀, gender choice, naming of player and rival and the exit. Graphics,
 * texts and name suggestions come from the ROM; layout, timing and blending follow the original scene.
 * Own implementation on top of ppu.c / scene.c. */
#include "oak.h"
#include "scene.h"
#include "symmap.h"
#include "world.h"
#include "text.h"
#include "view.h"
#include "frconst.h"
#include <stdlib.h>
#include <string.h>

#define OBJ_ALL 0xFFFF0000u
#define ALL     0xFFFFFFFFu
enum { OP_PIKA, OP_PLAT, OP_MON };                 /* sprite palettes */
enum { PIC_NONE, PIC_PLAYER, PIC_RIVAL, PIC_OAK };
enum { M_NONE, M_GENDER, M_NAMES, M_YESNO, M_FIGURE };

typedef void (*Task)(void);
typedef struct { int on, tx, ty, tw, th, x, y, fg, sh, ls, line; const uint8_t *str; } TWin;

typedef struct {
    Game *g;
    Scene sc;
    Task task;
    int state, timer, page, delta, blend_t, named, confirm_pending, spr_timer;
    unsigned pressed, held;
    /* BG0: windows drawn into a 4bpp canvas, converted to tiles every frame */
    uint8_t cv[PPU_H * PPU_W], cvpal[20 * 30];
    int top_on; const uint8_t *top_l, *top_r;
    TWin win[3];
    int arrow_on, arrow_x, arrow_y;
    int msg_on;
    int menu, cursor;
    /* sprites */
    uint8_t *pika_sheet[3], *plat_sheet, *mon_sheet;
    SceneSpr *pika[3], *plat[3], *mon;
    int mon_mode, mon_t;
    /* trainer picture on BG2 */
    int picx, pic_state;
    /* picture cross-fade (CreateFadeInTask / CreateFadeOutTask) */
    int ft_on, ft_dir, ft_a, ft_b, ft_timer, ft_delay;
    /* exit */
    int ex_timer, ex_scale, ex_wait;
    int pf_on, pf_started;                        /* platform/background fade */
    int wt_on, wt_t, wt_u, wt_s, wt_c;            /* player picture to white */
    int naming, frame;
    uint8_t names[5][16];                         /* name menu: NEW NAME + 4 suggestions */
} Oak;

static Oak O;

/* ---- ROM access --------------------------------------------------------------------------------------- */
static const Rom *rom(void) { return O.g->world->assets; }
static uint32_t sym(const char *n)
{
    return world_asset(O.g->world, n);
}
static uint32_t rd32(uint32_t o) { const Rom *r = rom(); return o + 4 <= r->size ? (uint32_t)(r->data[o] | r->data[o + 1] << 8 | r->data[o + 2] << 16 | (uint32_t)r->data[o + 3] << 24) : 0; }
static uint32_t ptr(uint32_t o) { uint32_t p = rd32(o); return (p >> 24) == 8 && (p & 0x1FFFFFF) < rom()->size ? p & 0x1FFFFFF : 0; }
static uint16_t rd16(uint32_t o) { const Rom *r = rom(); return o + 2 <= r->size ? (uint16_t)(r->data[o] | r->data[o + 1] << 8) : 0; }
static const uint8_t *text_at(uint32_t o)
{
    static const uint8_t empty[1] = { 0xFF };
    const Rom *r = rom();
    if (!o || o >= r->size) return empty;
    if (o + 1 < r->size && r->data[o] == 0xFF && r->data[o + 1] != 0xFF) o++;   /* map hit the previous text's end */
    return r->data + o;
}
static const uint8_t *text(const char *n) { return text_at(sym(n)); }
static uint16_t twin_col(int pal, int c) { uint32_t o = sym("gTextWindowPalettes"); return o ? rd16(o + pal * 32 + c * 2) : 0; }
static uint8_t *lz(uint32_t off, size_t *len) { return off ? ppu_lz(rom(), off, len) : NULL; }

/* ---- canvas (BG0) ------------------------------------------------------------------------------------- */
static void cv_fill(int tx, int ty, int tw, int th, int v, int pal)
{
    int x, y;
    for (y = ty * 8; y < (ty + th) * 8 && y < PPU_H; y++)
        for (x = tx * 8; x < (tx + tw) * 8 && x < PPU_W; x++) O.cv[y * PPU_W + x] = (uint8_t)v;
    for (y = ty; y < ty + th && y < 20; y++) for (x = tx; x < tx + tw && x < 30; x++) O.cvpal[y * 30 + x] = (uint8_t)pal;
}
static int glyph(int x, int y, uint8_t c, int fg, int sh)
{
    const TextRes *t = &O.g->text;
    const uint8_t *m = text_glyph_mask(t, c);
    int w = text_glyph_width(t, c), row, col;
    if (c == 0) return w;
    for (row = 0; row < GLYPH_H; row++)
        for (col = 0; col < GLYPH_W; col++) {
            uint8_t v = m[row * GLYPH_W + col];
            int px = x + col, py = y + row;
            if (v && px >= 0 && px < PPU_W && py >= 0 && py < PPU_H) O.cv[py * PPU_W + px] = (uint8_t)(v == 1 ? fg : sh);
        }
    return w;
}
static const uint8_t ext_len[] = { 1, 2, 2, 2, 4, 2, 2, 1, 2, 1, 1, 3, 2, 2, 2, 1, 3, 2, 2, 2, 2, 1, 1, 1, 1 };
static const uint8_t *placeholder(uint8_t id)
{
    if (id == 1) return O.g->save.player_name;
    if (id == 6) return O.g->save.rival_name;
    return NULL;
}
/* keypad icon (F8 xx): sKeypadIcons {tile offset, width, height} into the 128 px wide gKeypadIconTiles */
static int keypad_icon(int x, int y, int id, int draw)
{
    uint32_t tab = sym("sKeypadIcons"), gfx = sym("gKeypadIconTiles");
    int off, w, h, px, py;
    if (!tab || !gfx || id > 12) return 0;
    off = rd16(tab + id * 4); w = rom()->data[tab + id * 4 + 2]; h = rom()->data[tab + id * 4 + 3];
    for (py = 0; draw && py < h; py++)
        for (px = 0; px < w; px++) {
            int sx = (off % 16) * 8 + px, sy = (off / 16) * 8 + py, t = (sy / 8) * 16 + sx / 8, v;
            uint32_t b = gfx + (uint32_t)t * 32 + (sy % 8) * 4 + (sx % 8) / 2;
            if (b >= rom()->size) continue;
            v = (rom()->data[b] >> ((sx & 1) * 4)) & 15;
            if (v && x + px >= 0 && x + px < PPU_W && y + py >= 0 && y + py < PPU_H) O.cv[(y + py) * PPU_W + x + px] = (uint8_t)v;
        }
    return w;
}
/* draws a game string; returns the width of the last line */
static int cv_text(int x, int y, const uint8_t *s, int fg, int sh, int ls, int line)
{
    int x0 = x, n = 0;
    while (*s != 0xFF && n++ < 1000) {
        uint8_t c = *s++;
        if (c == 0xFE || c == 0xFB || c == 0xFA) { x = x0; y += 14 + line; }
        else if (c == 0xFC) { s += *s < sizeof ext_len ? ext_len[*s] : 1; }
        else if (c == 0xF8) x += keypad_icon(x, y, *s++, 1) + ls;
        else if (c == 0xFD) {
            const uint8_t *p = placeholder(*s++);
            while (p && *p != 0xFF) x += glyph(x, y, *p++, fg, sh) + ls;
        } else x += glyph(x, y, c, fg, sh) + ls;
    }
    return x - x0;
}
static int str_width(const uint8_t *s)
{
    int w = 0, n = 0;
    while (*s != 0xFF && *s != 0xFE && n++ < 200) {
        if (*s == 0xF8) { w += keypad_icon(0, 0, s[1], 0); s += 2; }
        else if (*s == 0xFC) { s++; s += *s < sizeof ext_len ? ext_len[*s] : 1; }
        else w += text_glyph_width(&O.g->text, *s++);
    }
    return w;
}
/* window frame of the user's frame type (DrawStdFrameWithCustomTileAndPalette, palette 14) */
static void frame_tile(int tx, int ty, int t)
{
    uint32_t fr = sym("gUserFrames"), tiles = fr ? ptr(fr) : 0;
    int x, y;
    if (!tiles || tx < 0 || ty < 0 || tx >= 30 || ty >= 20) return;
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            int v = (rom()->data[tiles + t * 32 + y * 4 + x / 2] >> ((x & 1) * 4)) & 15;
            O.cv[(ty * 8 + y) * PPU_W + tx * 8 + x] = (uint8_t)v;
        }
    O.cvpal[ty * 30 + tx] = 14;
}
static void cv_frame(int tl, int tt, int tw, int th)
{
    int i;
    cv_fill(tl, tt, tw, th, 1, 15);
    frame_tile(tl - 1, tt - 1, 0); frame_tile(tl + tw, tt - 1, 2);
    frame_tile(tl - 1, tt + th, 6); frame_tile(tl + tw, tt + th, 8);
    for (i = 0; i < tw; i++) { frame_tile(tl + i, tt - 1, 1); frame_tile(tl + i, tt + th, 7); }
    for (i = 0; i < th; i++) { frame_tile(tl - 1, tt + i, 3); frame_tile(tl + tw, tt + i, 5); }
}
static void cursor(int x, int y) { glyph(x, y, 0xEF, 2, 3); }   /* ▶ */
static void cv_dialogue(void)
{
    const TextRes *t = &O.g->text;
    const Msg *m = &O.g->msg;
    int i, x, y;
    for (y = 0; y < 48; y++) for (x = 0; x < 240; x++) O.cv[(112 + y) * PPU_W + x] = t->frame[y][x];   /* the frame */
    for (y = 14; y < 20; y++) for (x = 0; x < 30; x++) O.cvpal[y * 30 + x] = 15;
    for (y = 0; y < MSG_H; y++)
        for (x = 0; x < MSG_W; x++) { uint8_t c = m->surf[y * MSG_W + x]; O.cv[(MSG_Y + y) * PPU_W + MSG_X + x] = c ? c : 1; }
    if (m->state == MSG_WAIT_PARA || m->state == MSG_WAIT_SCROLL) {
        int j, b = (m->arrow_t >> 4) & 1;
        for (i = 0; i < 4; i++) for (j = 0; j < 7 - 2 * i; j++) O.cv[(MSG_Y + 24 + i + b) * PPU_W + MSG_X + 196 + i + j] = 2;
    }
}

static void compose(void)
{
    Ppu *p = &O.sc.ppu;
    int i, x, y;
    memset(O.cv, 0, sizeof O.cv);
    memset(O.cvpal, 15, sizeof O.cvpal);
    if (O.top_on) {                                 /* top bar: palette 13, filled with colour 15 */
        cv_fill(0, 0, 30, 2, 15, 13);
        if (O.top_l) cv_text(4, 1, O.top_l, 1, 2, 0, 0);
        if (O.top_r) cv_text(236 - str_width(O.top_r), 1, O.top_r, 1, 2, 0, 0);
    }
    for (i = 0; i < 3; i++) {
        TWin *w = &O.win[i];
        if (!w->on) continue;
        cv_fill(w->tx, w->ty, w->tw, w->th, 0, 15);
        if (w->str) cv_text(w->tx * 8 + w->x, w->ty * 8 + w->y, w->str, w->fg, w->sh, w->ls, w->line);
    }
    if (O.arrow_on) {                               /* text cursor: small bobbing triangle */
        int b = (O.frame >> 3) & 1, j;
        for (i = 0; i < 4; i++) for (j = 0; j < 7 - 2 * i; j++) {
            int X = O.arrow_x - 3 + i + j, Y = O.arrow_y - 2 + i + b;
            if (X >= 0 && X < PPU_W && Y >= 0 && Y < PPU_H) O.cv[Y * PPU_W + X] = 2;
        }
    }
    if (O.msg_on) cv_dialogue();
    if (O.menu == M_GENDER) {                       /* the ROM's BOY / GIRL, and DIVERS */
        uint8_t dv[16];
        gen3_encode(ui_de(O.g) ? "DIVERS" : "OTHER", dv, sizeof dv);
        cv_frame(18, 7, 9, 6);
        cv_text(18 * 8 + 8, 7 * 8 + 1, text("gText_Boy"), 2, 3, 0, 0);
        cv_text(18 * 8 + 8, 7 * 8 + 17, text("gText_Girl"), 2, 3, 0, 0);
        cv_text(18 * 8 + 8, 7 * 8 + 33, dv, 2, 3, 0, 0);
        cursor(18 * 8, 7 * 8 + 1 + O.cursor * 16);
    } else if (O.menu == M_FIGURE) {                /* Divers: which of the two figures (the picture shows it) */
        uint8_t f[16];
        cv_frame(18, 9, 9, 4);
        gen3_encode(ui_de(O.g) ? "FIGUR 1" : "FIGURE 1", f, sizeof f); cv_text(18 * 8 + 8, 9 * 8 + 1, f, 2, 3, 0, 0);
        gen3_encode(ui_de(O.g) ? "FIGUR 2" : "FIGURE 2", f, sizeof f); cv_text(18 * 8 + 8, 9 * 8 + 17, f, 2, 3, 0, 0);
        cursor(18 * 8, 9 * 8 + 1 + O.cursor * 16);
    } else if (O.menu == M_NAMES) {
        cv_frame(2, 2, 12, 10);
        for (i = 0; i < 5; i++) cv_text(16 + 8, 16 + 16 * i + 1, O.names[i], 2, 3, 0, 0);
        cursor(16, 16 + 1 + O.cursor * 16);
    } else if (O.menu == M_YESNO) {
        cv_frame(2, 2, 6, 4);
        cv_text(16 + 8, 16 + 1, text("gText_Yes"), 2, 3, 0, 0);
        cv_text(16 + 8, 16 + 17, text("gText_No"), 2, 3, 0, 0);
        cursor(16, 16 + 1 + O.cursor * 16);
    }
    /* canvas -> 4bpp tiles + map */
    if (!p->bg[0].tiles || p->bg[0].tiles_len < 600 * 32) ppu_bg_tiles_raw(p, 0, O.cv, 600 * 32);
    for (y = 0; y < 20; y++)
        for (x = 0; x < 30; x++) {
            int n = y * 30 + x, r, c;
            uint8_t *t = p->bg[0].tiles + n * 32;
            for (r = 0; r < 8; r++)
                for (c = 0; c < 8; c += 2) {
                    const uint8_t *s = O.cv + (y * 8 + r) * PPU_W + x * 8 + c;
                    t[r * 4 + c / 2] = (uint8_t)((s[0] & 15) | (s[1] & 15) << 4);
                }
            ppu_put_map(p, 0, x, y, (uint16_t)(n | O.cvpal[n] << 12));
        }
}

/* ---- backgrounds and pictures ------------------------------------------------------------------------ */
static void bg1_put_rect(const uint8_t *src, int tx, int ty, int tw, int th)
{
    int x, y;
    for (y = 0; y < th; y++) for (x = 0; x < tw; x++) ppu_put_map(&O.sc.ppu, 1, tx + x, ty + y, (uint16_t)(src[(y * tw + x) * 2] | src[(y * tw + x) * 2 + 1] << 8));
}
static void bg1_fill(int tx, int ty, int tw, int th, uint16_t e)
{
    int x, y;
    for (y = 0; y < th; y++) for (x = 0; x < tw; x++) ppu_put_map(&O.sc.ppu, 1, tx + x, ty + y, e);
}
static void bg1_oak(void)
{
    Ppu *p = &O.sc.ppu;
    uint32_t t = sym("sOakSpeech_Background_Tiles"), m = sym("sOakSpeech_Background_Tilemap");
    if (t) ppu_bg_tiles(p, 1, rom(), t, 1);
    ppu_fill_map(p, 1, 0);
    if (m) ppu_bg_map(p, 1, rom(), m, 1, 0);
}
static void pic_clear(void)
{
    int x, y;
    for (y = 1; y < 13; y++) for (x = 11; x < 19; x++) ppu_put_map(&O.sc.ppu, 2, x, y, 0);
}
static void pic_load(int which)
{
    static const char *pal[] = { NULL, NULL, "sOakSpeech_Rival_Pal", "sOakSpeech_Oak_Pal" },
                      *til[] = { NULL, NULL, "sOakSpeech_Rival_Tiles", "sOakSpeech_Oak_Tiles" };
    Ppu *p = &O.sc.ppu;
    const char *pn = pal[which], *tn = til[which];
    int base = which >= PIC_RIVAL ? 96 : 64, x, y, max = 0;
    size_t len = 0, i;
    uint8_t *d, *buf;
    if (which == PIC_PLAYER) { pn = O.g->save.gender ? "sOakSpeech_Leaf_Pal" : "sOakSpeech_Red_Pal"; tn = O.g->save.gender ? "sOakSpeech_Leaf_Tiles" : "sOakSpeech_Red_Tiles"; }
    if (sym(pn)) ppu_pal(p, base, rom(), sym(pn), 32);
    d = lz(sym(tn), &len);
    if (!d) return;
    for (i = 0; i < len; i++) if (d[i] > max) max = d[i];
    buf = calloc(1, 64 + len);
    if (!buf) { free(d); return; }
    for (i = 0; i < len; i++) buf[64 + i] = d[i] && max < 32 ? (uint8_t)(d[i] + base) : d[i];
    ppu_bg_tiles_raw(p, 2, buf, 64 + len);
    free(buf); free(d);
    p->bg[2].bpp8 = 1;
    ppu_fill_map(p, 2, 0);
    for (y = 0; y < 12; y++) for (x = 0; x < 8; x++) ppu_put_map(p, 2, 11 + x, 2 + y, (uint16_t)(1 + y * 8 + x));
}

/* ---- sprites --------------------------------------------------------------------------------------------- */
static const SceneFrame a_body[] = { {0, 30}, {16, 30}, {ANIM_JUMP, 0} };
static const SceneFrame a_ears[] = { {0, 60}, {0, 60}, {0, 60}, {0, 60}, {0, 60}, {0, 60}, {8, 12}, {0, 12}, {8, 12},
    {0, 60}, {0, 60}, {0, 60}, {8, 12}, {0, 12}, {8, 12}, {ANIM_JUMP, 0} };
static const SceneFrame a_eyes[] = { {0, 60}, {0, 60}, {0, 60}, {0, 60}, {0, 60}, {2, 8}, {0, 8}, {2, 8},
    {0, 60}, {0, 60}, {0, 60}, {2, 8}, {0, 8}, {2, 8}, {ANIM_JUMP, 0} };
static const SceneFrame *const an_body[] = { a_body }, *const an_ears[] = { a_ears }, *const an_eyes[] = { a_eyes };
static void cb_pika(Scene *s, SceneSpr *sp) { (void)s; sp->y2 = O.pika[0] ? O.pika[0]->anim_i : 0; }

static uint8_t *sheet_from(uint32_t sheet_struct, int idx)     /* CompressedSpriteSheet {data, size, tag} */
{
    size_t len = 0;
    return sheet_struct ? lz(ptr(sheet_struct + idx * 8), &len) : NULL;
}
static void pika_create(void)
{
    static const int w[3] = { 32, 32, 16 }, h[3] = { 32, 16, 8 }, x[3] = { 16, 16, 24 }, y[3] = { 17, 9, 13 }, sub[3] = { 2, 3, 1 };
    static const SceneFrame *const *an[3] = { an_body, an_ears, an_eyes };
    uint32_t sh = sym("sPikachuIntro_Pikachu_SpriteSheets"), pl = sym("sPikachuIntro_Pikachu_SpritePalette");
    int i;
    if (pl && ptr(pl)) ppu_pal(&O.sc.ppu, 256 + OP_PIKA * 16, rom(), ptr(pl), 16);
    for (i = 0; i < 3; i++) {
        if (!O.pika_sheet[i]) O.pika_sheet[i] = sheet_from(sh, i);
        if (!O.pika_sheet[i]) continue;
        O.pika[i] = scene_spr(&O.sc, O.pika_sheet[i], w[i], h[i], x[i], y[i], sub[i], OP_PIKA, 0);
        if (!O.pika[i]) continue;
        O.pika[i]->anims = an[i]; scene_anim(O.pika[i], 0);
        if (i) O.pika[i]->fn = cb_pika;
    }
}
static void spr_kill(SceneSpr **s, int n) { int i; for (i = 0; i < n; i++) { scene_kill(s[i]); s[i] = NULL; } }
static void plat_create(void)
{
    uint32_t sh = sym("sOakSpeech_Platform_SpriteSheet"), pl = sym("sOakSpeech_Platform_SpritePalette");
    int i;
    if (pl && ptr(pl)) ppu_pal(&O.sc.ppu, 256 + OP_PLAT * 16, rom(), ptr(pl), 16);
    if (!O.plat_sheet) O.plat_sheet = sheet_from(sh, 0);
    for (i = 0; i < 3 && O.plat_sheet; i++) {
        O.plat[i] = scene_spr(&O.sc, O.plat_sheet, 32, 32, i * 32 + 88, 112, 1, OP_PLAT, 2);
        if (O.plat[i]) { O.plat[i]->tile = i * 16; O.plat[i]->blend = 1; }
    }
}
static void plat_toggle(int set, int v)
{
    int i;
    for (i = 0; i < 3; i++) if (O.plat[i]) O.plat[i]->invisible = set ? v : !O.plat[i]->invisible;
}
static void nido_create(void)
{
    uint32_t pt = sym("gMonFrontPicTable"), pp = sym("gMonPaletteTable");
    size_t len = 0;
    if (!pt || !pp) return;
    if (!O.mon_sheet) O.mon_sheet = lz(ptr(pt + SPECIES_NIDORAN_F * 8), &len);
    { uint8_t *pal = lz(ptr(pp + SPECIES_NIDORAN_F * 8), &len);
      if (pal) { int i; for (i = 0; i < 16 && (size_t)i * 2 + 1 < len; i++) ppu_set_col(&O.sc.ppu, 256 + OP_MON * 16 + i, (uint16_t)(pal[i * 2] | pal[i * 2 + 1] << 8)); free(pal); } }
    if (!O.mon_sheet) return;
    O.mon = scene_spr(&O.sc, O.mon_sheet, 64, 64, 96, 96, 1, OP_MON, 1);
    if (O.mon) { O.mon->invisible = 1; O.mon->affine = 1; O.mon->dbl = 1; }
}
/* Poké Ball release / return, simplified: the Pokémon grows out of / shrinks into a white flash */
static void mon_step(void)
{
    SceneSpr *m = O.mon;
    if (!m || !O.mon_mode) return;
    O.mon_t++;
    if (O.mon_mode == 1) {
        int k = O.mon_t > 16 ? 16 : O.mon_t;
        m->invisible = 0; m->scale_x = m->scale_y = k * 16;
        ppu_blend_pals(&O.sc.ppu, 1u << (16 + OP_MON), 16 - k, PPU_WHITE);
        if (O.mon_t >= 16) O.mon_mode = 0;
    } else {
        int k = O.mon_t > 16 ? 16 : O.mon_t;
        m->scale_x = m->scale_y = (16 - k) * 16;
        ppu_blend_pals(&O.sc.ppu, 1u << (16 + OP_MON), k, PPU_WHITE);
        if (O.mon_t >= 16) { m->invisible = 1; O.mon_mode = 0; }
    }
}

/* ---- picture cross-fade -------------------------------------------------------------------------------- */
static void ft_start(int dir, int delay)
{
    Ppu *p = &O.sc.ppu;
    p->bld = BLD_ALPHA; p->t1 = L_BG2; p->t2 = L_BG1 | L_OBJ; p->evy = 0;
    O.ft_on = 1; O.ft_dir = dir; O.ft_delay = O.ft_timer = delay; O.pic_state = 0;
    if (dir < 0) { O.ft_a = 16; O.ft_b = 0; } else { O.ft_a = 0; O.ft_b = 16; }
    p->eva = O.ft_a; p->evb = O.ft_b;
}
static void ft_step(void)
{
    Ppu *p = &O.sc.ppu;
    if (!O.ft_on) return;
    if (O.ft_dir < 0) {
        if (O.ft_a == 0) { O.pic_state = 1; O.ft_on = 0; plat_toggle(1, 1); return; }
        if (O.ft_timer) { O.ft_timer--; return; }
        O.ft_timer = O.ft_delay; O.ft_a--; O.ft_b++;
    } else {
        if (O.ft_a == 16) { if (!ppu_fading(p)) { O.pic_state = 1; O.ft_on = 0; } return; }
        if (O.ft_timer) { O.ft_timer--; return; }
        O.ft_timer = O.ft_delay; O.ft_a += 2; O.ft_b -= 2;
    }
    if (O.ft_a == 8) plat_toggle(0, 0);
    p->eva = O.ft_a; p->evb = O.ft_b;
}

/* ---- messages and menus ---------------------------------------------------------------------------------- */
static void say(const char *n) { O.msg_on = 1; game_msg_show(O.g, text(n)); }
static void say_s(const char *de, const char *en)  /* the engine's own text */
{
    static uint8_t t[128];
    gen3_encode(ui_de(O.g) ? de : en, t, sizeof t);
    O.msg_on = 1; game_msg_show(O.g, t);
}
static void say_now(const char *n)                 /* text speed 0: printed at once */
{
    int k;
    say(n);
    for (k = 0; k < 400 && O.g->msg.state == MSG_PRINT; k++) { unsigned h = O.g->held; O.g->held = BTN_A; game_msg_update(O.g); O.g->held = h; }
}
static int printing(void) { return O.msg_on && O.g->msg.state != MSG_DONE && O.g->msg.state != MSG_IDLE; }
static void msg_off(void) { O.msg_on = 0; game_msg_close(O.g); }
static void se(int id) { game_play_se(O.g, id); }
/* returns the chosen index, -1 nothing, -2 B */
static int menu_input(int n, int wrap)
{
    if (O.pressed & BTN_UP) { if (O.cursor > 0) O.cursor--; else if (wrap) O.cursor = n - 1; se(5); }
    else if (O.pressed & BTN_DOWN) { if (O.cursor < n - 1) O.cursor++; else if (wrap) O.cursor = 0; se(5); }
    else if (O.pressed & BTN_A) { se(5); return O.cursor; }
    else if (O.pressed & BTN_B) return -2;
    return -1;
}
static void copy_name(uint8_t *dst, const uint8_t *src)
{
    int i;
    for (i = 0; i < 7 && src[i] != 0xFF; i++) dst[i] = src[i];
    for (; i < 8; i++) dst[i] = 0xFF;
}
static const uint8_t *name_choice(const char *table, int i) { uint32_t t = sym(table); return t ? text_at(ptr(t + i * 4)) : text_at(0); }
static void default_name(int rival_choice)
{
    if (!O.named) copy_name(O.g->save.player_name, name_choice(O.g->save.gender ? "sFemaleNameChoices" : "sMaleNameChoices", rand() % 19));
    else copy_name(O.g->save.rival_name, name_choice("sRivalNameChoices", rival_choice));
}
static void names_menu(void)
{
    int i;
    { const uint8_t *t = text("gOtherText_NewName"); for (i = 0; i < 15 && t[i] != 0xFF; i++) O.names[0][i] = t[i]; O.names[0][i] = 0xFF; }
    for (i = 0; i < 4; i++)
        copy_name(O.names[1 + i], name_choice(!O.named ? (O.g->save.gender ? "sFemaleNameChoices" : "sMaleNameChoices") : "sRivalNameChoices", i));
    O.menu = M_NAMES; O.cursor = 0;
}

/* ---- tasks (in the order of the original) ---------------------------------------------------------------- */
static void t_done(void) {}
static void t_cg_input(void);
static void t_cg_change(void);
static void t_cg_clear(void);
static void t_pk_load(void);
static void t_pk_input(void);
static void t_pk_clear(void);
static void t_os_init(void);
static void t_welcome(void);
static void t_this_world(void);
static void t_release(void);
static void t_far_wide(void);
static void t_study(void);
static void t_return(void);
static void t_tell(void);
static void t_fade_oak(void);
static void t_ask_gender(void);
static void t_gender_opts(void);
static void t_gender_in(void);
static void t_load_player(void);
static void t_your_name(void);
static void t_fade_naming(void);
static void t_do_naming(void);
static void t_naming(void);
static void t_confirm(void);
static void t_confirm_in(void);
static void t_out_player(void);
static void t_in_rival(void);
static void t_ask_rival(void);
static void t_move_rival(void);
static void t_repeat_q(void);
static void t_rival_in(void);
static void t_out_rival(void);
static void t_reshow(void);
static void t_lets_go(void);
static void t_fade_bgm(void);
static void t_shrink(void);
static void t_pic_black(void);
static void t_wait_fade(void);

static uint16_t topbar_col(void) { return twin_col(2, 15); }

static void cg_load_page(int first)
{
    static const int ty[2][3] = { {3, 10, 15}, {3, 8, 13} }, th[2][3] = { {6, 4, 4}, {4, 4, 6} };
    int i;
    memset(O.win, 0, sizeof O.win);
    if (O.page == 0) {
        O.top_l = text("gText_Controls"); O.top_r = text("gText_ABUTTONNext");
        O.win[0] = (TWin){ 1, 0, 7, 30, 4, 2, 0, 1, 2, 0, 1, text("gControlsGuide_Text_Intro") };
        bg1_fill(1, 3, 5, 16, 0x3000);
    } else {
        uint32_t strs = sym("sControlsGuide_Pages2And3_Strings"), tm = sym(O.page == 1 ? "sControlsGuide_Tilemap_Page2" : "sControlsGuide_Tilemap_Page3");
        O.top_l = NULL; O.top_r = text("gText_ABUTTONNext_BBUTTONBack");
        for (i = 0; i < 3; i++)
            O.win[i] = (TWin){ 1, 6, ty[O.page - 1][i], 24, th[O.page - 1][i], 6, 0, 1, 2, 0, 1, strs ? text_at(ptr(strs + (i + (O.page - 1) * 3) * 4)) : NULL };
        if (tm && tm + 160 <= rom()->size) bg1_put_rect(rom()->data + tm, 1, 3, 5, 16);
    }
    if (!first) ppu_fade(&O.sc.ppu, OBJ_ALL | 0xDFFF, -1, 16, 0, topbar_col());
}
static void t_cg_load(void) { cg_load_page(0); O.task = t_cg_input; }
static void t_cg_input(void)
{
    if (ppu_fading(&O.sc.ppu) || !(O.pressed & (BTN_A | BTN_B))) return;
    if (O.pressed & BTN_A) {
        O.delta = 1;
        if (O.page < 2) ppu_fade(&O.sc.ppu, OBJ_ALL | 0xDFFF, -1, 0, 16, topbar_col());
    } else {
        if (O.page == 0) return;
        O.delta = -1;
        ppu_fade(&O.sc.ppu, OBJ_ALL | 0xDFFF, -1, 0, 16, topbar_col());
    }
    se(5);
    O.task = t_cg_change;
}
static void t_cg_change(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    O.page += O.delta;
    if (O.page < 3) { memset(O.win, 0, sizeof O.win); O.task = t_cg_load; }
    else { ppu_fade(&O.sc.ppu, ALL, 2, 0, 16, 0); O.task = t_cg_clear; }
}
static void t_cg_clear(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    memset(O.win, 0, sizeof O.win);
    bg1_fill(0, 2, 30, 18, 0);
    O.arrow_on = 0;
    ppu_set_col(&O.sc.ppu, 0, 0);
    O.timer = 32; O.task = t_pk_load;
}
static const uint8_t *pika_text(int page) { uint32_t t = sym("sPikachuIntro_Strings"); return text_at(t ? ptr(t + page * 4) : 0); }
static void t_pk_load(void)
{
    size_t len = 0;
    uint8_t *m;
    if (O.timer) { O.timer--; return; }
    game_set_music(O.g, 324);                                   /* MUS_NEW_GAME_INTRO */
    O.top_l = NULL; O.top_r = text("gText_ABUTTONNext");
    if ((m = lz(sym("sPikachuIntro_Background_Tilemap"), &len)) != NULL) {
        bg1_put_rect(m, 0, 2, 30, (int)(len / 60 < 19 ? len / 60 : 19));
        free(m);
    }
    O.page = 0; O.state = 0; O.blend_t = 16;
    O.win[0] = (TWin){ 1, 1, 4, 28, 15, 3, 5, 2, 3, 0, 0, pika_text(0) };
    O.arrow_on = 1; O.arrow_x = 226; O.arrow_y = 145;
    pika_create();
    ppu_fade(&O.sc.ppu, ALL, 2, 16, 0, 0);
    O.task = t_pk_input;
}
static void t_pk_input(void)
{
    Ppu *p = &O.sc.ppu;
    switch (O.state) {
    case 0:
        if (ppu_fading(p)) break;
        p->win_on[0] = 1; p->win_l[0] = 0; p->win_r[0] = PPU_W; p->win_t[0] = 16; p->win_b[0] = PPU_H;
        p->winin[0] = L_ALL; p->winout = L_BG0 | L_BG1 | L_BG2 | L_BG3 | L_OBJ;
        O.state = 1;
        break;
    case 1:
        if (!(O.pressed & (BTN_A | BTN_B))) break;
        if (O.pressed & BTN_A) O.page++;
        else if (O.page) O.page--;
        else break;
        se(5);
        if (O.page == 3) O.state = 4;
        else { p->bld = BLD_ALPHA; p->t1 = L_BG0; p->t2 = L_BG1; p->eva = O.blend_t; p->evb = 16 - O.blend_t; O.state++; }
        break;
    case 2:
        O.blend_t -= 2; p->eva = O.blend_t; p->evb = 16 - O.blend_t;
        if (O.blend_t <= 0) {
            O.win[0].str = pika_text(O.page);
            O.top_r = text(O.page == 0 ? "gText_ABUTTONNext" : "gText_ABUTTONNext_BBUTTONBack");
            O.state++;
        }
        break;
    case 3:
        O.blend_t += 2; p->eva = O.blend_t; p->evb = 16 - O.blend_t;
        if (O.blend_t >= 16) { O.blend_t = 16; p->bld = BLD_NONE; p->t1 = p->t2 = 0; p->eva = p->evb = 0; O.state = 1; }
        break;
    case 4:
        O.arrow_on = 0;
        game_set_music(O.g, 325);                               /* MUS_NEW_GAME_EXIT */
        O.blend_t = 24; O.state++;
        break;
    default:
        if (O.blend_t) { O.blend_t--; break; }
        O.state = 0; O.page = 0;
        p->win_on[0] = 0;
        ppu_fade(p, ALL, 2, 0, 16, 0);
        O.task = t_pk_clear;
        break;
    }
}
static void t_pk_clear(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    O.top_on = 0; memset(O.win, 0, sizeof O.win);
    bg1_fill(0, 0, 30, 20, 0);
    spr_kill(O.pika, 3);
    O.timer = 80; O.task = t_os_init;
}
static void t_os_init(void)
{
    Ppu *p = &O.sc.ppu;
    if (O.timer) { O.timer--; return; }
    bg1_oak();
    nido_create();
    pic_load(PIC_OAK);
    plat_create();
    game_set_music(O.g, 292);                                   /* MUS_ROUTE24 */
    ppu_fade(p, ALL, 5, 16, 0, 0);
    O.timer = 80;
    p->bg[2].on = 1;
    O.task = t_welcome;
}
static void t_welcome(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    if (O.timer) { O.timer--; return; }
    say("gOakSpeech_Text_WelcomeToTheWorld");
    O.task = t_this_world;
}
static void t_this_world(void)
{
    if (printing()) return;
    say("gOakSpeech_Text_ThisWorld");
    O.timer = 30; O.task = t_release;
}
static void t_release(void)
{
    if (printing()) return;
    O.mon_mode = 1; O.mon_t = 0;
    O.timer = 0; O.task = t_far_wide;
}
static void t_far_wide(void)
{
    if (O.timer >= 96) { O.task = t_study; return; }
    O.timer++;
    if (O.timer == 32) { say("gOakSpeech_Text_IsInhabitedFarAndWide"); O.g->cry = SPECIES_NIDORAN_F; }
}
static void t_study(void)
{
    if (printing()) return;
    say("gOakSpeech_Text_IStudyPokemon");
    O.task = t_return;
}
static void t_return(void)
{
    if (printing()) return;
    msg_off();
    O.mon_mode = 2; O.mon_t = 0;
    O.timer = 48; O.spr_timer = 64;
    O.task = t_tell;
}
static void t_tell(void)
{
    if (O.spr_timer) { if (O.spr_timer < 24 && O.mon) O.mon->y--; O.spr_timer--; return; }
    if (O.timer == 48 && O.mon) { scene_kill(O.mon); O.mon = NULL; }
    if (O.timer) { O.timer--; return; }
    say("gOakSpeech_Text_TellMeALittleAboutYourself");
    O.task = t_fade_oak;
}
static void t_fade_oak(void)
{
    if (printing()) return;
    msg_off();
    ft_start(-1, 2);
    O.timer = 48; O.task = t_ask_gender;
}
static void t_ask_gender(void)
{
    if (!O.pic_state) return;
    if (O.timer) { O.timer--; return; }
    pic_clear();
    say("gOakSpeech_Text_AskPlayerGender");
    O.task = t_gender_opts;
}
static void t_gender_opts(void)
{
    if (printing()) return;
    O.menu = M_GENDER; O.cursor = 0;
    O.task = t_gender_in;
}
static void t_figure_in(void);
static void t_gender_in(void)
{
    int r = menu_input(3, 0);
    if (r < 0) return;
    O.g->save.divers = r == 2;
    O.g->save.gender = r == 1;
    if (r == 2) {                                  /* Divers: choose the figure, its picture fades in */
        O.menu = M_FIGURE; O.cursor = 0;
        pic_load(PIC_PLAYER); ft_start(1, 2);
        say_s("Welche Figur möchtest du sein?", "Which figure do you want to be?");
        O.task = t_figure_in;
        return;
    }
    O.menu = M_NONE; msg_off();
    O.task = t_load_player;
}
static void t_figure_back(void)
{
    if (!O.pic_state) return;
    pic_clear();
    O.timer = 0; O.task = t_ask_gender;
}
static void t_figure_in(void)
{
    int c = O.cursor, r;
    if (printing() || !O.pic_state) return;
    r = menu_input(2, 0);
    if (O.cursor != c) { O.g->save.gender = O.cursor; pic_load(PIC_PLAYER); }
    if (r == -2) { O.g->save.divers = 0; O.g->save.gender = 0; O.menu = M_NONE; msg_off(); ft_start(-1, 2); O.task = t_figure_back; return; }
    if (r < 0) return;
    O.g->save.gender = r;
    O.menu = M_NONE; msg_off();
    O.timer = 0; O.task = t_your_name;
}
static void t_load_player(void)
{
    pic_load(PIC_PLAYER);
    ft_start(1, 2);
    O.timer = 32; O.task = t_your_name;
}
static void t_your_name(void)
{
    if (!O.pic_state) return;
    if (O.timer) { O.timer--; return; }
    O.picx = 0;
    say("gOakSpeech_Text_YourNameWhatIsIt");
    O.task = t_fade_naming;
}
static void t_fade_naming(void)
{
    if (printing()) return;
    ppu_fade(&O.sc.ppu, ALL, 0, 0, 16, 0);
    O.named = 0;
    O.task = t_do_naming;
}
static void t_do_naming(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    default_name(0);
    O.menu = M_NONE; msg_off();
    if (!O.named) naming_open(O.g, 0, O.g->save.player_name, 7, 0);
    else naming_open(O.g, 1, O.g->save.rival_name, 7, 0);
    spr_kill(O.plat, 3);
    O.naming = 1;
    O.task = t_naming;
}
static void t_naming(void)
{
    Ppu *p = &O.sc.ppu;
    O.g->pressed = O.pressed; O.g->held = O.held;
    if (naming_update(O.g) && O.g->ui.mode != UI_NONE) return;
    memset(&O.g->ui, 0, sizeof O.g->ui);
    O.naming = 0;
    /* CB2_ReturnFromNamingScreen */
    p->bld = BLD_NONE; p->t1 = p->t2 = 0; p->eva = p->evb = 0;
    bg1_oak();
    pic_load(O.named ? PIC_RIVAL : PIC_PLAYER);
    O.picx = -60;
    plat_create();
    O.confirm_pending = 1;
    ppu_fade(p, ALL, 0, 16, 0, 0);
    O.task = t_confirm;
}
static void t_confirm(void)
{
    if (ppu_fading(&O.sc.ppu)) return;
    if (O.confirm_pending) {
        say(!O.named ? "gOakSpeech_Text_SoYourNameIsPlayer" : "gOakSpeech_Text_ConfirmRivalName");
        O.confirm_pending = 0; O.timer = 25;
    } else if (!printing()) {
        if (O.timer) { O.timer--; return; }
        O.menu = M_YESNO; O.cursor = 0;
        O.task = t_confirm_in;
    }
}
static void t_confirm_in(void)
{
    int r = menu_input(2, 0);
    if (r == -1) return;
    if (r == -2) se(5);
    O.menu = M_NONE;
    if (r == 0) {
        O.timer = 40;
        if (!O.named) { msg_off(); ft_start(-1, 2); O.task = t_out_player; }
        else { say("gOakSpeech_Text_RememberRivalsName"); O.task = t_out_rival; }
    } else O.task = !O.named ? t_fade_naming : t_repeat_q;
}
static void t_out_player(void)
{
    if (!O.pic_state) return;
    pic_clear();
    if (O.timer) O.timer--; else O.task = t_in_rival;
}
static void t_in_rival(void)
{
    O.picx = 0;
    pic_load(PIC_RIVAL);
    ft_start(1, 2);
    O.task = t_ask_rival;
}
static void t_ask_rival(void)
{
    if (!O.pic_state) return;
    say("gOakSpeech_Text_WhatWasHisName");
    O.named = 1;
    O.task = t_move_rival;
}
static void t_move_rival(void)
{
    if (printing()) return;
    if (O.picx > -60) { O.picx -= 2; return; }
    O.picx = -60;
    names_menu();
    O.task = t_rival_in;
}
static void t_repeat_q(void)
{
    names_menu();
    say_now(!O.named ? "gOakSpeech_Text_YourNameWhatIsIt" : "gOakSpeech_Text_YourRivalsNameWhatWasIt");
    O.task = t_rival_in;
}
static void t_rival_in(void)
{
    int r = menu_input(5, 1);
    if (r < 0) return;
    if (r == 0) { ppu_fade(&O.sc.ppu, ALL, 0, 0, 16, 0); O.task = t_do_naming; return; }
    O.menu = M_NONE;
    default_name(r - 1);
    O.confirm_pending = 1;
    O.task = t_confirm;
}
static void t_out_rival(void)
{
    if (printing()) return;
    msg_off();
    ft_start(-1, 2);
    O.task = t_reshow;
}
static void t_reshow(void)
{
    Ppu *p = &O.sc.ppu;
    if (!O.pic_state) return;
    pic_clear();
    if (O.timer) { O.timer--; return; }
    pic_load(PIC_PLAYER);
    O.picx = 0;
    (void)p;
    ft_start(1, 2);
    O.task = t_lets_go;
}
static void t_lets_go(void)
{
    if (!O.pic_state) return;
    say("gOakSpeech_Text_LetsGo");
    O.timer = 30; O.task = t_fade_bgm;
}
static void t_fade_bgm(void)
{
    if (printing()) return;
    if (O.timer) { O.timer--; return; }
    game_set_music(O.g, 0);
    /* exit: platform + background fade, player picture to white, "shrink" timer */
    O.pf_on = 1; O.pf_started = 0;
    ppu_fade(&O.sc.ppu, OBJ_ALL | 0x0FCF, 4, 0, 16, 0);
    O.wt_on = 1; O.wt_t = 8; O.wt_u = 0; O.wt_s = 8; O.wt_c = 0;
    O.ex_timer = 0; O.ex_scale = 256;
    O.task = t_shrink;
}
static void exit_side_tasks(void)
{
    Ppu *p = &O.sc.ppu;
    if (O.pf_on && !ppu_fading(p)) {
        if (O.pf_started) { O.pf_on = 0; spr_kill(O.plat, 1); }
        else { O.pf_started = 1; ppu_fade(p, 0xF000, 0, 0, 16, 0); }
    }
    if (O.wt_on) {
        if (O.wt_t) O.wt_t--;
        else {
            if (O.wt_u <= 0 && O.wt_s) O.wt_s--;
            ppu_blend_pals(p, 0x30, O.wt_c, PPU_WHITE);
            O.wt_c++; O.wt_u--; O.wt_t = O.wt_s;
            if (O.wt_c > 14) { int i; for (i = 64; i < 96; i++) ppu_set_col(p, i, PPU_WHITE); O.wt_on = 0; }
        }
    }
}
static void t_shrink(void)
{
    O.ex_timer++;
    if (O.ex_timer % 20) return;
    if (O.ex_timer == 40) se(39);                               /* SE_WARP_IN */
    O.ex_scale -= 32;                                           /* SetBgAffine is a no-op in mode 0 */
    if (O.ex_scale <= 96) { O.ex_wait = 36; O.task = t_pic_black; }
}
static void t_pic_black(void)
{
    if (O.ex_wait) { O.ex_wait--; return; }
    ppu_fade(&O.sc.ppu, 0x0030, 2, 0, 16, 0);
    O.task = t_wait_fade;
}
static void t_wait_fade(void) { if (!ppu_fading(&O.sc.ppu) && !O.pf_on) O.task = t_done; }

/* ---- public ------------------------------------------------------------------------------------------------- */
void oak_start(Game *g)
{
    Ppu *p;
    uint32_t o, tw;
    oak_end();
    memset(&O, 0, sizeof O);
    O.g = g;
    scene_init(&O.sc, rom(), sym("gSineTable"));
    p = &O.sc.ppu;
    p->bg[0].on = 1; p->bg[0].prio = 0;
    p->bg[1].on = 1; p->bg[1].prio = 2;
    p->bg[2].on = 0; p->bg[2].prio = 1; p->bg[2].size = 1;
    if ((o = sym("sControlsGuide_PikachuIntro_Background_Tiles")) != 0) ppu_bg_tiles(p, 1, rom(), o, 1);
    if ((o = sym("sOakSpeech_Background_Pals")) != 0) ppu_pal(p, 0, rom(), o, 64);
    tw = sym("gTextWindowPalettes");
    if (tw) { ppu_pal(p, 13 * 16, rom(), tw + 2 * 32, 16); ppu_pal(p, 15 * 16, rom(), tw, 16); }
    if ((o = sym("gUserFrames")) != 0 && ptr(o + 4)) ppu_pal(p, 14 * 16, rom(), ptr(o + 4), 16);
    ppu_set_col(p, 0, topbar_col());
    /* Task_NewGameScene, state 7 and 10 */
    O.top_on = 1;
    bg1_fill(0, 0, 30, 2, 0xD00F); bg1_fill(0, 2, 30, 1, 0xD002); bg1_fill(0, 19, 30, 1, 0xD00E);
    O.page = 0; cg_load_page(1);
    O.arrow_on = 1; O.arrow_x = 230; O.arrow_y = 149;
    ppu_blend_pals(p, ALL, 16, 0);
    ppu_fade(p, ALL, 0, 16, 0, 0);
    game_set_music(g, 323);                                     /* MUS_NEW_GAME_INSTRUCT */
    O.task = t_cg_input;
}

int oak_update(Game *g, unsigned pressed, unsigned held)
{
    if (!O.g) return 0;
    (void)g;
    O.pressed = pressed; O.held = held;
    O.g->pressed = pressed; O.g->held = held;
    if (O.msg_on) game_msg_update(O.g);
    O.task();
    if (O.task == t_done) { msg_off(); return 0; }
    ft_step();
    mon_step();
    exit_side_tasks();
    scene_update(&O.sc);
    {   /* trainer picture position: BG2 scroll and the platform with it */
        int i;
        O.sc.ppu.bg[2].hofs = O.picx;
        for (i = 0; i < 3; i++) if (O.plat[i]) O.plat[i]->x = i * 32 + 88 - O.picx;
    }
    ppu_step(&O.sc.ppu);
    O.frame++;
    return 1;
}

void oak_render(Game *g, uint32_t *fb, int w, int h, int stride)
{
    int y, x0 = (w - PPU_W) / 2, y0 = (h - PPU_H) / 2;
    for (y = 0; y < h; y++) { int x; for (x = 0; x < w; x++) fb[(size_t)y * stride + x] = 0xFF000000u; }
    if (!O.g) return;
    if (O.naming) {
        int s = fb_stride;
        fb_stride = stride;
        naming_render(g, fb + (size_t)y0 * stride + x0);
        fb_stride = s;
        return;
    }
    compose();
    scene_build(&O.sc);
    ppu_render(&O.sc.ppu, fb + (size_t)y0 * stride + x0, stride);
}

void oak_end(void)
{
    int i;
    if (!O.g) return;
    for (i = 0; i < 3; i++) free(O.pika_sheet[i]);
    free(O.plat_sheet); free(O.mon_sheet);
    scene_free(&O.sc);
    memset(&O, 0, sizeof O);
}

int oak_menu(void) { return O.menu; }
