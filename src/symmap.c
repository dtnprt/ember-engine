#include "symmap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char name[64]; uint32_t ref, tgt; } Entry;
struct SymMap { Entry *e; size_t n; };

SymMap *symmap_load(const char *path)
{
    FILE *f = fopen(path, "r");
    SymMap *m;
    size_t cap = 1024;
    char line[256];
    if (!f) return NULL;
    m = calloc(1, sizeof *m);
    m->e = malloc(cap * sizeof *m->e);
    while (fgets(line, sizeof line, f)) {
        Entry en; char kind; unsigned r, t; float c;
        if (line[0] == '#') continue;
        if (sscanf(line, "%63s %c %x %x %f", en.name, &kind, &r, &t, &c) != 5) continue;
        en.ref = r; en.tgt = t;
        if (m->n == cap) { cap *= 2; m->e = realloc(m->e, cap * sizeof *m->e); }
        m->e[m->n++] = en;
    }
    fclose(f);
    return m;
}

void symmap_free(SymMap *m) { if (m) { free(m->e); free(m); } }

int symmap_lookup(const SymMap *m, const char *name, int use_target, uint32_t *off)
{
    size_t i;
    for (i = 0; i < m->n; i++)
        if (!strcmp(m->e[i].name, name)) {
            *off = use_target ? m->e[i].tgt : m->e[i].ref;
            return 0;
        }
    return -1;
}
