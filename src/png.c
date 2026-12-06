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

int png_write_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    size_t raw_len = (size_t)(w * 4 + 1) * h, pos = 0, z_len, o = 0, y;
    uint8_t *raw, *z, ihdr[13];
    uint32_t a = 1, b = 0;
    FILE *f;
    int ok;

    crc_init();
    raw = malloc(raw_len);
    if (!raw) return -1;
    for (y = 0; y < h; y++) {
        raw[y * (w * 4 + 1)] = 0;
        memcpy(raw + y * (w * 4 + 1) + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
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
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    f = fopen(path, "wb");
    ok = f && fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, (uint32_t)o) && chunk(f, "IEND", NULL, 0);
    if (f) { if (fclose(f)) ok = 0; }
    free(raw); free(z);
    return ok ? 0 : -1;
}
