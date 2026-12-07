#ifndef TEXT_H
#define TEXT_H
#include "view.h"
#include "world.h"
#include <stdint.h>

/* Text resources: the font and the dialogue frame, in a game-independent form (decoded from the ROM or read
   from a pack). */
#define GLYPH_W 16
#define GLYPH_H 14
typedef struct {
    uint8_t    glyph[256][GLYPH_W * GLYPH_H];   /* 0 empty, 1 text, 2 shadow; already cut to the glyph's width */
    uint8_t    width[256];
    uint8_t    frame[48][240];      /* dialogue frame over screen rows 112-159: palette indices, 0 = not drawn */
    uint32_t   frame_pal[16];       /* the frame's palette (RGBA) */
    uint32_t   pal[16];             /* text colours: 1 background, 2 text, 3 shadow (RGBA) */
    int        ok;
} TextRes;

#define MSG_X 16                    /* dialogue text area (pixels) */
#define MSG_Y 120
#define MSG_W 208
#define MSG_H 32

int  textres_load(TextRes *t, const World *w);
int  text_glyph_width(const TextRes *t, uint8_t c);
const uint8_t *text_glyph_mask(const TextRes *t, uint8_t c);   /* GLYPH_W x GLYPH_H */
/* Draw glyph c into an 8bpp surface (palette indices 1=bg, 2=text, 3=shadow); returns the advance. */
int  text_draw_glyph(const TextRes *t, uint8_t *surf, int stride, int x, int y, uint8_t c, int bg, int fg, int shadow);
/* Draw the dialogue frame over the lower part of fb. `surf` is the MSG_W x MSG_H text surface. */
void text_draw_dialogue(const TextRes *t, uint32_t *fb, const uint8_t *surf, int arrow);
/* Encode ASCII/Latin-1-ish text into Gen-3 bytes (letters, digits, space, a few symbols). Returns length. */
int  gen3_encode(const char *s, uint8_t *out, int max);
#endif
