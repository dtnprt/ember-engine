/* gfx: optional picture improvements (see gfx.h). Everything here is own C code: the scalers (EPX/Scale2x/3x,
 * sharp bilinear), the colour correction, the effects and the texture packs (PNG via png.c's own inflate).
 * The frontend only shows the finished picture. */
#include "gfx.h"
#include "png.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif

int gfx_opt[GO_COUNT] = { GV_GBA, GS_SMOOTH };      /* sharp bilinear: even pixels at any window size */
int gfx_dirty;
int gfx_hour = -1;
GfxFx gfx_fx;
uint8_t gfx_tmask[VIEW_MAX_W * VIEW_MAX_H];
uint8_t gfx_lmask[240 * 160];

/* ---- options --------------------------------------------------------------------------------- */

static const char *const opt_key[GO_COUNT] = { "view", "scaling", "filter", "color", "hdtext", "daynight", "softlight", "weather", "smooth", "texpack", "dump" };
static const int opt_n[GO_COUNT] = { 6, 3, 6, 2, 2, 2, 2, 2, 2, 2, 2 };
static const char *const opt_val[3][6] = { { "gba", "4:3", "16:9", "480x270", "640x360", "auto" }, { "fill", "integer", "smooth" }, { "none", "scale2x", "scale3x", "scale4x", "scanlines", "lcd" } };
static const char *const name_de[GO_COUNT] = { "ANSICHT", "SKALIERUNG", "FILTER", "FARBKORREKTUR", "GLATTE SCHRIFT", "TAG/NACHT", "WEICHES LICHT", "WETTER", "WEICHE BLENDEN", "TEXTURPAKET", "TEXTUREN SICHERN" };
static const char *const name_en[GO_COUNT] = { "VIEW", "SCALING", "FILTER", "COLOR FIX", "SMOOTH TEXT", "DAY/NIGHT", "SOFT LIGHT", "WEATHER", "SMOOTH FADES", "TEXTURE PACK", "DUMP TEXTURES" };
static const char *const val_de[3][6] = { { "GBA", "4:3", "16:9", "480X270", "640X360", "AUTO" }, { "FÜLLEN", "GANZZAHLIG", "WEICH" }, { "AUS", "SCALE2X", "SCALE3X", "SCALE4X", "SCANLINES", "LCD" } };
static const char *const val_en[3][6] = { { "GBA", "4:3", "16:9", "480X270", "640X360", "AUTO" }, { "FILL", "INTEGER", "SMOOTH" }, { "OFF", "SCALE2X", "SCALE3X", "SCALE4X", "SCANLINES", "LCD" } };

static int win_w = 16, win_h = 9;

void gfx_apply_view(void)
{
    static const int vw[5] = { 240, 320, 424, 480, 640 }, vh[5] = { 160, 240, 240, 270, 360 };
    int v = gfx_opt[GO_VIEW] >= 0 && gfx_opt[GO_VIEW] <= GV_AUTO ? gfx_opt[GO_VIEW] : 0;
    if (v == GV_AUTO) {                                     /* 240 high, the window's shape, even width */
        int w = (int)((long)240 * win_w / (win_h > 0 ? win_h : 1)) & ~1;
        view_w = w < 240 ? 240 : w > VIEW_MAX_W ? VIEW_MAX_W : w; view_h = 240;
    } else { view_w = vw[v]; view_h = vh[v]; }
    fb_stride = view_w;
}

void gfx_window(int w, int h)
{
    if (w < 1 || h < 1 || (w == win_w && h == win_h)) return;
    win_w = w; win_h = h;
    if (gfx_opt[GO_VIEW] == GV_AUTO) gfx_apply_view();
}

int gfx_set(const char *key, const char *val)
{
    int i, j;
    if (!strcmp(key, "hour")) { gfx_hour = atoi(val); return 0; }
    for (i = 0; i < GO_COUNT; i++) {
        if (strcmp(key, opt_key[i])) continue;
        if (i < 3) for (j = 0; j < opt_n[i]; j++) if (!strcmp(val, opt_val[i][j])) { gfx_opt[i] = j; goto ok; }
        if (!strcmp(val, "on") || !strcmp(val, "yes")) { gfx_opt[i] = 1; goto ok; }
        if (!strcmp(val, "off") || !strcmp(val, "no")) { gfx_opt[i] = 0; goto ok; }
        if (val[0] >= '0' && val[0] <= '9' && atoi(val) < opt_n[i]) { gfx_opt[i] = atoi(val); goto ok; }
        return -1;
    ok:
        if (i == GO_VIEW) gfx_apply_view();
        return 0;
    }
    return -1;
}

int gfx_load(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *e;
        if (line[0] == '#' || !eq) continue;
        *eq = 0;
        for (e = eq + 1; *e && *e != '\n' && *e != '\r' && *e != ' '; e++) {}
        *e = 0;
        gfx_set(line, eq + 1);
    }
    fclose(f);
    return 0;
}

int gfx_save(const char *path)
{
    FILE *f = fopen(path, "w");
    int i;
    if (!f) return -1;
    fprintf(f, "# ember-engine picture options\n");
    for (i = 0; i < GO_COUNT; i++)
        if (i < 3) fprintf(f, "%s=%s\n", opt_key[i], opt_val[i][gfx_opt[i]]);
        else fprintf(f, "%s=%s\n", opt_key[i], gfx_opt[i] ? "on" : "off");
    gfx_dirty = 0;
    return fclose(f);
}

const char *gfx_opt_name(int i, int de) { return de ? name_de[i] : name_en[i]; }
const char *gfx_opt_value(int i, int de)
{
    if (i < 3) return (de ? val_de : val_en)[i][gfx_opt[i]];
    return gfx_opt[i] ? (de ? "AN" : "ON") : (de ? "AUS" : "OFF");
}
void gfx_opt_step(int i, int dir)
{
    gfx_opt[i] = (gfx_opt[i] + dir + opt_n[i]) % opt_n[i];
    if (i == GO_VIEW) gfx_apply_view();
    gfx_dirty = 1;
}

/* ---- colour correction (GBA LCD, after byuu/higan) ------------------------------------------ */

static uint32_t *cc_lut;

static uint32_t cc(uint32_t c)
{
    if (!cc_lut) {
        int i;
        cc_lut = malloc(32768 * sizeof *cc_lut);
        if (!cc_lut) return c;
        for (i = 0; i < 32768; i++) {
            double lr = pow((i >> 10 & 31) / 31.0, 4.0), lg = pow((i >> 5 & 31) / 31.0, 4.0), lb = pow((i & 31) / 31.0, 4.0);
            double r = pow((0 * lb + 50 * lg + 255 * lr) / 255.0, 1 / 2.2) * (255.0 / 280.0) * 255.0;
            double g = pow((30 * lb + 230 * lg + 10 * lr) / 255.0, 1 / 2.2) * (255.0 / 280.0) * 255.0;
            double b = pow((220 * lb + 10 * lg + 50 * lr) / 255.0, 1 / 2.2) * (255.0 / 280.0) * 255.0;
            unsigned R = r > 255 ? 255 : (unsigned)r, G = g > 255 ? 255 : (unsigned)g, B = b > 255 ? 255 : (unsigned)b;
            cc_lut[i] = 0xFF000000u | B << 16 | G << 8 | R;
        }
    }
    return cc_lut[((c & 0xFF) >> 3) << 10 | ((c >> 8 & 0xFF) >> 3) << 5 | ((c >> 16 & 0xFF) >> 3)];
}

/* ---- per-frame recording ------------------------------------------------------------------- */

typedef struct { const uint8_t *idx; const uint32_t *pal; uint64_t hash; int16_t x, y; uint8_t w, h, hf, vf; } Rec;
enum { MAXREC = 32768, TEXN = 32768 };
static Rec rec[MAXREC];
static int nrec, rec_on, snap_ok;
static uint32_t snap[VIEW_MAX_W * VIEW_MAX_H];
static uint32_t *fb_base, *layer_base;
static char pack_dir[1024], dump_dir[1024];

typedef struct { uint64_t hash; uint8_t used, tried, dumped; uint32_t *img; int iw, ih; } Tex;
static Tex tex[TEXN];

void gfx_set_dir(const char *dir)
{
    snprintf(pack_dir, sizeof pack_dir, "%stextures/", dir);
    snprintf(dump_dir, sizeof dump_dir, "%stextures_dump/", dir);
}

static Tex *tex_get(uint64_t h)
{
    unsigned i = (unsigned)(h ^ h >> 29) & (TEXN - 1), n;
    for (n = 0; n < TEXN; n++, i = (i + 1) & (TEXN - 1)) {
        if (!tex[i].used) { tex[i].used = 1; tex[i].hash = h; return &tex[i]; }
        if (tex[i].hash == h) return &tex[i];
    }
    return NULL;
}

static void tex_name(char *out, size_t n, const char *dir, const Rec *r)
{
    snprintf(out, n, "%s%dx%d_%08x%08x.png", dir, r->w, r->h, (unsigned)(r->hash >> 32), (unsigned)r->hash);
}

int gfx_fx_off;
int gfx_world_fx(void) { return !gfx_fx_off && (gfx_opt[GO_TEXPACK] || gfx_opt[GO_DAYNIGHT] || gfx_opt[GO_SOFTLIGHT] || gfx_opt[GO_WEATHER] || gfx_opt[GO_SMOOTH]); }
int gfx_recording(void) { return rec_on; }

void gfx_frame_begin(uint32_t *fb, uint32_t *layer)
{
    fb_base = fb; layer_base = layer;
    memset(gfx_tmask, 0, sizeof gfx_tmask);
    memset(gfx_lmask, 0, sizeof gfx_lmask);
    memset(&gfx_fx, 0, sizeof gfx_fx);
    nrec = 0; snap_ok = 0;
    rec_on = gfx_opt[GO_TEXPACK] || gfx_opt[GO_DUMP];
}

void gfx_world_done(const uint32_t *fb)
{
    rec_on = 0;
    if (!gfx_world_fx()) return;
    memcpy(snap, fb, (size_t)view_w * view_h * sizeof *snap);
    snap_ok = 1; gfx_fx.world = 1;
}

void gfx_mark_text(const uint32_t *p)
{
    if (fb_base && p >= fb_base && p < fb_base + VIEW_MAX_W * VIEW_MAX_H) gfx_tmask[p - fb_base] = 1;
    else if (layer_base && p >= layer_base && p < layer_base + 240 * 160) gfx_lmask[p - layer_base] = 1;
}

void gfx_rec(const uint8_t *idx, int w, int h, const uint32_t *pal, int dx, int dy, int hf, int vf)
{
    Rec *r;
    uint64_t hs = 1469598103934665603ull;
    int i;
    if (!rec_on || nrec >= MAXREC || dx >= view_w || dy >= view_h || dx + w <= 0 || dy + h <= 0) return;
    r = &rec[nrec++];
    for (i = 0; i < w * h; i++) { hs ^= idx[i]; hs *= 1099511628211ull; }
    for (i = 1; i < 16; i++) { hs ^= pal[i] & 0xFFFFFF; hs *= 1099511628211ull; }
    r->idx = idx; r->pal = pal; r->hash = hs; r->x = (int16_t)dx; r->y = (int16_t)dy;
    r->w = (uint8_t)w; r->h = (uint8_t)h; r->hf = (uint8_t)hf; r->vf = (uint8_t)vf;
    if (gfx_opt[GO_DUMP]) {
        Tex *t = tex_get(hs);
        if (t && !t->dumped) {
            static uint32_t px[64 * 64];
            char path[1200];
            t->dumped = 1;
            if (w * h <= 64 * 64) {
                for (i = 0; i < w * h; i++) px[i] = idx[i] ? pal[idx[i]] | 0xFF000000u : 0;
                make_dir(dump_dir);
                tex_name(path, sizeof path, dump_dir, r);
                png_write_rgba(path, (const uint8_t *)px, (uint32_t)w, (uint32_t)h);
            }
        }
    }
}

static const Tex *tex_load(const Rec *r)
{
    Tex *t = tex_get(r->hash);
    if (!t) return NULL;
    if (!t->tried) {
        char path[1200]; uint32_t w, h;
        t->tried = 1;
        tex_name(path, sizeof path, pack_dir, r);
        t->img = (uint32_t *)png_read_rgba(path, &w, &h);
        t->iw = (int)w; t->ih = (int)h;
    }
    return t->img ? t : NULL;
}

/* ---- scalers ---------------------------------------------------------------------------------- */

static uint32_t *grow(uint32_t **buf, size_t *cap, size_t n)
{
    if (n > *cap) { free(*buf); *buf = malloc(n * sizeof **buf); *cap = *buf ? n : 0; }
    return *buf;
}

#define PX(s, w, h, x, y) (s)[((y) < 0 ? 0 : (y) >= (h) ? (h) - 1 : (y)) * (w) + ((x) < 0 ? 0 : (x) >= (w) ? (w) - 1 : (x))]

static void scale2x(const uint32_t *s, int w, int h, uint32_t *d)
{
    int x, y;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        uint32_t B = PX(s, w, h, x, y - 1), D = PX(s, w, h, x - 1, y), E = s[y * w + x], F = PX(s, w, h, x + 1, y), H = PX(s, w, h, x, y + 1);
        uint32_t *o = d + (size_t)(y * 2) * (w * 2) + x * 2;
        if (B != H && D != F) {
            o[0] = D == B ? D : E; o[1] = B == F ? F : E;
            o[w * 2] = D == H ? D : E; o[w * 2 + 1] = H == F ? F : E;
        } else { o[0] = o[1] = o[w * 2] = o[w * 2 + 1] = E; }
    }
}

static void scale3x(const uint32_t *s, int w, int h, uint32_t *d)
{
    int x, y, W = w * 3;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        uint32_t A = PX(s, w, h, x - 1, y - 1), B = PX(s, w, h, x, y - 1), C = PX(s, w, h, x + 1, y - 1);
        uint32_t D = PX(s, w, h, x - 1, y), E = s[y * w + x], F = PX(s, w, h, x + 1, y);
        uint32_t G = PX(s, w, h, x - 1, y + 1), H = PX(s, w, h, x, y + 1), I = PX(s, w, h, x + 1, y + 1);
        uint32_t *o = d + (size_t)(y * 3) * W + x * 3;
        if (B != H && D != F) {
            o[0] = D == B ? D : E;
            o[1] = (D == B && E != C) || (B == F && E != A) ? B : E;
            o[2] = B == F ? F : E;
            o[W] = (D == B && E != G) || (D == H && E != A) ? D : E;
            o[W + 1] = E;
            o[W + 2] = (B == F && E != I) || (H == F && E != C) ? F : E;
            o[2 * W] = D == H ? D : E;
            o[2 * W + 1] = (D == H && E != I) || (H == F && E != G) ? H : E;
            o[2 * W + 2] = H == F ? F : E;
        } else { o[0] = o[1] = o[2] = o[W] = o[W + 1] = o[W + 2] = o[2 * W] = o[2 * W + 1] = o[2 * W + 2] = E; }
    }
}

static void nearest(const uint32_t *s, int w, int h, uint32_t *d, int dw, int dh, int dstride)
{
    int x, y;
    static int *xs; static size_t xcap;
    if ((size_t)dw > xcap) { free(xs); xs = malloc((size_t)dw * sizeof *xs); xcap = xs ? (size_t)dw : 0; if (!xs) return; }
    for (x = 0; x < dw; x++) xs[x] = (int)((long)x * w / dw);
    for (y = 0; y < dh; y++) {
        const uint32_t *row = s + (size_t)((long)y * h / dh) * w;
        uint32_t *o = d + (size_t)y * dstride;
        for (x = 0; x < dw; x++) o[x] = row[xs[x]];
    }
}

static void bilinear(const uint32_t *s, int w, int h, uint32_t *d, int dw, int dh, int dstride)
{
    static int *tx; static size_t tcap;
    int x, y;
    if ((size_t)dw * 3 > tcap) { free(tx); tx = malloc((size_t)dw * 3 * sizeof *tx); tcap = tx ? (size_t)dw * 3 : 0; if (!tx) return; }
    for (x = 0; x < dw; x++) {                                  /* per column: left source pixel, right one, weight */
        long fx = ((2L * x + 1) * w * 256) / (2L * dw) - 128;
        int x0 = fx < 0 ? 0 : (int)(fx >> 8);
        tx[x * 3] = x0; tx[x * 3 + 1] = x0 + 1 < w ? x0 + 1 : w - 1; tx[x * 3 + 2] = fx < 0 ? 0 : (int)(fx & 255);
    }
    for (y = 0; y < dh; y++) {
        long fy = ((2L * y + 1) * h * 256) / (2L * dh) - 128;
        int y0 = fy < 0 ? 0 : (int)(fy >> 8), wy = fy < 0 ? 0 : (int)(fy & 255), y1 = y0 + 1 < h ? y0 + 1 : h - 1;
        const uint32_t *r0 = s + (size_t)y0 * w, *r1 = s + (size_t)y1 * w;
        uint32_t *o = d + (size_t)y * dstride;
        for (x = 0; x < dw; x++) {
            const int *t = tx + x * 3;
            uint32_t a = r0[t[0]], b = r0[t[1]], c = r1[t[0]], e = r1[t[1]];
            int wx = t[2];
            if (a == b && c == e && a == c) { o[x] = a | 0xFF000000u; continue; }   /* inside a flat pixel */
            {
                uint32_t rb0 = ((a & 0xFF00FFu) * (uint32_t)(256 - wx) + (b & 0xFF00FFu) * (uint32_t)wx) >> 8 & 0xFF00FFu;
                uint32_t g0 = ((a & 0xFF00u) * (uint32_t)(256 - wx) + (b & 0xFF00u) * (uint32_t)wx) >> 8 & 0xFF00u;
                uint32_t rb1 = ((c & 0xFF00FFu) * (uint32_t)(256 - wx) + (e & 0xFF00FFu) * (uint32_t)wx) >> 8 & 0xFF00FFu;
                uint32_t g1 = ((c & 0xFF00u) * (uint32_t)(256 - wx) + (e & 0xFF00u) * (uint32_t)wx) >> 8 & 0xFF00u;
                o[x] = 0xFF000000u | ((rb0 * (uint32_t)(256 - wy) + rb1 * (uint32_t)wy) >> 8 & 0xFF00FFu)
                                   | ((g0 * (uint32_t)(256 - wy) + g1 * (uint32_t)wy) >> 8 & 0xFF00u);
            }
        }
    }
}

static uint32_t mix(uint32_t a, uint32_t b, int t)          /* t/256 of b over a */
{
    uint32_t o = 0xFF000000u;
    int sh;
    for (sh = 0; sh < 24; sh += 8) o |= (uint32_t)(((int)(a >> sh & 255) * (256 - t) + (int)(b >> sh & 255) * t) >> 8) << sh;
    return o;
}

static uint32_t mul(uint32_t c, int r, int g, int b)        /* channel factors /256 */
{
    unsigned R = (c & 255) * (unsigned)r >> 8, G = (c >> 8 & 255) * (unsigned)g >> 8, B = (c >> 16 & 255) * (unsigned)b >> 8;
    return 0xFF000000u | (B > 255 ? 255 : B) << 16 | (G > 255 ? 255 : G) << 8 | (R > 255 ? 255 : R);
}

/* ---- effects ---------------------------------------------------------------------------------- */

static uint32_t hash32(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }

static int noise(int x, int y, int cell)                    /* smooth value noise 0..255 */
{
    int cx = (x < 0 ? x - cell + 1 : x) / cell, cy = (y < 0 ? y - cell + 1 : y) / cell;
    int fx = x - cx * cell, fy = y - cy * cell;
    int a = hash32((uint32_t)cx * 73856093u ^ (uint32_t)cy * 19349663u) & 255, b = hash32((uint32_t)(cx + 1) * 73856093u ^ (uint32_t)cy * 19349663u) & 255;
    int c = hash32((uint32_t)cx * 73856093u ^ (uint32_t)(cy + 1) * 19349663u) & 255, d = hash32((uint32_t)(cx + 1) * 73856093u ^ (uint32_t)(cy + 1) * 19349663u) & 255;
    int sx = fx * fx * (3 * cell - 2 * fx) * 256 / (cell * cell * cell), sy = fy * fy * (3 * cell - 2 * fy) * 256 / (cell * cell * cell);
    int t = a * (256 - sx) + b * sx, u = c * (256 - sx) + d * sx;
    return (t * (256 - sy) + u * sy) >> 16;
}

static void daynight_tint(int *r, int *g, int *b)
{
    static const float key[][4] = { { 0, .42f, .48f, .78f }, { 4.5f, .45f, .5f, .8f }, { 6.5f, 1.f, .86f, .8f }, { 8.5f, 1, 1, 1 },
                                    { 17, 1, 1, 1 }, { 19, 1.f, .8f, .64f }, { 21, .5f, .54f, .8f }, { 24, .42f, .48f, .78f } };
    float h;
    int i;
    if (gfx_hour >= 0) h = (float)(gfx_hour % 24);
    else { time_t t = time(NULL); struct tm *lt = localtime(&t); h = lt ? (float)lt->tm_hour + (float)lt->tm_min / 60.f : 12.f; }
    for (i = 0; key[i + 1][0] < h; i++) {}
    {
        float f = (h - key[i][0]) / (key[i + 1][0] - key[i][0]);
        *r = (int)(256 * (key[i][1] + (key[i + 1][1] - key[i][1]) * f));
        *g = (int)(256 * (key[i][2] + (key[i + 1][2] - key[i][2]) * f));
        *b = (int)(256 * (key[i][3] + (key[i + 1][3] - key[i][3]) * f));
    }
}

/* Field effects on the k-times picture: only on pixels that still show the field (wm). */
static void world_effects(uint32_t *big, int w, int h, int k, const uint8_t *wm)
{
    int W = w * k, H = h * k, x, y, tr = 256, tg = 256, tb = 256, wt = gfx_opt[GO_WEATHER] ? gfx_fx.weather : 0;
    int fog = wt == 6 || wt == 9, shade = wt == 11;
    static uint8_t fogv[VIEW_MAX_W * VIEW_MAX_H];
    if (gfx_opt[GO_DAYNIGHT] && gfx_fx.outdoor) daynight_tint(&tr, &tg, &tb);
    if (shade) { tr = tr * 200 >> 8; tg = tg * 205 >> 8; tb = tb * 225 >> 8; }
    if (fog) {
        int ox = gfx_fx.camx + gfx_fx.frame / 3, oy = gfx_fx.camy + (wt == 9 ? gfx_fx.frame / 5 : 0);
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int n = noise(x + ox, y + oy, 48) * 2 / 3 + noise(x + ox * 2 + 1000, y + oy, 20) / 3;
            n = (n - 90) * 2; fogv[y * w + x] = (uint8_t)(n < 0 ? 0 : n > 150 ? 150 : n);
        }
    }
    for (y = 0; y < H; y++) {
        uint32_t *row = big + (size_t)y * W;
        for (x = 0; x < W; x++) {
            int i = (y / k) * w + x / k;
            uint32_t c;
            if (!wm[i]) continue;
            c = row[x];
            if (tr != 256 || tg != 256 || tb != 256) c = mul(c, tr, tg, tb);
            if (fog) c = mix(c, 0xFFE8E8E8u, fogv[i]);
            if (gfx_opt[GO_SOFTLIGHT] && gfx_fx.dark) {
                float dx = (float)x / k - gfx_fx.dark_x, dy = (float)y / k - gfx_fx.dark_y, d = sqrtf(dx * dx + dy * dy), r = (float)gfx_fx.dark_r;
                float f = (d - r * 0.55f) / (r * 0.85f);
                if (f >= 1) c = 0xFF000000u;
                else if (f > 0) { int l = (int)(256 * (1 - f * f * (3 - 2 * f))); c = mul(c, l, l, l); }
            }
            row[x] = c;
        }
    }
    if (wt == 3 || wt == 5 || wt == 13 || wt == 4 || wt == 7 || wt == 8) {     /* particles, anchored to the world */
        int n = wt == 13 ? 260 : wt == 4 || wt == 7 ? 120 : 160, i;
        for (i = 0; i < n; i++) {
            uint32_t s = hash32((uint32_t)i * 2654435761u);
            int sp = wt == 4 || wt == 7 ? 1 : 6, vx = wt == 8 ? 7 : wt == 4 || wt == 7 ? 0 : -2;
            int px = (int)(s % 1024u) - gfx_fx.camx + gfx_fx.frame * vx / (sp > 1 ? 1 : 2), py = (int)(s >> 10 & 1023u) - gfx_fx.camy + gfx_fx.frame * sp / (sp > 1 ? 1 : 2);
            if (wt == 4 || wt == 7) px += (int)(4 * sinf((float)(gfx_fx.frame + (int)(s & 255)) / 20.f));
            px = ((px % w) + w) % w; py = ((py % h) + h) % h;
            if (wt == 4 || wt == 7) {                       /* snow / ash flakes */
                int a, b, sz = k + k / 2;
                uint32_t col = wt == 4 ? 0xFFFFFFFFu : 0xFF707070u;
                for (b = 0; b < sz; b++) for (a = 0; a < sz; a++) {
                    int X = px * k + a, Y = py * k + b;
                    if (X < W && Y < H && wm[(Y / k) * w + X / k]) big[(size_t)Y * W + X] = mix(big[(size_t)Y * W + X], col, 200);
                }
            } else {                                        /* rain / sand streaks */
                int len = (wt == 8 ? 5 : 7) * k, j, t;
                uint32_t col = wt == 8 ? 0xFF80B8D8u : 0xFFF0D0B0u;   /* sand (ABGR) : rain */
                for (j = 0; j < len; j++) for (t = 0; t < (k + 1) / 2; t++) {
                    int X = wt == 8 ? px * k + j : px * k - j * 2 / 6 + t, Y = wt == 8 ? py * k + t : py * k + j;
                    if (X >= 0 && X < W && Y < H && wm[(Y / k) * w + X / k]) big[(size_t)Y * W + X] = mix(big[(size_t)Y * W + X], col, 150);
                }
            }
        }
    }
}

/* Texture packs: draw the recorded field again at k times, with the replacement PNGs where there are any. */
static int replay(uint32_t *wbig, uint32_t *rnat, int w, int h, int k, int color)
{
    int i, used = 0, W = w * k, H = h * k;
    uint32_t clr = color ? cc(gfx_fx.clear) : gfx_fx.clear;
    for (i = 0; i < w * h; i++) rnat[i] = gfx_fx.clear;
    for (i = 0; i < W * H; i++) wbig[i] = clr;
    for (i = 0; i < nrec; i++) {
        const Rec *r = &rec[i];
        const Tex *t = gfx_opt[GO_TEXPACK] ? tex_load(r) : NULL;
        int x, y;
        for (y = 0; y < r->h; y++) for (x = 0; x < r->w; x++) {
            int X = r->x + x, Y = r->y + y;
            uint8_t c = r->idx[(r->vf ? r->h - 1 - y : y) * r->w + (r->hf ? r->w - 1 - x : x)];
            if (c && X >= 0 && Y >= 0 && X < w && Y < h) rnat[Y * w + X] = r->pal[c];
        }
        if (t) {
            int rw = r->w * k, rh = r->h * k;
            used = 1;
            for (y = 0; y < rh; y++) {
                int Y = r->y * k + y, sy = (r->vf ? rh - 1 - y : y) * t->ih / rh;
                if (Y < 0 || Y >= H) continue;
                for (x = 0; x < rw; x++) {
                    int X = r->x * k + x, sx = (r->hf ? rw - 1 - x : x) * t->iw / rw;
                    uint32_t p, a;
                    if (X < 0 || X >= W) continue;
                    p = t->img[sy * t->iw + sx]; a = p >> 24;
                    if (!a) continue;
                    if (color) p = cc(p) & 0xFFFFFF;
                    wbig[(size_t)Y * W + X] = a == 255 ? (p | 0xFF000000u) : mix(wbig[(size_t)Y * W + X], p, (int)a);
                }
            }
        } else {
            for (y = 0; y < r->h * k; y++) {
                int Y = r->y * k + y;
                if (Y < 0 || Y >= H) continue;
                for (x = 0; x < r->w * k; x++) {
                    int X = r->x * k + x;
                    uint8_t c = r->idx[(r->vf ? r->h - 1 - y / k : y / k) * r->w + (r->hf ? r->w - 1 - x / k : x / k)];
                    if (c && X >= 0 && X < W) wbig[(size_t)Y * W + X] = color ? cc(r->pal[c]) : r->pal[c];
                }
            }
        }
    }
    return used;
}

/* ---- the presenter ------------------------------------------------------------------------------ */

void gfx_present(const uint32_t *fb, int w, int h, uint32_t *out, int ow, int oh)
{
    static uint32_t *cbuf, *big, *tmp, *wbig, *s2, *s4; static size_t ccap, bcap, tcap, wcap, s2cap, s4cap;
    static uint32_t rnat[VIEW_MAX_W * VIEW_MAX_H];
    static uint8_t wm[VIEW_MAX_W * VIEW_MAX_H];
    const uint32_t *src = fb, *img;
    int dw, dh, dx, dy, f, k = 1, x, y, i, filt = gfx_opt[GO_FILTER], world = snap_ok && gfx_fx.world;
    int iw, ih;
    if (gfx_opt[GO_SCALING] == GS_INTEGER && ow >= w && oh >= h) {
        int n = ow / w < oh / h ? ow / w : oh / h;
        dw = w * n; dh = h * n;
    } else if ((long)ow * h > (long)oh * w) { dh = oh; dw = (int)((long)w * oh / h); }
    else { dw = ow; dh = (int)((long)h * ow / w); }
    dx = (ow - dw) / 2; dy = (oh - dh) / 2;
    f = dw / w < 1 ? 1 : dw / w > 6 ? 6 : dw / w;

    if (gfx_opt[GO_COLOR]) {                                    /* 1. colour correction on the GBA picture */
        if (!grow(&cbuf, &ccap, (size_t)w * h)) return;
        for (i = 0; i < w * h; i++) cbuf[i] = cc(fb[i]);
        src = cbuf;
    }
    if (filt != GF_NONE || gfx_opt[GO_HDTEXT] || gfx_opt[GO_SCALING] == GS_SMOOTH || (world && (gfx_opt[GO_TEXPACK] || gfx_opt[GO_SOFTLIGHT] || gfx_opt[GO_WEATHER])))
        k = f;
    if (filt == GF_SCALE2X) k = 2; else if (filt == GF_SCALE3X) k = 3; else if (filt == GF_SCALE4X) k = 4;
    else if ((filt == GF_SCANLINES || filt == GF_LCD) && k < 2) k = 2;
    if (gfx_opt[GO_HDTEXT] && k < 2) k = 2;
    iw = w * k; ih = h * k;
    if (!grow(&big, &bcap, (size_t)iw * ih)) return;

    /* 2. upscale: EPX for the pixel-art filters, else whole pixels */
    if (filt == GF_SCALE2X) scale2x(src, w, h, big);
    else if (filt == GF_SCALE3X) scale3x(src, w, h, big);
    else if (filt == GF_SCALE4X) { if (!grow(&tmp, &tcap, (size_t)w * h * 4)) return; scale2x(src, w, h, tmp); scale2x(tmp, w * 2, h * 2, big); }
    else if (k == 1) memcpy(big, src, (size_t)w * h * 4);
    else nearest(src, w, h, big, iw, ih, iw);
    if (gfx_opt[GO_HDTEXT] && filt != GF_SCALE2X && filt != GF_SCALE3X && filt != GF_SCALE4X) {   /* EPX only on text */
        const uint32_t *sm;
        int sk;
        if (!grow(&s2, &s2cap, (size_t)w * h * 4)) return;
        scale2x(src, w, h, s2); sm = s2; sk = 2;
        if (k >= 4) { if (!grow(&s4, &s4cap, (size_t)w * h * 16)) return; scale2x(s2, w * 2, h * 2, s4); sm = s4; sk = 4; }
        for (y = 0; y < ih; y++) for (x = 0; x < iw; x++)
            if (gfx_tmask[(y / k) * w + x / k]) big[(size_t)y * iw + x] = sm[(size_t)(y * sk / k) * (w * sk) + x * sk / k];
    }

    /* 3. the field: texture pack and effects */
    if (world) {
        for (i = 0; i < w * h; i++) wm[i] = fb[i] == snap[i];
        if (gfx_opt[GO_TEXPACK] && nrec) {
            if (!grow(&wbig, &wcap, (size_t)iw * ih)) return;
            if (replay(wbig, rnat, w, h, k, gfx_opt[GO_COLOR]))
                for (y = 0; y < ih; y++) for (x = 0; x < iw; x++) {
                    int n = (y / k) * w + x / k;
                    if (wm[n] && rnat[n] == snap[n]) big[(size_t)y * iw + x] = wbig[(size_t)y * iw + x];
                }
        }
        world_effects(big, w, h, k, wm);
    }
    if (gfx_fx.fade > 0) {                                      /* 4. fades the presenter took over */
        int t = gfx_fx.fade > 16 ? 256 : gfx_fx.fade * 16, l;
        if (gfx_opt[GO_SMOOTH]) t = t * t / 256 * (768 - 2 * t) / 256;
        l = 256 - t;
        for (i = 0; i < iw * ih; i++) big[i] = mul(big[i], l, l, l);
    }
    if ((filt == GF_SCANLINES || filt == GF_LCD) && k >= 2)     /* 5. display masks */
        for (y = 0; y < ih; y++) for (x = 0; x < iw; x++) {
            int edge = y % k == k - 1 || (filt == GF_LCD && x % k == k - 1);
            if (edge) big[(size_t)y * iw + x] = mul(big[(size_t)y * iw + x], filt == GF_LCD ? 180 : 150, filt == GF_LCD ? 180 : 150, filt == GF_LCD ? 180 : 150);
        }

    /* 6. to the window: black border, then whole pixels or (sharp) bilinear */
    for (y = 0; y < oh; y++) {
        uint32_t *o = out + (size_t)y * ow;
        if (y < dy || y >= dy + dh) { memset(o, 0, (size_t)ow * 4); continue; }
        for (x = 0; x < dx; x++) o[x] = 0xFF000000u;
        for (x = dx + dw; x < ow; x++) o[x] = 0xFF000000u;
    }
    img = big;
    if (dw == iw && dh == ih) for (y = 0; y < dh; y++) memcpy(out + (size_t)(dy + y) * ow + dx, img + (size_t)y * iw, (size_t)dw * 4);
    else if ((dw % iw == 0 && dh % ih == 0) || (k == 1 && gfx_opt[GO_SCALING] != GS_SMOOTH)) nearest(img, iw, ih, out + (size_t)dy * ow + dx, dw, dh, ow);
    else bilinear(img, iw, ih, out + (size_t)dy * ow + dx, dw, dh, ow);
}
