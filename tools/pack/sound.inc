/* ember-pack: music, sound effects and cries -> sound/ (docs/pack-format.md, "Sound"). Included by ember_pack.c.
 *
 * Songs keep the MP2K sequence format as a token stream in the style of the decompilations' song files: one
 * token per byte (VOICE 56 VOL 80 N24 Cn3 v100 W24 ...), labels instead of pointers (@name, GOTO name). The
 * engine assembles songs, voice groups, samples (8-bit WAV), programmable waves and key split tables back into
 * the memory image its MP2K player reads. Cries are decoded to 8-bit WAV. */

static const uint8_t snd_clock[49] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    28, 30, 32, 36, 40, 42, 44, 48, 52, 54, 56, 60, 64, 66, 68, 72, 76, 78, 80, 84, 88, 90, 92, 96
};

/* ---- named objects (samples, waves, key split tables, voice groups, song labels) ---------------------------- */

typedef struct { uint32_t off; int count; char name[80]; } SndObj;
typedef struct { SndObj *o; int n, cap; const char *prefix; } SndSet;
static SndSet snd_samples = {0, 0, 0, "sample"}, snd_waves = {0, 0, 0, "wave"}, snd_splits = {0, 0, 0, "keysplit"},
              snd_groups = {0, 0, 0, "voicegroup"};

static int snd_find(const SndSet *s, uint32_t off)
{
    int i;
    for (i = 0; i < s->n; i++) if (s->o[i].off == off) return i;
    return -1;
}

static int snd_add(SndSet *s, uint32_t off, int count)          /* returns the index; count grows to the largest */
{
    int i = snd_find(s, off);
    if (i >= 0) { if (count > s->o[i].count) s->o[i].count = count; return i; }
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 256; s->o = realloc(s->o, (size_t)s->cap * sizeof *s->o); }
    s->o[s->n].off = off; s->o[s->n].count = count;
    {
        const char *sy = symmap_name_at(sym, off);
        if (ident_ok(sy)) snprintf(s->o[s->n].name, sizeof s->o[s->n].name, "%s", sy);
        else snprintf(s->o[s->n].name, sizeof s->o[s->n].name, "%s_%06X", s->prefix, (unsigned)off);
        for (i = 0; i < s->n; i++)                          /* names must be unique */
            if (!strcmp(s->o[i].name, s->o[s->n].name)) { snprintf(s->o[s->n].name, sizeof s->o[s->n].name, "%s_%06X", s->prefix, (unsigned)off); break; }
    }
    return s->n++;
}

static int snd_sample_ok(uint32_t w)
{
    uint32_t size;
    if (w + 16 > rom.size) return 0;
    size = rom_u32(&rom, w + 12);
    return size < 0x400000 && w + 16 + size <= rom.size && rom_u32(&rom, w + 8) <= size;
}

/* the sub-tones a tone refers to (key split: count from the table, drum set: 128) */
static void snd_group(uint32_t off, int count, int depth);
static void snd_tone(uint32_t o, int depth)
{
    uint8_t ty = rom.data[o];
    uint32_t wav = rom_u32(&rom, o + 4);
    if (ty & 0xC0) {
        int count = 128;
        if (!valid_ptr(wav) || depth > 2) return;
        if (ty & 0x40) {
            uint32_t kst = rom_u32(&rom, o + 8), t;
            int k;
            if (!valid_ptr(kst) || (kst & 0xFFFFFF) + 128 > rom.size) return;
            t = kst & 0xFFFFFF;
            snd_add(&snd_splits, t, 128);
            for (count = 0, k = 0; k < 128; k++) if (rom.data[t + (uint32_t)k] + 1 > count) count = rom.data[t + (uint32_t)k] + 1;
        }
        snd_group(wav & 0xFFFFFF, count, depth + 1);
    } else if ((ty & 7) == 0) {
        if (valid_ptr(wav) && snd_sample_ok(wav & 0xFFFFFF)) snd_add(&snd_samples, wav & 0xFFFFFF, 1);
    } else if ((ty & 7) == 3) {
        if (valid_ptr(wav) && (wav & 0xFFFFFF) + 16 <= rom.size) snd_add(&snd_waves, wav & 0xFFFFFF, 1);
    }
}

static void snd_group(uint32_t off, int count, int depth)
{
    int i, known = snd_find(&snd_groups, off), old = known >= 0 ? snd_groups.o[known].count : 0;
    if ((uint64_t)off + (uint64_t)count * 12 > rom.size) count = (int)((rom.size - off) / 12);
    if (count <= old) return;
    snd_add(&snd_groups, off, count);
    for (i = old; i < count; i++) snd_tone(off + (uint32_t)i * 12, depth);
}

/* ---- song sequences ---------------------------------------------------------------------------------------- */

enum { SF_CMD = 1, SF_LABEL = 2, SF_DONE = 4, SF_FALL = 8 };
static uint8_t *sndf;
typedef struct { uint32_t off; int song, pattern; char name[96]; } SndLabel;
static SndLabel *slabs; static int nslabs, capslabs;
static uint32_t *swork; static int nswork, capswork;

static int slabel_find(uint32_t off)
{
    int i;
    for (i = nslabs - 1; i >= 0; i--) if (slabs[i].off == off) return i;
    return -1;
}

static void slabel_add(uint32_t off, int song, const char *song_name, const char *what, int pattern)
{
    if (off >= rom.size || slabel_find(off) >= 0) return;
    if (nslabs == capslabs) { capslabs = capslabs ? capslabs * 2 : 1024; slabs = realloc(slabs, (size_t)capslabs * sizeof *slabs); }
    slabs[nslabs].off = off; slabs[nslabs].song = song; slabs[nslabs].pattern = pattern;
    snprintf(slabs[nslabs].name, sizeof slabs[nslabs].name, "%s_%s", song_name, what);
    nslabs++;
    sndf[off] |= SF_LABEL;
    if (nswork == capswork) { capswork = capswork ? capswork * 2 : 1024; swork = realloc(swork, (size_t)capswork * sizeof *swork); }
    swork[nswork++] = off;
}

/* arguments after a command byte (not counting the optional note arguments) */
static int snd_args(uint8_t c, uint32_t p)
{
    if (c == 0xB2 || c == 0xB3) return 4;
    if (c == 0xB5) return 5;
    if (c == 0xB9) return 3;
    if ((c >= 0xBA && c <= 0xC5) || c == 0xC8) return 1;
    if (c == 0xCD) {
        static const uint8_t xl[14] = {0, 4, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 4};
        uint8_t x = p < rom.size ? rom.data[p] : 0;
        return 1 + (x < 14 ? xl[x] : 0);
    }
    return 0;
}

/* walk a sequence from off: mark command starts, add the labels it jumps to. A track ends at FINE or GOTO
   (an inline pattern's PEND does not end it); a pattern reached only through PATT ends at PEND. */
static void snd_walk(uint32_t off, int song, const char *song_name, int pattern)
{
    int guard;
    char what[32];
    for (guard = 0; guard < 200000 && off < rom.size; guard++) {
        uint8_t c = rom.data[off];
        uint32_t p;
        int n;
        if (sndf[off] & SF_CMD) return;
        sndf[off] |= SF_CMD;
        if (c < 0x80) { off++; goto next; }                  /* running status / note arguments */
        n = snd_args(c, off + 1);
        p = off + 1;
        if (c == 0xB2 || c == 0xB3 || c == 0xB5) {
            uint32_t t = rom_u32(&rom, c == 0xB5 ? p + 1 : p);
            if (valid_ptr(t)) {
                snprintf(what, sizeof what, "%06X", (unsigned)(t & 0xFFFFFF));
                slabel_add(t & 0xFFFFFF, song, song_name, what, c == 0xB3);
            }
        }
        off = p + (uint32_t)n;
        if (c == 0xB1) return;
        if (c == 0xB2) { if (off < rom.size && rom.data[off] == 0xB1) { sndf[off] |= SF_FALL; continue; } return; }
        if (c == 0xB4 && pattern) return;
    next:
        if (off < rom.size) sndf[off] |= SF_FALL;
    }
}

static const char *const key_names[12] = {"Cn", "Cs", "Dn", "Ds", "En", "Fn", "Fs", "Gn", "Gs", "An", "As", "Bn"};
static void key_name(unsigned k, char *b, size_t n)
{
    int oct = (int)(k / 12) - 2;
    if (oct < 0) snprintf(b, n, "%sM%d", key_names[k % 12], -oct); else snprintf(b, n, "%s%d", key_names[k % 12], oct);
}

static const char *snd_cmd_name(uint8_t c, char *b, size_t n)
{
    static const struct { uint8_t c; const char *n; } t[] = {
        {0xB1, "FINE"}, {0xB2, "GOTO"}, {0xB3, "PATT"}, {0xB4, "PEND"}, {0xB5, "REPT"}, {0xB9, "MEMACC"}, {0xBA, "PRIO"},
        {0xBB, "TEMPO"}, {0xBC, "KEYSH"}, {0xBD, "VOICE"}, {0xBE, "VOL"}, {0xBF, "PAN"}, {0xC0, "BEND"}, {0xC1, "BENDR"},
        {0xC2, "LFOS"}, {0xC3, "LFODL"}, {0xC4, "MOD"}, {0xC5, "MODT"}, {0xC8, "TUNE"}, {0xCD, "XCMD"}, {0xCE, "EOT"},
        {0xCF, "TIE"},
    };
    unsigned i;
    if (c >= 0x80 && c <= 0xB0) { snprintf(b, n, "W%02u", snd_clock[c - 0x80]); return b; }
    if (c >= 0xD0) { snprintf(b, n, "N%02u", snd_clock[c - 0xCF]); return b; }
    for (i = 0; i < sizeof t / sizeof *t; i++) if (t[i].c == c) return t[i].n;
    snprintf(b, n, "0x%02X", c);
    return b;
}

/* write one run of a sequence from a label: tokens, 16 per line; a new line at every command */
static void snd_write_run(Out *f, uint32_t off)
{
    int col = 0, guard;
    uint8_t rs = 0, argi = 0;                                  /* running status and the argument position */
    char b[32];
    for (guard = 0; guard < 400000 && off < rom.size && (sndf[off] & SF_CMD) && !(sndf[off] & SF_DONE); guard++) {
        uint8_t c = rom.data[off];
        if (sndf[off] & SF_LABEL) { oprintf(f, "%s@%s\n", col ? "\n" : "", slabs[slabel_find(off)].name); col = 0; }
        sndf[off] |= SF_DONE;
        if (c < 0x80) {                                        /* note arguments or running status */
            if (rs >= 0xCE) {                                  /* key, velocity, gate */
                if (argi == 0) key_name(c, b, sizeof b);
                else if (argi == 1 && rs != 0xCE) snprintf(b, sizeof b, "v%03u", c);
                else if (argi == 2 && c >= 1 && c <= 3) snprintf(b, sizeof b, "gtp%u", c);
                else snprintf(b, sizeof b, "%u", c);
                argi++;
            } else snprintf(b, sizeof b, "%u", c);
            oprintf(f, "%s%s", col ? " " : "", b); col++;
            off++;
        } else {
            int n = snd_args(c, off + 1), k;
            if (col) { oprintf(f, "\n"); col = 0; }
            oprintf(f, "%s", snd_cmd_name(c, b, sizeof b)); col = 1;
            if (c >= 0xBD) rs = c;
            argi = 0;
            if (c == 0xB2 || c == 0xB3 || c == 0xB5) {
                uint32_t pp = c == 0xB5 ? off + 2 : off + 1, t = rom_u32(&rom, pp);
                int li = valid_ptr(t) ? slabel_find(t & 0xFFFFFF) : -1;
                if (c == 0xB5) oprintf(f, " %u", rom.data[off + 1]);
                if (li >= 0) oprintf(f, " %s", slabs[li].name); else oprintf(f, " #0x%X", (unsigned)t);   /* #: 4 raw bytes */
            } else {
                for (k = 0; k < n; k++) oprintf(f, " %u", rom.data[off + 1 + (uint32_t)k]);
            }
            off += 1 + (uint32_t)n;
            if (c == 0xB1) { oprintf(f, "\n"); col = 0; }
        }
        if (col >= 16) { oprintf(f, "\n"); col = 0; }
    }
    if (col) oprintf(f, "\n");
}

/* ---- writing ----------------------------------------------------------------------------------------------- */

static void wav_write(const char *rel, const int8_t *d, uint32_t n, uint32_t rate)
{
    uint8_t *b = malloc(44 + (size_t)n + 1), *p;
    uint32_t i, datalen = n + (n & 1);
    if (!b) die("out of memory");
    p = b;
#define W32(v) do { uint32_t v_ = (v); *p++ = (uint8_t)v_; *p++ = (uint8_t)(v_ >> 8); *p++ = (uint8_t)(v_ >> 16); *p++ = (uint8_t)(v_ >> 24); } while (0)
#define W16(v) do { unsigned v_ = (v); *p++ = (uint8_t)v_; *p++ = (uint8_t)(v_ >> 8); } while (0)
    memcpy(p, "RIFF", 4); p += 4; W32(36 + datalen); memcpy(p, "WAVEfmt ", 8); p += 8;
    W32(16); W16(1); W16(1); W32(rate); W32(rate); W16(1); W16(8);
    memcpy(p, "data", 4); p += 4; W32(n);
    for (i = 0; i < n; i++) *p++ = (uint8_t)(d[i] + 128);     /* WAV 8-bit is unsigned */
    if (n & 1) *p++ = 0x80;
#undef W32
#undef W16
    put_file(rel, b, (size_t)(p - b));
    free(b);
}

static const char *snd_ref(const SndSet *s, uint32_t ptr)
{
    int i = valid_ptr(ptr) ? snd_find(s, ptr & 0xFFFFFF) : -1;
    return i >= 0 ? s->o[i].name : NULL;
}

static void write_voicegroup(const SndObj *g)
{
    char rel[160];
    Out *f;
    int i;
    snprintf(rel, sizeof rel, "sound/voicegroups/%s.lua", g->name);
    f = open_out(rel);
    oprintf(f, "-- voice group: one tone per VOICE number (type, key, length, pan_sweep, what it plays, envelope)\nreturn {\n");
    for (i = 0; i < g->count; i++) {
        uint32_t o = g->off + (uint32_t)i * 12, wav = rom_u32(&rom, o + 4);
        uint8_t ty = rom.data[o];
        const char *r = NULL, *key = NULL;
        oprintf(f, "  { type = 0x%02X, key = %u, length = %u, pan_sweep = %u", ty, rom.data[o + 1], rom.data[o + 2], rom.data[o + 3]);
        if (ty & 0xC0) { r = snd_ref(&snd_groups, wav); key = "voices"; }
        else if ((ty & 7) == 0) { r = snd_ref(&snd_samples, wav); key = "sample"; }
        else if ((ty & 7) == 3) { r = snd_ref(&snd_waves, wav); key = "wave"; }
        if (r) oprintf(f, ", %s = \"%s\"", key, r); else oprintf(f, ", value = 0x%X", (unsigned)wav);
        if (ty & 0x40) {
            const char *t = snd_ref(&snd_splits, rom_u32(&rom, o + 8));
            if (t) oprintf(f, ", keysplit = \"%s\"", t); else oprintf(f, ", env = 0x%X", (unsigned)rom_u32(&rom, o + 8));
        } else oprintf(f, ", attack = %u, decay = %u, sustain = %u, release = %u", rom.data[o + 8], rom.data[o + 9], rom.data[o + 10], rom.data[o + 11]);
        oprintf(f, " },   -- %d\n", i);
    }
    oprintf(f, "}\n");
    close_out(f);
}

static void write_cries(void)
{
    static const int8_t lut[16] = { 0, 1, 4, 9, 16, 25, 36, 49, -64, -49, -36, -25, -16, -9, -4, -1 };
    uint32_t tbl, hoenn;
    int id, k, ncry = 0;
    Out *f;
    if (symmap_lookup(sym, "gCryTable", &tbl)) return;
    mkdirs("sound/cries");
    f = open_out("sound/cries.lua");
    oprintf(f, "-- cries by cry id (8-bit WAV, decoded); species_cry: cry ids of species 277 and up (Hoenn order)\nreturn {\n  cries = {\n");
    for (id = 0; id < 440; id++) {
        uint32_t wav = rom_u32(&rom, tbl + (uint32_t)id * 12 + 4), flags, pitch, size, w, n = 0, i;
        int8_t *pcm;
        char rel[96];
        if (!valid_ptr(wav) || (wav & 0xFFFFFF) + 16 > rom.size) break;
        w = wav & 0xFFFFFF;
        flags = rom_u32(&rom, w); pitch = rom_u32(&rom, w + 4); size = rom_u32(&rom, w + 12);
        if (size > 200000) break;
        if (!(pcm = malloc(size + 1))) die("out of memory");
        if (flags & 1) {                                       /* DPCM: blocks of 64 samples in 33 bytes */
            uint32_t blk = 0;
            while (n < size && w + 16 + blk * 33 + 33 <= rom.size) {
                const uint8_t *b = rom.data + w + 16 + blk * 33;
                int s = (int8_t)b[0];
                pcm[n++] = (int8_t)s;
                for (i = 1; i < 64 && n < size; i++) {
                    int byte = b[1 + i / 2], nib = (i & 1) ? byte & 15 : byte >> 4;
                    s = (int8_t)(s + lut[nib]);
                    pcm[n++] = (int8_t)s;
                }
                blk++;
            }
        } else for (i = 0; i < size && w + 16 + i < rom.size; i++) pcm[n++] = (int8_t)rom.data[w + 16 + i];
        snprintf(rel, sizeof rel, "sound/cries/%03d.wav", id);
        wav_write(rel, pcm, n, (pitch + 512) / 1024);
        free(pcm);
        oprintf(f, "    { file = \"cries/%03d.wav\", pitch = %u },\n", id, (unsigned)pitch);
        ncry++;
    }
    oprintf(f, "  },\n  species_cry = {");
    if (!symmap_lookup(sym, "sHoennSpeciesIdToCryId", &hoenn))
        for (k = 0; k < 135 && hoenn + (uint32_t)k * 2 + 2 <= rom.size; k++) oprintf(f, "%s%u", k ? ", " : " ", (unsigned)rom_u16(&rom, hoenn + (uint32_t)k * 2));
    oprintf(f, " },\n}\n");
    close_out(f);
    printf("  sound: %d cries\n", ncry);
}

static void write_sound(void)
{
    uint32_t st = world.song_table;
    int nsongs = 0, i, k, maxid = 0;
    uint32_t *hdr;
    char (*sname)[64];
    Out *f;
    size_t si;
    if (!st) return;
    if (rom_family(&rom) == FAM_RS) { for (si = 0; si < sizeof song_names_rs / sizeof *song_names_rs; si++) if (song_names_rs[si].id < 0x1000 && song_names_rs[si].id > maxid) maxid = song_names_rs[si].id; }
    else for (si = 0; si < sizeof song_names / sizeof *song_names; si++) if (song_names[si].id < 0x1000 && song_names[si].id > maxid) maxid = song_names[si].id;
    nsongs = maxid + 1;
    if (!(sndf = calloc(rom.size, 1)) || !(hdr = calloc((size_t)nsongs, sizeof *hdr)) || !(sname = calloc((size_t)nsongs, sizeof *sname))) die("out of memory");
    for (i = 0; i < nsongs; i++) {                             /* songs: one file per song header */
        uint32_t h = rom_u32(&rom, st + (uint32_t)i * 8);
        int j;
        if (!valid_ptr(h) || (h & 0xFFFFFF) + 8 > rom.size) continue;
        hdr[i] = h & 0xFFFFFF;
        for (j = 0; j < i; j++) if (hdr[j] == hdr[i]) break;
        snprintf(sname[i], sizeof sname[i], "%s", song_name(i));
        if (j < i) continue;
        {
            uint32_t vg = rom_u32(&rom, hdr[i] + 4);
            int nt = rom.data[hdr[i]];
            if (valid_ptr(vg)) snd_group(vg & 0xFFFFFF, 128, 0);
            for (k = 0; k < nt && k < 16; k++) {
                uint32_t t = rom_u32(&rom, hdr[i] + 8 + (uint32_t)k * 4);
                char what[16];
                if (!valid_ptr(t)) continue;
                snprintf(what, sizeof what, "%d", k + 1);
                slabel_add(t & 0xFFFFFF, i, sname[i], what, 0);
            }
        }
    }
    for (k = 0; k < nswork; k++) {                            /* tracks first, then patterns they reach */
        int li = slabel_find(swork[k]);
        snd_walk(swork[k], slabs[li].song, sname[slabs[li].song], slabs[li].pattern);
    }
    mkdirs("sound"); mkdirs("sound/songs"); mkdirs("sound/voicegroups"); mkdirs("sound/samples");
    for (i = 0; i < nsongs; i++) {
        int j, nt;
        uint32_t vg;
        char rel[128];
        if (!hdr[i]) continue;
        for (j = 0; j < i; j++) if (hdr[j] == hdr[i]) break;
        if (j < i) continue;
        snprintf(rel, sizeof rel, "sound/songs/%s.lua", sname[i]);
        f = open_out(rel);
        nt = rom.data[hdr[i]];
        vg = rom_u32(&rom, hdr[i] + 4);
        oprintf(f, "-- song: MP2K sequence, one token per byte (pret song files); @label, GOTO/PATT/REPT label\nreturn {\n");
        oprintf(f, "  blocks = %u, priority = %u, reverb = %u, voicegroup = %s%s%s,\n  tracks = {", rom.data[hdr[i] + 1], rom.data[hdr[i] + 2], rom.data[hdr[i] + 3],
                snd_ref(&snd_groups, vg) ? "\"" : "", snd_ref(&snd_groups, vg) ? snd_ref(&snd_groups, vg) : "nil", snd_ref(&snd_groups, vg) ? "\"" : "");
        for (k = 0; k < nt && k < 16; k++) {
            uint32_t t = rom_u32(&rom, hdr[i] + 8 + (uint32_t)k * 4);
            int li = valid_ptr(t) ? slabel_find(t & 0xFFFFFF) : -1;
            oprintf(f, "%s\"%s\"", k ? ", " : " ", li >= 0 ? slabs[li].name : "");
        }
        oprintf(f, " },\n  data = [[\n");
        for (k = 0; k < nslabs; k++) {                         /* this song's runs, in ROM order */
            int best = -1, m;
            for (m = 0; m < nslabs; m++)
                if (slabs[m].song == i && !(sndf[slabs[m].off] & SF_DONE) && !(sndf[slabs[m].off] & SF_FALL) && (sndf[slabs[m].off] & SF_CMD) &&
                    (best < 0 || slabs[m].off < slabs[best].off)) best = m;
            if (best < 0) break;
            snd_write_run(f, slabs[best].off);
        }
        oprintf(f, "]],\n}\n");
        close_out(f);
    }
    f = open_out("sound/songs.lua");
    oprintf(f, "-- the song table: song id -> {song file, music player, music player (2)}\nreturn {\n");
    for (i = 0; i < nsongs; i++) {
        int j = i;
        if (hdr[i]) for (j = 0; j < i; j++) if (hdr[j] == hdr[i]) break;
        if (!hdr[i]) oprintf(f, "  false,   -- %d\n", i);
        else oprintf(f, "  { \"%s\", %u, %u },   -- %d %s\n", sname[j], (unsigned)rom_u16(&rom, st + (uint32_t)i * 8 + 4), (unsigned)rom_u16(&rom, st + (uint32_t)i * 8 + 6), i, sname[i]);
    }
    oprintf(f, "}\n");
    close_out(f);
    for (i = 0; i < snd_groups.n; i++) write_voicegroup(&snd_groups.o[i]);
    f = open_out("sound/samples.lua");
    oprintf(f, "-- DirectSound samples: 8-bit WAV; pitch = sample rate * 1024, loop start in samples, flags of the header\nreturn {\n");
    for (i = 0; i < snd_samples.n; i++) {
        uint32_t w = snd_samples.o[i].off, size = rom_u32(&rom, w + 12), pitch = rom_u32(&rom, w + 4);
        char rel[160];
        snprintf(rel, sizeof rel, "sound/samples/%s.wav", snd_samples.o[i].name);
        wav_write(rel, (const int8_t *)rom.data + w + 16, size, (pitch + 512) / 1024);
        oprintf(f, "  %s = { file = \"samples/%s.wav\", pitch = %u, loop_start = %u, flags = 0x%X },\n", snd_samples.o[i].name,
                snd_samples.o[i].name, (unsigned)pitch, (unsigned)rom_u32(&rom, w + 8), (unsigned)rom_u32(&rom, w));
    }
    oprintf(f, "}\n");
    close_out(f);
    f = open_out("sound/waves.lua");
    oprintf(f, "-- programmable waves: 32 4-bit samples as hex\nreturn {\n");
    for (i = 0; i < snd_waves.n; i++) {
        oprintf(f, "  %s = \"", snd_waves.o[i].name);
        for (k = 0; k < 16; k++) oprintf(f, "%02X", rom.data[snd_waves.o[i].off + (uint32_t)k]);
        oprintf(f, "\",\n");
    }
    oprintf(f, "}\n");
    close_out(f);
    f = open_out("sound/keysplits.lua");
    oprintf(f, "-- key split tables: voice index per key 0..127\nreturn {\n");
    for (i = 0; i < snd_splits.n; i++) {
        oprintf(f, "  %s = {", snd_splits.o[i].name);
        for (k = 0; k < 128; k++) oprintf(f, "%s%u", k ? "," : "", rom.data[snd_splits.o[i].off + (uint32_t)k]);
        oprintf(f, "},\n");
    }
    oprintf(f, "}\n");
    close_out(f);
    printf("  sound: %d song ids, %d sequence labels, %d voice groups, %d samples, %d waves, %d key splits\n",
           nsongs, nslabs, snd_groups.n, snd_samples.n, snd_waves.n, snd_splits.n);
    write_cries();
    free(sndf); free(hdr); free(sname);
}
