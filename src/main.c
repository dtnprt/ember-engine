/* ember: the game frontend (SDL2). Shared by the desktop build and the Nintendo Switch build.
 *
 *   ember [rom.gba] [map_file] [options]
 *
 * Desktop controls: arrows/WASD move, Z/Enter/Space = A, X/Backspace/Shift = B,
 *   Enter = START (outside menus also opens the menu), Right Shift = SELECT,
 *   M mute, F1 screenshot, F11 fullscreen, Esc quit. Gamepads work too.
 * Switch: buttons as labelled, + = START, - = SELECT; + and - together quits.
 *
 * Developer options (headless when --script is given):
 *   --map G N --pos X Y   start on a map instead of the title screen
 *   --new                 start a new game directly   --continue  load the save directly
 *   --give SPECIES LEVEL  --wild SPECIES LEVEL  --trainer ID
 *   --flag ID  --teach SLOT MOVE  --item ID QTY  --use KEYITEM  --open pc|pcmenu|nick
 *   --script "U16,A2,W30,S1"  tokens: U D L R A B S(tart) E(select) + frame count, W<n> waits
 *   --shot out.png  --scale N  --mute  --save path
 *   --mod DIR             load a Lua mod (a folder with main.lua, e.g. mods/leafgreen); own save file
 *   --opt key=value       picture options (see gfx.h), also kept in ember.cfg next to the save; F2 opens them */
#include "game.h"
#include "audio.h"
#include "png.h"
#include "gfx.h"
#include "mod.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#include <dirent.h>
#endif

#define FRAME_SECONDS (1.0 / 59.7275)

static Rom rom; static SymMap *sym; static World world; static Game game;
static uint32_t fb[VIEW_MAX_W * VIEW_MAX_H];
static char save_path[1024], cfg_path[1100], hack_refs[1100];
static SDL_AudioDeviceID audio_dev;
static int muted;

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    if (muted) { memset(stream, 0, (size_t)len); return; }
    audio_mix((int16_t *)stream, (size_t)len / 4);
}

static void save_shot(const char *path, int scale)
{
    uint32_t *big = malloc((size_t)view_w * view_h * scale * scale * 4);
    if (!big) return;
    gfx_present(fb, view_w, view_h, big, view_w * scale, view_h * scale);
    png_write_rgba(path, (const uint8_t *)big, (uint32_t)(view_w * scale), (uint32_t)(view_h * scale));
    free(big);
}

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

/* ---- title screen ------------------------------------------------------------ */

typedef struct { int active, cursor, has_save, msg_t; } Title;

static uint32_t *title_fb(void) { fb_stride = view_w; return fb; }

static void title_render(Title *t)
{
    static const char *de[2] = { "WEITER", "NEUES SPIEL" }, *en[2] = { "CONTINUE", "NEW GAME" };
    const char **lab = ui_de(&game) ? de : en;
    int i, first = t->has_save ? 0 : 1, y = 64;
    uint32_t *fb = title_fb();
    gfx_frame_begin(fb, NULL);
    for (i = 0; i < view_w * view_h; i++) fb[i] = 0xFF302018u;
    fb = fb + (view_h - SCREEN_H) / 2 * view_w + (view_w - SCREEN_W) / 2;
    ui_box(fb, 8, 8, SCREEN_W - 16, 40);
    ui_text_s(&game, fb, 20, 14, rom.profile && rom.profile->lang == LANG_DE ? "POKéMON FEUERROT / BLATTGRÜN" : "POKéMON FIRERED / LEAFGREEN", UI_FG, UI_SH);
    ui_text_s(&game, fb, 20, 30, "ember-engine", 0xFF9090A0u, UI_SH);
    ui_box(fb, 64, y, 112, 16 * (2 - first) + 12);
    for (i = first; i < 2; i++) {
        ui_text_s(&game, fb, 84, y + 6 + (i - first) * 16, lab[i], UI_FG, UI_SH);
        if (t->cursor == i) ui_cursor(fb, 72, y + 6 + (i - first) * 16);
    }
    if (t->msg_t > 0) { ui_box(fb, 8, SCREEN_H - 32, SCREEN_W - 16, 24); ui_text_s(&game, fb, 16, SCREEN_H - 26, ui_de(&game) ? "Spielstand defekt." : "Save file is damaged.", UI_FG, UI_SH); t->msg_t--; }
}

static void title_update(Title *t, unsigned pressed)
{
    int first = t->has_save ? 0 : 1;
    if (pressed & (BTN_UP | BTN_DOWN)) t->cursor = t->cursor == 1 ? first : 1;
    if (pressed & (BTN_A | BTN_START)) {
        if (t->cursor == 0) {
            if (save_read(&game, save_path)) { t->msg_t = 120; t->has_save = 0; t->cursor = 1; return; }
        } else game_new(&game);
        t->active = 0;
    }
}

/* ---- input --------------------------------------------------------------------- */

static unsigned keyboard_buttons(void)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    unsigned b = 0;
    if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) b |= BTN_UP;
    if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S]) b |= BTN_DOWN;
    if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]) b |= BTN_LEFT;
    if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) b |= BTN_RIGHT;
    if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_LSHIFT]) b |= BTN_B;
    if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_SPACE]) b |= BTN_A;
    if (k[SDL_SCANCODE_RETURN]) b |= BTN_START;
    if (k[SDL_SCANCODE_RSHIFT]) b |= BTN_SELECT;
    return b;
}

#ifdef __SWITCH__
static SDL_Joystick *joys[4];
static unsigned pad_buttons(int *quit)
{
    /* libnx SDL2 joystick buttons: 0 A, 1 B, 2 X, 3 Y, 6 L, 7 R, 10 PLUS, 11 MINUS, 12 left, 13 up, 14 right, 15 down,
       16-19 left stick as d-pad (left, up, right, down) */
    unsigned b = 0;
    int i;
    for (i = 0; i < 4; i++) {
        SDL_Joystick *j = joys[i];
        if (!j) continue;
        if (SDL_JoystickGetButton(j, 0)) b |= BTN_A;
        if (SDL_JoystickGetButton(j, 1) || SDL_JoystickGetButton(j, 3)) b |= BTN_B;
        if (SDL_JoystickGetButton(j, 2)) b |= BTN_START;
        if (SDL_JoystickGetButton(j, 10)) b |= BTN_START;
        if (SDL_JoystickGetButton(j, 11)) b |= BTN_SELECT;
        if (SDL_JoystickGetButton(j, 12) || SDL_JoystickGetButton(j, 16)) b |= BTN_LEFT;
        if (SDL_JoystickGetButton(j, 13) || SDL_JoystickGetButton(j, 17)) b |= BTN_UP;
        if (SDL_JoystickGetButton(j, 14) || SDL_JoystickGetButton(j, 18)) b |= BTN_RIGHT;
        if (SDL_JoystickGetButton(j, 15) || SDL_JoystickGetButton(j, 19)) b |= BTN_DOWN;
        if (SDL_JoystickGetButton(j, 10) && SDL_JoystickGetButton(j, 11)) *quit = 1;
    }
    return b;
}
#else
static SDL_GameController *pads[4];
static unsigned pad_buttons(int *quit)
{
    unsigned b = 0;
    int i;
    (void)quit;
    for (i = 0; i < 4; i++) {
        SDL_GameController *c = pads[i];
        int ax, ay;
        if (!c) continue;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_A)) b |= BTN_A;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B) || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_X)) b |= BTN_B;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START) || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_Y)) b |= BTN_START;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK)) b |= BTN_SELECT;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= BTN_UP;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= BTN_DOWN;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= BTN_LEFT;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= BTN_RIGHT;
        ax = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX); ay = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        if (ax < -16000) b |= BTN_LEFT;
        if (ax > 16000) b |= BTN_RIGHT;
        if (ay < -16000) b |= BTN_UP;
        if (ay > 16000) b |= BTN_DOWN;
    }
    return b;
}
#endif

static void open_pads(void)
{
    int i, n = SDL_NumJoysticks(), k = 0;
    for (i = 0; i < n && k < 4; i++) {
#ifdef __SWITCH__
        joys[k++] = SDL_JoystickOpen(i);
#else
        if (SDL_IsGameController(i)) pads[k++] = SDL_GameControllerOpen(i);
#endif
    }
}

/* ---- paths --------------------------------------------------------------------- */

#ifdef __SWITCH__
static int find_rom(char *out, size_t n, const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return -1;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l > 4 && (!strcmp(e->d_name + l - 4, ".gba") || !strcmp(e->d_name + l - 4, ".GBA"))) {
            snprintf(out, n, "%s%s", dir, e->d_name);
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return -1;
}
#endif

static int headless;                                        /* --script/--shot runs: no windows, no popups */

static void fatal_screen(const char *msg)
{
    fprintf(stderr, "%s\n", msg);
    if (headless) return;
#ifdef __SWITCH__
    consoleInit(NULL);
    printf("ember-engine\n\n%s\n\nPress + to exit.\n", msg);
    {
        PadState pad;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
            consoleUpdate(NULL);
        }
    }
    consoleExit(NULL);
#else
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ember-engine", msg, NULL);
#endif
}

int main(int argc, char **argv)
{
    const char *err = "", *script = NULL, *shot = NULL, *rom_arg = NULL, *map_arg = NULL, *save_arg = NULL;
    char rom_path[1024] = "", map_path[1024] = "", msg[1400];
    int group = -1, num = 0, px = -1, py = -1, scale = 3, i, direct = 0;
    int give[6][2], ngive = 0, wild[2] = {0, 0}, trainer = -1;
    const char *open_ui = NULL;
    unsigned flags[32]; int use_item = 0, nflags = 0, teach[8][2], nteach = 0, items[8][2], nitems = 0;
    Title title = {0};
    const char *optv[64]; int optn = 0;
    const char *mod_arg = NULL;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--map") && i + 2 < argc) { group = atoi(argv[i + 1]); num = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--pos") && i + 2 < argc) { px = atoi(argv[i + 1]); py = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) { script = argv[++i]; headless = 1; }
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) save_arg = argv[++i];
        else if (!strcmp(argv[i], "--mute")) muted = 1;
        else if (!strcmp(argv[i], "--mod") && i + 1 < argc) mod_arg = argv[++i];
        else if (!strcmp(argv[i], "--opt") && i + 1 < argc) { if (optn < 64) optv[optn++] = argv[i + 1]; i++; }
        else if (!strcmp(argv[i], "--new")) direct = 1;
        else if (!strcmp(argv[i], "--continue")) direct = 2;
        else if (!strcmp(argv[i], "--give") && i + 2 < argc && ngive < 6) { give[ngive][0] = atoi(argv[i + 1]); give[ngive++][1] = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--wild") && i + 2 < argc) { wild[0] = atoi(argv[i + 1]); wild[1] = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--trainer") && i + 1 < argc) trainer = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--open") && i + 1 < argc) open_ui = argv[++i];
        else if (!strcmp(argv[i], "--use") && i + 1 < argc) use_item = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--flag") && i + 1 < argc && nflags < 32) flags[nflags++] = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--teach") && i + 2 < argc && nteach < 8) { teach[nteach][0] = atoi(argv[i + 1]); teach[nteach++][1] = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--item") && i + 2 < argc && nitems < 8) { items[nitems][0] = atoi(argv[i + 1]); items[nitems++][1] = atoi(argv[i + 2]); i += 2; }
        else if (argv[i][0] != '-') { if (!rom_arg) rom_arg = argv[i]; else if (!map_arg) map_arg = argv[i]; }
    }

#ifdef __SWITCH__
    romfsInit();
    if (rom_arg) snprintf(rom_path, sizeof rom_path, "%s", rom_arg);
    else if (find_rom(rom_path, sizeof rom_path, "sdmc:/switch/ember/")) {
        fatal_screen("Keine ROM gefunden / no ROM found.\n\nCopy your FireRed/LeafGreen .gba file to\nsdmc:/switch/ember/");
        return 1;
    }
    if (map_arg) snprintf(map_path, sizeof map_path, "%s", map_arg);
    else if (file_exists("sdmc:/switch/ember/firered_de_rev0.map")) snprintf(map_path, sizeof map_path, "sdmc:/switch/ember/firered_de_rev0.map");
    else snprintf(map_path, sizeof map_path, "romfs:/firered_de_rev0.map");
    snprintf(save_path, sizeof save_path, "sdmc:/switch/ember/ember.sav");
#else
    snprintf(rom_path, sizeof rom_path, "%s", rom_arg ? rom_arg : "rom.gba");
    if (map_arg) snprintf(map_path, sizeof map_path, "%s", map_arg);
    else {
        char *base = SDL_GetBasePath();
        snprintf(map_path, sizeof map_path, "%sfirered_de_rev0.map", base ? base : "");
        if (!file_exists(map_path)) snprintf(map_path, sizeof map_path, "%s../data/firered_de_rev0.map", base ? base : "");
        if (!file_exists(map_path)) snprintf(map_path, sizeof map_path, "data/firered_de_rev0.map");
        SDL_free(base);
    }
    {
        const char *dot = strrchr(rom_path, '.');
        size_t l = dot ? (size_t)(dot - rom_path) : strlen(rom_path);
        snprintf(save_path, sizeof save_path, "%.*s.esav", (int)(l < 1000 ? l : 1000), rom_path);
    }
#endif
    if (mod_arg && !save_arg) {                             /* a mod gets its own save next to the ROM's */
        char *dot = strrchr(save_path, '.');
        const char *mn = mod_arg + strlen(mod_arg);
        int ml;
        while (mn > mod_arg && mn[-1] == '/') mn--;
        ml = (int)(mn - mod_arg);
        while (mn > mod_arg && mn[-1] != '/') mn--;
        ml -= (int)(mn - mod_arg);
        if (dot) *dot = 0;
        snprintf(save_path + strlen(save_path), sizeof save_path - strlen(save_path), ".%.*s.esav", ml, mn);
    }
    if (save_arg) snprintf(save_path, sizeof save_path, "%s", save_arg);
    {                                                       /* picture options: ember.cfg next to the save, then --opt */
        const char *sl = strrchr(save_path, '/');
        char dir[1024];
        snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - save_path + 1) : 0, save_path);
        snprintf(cfg_path, sizeof cfg_path, "%sember.cfg", dir);
        gfx_set_dir(dir);
        gfx_load(cfg_path);
        for (i = 0; i < optn; i++) {
            char kv[128], *eq;
            snprintf(kv, sizeof kv, "%s", optv[i]);
            eq = strchr(kv, '=');
            if (!eq) { fprintf(stderr, "--opt wants key=value: %s\n", kv); continue; }
            *eq = 0;
            if (gfx_set(kv, eq + 1)) fprintf(stderr, "unknown option %s=%s\n", kv, eq + 1);
        }
        gfx_apply_view();
    }

    if (!rom_load(&rom, rom_path, &err) && !rom.profile) {    /* a ROM hack? match its code against FireRed (USA) */
        char refs[1100];
        const char *sl = strrchr(map_path, '/');
        size_t np;
        const RomProfile *pr = rom_profiles(&np);
        int m;
        snprintf(refs, sizeof refs, "%.*sfirered_us_rev0.refs", sl ? (int)(sl - map_path + 1) : 0, map_path);
        m = symmap_refs_match(refs, rom.data, rom.size);
        if (m >= 600) {
            rom.profile = &pr[0]; rom.hack = 1;
            snprintf(hack_refs, sizeof hack_refs, "%s", refs);
            printf("ROM hack \"%s\" (%s): %d.%d%% of the code matches %s\n", rom.title, rom.code, m / 10, m % 10, pr[0].name);
        } else err = m ? "unknown ROM (not close enough to FireRed USA Rev 0)" : "unknown ROM";
    }
    if (!rom.data || !rom.profile) {
        snprintf(msg, sizeof msg, "ROM: %s\n%s\n(supported: Pokemon FireRed / LeafGreen, German or English)", rom_path, err);
        fatal_screen(msg); return 1;
    }
    sym = symmap_load(map_path);
    if (sym && rom.hack) printf("  %d tables moved by the hack\n", symmap_follow_refs(sym, hack_refs, rom.data, rom.size, 1));
    if (sym && mod_arg) {
        if (mod_load(mod_arg, &rom, sym, &err)) { fatal_screen(err); return 1; }
        printf("mod %s loaded\n", mod_name());
    }
    if (!sym || world_init(&world, &rom, sym, &err)) {
        snprintf(msg, sizeof msg, "symbol map %s: %s", map_path, sym ? err : "cannot read");
        fatal_screen(msg); return 1;
    }
    if (game_init(&game, &world, group >= 0 ? group : 4, group >= 0 ? num : 1, 0, 0, &err)) { fatal_screen(err); return 1; }
    srand((unsigned)SDL_GetTicks() ^ (unsigned)(uintptr_t)&game);
    mod_bind_game(&game);

    if (group >= 0) {                                       /* developer start */
        if (px >= 0) { game.x = px; game.y = py; }
        for (i = 0; i < ngive; i++) game_give_mon(&game, (unsigned)give[i][0], give[i][1]);
        game.save.escape_group = -1;
        for (i = 0; i < nflags; i++) flag_set(&game, flags[i], 1);
        for (i = 0; i < nteach; i++) if (teach[i][0] < game.save.nparty) { game.save.party[teach[i][0]].moves[3] = (uint16_t)teach[i][1]; game.save.party[teach[i][0]].pp[3] = (uint8_t)mon_max_pp(&world, &game.save.party[teach[i][0]], 3); }
        for (i = 0; i < nitems; i++) bag_add(&game, (unsigned)items[i][0], items[i][1]);
        if (use_item) field_use_key_item(&game, (unsigned)use_item);
        if (wild[0]) battle_start_wild(&game, (unsigned)wild[0], wild[1]);
        if (trainer >= 0) battle_start_trainer(&game, (unsigned)trainer, 0, 0);
        if (open_ui && !strcmp(open_ui, "pc")) {
            Mon m; int k;
            for (k = 0; k < 8; k++) { mon_create(&world, &m, (unsigned)(10 + k * 3), 5 + k, (uint32_t)k * 77u); box_store(&game, &m); }
            pc_open_storage(&game);
        }
        if (open_ui && !strcmp(open_ui, "pcmenu")) pc_open_menu(&game);
        if (open_ui && !strcmp(open_ui, "nick") && game.save.nparty) nick_ask_open(&game, &game.save.party[0]);
    } else if (direct == 1) game_new(&game);
    else if (direct == 2) { if (save_read(&game, save_path)) { fprintf(stderr, "cannot load %s\n", save_path); return 1; } }
    else { title.active = 1; title.has_save = file_exists(save_path); title.cursor = title.has_save ? 0 : 1; }

    if (getenv("POKE_DEBUG")) {
        int k;
        for (k = 0; k < game.map.nwarp; k++) printf("  warp %d: (%d,%d) -> %d.%d #%d\n", k, game.map.warp[k].x, game.map.warp[k].y, game.map.warp[k].group, game.map.warp[k].num, game.map.warp[k].warp_id);
        for (k = 0; k < game.map.nobj; k++) printf("  obj %d id %d: gfx %d at (%d,%d) mv %d flag %x script %08x\n", k, game.map.obj[k].local_id, game.map.obj[k].gfx, game.map.obj[k].x, game.map.obj[k].y, game.map.obj[k].movement, game.map.obj[k].flag, game.map.obj[k].script);
        for (k = 0; k < game.map.ncoord; k++) printf("  coord %d: (%d,%d) var %04x=%d script %08x\n", k, game.map.coord[k].x, game.map.coord[k].y, game.map.coord[k].var, game.map.coord[k].value, game.map.coord[k].script);
        printf("  player (%d,%d) map %d.%d fish %d/%d avatar %d\n", game.x, game.y, game.map.group, game.map.num, game.fish_state, game.fish_t, game.save.avatar);
        if (getenv("POKE_GRID")) {
            int x, y;
            for (y = 0; y < game.map.h; y++) {
                printf("  %3d ", y);
                for (x = 0; x < game.map.w; x++) {
                    unsigned b = game_behavior_at(&game, x, y); uint16_t c = map_block(&game.map, x, y);
                    putchar(x == game.x && y == game.y ? '@' : field_surfable(b) ? '~' : b == 0x02 ? '"' : ((c >> 10) & 3) ? '#' : '.');
                }
                putchar('\n');
            }
        }
    }
    if (script) {                                           /* headless test run */
        const char *p = script;
        unsigned prev = 0;
        while (*p) {
            unsigned btn = 0; int frames = 0, wait = 0;
            for (; *p && *p != ','; p++) {
                switch (*p) {
                case 'U': btn |= BTN_UP; break; case 'D': btn |= BTN_DOWN; break;
                case 'L': btn |= BTN_LEFT; break; case 'R': btn |= BTN_RIGHT; break;
                case 'B': btn |= BTN_B; break; case 'A': btn |= BTN_A; break;
                case 'S': btn |= BTN_START; break; case 'E': btn |= BTN_SELECT; break;
                case 'W': wait = 1; break;
                default: if (*p >= '0' && *p <= '9') frames = frames * 10 + (*p - '0'); }
            }
            if (*p == ',') p++;
            while (frames-- > 0) {
                unsigned b = wait ? 0 : btn;
                if (title.active) { title_update(&title, b & ~prev); prev = b; continue; }
                { int ox = game.x, oy = game.y, om = game.map.num;
                  game_update(&game, b);
                  if (getenv("POKE_POS") && (ox != game.x || oy != game.y || om != game.map.num)) fprintf(stderr, "pos %d.%d (%d,%d) frame %lu\n", game.map.group, game.map.num, game.x, game.y, game.frame); }
                game.nsfx = 0; game.cry = 0; game.fanfare = 0;            /* no audio when headless */
                if (game.want_save) { game.want_save = 0; printf("save -> %s: %s\n", save_path, save_write(&game, save_path) ? "FAILED" : "ok"); }
            }
        }
        if (title.active) title_render(&title); else game_render(&game, fb);
        if (getenv("POKE_DEBUG")) { int k; for (k = 0; k < game.map.nobj; k++) printf("  objstate %d id %d gfx %d: active %d removed %d hidden %d at (%d,%d) perm (%d,%d) flag %x=%d\n", k, game.map.obj[k].local_id, game.map.obj[k].gfx, game.objs[k].active, game.objs[k].removed, game.objs[k].hidden, game.objs[k].x, game.objs[k].y, game.map.obj[k].x, game.map.obj[k].y, game.map.obj[k].flag, game.map.obj[k].flag ? flag_get(&game, game.map.obj[k].flag) : 0); printf("  script active %d wait %d pc %06x  fade %d/%d  battle %d phase %d  ui %d  msg %d\n", game.script.active, game.script.wait, game.script.pc, game.fade, game.fade_dir, game.bt.active, game.bt.phase, game.ui.mode, game.msg.state); }
        printf("end: map %d.%d at (%d,%d) facing %d, party %d, money %u\n", game.map.group, game.map.num, game.x, game.y, game.facing, game.save.nparty, (unsigned)game.save.money);
        if (shot) { save_shot(shot, scale); printf("screenshot -> %s\n", shot); }
    } else {
        SDL_Window *win; SDL_Renderer *ren; SDL_Texture *tex;
        uint32_t *outbuf = NULL; int tw = 0, th = 0;
        SDL_AudioSpec want, have;
        int running = 1, fullscreen = 0;
        unsigned prev = 0;
        Uint64 last, freq; double acc = 0;
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER)) { fatal_screen(SDL_GetError()); return 1; }
#ifdef __SWITCH__
        win = SDL_CreateWindow("ember-engine", 0, 0, 1280, 720, SDL_WINDOW_FULLSCREEN);
#else
        win = SDL_CreateWindow("ember-engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, view_w * scale, view_h * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#endif
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        tex = NULL;                                         /* made at window size: gfx_present scales in C */
        open_pads();
        audio_init(&world, 48000);
        memset(&want, 0, sizeof want);
        want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = audio_cb;
        audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
        freq = SDL_GetPerformanceFrequency(); last = SDL_GetPerformanceCounter();
        while (running) {
            SDL_Event e; unsigned b; Uint64 now; int quit = 0;
#ifdef __SWITCH__
            if (!appletMainLoop()) break;
#endif
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) running = 0;
                if (e.type == SDL_JOYDEVICEADDED || e.type == SDL_CONTROLLERDEVICEADDED) {
#ifdef __SWITCH__
                    int k; for (k = 0; k < 4; k++) if (joys[k]) SDL_JoystickClose(joys[k]); memset(joys, 0, sizeof joys);
#else
                    int k; for (k = 0; k < 4; k++) if (pads[k]) SDL_GameControllerClose(pads[k]); memset(pads, 0, sizeof pads);
#endif
                    open_pads();
                }
                if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                    if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
                    if (e.key.keysym.sym == SDLK_m) muted = !muted;
                    if (e.key.keysym.sym == SDLK_F1) { save_shot("shot.png", scale); printf("saved shot.png\n"); }
                    if (e.key.keysym.sym == SDLK_F2 && !title.active) menu_open_options(&game);
                    if (e.key.keysym.sym == SDLK_F11) { fullscreen = !fullscreen; SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
                }
            }
            b = keyboard_buttons() | pad_buttons(&quit);
            if (quit) running = 0;
            now = SDL_GetPerformanceCounter();
            acc += (double)(now - last) / (double)freq; last = now;
            if (acc > 0.25) acc = 0.25;
            while (acc >= FRAME_SECONDS) {
                acc -= FRAME_SECONDS;
                if (title.active) { title_update(&title, b & ~prev); prev = b; continue; }
                game_update(&game, b);
                if (audio_dev) SDL_LockAudioDevice(audio_dev);
                audio_frame(&game);
                if (audio_dev) SDL_UnlockAudioDevice(audio_dev);
                if (game.want_save) { game.want_save = 0; if (save_write(&game, save_path)) fprintf(stderr, "save failed: %s\n", save_path); }
            }
            if (title.active) title_render(&title); else game_render(&game, fb);
            if (gfx_dirty) gfx_save(cfg_path);
            {
                int ow, oh;
                if (SDL_GetRendererOutputSize(ren, &ow, &oh) || ow < 1 || oh < 1) { ow = view_w * scale; oh = view_h * scale; }
                if (ow != tw || oh != th || !tex) {
                    if (tex) SDL_DestroyTexture(tex);
                    free(outbuf);
                    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, ow, oh);
                    outbuf = malloc((size_t)ow * oh * 4);
                    tw = ow; th = oh;
                }
                gfx_window(ow, oh);                         /* view=auto follows the window */
                if (tex && outbuf) {
                    gfx_present(fb, view_w, view_h, outbuf, ow, oh);
                    SDL_UpdateTexture(tex, NULL, outbuf, ow * 4);
                }
            }
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren); if (tex) SDL_RenderCopy(ren, tex, NULL, NULL); SDL_RenderPresent(ren);
        }
        free(outbuf);
        if (audio_dev) SDL_CloseAudioDevice(audio_dev);
        audio_shutdown();
        SDL_Quit();
    }
    game_free(&game); symmap_free(sym); rom_free(&rom);
#ifdef __SWITCH__
    romfsExit();
#endif
    return 0;
}
