#ifndef MP2K_H
#define MP2K_H
#include "rom.h"
#include <stddef.h>
#include <stdint.h>

/* MP2K / m4a song player (Gen-3 Pokemon music).
 * Reads the song, its voice group and samples straight from the ROM and mixes them
 * in 16-bit stereo at any sample rate. The original hardware mixed 8-bit at 13379 Hz,
 * which is the main reason the GBA sound is muffled; this mixer interpolates samples
 * and runs at e.g. 48 kHz.
 *
 * song_table: file offset of gSongTable (struct Song { header*; u16 ms, me; }). */

typedef struct Mp2kPlayer Mp2kPlayer;

Mp2kPlayer *mp2k_open(const Rom *rom, uint32_t song_table, unsigned song, unsigned rate, const char **err);
void        mp2k_close(Mp2kPlayer *p);
/* Mix `frames` stereo frames (interleaved L/R int16) into out. */
void        mp2k_mix(Mp2kPlayer *p, int16_t *out, size_t frames);
/* Non-zero once all tracks ended and all voices faded out. */
int         mp2k_finished(const Mp2kPlayer *p);

/* Convenience: render `seconds` into a malloc'd buffer (caller frees). *frames = frame count. */
int16_t *mp2k_render(const Rom *rom, uint32_t song_table, unsigned song, unsigned rate,
                     double seconds, size_t *frames, const char **err);

typedef struct { unsigned tracks, priority, reverb; uint32_t header_off, tone_off; } Mp2kSongInfo;
int mp2k_song_info(const Rom *rom, uint32_t song_table, unsigned song, Mp2kSongInfo *info);
#endif
