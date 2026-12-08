/* ember-pack: named assets (src/assets.inc) -> gfx/assets.lua + gfx/assets/ PNGs (docs/pack-format.md, "Assets").
 * Included by ember_pack.c. */

static const struct { const char *name, *spec; } asset_list[] = {
#include "../../src/assets.inc"
};

typedef struct { uint32_t off; char name[96]; } AsDone;
static AsDone *as_done; static int nas_done, capas_done;
static uint32_t *sym_offs; static size_t nsym_offs;
static Out *as_out;
static int as_count, as_png;

static int cmp_u32(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

static uint32_t next_symbol(uint32_t off)             /* the distance to the next symbol after off */
{
    size_t lo = 0, hi = nsym_offs;
    while (lo < hi) { size_t m = (lo + hi) / 2; if (sym_offs[m] <= off) lo = m + 1; else hi = m; }
    return lo < nsym_offs ? sym_offs[lo] - off : (uint32_t)(rom.size - off);
}

/* LZ77 data at off: compressed length, or 0 when it is not LZ77 */
static uint32_t lz_len(uint32_t off, uint32_t *out_size)
{
    uint32_t p = off + 4, size, got = 0;
    if (off + 4 > rom.size || rom.data[off] != 0x10) return 0;
    size = rom.data[off + 1] | rom.data[off + 2] << 8 | (uint32_t)rom.data[off + 3] << 16;
    if (!size || size > 0x40000) return 0;
    while (got < size) {
        uint8_t flags;
        int b;
        if (p >= rom.size) return 0;
        flags = rom.data[p++];
        for (b = 0; b < 8 && got < size; b++) {
            if (flags & (0x80 >> b)) {
                uint32_t disp, n;
                if (p + 2 > rom.size) return 0;
                n = (uint32_t)(rom.data[p] >> 4) + 3; disp = (uint32_t)((rom.data[p] & 15) << 8 | rom.data[p + 1]) + 1;
                if (disp > got) return 0;
                p += 2; got += n;
            } else { if (p >= rom.size) return 0; p++; got++; }
        }
    }
    if (got != size) return 0;
    *out_size = size;
    return p - off;
}

/* the data of an asset: decompressed if LZ77 (lz set), else raw. size: 0 = a named asset (LZ77 if it parses
   within its slot up to the next symbol), -1 = a table's pointer (LZ77 if it parses), else the size in bytes. */
static int as_lz_loose;
static uint8_t *as_data(uint32_t off, uint32_t size, int *lz, uint32_t *n)
{
    uint32_t dsz = 0, cl = lz_len(off, &dsz), slot = next_symbol(off);
    int take = 0;
    uint8_t *d;
    size_t got = 0;
    *lz = 0;
    if (cl) {
        if (size == (uint32_t)-1) take = 1;
        else if (size) take = dsz == size;
        else { take = cl <= slot; if (take && slot - cl >= 4) as_lz_loose++; }
    }
    if (take && (d = lz77_decompress(rom.data + off, rom.size - off, &got)) != NULL) { *lz = 1; *n = (uint32_t)got; return d; }
    if (!size || size == (uint32_t)-1) size = slot;
    if (off + size > rom.size) size = (uint32_t)(rom.size - off);
    if (!(d = malloc(size + 1))) die("out of memory");
    memcpy(d, rom.data + off, size);
    *n = size;
    return d;
}

static void as_preview(uint32_t pal_off, uint32_t *pal, int n, int at)   /* the PNG's palette (a preview), colours from index at */
{
    int i;
    uint32_t dsz = 0;
    size_t got = 0;
    uint8_t *d = NULL;
    const uint8_t *c = NULL;
    for (i = 0; i < n; i++) pal[i] = 0xFF000000u | (uint32_t)(i * 255 / (n - 1)) * 0x010101u;
    if (!pal_off) return;
    if (lz_len(pal_off, &dsz) && (d = lz77_decompress(rom.data + pal_off, rom.size - pal_off, &got)) != NULL) c = d;
    else { c = rom.data + pal_off; got = pal_off + (uint32_t)n * 2 <= rom.size ? (size_t)n * 2 : 0; }
    for (i = 0; i + at < n && (size_t)i * 2 + 1 < got; i++) {
        unsigned v = c[i * 2] | c[i * 2 + 1] << 8;
        pal[i + at] = 0xFF000000u | ((v >> 10) & 31) * 255 / 31 << 16 | ((v >> 5) & 31) * 255 / 31 << 8 | (v & 31) * 255 / 31;
    }
    free(d);
}

static const char *as_name_for(uint32_t off, const char *fallback, char *buf, size_t n)
{
    const char *s = symmap_name_at(sym, off);
    int i;
    if (ident_ok(s)) snprintf(buf, n, "%s", s); else snprintf(buf, n, "%s", fallback);
    for (i = 0; i < nas_done; i++) if (!strcmp(as_done[i].name, buf)) { snprintf(buf, n, "%s", fallback); break; }
    return buf;
}

static void as_write_one(const char *name, uint32_t off, const char *kind, uint32_t size, uint32_t pal_off);

static void as_mark(const char *name, uint32_t off)
{
    if (nas_done == capas_done) { capas_done = capas_done ? capas_done * 2 : 512; as_done = realloc(as_done, (size_t)capas_done * sizeof *as_done); }
    as_done[nas_done].off = off;
    snprintf(as_done[nas_done].name, sizeof as_done[nas_done].name, "%s", name);
    nas_done++;
}

/* Emerald calls some of Ruby's assets differently (pret pokeemerald / pokeruby; matched by content) */
static const char *const e_asset_alias[][2] = {
    {"gBirchIntroShadowGfx", "sBirchSpeechShadowGfx"}, {"gUnknown_081E7834", "sBirchSpeechBgMap"},
    {"gUnknown_081E764C", "sBirchSpeechBgPals"}, {"gUnknown_081E795C", "sBirchSpeechBgGradientPal"},
    {"gBirchPalette", "sNewGameBirch_Pal"}, {"gBirchSpeech_Welcome", "gText_Birch_Welcome"},
    {"gBirchSpeech_ThisIsPokemon", "gText_Birch_Pokemon"}, {"gBirchSpeech_WorldInhabitedByPokemon", "gText_Birch_MainSpeech"},
    {"gBirchSpeech_AndYouAre", "gText_Birch_AndYouAre"}, {"gBirchSpeech_AreYouBoyOrGirl", "gText_Birch_BoyOrGirl"},
    {"gBirchSpeech_WhatsYourName", "gText_Birch_WhatsYourName"}, {"gBirchSpeech_SoItsPlayer", "gText_Birch_SoItsPlayer"},
    {"gBirchSpeech_AhOkayYouArePlayer", "gText_Birch_YourePlayer"}, {"gBirchSpeech_AreYouReady", "gText_Birch_AreYouReady"},
    {"gBirchText_Boy", "gText_BirchBoy"}, {"gBirchText_Girl", "gText_BirchGirl"},
    {"gDefaultBoyName1", "gText_DefaultNameStu"}, {"gDefaultBoyName2", "gText_DefaultNameMilton"},
    {"gDefaultBoyName3", "gText_DefaultNameTom"}, {"gDefaultBoyName4", "gText_DefaultNameKenny"},
    {"gDefaultGirlName1", "gText_DefaultNameKimmy"}, {"gDefaultGirlName2", "gText_DefaultNameTiara"},
    {"gDefaultGirlName3", "gText_DefaultNameBella"}, {"gDefaultGirlName4", "gText_DefaultNameJayla"},
    {"gOtherText_BigGuy", "gText_BigGuy"}, {"gOtherText_BigGirl", "gText_BigGirl"},
    {"gOtherText_Son", "gText_Son"}, {"gOtherText_Daughter", "gText_Daughter"},
    {"gMiscClock_Gfx", "gWallClock_Gfx"}, {"gUnknown_08E954B0", "gWallClockStart_Tilemap"},
    {"gUnknown_08E95774", "gWallClockView_Tilemap"}, {"gMiscClockMale_Pal", "gWallClockMale_Pal"},
    {"gMiscClockFemale_Pal", "gWallClockFemale_Pal"}, {"ClockGfx_Misc", "sHand_Gfx"},
    {"gOtherText_CorrectTimePrompt", "gText_IsThisTheCorrectTime"}, {"gBirchHelpGfx", "gBirchBagGrass_Gfx"},
    {"gBirchBagGrassPal", "gBirchBagGrass_Pal"}, {"gBirchBallarrow_Gfx", "gPokeballSelection_Gfx"},
    {"gBirchBallarrow_Pal", "sPokeballSelection_Pal"}, {"gBirchCircle_Gfx", "sStarterCircle_Gfx"},
    {"gBirchCircle_Pal", "sStarterCircle_Pal"}, {"sStarterMons", "sStarterMon"},
    {"gStarterChoose_PokeballCoords", "sPokeballCoords"}, {"gStarterChoose_LabelCoords", "sStarterLabelCoords"},
    {"gUnknown_083F76E4", "sCursorCoords"}, {"gOtherText_BirchInTrouble", "gText_BirchInTrouble"},
    {"gOtherText_DoYouChoosePoke", "gText_ConfirmStarterChoice"},
};
static uint32_t sym_off_of(const char *name)
{
    uint32_t o;
    size_t k;
    if (!symmap_lookup(sym, name, &o)) return o;
    if (rom_family(&rom) == FAM_E)
        for (k = 0; k < sizeof e_asset_alias / sizeof *e_asset_alias; k++)
            if (!strcmp(e_asset_alias[k][0], name)) return symmap_lookup(sym, e_asset_alias[k][1], &o) ? 0 : o;
    return 0;
}

/* kind: "tiles[:W]", "tiles8[:W]", "map", "pal", "text", "bytes" (without @preview) */
static void as_write_one(const char *name, uint32_t off, const char *kind, uint32_t size, uint32_t pal_off)
{
    Out *f = as_out;
    uint32_t n, i;
    int lz;
    uint8_t *d;
    as_mark(name, off);
    as_count++;
    if (!strncmp(kind, "text", 4)) {
        uint32_t len = 0;
        if (off + 1 < rom.size && rom.data[off] == 0xFF && rom.data[off + 1] != 0xFF) off++;   /* the symbol hit the previous text's end */
        while (off + len < rom.size && rom.data[off + len] != 0xFF && len < 4000) len++;
        oprintf(f, "  %s = { kind = \"text\", text = ", name); ostr(f, rom.data + off, (int)len + 1); oprintf(f, " },\n");
        return;
    }
    d = as_data(off, size, &lz, &n);
    if (!strncmp(kind, "tiles", 5)) {
        int bpp8 = kind[5] == '8', tb = bpp8 ? 64 : 32, w = 16, ntiles = (int)(n / (uint32_t)tb), rows, x, y;
        const char *c = strchr(kind, ':');
        uint32_t pal[256];
        uint8_t *img;
        char rel[160];
        if (c) w = atoi(c + 1);
        if (w < 1) w = 1;
        if (ntiles < w) w = ntiles ? ntiles : 1;
        rows = (ntiles + w - 1) / w; if (!rows) rows = 1;
        if (!(img = calloc((size_t)w * 8 * (size_t)rows * 8, 1))) die("out of memory");
        for (i = 0; i < (uint32_t)ntiles; i++)
            for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) {
                uint8_t v = bpp8 ? d[i * 64 + (uint32_t)(y * 8 + x)] : (uint8_t)((d[i * 32 + (uint32_t)(y * 4 + x / 2)] >> ((x & 1) * 4)) & 15);
                img[((size_t)(i / (uint32_t)w) * 8 + (size_t)y) * (size_t)w * 8 + (i % (uint32_t)w) * 8 + (size_t)x] = v;
            }
        {
            int lo = 255, hi = 0;
            size_t q, np = (size_t)w * 64 * (size_t)rows;
            for (q = 0; q < np; q++) if (img[q]) { if (img[q] < lo) lo = img[q]; if (img[q] > hi) hi = img[q]; }
            as_preview(pal_off, pal, bpp8 ? 256 : 16, bpp8 && hi >= 32 ? lo & ~15 : 0);   /* indices that already carry a palette slot */
        }
        snprintf(rel, sizeof rel, "gfx/assets/%s.png", name);
        {
            size_t pn = 0;
            uint8_t *png = png_encode_indexed(img, (uint32_t)w * 8, (uint32_t)rows * 8, pal, bpp8 ? 256 : 16, 0, &pn);
            if (!png) die("cannot encode png");
            put_file(rel, png, pn);
            free(png);
        }
        free(img);
        as_png++;
        oprintf(f, "  %s = { kind = \"%s\", file = \"assets/%s.png\", tiles = %d%s", name, bpp8 ? "tiles8" : "tiles", name, ntiles, lz ? ", lz = true" : "");
        if (n % (uint32_t)tb) { oprintf(f, ", tail = \""); for (i = (uint32_t)ntiles * (uint32_t)tb; i < n; i++) oprintf(f, "%02X", d[i]); oprintf(f, "\""); }
        oprintf(f, " },\n");
    } else if (!strcmp(kind, "map") || !strcmp(kind, "pal")) {
        int map = kind[0] == 'm';
        oprintf(f, "  %s = { kind = \"%s\"%s, data = {", name, kind, lz ? ", lz = true" : "");
        for (i = 0; i + 1 < n; i += 2) oprintf(f, "%s%s0x%04X", i ? "," : "", i % (map ? 64 : 32) ? "" : "\n    ", d[i] | d[i + 1] << 8);
        if (n & 1) oprintf(f, " }, last = %u },\n", d[n - 1]); else oprintf(f, " } },\n");
    } else {
        oprintf(f, "  %s = { kind = \"bytes\"%s, hex = \"", name, lz ? ", lz = true" : "");
        for (i = 0; i < n; i++) oprintf(f, "%02X", d[i]);
        oprintf(f, "\" },\n");
    }
    free(d);
}

/* a table: rows of fields; pointers become asset names */
static void as_write_table(const char *name, uint32_t off, const char *spec)
{
    char fields[16][64];
    int nf = 0, k, stride = 0, rows = -1, r;
    const char *s = spec + 1, *e = strchr(spec, '}');
    Out *f = as_out;
    if (!e) return;
    while (s < e && nf < 16) {
        size_t l = 0;
        while (*s == ' ') s++;
        while (s + l < e && s[l] != ' ') l++;
        if (!l) break;
        memcpy(fields[nf], s, l); fields[nf][l] = 0; nf++;
        s += l;
    }
    for (k = 0; k < nf; k++) stride += fields[k][0] == 'p' || !strcmp(fields[k], "u32") ? 4 : !strcmp(fields[k], "u16") ? 2 : 1;
    if (e[1] == '*') rows = atoi(e + 2);
    if (rows < 0) rows = (int)(next_symbol(off) / (uint32_t)stride);
    as_mark(name, off);
    as_count++;
    oprintf(f, "  %s = { kind = \"table\", fields = \"", name);
    for (k = 0; k < nf; k++) oprintf(f, "%s%s", k ? " " : "", fields[k][0] == 'p' ? "p" : fields[k]);
    oprintf(f, "\", rows = {\n");
    {   /* the rows first (refs are written after the table, so collect them) */
        typedef struct { uint32_t off, size, pal; char kind[32], fb[128]; } Pend;
        Pend *pend = calloc((size_t)rows * (size_t)nf + 1, sizeof *pend);
        int np = 0;
        char buf[128];
        if (!pend) die("out of memory");
        for (r = 0; r < rows; r++) {
            uint32_t o = off + (uint32_t)(r * stride), vals[16];
            int pos = 0;
            for (k = 0; k < nf; k++) {
                int sz = fields[k][0] == 'p' || !strcmp(fields[k], "u32") ? 4 : !strcmp(fields[k], "u16") ? 2 : 1;
                vals[k] = sz == 4 ? rom_u32(&rom, o + (uint32_t)pos) : sz == 2 ? rom_u16(&rom, o + (uint32_t)pos) : rom.data[o + (uint32_t)pos];
                pos += sz;
            }
            oprintf(f, "    {");
            for (k = 0; k < nf; k++) {
                if (fields[k][0] == 'p' && valid_ptr(vals[k]) && (vals[k] & 0xFFFFFF) < rom.size) {
                    char kind[32], fb[128];
                    const char *sl = strchr(fields[k], '/'), *at = strchr(fields[k], '@');
                    uint32_t size = (uint32_t)-1, pal = 0;
                    size_t kl = strcspn(fields[k] + 2, "/@");
                    snprintf(kind, sizeof kind, "%.*s", (int)kl, fields[k] + 2);
                    if (sl) size = sl[1] == '$' ? vals[atoi(sl + 2) - 1] : (uint32_t)atoi(sl + 1);
                    if (at) {
                        if (at[1] == '#') { uint32_t v = vals[atoi(at + 2) - 1]; pal = valid_ptr(v) ? v & 0xFFFFFF : 0; }
                        else { uint32_t t = sym_off_of(at + 1), v = t ? rom_u32(&rom, t + (uint32_t)r * 8) : 0; pal = valid_ptr(v) ? v & 0xFFFFFF : 0; }
                    }
                    snprintf(fb, sizeof fb, "%s_%d", name, r);
                    {
                        int j, known = -1;
                        for (j = 0; j < nas_done; j++) if (as_done[j].off == (vals[k] & 0xFFFFFF)) { known = j; break; }
                        if (known >= 0) snprintf(buf, sizeof buf, "%s", as_done[known].name);
                        else {
                            for (j = 0; j < np; j++) if (pend[j].off == (vals[k] & 0xFFFFFF)) break;
                            if (j < np) snprintf(buf, sizeof buf, "%s", pend[j].fb);
                            else {
                                as_name_for(vals[k] & 0xFFFFFF, fb, buf, sizeof buf);
                                for (j = 0; j < np; j++) if (!strcmp(pend[j].fb, buf)) { snprintf(buf, sizeof buf, "%s", fb); break; }
                                pend[np].off = vals[k] & 0xFFFFFF; pend[np].size = size; pend[np].pal = pal;
                                snprintf(pend[np].kind, sizeof pend[np].kind, "%s", kind); snprintf(pend[np].fb, sizeof pend[np].fb, "%s", buf);
                                np++;
                            }
                        }
                    }
                    oprintf(f, "%s\"%s\"", k ? ", " : " ", buf);
                } else oprintf(f, "%s%u", k ? ", " : " ", (unsigned)vals[k]);
            }
            oprintf(f, " },\n");
        }
        oprintf(f, "  } },\n");
        for (k = 0; k < np; k++) {
            int j, known = 0;
            for (j = 0; j < nas_done; j++) if (as_done[j].off == pend[k].off) { known = 1; break; }
            if (!known) as_write_one(pend[k].fb, pend[k].off, pend[k].kind, pend[k].size, pend[k].pal);
        }
        free(pend);
    }
}

static void write_assets(void)
{
    size_t i, ns = symmap_count(sym);
    if (!(sym_offs = malloc((ns + 1) * sizeof *sym_offs))) die("out of memory");
    for (i = 0, nsym_offs = 0; i < ns; i++) { uint32_t o; if (symmap_entry(sym, i, &o)) sym_offs[nsym_offs++] = o; }
    qsort(sym_offs, nsym_offs, sizeof *sym_offs, cmp_u32);
    mkdirs("gfx"); mkdirs("gfx/assets");
    as_out = open_out("gfx/assets.lua");
    oprintf(as_out, "-- named assets the engine reads (src/assets.inc): tiles as indexed PNG (the PNG palette is a preview),\n"
                    "-- maps and palettes as 16-bit values, texts, byte strings (hex) and tables whose pointers name assets\nreturn {\n");
    for (i = 0; i < sizeof asset_list / sizeof *asset_list; i++) {
        uint32_t off = sym_off_of(asset_list[i].name), pal = 0;
        const char *spec = asset_list[i].spec, *at;
        char kind[64];
        int j, dup = 0;
        if (!off) continue;
        for (j = 0; j < nas_done; j++) if (!strcmp(as_done[j].name, asset_list[i].name)) dup = 1;
        if (dup) continue;
        if (spec[0] == '{') { as_write_table(asset_list[i].name, off, spec); continue; }
        at = strchr(spec, '@');
        snprintf(kind, sizeof kind, "%.*s", at ? (int)(at - spec) : (int)strlen(spec), spec);
        if (at) pal = sym_off_of(at + 1);
        for (j = 0; j < nas_done; j++)                        /* already written under another name: an alias */
            if (as_done[j].off == off && strncmp(kind, "text", 4)) { oprintf(as_out, "  %s = { kind = \"alias\", of = \"%s\" },\n", asset_list[i].name, as_done[j].name); dup = 1; break; }
        if (dup) { as_mark(asset_list[i].name, off); continue; }
        as_write_one(asset_list[i].name, off, kind, 0, pal);
    }
    oprintf(as_out, "}\n");
    close_out(as_out);
    printf("  assets: %d (%d PNG), %d LZ77 assets with a gap before the next symbol\n", as_count, as_png, as_lz_loose);
    free(sym_offs); free(as_done); as_done = NULL; nas_done = capas_done = 0;
}
