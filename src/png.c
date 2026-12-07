#include "png.h"
#include "deflate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

typedef struct { uint8_t *b; size_t n, cap; int err; } Buf;

static void buf_put(Buf *o, const void *d, size_t n)
{
    if (o->err) return;
    if (o->n + n > o->cap) {
        size_t nc = o->cap ? o->cap : 4096;
        uint8_t *nb;
        while (nc < o->n + n) nc *= 2;
        if (!(nb = realloc(o->b, nc))) { o->err = 1; return; }
        o->b = nb; o->cap = nc;
    }
    if (n) memcpy(o->b + o->n, d, n);
    o->n += n;
}

static void chunk(Buf *o, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8], tail[4];
    uint32_t crc;
    be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    crc32_init();
    crc = crc32_update(0xFFFFFFFFu, hdr + 4, 4);
    crc = crc32_update(crc, data, len) ^ 0xFFFFFFFFu;
    be32(tail, crc);
    buf_put(o, hdr, 8); buf_put(o, data, len); buf_put(o, tail, 4);
}

/* encodes 8-bit samples: ctype 6 (RGBA, 4 bytes per pixel) or 3 (palette index, 1 byte per pixel) */
static uint8_t *png_encode(const uint8_t *px, uint32_t w, uint32_t h, int ctype, const uint8_t *plte, int nplte,
                           const uint8_t *trns, int ntrns, size_t *len)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    size_t bpp = ctype == 6 ? 4 : 1, raw_len = (size_t)(w * bpp + 1) * h, y, zl;
    uint8_t *raw, *z, ihdr[13];
    Buf o = {0};
    raw = malloc(raw_len ? raw_len : 1);
    if (!raw) return NULL;
    for (y = 0; y < h; y++) {
        raw[y * (w * bpp + 1)] = 0;
        memcpy(raw + y * (w * bpp + 1) + 1, px + (size_t)y * w * bpp, (size_t)w * bpp);
    }
    if (deflate_zlib(raw, raw_len, &z, &zl)) { free(raw); return NULL; }
    free(raw);
    be32(ihdr, w); be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = (uint8_t)ctype; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    buf_put(&o, sig, 8);
    chunk(&o, "IHDR", ihdr, 13);
    if (plte) chunk(&o, "PLTE", plte, (uint32_t)nplte * 3);
    if (trns) chunk(&o, "tRNS", trns, (uint32_t)ntrns);
    chunk(&o, "IDAT", z, (uint32_t)zl);
    chunk(&o, "IEND", NULL, 0);
    free(z);
    if (o.err) { free(o.b); return NULL; }
    *len = o.n;
    return o.b;
}

static int write_all(const char *path, uint8_t *d, size_t n)
{
    FILE *f;
    int ok;
    if (!d) return -1;
    f = fopen(path, "wb");
    ok = f && fwrite(d, 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
    free(d);
    return ok ? 0 : -1;
}

int png_write_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h)
{
    size_t n = 0;
    uint8_t *d = png_encode(rgba, w, h, 6, NULL, 0, NULL, 0, &n);   /* n is set by the call: not in one expression */
    return write_all(path, d, n);
}

uint8_t *png_encode_indexed(const uint8_t *idx, uint32_t w, uint32_t h, const uint32_t *pal, int npal, int transparent0, size_t *len)
{
    uint8_t plte[768], trns[1] = {0};
    int i;
    if (npal < 1 || npal > 256) return NULL;
    for (i = 0; i < npal; i++) { plte[i * 3] = pal[i] & 0xFF; plte[i * 3 + 1] = (pal[i] >> 8) & 0xFF; plte[i * 3 + 2] = (pal[i] >> 16) & 0xFF; }
    return png_encode(idx, w, h, 3, plte, npal, transparent0 ? trns : NULL, 1, len);
}

int png_write_indexed(const char *path, const uint8_t *idx, uint32_t w, uint32_t h, const uint32_t *pal, int npal, int transparent0)
{
    size_t n = 0;
    uint8_t *d = png_encode_indexed(idx, w, h, pal, npal, transparent0, &n);
    return write_all(path, d, n);
}

static uint32_t rd_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* decodes a PNG into 8-bit samples; indexed/grey images of 1, 2 or 4 bits are unpacked to one byte per pixel */
static uint8_t *png_decode_mem(const uint8_t *file, size_t fsize, uint32_t *w, uint32_t *h, int *ctype_out, uint8_t *plte, uint8_t *trns)
{
    uint8_t *idat = NULL, *raw = NULL, *img = NULL;
    size_t ilen = 0, rawlen = 0, pos = 8;
    uint32_t W = 0, H = 0, x, y;
    int depth = 0, ctype = 0, interlace = 0, ch, ok = 0;
    memset(trns, 255, 256); memset(plte, 0, 768);
    if (fsize < 8 || memcmp(file, "\x89PNG\r\n\x1a\n", 8)) goto done;
    idat = malloc(fsize);
    if (!idat) goto done;
    while (pos + 12 <= fsize) {
        uint32_t len = rd_be32(file + pos);
        const uint8_t *type = file + pos + 4, *d = file + pos + 8;
        if (pos + 12 + len > fsize) goto done;
        if (!memcmp(type, "IHDR", 4) && len >= 13) { W = rd_be32(d); H = rd_be32(d + 4); depth = d[8]; ctype = d[9]; interlace = d[12]; }
        else if (!memcmp(type, "PLTE", 4) && len <= 768) memcpy(plte, d, len);
        else if (!memcmp(type, "tRNS", 4) && len <= 256) memcpy(trns, d, len);
        else if (!memcmp(type, "IDAT", 4)) { memcpy(idat + ilen, d, len); ilen += len; }
        else if (!memcmp(type, "IEND", 4)) break;
        pos += 12 + len;
    }
    if (!W || !H || W > 16384 || H > 16384 || interlace) goto done;                     /* not interlaced */
    ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!ch || !(depth == 8 || ((ctype == 0 || ctype == 3) && (depth == 1 || depth == 2 || depth == 4)))) goto done;
    {
        size_t stride = ((size_t)W * (size_t)ch * (size_t)depth + 7) / 8, bpp = depth == 8 ? (size_t)ch : 1;
        uint8_t *prev, *cur;
        if (inflate_zlib(idat, ilen, &raw, &rawlen) || rawlen < (size_t)H * (stride + 1)) goto done;
        prev = calloc(stride, 1);
        if (!prev) goto done;
        img = malloc((size_t)W * H * (size_t)ch);
        if (!img) { free(prev); goto done; }
        for (y = 0; y < H; y++) {
            uint8_t ft = raw[y * (stride + 1)];
            cur = raw + y * (stride + 1) + 1;
            for (x = 0; x < stride; x++) {
                int a = x >= bpp ? cur[x - bpp] : 0, b = prev[x], c = x >= bpp ? prev[x - bpp] : 0;
                int v = cur[x];
                switch (ft) { case 1: v += a; break; case 2: v += b; break; case 3: v += (a + b) / 2; break; case 4: v += paeth(a, b, c); break; default: break; }
                cur[x] = (uint8_t)v;
            }
            memcpy(prev, cur, stride);
            if (depth == 8) memcpy(img + (size_t)y * W * (size_t)ch, cur, (size_t)W * (size_t)ch);
            else
                for (x = 0; x < W; x++) {
                    unsigned bit = x * (unsigned)depth, v = (cur[bit >> 3] >> (8 - depth - (bit & 7))) & ((1u << depth) - 1);
                    if (ctype == 0) v = v * 255 / ((1u << depth) - 1);                  /* grey scales up */
                    img[(size_t)y * W + x] = (uint8_t)v;
                }
        }
        free(prev);
        ok = 1;
    }
done:
    free(idat); free(raw);
    if (!ok) { free(img); return NULL; }
    *w = W; *h = H; *ctype_out = ctype;
    return img;
}

static uint8_t *png_decode(const char *path, uint32_t *w, uint32_t *h, int *ctype_out, uint8_t *plte, uint8_t *trns)
{
    FILE *f = fopen(path, "rb");
    uint8_t *file, *img;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    file = malloc(n > 0 ? (size_t)n : 1);
    if (!file || n < 0 || fread(file, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(file); return NULL; }
    fclose(f);
    img = png_decode_mem(file, (size_t)n, w, h, ctype_out, plte, trns);
    free(file);
    return img;
}

uint8_t *png_read_rgba(const char *path, uint32_t *w, uint32_t *h)
{
    uint8_t plte[768], trns[256], *s, *img;
    uint32_t W, H, i;
    int ctype;
    if (!(s = png_decode(path, &W, &H, &ctype, plte, trns))) return NULL;
    if (ctype == 6) { *w = W; *h = H; return s; }
    img = malloc((size_t)W * H * 4);
    if (!img) { free(s); return NULL; }
    for (i = 0; i < W * H; i++) {
        uint8_t *o = img + (size_t)i * 4;
        switch (ctype) {
        case 0: o[0] = o[1] = o[2] = s[i]; o[3] = 255; break;
        case 2: o[0] = s[i * 3]; o[1] = s[i * 3 + 1]; o[2] = s[i * 3 + 2]; o[3] = 255; break;
        case 3: o[0] = plte[s[i] * 3]; o[1] = plte[s[i] * 3 + 1]; o[2] = plte[s[i] * 3 + 2]; o[3] = trns[s[i]]; break;
        default: o[0] = o[1] = o[2] = s[i * 2]; o[3] = s[i * 2 + 1]; break;
        }
    }
    free(s);
    *w = W; *h = H;
    return img;
}

static uint8_t *indexed_of(uint8_t *s, int ctype, const uint8_t *plte, const uint8_t *trns, uint32_t *pal)
{
    int i;
    if (!s) return NULL;
    if (ctype != 3) { free(s); return NULL; }
    if (pal) for (i = 0; i < 256; i++) pal[i] = (uint32_t)trns[i] << 24 | (uint32_t)plte[i * 3 + 2] << 16 | (uint32_t)plte[i * 3 + 1] << 8 | plte[i * 3];
    return s;
}

uint8_t *png_read_indexed(const char *path, uint32_t *w, uint32_t *h, uint32_t *pal)
{
    uint8_t plte[768], trns[256];
    int ctype = 0;
    uint8_t *s = png_decode(path, w, h, &ctype, plte, trns);
    return indexed_of(s, ctype, plte, trns, pal);
}

uint8_t *png_read_indexed_mem(const uint8_t *data, size_t len, uint32_t *w, uint32_t *h, uint32_t *pal)
{
    uint8_t plte[768], trns[256];
    int ctype = 0;
    uint8_t *s = png_decode_mem(data, len, w, h, &ctype, plte, trns);
    return indexed_of(s, ctype, plte, trns, pal);
}
