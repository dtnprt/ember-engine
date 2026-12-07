/* The game selection at start: when several games are found (packs, pack folders, ROMs without a pack),
 * a menu in the style of the game's own menus lists them. The font is the first pack's; without any pack
 * the developer font stands in. No SDL here: main.c runs the loop. */
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700                      /* realpath */
#endif
#include "launcher.h"
#include "pack.h"
#include "dbgfont.h"
#include "rom.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

static int exists(const char *p) { struct stat st; return !stat(p, &st); }
static int is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }

static int has_ext(const char *name, const char *ext)
{
    size_t l = strlen(name), el = strlen(ext), k;
    if (l <= el) return 0;
    for (k = 0; k < el; k++) if (tolower((unsigned char)name[l - el + k]) != ext[k]) return 0;
    return 1;
}

static void canon(const char *p, char *out, size_t n)
{
#ifdef _WIN32
    if (!_fullpath(out, p, n)) snprintf(out, n, "%s", p);
#else
    char buf[4096];
    if (realpath(p, buf)) snprintf(out, n, "%.1023s", buf); else snprintf(out, n, "%s", p);
#endif
}

static int known(const LaunchEntry *e, int n, const char *path)
{
    char a[1200], b[1200];
    int i;
    canon(path, a, sizeof a);
    for (i = 0; i < n; i++) { canon(e[i].path, b, sizeof b); if (!strcmp(a, b)) return 1; }
    return 0;
}

static void base_name(const char *path, char *out, size_t n)
{
    const char *b = strrchr(path, '/'), *b2 = strrchr(path, '\\');
    if (b2 > b) b = b2;
    snprintf(out, n, "%s", b ? b + 1 : path);
}

static void sibling(const char *path, const char *ext, char *out, size_t n)
{
    const char *dot = strrchr(path, '.'), *sl = strrchr(path, '/');
    size_t l = dot && (!sl || dot > sl) ? (size_t)(dot - path) : strlen(path);
    snprintf(out, n, "%.*s%s", (int)(l < 1000 ? l : 1000), path, ext);
}

static void add(LaunchEntry *e, int *n, int max, const char *path, int rom)
{
    LaunchEntry *x;
    char save[1200], file[300];
    if (*n >= max || known(e, *n, path)) return;
    x = &e[*n];
    memset(x, 0, sizeof *x);
    snprintf(x->path, sizeof x->path, "%s", path);
    base_name(path, file, sizeof file);
    if (rom) {
        Rom r;
        const char *err;
        x->is_rom = 1;
        snprintf(x->name, sizeof x->name, "%.40s", file);
        { char *dot = strrchr(x->name, '.'); if (dot) *dot = 0; }
        if (!rom_load(&r, path, &err)) {                      /* a known ROM: its game's name */
            if (r.profile && r.profile->name) snprintf(x->name, sizeof x->name, "%.60s", r.profile->name);
            x->german = r.profile && strstr(r.profile->name, "(DE)") != NULL;
            rom_free(&r);
        }
    } else {
        const char *err;
        Pack *p = pack_open(path, &err);
        char lang[16];
        if (!p) return;                                        /* not a pack */
        pack_manifest_str(p, NULL, "name", x->name, sizeof x->name);
        if (!x->name[0]) snprintf(x->name, sizeof x->name, "%.40s", file);
        pack_manifest_str(p, NULL, "language", lang, sizeof lang);
        x->german = !strncmp(lang, "de", 2);
        pack_close(p);
        sibling(path, ".gba", x->rom, sizeof x->rom);
        if (!exists(x->rom)) x->rom[0] = 0;
    }
    snprintf(x->file, sizeof x->file, "%.60s", file);
    sibling(path, ".esav", save, sizeof save);
    x->has_save = exists(save);
    (*n)++;
}

static void scan_dir(LaunchEntry *e, int *n, int max, const char *dir, int roms)
{
    char path[1200];
#ifdef _WIN32
    struct _finddata_t fd;
    intptr_t h;
    snprintf(path, sizeof path, "%s*", dir);
    if ((h = _findfirst(path, &fd)) == -1) return;
    do {
        const char *name = fd.name;
#else
    DIR *d = opendir(dir[0] ? dir : ".");
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d))) {
        const char *name = de->d_name;
#endif
        if (name[0] == '.') continue;
        snprintf(path, sizeof path, "%s%s", dir, name);
        if (!roms && has_ext(name, ".ember")) add(e, n, max, path, 0);
        else if (!roms && is_dir(path)) {
            char m[1300];
            snprintf(m, sizeof m, "%s/manifest.lua", path);
            if (exists(m)) add(e, n, max, path, 0);
        } else if (roms && has_ext(name, ".gba")) {
            char pk[1200];
            sibling(path, ".ember", pk, sizeof pk);
            if (!known(e, *n, pk)) add(e, n, max, path, 1);   /* a ROM whose pack is not listed yet */
        }
#ifdef _WIN32
    } while (!_findnext(h, &fd));
    _findclose(h);
#else
    }
    closedir(d);
#endif
}

static int by_name(const void *a, const void *b)
{
    const LaunchEntry *x = a, *y = b;
    if (x->is_rom != y->is_rom) return x->is_rom - y->is_rom;
    return strcmp(x->name, y->name);
}

int launcher_scan(LaunchEntry *e, int max, const char *const *dirs, int ndirs)
{
    int n = 0, i;
    for (i = 0; i < ndirs; i++) scan_dir(e, &n, max, dirs[i], 0);   /* packs first: a ROM with a pack is one game */
    for (i = 0; i < ndirs; i++) scan_dir(e, &n, max, dirs[i], 1);
    qsort(e, (size_t)n, sizeof *e, by_name);
    return n;
}

int launcher_font(const LaunchEntry *e, int n, TextRes *font)
{
    int i;
    memset(font, 0, sizeof *font);
    for (i = 0; i < n; i++) {
        const char *err;
        Pack *p;
        if (e[i].is_rom || !(p = pack_open(e[i].path, &err))) continue;
        if (!pack_text(p, font)) font->ok = 1;
        pack_close(p);
        if (font->ok) return 0;
    }
    return -1;
}

/* ---- drawing (240 x 160) ---------------------------------------------------------------------------- */
static uint32_t c555(uint16_t c)
{
    uint32_t r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return 0xFF000000u | (b << 3 | b >> 2) << 16 | (g << 3 | g >> 2) << 8 | (r << 3 | r >> 2);
}

static void fill(uint32_t *fb, int x, int y, int w, int h, uint32_t c)
{
    int i, j;
    for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) if (i >= 0 && j >= 0 && i < LAUNCH_W && j < LAUNCH_H) fb[j * LAUNCH_W + i] = c;
}

/* a window like the game's: dark outline with cut corners, a light inner line, white inside */
static void window(uint32_t *fb, int x, int y, int w, int h)
{
    uint32_t out = c555(0x2D6B), in = c555(0x5EF7), bg = c555(0x7FFF);
    fill(fb, x + 2, y, w - 4, h, out); fill(fb, x, y + 2, w, h - 4, out);
    fill(fb, x + 1, y + 1, w - 2, h - 2, out);
    fill(fb, x + 2, y + 2, w - 4, h - 4, in);
    fill(fb, x + 3, y + 3, w - 6, h - 6, bg);
}

static int text(uint32_t *fb, const TextRes *f, int x, int y, const char *str, uint32_t fg, uint32_t sh)
{
    if (f && f->ok) {
        uint8_t enc[128];
        int n = gen3_encode(str, enc, sizeof enc), k, px, py;
        for (k = 0; k < n; k++) {
            const uint8_t *g = f->glyph[enc[k]];
            for (py = 0; py < GLYPH_H; py++)
                for (px = 0; px < GLYPH_W; px++) {
                    uint8_t c = g[py * GLYPH_W + px];
                    if (c && x + px < LAUNCH_W && y + py < LAUNCH_H) fb[(y + py) * LAUNCH_W + x + px] = c == 1 ? fg : sh;
                }
            x += f->width[enc[k]];
        }
        return x;
    } else {
        Surf s;
        s.px = fb; s.w = LAUNCH_W; s.h = LAUNCH_H; s.stride = LAUNCH_W;
        dbg_text(&s, x + 1, y + 4, 1, sh, str);
        dbg_text(&s, x, y + 3, 1, fg, str);
        return x + (int)strlen(str) * DBG_CW;
    }
}

void launcher_render(uint32_t *fb, const LaunchEntry *e, int n, int cur, const TextRes *font, int de)
{
    uint32_t fg = c555(0x318C), sh = c555(0x675A), dim = c555(0x4A52), cursor = c555(0x2108);
    int i, first, rows = 4, y;
    fill(fb, 0, 0, LAUNCH_W, LAUNCH_H, c555(0x7E51));
    window(fb, 4, 4, 232, 24);
    text(fb, font, 14, 9, de ? "SPIEL W\xC3\x84HLEN" : "CHOOSE A GAME", fg, sh);
    first = cur - rows + 1 < 0 ? 0 : cur - rows + 1;
    if (first > n - rows) first = n - rows < 0 ? 0 : n - rows;
    window(fb, 4, 32, 232, 124);
    for (i = first, y = 38; i < n && i < first + rows; i++, y += 29) {
        char sub[160];
        if (e[i].is_rom) snprintf(sub, sizeof sub, "%s", de ? "ROM, wird beim Start umgewandelt" : "ROM, converted when started");
        else snprintf(sub, sizeof sub, "%s%s", e[i].file, e[i].has_save ? (de ? "   Spielstand" : "   saved game") : "");
        if (i == cur) {                                        /* the game's cursor: a dark triangle */
            int k;
            for (k = 0; k < 5; k++) fill(fb, 12 + k, y + 4 + k, 1, 10 - 2 * k, cursor);
        }
        text(fb, font, 22, y, e[i].name, fg, sh);
        text(fb, font, 22, y + 13, sub, dim, c555(0x6F7B));     /* the second line in lighter shades */
    }
    if (first > 0) fill(fb, 226, 36, 4, 2, cursor);
    if (first + rows < n) fill(fb, 226, 150, 4, 2, cursor);
}
