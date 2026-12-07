#include "png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];

static void crc_init(void)
{
    uint32_t n, c, k;
    if (crc_table[1]) return;
    for (n = 0; n < 256; n++) {
        c = n;
        for (k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n)
{
    while (n--) crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc;
}

static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

static int chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8], tail[4];
    uint32_t crc;
    be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    crc = crc_update(0xFFFFFFFFu, hdr + 4, 4);
    crc = crc_update(crc, data, len) ^ 0xFFFFFFFFu;
    be32(tail, crc);
    return fwrite(hdr, 1, 8, f) == 8 && (!len || fwrite(data, 1, len, f) == len) && fwrite(tail, 1, 4, f) == 4;
}

/* writes 8-bit samples: ctype 6 (RGBA, 4 bytes per pixel) or 3 (palette index, 1 byte per pixel) */
static int png_write(const char *path, const uint8_t *px, uint32_t w, uint32_t h, int ctype,
                     const uint8_t *plte, int nplte, const uint8_t *trns, int ntrns)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    size_t bpp = ctype == 6 ? 4 : 1, raw_len = (size_t)(w * bpp + 1) * h, pos = 0, z_len, o = 0, y;
    uint8_t *raw, *z, ihdr[13];
    uint32_t a = 1, b = 0;
    FILE *f;
    int ok;

    crc_init();
    raw = malloc(raw_len ? raw_len : 1);
    if (!raw) return -1;
    for (y = 0; y < h; y++) {
        raw[y * (w * bpp + 1)] = 0;
        memcpy(raw + y * (w * bpp + 1) + 1, px + (size_t)y * w * bpp, (size_t)w * bpp);
    }
    z_len = 2 + raw_len + ((raw_len / 65535) + 1) * 5 + 4;
    z = malloc(z_len);
    if (!z) { free(raw); return -1; }
    z[o++] = 0x78; z[o++] = 0x01;
    while (pos < raw_len || raw_len == 0) {
        size_t n = raw_len - pos > 65535 ? 65535 : raw_len - pos;
        z[o++] = (pos + n >= raw_len);
        z[o++] = n & 0xFF; z[o++] = n >> 8;
        z[o++] = ~n & 0xFF; z[o++] = (~n >> 8) & 0xFF;
        memcpy(z + o, raw + pos, n);
        o += n; pos += n;
        if (raw_len == 0) break;
    }
    for (pos = 0; pos < raw_len; pos++) { a = (a + raw[pos]) % 65521; b = (b + a) % 65521; }
    be32(z + o, b << 16 | a); o += 4;

    be32(ihdr, w); be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = (uint8_t)ctype; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    f = fopen(path, "wb");
    ok = f && fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) &&
         (!plte || chunk(f, "PLTE", plte, (uint32_t)nplte * 3)) && (!trns || chunk(f, "tRNS", trns, (uint32_t)ntrns)) &&
         chunk(f, "IDAT", z, (uint32_t)o) && chunk(f, "IEND", NULL, 0);
    if (f) { if (fclose(f)) ok = 0; }
    free(raw); free(z);
    return ok ? 0 : -1;
}

int png_write_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h)
{
    return png_write(path, rgba, w, h, 6, NULL, 0, NULL, 0);
}

int png_write_indexed(const char *path, const uint8_t *idx, uint32_t w, uint32_t h, const uint32_t *pal, int npal, int transparent0)
{
    uint8_t plte[768], trns[1] = {0};
    int i;
    if (npal < 1 || npal > 256) return -1;
    for (i = 0; i < npal; i++) { plte[i * 3] = pal[i] & 0xFF; plte[i * 3 + 1] = (pal[i] >> 8) & 0xFF; plte[i * 3 + 2] = (pal[i] >> 16) & 0xFF; }
    return png_write(path, idx, w, h, 3, plte, npal, transparent0 ? trns : NULL, 1);
}

/* ---- reading: own inflate (RFC 1951) and PNG decoding ---------------------------------------- */

typedef struct { const uint8_t *p; size_t n, pos; uint32_t bit, nbit; uint8_t *out; size_t olen, ocap; int err; } Inf;

static unsigned inf_bits(Inf *s, int n)
{
    uint32_t v;
    while ((int)s->nbit < n) {
        if (s->pos >= s->n) { s->err = 1; return 0; }
        s->bit |= (uint32_t)s->p[s->pos++] << s->nbit; s->nbit += 8;
    }
    v = s->bit & ((1u << n) - 1); s->bit >>= n; s->nbit -= (uint32_t)n;
    return v;
}

static int inf_put(Inf *s, uint8_t c)
{
    if (s->olen == s->ocap) {
        size_t nc = s->ocap ? s->ocap * 2 : 65536;
        uint8_t *q = realloc(s->out, nc);
        if (!q) { s->err = 1; return -1; }
        s->out = q; s->ocap = nc;
    }
    s->out[s->olen++] = c;
    return 0;
}

typedef struct { uint16_t count[16], sym[288]; } Huff;

static void huff_build(Huff *h, const uint8_t *len, int n)
{
    uint16_t offs[16];
    int i;
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (uint16_t)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
}

static int huff_decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        code |= (int)inf_bits(s, 1);
        if (s->err) return -1;
        if (code - h->count[len] < first) return h->sym[index + (code - first)];
        index += h->count[len]; first += h->count[len]; first <<= 1; code <<= 1;
    }
    s->err = 1;
    return -1;
}

static const uint16_t len_base[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t len_extra[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t dist_base[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t dist_extra[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int inf_block(Inf *s, const Huff *lit, const Huff *dist)
{
    for (;;) {
        int sym = huff_decode(s, lit);
        if (sym < 0) return -1;
        if (sym < 256) { if (inf_put(s, (uint8_t)sym)) return -1; continue; }
        if (sym == 256) return 0;
        sym -= 257;
        if (sym >= 29) return -1;
        {
            size_t l = len_base[sym] + inf_bits(s, len_extra[sym]), d;
            int ds = huff_decode(s, dist);
            if (ds < 0 || ds >= 30) return -1;
            d = dist_base[ds] + inf_bits(s, dist_extra[ds]);
            if (s->err || d > s->olen) return -1;
            while (l--) if (inf_put(s, s->out[s->olen - d])) return -1;
        }
    }
}

static int inflate_zlib(const uint8_t *p, size_t n, uint8_t **out, size_t *olen)
{
    Inf s;
    int last;
    memset(&s, 0, sizeof s);
    if (n < 2 || (p[0] & 15) != 8) return -1;
    s.p = p + 2; s.n = n - 2;
    do {
        int type;
        last = (int)inf_bits(&s, 1); type = (int)inf_bits(&s, 2);
        if (s.err) break;
        if (type == 0) {                                      /* stored */
            unsigned len;
            s.bit = 0; s.nbit = 0;
            if (s.pos + 4 > s.n) { s.err = 1; break; }
            len = s.p[s.pos] | s.p[s.pos + 1] << 8; s.pos += 4;
            if (s.pos + len > s.n) { s.err = 1; break; }
            while (len--) if (inf_put(&s, s.p[s.pos++])) break;
        } else if (type == 1) {                               /* fixed codes */
            uint8_t l[320]; Huff lit, dist; int i;
            for (i = 0; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            huff_build(&lit, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            huff_build(&dist, l, 30);
            if (inf_block(&s, &lit, &dist)) s.err = 1;
        } else if (type == 2) {                               /* dynamic codes */
            static const uint8_t ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            uint8_t l[320], cl[19]; Huff h, lit, dist;
            int nlen = (int)inf_bits(&s, 5) + 257, ndist = (int)inf_bits(&s, 5) + 1, ncode = (int)inf_bits(&s, 4) + 4, i = 0;
            memset(cl, 0, sizeof cl);
            for (i = 0; i < ncode; i++) cl[ord[i]] = (uint8_t)inf_bits(&s, 3);
            huff_build(&h, cl, 19);
            i = 0;
            while (i < nlen + ndist && !s.err) {
                int sym = huff_decode(&s, &h), rep = 0; uint8_t v = 0;
                if (sym < 0) break;
                if (sym < 16) { l[i++] = (uint8_t)sym; continue; }
                if (sym == 16) { if (!i) { s.err = 1; break; } v = l[i - 1]; rep = 3 + (int)inf_bits(&s, 2); }
                else if (sym == 17) rep = 3 + (int)inf_bits(&s, 3);
                else rep = 11 + (int)inf_bits(&s, 7);
                if (i + rep > nlen + ndist) { s.err = 1; break; }
                while (rep--) l[i++] = v;
            }
            if (s.err) break;
            huff_build(&lit, l, nlen);
            huff_build(&dist, l + nlen, ndist);
            if (inf_block(&s, &lit, &dist)) s.err = 1;
        } else s.err = 1;
    } while (!last && !s.err);
    if (s.err) { free(s.out); return -1; }
    *out = s.out; *olen = s.olen;
    return 0;
}

static uint32_t rd_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* decodes a PNG into 8-bit samples; indexed/grey images of 1, 2 or 4 bits are unpacked to one byte per pixel */
static uint8_t *png_decode(const char *path, uint32_t *w, uint32_t *h, int *ctype_out, uint8_t *plte, uint8_t *trns)
{
    FILE *f = fopen(path, "rb");
    uint8_t *file = NULL, *idat = NULL, *raw = NULL, *img = NULL;
    size_t fsize, ilen = 0, rawlen = 0, pos = 8;
    uint32_t W = 0, H = 0, x, y;
    int depth = 0, ctype = 0, interlace = 0, ch, ok = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); fsize = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    file = malloc(fsize ? fsize : 1);
    if (!file || fread(file, 1, fsize, f) != fsize) { fclose(f); free(file); return NULL; }
    fclose(f);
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
    free(file); free(idat); free(raw);
    if (!ok) { free(img); return NULL; }
    *w = W; *h = H; *ctype_out = ctype;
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

uint8_t *png_read_indexed(const char *path, uint32_t *w, uint32_t *h, uint32_t *pal)
{
    uint8_t plte[768], trns[256], *s;
    int ctype, i;
    if (!(s = png_decode(path, w, h, &ctype, plte, trns))) return NULL;
    if (ctype != 3) { free(s); return NULL; }
    if (pal) for (i = 0; i < 256; i++) pal[i] = (uint32_t)trns[i] << 24 | (uint32_t)plte[i * 3 + 2] << 16 | (uint32_t)plte[i * 3 + 1] << 8 | plte[i * 3];
    return s;
}
