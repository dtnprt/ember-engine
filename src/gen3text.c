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

/* ---- plain strings <-> UTF-8 through a character map (names, labels) ------------------------------ */

const char *const *gen3_charmap(void) { return charmap; }

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

int text_from_utf8(const char *const map[256], const char *s, uint8_t *out, int max)
{
    int n = 0;
    while (*s && n < max - 1) {
        int best = -1, k;
        size_t bl = 0;
        if (*s == '\n') { out[n++] = 0xFE; s++; continue; }           /* line break */
        if (s[0] == '{' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0 && s[3] == '}') {   /* {XX}: a raw code */
            out[n++] = (uint8_t)(hexv(s[1]) * 16 + hexv(s[2]));
            s += 4;
            continue;
        }
        for (k = 0; k < 256; k++) {                        /* longest match, lowest code on a tie */
            size_t l = map[k] ? strlen(map[k]) : 0;
            if (l > bl && !strncmp(s, map[k], l)) { best = k; bl = l; }
        }
        if (best < 0) { s++; continue; }                   /* not in the font: dropped */
        out[n++] = (uint8_t)best;
        s += bl;
    }
    out[n] = 0xFF;
    return n;
}

static size_t decode_plain(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz, int escape_all)
{
    size_t i, pos = 0;
    out[0] = 0;
    for (i = 0; i < n && src[i] != 0xFF; i++) {
        const char *m = map[src[i]];
        char esc[8];
        uint8_t one[4];
        if (src[i] == 0xFE) { put(out, sz, &pos, "\n"); continue; }
        if (src[i] == 0xFC || src[i] == 0xFD || src[i] == 0xF8 || src[i] == 0xF9) {   /* a control code and its arguments */
            int args = src[i] == 0xFC ? (i + 1 < n && src[i + 1] < sizeof ext_len ? ext_len[src[i + 1]] : 1) : 1, k;
            snprintf(esc, sizeof esc, "{%02X}", src[i]); put(out, sz, &pos, esc);
            for (k = 0; k < args && i + 1 < n && src[i + 1] != 0xFF; k++) { i++; snprintf(esc, sizeof esc, "{%02X}", src[i]); put(out, sz, &pos, esc); }
            continue;
        }
        if (!escape_all && m && *m && m[0] != '{' && text_from_utf8(map, m, one, 4) == 1 && one[0] == src[i]) put(out, sz, &pos, m);
        else { snprintf(esc, sizeof esc, "{%02X}", src[i]); put(out, sz, &pos, esc); }
    }
    return pos;
}

size_t text_to_utf8(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz)
{
    static uint8_t back[4096];
    size_t len, k;
    int bn;
    len = decode_plain(map, src, n, out, sz, 0);
    bn = text_from_utf8(map, out, back, (int)sizeof back);           /* must come back unchanged */
    for (k = 0; k < n && src[k] != 0xFF; k++) if ((int)k >= bn || back[k] != src[k]) break;
    if ((k < n && src[k] != 0xFF) || (size_t)bn != k) len = decode_plain(map, src, n, out, sz, 1);
    return len;
}
