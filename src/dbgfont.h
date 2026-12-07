/* Drawing helpers for developer overlays (debug view, ember-edit): a 5x7 font (ASCII, German letters; UTF-8), filled and blended
 * rectangles. Pixels are 0xAABBGGRR (R in the low byte), like the game's frame buffer. */
#ifndef DBGFONT_H
#define DBGFONT_H
#include <stdint.h>

typedef struct { uint32_t *px; int w, h, stride; } Surf;

#define RGB(r, g, b) (0xFF000000u | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))

#define DBG_CW 6                       /* advance and line height at scale 1 */
#define DBG_CH 9

int  dbg_text(Surf *s, int x, int y, int scale, uint32_t col, const char *t);          /* returns the end x */
int  dbg_textf(Surf *s, int x, int y, int scale, uint32_t col, const char *fmt, ...);
int  dbg_text_shadow(Surf *s, int x, int y, int scale, uint32_t col, const char *t);   /* with a dark outline */
int  dbg_text_w(const char *t, int scale);
unsigned dbg_utf8(const char **t);                     /* next code point of UTF-8 text, advances t */
void dbg_fill(Surf *s, int x, int y, int w, int h, uint32_t col);
void dbg_blend(Surf *s, int x, int y, int w, int h, uint32_t col, int alpha);          /* alpha 0-255 */
void dbg_frame(Surf *s, int x, int y, int w, int h, uint32_t col);
#endif
