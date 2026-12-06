/* songrender: render a song of a Gen-3 ROM to a 16-bit stereo WAV.
 * usage: songrender rom.gba map_file song_id seconds out.wav [rate] */
#include "../src/rom.h"
#include "../src/symmap.h"
#include "../src/mp2k.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

int main(int argc, char **argv)
{
    Rom rom; const char *err = "";
    SymMap *map; uint32_t st; unsigned song, rate = 48000;
    double secs; size_t frames = 0, i; int16_t *pcm; Mp2kSongInfo info;
    FILE *f; uint8_t h[44]; int16_t peak = 0;
    if (argc < 6) { fprintf(stderr, "usage: %s rom map song seconds out.wav [rate]\n", argv[0]); return 2; }
    if (rom_load(&rom, argv[1], &err) || !rom.profile) { fprintf(stderr, "rom: %s\n", err); return 1; }
    map = symmap_load(argv[2]);
    if (!map || symmap_lookup(map, "gSongTable", rom.profile->lang == LANG_DE, &st)) { fprintf(stderr, "no gSongTable\n"); return 1; }
    song = (unsigned)atoi(argv[3]); secs = atof(argv[4]); if (argc > 6) rate = (unsigned)atoi(argv[6]);
    if (mp2k_song_info(&rom, st, song, &info)) { fprintf(stderr, "bad song id\n"); return 1; }
    printf("song %u: %u tracks, priority %u, reverb %u\n", song, info.tracks, info.priority, info.reverb);
    pcm = mp2k_render(&rom, st, song, rate, secs, &frames, &err);
    if (!pcm) { fprintf(stderr, "render: %s\n", err); return 1; }
    for (i = 0; i < frames * 2; i++) { int16_t a = pcm[i] < 0 ? -pcm[i] : pcm[i]; if (a > peak) peak = a; }
    memcpy(h, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0", 24);
    le32(h + 4, 36 + (uint32_t)(frames * 4)); le32(h + 24, rate); le32(h + 28, rate * 4);
    h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0; memcpy(h + 36, "data", 4); le32(h + 40, (uint32_t)(frames * 4));
    f = fopen(argv[5], "wb");
    if (!f || fwrite(h, 1, 44, f) != 44 || fwrite(pcm, 4, frames, f) != frames) { fprintf(stderr, "write failed\n"); return 1; }
    fclose(f);
    printf("%zu frames @ %u Hz, peak %d/32767 -> %s\n", frames, rate, peak, argv[5]);
    free(pcm); symmap_free(map); rom_free(&rom);
    return 0;
}
