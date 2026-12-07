/* Game audio mixer: music, fanfare, sound effects and cries. */
#include "audio.h"
#include "mp2k.h"
#include "pack.h"
#include <stdlib.h>
#include <string.h>

#define NSE 4

static const World *W;
static unsigned Rate;
static Mp2kPlayer *music, *fanfare, *se[NSE];
static int music_song = -1, volume = 100;
static int16_t *cry_pcm; static size_t cry_len, cry_pos; static double cry_step, cry_frac;
static int16_t *tmp; static size_t tmp_len;

static uint32_t sym_off(const char *name)
{
    uint32_t o;
    return symmap_lookup(W->sym, name, &o) ? 0 : o;
}

int audio_init(const World *w, unsigned rate)
{
    W = w; Rate = rate;
    return w->sound_table ? 0 : -1;
}

static Mp2kPlayer *open_song(int song)
{
    const char *err = "";
    return song > 0 ? mp2k_open(W->sound, W->sound_table, (unsigned)song, Rate, &err) : NULL;
}

static unsigned cry_id(unsigned species)
{
    unsigned i = species - 1;
    uint32_t t;
    if (i <= 250) return i;
    if (i < 276) return 200;
    if (W->pack && W->sound != W->rom) { int c = pack_cry_id(W->pack, i - 276); return c < 0 ? 0 : (unsigned)c; }
    t = sym_off("sHoennSpeciesIdToCryId");
    return t && t + (i - 276) * 2 + 1 < W->rom->size ? (unsigned)(W->rom->data[t + (i - 276) * 2] | W->rom->data[t + (i - 276) * 2 + 1] << 8) : 0;
}

static void start_cry(unsigned species)
{
    static const int8_t lut[16] = { 0, 1, 4, 9, 16, 25, 36, 49, -64, -49, -36, -25, -16, -9, -4, -1 };
    const Rom *r = W->rom;
    uint32_t tbl = sym_off("gCryTable"), wav, flags, pitch, size, i;
    const uint8_t *d;
    if (!species || species > 440) return;
    if (W->pack && W->sound != W->rom) {                 /* a pack's cries: decoded 8-bit WAV */
        int8_t *pcm; uint32_t n;
        if (pack_cry(W->pack, cry_id(species), &pcm, &n, &pitch)) return;
        free(cry_pcm); cry_pcm = malloc((n ? n : 1) * sizeof *cry_pcm); cry_len = 0;
        if (cry_pcm) for (i = 0; i < n; i++) cry_pcm[cry_len++] = (int16_t)(pcm[i] * 256);
        free(pcm);
        cry_pos = 0; cry_frac = 0;
        cry_step = (pitch / 1024.0) / Rate;
        if (cry_step <= 0) cry_step = 13379.0 / Rate;
        return;
    }
    if (!tbl) return;
    wav = rom_u32(r, tbl + cry_id(species) * 12 + 4);
    if ((wav >> 24) != 8) return;
    wav &= 0xFFFFFF;
    if (wav + 16 > r->size) return;
    flags = rom_u32(r, wav); pitch = rom_u32(r, wav + 4); size = rom_u32(r, wav + 12);
    if (size > 200000) return;
    free(cry_pcm); cry_pcm = malloc(size * sizeof *cry_pcm); cry_len = 0;
    if (!cry_pcm) return;
    d = r->data + wav + 16;
    if (flags & 1) {                                     /* DPCM: blocks of 64 samples in 33 bytes */
        uint32_t blk = 0;
        while (cry_len < size && wav + 16 + blk * 33 + 33 <= r->size) {
            const uint8_t *b = d + blk * 33;
            int s = (int8_t)b[0];
            cry_pcm[cry_len++] = (int16_t)(s * 256);
            for (i = 1; i < 64 && cry_len < size; i++) {
                int byte = b[1 + i / 2], nib = (i & 1) ? byte & 15 : byte >> 4;
                s = (int8_t)(s + lut[nib]);
                cry_pcm[cry_len++] = (int16_t)(s * 256);
            }
            blk++;
        }
    } else {
        for (i = 0; i < size && wav + 16 + i < r->size; i++) cry_pcm[cry_len++] = (int16_t)((int8_t)d[i] * 256);
    }
    cry_pos = 0; cry_frac = 0;
    cry_step = (pitch / 1024.0) / Rate;
    if (cry_step <= 0) cry_step = 13379.0 / Rate;
}

void audio_frame(Game *g)
{
    int k;
    if (g->want_music >= 0 && g->want_music != music_song) {
        if (music) mp2k_close(music);
        music = open_song(g->want_music);
        music_song = g->want_music;
    }
    if (g->fanfare > 0) {
        if (fanfare) mp2k_close(fanfare);
        fanfare = open_song(g->fanfare);
        g->fanfare = 0;
    }
    if (fanfare && mp2k_finished(fanfare)) { mp2k_close(fanfare); fanfare = NULL; }
    if (fanfare) { if (g->fanfare_busy < 2) g->fanfare_busy = 2; }
    else if (g->fanfare_busy > 1) g->fanfare_busy = 1;
    for (k = 0; k < g->nsfx; k++) {
        int slot = 0, j;
        for (j = 0; j < NSE; j++) if (!se[j]) { slot = j; break; }
        if (j == NSE) slot = k % NSE;
        if (se[slot]) mp2k_close(se[slot]);
        se[slot] = open_song(g->sfx[k]);
    }
    g->nsfx = 0;
    for (k = 0; k < NSE; k++) if (se[k] && mp2k_finished(se[k])) { mp2k_close(se[k]); se[k] = NULL; }
    if (g->cry > 0) { start_cry((unsigned)g->cry); g->cry = 0; }
}

static void add(int32_t *acc, Mp2kPlayer *p, size_t n)
{
    size_t i;
    if (!p) return;
    mp2k_mix(p, tmp, n);
    for (i = 0; i < n * 2; i++) acc[i] += tmp[i];
}

void audio_mix(int16_t *out, size_t frames)
{
    static int32_t *acc; static size_t acc_len;
    size_t i, k;
    if (frames * 2 > tmp_len) { free(tmp); tmp = malloc(frames * 2 * sizeof *tmp); tmp_len = tmp ? frames * 2 : 0; }
    if (frames * 2 > acc_len) { free(acc); acc = malloc(frames * 2 * sizeof *acc); acc_len = acc ? frames * 2 : 0; }
    if (!tmp || !acc) { memset(out, 0, frames * 4); return; }
    memset(acc, 0, frames * 2 * sizeof *acc);
    if (fanfare) add(acc, fanfare, frames); else add(acc, music, frames);
    for (k = 0; k < NSE; k++) add(acc, se[k], frames);
    if (cry_pcm) {
        for (i = 0; i < frames && cry_pos + 1 < cry_len; i++) {
            int v = (int)(cry_pcm[cry_pos] + (cry_pcm[cry_pos + 1] - cry_pcm[cry_pos]) * cry_frac) * 3 / 5;
            acc[i * 2] += v; acc[i * 2 + 1] += v;
            cry_frac += cry_step;
            while (cry_frac >= 1) { cry_frac -= 1; cry_pos++; }
        }
    }
    for (i = 0; i < frames * 2; i++) {
        int32_t v = acc[i] * volume / 100;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

void audio_set_volume(int percent) { volume = percent < 0 ? 0 : percent > 200 ? 200 : percent; }

void audio_shutdown(void)
{
    int k;
    if (music) mp2k_close(music);
    if (fanfare) mp2k_close(fanfare);
    for (k = 0; k < NSE; k++) if (se[k]) mp2k_close(se[k]);
    music = fanfare = NULL; memset(se, 0, sizeof se);
    free(cry_pcm); cry_pcm = NULL; free(tmp); tmp = NULL; tmp_len = 0;
    music_song = -1;
}
