/* ember: the game frontend (SDL2). Shared by the desktop build and the Nintendo Switch build.
 *
 *   ember [game.ember | rom.gba] [symbol_map_dir] [options]
 *
 * The engine plays game packs only. A ROM is converted into a pack next to it on the first start (ember-pack
 * linked in, packbuild.h); without an argument the first .ember or .gba next to the program is used.
 *
 * Desktop controls: arrows/WASD move, Z/Enter/Space = A, X/Backspace/Shift = B,
 *   Enter = START (outside menus also opens the menu), Right Shift = SELECT,
 *   M mute, F1 screenshot, F11 fullscreen, Esc quit. Gamepads work too.
 * Switch: buttons as labelled, + = START, - = SELECT; + and - together quits.
 *
 * Co-op (up to four players in one world, src/coop.h): F5 adds a player who plays on the keyboard, a gamepad
 * held SELECT + START adds a player on that pad; F6 (or SELECT + START on the last player's pad) removes the
 * last one. A player alone on the keyboard keeps the whole keyboard; two players share it:
 *   left:  W A S D move, Space or F = A, Left Shift or G = B, Q = START, E = SELECT
 *   right: arrows move, Right Ctrl or . = A, Right Shift or , = B, Enter = START, Backspace = SELECT
 *
 * Developer options (headless when --script is given):
 *   --map G N --pos X Y   start on a map instead of the title screen
 *   --new                 start a new game directly   --continue  load the save directly
 *   --give SPECIES LEVEL  --wild SPECIES LEVEL  --trainer ID
 *   --flag ID  --teach SLOT MOVE  --item ID QTY  --use KEYITEM  --open pc|pcmenu|nick
 *   --pack PACK           play this game pack (a .ember file or a pack folder)
 *   --script "U16,A2,W30,S1"  tokens: U D L R A B S(tart) E(select) + frame count, W<n> waits
 *   --shot out.png  --scale N  --mute  --save path
 *   --mod DIR             load a Lua mod (a folder with main.lua, e.g. mods/leafgreen); own save file
 *   --opt key=value       picture options (see gfx.h), also kept in ember.cfg next to the save; F2 opens them */
#include "game.h"
#include "audio.h"
#include "png.h"
#include "gfx.h"
#include "intro.h"
#include "title.h"
#include "oak.h"
#include "birch.h"
#include "frconst.h"
#include "mod.h"
#include "pack.h"
#include "packbuild.h"
#include <sys/stat.h>
#include <ctype.h>
#include "gamedata.h"
#include "touch.h"
#include "debug.h"
#include "launcher.h"
#include "coop.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

#define FRAME_SECONDS (1.0 / 59.7275)

static Rom rom; static World world; static Game game;
static Coop coop;
/* input devices of the co-op players: the whole keyboard, its left or right half, gamepad k */
enum { DEV_KB = 1, DEV_KBL = 2, DEV_KBR = 4, DEV_PAD = 8 };
#define DEV_PADS (0xFu * DEV_PAD)
static unsigned dev_of[COOP_MAX] = { DEV_KB | DEV_PADS };
static uint32_t fb[VIEW_MAX_W * VIEW_MAX_H];
static char save_path[1100], cfg_path[1100];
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
    touch_draw(big, view_w * scale, view_h * scale, 0);
    png_write_rgba(path, (const uint8_t *)big, (uint32_t)(view_w * scale), (uint32_t)(view_h * scale));
    free(big);
}

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

/* ---- title screen ------------------------------------------------------------ */

/* Main menu as in the original: light blue background, CONTINUE window with the player's data (name, time,
 * Pokédex, badges) in the gender colour, NEW GAME below; everything outside the selected window is darkened. */
typedef struct {
    int active, cursor, has_save, msg_t, loaded, fade, fade_dir, choice;
    int nsaves, sel, slots[1 + COOP_SLOTS];             /* CONTINUE: LEFT/RIGHT picks the main save (0) or a co-op save (2..) */
} Title;

static int oak_on;                                       /* new game scene running */


/* the saves CONTINUE can load: the main one, then the co-op players' (to play one alone) */
static void title_scan(Title *t)
{
    char p[1100];
    int s;
    t->nsaves = 0; t->sel = 0;
    if (file_exists(save_path)) t->slots[t->nsaves++] = 0;
    for (s = 2; s < 2 + COOP_SLOTS; s++) if (!coop_slot_path(&coop, s, p, sizeof p) && file_exists(p)) t->slots[t->nsaves++] = s;
    t->has_save = t->nsaves > 0;
}
static int title_load(Title *t)
{
    char p[1100];
    int s = t->slots[t->sel];
    if (s) coop_slot_path(&coop, s, p, sizeof p); else snprintf(p, sizeof p, "%s", save_path);
    return save_read(&game, p);
}
static uint32_t *title_fb(void) { fb_stride = view_w; return fb; }

static uint32_t c555(uint16_t c)                            /* BGR555 -> frame buffer (0xAABBGGRR) */
{
    uint32_t r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return 0xFF000000u | (b << 3 | b >> 2) << 16 | (g << 3 | g >> 2) << 8 | (r << 3 | r >> 2);
}
static uint32_t mm_sym(const char *n) { return world_asset(game.world, n); }
static uint32_t rd32(uint32_t o) { const Rom *r = game.world->assets; return o + 4 <= r->size ? (uint32_t)(r->data[o] | r->data[o + 1] << 8 | r->data[o + 2] << 16 | (uint32_t)r->data[o + 3] << 24) : 0; }

/* one tile of the user's window frame (gUserFrames[0]: 9 tiles TL T TR L C R BL B BR) */
static void mm_frame_tile(uint32_t *fb, int x, int y, int t, int hf, int vf)
{
    const Rom *r = game.world->assets;
    uint32_t fr = mm_sym("gUserFrames"), tiles, palo;
    int px, py;
    if (!fr) return;
    tiles = rd32(fr) & 0x1FFFFFF; palo = rd32(fr + 4) & 0x1FFFFFF;
    if (!tiles || !palo || tiles + 9 * 32 > r->size || palo + 32 > r->size) return;
    for (py = 0; py < 8; py++)
        for (px = 0; px < 8; px++) {
            int sx = hf ? 7 - px : px, sy = vf ? 7 - py : py;
            int v = (r->data[tiles + t * 32 + sy * 4 + sx / 2] >> ((sx & 1) * 4)) & 15;
            if (v) fb[(y + py) * view_w + x + px] = c555((uint16_t)(r->data[palo + v * 2] | r->data[palo + v * 2 + 1] << 8));
        }
}
static void mm_window(uint32_t *fb, int tl, int tt, int tw, int th)
{
    int x, y, X = tl * 8, Y = tt * 8;
    for (y = 0; y < th * 8; y++) for (x = 0; x < tw * 8; x++) fb[(Y + y) * view_w + X + x] = c555(0x7FFF);
    mm_frame_tile(fb, X - 8, Y - 8, 0, 0, 0); mm_frame_tile(fb, X + tw * 8, Y - 8, 2, 0, 0);
    mm_frame_tile(fb, X - 8, Y + th * 8, 6, 0, 0); mm_frame_tile(fb, X + tw * 8, Y + th * 8, 8, 0, 0);
    for (x = 0; x < tw; x++) { mm_frame_tile(fb, X + x * 8, Y - 8, 1, 0, 0); mm_frame_tile(fb, X + x * 8, Y + th * 8, 7, 0, 0); }
    for (y = 0; y < th; y++) { mm_frame_tile(fb, X - 8, Y + y * 8, 3, 0, 0); mm_frame_tile(fb, X + tw * 8, Y + y * 8, 5, 0, 0); }
}
static void mm_rom_text(uint32_t *fb, int x, int y, const char *sym, const char *fallback, uint32_t fg, uint32_t sh)
{
    const uint8_t *s = game_text(&world, sym, 0);
    if (s && *s != 0xFF) ui_text(&game, fb, x, y, s, fg, sh);
    else ui_text_s(&game, fb, x, y, fallback, fg, sh);
}

static void mm_render(Title *t)
{
    uint32_t *full = title_fb(), *fb;
    uint32_t fg = c555(0x318C), sh = c555(0x675A), stat = c555(game.save.gender ? (31 | 3 << 5 | 21 << 10) : (4 | 16 << 5 | 31 << 10));
    int i, x0 = (view_w - SCREEN_W) / 2, y0 = (view_h - SCREEN_H) / 2, top, bot;
    int de = ui_de(&game);
    gfx_frame_begin(full, NULL);
    for (i = 0; i < view_w * view_h; i++) full[i] = c555(0x7E51);
    fb = full + y0 * view_w + x0;
    if (t->has_save) {
        char buf[32];
        int k, badges = 0, dex = 0;
        mm_window(fb, 3, 1, 24, 10);
        mm_window(fb, 3, 13, 24, 2);
        ui_text_s(&game, fb, 24 + 2, 8 + 2, de ? "WEITER" : "CONTINUE", fg, sh);
        if (t->nsaves > 1) {                            /* more saves: which one, LEFT/RIGHT for the others */
            char buf[32];
            int i2, j2;
            snprintf(buf, sizeof buf, "%d/%d", t->sel + 1, t->nsaves);
            ui_text_s(&game, fb, 24 + 152, 8 + 2, buf, fg, sh);
            for (i2 = 0; i2 < 7; i2++) for (j2 = 0; j2 < (i2 < 4 ? i2 + 1 : 7 - i2); j2++) {   /* small arrows left and right */
                fb[(8 + 6 + i2) * view_w + 24 + 146 - j2] = fg;
                fb[(8 + 6 + i2) * view_w + 24 + 182 + j2] = fg;
            }
        }
        ui_text_s(&game, fb, 24 + 2, 104 + 2, de ? "NEUES SPIEL" : "NEW GAME", fg, sh);
        mm_rom_text(fb, 26, 8 + 18, "gText_Player", de ? "SPIELER" : "PLAYER", stat, sh);
        ui_text(&game, fb, 24 + 62, 8 + 18, game.save.player_name, stat, sh);
        mm_rom_text(fb, 26, 8 + 34, "gText_Time", de ? "ZEIT" : "TIME", stat, sh);
        snprintf(buf, sizeof buf, "%u:%02u", (unsigned)(game.save.play_frames / 216000u), (unsigned)(game.save.play_frames / 3600u % 60u));
        ui_text_s(&game, fb, 24 + 62, 8 + 34, buf, stat, sh);
        if (flag_get(&game, sys_flag(&game, SF_POKEDEX_GET))) {
            for (k = 1; k < 56 * 8; k++) dex += game.save.caught[k >> 3] >> (k & 7) & 1;
            mm_rom_text(fb, 26, 8 + 50, "gText_Pokedex", "POKéDEX", stat, sh);
            snprintf(buf, sizeof buf, "%d", dex);
            ui_text_s(&game, fb, 24 + 62, 8 + 50, buf, stat, sh);
        }
        for (k = 0; k < 8; k++) badges += flag_get(&game, sys_flag(&game, SF_BADGE01 + k)) != 0;
        mm_rom_text(fb, 26, 8 + 66, "gText_Badges", de ? "ORDEN" : "BADGES", stat, sh);
        snprintf(buf, sizeof buf, "%d", badges);
        ui_text_s(&game, fb, 24 + 62, 8 + 66, buf, stat, sh);
        top = t->cursor == 0 ? 0 : 0x60; bot = t->cursor == 0 ? 0x60 : 0x80;
    } else {
        mm_window(fb, 3, 1, 24, 2);
        ui_text_s(&game, fb, 24 + 2, 8 + 2, de ? "NEUES SPIEL" : "NEW GAME", fg, sh);
        top = 0; bot = 0x20;
    }
    if (t->msg_t > 0) {
        mm_window(fb, 3, 15, 24, 4);
        ui_text_s(&game, fb, 24, 120 + 2, de ? "Der Spielstand ist beschädigt." : "The save file is corrupted.", fg, sh);
        t->msg_t--;
    }
    {                                                   /* WIN0 = selected window; outside darkened by 7/16 */
        int x, y;
        for (y = 0; y < view_h; y++)
            for (x = 0; x < view_w; x++) {
                int sx = x - x0, sy = y - y0;
                uint32_t c, r, g, b;
                if (sx >= 18 && sx < 222 && sy >= top + 2 && sy < bot - 2) continue;
                c = full[y * view_w + x];
                r = c & 0xFF; g = c >> 8 & 0xFF; b = c >> 16 & 0xFF;
                r -= r * 7 / 16; g -= g * 7 / 16; b -= b * 7 / 16;
                full[y * view_w + x] = 0xFF000000u | b << 16 | g << 8 | r;
            }
    }
    if (t->fade) {                                      /* palette fade from/to black */
        int k = t->fade, n = view_w * view_h;
        for (i = 0; i < n; i++) {
            uint32_t c = full[i], r = c & 0xFF, g = c >> 8 & 0xFF, b = c >> 16 & 0xFF;
            r -= r * k / 16; g -= g * k / 16; b -= b * k / 16;
            full[i] = 0xFF000000u | b << 16 | g << 8 | r;
        }
    }
}

/* returns 1 when the menu wants to go back to the title screen */
static int mm_update(Title *t, unsigned pressed)
{
    if (!t->loaded) {                                  /* the menu shows the saved game's data */
        t->loaded = 1; t->fade = 16; t->fade_dir = -2; t->choice = -1;
        if (t->has_save && title_load(t)) { t->msg_t = 120; t->has_save = 0; }
        t->cursor = t->has_save ? 0 : 1;
    }
    if (t->fade_dir) {
        t->fade += t->fade_dir;
        if (t->fade <= 0) { t->fade = 0; t->fade_dir = 0; }
        if (t->fade >= 16) {
            t->fade = 16; t->fade_dir = 0;
            if (t->choice == 2) { t->loaded = 0; return 1; }
            t->active = 0; t->loaded = 0;
            coop_set_host_slot(&coop, t->choice == 0 ? t->slots[t->sel] : 0);   /* saving goes back to the file it came from */
            if (t->choice == 1) {                      /* new game: controls guide, Pikachu, Prof. Oak */
                game_new(&game);
                memset(&game.ui, 0, sizeof game.ui);
                oak_on = 1;
                if (rom_family(game.world->rom) == FAM_FRLG) oak_start(&game);
                else birch_start(&game);                   /* Hoenn: Prof. Birch's speech */
            }
        }
        return 0;
    }
    if (t->has_save && (pressed & (BTN_UP | BTN_DOWN))) { t->cursor ^= 1; game_play_se(&game, 5); }
    if (t->has_save && t->cursor == 0 && t->nsaves > 1 && (pressed & (BTN_LEFT | BTN_RIGHT))) {
        int old = t->sel;
        t->sel = (t->sel + (pressed & BTN_RIGHT ? 1 : t->nsaves - 1)) % t->nsaves;
        if (title_load(t)) { t->sel = old; title_load(t); t->msg_t = 120; }
        game_play_se(&game, 5);
    }
    if (pressed & BTN_A) { game_play_se(&game, 5); t->choice = t->has_save ? t->cursor : 1; t->fade_dir = 2; }
    else if (pressed & BTN_B) { game_play_se(&game, 5); t->choice = 2; t->fade_dir = 2; }
    return 0;
}

/* ---- boot: intro -> title screen -> main menu ---------------------------------------------------------- */
static int boot_step(int *intro_on, int *tscreen_on, Title *menu, unsigned pressed, unsigned held)
{
    if (oak_on) {
        int hoenn = rom_family(game.world->rom) != FAM_FRLG;
        if (!(hoenn ? birch_update(&game, pressed, held) : oak_update(&game, pressed, held))) {
            if (hoenn) birch_end(); else oak_end();
            oak_on = 0;
            game.fade = 16; game.fade_dir = -1;            /* the bedroom fades in */
            game_set_music(&game, game.map_music);
        }
        return 1;
    }
    if (*intro_on) {
        if (!intro_update(&game, pressed)) { intro_end(); *intro_on = 0; *tscreen_on = 1; title_start(&game); }
        return 1;
    }
    if (*tscreen_on) {
        int r = title_update(&game, pressed, held);
        if (r == 1) { title_end(); *tscreen_on = 0; menu->active = 1; }
        else if (r == 2) { title_end(); *tscreen_on = 0; *intro_on = 1; intro_start(&game); }
        return 1;
    }
    return 0;
}

static void boot_render(int intro_on, int tscreen_on)
{
    gfx_frame_begin(title_fb(), NULL);
    if (oak_on) {
        if (rom_family(game.world->rom) == FAM_FRLG) oak_render(&game, fb, view_w, view_h, view_w);
        else birch_render(&game, fb, view_w, view_h, view_w);
    }
    else if (intro_on) intro_render(&game, fb, view_w, view_h, view_w);
    else if (tscreen_on) title_render(&game, fb, view_w, view_h, view_w);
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
    if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_AC_BACK]) b |= BTN_B;
    if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_SPACE]) b |= BTN_A;
    if (k[SDL_SCANCODE_RETURN]) b |= BTN_START;
    if (k[SDL_SCANCODE_RSHIFT]) b |= BTN_SELECT;
    return b;
}

static unsigned keyboard_left(void)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    unsigned b = 0;
    if (k[SDL_SCANCODE_W]) b |= BTN_UP;
    if (k[SDL_SCANCODE_S]) b |= BTN_DOWN;
    if (k[SDL_SCANCODE_A]) b |= BTN_LEFT;
    if (k[SDL_SCANCODE_D]) b |= BTN_RIGHT;
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_F]) b |= BTN_A;
    if (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_G]) b |= BTN_B;
    if (k[SDL_SCANCODE_Q]) b |= BTN_START;
    if (k[SDL_SCANCODE_E]) b |= BTN_SELECT;
    return b;
}

static unsigned keyboard_right(void)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    unsigned b = 0;
    if (k[SDL_SCANCODE_UP]) b |= BTN_UP;
    if (k[SDL_SCANCODE_DOWN]) b |= BTN_DOWN;
    if (k[SDL_SCANCODE_LEFT]) b |= BTN_LEFT;
    if (k[SDL_SCANCODE_RIGHT]) b |= BTN_RIGHT;
    if (k[SDL_SCANCODE_RCTRL] || k[SDL_SCANCODE_PERIOD] || k[SDL_SCANCODE_KP_0]) b |= BTN_A;
    if (k[SDL_SCANCODE_RSHIFT] || k[SDL_SCANCODE_COMMA] || k[SDL_SCANCODE_KP_PERIOD]) b |= BTN_B;
    if (k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_KP_ENTER]) b |= BTN_START;
    if (k[SDL_SCANCODE_BACKSPACE]) b |= BTN_SELECT;
    return b;
}

#ifdef __SWITCH__
/* The Switch's controllers through libnx: pad i = player slot No(i+1) (pad 0 also handheld). A Pro Controller, a
 * Joy-Con pair or handheld play as usual; a single Joy-Con held sideways (after the system's controller screen
 * split a pair, see switch_split_joycons) is turned so that its buttons sit where they would on a pad:
 * A right, B bottom, START top, SELECT left; SL + SR together = - and + together. */
static PadState npad[4];
static int npad_ready;
static void npad_init(void)
{
    int i;
    if (npad_ready) return;
    padConfigureInput(4, HidNpadStyleSet_NpadStandard);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);      /* single Joy-Cons are held sideways */
    padInitialize(&npad[0], HidNpadIdType_No1, HidNpadIdType_Handheld);
    for (i = 1; i < 4; i++) padInitializeWithMask(&npad[i], 1UL << (HidNpadIdType_No1 + i));
    npad_ready = 1;
}
static int pad_present(int i) { npad_init(); padUpdate(&npad[i]); return padIsConnected(&npad[i]); }
static unsigned pad_one(int i, int *quit)
{
    unsigned b = 0;
    u64 k;
    u32 st;
    (void)quit;                                                /* quitting: hold - and + (switch_quit_hold) */
    npad_init();
    padUpdate(&npad[i]);
    if (!padIsConnected(&npad[i])) return 0;
    k = padGetButtons(&npad[i]); st = padGetStyleSet(&npad[i]);
    if (st & HidNpadStyleTag_NpadJoyLeft) {                    /* left Joy-Con sideways: stick left, buttons right */
        if (k & HidNpadButton_Down) b |= BTN_A;
        if (k & HidNpadButton_Left) b |= BTN_B;
        if (k & (HidNpadButton_Right | HidNpadButton_Minus)) b |= BTN_START;
        if (k & HidNpadButton_Up) b |= BTN_SELECT;
        if ((k & HidNpadButton_LeftSL) && (k & HidNpadButton_LeftSR)) b |= BTN_START | BTN_SELECT;
        if (k & HidNpadButton_StickLLeft) b |= BTN_LEFT;
        if (k & HidNpadButton_StickLRight) b |= BTN_RIGHT;
        if (k & HidNpadButton_StickLUp) b |= BTN_UP;
        if (k & HidNpadButton_StickLDown) b |= BTN_DOWN;
        return b;
    }
    if (st & HidNpadStyleTag_NpadJoyRight) {                   /* right Joy-Con sideways */
        if (k & HidNpadButton_X) b |= BTN_A;
        if (k & HidNpadButton_A) b |= BTN_B;
        if (k & (HidNpadButton_Y | HidNpadButton_Plus)) b |= BTN_START;
        if (k & HidNpadButton_B) b |= BTN_SELECT;
        if ((k & HidNpadButton_RightSL) && (k & HidNpadButton_RightSR)) b |= BTN_START | BTN_SELECT;
        if (k & HidNpadButton_StickRLeft) b |= BTN_LEFT;
        if (k & HidNpadButton_StickRRight) b |= BTN_RIGHT;
        if (k & HidNpadButton_StickRUp) b |= BTN_UP;
        if (k & HidNpadButton_StickRDown) b |= BTN_DOWN;
        return b;
    }
    if (k & HidNpadButton_A) b |= BTN_A;
    if (k & (HidNpadButton_B | HidNpadButton_Y)) b |= BTN_B;
    if (k & (HidNpadButton_X | HidNpadButton_Plus)) b |= BTN_START;
    if (k & HidNpadButton_Minus) b |= BTN_SELECT;
    if (k & (HidNpadButton_Left | HidNpadButton_StickLLeft)) b |= BTN_LEFT;
    if (k & (HidNpadButton_Right | HidNpadButton_StickLRight)) b |= BTN_RIGHT;
    if (k & (HidNpadButton_Up | HidNpadButton_StickLUp)) b |= BTN_UP;
    if (k & (HidNpadButton_Down | HidNpadButton_StickLDown)) b |= BTN_DOWN;
    return b;
}
/* a Joy-Con pair or handheld: the only controller there is? (then - and + split it instead of adding a player) */
static int pad_is_pair(int i)
{
    int k, others = 0;
    u32 st = padGetStyleSet(&npad[i]);
    if (!(st & (HidNpadStyleTag_NpadJoyDual | HidNpadStyleTag_NpadHandheld))) return 0;
    for (k = 0; k < 4; k++) if (k != i && padIsConnected(&npad[k])) others++;
    return !others;
}
/* the system's controller screen: Joy-Cons can be held sideways, one per player (up to four) */
static void switch_split_joycons(void)
{
    HidLaControllerSupportArg arg;
    HidLaControllerSupportResultInfo res;
    hidLaCreateControllerSupportArg(&arg);
    arg.hdr.player_count_min = 1; arg.hdr.player_count_max = 4;
    arg.hdr.enable_take_over_connection = 1; arg.hdr.enable_left_justify = 1;
    arg.hdr.enable_permit_joy_dual = 1; arg.hdr.enable_single_mode = 1;
    hidLaShowControllerSupport(&res, &arg);
}
#else
static SDL_GameController *pads[4];
static int pad_present(int i) { return pads[i] != NULL; }
static unsigned pad_one(int i, int *quit)
{
    unsigned b = 0;
    (void)quit;
    {
        SDL_GameController *c = pads[i];
        int ax, ay;
        if (!c) return 0;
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

static unsigned pad_buttons(int *quit)
{
    unsigned b = 0;
    int i;
    for (i = 0; i < 4; i++) {
        unsigned p = pad_one(i, quit);
        if ((p & (BTN_START | BTN_SELECT)) == (BTN_START | BTN_SELECT)) p &= ~(unsigned)(BTN_START | BTN_SELECT);   /* join / quit */
        b |= p;
    }
    return b;
}

/* ---- co-op players and their devices ---- */

static unsigned devices_buttons(unsigned dev, int *quit)
{
    unsigned b = 0;
    int k;
    if (dev & DEV_KB) b |= keyboard_buttons();
    if (dev & DEV_KBL) b |= keyboard_left();
    if (dev & DEV_KBR) b |= keyboard_right();
    for (k = 0; k < 4; k++) if (dev & (DEV_PAD << k)) {
        unsigned p = pad_one(k, quit);
        if ((p & (BTN_START | BTN_SELECT)) == (BTN_START | BTN_SELECT)) p = 0;   /* the join/leave combination */
        b |= p;
    }
    return b;
}

static int owner_of(unsigned dev) { int i; for (i = 0; i < coop.n; i++) if (dev_of[i] & dev) return i; return -1; }

static int live_devices(unsigned dev)
{
    int k, n = (dev & (DEV_KB | DEV_KBL | DEV_KBR)) ? 1 : 0;
    for (k = 0; k < 4; k++) if ((dev & (DEV_PAD << k)) && pad_present(k)) n++;
    return n;
}

static void coop_note(const char *en, const char *de, int n)
{
    char t[96];
    snprintf(t, sizeof t, ui_de(&game) ? de : en, n);
    gen3_encode(t, game.ui.note, sizeof game.ui.note);
    game.ui.note_t = 150;
}

/* a new player on device dev (DEV_KB or one pad): it leaves the player who has it, the keyboard is split
   when its owner has nothing else */
static void coop_join_from(unsigned dev)
{
    const char *err = "";
    int o = owner_of(dev), i;
    unsigned give = dev, old;
    if (coop.n >= COOP_MAX) { coop_note("Four players at most", "Höchstens vier Spieler", 0); return; }
    if (o < 0) return;
    old = dev_of[o];
    if (live_devices(dev_of[o] & ~dev) == 0) {
        if (dev != DEV_KB) return;                              /* the player's only pad: nothing to share */
        give = DEV_KBR;
        dev_of[o] = (dev_of[o] & ~DEV_KB) | DEV_KBL;
    } else dev_of[o] &= ~dev;
    if ((i = coop_join(&coop, &err)) < 0) { fprintf(stderr, "co-op: %s\n", err); dev_of[o] = old; return; }
    dev_of[i] = give;
    coop_note("Player %d joined", "Spieler %d ist dabei", i + 1);
}

static void coop_leave_last(void)
{
    int last = coop.n - 1;
    unsigned d;
    if (last < 1) return;
    d = dev_of[last]; dev_of[last] = 0;
    coop_leave(&coop);
    if ((d & DEV_KBR) && (dev_of[0] & DEV_KBL)) { dev_of[0] &= ~(unsigned)DEV_KBL; d = (d & ~(unsigned)DEV_KBR) | DEV_KB; }
    else if (d & DEV_KBR) { int i; for (i = 0; i < coop.n; i++) if (dev_of[i] & DEV_KBL) { dev_of[i] = (dev_of[i] & ~(unsigned)DEV_KBL) | DEV_KB; break; } d &= ~(unsigned)DEV_KBR; }
    dev_of[0] |= d;
    if (coop.n == 1) { gfx_fx_off = 0; gfx_apply_view(); }
    coop_note("Player %d left", "Spieler %d hat das Spiel verlassen", last + 1);
}

/* SELECT + START on a pad: joins a player on it, or removes its player when that is the last one */
/* SELECT + START together on a pad (on the Switch - and +, or SL + SR on a single Joy-Con): pressed briefly, it adds
 * a player with that pad (or removes that pad's player, if it is the last one; on the Switch a lone Joy-Con pair
 * opens the controller screen to split it); held for two seconds on the Switch, it quits. Returns 1 to quit. */
#define COMBO_QUIT 120
static int pad_combos(int in_game)
{
    static int held[4];
    int k, q = 0, quit = 0;
    for (k = 0; k < 4; k++) {
        unsigned p = pad_one(k, &q);
        if ((p & (BTN_START | BTN_SELECT)) == (BTN_START | BTN_SELECT)) {
#ifdef __SWITCH__
            if (++held[k] == COMBO_QUIT) quit = 1;
#else
            if (held[k] < COMBO_QUIT) held[k]++;
#endif
            continue;
        }
        if (held[k] > 0 && held[k] < COMBO_QUIT && in_game) {      /* released: a short press */
            int o = owner_of(DEV_PAD << k);
#ifdef __SWITCH__
            if (pad_is_pair(k)) { held[k] = 0; switch_split_joycons(); continue; }
#endif
            if (o > 0 && o == coop.n - 1) coop_leave_last();
            else if (o >= 0) coop_join_from(DEV_PAD << k);
        }
        held[k] = 0;
    }
    return quit;
}

static void open_pads(void)
{
    int i, n = SDL_NumJoysticks(), k = 0;
    for (i = 0; i < n && k < 4; i++) {
#ifdef __SWITCH__
        (void)k; npad_init(); break;                            /* libnx reads the controllers (pad_one) */
#else
        if (SDL_IsGameController(i)) pads[k++] = SDL_GameControllerOpen(i);
#endif
    }
}

/* ---- paths --------------------------------------------------------------------- */

/* the first file with extension ext (".gba", ".ember") in dir (dir ends with a separator) */
static int find_file(char *out, size_t n, const char *dir, const char *ext)
{
#ifdef _WIN32
    char pat[1100];
    struct _finddata_t fd;
    intptr_t h;
    snprintf(pat, sizeof pat, "%s*%s", dir, ext);
    if ((h = _findfirst(pat, &fd)) == -1) return -1;
    snprintf(out, n, "%s%s", dir, fd.name);
    _findclose(h);
    return 0;
#else
    DIR *d = opendir(dir[0] ? dir : ".");
    struct dirent *e;
    size_t el = strlen(ext);
    if (!d) return -1;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name), k;
        int same = l > el;
        for (k = 0; same && k < el; k++) same = tolower((unsigned char)e->d_name[l - el + k]) == ext[k];
        if (same) {
            snprintf(out, n, "%s%s", dir, e->d_name);
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return -1;
#endif
}

static int file_exists_in(const char *dir, const char *name)
{
    char p[1200];
    snprintf(p, sizeof p, "%s%s", dir, name);
    return file_exists(p);
}

/* path with its extension replaced by ext */
static void with_ext(char *out, size_t n, const char *path, const char *ext)
{
    const char *dot = strrchr(path, '.'), *sl = strrchr(path, '/');
    size_t l = dot && (!sl || dot > sl) ? (size_t)(dot - path) : strlen(path);
    snprintf(out, n, "%.*s%s", (int)(l < 1000 ? l : 1000), path, ext);
}

static int is_pack_path(const char *p)                      /* a .ember file or a pack folder */
{
    size_t l = strlen(p);
    struct stat st;
    if (l > 6 && !strcmp(p + l - 6, ".ember")) return 1;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}

/* the pack is missing, or an older ember-pack made it: build it (again) from the ROM */
static int pack_outdated(const char *path)
{
    const char *err;
    Pack *p;
    int v;
    if (!file_exists(path)) return 1;
    if (!(p = pack_open(path, &err))) return 1;
    v = pack_manifest_int(p, NULL, "packer", 0);
    pack_close(p);
    return v < EMBER_PACKER;
}

#ifdef __ANDROID__
/* the symbol maps live in the APK (assets/data, listed in index.txt); copy them out once so fopen finds them */
static void android_copy_data(const char *dst)
{
    SDL_RWops *idx = SDL_RWFromFile("data/index.txt", "rb");
    char list[4096], *line, *save;
    size_t n;
    if (!idx) return;
    n = SDL_RWread(idx, list, 1, sizeof list - 1); list[n] = 0; SDL_RWclose(idx);
    for (line = strtok_r(list, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        char src[256], out[1200], buf[65536];
        SDL_RWops *r; FILE *f; size_t k;
        snprintf(out, sizeof out, "%s%s", dst, line);
        snprintf(src, sizeof src, "data/%s", line);
        if (file_exists(out)) continue;
        if (!(r = SDL_RWFromFile(src, "rb"))) continue;
        if ((f = fopen(out, "wb"))) { while ((k = SDL_RWread(r, buf, 1, sizeof buf)) > 0) fwrite(buf, 1, k, f); fclose(f); }
        SDL_RWclose(r);
    }
}
#endif

static int headless;                                        /* --script/--shot runs: no windows, no popups */
static SDL_Window *launch_win; static SDL_Renderer *launch_ren;   /* the game selection's window, kept for the game */

static unsigned keyboard_buttons(void);
static unsigned pad_buttons(int *quit);
static void open_pads(void);

/* the game selection: its own loop before anything is loaded; -1 when the window is closed */
static int choose_game(const LaunchEntry *e, int n)
{
    static uint32_t px[LAUNCH_W * LAUNCH_H];
    static TextRes font;
    SDL_Texture *t;
    unsigned prev = ~0u;
    int cur = 0, quit = 0, de = 0, i, scale = 3;
    for (i = 0; i < n; i++) if (!e[i].is_rom) { de = e[i].german; break; }
    launcher_font(e, n, &font);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER)) return 0;
#ifdef __SWITCH__
    launch_win = SDL_CreateWindow("ember-engine", 0, 0, 1280, 720, SDL_WINDOW_FULLSCREEN);
#else
    launch_win = SDL_CreateWindow("ember-engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, view_w * scale, view_h * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#endif
    if (!launch_win) return 0;
    launch_ren = SDL_CreateRenderer(launch_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!launch_ren) launch_ren = SDL_CreateRenderer(launch_win, -1, SDL_RENDERER_SOFTWARE);
    t = SDL_CreateTexture(launch_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, LAUNCH_W, LAUNCH_H);
    open_pads();
    for (;;) {
        SDL_Event ev;
        unsigned b, press;
        int ow, oh;
        SDL_Rect dst;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) quit = 1;
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) quit = 1;
            if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_JOYDEVICEADDED) open_pads();
            if (ev.type == SDL_FINGERDOWN || ev.type == SDL_FINGERMOTION || ev.type == SDL_FINGERUP)
                touch_finger((long)ev.tfinger.fingerId, ev.type != SDL_FINGERUP, ev.tfinger.x, ev.tfinger.y);
        }
        SDL_GetRendererOutputSize(launch_ren, &ow, &oh);
        b = keyboard_buttons() | pad_buttons(&quit) | touch_buttons(ow, oh);
#ifdef __SWITCH__
        if (pad_combos(0)) quit = 1;                            /* - and + held: quit */
#endif
        if (quit) { SDL_DestroyTexture(t); return -1; }
        press = prev == ~0u ? 0 : b & ~prev;                    /* keys still held from before do not count */
        prev = b;
        if (press & BTN_UP) cur = (cur + n - 1) % n;
        if (press & BTN_DOWN) cur = (cur + 1) % n;
        if (press & (BTN_A | BTN_START)) break;
        launcher_render(px, e, n, cur, &font, de);
        SDL_UpdateTexture(t, NULL, px, LAUNCH_W * 4);
        {                                                       /* whole multiples of 240x160, centred */
            int s = ow / LAUNCH_W < oh / LAUNCH_H ? ow / LAUNCH_W : oh / LAUNCH_H;
            if (s < 1) s = 1;
            dst.w = LAUNCH_W * s; dst.h = LAUNCH_H * s; dst.x = (ow - dst.w) / 2; dst.y = (oh - dst.h) / 2;
        }
        SDL_SetRenderDrawColor(launch_ren, 0, 0, 0, 255);
        SDL_RenderClear(launch_ren);
        SDL_RenderCopy(launch_ren, t, NULL, &dst);
        SDL_RenderPresent(launch_ren);
        SDL_Delay(16);
    }
    SDL_DestroyTexture(t);
    return cur;
}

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
    char rom_path[1024] = "", map_dir[1024] = "", pack_path[1100] = "", dir[1024] = "", msg[1400];
    int group = -1, num = 0, px = -1, py = -1, scale = 3, i, direct = 0;
    int give[6][2], ngive = 0, wild[2] = {0, 0}, trainer = -1;
    const char *open_ui = NULL;
    unsigned flags[32]; int use_item = 0, nflags = 0, teach[8][2], nteach = 0, items[8][2], nitems = 0;
    Title title = {0};
    const char *optv[64]; int optn = 0;
    const char *mod_arg = NULL, *pack_arg = NULL;
    int intro_on = 0, no_intro = 0, tscreen_on = 0, coop_players = 1;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--map") && i + 2 < argc) { group = atoi(argv[i + 1]); num = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--pos") && i + 2 < argc) { px = atoi(argv[i + 1]); py = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-intro")) no_intro = 1;
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) { script = argv[++i]; headless = 1; }
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) save_arg = argv[++i];
        else if (!strcmp(argv[i], "--mute")) muted = 1;
        else if (!strcmp(argv[i], "--coop") && i + 1 < argc) coop_players = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--touch")) touch_show(1);
        else if (!strcmp(argv[i], "--mod") && i + 1 < argc) mod_arg = argv[++i];
        else if (!strcmp(argv[i], "--pack") && i + 1 < argc) pack_arg = argv[++i];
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

    if (rom_arg && is_pack_path(rom_arg)) { pack_arg = rom_arg; rom_arg = NULL; }   /* ember game.ember */
#ifdef __SWITCH__
    romfsInit();
    snprintf(dir, sizeof dir, "sdmc:/switch/ember/");
    if (map_arg) snprintf(map_dir, sizeof map_dir, "%s", map_arg);
    else if (file_exists("sdmc:/switch/ember/firered_de_rev0.map")) snprintf(map_dir, sizeof map_dir, "sdmc:/switch/ember/");
    else snprintf(map_dir, sizeof map_dir, "romfs:/");
#elif defined(__ANDROID__)
    {   /* ROM, pack, saves and config in the app's external files folder (Android/data/<package>/files) */
        const char *ext = SDL_AndroidGetExternalStoragePath(), *in = SDL_AndroidGetInternalStoragePath();
        snprintf(dir, sizeof dir, "%s/", ext ? ext : ".");
        snprintf(map_dir, sizeof map_dir, "%s/", in ? in : ".");
        android_copy_data(map_dir);
        touch_show(1);
    }
#else
    {   /* no argument: a pack or a .gba next to the program, then here */
        char *base = SDL_GetBasePath();
        snprintf(dir, sizeof dir, "%s", base ? base : "");
        if (map_arg) snprintf(map_dir, sizeof map_dir, "%s", map_arg);
        else {
            snprintf(map_dir, sizeof map_dir, "%s", dir);
            if (!file_exists_in(map_dir, "firered_de_rev0.map")) snprintf(map_dir, sizeof map_dir, "%sdata/", dir);
            if (!file_exists_in(map_dir, "firered_de_rev0.map")) snprintf(map_dir, sizeof map_dir, "%s../data/", dir);
            if (!file_exists_in(map_dir, "firered_de_rev0.map")) snprintf(map_dir, sizeof map_dir, "data/");
        }
        SDL_free(base);
    }
#endif
    if (!pack_arg && !rom_arg && !headless) {                 /* several games: let the player choose */
        static LaunchEntry ents[32];
        static char chosen[1000];
        char packs_dir[1100];
        const char *dirs[3];
        int n, nd = 0, k;
        snprintf(packs_dir, sizeof packs_dir, "%spacks/", dir);
        dirs[nd++] = dir; dirs[nd++] = packs_dir;
#if !defined(__SWITCH__) && !defined(__ANDROID__)
        dirs[nd++] = "";
#endif
        n = launcher_scan(ents, 32, dirs, nd);
        if (n > 1) {
            if ((k = choose_game(ents, n)) < 0) return 0;
            snprintf(chosen, sizeof chosen, "%s", ents[k].is_rom ? ents[k].path : ents[k].rom[0] ? ents[k].rom : ents[k].path);
            if (ents[k].is_rom || ents[k].rom[0]) rom_arg = chosen; else pack_arg = chosen;
        }
    }
    if (pack_arg) snprintf(pack_path, sizeof pack_path, "%s", pack_arg);
    else {
        if (rom_arg) snprintf(rom_path, sizeof rom_path, "%s", rom_arg);
        else if (find_file(rom_path, sizeof rom_path, dir, ".gba")
#if !defined(__SWITCH__) && !defined(__ANDROID__)
                 && find_file(rom_path, sizeof rom_path, "", ".gba")
#endif
                ) rom_path[0] = 0;
        if (rom_path[0]) with_ext(pack_path, sizeof pack_path, rom_path, ".ember");   /* the ROM's pack lives next to it */
        else if (find_file(pack_path, sizeof pack_path, dir, ".ember")
#if !defined(__SWITCH__) && !defined(__ANDROID__)
                 && find_file(pack_path, sizeof pack_path, "", ".ember")
#endif
                ) {
            snprintf(msg, sizeof msg, "Kein Spiel gefunden / no game found.\n\nCopy your FireRed/LeafGreen .gba file to\n%s", dir[0] ? dir : "this folder");
            fatal_screen(msg); return 1;
        }
    }
    if (rom_path[0] && pack_outdated(pack_path)) {           /* first start (or an older pack): build it from the ROM */
        char perr[400];
        printf("building the game pack %s from %s ...\n", pack_path, rom_path);
        if (ember_pack_build(rom_path, pack_path, map_dir, perr, sizeof perr)) {
            snprintf(msg, sizeof msg, "ROM: %s\n%s\n(supported: Pokemon FireRed / LeafGreen, German or English)", rom_path, perr);
            fatal_screen(msg); return 1;
        }
    }
    with_ext(save_path, sizeof save_path, pack_path, ".esav");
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

    {   /* the pack's Lua runtime finds mods/lib next to the program */
        char lib[1200], *base = SDL_GetBasePath();
        snprintf(lib, sizeof lib, "%s../mods/lib/script.lua", base ? base : "");
        if (!file_exists(lib)) snprintf(lib, sizeof lib, "%smods/lib/script.lua", base ? base : "");
        if (!file_exists(lib)) snprintf(lib, sizeof lib, "mods/lib/script.lua");
        lib[strlen(lib) - 10] = 0;
        SDL_free(base);
        mod_set_lib_dir(lib);
    }
    if (game_open_pack(&world, &rom, pack_path, &err)) { snprintf(msg, sizeof msg, "%s\n%s", pack_path, err); fatal_screen(msg); return 1; }
    if (mod_arg) {
        if (mod_load(mod_arg, &rom, &err)) { fatal_screen(err); return 1; }
        printf("mod %s loaded\n", mod_name());
    }
    if (game_boot_pack(&world, &err)) { snprintf(msg, sizeof msg, "%s\n%s", pack_path, err); fatal_screen(msg); return 1; }
    if (rom_family(&rom) != FAM_FRLG) no_intro = 1;          /* FireRed intro / title screen only */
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
        if (open_ui && !strncmp(open_ui, "special:", 8)) { unsigned r; if (!extra_special(&game, open_ui + 8, &r)) fprintf(stderr, "no special %s\n", open_ui + 8); }
    } else if (direct == 1) game_new(&game);
    else if (direct == 2) { if (save_read(&game, save_path)) { fprintf(stderr, "cannot load %s\n", save_path); return 1; } }
    else {
        title.active = 1; title.cursor = 1;                 /* the saves are listed once co-op knows the main file */
        if (!no_intro) { title.active = 0; intro_on = 1; intro_start(&game); }
    }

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
    coop_init(&coop, &game, save_path);
    title_scan(&title);
    title.cursor = title.has_save ? 0 : 1;
    if (coop_players > 1 && !title.active && !intro_on) {    /* --coop N: players 2..N on the keyboard and pads */
        for (i = 1; i < coop_players && i < COOP_MAX; i++) if (coop_join(&coop, &err) < 0) { fprintf(stderr, "co-op: %s\n", err); break; } else dev_of[i] = DEV_PAD << (i - 1);
        dev_of[0] = DEV_KB;
    }
    coop.menus = 1;                                         /* players who join from now on choose their save and name */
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
                if (boot_step(&intro_on, &tscreen_on, &title, b & ~prev, b)) { prev = b; game.nsfx = 0; game.cry = 0; continue; }
                if (title.active) { if (mm_update(&title, b & ~prev)) { title.active = 0; tscreen_on = 1; title_start(&game); } prev = b; continue; }
                { int ox = game.x, oy = game.y, om = game.map.num;
                  unsigned bs[COOP_MAX] = { 0 };
                  bs[0] = b;
                  coop_update(&coop, bs);
                  if (getenv("POKE_POS") && (ox != game.x || oy != game.y || om != game.map.num)) fprintf(stderr, "pos %d.%d (%d,%d) frame %lu\n", game.map.group, game.map.num, game.x, game.y, game.frame); }
                game.nsfx = 0; game.cry = 0; game.fanfare = 0;            /* no audio when headless */
                if (game.want_save) { game.want_save = 0; printf("save -> %s: %s\n", coop.save_path[0], (coop.n > 1 ? coop_save_all(&coop) : save_write(&game, coop.save_path[0])) ? "FAILED" : "ok"); }
            }
        }
        if (intro_on || tscreen_on || oak_on) boot_render(intro_on, tscreen_on);
        else if (title.active) mm_render(&title); else coop_render(&coop, fb);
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
        int fast = 0, fps = 0, fps_n = 0; Uint32 fps_t = 0;
        unsigned coop_bs[COOP_MAX] = { 0 };
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER)) { fatal_screen(SDL_GetError()); return 1; }
        if (launch_win) { win = launch_win; ren = launch_ren; SDL_SetWindowSize(win, view_w * scale, view_h * scale); }   /* the game selection's */
        else {
#ifdef __SWITCH__
            win = SDL_CreateWindow("ember-engine", 0, 0, 1280, 720, SDL_WINDOW_FULLSCREEN);
#else
            win = SDL_CreateWindow("ember-engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, view_w * scale, view_h * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#endif
            ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
            if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        }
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
                    (void)0;                                            /* libnx follows new controllers by itself */
#else
                    int k; for (k = 0; k < 4; k++) if (pads[k]) SDL_GameControllerClose(pads[k]); memset(pads, 0, sizeof pads);
#endif
                    open_pads();
                }
                if (e.type == SDL_FINGERDOWN || e.type == SDL_FINGERMOTION || e.type == SDL_FINGERUP)
                    touch_finger((long)e.tfinger.fingerId, e.type != SDL_FINGERUP, e.tfinger.x, e.tfinger.y);
                if (e.type == SDL_APP_WILLENTERBACKGROUND) touch_reset();
                if (e.type == SDL_TEXTINPUT && debug_menu_open()) debug_text(&game, e.text.text);
                if (e.type == SDL_KEYDOWN && debug_menu_open() && !title.active) {    /* the debug menu takes the keyboard */
                    SDL_Keycode k = e.key.keysym.sym;
                    if (k == SDLK_F4) debug_toggle_menu(&game);
                    else debug_key(&game, k == SDLK_UP ? DK_UP : k == SDLK_DOWN ? DK_DOWN : k == SDLK_LEFT ? DK_LEFT : k == SDLK_RIGHT ? DK_RIGHT :
                                          k == SDLK_RETURN || k == SDLK_KP_ENTER ? DK_ENTER : k == SDLK_BACKSPACE ? DK_BACK : k == SDLK_ESCAPE ? DK_ESC : 0);
                    continue;
                }
                if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                    if (e.key.keysym.sym == SDLK_F3 && !title.active) game.dbg_view = !game.dbg_view;
                    if (e.key.keysym.sym == SDLK_F4 && !title.active && !intro_on && !tscreen_on && !oak_on) debug_toggle_menu(&game);
                    if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
                    if (e.key.keysym.sym == SDLK_m) muted = !muted;
                    if (e.key.keysym.sym == SDLK_F1) { save_shot("shot.png", scale); printf("saved shot.png\n"); }
                    if (e.key.keysym.sym == SDLK_F2 && !title.active) menu_open_options(&game);
                    if (e.key.keysym.sym == SDLK_F5 && !title.active && !intro_on && !tscreen_on && !oak_on) coop_join_from(DEV_KB);
                    if (e.key.keysym.sym == SDLK_F6 && !title.active && !intro_on && !tscreen_on && !oak_on) coop_leave_last();
                    if (e.key.keysym.sym == SDLK_F11) { fullscreen = !fullscreen; SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
                }
            }
            b = keyboard_buttons() | pad_buttons(&quit) | touch_buttons(tw, th);
            if (debug_menu_open()) b = 0;
            if (pad_combos(!title.active && !intro_on && !tscreen_on && !oak_on)) quit = 1;
            {
                unsigned bs[COOP_MAX] = { 0 };
                int k;
                if (coop.n > 1) {
                    for (k = 0; k < coop.n; k++) bs[k] = debug_menu_open() ? 0 : devices_buttons(dev_of[k], &quit);
                    bs[0] |= touch_buttons(tw, th);
                } else bs[0] = b;
                memcpy(coop_bs, bs, sizeof bs);
            }
            if (quit) running = 0;
            fast = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_TAB] != 0;      /* fast forward while held */
            now = SDL_GetPerformanceCounter();
            acc += (double)(now - last) / (double)freq * (fast ? 4 : 1); last = now;
            if (acc > (fast ? 1.0 : 0.25)) acc = fast ? 1.0 : 0.25;
            fps_n++;
            if (SDL_GetTicks() - fps_t >= 1000) { fps = fps_n; fps_n = 0; fps_t = SDL_GetTicks(); }
            while (acc >= FRAME_SECONDS) {
                acc -= FRAME_SECONDS;
                if (boot_step(&intro_on, &tscreen_on, &title, b & ~prev, b)) {    /* intro, title screen, Oak (same as headless) */
                    prev = b;
                    if (audio_dev) SDL_LockAudioDevice(audio_dev);
                    audio_frame(&game);
                    if (audio_dev) SDL_UnlockAudioDevice(audio_dev);
                    continue;
                }
                if (title.active) {
                    if (mm_update(&title, b & ~prev)) { title.active = 0; tscreen_on = 1; title_start(&game); }
                    prev = b;
                    if (audio_dev) SDL_LockAudioDevice(audio_dev);
                    audio_frame(&game);
                    if (audio_dev) SDL_UnlockAudioDevice(audio_dev);
                    continue;
                }
                coop_update(&coop, coop_bs);
                if (audio_dev) SDL_LockAudioDevice(audio_dev);
                audio_frame(&game);
                if (audio_dev) SDL_UnlockAudioDevice(audio_dev);
                if (game.want_save) { game.want_save = 0; if (coop.n > 1 ? coop_save_all(&coop) : save_write(&game, coop.save_path[0])) fprintf(stderr, "save failed: %s\n", coop.save_path[0]); }
            }
            if (intro_on || tscreen_on || oak_on) boot_render(intro_on, tscreen_on);
            else if (title.active) mm_render(&title); else coop_render(&coop, fb);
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
                    if (!title.active && !intro_on && !tscreen_on && !oak_on) debug_draw(&game, outbuf, ow, oh, fps, fast);
                    touch_draw(outbuf, ow, oh, b);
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
    coop_end(&coop);
    game_free(&game); pack_close(world.pack); if (world.data) { gamedata_free(world.data); free(world.data); } rom_free(&rom);
#ifdef __SWITCH__
    romfsExit();
#endif
    return 0;
}
