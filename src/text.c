#include "text.h"
#include "gfx.h"
#include "pack.h"
#include <string.h>

int textres_load(TextRes *t, const World *w)
{
    memset(t, 0, sizeof *t);
    if (!w->pack || pack_text(w->pack, t)) return -1;
    t->ok = 1;
    return 0;
}

int text_glyph_width(const TextRes *t, uint8_t c) { return t->width[c]; }
const uint8_t *text_glyph_mask(const TextRes *t, uint8_t c) { return t->glyph[c]; }

int text_draw_glyph(const TextRes *t, uint8_t *surf, int stride, int x, int y, uint8_t c, int bg, int fg, int shadow)
{
    const uint8_t *m = t->glyph[c];
    int w = t->width[c], px, py;
    (void)bg;
    if (c == 0) return w;
    for (py = 0; py < GLYPH_H; py++)
        for (px = 0; px < GLYPH_W; px++) {
            uint8_t v = m[py * GLYPH_W + px];
            if (!v) continue;
            if (x + px >= 0 && x + px < stride && y + py >= 0 && y + py < MSG_H)
                surf[(y + py) * stride + x + px] = (uint8_t)(v == 1 ? fg : shadow);
        }
    return w;
}

void text_draw_dialogue(const TextRes *t, uint32_t *fb, const uint8_t *surf, int arrow)
{
    int x, y;
    for (y = 0; y < 48; y++)                                 /* white, then the frame */
        for (x = 0; x < 240; x++) {
            uint8_t c = t->frame[y][x];
            fb[(112 + y) * fb_stride + x] = c ? t->frame_pal[c] : t->pal[1];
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
