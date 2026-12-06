#include "gen3text.h"
#include <stdio.h>
#include <string.h>

static const char *const charmap[256] = {
#include "charmap.inc"
};

/* Bytes after 0xFC including the code byte (pret GetExtCtrlCodeLength). */
static const uint8_t ext_len[] = {
    1, 2, 2, 2, 4, 2, 2, 1, 2, 1, 1, 3, 2, 2, 2, 1, 3, 2, 2, 2, 2, 1, 1, 1, 1
};

static const char *const fd_names[] = {
    "?", "PLAYER", "STR_VAR_1", "STR_VAR_2", "STR_VAR_3", "KUN", "RIVAL",
    "VERSION", "EVIL_TEAM", "GOOD_TEAM", "EVIL_LEADER", "GOOD_LEADER",
    "EVIL_LEGENDARY", "GOOD_LEGENDARY"
};

static void put(char *out, size_t sz, size_t *pos, const char *s)
{
    size_t n = strlen(s);
    if (*pos + n + 1 > sz) n = sz > *pos + 1 ? sz - *pos - 1 : 0;
    memcpy(out + *pos, s, n);
    *pos += n;
    out[*pos] = 0;
}

size_t gen3_decode(const uint8_t *src, size_t max_len, char *out, size_t out_size)
{
    size_t i = 0, pos = 0;
    char tmp[32];
    if (out_size) out[0] = 0;
    while (i < max_len) {
        uint8_t c = src[i++];
        if (c == 0xFF) break;
        if (c == 0xFE) { put(out, out_size, &pos, "\n"); continue; }
        if (c == 0xFB) { put(out, out_size, &pos, "\\p"); continue; }
        if (c == 0xFA) { put(out, out_size, &pos, "\\l"); continue; }
        if (c == 0xFD) {
            uint8_t k = i < max_len ? src[i++] : 0;
            if (k < sizeof fd_names / sizeof *fd_names) snprintf(tmp, sizeof tmp, "{%s}", fd_names[k]);
            else snprintf(tmp, sizeof tmp, "{FD %02X}", k);
            put(out, out_size, &pos, tmp);
            continue;
        }
        if (c == 0xFC) {
            uint8_t k = i < max_len ? src[i] : 0;
            size_t len = k < sizeof ext_len ? ext_len[k] : 1;
            size_t j;
            put(out, out_size, &pos, "{FC");
            for (j = 0; j < len && i + j < max_len; j++) {
                snprintf(tmp, sizeof tmp, " %02X", src[i + j]);
                put(out, out_size, &pos, tmp);
            }
            put(out, out_size, &pos, "}");
            i += len;
            continue;
        }
        if (charmap[c]) put(out, out_size, &pos, charmap[c]);
        else { snprintf(tmp, sizeof tmp, "<%02X>", c); put(out, out_size, &pos, tmp); }
    }
    return i;
}
