/* Deflate (RFC 1951): inflate for PNG/ZIP reading, a compact compressor (LZ77 with hash chains, fixed Huffman
 * codes) for PNG/ZIP writing, and CRC-32. */
#include "deflate.h"
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];

void crc32_init(void)
{
    uint32_t n, c, k;
    if (crc_table[1]) return;
    for (n = 0; n < 256; n++) {
        c = n;
        for (k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    while (n--) crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc;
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

int inflate_raw(const uint8_t *p, size_t n, uint8_t **out, size_t *olen)
{
    Inf s;
    int last;
    memset(&s, 0, sizeof s);
    s.p = p; s.n = n;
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
    if (!s.out && !(s.out = malloc(1))) return -1;             /* empty stream: still a buffer */
    *out = s.out; *olen = s.olen;
    return 0;
}


uint32_t crc32_of(const uint8_t *p, size_t n) { crc32_init(); return crc32_update(0xFFFFFFFFu, p, n) ^ 0xFFFFFFFFu; }

int inflate_zlib(const uint8_t *p, size_t n, uint8_t **out, size_t *olen)
{
    if (n < 2 || (p[0] & 15) != 8) return -1;
    return inflate_raw(p + 2, n - 2, out, olen);
}

/* ---- compressor --------------------------------------------------------------------------- */

typedef struct { uint8_t *b; size_t n, cap; uint32_t bits; int nb, err; } BitW;

static void bw_byte(BitW *w, uint8_t v)
{
    if (w->n == w->cap) {
        size_t nc = w->cap ? w->cap * 2 : 4096;
        uint8_t *nb = realloc(w->b, nc);
        if (!nb) { w->err = 1; return; }
        w->b = nb; w->cap = nc;
    }
    w->b[w->n++] = v;
}

static void bw_put(BitW *w, uint32_t v, int n)              /* n bits, least significant first */
{
    w->bits |= v << w->nb; w->nb += n;
    while (w->nb >= 8) { bw_byte(w, (uint8_t)w->bits); w->bits >>= 8; w->nb -= 8; }
}

static void bw_code(BitW *w, uint32_t code, int len)       /* Huffman codes go most significant bit first */
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < len; i++) r |= ((code >> i) & 1) << (len - 1 - i);
    bw_put(w, r, len);
}

static void put_lit(BitW *w, unsigned v)
{
    if (v < 144) bw_code(w, 0x30 + v, 8);
    else if (v < 256) bw_code(w, 0x190 + v - 144, 9);
    else if (v < 280) bw_code(w, v - 256, 7);
    else bw_code(w, 0xC0 + v - 280, 8);
}

static void put_match(BitW *w, unsigned len, unsigned dist)
{
    int i = 28, d = 29;
    while (len_base[i] > len) i--;
    put_lit(w, 257 + (unsigned)i);
    if (len_extra[i]) bw_put(w, len - len_base[i], len_extra[i]);
    while (dist_base[d] > dist) d--;
    bw_code(w, (uint32_t)d, 5);
    if (dist_extra[d]) bw_put(w, dist - dist_base[d], dist_extra[d]);
}

#define WIN 32768
#define HBITS 15
#define CHAIN 48

int deflate_raw(const uint8_t *p, size_t n, uint8_t **out, size_t *olen)
{
    BitW w;
    int32_t *head = malloc(sizeof(int32_t) << HBITS), *prev = malloc(sizeof(int32_t) * WIN);
    size_t i = 0;
    memset(&w, 0, sizeof w);
    if (!head || !prev) { free(head); free(prev); return -1; }
    memset(head, 0xFF, sizeof(int32_t) << HBITS);
    bw_put(&w, 1, 1); bw_put(&w, 1, 2);                     /* one final block with fixed codes */
    while (i < n) {
        unsigned best = 0, bdist = 0;
        if (i + 3 <= n) {
            uint32_t h = ((uint32_t)p[i] << 10 ^ (uint32_t)p[i + 1] << 5 ^ p[i + 2]) & ((1u << HBITS) - 1);
            int32_t c = head[h];
            int chain = CHAIN;
            size_t maxl = n - i < 258 ? n - i : 258;
            while (c >= 0 && i - (size_t)c <= WIN - 1 && chain--) {
                const uint8_t *a = p + c, *b = p + i;
                unsigned l = 0;
                if (a[best] == b[best]) while (l < maxl && a[l] == b[l]) l++;
                if (l > best) { best = l; bdist = (unsigned)(i - (size_t)c); if (l == maxl) break; }
                c = prev[c % WIN];
            }
            prev[i % WIN] = head[h]; head[h] = (int32_t)i;
        }
        if (best >= 3) {
            size_t k;
            put_match(&w, best, bdist);
            for (k = 1; k < best && i + k + 3 <= n; k++) {  /* index the bytes inside the match */
                uint32_t h = ((uint32_t)p[i + k] << 10 ^ (uint32_t)p[i + k + 1] << 5 ^ p[i + k + 2]) & ((1u << HBITS) - 1);
                prev[(i + k) % WIN] = head[h]; head[h] = (int32_t)(i + k);
            }
            i += best;
        } else put_lit(&w, p[i++]);
    }
    put_lit(&w, 256);
    if (w.nb) bw_byte(&w, (uint8_t)w.bits);
    free(head); free(prev);
    if (w.err) { free(w.b); return -1; }
    *out = w.b ? w.b : malloc(1); *olen = w.n;
    return *out ? 0 : -1;
}

int deflate_zlib(const uint8_t *p, size_t n, uint8_t **out, size_t *olen)
{
    uint8_t *d, *z;
    size_t dl, i;
    uint32_t a = 1, b = 0;
    if (deflate_raw(p, n, &d, &dl)) return -1;
    if (!(z = malloc(dl + 6))) { free(d); return -1; }
    z[0] = 0x78; z[1] = 0x01;
    memcpy(z + 2, d, dl);
    free(d);
    for (i = 0; i < n; i++) { a = (a + p[i]) % 65521; b = (b + a) % 65521; }
    z[dl + 2] = (uint8_t)(b >> 8); z[dl + 3] = (uint8_t)b; z[dl + 4] = (uint8_t)(a >> 8); z[dl + 5] = (uint8_t)a;
    *out = z; *olen = dl + 6;
    return 0;
}
