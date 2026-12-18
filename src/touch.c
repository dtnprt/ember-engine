/* touch: on-screen buttons, see touch.h */
#include "touch.h"
#include "game.h"
#include <math.h>
#include <string.h>

enum { MAXF = 10 };
static struct { long id; int on; float x, y; } fing[MAXF];
static int shown;

/* The Switch has its own buttons: its touch screen never brings up the overlay (SDL reports touches there
   as finger events, which would otherwise show it like on Android). */
#ifdef __SWITCH__
void touch_show(int on) { (void)on; }
#else
void touch_show(int on) { shown = on; }
#endif
int  touch_shown(void) { return shown; }
void touch_reset(void) { memset(fing, 0, sizeof fing); }

void touch_finger(long id, int down, float x, float y)
{
    int i, free_slot = -1;
#ifdef __SWITCH__
    (void)id; (void)down; (void)x; (void)y;
    return;
#endif
    shown = 1;
    for (i = 0; i < MAXF; i++) {
        if (fing[i].on && fing[i].id == id) {
            if (down) { fing[i].x = x; fing[i].y = y; } else fing[i].on = 0;
            return;
        }
        if (!fing[i].on && free_slot < 0) free_slot = i;
    }
    if (down && free_slot >= 0) { fing[free_slot].on = 1; fing[free_slot].id = id; fing[free_slot].x = x; fing[free_slot].y = y; }
}

/* layout in pixels for a w x h window */
typedef struct { float u, dx, dy, dr, ax, ay, bx, by, br, sx, selx, sy, sw, sh; } Layout;
static Layout layout(int w, int h)
{
    Layout l;
    l.u = (float)(w < h ? w : h) / 10.0f;
    if (l.u > 90) l.u = 90;
    l.dr = 1.9f * l.u; l.dx = 0.6f * l.u + l.dr; l.dy = h - 0.9f * l.u - l.dr;
    l.br = 0.95f * l.u;
    l.ax = w - 0.6f * l.u - l.br; l.ay = h - 2.6f * l.u - l.br;
    l.bx = l.ax - 2.4f * l.u; l.by = l.ay + 1.3f * l.u;
    l.sw = 2.0f * l.u; l.sh = 0.6f * l.u;
    l.sx = w / 2.0f + 0.3f * l.u; l.selx = w / 2.0f - 0.3f * l.u - l.sw; l.sy = h - 0.3f * l.u - l.sh;
    return l;
}

static unsigned hit(const Layout *l, float x, float y)
{
    float ddx = x - l->dx, ddy = y - l->dy, d = sqrtf(ddx * ddx + ddy * ddy);
    unsigned b = 0;
    if (d < l->dr * 1.25f && d > l->dr * 0.18f) {           /* d-pad: 8 sectors, diagonals press two */
        double a = atan2((double)ddy, (double)ddx) * 180.0 / 3.14159265358979;   /* 0 = right, 90 = down */
        if (a > -67.5 && a < 67.5) b |= BTN_RIGHT;
        if (a > 22.5 && a < 157.5) b |= BTN_DOWN;
        if (a > 112.5 || a < -112.5) b |= BTN_LEFT;
        if (a < -22.5 && a > -157.5) b |= BTN_UP;
        return b;
    }
    if (hypotf(x - l->ax, y - l->ay) < l->br * 1.3f) return BTN_A;
    if (hypotf(x - l->bx, y - l->by) < l->br * 1.3f) return BTN_B;
    if (y > l->sy - l->sh && x > l->sx - l->u * 0.2f && x < l->sx + l->sw + l->u * 0.2f) return BTN_START;
    if (y > l->sy - l->sh && x > l->selx - l->u * 0.2f && x < l->selx + l->sw + l->u * 0.2f) return BTN_SELECT;
    return 0;
}

unsigned touch_buttons(int w, int h)
{
    Layout l = layout(w, h);
    unsigned b = 0;
    int i;
    if (!shown) return 0;
    for (i = 0; i < MAXF; i++) if (fing[i].on) b |= hit(&l, fing[i].x * w, fing[i].y * h);
    return b;
}

/* ---- drawing ------------------------------------------------------------------------------------- */

static void blend(uint32_t *p, uint32_t rgb, int a)       /* rgb = 0xBBGGRR, a = 0..255 */
{
    uint32_t d = *p, o = 0;
    int k;
    for (k = 0; k < 24; k += 8) {
        int s = (int)(rgb >> k & 255), t = (int)(d >> k & 255);
        o |= (uint32_t)(t + (s - t) * a / 255) << k;
    }
    *p = o | 0xFF000000u;
}
static void disc(uint32_t *buf, int w, int h, float cx, float cy, float r, float r_in, uint32_t rgb, int a)
{
    int x, y, x0 = (int)(cx - r - 1), x1 = (int)(cx + r + 1), y0 = (int)(cy - r - 1), y1 = (int)(cy + r + 1);
    for (y = y0 < 0 ? 0 : y0; y <= y1 && y < h; y++)
        for (x = x0 < 0 ? 0 : x0; x <= x1 && x < w; x++) {
            float d = hypotf(x + 0.5f - cx, y + 0.5f - cy), cov = r - d + 0.5f;
            if (r_in > 0) { float c2 = d - r_in + 0.5f; if (c2 < cov) cov = c2; }
            if (cov <= 0) continue;
            blend(&buf[y * w + x], rgb, cov >= 1 ? a : (int)(a * cov));
        }
}
static void rect(uint32_t *buf, int w, int h, float x0, float y0, float rw, float rh, uint32_t rgb, int a)
{
    int x, y;
    float rr = rh / 2;
    for (y = (int)y0; y < (int)(y0 + rh) && y < h; y++)
        for (x = (int)x0; x < (int)(x0 + rw) && x < w; x++) {
            float cx = x < x0 + rr ? x0 + rr : x > x0 + rw - rr ? x0 + rw - rr : (float)x;
            if (x < 0 || y < 0 || hypotf(x + 0.5f - cx, y + 0.5f - (y0 + rr)) > rr) continue;
            blend(&buf[y * w + x], rgb, a);
        }
}
static void tri(uint32_t *buf, int w, int h, float cx, float cy, float s, int dir, uint32_t rgb, int a)
{   /* filled triangle pointing in dir (0 up 1 down 2 left 3 right), size s */
    int x, y;
    for (y = (int)(cy - s); y <= (int)(cy + s); y++)
        for (x = (int)(cx - s); x <= (int)(cx + s); x++) {
            float u = (x + 0.5f - cx) / s, v = (y + 0.5f - cy) / s, along, across;
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            along = dir == 0 ? -v : dir == 1 ? v : dir == 2 ? -u : u;
            across = dir < 2 ? u : v;
            if (along > 0.5f || along < -0.5f || fabsf(across) > 0.5f - along) continue;
            blend(&buf[y * w + x], rgb, a);
        }
}
static const char *glyph(char c)                         /* 3x5 font for the labels */
{
    switch (c) {
    case 'A': return ".#." "#.#" "###" "#.#" "#.#";
    case 'B': return "##." "#.#" "##." "#.#" "##.";
    case 'S': return ".##" "#.." ".#." "..#" "##.";
    case 'T': return "###" ".#." ".#." ".#." ".#.";
    case 'R': return "##." "#.#" "##." "#.#" "#.#";
    case 'E': return "###" "#.." "##." "#.." "###";
    case 'L': return "#.." "#.." "#.." "#.." "###";
    case 'C': return ".##" "#.." "#.." "#.." ".##";
    default: return "...............";
    }
}
static void label(uint32_t *buf, int w, int h, float cx, float cy, float px, const char *s, uint32_t rgb, int a)
{
    int n = (int)strlen(s), i, gx, gy, p = (int)(px < 1 ? 1 : px);
    float x0 = cx - (n * 4 - 1) * p / 2.0f, y0 = cy - 2.5f * p;
    for (i = 0; i < n; i++) {
        const char *g = glyph(s[i]);
        for (gy = 0; gy < 5; gy++) for (gx = 0; gx < 3; gx++) {
            int k = gy * 3 + gx, x, y;
            if (k >= (int)strlen(g) || g[k] != '#') continue;
            for (y = 0; y < p; y++) for (x = 0; x < p; x++) {
                int X = (int)x0 + (i * 4 + gx) * p + x, Y = (int)y0 + gy * p + y;
                if (X >= 0 && Y >= 0 && X < w && Y < h) blend(&buf[Y * w + X], rgb, a);
            }
        }
    }
}

void touch_draw(uint32_t *buf, int w, int h, unsigned held)
{
    Layout l = layout(w, h);
    const uint32_t BG = 0x202020, FG = 0xF0F0F0, HOT = 0x2F8FFF;   /* 0xBBGGRR */
    float t = l.dr * 0.6f;
    if (!shown) return;
    disc(buf, w, h, l.dx, l.dy, l.dr, 0, BG, 90);
    disc(buf, w, h, l.dx, l.dy, l.dr, l.dr - l.u * 0.06f, FG, 110);
    tri(buf, w, h, l.dx, l.dy - t, l.u * 0.5f, 0, held & BTN_UP ? HOT : FG, 170);
    tri(buf, w, h, l.dx, l.dy + t, l.u * 0.5f, 1, held & BTN_DOWN ? HOT : FG, 170);
    tri(buf, w, h, l.dx - t, l.dy, l.u * 0.5f, 2, held & BTN_LEFT ? HOT : FG, 170);
    tri(buf, w, h, l.dx + t, l.dy, l.u * 0.5f, 3, held & BTN_RIGHT ? HOT : FG, 170);
    disc(buf, w, h, l.ax, l.ay, l.br, 0, held & BTN_A ? HOT : BG, 120);
    disc(buf, w, h, l.ax, l.ay, l.br, l.br - l.u * 0.06f, FG, 130);
    label(buf, w, h, l.ax, l.ay, l.u * 0.2f, "A", FG, 200);
    disc(buf, w, h, l.bx, l.by, l.br, 0, held & BTN_B ? HOT : BG, 120);
    disc(buf, w, h, l.bx, l.by, l.br, l.br - l.u * 0.06f, FG, 130);
    label(buf, w, h, l.bx, l.by, l.u * 0.2f, "B", FG, 200);
    rect(buf, w, h, l.selx, l.sy, l.sw, l.sh, held & BTN_SELECT ? HOT : BG, 120);
    label(buf, w, h, l.selx + l.sw / 2, l.sy + l.sh / 2, l.u * 0.07f, "SELECT", FG, 200);
    rect(buf, w, h, l.sx, l.sy, l.sw, l.sh, held & BTN_START ? HOT : BG, 120);
    label(buf, w, h, l.sx + l.sw / 2, l.sy + l.sh / 2, l.u * 0.07f, "START", FG, 200);
}
