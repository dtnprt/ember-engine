#include "mp2k.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TRACKS 16
#define MAX_VOICES 40
#define FRAME_HZ   59.7275

static const uint8_t clock_table[49] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    28, 30, 32, 36, 40, 42, 44, 48, 52, 54, 56, 60, 64, 66, 68, 72, 76, 78, 80, 84, 88, 90, 92, 96
};
static const uint8_t noise_table[60] = {
#include "noise_table.inc"
};

typedef struct { uint8_t type, key, length, pan_sweep; uint32_t wav; uint8_t attack, decay, sustain, release; } Tone;

typedef struct {
    int      exist;
    uint32_t pos;                 /* file offset of next command */
    int      wait;
    uint32_t stack[3];
    int      depth;
    uint8_t  repN;
    uint8_t  key, vel;
    int8_t   keyShift, pan, tune, bend;
    uint8_t  bendRange, vol, volX, prio;
    uint8_t  modDepth, modT, lfoSpeed, lfoDelay;
    int8_t   panX;
    Tone     tone;
    uint32_t tone_base;           /* file offset of the song's voice group */
} Track;

enum { E_ATTACK, E_DECAY, E_SUSTAIN, E_RELEASE, E_DONE };

typedef struct {
    int      active, track, kind;      /* kind: 0 directsound, 1 sq1, 2 sq2, 3 wave, 4 noise */
    uint8_t  midi_key, key_eff, vel;
    int      rhythm_pan;
    int      gate;                     /* ticks left; 0 = tie (infinite) */
    int      phase;
    int      env;                      /* 0..255 */
    Tone     tone;
    /* directsound */
    uint32_t data;                     /* file offset of first sample */
    uint32_t size, loop_start;
    int      loop, fixed;
    double   pos, rate_hz;
    /* psg */
    double   ph;
    unsigned lfsr; int lfsr7;
    float    psg_env;                  /* 0..1 */
    int      psg_ctr;
    double   vol_l, vol_r;
    int      pitch_dirty;
    double   ratio;
    double   step;
    uint32_t order;
} Voice;

typedef struct {
    const Rom *rom;
    Track     tr[MAX_TRACKS];
    int       ntracks;
    Voice     v[MAX_VOICES];
    unsigned  tempoD, tempoC;
    unsigned  rate;
    double    frame_acc;
    uint32_t  order;
    uint32_t  tone_off;
} Mp;

static uint32_t rd32(const Rom *r, uint32_t o) { return o + 4 <= r->size ? rom_u32(r, o) : 0; }
static uint32_t ptr(const Rom *r, uint32_t o)
{
    uint32_t p = rd32(r, o);
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0xFFFFFFFFu;
}
static uint8_t rd8(const Rom *r, uint32_t o) { return o < r->size ? r->data[o] : 0; }

static int read_tone(const Rom *r, uint32_t off, Tone *t)
{
    if (off + 12 > r->size) return -1;
    t->type = r->data[off]; t->key = r->data[off + 1]; t->length = r->data[off + 2]; t->pan_sweep = r->data[off + 3];
    t->wav = rd32(r, off + 4);
    t->attack = r->data[off + 8]; t->decay = r->data[off + 9]; t->sustain = r->data[off + 10]; t->release = r->data[off + 11];
    return 0;
}

int mp2k_song_info(const Rom *rom, uint32_t st, unsigned song, Mp2kSongInfo *info)
{
    uint32_t h = ptr(rom, st + song * 8);
    if (h == 0xFFFFFFFFu || h + 8 > rom->size) return -1;
    info->header_off = h;
    info->tracks = rom->data[h]; info->priority = rom->data[h + 2]; info->reverb = rom->data[h + 3];
    info->tone_off = ptr(rom, h + 4);
    return 0;
}

/* ---- voices -------------------------------------------------------------- */

static double key_ratio(double key) { return pow(2.0, (key - 60.0) / 12.0); }

static void voice_update_vol(Mp *m, Voice *v)
{
    Track *t = &m->tr[v->track];
    int x = (t->vol * t->volX) >> 5, y = 2 * t->pan + t->panX + v->rhythm_pan;
    if (y < -128) y = -128; else if (y > 127) y = 127;
    v->vol_r = ((y + 128) * x >> 8) * v->vel / 127.0 / 256.0;
    v->vol_l = ((127 - y) * x >> 8) * v->vel / 127.0 / 256.0;
}

static void voice_update_pitch(Mp *m, Voice *v)
{
    Track *t = &m->tr[v->track];
    double fine = (t->tune + t->bend * (int)t->bendRange) / 64.0;       /* in semitones */
    double key = v->midi_key + t->keyShift + fine;
    if (key < 0) key = 0;
    v->key_eff = (uint8_t)(key + 0.5);
    if (v->kind == 0) {
        if (v->fixed) v->step = v->rate_hz / m->rate;
        else v->step = v->rate_hz * key_ratio(key) / m->rate;
    } else if (v->kind == 4) {
        unsigned idx = key <= 20 ? 0 : (unsigned)key - 21; if (idx > 59) idx = 59;
        unsigned nr = noise_table[idx], r = nr & 7, s = nr >> 4;
        double f = 524288.0 / (r ? r : 0.5) / pow(2.0, s + 1);
        v->step = f / m->rate; v->lfsr7 = (nr >> 3) & 1;
    } else {
        double f;
        if (key <= 35) key = 35;
        f = 440.0 * pow(2.0, (key - 69.0) / 12.0);
        if (v->kind == 3) f *= 0.5;                                      /* wave RAM plays 32 samples/cycle */
        v->step = f / m->rate;
    }
}

static Voice *alloc_voice(Mp *m, int kind, int track)
{
    int i, best = -1;
    uint32_t oldest = 0xFFFFFFFFu;
    if (kind >= 1)                                   /* PSG channels are monophonic */
        for (i = 0; i < MAX_VOICES; i++)
            if (m->v[i].active && m->v[i].kind == kind) return &m->v[i];
    for (i = 0; i < MAX_VOICES; i++) if (!m->v[i].active) return &m->v[i];
    for (i = 0; i < MAX_VOICES; i++) {               /* steal: prefer releasing voices, then the oldest */
        uint32_t o = m->v[i].order + (m->v[i].phase == E_RELEASE ? 0 : 0x40000000u);
        if (m->v[i].kind == 0 && o < oldest) { oldest = o; best = i; }
    }
    (void)track;
    return best >= 0 ? &m->v[best] : NULL;
}

static void note_on(Mp *m, int ti, int key, int vel, int gate, int tie)
{
    Track *t = &m->tr[ti];
    Tone tone = t->tone;
    int rhythm_pan = 0, pitch_key = key;
    Voice *v;
    int guard;

    for (guard = 0; guard < 2 && (tone.type & 0xC0); guard++) {         /* split / rhythm */
        uint32_t base = tone.wav & 0xFFFFFF, sub;
        int top_rhythm = (t->tone.type & 0x80) != 0;
        if (tone.type & 0x40) {            /* key split: table pointer lives in the attack..release bytes */
            uint32_t kst = tone.attack | tone.decay << 8 | tone.sustain << 16 | (uint32_t)tone.release << 24;
            sub = base + 12u * rd8(m->rom, (kst & 0xFFFFFF) + (unsigned)key);
        } else sub = base + 12u * (unsigned)key;
        if (read_tone(m->rom, sub, &tone)) return;
        if (top_rhythm && !(tone.type & 0xC0)) {
            if (tone.pan_sweep & 0x80) rhythm_pan = ((int)tone.pan_sweep - 0xC0) * 2;
            pitch_key = tone.key;
        }
    }
    if (tone.type & 0xC0) return;

    {
        int kind, ty = tone.type & 7;
        kind = ty == 0 ? 0 : ty == 1 ? 1 : ty == 2 ? 2 : ty == 3 ? 3 : 4;
        v = alloc_voice(m, kind, ti);
        if (!v) return;
        memset(v, 0, sizeof *v);
        v->active = 1; v->track = ti; v->kind = kind; v->midi_key = (uint8_t)pitch_key; v->vel = (uint8_t)vel;
        v->rhythm_pan = rhythm_pan; v->gate = tie ? 0 : (gate ? gate : 1); v->tone = tone; v->phase = E_ATTACK;
        v->order = m->order++;
        v->pitch_dirty = 1;
        if (tie) v->gate = 0;
        if (kind == 0) {
            uint32_t w = tone.wav & 0xFFFFFF;
            if ((tone.wav >> 24) != 8 || w + 16 > m->rom->size) { v->active = 0; return; }
            v->fixed = (tone.type & 0x08) != 0;
            v->rate_hz = rd32(m->rom, w + 4) / 1024.0;
            v->loop_start = rd32(m->rom, w + 8); v->size = rd32(m->rom, w + 12);
            v->loop = (m->rom->data[w + 2] | m->rom->data[w + 3] << 8) & 0x4000 ? 1 : 0;
            v->data = w + 16;
            if (v->data + v->size > m->rom->size) v->size = (uint32_t)(m->rom->size - v->data);
            v->env = tone.attack == 0xFF ? 255 : 0;
            if (tone.attack == 0xFF) v->phase = E_DECAY;
        } else {
            v->psg_env = tone.attack ? 0.f : 1.f;
            v->lfsr = 0x7FFF;
            if (kind == 3) {                               /* programmable wave: 16 bytes of 4-bit samples */
                uint32_t w = tone.wav & 0xFFFFFF;
                if ((tone.wav >> 24) != 8 || w + 16 > m->rom->size) { v->active = 0; return; }
                v->data = w;
            }
        }
        voice_update_vol(m, v);
        voice_update_pitch(m, v);
    }
}

static void release_voice(Voice *v) { if (v->active && v->phase != E_RELEASE) v->phase = E_RELEASE; }

/* ---- sequence interpreter ------------------------------------------------ */

static void track_step(Mp *m, int ti)
{
    Track *t = &m->tr[ti];
    const Rom *r = m->rom;
    int guard = 0;
    while (t->exist && t->wait == 0 && guard++ < 4096) {
        uint8_t c = rd8(r, t->pos++);
        if (c >= 0xD0 || c == 0xCF) {                           /* note / tie */
            int tie = c == 0xCF;
            int len = tie ? 0 : clock_table[c - 0xCF];
            int gate = len;
            uint8_t a;
            if ((a = rd8(r, t->pos)) < 0x80) { t->key = a; t->pos++;
                if ((a = rd8(r, t->pos)) < 0x80) { t->vel = a; t->pos++;
                    if ((a = rd8(r, t->pos)) < 0x80) { gate += a; t->pos++; } } }
            note_on(m, ti, t->key, t->vel, gate, tie);
        } else if (c >= 0x80 && c <= 0xB0) {
            t->wait = clock_table[c - 0x80];
        } else switch (c) {
        case 0xB1: t->exist = 0; break;
        case 0xB2: { uint32_t p = ptr(r, t->pos); if (p == 0xFFFFFFFFu) t->exist = 0; else t->pos = p; break; }
        case 0xB3: { uint32_t p = ptr(r, t->pos);
            if (p == 0xFFFFFFFFu || t->depth >= 3) { t->exist = 0; break; }
            t->stack[t->depth++] = t->pos + 4; t->pos = p; break; }
        case 0xB4: if (t->depth > 0) t->pos = t->stack[--t->depth]; else t->exist = 0; break;
        case 0xB5: { uint8_t n = rd8(r, t->pos); uint32_t p;
            if (n == 0) { p = ptr(r, t->pos + 1); if (p == 0xFFFFFFFFu) t->exist = 0; else t->pos = p; break; }
            t->repN++;
            if (t->repN < n) { p = ptr(r, t->pos + 1); if (p == 0xFFFFFFFFu) t->exist = 0; else t->pos = p; }
            else { t->repN = 0; t->pos += 5; }
            break; }
        case 0xB9: t->pos += 3; break;
        case 0xBA: t->prio = rd8(r, t->pos++); break;
        case 0xBB: m->tempoD = rd8(r, t->pos++) * 2u; break;
        case 0xBC: t->keyShift = (int8_t)rd8(r, t->pos++); break;
        case 0xBD: { uint8_t n = rd8(r, t->pos++); read_tone(r, t->tone_base + 12u * n, &t->tone); break; }
        case 0xBE: t->vol = rd8(r, t->pos++); break;
        case 0xBF: t->pan = (int8_t)(rd8(r, t->pos++) - 0x40); break;
        case 0xC0: t->bend = (int8_t)(rd8(r, t->pos++) - 0x40); break;
        case 0xC1: t->bendRange = rd8(r, t->pos++); break;
        case 0xC2: t->lfoSpeed = rd8(r, t->pos++); break;
        case 0xC3: t->lfoDelay = rd8(r, t->pos++); break;
        case 0xC4: t->modDepth = rd8(r, t->pos++); break;
        case 0xC5: t->modT = rd8(r, t->pos++); break;
        case 0xC8: t->tune = (int8_t)(rd8(r, t->pos++) - 0x40); break;
        case 0xCD: { uint8_t x = rd8(r, t->pos++);
            static const uint8_t xl[14] = {0, 4, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 4};
            if (x < 14) t->pos += xl[x];
            break; }
        case 0xCE: { uint8_t k = rd8(r, t->pos) < 0x80 ? rd8(r, t->pos++) : t->key; int i;
            for (i = 0; i < MAX_VOICES; i++)
                if (m->v[i].active && m->v[i].track == ti && m->v[i].midi_key == k && m->v[i].gate == 0) release_voice(&m->v[i]);
            break; }
        default: break;                                         /* unknown: ignore */
        }
    }
}

static void do_tick(Mp *m)
{
    int i;
    for (i = 0; i < MAX_VOICES; i++) {
        Voice *v = &m->v[i];
        if (v->active && v->gate > 0 && v->phase != E_RELEASE && --v->gate == 0) release_voice(v);
    }
    for (i = 0; i < m->ntracks; i++) {
        track_step(m, i);
        if (m->tr[i].exist && m->tr[i].wait > 0) m->tr[i].wait--;
    }
}

/* per-frame (59.7275 Hz) envelope and volume update */
static void do_frame(Mp *m)
{
    int i;
    m->tempoC += m->tempoD;
    while (m->tempoC >= 150) { m->tempoC -= 150; do_tick(m); }
    for (i = 0; i < MAX_VOICES; i++) {
        Voice *v = &m->v[i];
        if (!v->active) continue;
        voice_update_vol(m, v);
        voice_update_pitch(m, v);
        if (v->kind == 0) {
            const Tone *t = &v->tone;
            switch (v->phase) {
            case E_ATTACK:  v->env += t->attack; if (v->env >= 255) { v->env = 255; v->phase = E_DECAY; } break;
            case E_DECAY:   v->env = v->env * t->decay >> 8;
                            if (v->env <= t->sustain) { v->env = t->sustain; v->phase = t->sustain ? E_SUSTAIN : E_RELEASE; } break;
            case E_SUSTAIN: break;
            case E_RELEASE: v->env = v->env * t->release >> 8; if (v->env <= 0) { v->env = 0; v->active = 0; } break;
            }
        } else {
            const Tone *t = &v->tone;
            float sus = (t->sustain & 15) / 15.f;
            /* GB envelope: one of 15 levels per (n/64 s); ~1.07 levels per game frame / n */
            switch (v->phase) {
            case E_ATTACK:
                if (!t->attack) { v->psg_env = 1.f; v->phase = E_DECAY; }
                else { v->psg_env += 1.07f / (15.f * t->attack); if (v->psg_env >= 1.f) { v->psg_env = 1.f; v->phase = E_DECAY; } }
                break;
            case E_DECAY:
                if (!t->decay) v->psg_env = sus; else v->psg_env -= 1.07f / (15.f * t->decay);
                if (v->psg_env <= sus) { v->psg_env = sus; v->phase = E_SUSTAIN; }
                break;
            case E_SUSTAIN: v->psg_env = sus; break;
            case E_RELEASE:
                if (!t->release) v->psg_env = 0.f; else v->psg_env -= 1.07f / (15.f * t->release);
                if (v->psg_env <= 0.f) { v->psg_env = 0.f; v->active = 0; }
                break;
            }
        }
    }
}

static float voice_sample(Mp *m, Voice *v)
{
    const Rom *r = m->rom;
    if (v->kind == 0) {
        uint32_t i = (uint32_t)v->pos;
        double f = v->pos - i;
        float a, b;
        if (i >= v->size) {
            if (!v->loop || v->size == 0) { v->active = 0; return 0; }
            v->pos = v->loop_start + (v->pos - v->size); i = (uint32_t)v->pos; f = v->pos - i;
            if (i >= v->size) { v->active = 0; return 0; }
        }
        a = (int8_t)r->data[v->data + i] / 128.f;
        {
            uint32_t j = i + 1;
            if (j >= v->size) j = v->loop ? v->loop_start : i;
            b = (int8_t)r->data[v->data + j] / 128.f;
        }
        v->pos += v->step;
        return (float)(a + (b - a) * f) * (v->env / 255.f);
    } else {
        float s;
        if (v->kind == 4) {
            v->ph += v->step;
            while (v->ph >= 1.0) {
                unsigned bit = (v->lfsr ^ (v->lfsr >> 1)) & 1;
                v->ph -= 1.0;
                v->lfsr = (v->lfsr >> 1) | (bit << (v->lfsr7 ? 6 : 14));
                if (v->lfsr7) v->lfsr &= 0x7F;
            }
            s = (v->lfsr & 1) ? -1.f : 1.f;
        } else {
            v->ph += v->step;
            if (v->ph >= 1.0) v->ph -= (int)v->ph;
            if (v->kind == 3) {
                unsigned idx = (unsigned)(v->ph * 32) & 31;
                uint8_t b = r->data[v->data + idx / 2];
                s = ((idx & 1 ? b & 15 : b >> 4) - 7.5f) / 7.5f;
            } else {
                static const double duty[4] = {0.125, 0.25, 0.5, 0.75};
                s = v->ph < duty[v->tone.wav & 3] ? 1.f : -1.f;
            }
        }
        return s * v->psg_env * 0.5f;
    }
}

struct Mp2kPlayer { Mp m; };

Mp2kPlayer *mp2k_open(const Rom *rom, uint32_t song_table, unsigned song, unsigned rate, const char **err)
{
    Mp2kPlayer *pl;
    Mp *m;
    Mp2kSongInfo info;
    int i;

    if (mp2k_song_info(rom, song_table, song, &info) || info.tracks == 0 || info.tracks > MAX_TRACKS || info.tone_off == 0xFFFFFFFFu) {
        *err = "bad song"; return NULL;
    }
    pl = calloc(1, sizeof *pl);
    if (!pl) { *err = "oom"; return NULL; }
    m = &pl->m;
    m->rom = rom; m->rate = rate; m->ntracks = (int)info.tracks; m->tempoD = 150; m->tone_off = info.tone_off;
    for (i = 0; i < m->ntracks; i++) {
        Track *t = &m->tr[i];
        uint32_t p = ptr(rom, info.header_off + 8 + i * 4);
        if (p == 0xFFFFFFFFu) continue;
        t->exist = 1; t->pos = p; t->bendRange = 2; t->volX = 64; t->lfoSpeed = 22; t->vel = 100;
        t->tone_base = info.tone_off;
    }
    return pl;
}

void mp2k_close(Mp2kPlayer *pl) { free(pl); }

int mp2k_finished(const Mp2kPlayer *pl)
{
    int i;
    for (i = 0; i < pl->m.ntracks; i++) if (pl->m.tr[i].exist) return 0;
    for (i = 0; i < MAX_VOICES; i++) if (pl->m.v[i].active) return 0;
    return 1;
}

#define OUTPUT_GAIN 2.2f

void mp2k_mix(Mp2kPlayer *pl, int16_t *out, size_t frames)
{
    Mp *m = &pl->m;
    double spf = m->rate / FRAME_HZ;
    size_t k;
    int i;
    for (k = 0; k < frames; k++) {
        float l = 0, rr = 0;
        m->frame_acc += 1.0;
        if (m->frame_acc >= spf) { m->frame_acc -= spf; do_frame(m); }
        for (i = 0; i < MAX_VOICES; i++) {
            Voice *v = &m->v[i];
            float s;
            if (!v->active) continue;
            s = voice_sample(m, v);
            l += s * (float)v->vol_l; rr += s * (float)v->vol_r;
        }
        l = tanhf(l * OUTPUT_GAIN * 0.35f); rr = tanhf(rr * OUTPUT_GAIN * 0.35f);   /* soft limiter */
        out[k * 2] = (int16_t)(l * 32000.f); out[k * 2 + 1] = (int16_t)(rr * 32000.f);
    }
}

int16_t *mp2k_render(const Rom *rom, uint32_t song_table, unsigned song, unsigned rate,
                     double seconds, size_t *frames, const char **err)
{
    Mp2kPlayer *pl = mp2k_open(rom, song_table, song, rate, err);
    size_t n = (size_t)(seconds * rate);
    int16_t *out;
    if (!pl) return NULL;
    out = calloc(n * 2 + 2, sizeof *out);
    if (!out) { mp2k_close(pl); *err = "oom"; return NULL; }
    mp2k_mix(pl, out, n);
    mp2k_close(pl);
    *frames = n;
    return out;
}
