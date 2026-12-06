#include "lz77.h"
#include <stdlib.h>

uint8_t *lz77_decompress(const uint8_t *src, size_t avail, size_t *out_len)
{
    size_t size, in = 4, out = 0;
    uint8_t *dst;
    if (avail < 4 || src[0] != 0x10) return NULL;
    size = src[1] | src[2] << 8 | (size_t)src[3] << 16;
    if (size > 0x400000) return NULL;
    dst = malloc(size ? size : 1);
    if (!dst) return NULL;
    while (out < size) {
        uint8_t flags;
        int b;
        if (in >= avail) goto fail;
        flags = src[in++];
        for (b = 0; b < 8 && out < size; b++, flags <<= 1) {
            if (flags & 0x80) {
                size_t len, disp, k;
                if (in + 1 >= avail) goto fail;
                len = (src[in] >> 4) + 3;
                disp = ((src[in] & 0xF) << 8 | src[in + 1]) + 1;
                in += 2;
                if (disp > out) goto fail;
                for (k = 0; k < len && out < size; k++, out++)
                    dst[out] = dst[out - disp];
            } else {
                if (in >= avail) goto fail;
                dst[out++] = src[in++];
            }
        }
    }
    *out_len = size;
    return dst;
fail:
    free(dst);
    return NULL;
}
