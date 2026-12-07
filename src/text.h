#ifndef TEXT_H
#define TEXT_H
#include "view.h"
#include "world.h"
#include <stdint.h>

/* Text resources read from the ROM: the Gen-3 normal font, the dialogue frame and its palette. */
typedef struct {
    const Rom *rom;
    uint32_t   glyphs, widths;      /* sFontNormalLatinGlyphs (2bpp, 64 bytes/glyph) and widths */
    uint8_t    frame_pix[20][64];   /* gMenuMessageWindow_Gfx expanded to 8bpp indices */
    uint32_t   pal[16];             /* text window palette 0 (RGBA) */
    int        rs;                  /* Ruby/Sapphire: 4bpp 8x16 font (15 = text, 14 = shadow), other frame */
    uint8_t    rs_frame[14][64];    /* RS gDialogueFrame_Gfx (14 tiles) */
    uint32_t   rs_fpal[16];         /* RS gFontDefaultPalette: the frame's palette */
    int        ok;
} TextRes;

#define MSG_X 16                    /* dialogue text area (pixels) */
#define MSG_Y 120
#define MSG_W 208
#define MSG_H 32

int  textres_load(TextRes *t, const World *w);
int  text_glyph_width(const TextRes *t, uint8_t c);
/* Draw glyph c into an 8bpp surface (palette indices 1=bg, 2=text, 3=shadow); returns the advance. */
int  text_draw_glyph(const TextRes *t, uint8_t *surf, int stride, int x, int y, uint8_t c, int bg, int fg, int shadow);
/* Draw the dialogue frame over the lower part of fb. `surf` is the MSG_W x MSG_H text surface. */
void text_draw_dialogue(const TextRes *t, uint32_t *fb, const uint8_t *surf, int arrow);
/* Encode ASCII/Latin-1-ish text into Gen-3 bytes (letters, digits, space, a few symbols). Returns length. */
int  gen3_encode(const char *s, uint8_t *out, int max);
#endif
