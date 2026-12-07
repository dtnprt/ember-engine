/* ZIP reading and writing for game packs: stored (0) and deflated (8) entries, names in UTF-8. The reader
 * keeps the file open and reads entries on demand, so a pack needs no more memory than what is loaded. */
#include "zip.h"
#include "deflate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *name; uint32_t off, csize, usize, crc; uint16_t method; } Entry;
struct Zip { FILE *f; Entry *e; int n; };

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int by_name(const void *a, const void *b) { return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name); }

Zip *zip_open(const char *path)
{
    Zip *z;
    uint8_t tail[22 + 65535], *cd = NULL;
    long size, back, i;
    uint32_t cd_off, cd_size, pos;
    int n, k;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); size = ftell(f);
    back = size < (long)sizeof tail ? size : (long)sizeof tail;
    if (back < 22 || fseek(f, size - back, SEEK_SET) || fread(tail, 1, (size_t)back, f) != (size_t)back) { fclose(f); return NULL; }
    for (i = back - 22; i >= 0; i--) if (le32(tail + i) == 0x06054b50u) break;     /* end of central directory */
    if (i < 0) { fclose(f); return NULL; }
    n = le16(tail + i + 10); cd_size = le32(tail + i + 12); cd_off = le32(tail + i + 16);
    if ((long)cd_off + (long)cd_size > size || !(cd = malloc(cd_size + 1)) || fseek(f, (long)cd_off, SEEK_SET) ||
        fread(cd, 1, cd_size, f) != cd_size) { free(cd); fclose(f); return NULL; }
    z = calloc(1, sizeof *z);
    if (!z || !(z->e = calloc((size_t)n + 1, sizeof *z->e))) { free(z); free(cd); fclose(f); return NULL; }
    z->f = f;
    for (k = 0, pos = 0; k < n && pos + 46 <= cd_size; k++) {
        const uint8_t *h = cd + pos;
        uint16_t nl = le16(h + 28), xl = le16(h + 30), cl = le16(h + 32);
        Entry *e;
        if (le32(h) != 0x02014b50u || pos + 46 + nl > cd_size) break;
        e = &z->e[z->n];
        if (!(e->name = malloc((size_t)nl + 1))) break;
        memcpy(e->name, h + 46, nl); e->name[nl] = 0;
        e->method = le16(h + 10); e->crc = le32(h + 16); e->csize = le32(h + 20); e->usize = le32(h + 24); e->off = le32(h + 42);
        if (nl && e->name[nl - 1] == '/') free(e->name); else z->n++;             /* folders */
        pos += 46u + nl + xl + cl;
    }
    free(cd);
    qsort(z->e, (size_t)z->n, sizeof *z->e, by_name);
    return z;
}

void zip_close(Zip *z)
{
    int i;
    if (!z) return;
    for (i = 0; i < z->n; i++) free(z->e[i].name);
    free(z->e);
    if (z->f) fclose(z->f);
    free(z);
}

int zip_count(const Zip *z) { return z->n; }
const char *zip_name(const Zip *z, int i) { return i >= 0 && i < z->n ? z->e[i].name : NULL; }

uint8_t *zip_read(Zip *z, const char *name, size_t *len)
{
    Entry key, *e;
    uint8_t h[30], *c, *d = NULL;
    size_t dl = 0;
    key.name = (char *)name;
    if (!z || !(e = bsearch(&key, z->e, (size_t)z->n, sizeof *z->e, by_name))) return NULL;
    if (fseek(z->f, (long)e->off, SEEK_SET) || fread(h, 1, 30, z->f) != 30 || le32(h) != 0x04034b50u) return NULL;
    if (fseek(z->f, (long)e->off + 30 + le16(h + 26) + le16(h + 28), SEEK_SET)) return NULL;
    if (!(c = malloc(e->csize + 1)) || fread(c, 1, e->csize, z->f) != e->csize) { free(c); return NULL; }
    if (e->method == 0) { d = c; dl = e->csize; }
    else if (e->method == 8) { if (inflate_raw(c, e->csize, &d, &dl)) d = NULL; free(c); }
    else free(c);
    if (!d || dl != e->usize || crc32_of(d, dl) != e->crc) { free(d); return NULL; }
    *len = dl;
    return d;
}

/* ---- writing ---------------------------------------------------------------------------- */

struct ZipWriter { FILE *f; uint8_t *cd; size_t cdn, cdcap; int n, err; uint32_t pos; };

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

ZipWriter *zip_create(const char *path)
{
    ZipWriter *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    if (!(w->f = fopen(path, "wb"))) { free(w); return NULL; }
    return w;
}

static int add_entry(ZipWriter *w, const char *name, unsigned method, uint32_t crc, const uint8_t *body, uint32_t bl, uint32_t len)
{
    uint8_t h[46];
    size_t nl = strlen(name);
    if (w->err || nl > 0xFFFF) return w->err = -1;
    memset(h, 0, sizeof h);                                    /* local header */
    put32(h, 0x04034b50u); put16(h + 4, 20); put16(h + 6, 0x0800); put16(h + 8, method);
    put16(h + 10, 0); put16(h + 12, 0x21);                     /* 1980-01-01 00:00: reproducible packs */
    put32(h + 14, crc); put32(h + 18, bl); put32(h + 22, len); put16(h + 26, (unsigned)nl);
    if (fwrite(h, 1, 30, w->f) != 30 || fwrite(name, 1, nl, w->f) != nl || (bl && fwrite(body, 1, bl, w->f) != bl)) w->err = -1;
    if (w->cdn + 46 + nl > w->cdcap) {                         /* central directory entry */
        size_t nc = w->cdcap ? w->cdcap * 2 : 65536;
        uint8_t *nb;
        while (nc < w->cdn + 46 + nl) nc *= 2;
        if (!(nb = realloc(w->cd, nc))) return w->err = -1;
        w->cd = nb; w->cdcap = nc;
    }
    memset(h, 0, sizeof h);
    put32(h, 0x02014b50u); put16(h + 4, 20); put16(h + 6, 20); put16(h + 8, 0x0800); put16(h + 10, method);
    put16(h + 12, 0); put16(h + 14, 0x21); put32(h + 16, crc); put32(h + 20, bl); put32(h + 24, len);
    put16(h + 28, (unsigned)nl); put32(h + 42, w->pos);
    memcpy(w->cd + w->cdn, h, 46); memcpy(w->cd + w->cdn + 46, name, nl);
    w->cdn += 46 + nl; w->n++;
    w->pos += 30u + (uint32_t)nl + bl;
    return w->err;
}

int zip_add(ZipWriter *w, const char *name, const uint8_t *data, size_t len)
{
    uint8_t *z = NULL;
    size_t zl = 0;
    int r;
    if (len > 0x7FFFFFFFu) return w->err = -1;
    if (len > 64 && !deflate_raw(data, len, &z, &zl) && zl < len)
        r = add_entry(w, name, 8, crc32_of(data, len), z, (uint32_t)zl, (uint32_t)len);
    else r = add_entry(w, name, 0, crc32_of(data, len), data, (uint32_t)len, (uint32_t)len);
    free(z);
    return r;
}

int zip_copy(ZipWriter *w, Zip *z, const char *name)
{
    Entry key, *e;
    uint8_t h[30], *c;
    int r;
    key.name = (char *)name;
    if (!z || !(e = bsearch(&key, z->e, (size_t)z->n, sizeof *z->e, by_name))) return w->err = -1;
    if (fseek(z->f, (long)e->off, SEEK_SET) || fread(h, 1, 30, z->f) != 30 || le32(h) != 0x04034b50u ||
        fseek(z->f, (long)e->off + 30 + le16(h + 26) + le16(h + 28), SEEK_SET)) return w->err = -1;
    if (!(c = malloc(e->csize + 1)) || fread(c, 1, e->csize, z->f) != e->csize) { free(c); return w->err = -1; }
    r = add_entry(w, e->name, e->method, e->crc, c, e->csize, e->usize);
    free(c);
    return r;
}

int zip_finish(ZipWriter *w)
{
    uint8_t e[22];
    int err;
    memset(e, 0, sizeof e);
    put32(e, 0x06054b50u); put16(e + 8, (unsigned)w->n); put16(e + 10, (unsigned)w->n);
    put32(e + 12, (uint32_t)w->cdn); put32(e + 16, w->pos);
    if (w->n > 0xFFFF || (w->cdn && fwrite(w->cd, 1, w->cdn, w->f) != w->cdn) || fwrite(e, 1, 22, w->f) != 22) w->err = -1;
    if (fclose(w->f)) w->err = -1;
    err = w->err;
    free(w->cd); free(w);
    return err ? -1 : 0;
}
