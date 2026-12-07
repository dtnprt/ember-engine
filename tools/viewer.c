/* viewer: walk around the game world (map, collision, connections, warps, NPCs, music).
 *
 *   viewer rom.gba map_file [--map G N] [--pos X Y] [--scale S] [--mute]
 *          [--script "D32,L16,RB40,W30"] [--shot out.png]
 *
 * Interactive: arrows/WASD move, X or Shift runs, M mute, F1 screenshot, Esc quit.
 * With --script the game runs headless (no window/audio) and writes --shot at the end.
 * Script tokens: letters U D L R (direction) B (run) + frame count, W<n> waits. */
#include "../src/game.h"
#include "../src/mp2k.h"
#include "../src/png.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_SECONDS (1.0 / 59.7275)

static void save_shot(const char *path, const uint32_t *fb, int scale)
{
    uint32_t *big = malloc((size_t)SCREEN_W * SCREEN_H * scale * scale * 4);
    int x, y;
    if (!big) return;
    for (y = 0; y < SCREEN_H * scale; y++)
        for (x = 0; x < SCREEN_W * scale; x++)
            big[y * SCREEN_W * scale + x] = fb[(y / scale) * SCREEN_W + x / scale];
    png_write_rgba(path, (const uint8_t *)big, SCREEN_W * scale, SCREEN_H * scale);
    free(big);
}

static void settle_start(Game *g)
{
    int best = 1 << 30, bx = g->x, by = g->y, x, y;
    for (y = 0; y < g->map.h; y++)
        for (x = 0; x < g->map.w; x++) {
            uint16_t b = g->map.grid[y * g->map.w + x];
            int d = abs(x - g->x) + abs(y - g->y);
            if (!((b >> 10) & 3) && d < best) { best = d; bx = x; by = y; }
        }
    g->x = bx; g->y = by;
}

/* ---- audio ------------------------------------------------------------------- */
static SDL_AudioDeviceID audio_dev;
static Mp2kPlayer *player;
static int current_song = -1, muted;
static const Rom *g_rom; static uint32_t g_song_table;

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    if (player && !muted) mp2k_mix(player, (int16_t *)stream, (size_t)len / 4);
    else memset(stream, 0, (size_t)len);
}

static void switch_song(int song)
{
    const char *err = "";
    Mp2kPlayer *np = NULL, *old;
    if (song == current_song) return;
    if (song > 0) np = mp2k_open(g_rom, g_song_table, (unsigned)song, 48000, &err);
    SDL_LockAudioDevice(audio_dev);
    old = player; player = np; current_song = song;
    SDL_UnlockAudioDevice(audio_dev);
    if (old) mp2k_close(old);
}

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *sym; World world; Game game;
    int group = 3, num = 0, px = -1, py = -1, scale = 3, i;
    const char *script = NULL, *shot = NULL;
    int give[6][2], ngive = 0, wild[2] = {0, 0}, trainer = -1;
    static uint32_t fb[SCREEN_W * SCREEN_H];

    if (argc < 3) { fprintf(stderr, "usage: %s rom map_file [options]\n", argv[0]); return 2; }
    for (i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--map") && i + 2 < argc) { group = atoi(argv[i + 1]); num = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--pos") && i + 2 < argc) { px = atoi(argv[i + 1]); py = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--mute")) muted = 1;
        else if (!strcmp(argv[i], "--give") && i + 2 < argc) { give[ngive][0] = atoi(argv[i + 1]); give[ngive++][1] = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--wild") && i + 2 < argc) { wild[0] = atoi(argv[i + 1]); wild[1] = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "--trainer") && i + 1 < argc) trainer = atoi(argv[++i]);
    }
    if (rom_load(&rom, argv[1], &err) || !rom.profile) { fprintf(stderr, "rom: %s\n", err); return 1; }
    sym = symmap_open(argv[2], &rom);
    if (!sym || world_init(&world, &rom, sym, &err)) { fprintf(stderr, "world: %s\n", err); return 1; }
    g_rom = &rom; g_song_table = world.song_table;
    if (game_init(&game, &world, group, num, 0, 0, &err)) { fprintf(stderr, "game: %s\n", err); return 1; }
    game.x = px >= 0 ? px : game.map.w / 2; game.y = py >= 0 ? py : game.map.h / 2;
    if (px < 0) settle_start(&game);
    for (i = 0; i < ngive; i++) game_give_mon(&game, (unsigned)give[i][0], give[i][1]);
    if (wild[0]) battle_start_wild(&game, (unsigned)wild[0], wild[1]);
    if (trainer >= 0) battle_start_trainer(&game, (unsigned)trainer, 0, 0);
    printf("%s  map %d.%d (%dx%d), music %d, start (%d,%d)\n", rom.profile->name, group, num, game.map.w, game.map.h, game.map.music, game.x, game.y);

    if (getenv("POKE_DEBUG")) {
        int k;
        for (k = 0; k < game.map.nwarp; k++) printf("  warp %d: (%d,%d) -> %d.%d #%d\n", k, game.map.warp[k].x, game.map.warp[k].y, game.map.warp[k].group, game.map.warp[k].num, game.map.warp[k].warp_id);
        for (k = 0; k < game.map.nobj; k++) printf("  obj %d: gfx %d at (%d,%d) mv %d\n", k, game.map.obj[k].gfx, game.map.obj[k].x, game.map.obj[k].y, game.map.obj[k].movement);
        for (k = 0; k < game.map.nbg; k++) printf("  bg %d: (%d,%d) kind %d script %08x\n", k, game.map.bg[k].x, game.map.bg[k].y, game.map.bg[k].kind, game.map.bg[k].script);
        for (k = -2; k <= 2; k++) printf("  block(%d,%d)=%04x attr=%08x\n", game.x, game.y + k, map_block(&game.map, game.x, game.y + k), map_attr(&game.map, map_block(&game.map, game.x, game.y + k) & 0x3FF));
        for (k = 0; k < game.map.ncoord; k++) printf("  coord %d: (%d,%d) var %04x=%d script %08x\n", k, game.map.coord[k].x, game.map.coord[k].y, game.map.coord[k].var, game.map.coord[k].value, game.map.coord[k].script);
        for (k = 0; k < game.map.nconn; k++) printf("  conn %d: dir %d offset %d -> %d.%d\n", k, game.map.conn[k].dir, game.map.conn[k].offset, game.map.conn[k].group, game.map.conn[k].num);
    }
    if (script) {                                           /* headless */
        const char *p = script;
        while (*p) {
            unsigned btn = 0; int frames = 0, wait = 0;
            for (; *p && *p != ','; p++) {
                switch (*p) {
                case 'U': btn |= BTN_UP; break; case 'D': btn |= BTN_DOWN; break;
                case 'L': btn |= BTN_LEFT; break; case 'R': btn |= BTN_RIGHT; break;
                case 'B': btn |= BTN_B; break; case 'A': btn |= BTN_A; break;
                case 'W': wait = 1; break;
                default: if (*p >= '0' && *p <= '9') frames = frames * 10 + (*p - '0'); }
            }
            if (*p == ',') p++;
            while (frames-- > 0) game_update(&game, wait ? 0 : btn);
        }
        game_render(&game, fb);
        printf("end: map %d.%d at (%d,%d) facing %d\n", game.map.group, game.map.num, game.x, game.y, game.facing);
        if (shot) { save_shot(shot, fb, scale); printf("screenshot -> %s\n", shot); }
    } else {
        SDL_Window *win; SDL_Renderer *ren; SDL_Texture *tex;
        SDL_AudioSpec want = {0}, have;
        int running = 1; Uint64 last, freq; double acc = 0;
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
        win = SDL_CreateWindow("ember-engine", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W * scale, SCREEN_H * scale, 0);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
        if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
        want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = audio_cb;
        audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
        freq = SDL_GetPerformanceFrequency(); last = SDL_GetPerformanceCounter();
        while (running) {
            SDL_Event e; const Uint8 *k; unsigned b = 0; Uint64 now;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) running = 0;
                if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                    if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
                    if (e.key.keysym.sym == SDLK_m) muted = !muted;
                    if (e.key.keysym.sym == SDLK_F1) { save_shot("shot.png", fb, scale); printf("saved shot.png\n"); }
                }
            }
            k = SDL_GetKeyboardState(NULL);
            if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) b |= BTN_UP;
            if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S]) b |= BTN_DOWN;
            if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]) b |= BTN_LEFT;
            if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) b |= BTN_RIGHT;
            if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_LSHIFT]) b |= BTN_B;
            if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_SPACE]) b |= BTN_A;
            now = SDL_GetPerformanceCounter();
            acc += (double)(now - last) / (double)freq; last = now;
            if (acc > 0.25) acc = 0.25;
            while (acc >= FRAME_SECONDS) { game_update(&game, b); acc -= FRAME_SECONDS; }
            if (audio_dev && game.want_music >= 0) switch_song(game.want_music);
            game_render(&game, fb);
            SDL_UpdateTexture(tex, NULL, fb, SCREEN_W * 4);
            SDL_RenderClear(ren); SDL_RenderCopy(ren, tex, NULL, NULL); SDL_RenderPresent(ren);
            { char t[96]; snprintf(t, sizeof t, "ember-engine  map %d.%d  (%d,%d)  song %d%s", game.map.group, game.map.num, game.x, game.y, current_song, muted ? " [muted]" : "");
              if (!(game.frame & 15)) SDL_SetWindowTitle(win, t); }
            SDL_Delay(1);
        }
        if (audio_dev) SDL_CloseAudioDevice(audio_dev);
        if (player) mp2k_close(player);
        SDL_Quit();
    }
    game_free(&game); symmap_free(sym); rom_free(&rom);
    return 0;
}
