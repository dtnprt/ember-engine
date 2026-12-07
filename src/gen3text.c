#include "gen3text.h"
#include <stdio.h>
#include <stdlib.h>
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

/* named control codes (pret charmap.txt): {PLAYER}, {COLOR RED}, {PAUSE 30}, {A_BUTTON}, battle {B_BUFF1} ... */
static const char *const fd_text[] = {
    "UNKNOWN_STR", "PLAYER", "STR_VAR_1", "STR_VAR_2", "STR_VAR_3", "KUN", "RIVAL", "VERSION", "EVIL_TEAM",
    "GOOD_TEAM", "EVIL_LEADER", "GOOD_LEADER", "EVIL_LEGENDARY", "GOOD_LEGENDARY"
};
static const char *const fd_battle[] = {
    "B_BUFF1", "B_BUFF2", "B_COPY_VAR_1", "B_COPY_VAR_2", "B_COPY_VAR_3", "B_PLAYER_MON1_NAME", "B_OPPONENT_MON1_NAME",
    "B_PLAYER_MON2_NAME", "B_OPPONENT_MON2_NAME", "B_LINK_PLAYER_MON1_NAME", "B_LINK_OPPONENT_MON1_NAME",
    "B_LINK_PLAYER_MON2_NAME", "B_LINK_OPPONENT_MON2_NAME", "B_ATK_NAME_WITH_PREFIX_MON1", "B_ATK_PARTNER_NAME",
    "B_ATK_NAME_WITH_PREFIX", "B_DEF_NAME_WITH_PREFIX", "B_EFF_NAME_WITH_PREFIX", "B_ACTIVE_NAME_WITH_PREFIX",
    "B_SCR_ACTIVE_NAME_WITH_PREFIX", "B_CURRENT_MOVE", "B_LAST_MOVE", "B_LAST_ITEM", "B_LAST_ABILITY", "B_ATK_ABILITY",
    "B_DEF_ABILITY", "B_SCR_ACTIVE_ABILITY", "B_EFF_ABILITY", "B_TRAINER1_CLASS", "B_TRAINER1_NAME",
    "B_LINK_PLAYER_NAME", "B_LINK_PARTNER_NAME", "B_LINK_OPPONENT1_NAME", "B_LINK_OPPONENT2_NAME",
    "B_LINK_SCR_TRAINER_NAME", "B_PLAYER_NAME", "B_TRAINER1_LOSE_TEXT", "B_TRAINER1_WIN_TEXT", "B_26",
    "B_PC_CREATOR_NAME", "B_ATK_PREFIX1", "B_DEF_PREFIX1", "B_ATK_PREFIX2", "B_DEF_PREFIX2", "B_ATK_PREFIX3",
    "B_DEF_PREFIX3", "B_TRAINER2_LOSE_TEXT", "B_TRAINER2_WIN_TEXT", "B_BUFF3"
};
/* 0xFC codes; argument kinds: c = colour, b = byte, w = 16-bit number */
static const struct { const char *name, *args; } fc_codes[] = {
    {"NAME_END", ""}, {"COLOR", "c"}, {"HIGHLIGHT", "c"}, {"SHADOW", "c"}, {"COLOR_HIGHLIGHT_SHADOW", "ccc"},
    {"PALETTE", "b"}, {"FONT", "b"}, {"RESET_FONT", ""}, {"PAUSE", "b"}, {"PAUSE_UNTIL_PRESS", ""}, {"WAIT_SE", ""},
    {"PLAY_BGM", "w"}, {"ESCAPE", "b"}, {"SHIFT_RIGHT", "b"}, {"SHIFT_DOWN", "b"}, {"FILL_WINDOW", ""},
    {"PLAY_SE", "w"}, {"CLEAR", "b"}, {"SKIP", "b"}, {"CLEAR_TO", "b"}, {"MIN_LETTER_SPACING", "b"}, {"JPN", ""},
    {"ENG", ""}, {"PAUSE_MUSIC", ""}, {"RESUME_MUSIC", ""}
};
static const char *const colors[] = {
    "TRANSPARENT", "WHITE", "DARK_GRAY", "LIGHT_GRAY", "RED", "LIGHT_RED", "GREEN", "LIGHT_GREEN", "BLUE",
    "LIGHT_BLUE", "DYNAMIC_COLOR1", "DYNAMIC_COLOR2", "DYNAMIC_COLOR3", "DYNAMIC_COLOR4", "DYNAMIC_COLOR5",
    "DYNAMIC_COLOR6"
};
static const char *const f8_keys[] = {
    "A_BUTTON", "B_BUTTON", "L_BUTTON", "R_BUTTON", "START_BUTTON", "SELECT_BUTTON", "DPAD_UP", "DPAD_DOWN",
    "DPAD_LEFT", "DPAD_RIGHT", "DPAD_UPDOWN", "DPAD_LEFTRIGHT", "DPAD_ANY"
};
static const char *const f9_syms[] = {
    "UP_ARROW_2", "DOWN_ARROW_2", "LEFT_ARROW_2", "RIGHT_ARROW_2", "PLUS", "LV_2", "PP", "ID", "NO", "UNDERSCORE",
    "CIRCLE_1", "CIRCLE_2", "CIRCLE_3", "CIRCLE_4", "CIRCLE_5", "CIRCLE_6", "CIRCLE_7", "CIRCLE_8", "CIRCLE_9",
    "LEFT_PAREN", "RIGHT_PAREN", "CIRCLE_DOT", "TRIANGLE", "BIG_MULT_X"
};
#define NOF(a) ((int)(sizeof a / sizeof *a))

static int find_name(const char *const *t, int n, const char *s, size_t l)
{
    int i;
    for (i = 0; i < n; i++) if (strlen(t[i]) == l && !strncmp(t[i], s, l)) return i;
    return -1;
}

/* "{NAME args}" at s: the bytes in out, returns the characters used (0 = not a named code) */
static int named_code(const char *s, uint8_t *out, int *nout)
{
    const char *e = strchr(s, '}'), *p;
    size_t l;
    int k, n = 0;
    if (s[0] != '{' || !e || e - s > 80) return 0;
    for (p = s + 1; p < e && *p != ' '; p++) ;
    l = (size_t)(p - s - 1);
    if ((k = find_name(fd_text, NOF(fd_text), s + 1, l)) >= 0) { out[n++] = 0xFD; out[n++] = (uint8_t)k; }
    else if ((k = find_name(fd_battle, NOF(fd_battle), s + 1, l)) >= 0) { out[n++] = 0xFD; out[n++] = (uint8_t)k; }
    else if ((k = find_name(f8_keys, NOF(f8_keys), s + 1, l)) >= 0) { out[n++] = 0xF8; out[n++] = (uint8_t)k; }
    else if ((k = find_name(f9_syms, NOF(f9_syms), s + 1, l)) >= 0) { out[n++] = 0xF9; out[n++] = (uint8_t)k; }
    else {
        const char *a;
        for (k = 0; k < NOF(fc_codes); k++) if (strlen(fc_codes[k].name) == l && !strncmp(fc_codes[k].name, s + 1, l)) break;
        if (k == NOF(fc_codes)) return 0;
        out[n++] = 0xFC; out[n++] = (uint8_t)k;
        for (a = fc_codes[k].args; *a; a++) {
            char tok[32];
            size_t tl;
            long v;
            int c;
            while (*p == ' ') p++;
            for (tl = 0; p + tl < e && p[tl] != ' ' && tl < sizeof tok - 1; tl++) tok[tl] = p[tl];
            tok[tl] = 0; p += tl;
            if (!tl) return 0;
            if (*a == 'c' && (c = find_name(colors, NOF(colors), tok, tl)) >= 0) v = c;
            else { char *end; v = strtol(tok, &end, 0); if (*end) return 0; }
            out[n++] = (uint8_t)v;
            if (*a == 'w') out[n++] = (uint8_t)(v >> 8);
        }
        while (*p == ' ') p++;
        if (p != e) return 0;
    }
    *nout = n;
    return (int)(e - s + 1);
}

const char *const *gen3_charmap(void) { return charmap; }

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

int text_from_utf8(const char *const map[256], const char *s, uint8_t *out, int max)
{
    int n = 0;
    while (*s && n < max - 1) {
        int best = -1, k;
        size_t bl = 0;
        uint8_t code[8];
        int nc = 0, used;
        if (*s == '\n') { out[n++] = 0xFE; s++; continue; }           /* line break */
        if (*s == '\f') { out[n++] = 0xFB; s++; continue; }           /* new box (pret \p) */
        if (*s == '\v') { out[n++] = 0xFA; s++; continue; }           /* scroll (pret \l) */
        if (*s == '{' && (used = named_code(s, code, &nc)) > 0 && n + nc < max) {
            memcpy(out + n, code, (size_t)nc); n += nc; s += used;
            continue;
        }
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

static int battle_mode;
static size_t decode_plain(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz, int escape_all)
{
    size_t i, pos = 0;
    out[0] = 0;
    for (i = 0; i < n && src[i] != 0xFF; i++) {
        const char *m = map[src[i]];
        char esc[8];
        uint8_t one[4];
        if (src[i] == 0xFE) { put(out, sz, &pos, "\n"); continue; }
        if (!escape_all && i + 1 < n && src[i + 1] != 0xFF) {          /* named control codes */
            unsigned c = src[i], k = src[i + 1];
            char t[96];
            t[0] = 0;
            if (c == 0xFD && battle_mode && k < (unsigned)NOF(fd_battle)) snprintf(t, sizeof t, "{%s}", fd_battle[k]);
            else if (c == 0xFD && !battle_mode && k < (unsigned)NOF(fd_text)) snprintf(t, sizeof t, "{%s}", fd_text[k]);
            else if (c == 0xF8 && k < (unsigned)NOF(f8_keys)) snprintf(t, sizeof t, "{%s}", f8_keys[k]);
            else if (c == 0xF9 && k < (unsigned)NOF(f9_syms)) snprintf(t, sizeof t, "{%s}", f9_syms[k]);
            else if (c == 0xFC && k < (unsigned)NOF(fc_codes)) {
                const char *a;
                size_t j = i + 2;
                int ok = 1;
                snprintf(t, sizeof t, "{%s", fc_codes[k].name);
                for (a = fc_codes[k].args; *a && ok; a++) {
                    char v[24];
                    unsigned x;
                    if (j >= n || src[j] == 0xFF || (*a == 'w' && (j + 1 >= n || src[j + 1] == 0xFF))) { ok = 0; break; }
                    x = *a == 'w' ? (unsigned)(src[j] | src[j + 1] << 8) : src[j];
                    j += *a == 'w' ? 2 : 1;
                    if (*a == 'c' && x < (unsigned)NOF(colors)) snprintf(v, sizeof v, " %s", colors[x]); else snprintf(v, sizeof v, " %u", x);
                    strncat(t, v, sizeof t - strlen(t) - 1);
                }
                strncat(t, "}", sizeof t - strlen(t) - 1);
                if (ok) { put(out, sz, &pos, t); i = j - 1; continue; }
                t[0] = 0;
            }
            if (t[0]) { put(out, sz, &pos, t); i++; continue; }
        }
        if (!escape_all && src[i] == 0xFB) { put(out, sz, &pos, "\f"); continue; }
        if (!escape_all && src[i] == 0xFA) { put(out, sz, &pos, "\v"); continue; }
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

size_t text_to_utf8_battle(const char *const map[256], const uint8_t *src, size_t n, char *out, size_t sz)
{
    size_t r;
    battle_mode = 1;
    r = text_to_utf8(map, src, n, out, sz);
    battle_mode = 0;
    return r;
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
