#ifndef AUDIO_H
#define AUDIO_H
#include "game.h"

/* Game audio: background music, fanfares (pause the music, which resumes afterwards),
 * sound effects and Pokémon cries, all mixed to 16-bit stereo.
 * No platform code: the frontend calls audio_mix from its audio callback and
 * audio_frame once per game frame, both under the same lock. */
int  audio_init(const World *w, unsigned rate);
void audio_frame(Game *g);                  /* consumes the game's audio requests */
void audio_mix(int16_t *out, size_t frames);
void audio_set_volume(int percent);
void audio_shutdown(void);
#endif
