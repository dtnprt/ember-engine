#include "text.h"
#include "gfx.h"
#include <string.h>

static uint32_t ptr_off(const Rom *r, uint32_t p)
{
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}

static uint32_t bgr555(unsigned c)
{
    return 0xFF000000u | ((c >> 10) & 31) * 255 / 31 << 16 | ((c >> 5) & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
}

int textres_load(TextRes *t, const World *w)
{
    const Rom *r = w->rom;
    int i, k;
    uint32_t gfx, pals;
    memset(t, 0, sizeof *t);
    t->rom = r;
    (void)ptr_off;
    if (rom_family(r) == FAM_RS) {                          /* Ruby/Sapphire text system */
        if (symmap_lookup(w->sym, "gFont3LatinGlyphs", &t->glyphs) ||
            symmap_lookup(w->sym, "sFont3Widths", &t->widths) ||
            symmap_lookup(w->sym, "gDialogueFrame_Gfx", &gfx) ||
            symmap_lookup(w->sym, "gFontDefaultPalette", &pals)) return -1;
        if (gfx + 14 * 32 > r->size || pals + 32 > r->size) return -1;
        t->rs = 1;
        for (i = 0; i < 14; i++)
            for (k = 0; k < 64; k++) {
                uint8_t b = r->data[gfx + i * 32 + k / 2];
                t->rs_frame[i][k] = (k & 1) ? b >> 4 : b & 15;
            }
        for (i = 0; i < 16; i++) t->rs_fpal[i] = bgr555(r->data[pals + i * 2] | r->data[pals + i * 2 + 1] << 8);
        /* the engine's text colours (FireRed window palette 0): 1 white, 2 dark grey text, 3 light grey shadow */
        for (i = 0; i < 16; i++) t->pal[i] = t->rs_fpal[i];
        t->pal[1] = t->rs_fpal[15]; t->pal[2] = t->rs_fpal[1]; t->pal[3] = t->rs_fpal[8];
        t->ok = 1;
        return 0;
    }
    if (symmap_lookup(w->sym, "sFontNormalLatinGlyphs", &t->glyphs) ||
        symmap_lookup(w->sym, "sFontNormalLatinGlyphWidths", &t->widths) ||
        symmap_lookup(w->sym, "gMenuMessageWindow_Gfx", &gfx) ||
        symmap_lookup(w->sym, "gTextWindowPalettes", &pals)) return -1;
    if (gfx + 640 > r->size || pals + 32 > r->size) return -1;
    for (i = 0; i < 20; i++)
        for (k = 0; k < 64; k++) {
            uint8_t b = r->data[gfx + i * 32 + k / 2];
            t->frame_pix[i][k] = (k & 1) ? b >> 4 : b & 15;
        }
    for (i = 0; i < 16; i++) t->pal[i] = bgr555(r->data[pals + i * 2] | r->data[pals + i * 2 + 1] << 8);
    t->ok = 1;
    return 0;
}

int text_glyph_width(const TextRes *t, uint8_t c) { return t->rom->data[t->widths + c]; }

int text_draw_glyph(const TextRes *t, uint8_t *surf, int stride, int x, int y, uint8_t c, int bg, int fg, int shadow)
{
    const uint8_t *g = t->rom->data + t->glyphs + (size_t)c * 64;
    int w = text_glyph_width(t, c), row, col, tile;
    (void)bg;
    if (c == 0) return w;
    if (t->rs) {                                             /* 4bpp: top tile, bottom tile; 15 text, 14 shadow */
        for (row = 0; row < 16; row++)
            for (col = 0; col < 8 && col < w; col++) {
                uint8_t b = g[(row >> 3) * 32 + (row & 7) * 4 + col / 2];
                unsigned v = (col & 1) ? b >> 4 : b & 15;
                int px = col, py = row - 1;                  /* the RS glyphs carry one empty row on top */
                if ((v != 15 && v != 14) || py < 0 || py >= 14) continue;
                if (x + px >= 0 && x + px < stride && y + py >= 0 && y + py < MSG_H)
                    surf[(y + py) * stride + x + px] = (uint8_t)(v == 15 ? fg : shadow);
            }
        return w;
    }
    for (tile = 0; tile < 4; tile++) {                       /* top-left, top-right, bottom-left, bottom-right */
        const uint8_t *td = g + tile * 16;
        int tx = (tile & 1) * 8, ty = (tile >> 1) * 8;
        for (row = 0; row < 8; row++) {
            unsigned word = td[row * 2] | td[row * 2 + 1] << 8;    /* high byte = left four pixels */
            for (col = 0; col < 8; col++) {
                unsigned byte = col < 4 ? word >> 8 : word & 0xFF;
                unsigned v = (byte >> (2 * (3 - (col & 3)))) & 3;
                int px = tx + col, py = ty + row;
                if (v == 0 || v == 3 || px >= w || py >= 14) continue;
                if (x + px >= 0 && x + px < stride && y + py >= 0 && y + py < MSG_H)
                    surf[(y + py) * stride + x + px] = (uint8_t)(v == 1 ? fg : shadow);
            }
        }
    }
    return w;
}

static void blit_tile(const TextRes *t, uint32_t *fb, int tile, int tx, int ty, int vflip)
{
    int x, y;
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++) {
            uint8_t c = t->frame_pix[tile][(vflip ? 7 - y : y) * 8 + x];
            int dx = tx * 8 + x, dy = ty * 8 + y;
            if (c && dx < 240 && dy < 160) fb[dy * fb_stride + dx] = t->pal[c];
        }
}

void text_draw_dialogue(const TextRes *t, uint32_t *fb, const uint8_t *surf, int arrow)
{
    int x, y;
    for (y = 14 * 8; y < 160; y++) for (x = 0; x < 240; x++) fb[y * fb_stride + x] = t->pal[1];   /* white */
    if (t->rs) {   /* Ruby/Sapphire: DrawDialogueFrame(left 0, top 14, width 26, height 4) with sDialogueFrameTilemap */
        static const uint16_t map[5][7] = {
            {1, 3, 4, 4, 5, 6, 9}, {11, 9, 9, 9, 9, 0x040B, 9}, {7, 9, 9, 9, 9, 10, 9},
            {0x080B, 9, 9, 9, 9, 0x0C0B, 9}, {0x0801, 0x0803, 0x0804, 0x0804, 0x0805, 0x0806, 9} };
        int tx, ty, W = 26, H = 4;
        for (ty = 0; ty < H + 2; ty++)
            for (tx = 0; tx < 30; tx++) {
                int mx = tx, my = ty, px, py;
                uint16_t e;
                if (my >= H) my = my - H + 3; else if (my > 1) my = 2;
                if (mx >= W + 2) mx = mx - (W + 2) + 4; else if (mx > 2) mx = 3;
                e = (mx < 7 && my < 5) ? map[my][mx] : 9;
                if ((e & 0x3FF) >= 14) continue;
                for (py = 0; py < 8; py++)
                    for (px = 0; px < 8; px++) {
                        int sx = (e & 0x400) ? 7 - px : px, sy = (e & 0x800) ? 7 - py : py;
                        uint8_t c = t->rs_frame[e & 0x3FF][sy * 8 + sx];
                        int dx = tx * 8 + px, dy = (14 + ty) * 8 + py;
                        if (c && dy < 160) fb[dy * fb_stride + dx] = t->rs_fpal[c];
                    }
            }
    } else
    {   /* frame tiles, see WindowFunc_DrawDialogueFrame: left=2 top=15 width=26 */
        int left = 2, top = 15, w = 26, i;
        static const struct { int dy, tile[4]; int flip; } rows[6] = {
            {-1, {0, 1, 3, 4}, 0}, {0, {5, 6, 8, 9}, 0}, {1, {10, 11, 12, 13}, 0},
            {2, {10, 11, 12, 13}, 1}, {3, {5, 6, 8, 9}, 1}, {4, {0, 1, 3, 4}, 1} };
        for (i = 0; i < 6; i++) {
            int ty = top + rows[i].dy, f = rows[i].flip;
            blit_tile(t, fb, rows[i].tile[0], left - 2, ty, f);
            blit_tile(t, fb, rows[i].tile[1], left - 1, ty, f);
            if (i == 0 || i == 5) for (x = 0; x < w; x++) blit_tile(t, fb, 2, left + x, ty, f);
            blit_tile(t, fb, rows[i].tile[2], left + w, ty, f);
            blit_tile(t, fb, rows[i].tile[3], left + w + 1, ty, f);
        }
    }
    for (y = 0; y < MSG_H; y++)
        for (x = 0; x < MSG_W; x++) {
            uint8_t c = surf[y * MSG_W + x];
            fb[(MSG_Y + y) * fb_stride + MSG_X + x] = t->pal[c ? c : 1];
            if (c > 1) gfx_mark_text(&fb[(MSG_Y + y) * fb_stride + MSG_X + x]);
        }
    if (arrow) {                                             /* "press A" triangle */
        int i, j;
        for (i = 0; i < 4; i++) for (j = 0; j < 7 - 2 * i; j++) fb[(MSG_Y + 24 + i + (arrow & 1)) * fb_stride + MSG_X + 196 + i + j] = t->pal[2];
    }
}

int gen3_encode(const char *s, uint8_t *out, int max)
{
    int n = 0;
    for (; *s && n < max - 1; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z') out[n++] = (uint8_t)(0xBB + c - 'A');
        else if (c >= 'a' && c <= 'z') out[n++] = (uint8_t)(0xD5 + c - 'a');
        else if (c >= '0' && c <= '9') out[n++] = (uint8_t)(0xA1 + c - '0');
        else if (c == ' ') out[n++] = 0x00;
        else if (c == '!') out[n++] = 0xAB;
        else if (c == '?') out[n++] = 0xAC;
        else if (c == '.') out[n++] = 0xAD;
        else if (c == '-') out[n++] = 0xAE;
        else if (c == ',') out[n++] = 0xB8;
        else if (c == '/') out[n++] = 0xBA;
        else if (c == ':') out[n++] = 0xF0;
        else if (c == '\'') out[n++] = 0xB4;
        else if (c == '(') out[n++] = 0x5C;
        else if (c == ')') out[n++] = 0x5D;
        else if (c == '&') out[n++] = 0x2D;
        else if (c == '+') out[n++] = 0x2E;
        else if (c == '=') out[n++] = 0x35;
        else if (c == '%') out[n++] = 0x5B;
        else if (c == '\n') out[n++] = 0xFE;
        else if (c == 0xC3 && s[1]) {
            unsigned char d = (unsigned char)*++s;
            out[n++] = d == 0x84 ? 0xF1 : d == 0x96 ? 0xF2 : d == 0x9C ? 0xF3 : d == 0xA4 ? 0xF4 :
                       d == 0xB6 ? 0xF5 : d == 0xBC ? 0xF6 : d == 0x9F ? 0x15 : d == 0xA9 ? 0x1B : 0x00;
        }
        else out[n++] = 0x00;
    }
    out[n] = 0xFF;
    return n;
}
