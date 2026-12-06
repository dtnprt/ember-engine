/* songplay: play a song from a Gen-3 ROM live through SDL2.
 * usage: songplay rom.gba map_file song_id [seconds] */
#include "../src/rom.h"
#include "../src/symmap.h"
#include "../src/mp2k.h"
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>

static void cb(void *ud, Uint8 *stream, int len)
{
    mp2k_mix((Mp2kPlayer *)ud, (int16_t *)stream, (size_t)len / 4);
}

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *map; uint32_t st; Mp2kPlayer *pl;
    SDL_AudioSpec want = {0}, have;
    SDL_AudioDeviceID dev;
    double secs = argc > 4 ? atof(argv[4]) : 60;
    if (argc < 4) { fprintf(stderr, "usage: %s rom map song [seconds]\n", argv[0]); return 2; }
    if (rom_load(&rom, argv[1], &err) || !rom.profile) { fprintf(stderr, "rom: %s\n", err); return 1; }
    map = symmap_load(argv[2]);
    if (!map || symmap_lookup(map, "gSongTable", rom.profile->lang == LANG_DE, &st)) { fprintf(stderr, "no gSongTable\n"); return 1; }
    if (SDL_Init(SDL_INIT_AUDIO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = cb;
    pl = mp2k_open(&rom, st, (unsigned)atoi(argv[3]), 48000, &err);
    if (!pl) { fprintf(stderr, "song: %s\n", err); return 1; }
    want.userdata = pl;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) { fprintf(stderr, "audio: %s\n", SDL_GetError()); return 1; }
    printf("playing on '%s' at %d Hz...\n", SDL_GetCurrentAudioDriver(), have.freq);
    SDL_PauseAudioDevice(dev, 0);
    { Uint32 t0 = SDL_GetTicks(); while ((SDL_GetTicks() - t0) < secs * 1000 && !mp2k_finished(pl)) SDL_Delay(50); }
    SDL_CloseAudioDevice(dev); SDL_Quit();
    mp2k_close(pl); symmap_free(map); rom_free(&rom);
    return 0;
}
