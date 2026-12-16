/* Naming screen (player, rival, nicknames, box names), boy/girl choice and the "give a nickname?" prompt. */
#include "game.h"
#include <string.h>

#define DE(g, d, e) (ui_de(g) ? (d) : (e))
#define COLS 10
#define ROWS 3

static const char *const pages[3][ROWS] = {
    { "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZÄÖÜ " },
    { "abcdefghij", "klmnopqrst", "uvwxyzäöüß" },
    { "0123456789", "!?.-…,/&+ ", "♂♀“”‘’()%=" },
};

/* Gen-3 code of the character at a grid cell (0xFF if none) */
static uint8_t cell_code(int page, int row, int col)
{
    const char *p = pages[page][row];
    uint8_t out[4];
    int k;
    for (k = 0; k < col && *p; k++) {                     /* skip `col` UTF-8 characters */
        p++;
        while ((*p & 0xC0) == 0x80) p++;
    }
    if (!*p) return 0xFF;
    {
        char one[8]; int l = 1;
        one[0] = *p;
        while ((p[l] & 0xC0) == 0x80 && l < 6) { one[l] = p[l]; l++; }
        one[l] = 0;
        if (gen3_encode(one, out, 4) < 1) return 0xFF;
    }
    return out[0];
}

static int name_len(const uint8_t *b) { int n = 0; while (n < 11 && b[n] != 0xFF) n++; return n; }

void naming_open(Game *g, int kind, uint8_t *target, int max, unsigned species)
{
    Ui *u = &g->ui;
    int keep_next = u->name_next;
    memset(u, 0, sizeof *u);
    u->mode = UI_NAMING; u->name_kind = kind; u->name_target = target; u->name_max = max > 10 ? 10 : max;
    u->name_species = species; u->name_next = keep_next;
    memset(u->name_buf, 0xFF, sizeof u->name_buf);
    if (kind == 3 && target) {                            /* start from the current name */
        int k;
        for (k = 0; k < u->name_max && target[k] != 0xFF; k++) u->name_buf[k] = target[k];
    }
}

void naming_open_new_game(Game *g)
{
    memset(&g->ui, 0, sizeof g->ui);
    g->ui.mode = UI_GENDER; g->ui.cursor = g->save.divers ? 2 : g->save.gender; g->ui.purpose = 0;   /* purpose 1: Divers, which figure */
}

void nick_ask_open(Game *g, Mon *m)
{
    memset(&g->ui, 0, sizeof g->ui);
    g->ui.mode = UI_NICK_ASK; g->ui.name_target = m->nick; g->ui.name_species = m->species; g->ui.cursor = 0;
}

static void finish(Game *g)
{
    Ui *u = &g->ui;
    int n = name_len(u->name_buf), k;
    if (u->name_target) {
        if (n == 0) {
            if (u->name_kind == 2) u->name_target[0] = 0xFF;          /* no nickname: species name */
            else if (u->name_kind <= 1 && u->name_target[0] != 0xFF) { /* keep the preset (random) default name */ }
            else if (u->name_kind == 0) gen3_encode(g->save.gender ? DE(g, "GRÜN", "LEAF") : DE(g, "ROT", "RED"), u->name_target, 8);
            else if (u->name_kind == 1) gen3_encode(DE(g, "BLAU", "BLUE"), u->name_target, 8);
        } else {
            for (k = 0; k < n; k++) u->name_target[k] = u->name_buf[k];
            u->name_target[n] = 0xFF;
        }
    }
    if (u->name_next == 1) {                               /* new game: player → rival */
        u->name_next = 0;
        naming_open(g, 1, g->save.rival_name, 7, 0);
        return;
    }
    if (u->name_next == 2) { pc_open_storage(g); return; }
    memset(u, 0, sizeof *u);
    if (g->fade) g->fade_dir = -2;
}

int naming_update(Game *g)
{
    Ui *u = &g->ui;
    if (u->mode == UI_GENDER) {
        int n = u->purpose ? 2 : 3;
        if (g->pressed & BTN_UP) { u->cursor = (u->cursor + n - 1) % n; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { u->cursor = (u->cursor + 1) % n; game_play_se(g, 5); }
        if ((g->pressed & BTN_B) && u->purpose) { game_play_se(g, 5); u->purpose = 0; u->cursor = 2; return 1; }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (!u->purpose && u->cursor == 2) { u->purpose = 1; u->cursor = 0; return 1; }   /* Divers: then the figure */
            g->save.divers = u->purpose;
            g->save.gender = u->cursor;
            u->name_next = 1;
            naming_open(g, 0, g->save.player_name, 7, 0);
        }
        return 1;
    }
    if (u->mode == UI_NICK_ASK) {
        if (g->pressed & (BTN_UP | BTN_DOWN)) { u->cursor ^= 1; game_play_se(g, 5); }
        if (g->pressed & BTN_B) { game_play_se(g, 5); memset(u, 0, sizeof *u); return 0; }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (u->cursor == 0) naming_open(g, 2, u->name_target, 10, u->name_species);
            else { memset(u, 0, sizeof *u); return 0; }
        }
        return 1;
    }
    /* UI_NAMING: cursor = row * COLS + col, row 3 = buttons (PAGE, DELETE, OK) */
    {
        int row = u->cursor / COLS, col = u->cursor % COLS;
        if (g->pressed & BTN_LEFT) { col = row == ROWS ? (col + 2) % 3 : (col + COLS - 1) % COLS; game_play_se(g, 5); }
        if (g->pressed & BTN_RIGHT) { col = row == ROWS ? (col + 1) % 3 : (col + 1) % COLS; game_play_se(g, 5); }
        if (g->pressed & BTN_UP) { row = (row + ROWS) % (ROWS + 1); if (row == ROWS && col > 2) col = 2; game_play_se(g, 5); }
        if (g->pressed & BTN_DOWN) { row = (row + 1) % (ROWS + 1); if (row == ROWS) col = col * 3 / COLS; game_play_se(g, 5); }
        if (g->pressed & BTN_SELECT) { u->name_page = (u->name_page + 1) % 3; game_play_se(g, 5); }
        if (g->pressed & BTN_START) { row = ROWS; col = 2; game_play_se(g, 5); }
        u->cursor = row * COLS + col;
        if (g->pressed & BTN_B) {
            int n = name_len(u->name_buf);
            if (n > 0) u->name_buf[n - 1] = 0xFF;
            game_play_se(g, 5);
        }
        if (g->pressed & BTN_A) {
            game_play_se(g, 5);
            if (row == ROWS) {
                if (col == 0) u->name_page = (u->name_page + 1) % 3;
                else if (col == 1) { int n = name_len(u->name_buf); if (n > 0) u->name_buf[n - 1] = 0xFF; }
                else { finish(g); return g->ui.mode != UI_NONE; }
            } else {
                int n = name_len(u->name_buf);
                uint8_t c = cell_code(u->name_page, row, col);
                if (c != 0xFF && n < u->name_max) { u->name_buf[n] = c; u->name_buf[n + 1] = 0xFF; }
                if (n + 1 >= u->name_max) u->cursor = ROWS * COLS + 2;     /* full: jump to OK */
            }
        }
    }
    return 1;
}

static void question_box3(Game *g, uint32_t *fb, const uint8_t *q, const char *a, const char *b, const char *c, int cursor)
{
    int n = c ? 3 : 2, top = SCREEN_H - 52 - n * 16 - 12;
    ui_box(fb, 0, SCREEN_H - 48, SCREEN_W, 48);
    ui_text(g, fb, 10, SCREEN_H - 40, q, UI_FG, UI_SH);
    ui_box(fb, SCREEN_W - 80, top, 76, n * 16 + 12);
    ui_text_s(g, fb, SCREEN_W - 62, top + 8, a, UI_FG, UI_SH);
    ui_text_s(g, fb, SCREEN_W - 62, top + 24, b, UI_FG, UI_SH);
    if (c) ui_text_s(g, fb, SCREEN_W - 62, top + 40, c, UI_FG, UI_SH);
    ui_cursor(fb, SCREEN_W - 72, top + 8 + cursor * 16);
}
static void question_box(Game *g, uint32_t *fb, const uint8_t *q, const char *a, const char *b, int cursor) { question_box3(g, fb, q, a, b, NULL, cursor); }

void naming_render(Game *g, uint32_t *fb)
{
    Ui *u = &g->ui;
    int r, c, k;
    if (u->mode == UI_GENDER) {
        uint8_t q[64];
        ui_fill(fb, 0xFF000000u);
        if (u->purpose) {
            gen3_encode(DE(g, "Welche Figur möchtest du sein?", "Which figure do you want to be?"), q, sizeof q);
            question_box(g, fb, q, DE(g, "FIGUR 1", "FIGURE 1"), DE(g, "FIGUR 2", "FIGURE 2"), u->cursor);
        } else {
            gen3_encode(DE(g, "Bist du ein Junge oder ein Mädchen?", "Are you a boy or a girl?"), q, sizeof q);
            question_box3(g, fb, q, DE(g, "JUNGE", "BOY"), DE(g, "MÄDCHEN", "GIRL"), DE(g, "DIVERS", "OTHER"), u->cursor);
        }
        return;
    }
    if (u->mode == UI_NICK_ASK) {
        uint8_t q[96], nm[16];
        int n = 0;
        species_name(g->world, u->name_species, nm);
        n = gen3_encode(DE(g, "Spitznamen für ", "Give a nickname to "), q, 60);
        for (k = 0; nm[k] != 0xFF && n < 80; k++) q[n++] = nm[k];
        n += gen3_encode(DE(g, "?", "?"), q + n, 8);
        q[n] = 0xFF;
        question_box(g, fb, q, DE(g, "JA", "YES"), DE(g, "NEIN", "NO"), u->cursor);
        return;
    }
    /* naming screen */
    ui_fill(fb, 0xFFF0D0A0u);
    ui_box(fb, 8, 6, SCREEN_W - 16, 44);
    {
        const char *title = u->name_kind == 0 ? DE(g, "Dein Name?", "Your name?") :
                            u->name_kind == 1 ? DE(g, "Name deines Rivalen?", "Your rival's name?") :
                            u->name_kind == 3 ? DE(g, "Name der BOX?", "BOX name?") : DE(g, "Spitzname?", "Nickname?");
        ui_text_s(g, fb, 18, 12, title, UI_FG, UI_SH);
        if (u->name_kind == 2) {
            uint8_t nm[16]; species_name(g->world, u->name_species, nm);
            ui_text(g, fb, 140, 12, nm, 0xFF9090A0u, UI_SH);
        }
    }
    {
        int n = name_len(u->name_buf), x = 40;
        for (k = 0; k < u->name_max; k++) {
            uint8_t one[2] = { k < n ? u->name_buf[k] : 0xFF, 0xFF };
            if (k < n) ui_text(g, fb, x, 30, one, UI_FG, UI_SH);
            ui_rect(fb, x, 44, 7, 1, k == n && (g->frame & 16) ? 0xFF4040E0u : UI_FG);
            x += 10;
        }
    }
    ui_box(fb, 8, 54, SCREEN_W - 16, 100);
    for (r = 0; r < ROWS; r++)
        for (c = 0; c < COLS; c++) {
            uint8_t one[2] = { cell_code(u->name_page, r, c), 0xFF };
            int x = 26 + c * 20, y = 62 + r * 18;
            if (one[0] != 0xFF) ui_text(g, fb, x, y, one, UI_FG, UI_SH);
            if (u->cursor == r * COLS + c) { ui_rect(fb, x - 3, y + 14, 12, 2, 0xFF4040E0u); }
        }
    {
        static const char *de[3] = { "SEITE", "LÖSCHEN", "OK" }, *en[3] = { "PAGE", "DEL", "OK" };
        for (c = 0; c < 3; c++) {
            int x = 26 + c * 66, y = 62 + ROWS * 18 + 6;
            ui_text_s(g, fb, x, y, ui_de(g) ? de[c] : en[c], UI_FG, UI_SH);
            if (u->cursor == ROWS * COLS + c) ui_cursor(fb, x - 10, y);
        }
    }
    ui_text_s(g, fb, 18, 140, DE(g, "B: löschen  START: OK  SELECT: Seite", "B: delete  START: OK  SELECT: page"), 0xFF707070u, UI_SH);
}
