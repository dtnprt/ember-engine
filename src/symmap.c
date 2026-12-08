#include "symmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char name[64]; uint32_t ref, tgt; char kind; } Entry;
struct SymMap { Entry *e; size_t n; int *hash; size_t hcap; int col; int *byoff; int byoff_col; };

static unsigned name_hash(const char *s) { unsigned h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }

SymMap *symmap_load(const char *path)
{
    FILE *f = fopen(path, "r");
    SymMap *m;
    size_t cap = 1024;
    char line[256];
    if (!f) return NULL;
    m = calloc(1, sizeof *m);
    m->col = 1;
    m->e = malloc(cap * sizeof *m->e);
    while (fgets(line, sizeof line, f)) {
        Entry en; char kind; unsigned r, t; float c;
        if (line[0] == '#') continue;
        if (sscanf(line, "%63s %c %x %x %f", en.name, &kind, &r, &t, &c) != 5) continue;
        en.ref = r; en.tgt = t; en.kind = kind;
        if (m->n == cap) { cap *= 2; m->e = realloc(m->e, cap * sizeof *m->e); }
        m->e[m->n++] = en;
    }
    fclose(f);
    m->hcap = 1;                                              /* name index: first entry of each name wins */
    while (m->hcap < m->n * 2) m->hcap <<= 1;
    m->hash = malloc(m->hcap * sizeof *m->hash);
    if (m->hash) {
        size_t i;
        for (i = 0; i < m->hcap; i++) m->hash[i] = -1;
        for (i = 0; i < m->n; i++) {
            size_t h = name_hash(m->e[i].name) & (m->hcap - 1);
            while (m->hash[h] >= 0 && strcmp(m->e[m->hash[h]].name, m->e[i].name)) h = (h + 1) & (m->hcap - 1);
            if (m->hash[h] < 0) m->hash[h] = (int)i;
        }
    }
    return m;
}

static Entry *find(const SymMap *m, const char *name)
{
    size_t i;
    if (m->hash) {
        size_t h = name_hash(name) & (m->hcap - 1);
        while (m->hash[h] >= 0) {
            if (!strcmp(m->e[m->hash[h]].name, name)) return &m->e[m->hash[h]];
            h = (h + 1) & (m->hcap - 1);
        }
        return NULL;
    }
    for (i = 0; i < m->n; i++) if (!strcmp(m->e[i].name, name)) return &m->e[i];
    return NULL;
}

void symmap_free(SymMap *m) { if (m) { free(m->e); free(m->hash); free(m->byoff); free(m); } }

static const SymMap *sort_map;
static uint32_t off_of(const Entry *e) { return sort_map->col ? e->tgt : e->ref; }
static int by_off(const void *a, const void *b)
{
    uint32_t x = off_of(&sort_map->e[*(const int *)a]), y = off_of(&sort_map->e[*(const int *)b]);
    return x < y ? -1 : x > y ? 1 : *(const int *)a - *(const int *)b;
}

size_t symmap_count(const SymMap *m) { return m ? m->n : 0; }
const char *symmap_entry(const SymMap *m, size_t i, uint32_t *off)
{
    if (!m || i >= m->n) return NULL;
    *off = m->col ? m->e[i].tgt : m->e[i].ref;
    return m->e[i].name;
}

const char *symmap_name_at(SymMap *m, uint32_t off)
{
    size_t lo = 0, hi, i;
    if (!m->byoff || m->byoff_col != m->col) {
        free(m->byoff);
        if (!(m->byoff = malloc((m->n ? m->n : 1) * sizeof *m->byoff))) return NULL;
        for (i = 0; i < m->n; i++) m->byoff[i] = (int)i;
        sort_map = m; qsort(m->byoff, m->n, sizeof *m->byoff, by_off);
        m->byoff_col = m->col;
    }
    sort_map = m; hi = m->n;
    while (lo < hi) { size_t mid = (lo + hi) / 2; if (off_of(&m->e[m->byoff[mid]]) < off) lo = mid + 1; else hi = mid; }
    for (i = lo; i < m->n && off_of(&m->e[m->byoff[i]]) == off; i++) {
        const Entry *e = &m->e[m->byoff[i]];
        if (e->kind != 'T' && e->kind != 'A' && off && e->name[0] != '$') return e->name;    /* data/label names, not functions */
    }
    return NULL;
}

int symmap_lookup_col(const SymMap *m, const char *name, int col, uint32_t *off)
{
    const Entry *e = m ? find(m, name) : NULL;
    if (!e) return -1;
    *off = col ? e->tgt : e->ref;
    return 0;
}

int symmap_lookup(const SymMap *m, const char *name, uint32_t *off) { return m ? symmap_lookup_col(m, name, m->col, off) : -1; }
void symmap_column(SymMap *m, int col) { if (m) m->col = col; }

int symmap_set(SymMap *m, const char *name, uint32_t off)
{
    Entry *e = find(m, name);
    if (!e) return -1;
    if (m->col) e->tgt = off; else e->ref = off;
    return 0;
}

SymMap *symmap_open(const char *path, const Rom *rom)
{
    SymMap *m = NULL;
    const RomProfile *p = rom ? rom->profile : NULL;
    if (p && p->map) {
        char want[1200];
        const char *sl = strrchr(path, '/');
        size_t l = strlen(path);
        if (l && path[l - 1] == '/') snprintf(want, sizeof want, "%s%s", path, p->map);
        else if (!strstr(path, ".map")) snprintf(want, sizeof want, "%s/%s", path, p->map);
        else snprintf(want, sizeof want, "%.*s%s", sl ? (int)(sl - path + 1) : 0, path, p->map);
        if ((m = symmap_load(want))) { m->col = p->col; return m; }
    }
    if ((m = symmap_load(path)) && p) m->col = p->lang == LANG_DE;
    return m;
}

/* ---- ROM hacks (see tools/gen_refs.py) -------------------------------------------------------- */

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    static uint32_t t[256];
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    if (!t[1]) { uint32_t k, j; for (k = 0; k < 256; k++) { uint32_t v = k; for (j = 0; j < 8; j++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; t[k] = v; } }
    for (i = 0; i < n; i++) c = t[(c ^ p[i]) & 255] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static char *read_line(FILE *f)                               /* whole line, any length (malloc'd) */
{
    size_t n = 0, cap = 256;
    char *b = malloc(cap);
    int c;
    if (!b) return NULL;
    while ((c = fgetc(f)) != EOF && c != '\n') {
        if (n + 1 == cap) { char *q = realloc(b, cap *= 2); if (!q) { free(b); return NULL; } b = q; }
        b[n++] = (char)c;
    }
    if (c == EOF && !n) { free(b); return NULL; }
    b[n] = 0;
    return b;
}

int symmap_refs_match(const char *refs_path, const uint8_t *rom, size_t size)
{
    FILE *f = fopen(refs_path, "r");
    char *l;
    int same = 0, total = 0;
    if (!f) return 0;
    while ((l = read_line(f))) {
        if (!strncmp(l, "chunk ", 6)) {
            char *p = l + 6, *e;
            unsigned long bs = strtoul(p, &e, 10);
            size_t at = 0;
            for (p = e; *p; at += bs) {
                unsigned long crc = strtoul(p, &e, 16);
                if (e == p) break;
                p = e;
                total++;
                if (at + bs <= size && crc32_of(rom + at, bs) == crc) same++;
            }
        }
        free(l);
    }
    fclose(f);
    return total ? same * 1000 / total : 0;
}

int symmap_follow_refs(SymMap *m, const char *refs_path, const uint8_t *rom, size_t size, int verbose)
{
    FILE *f = fopen(refs_path, "r");
    char *l;
    int moved = 0;
    if (!f) return -1;
    while ((l = read_line(f))) {
        char name[64], *p, *e;
        Entry *en;
        uint32_t want = 0; int n = 0, agree = 1;
        if (strncmp(l, "ref ", 4) || sscanf(l + 4, "%63s", name) != 1 || !(en = find(m, name))) { free(l); continue; }
        for (p = l + 4 + strlen(name); ; p = e) {
            unsigned long o = strtoul(p, &e, 16);
            uint32_t w;
            if (e == p) break;
            if (o + 4 > size) { agree = 0; break; }
            w = rom[o] | rom[o + 1] << 8 | rom[o + 2] << 16 | (uint32_t)rom[o + 3] << 24;
            if (n++ == 0) want = w; else if (w != want) agree = 0;
        }
        /* every code reference must point at the same new place inside the ROM */
        if (n && agree && (want >> 24) == 8 && (want & 0xFFFFFF) < size && (want & 0xFFFFFF) != en->ref) {
            if (verbose) printf("  hack moved %s: %06x -> %06x\n", name, (unsigned)en->ref, (unsigned)(want & 0xFFFFFF));
            en->ref = want & 0xFFFFFF;
            moved++;
        }
        free(l);
    }
    fclose(f);
    return moved;
}
