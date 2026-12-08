/* Game packs: reads a pack folder (docs/pack-format.md) into the engine's structures.
 * Pack Lua files are data: they run in a Lua state without libraries (no io/os), and only their returned
 * table is used. */
#include "pack.h"
#include "png.h"
#include "zip.h"
#include "../third_party/lua/lua.h"
#include "../third_party/lua/lauxlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const behavior_names[512] = {
#include "behavior_names.inc"
};

typedef struct { int group, num; char *id; } MapEntry;

struct Pack {
    char       dir[1024];
    Zip       *zip;                                            /* a .ember file; NULL for a pack folder */
    lua_State *L;
    MapEntry  *maps; int nmaps;
    int        tiles_primary, meta_primary, meta_total, pals_primary, pals_total;
    char      *obj_name[256]; int obj_count, obj_loaded;          /* gfx/objects/index.lua */
    Rom        code;                                           /* assembled scripts (pack_scripts) */
    uint32_t   scratch;                                        /* 64 KiB scratch + 64 KiB free space after them */
    Rom        sound;                                          /* assembled sound data (pack_sound) */
    Rom        assets;                                         /* assembled named assets (pack_assets) */
    struct AssetName { char *name; uint32_t off; } *asset_names;
    int        nasset_names;
    uint32_t   sound_table;
    int        labels;                                         /* registry ref: label -> offset in code */
};

const char *pack_dir(const Pack *p) { return p->dir; }

/* ---- files ------------------------------------------------------------------------ */

static uint8_t *read_file(const Pack *p, const char *rel, size_t *len)
{
    char path[1400];
    FILE *f;
    uint8_t *d;
    long n;
    if (p->zip) return zip_read(p->zip, rel, len);
    snprintf(path, sizeof path, "%s/%s", p->dir, rel);
    if (!(f = fopen(path, "rb"))) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    d = malloc(n > 0 ? (size_t)n : 1);
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return NULL; }
    fclose(f);
    *len = (size_t)n;
    return d;
}

uint8_t *pack_read(const Pack *p, const char *rel, size_t *len) { return read_file(p, rel, len); }

static int load_table(Pack *p, const char *rel);
static int fint(lua_State *L, int t, const char *k, int def);
static void fstr(lua_State *L, int t, const char *k, char *buf, size_t n);

int pack_file_count(const Pack *p) { return p->zip ? zip_count(p->zip) : 0; }
const char *pack_file_name(const Pack *p, int i) { return p->zip ? zip_name(p->zip, i) : NULL; }

int pack_reload_maps(Pack *p)
{
    int i, n;
    for (i = 0; i < p->nmaps; i++) free(p->maps[i].id);
    free(p->maps); p->maps = NULL; p->nmaps = 0;
    lua_settop(p->L, 0);
    if (load_table(p, "maps/index.lua")) return -1;
    n = (int)lua_rawlen(p->L, 1);
    p->maps = calloc((size_t)n + 1, sizeof *p->maps);
    for (i = 1; i <= n && p->maps; i++) {
        char id[96];
        lua_rawgeti(p->L, 1, i);
        if (lua_istable(p->L, -1)) {
            MapEntry *e = &p->maps[p->nmaps];
            e->group = fint(p->L, 2, "group", -1); e->num = fint(p->L, 2, "num", -1);
            fstr(p->L, 2, "id", id, sizeof id);
            if ((e->id = malloc(strlen(id) + 1))) { strcpy(e->id, id); p->nmaps++; }
        }
        lua_pop(p->L, 1);
    }
    lua_settop(p->L, 0);
    return 0;
}

static int in_list(const char *name, int n, const char *const *names)
{
    int i;
    for (i = 0; i < n; i++) if (!strcmp(names[i], name)) return 1;
    return 0;
}

int pack_write(Pack *p, int n, const char *const *names, const uint8_t *const *data, const size_t *lens, const char **err)
{
    char tmp[1100], path[1400];
    int i;
    if (!p->zip) {                                             /* a folder: write the files */
        for (i = 0; i < n; i++) {
            FILE *f;
            snprintf(path, sizeof path, "%s/%s", p->dir, names[i]);
            if (!(f = fopen(path, "wb")) || fwrite(data[i], 1, lens[i], f) != lens[i]) { if (f) fclose(f); *err = "cannot write a pack file"; return -1; }
            if (fclose(f)) { *err = "cannot write a pack file"; return -1; }
        }
        return 0;
    }
    {                                                          /* a .ember: a new ZIP next to it, then swapped in */
        ZipWriter *w;
        snprintf(tmp, sizeof tmp, "%s.tmp", p->dir);
        if (!(w = zip_create(tmp))) { *err = "cannot create the new pack file"; return -1; }
        for (i = 0; i < zip_count(p->zip); i++)
            if (!in_list(zip_name(p->zip, i), n, names)) zip_copy(w, p->zip, zip_name(p->zip, i));
        for (i = 0; i < n; i++) zip_add(w, names[i], data[i], lens[i]);
        if (zip_finish(w)) { remove(tmp); *err = "writing the pack failed"; return -1; }
        zip_close(p->zip); p->zip = NULL;                      /* Windows cannot replace an open file */
#ifdef _WIN32
        remove(p->dir);
#endif
        if (rename(tmp, p->dir)) { *err = "cannot replace the pack file"; p->zip = zip_open(p->dir); return -1; }
        if (!(p->zip = zip_open(p->dir))) { *err = "the new pack file does not open"; return -1; }
    }
    return 0;
}

/* runs a pack Lua file and leaves its table on the stack; -1 on error (nothing pushed) */
static int load_table(Pack *p, const char *rel)
{
    size_t len;
    uint8_t *src = read_file(p, rel, &len);
    int ok;
    if (!src) return -1;
    ok = !luaL_loadbufferx(p->L, (const char *)src, len, rel, "t") && !lua_pcall(p->L, 0, 1, 0);
    free(src);
    if (!ok) { fprintf(stderr, "pack: %s: %s\n", rel, lua_tostring(p->L, -1)); lua_pop(p->L, 1); return -1; }
    if (!lua_istable(p->L, -1)) { lua_pop(p->L, 1); return -1; }
    return 0;
}

static int fint(lua_State *L, int t, const char *k, int def)
{
    int v = def;
    lua_getfield(L, t, k);
    if (lua_isnumber(L, -1)) v = (int)lua_tointeger(L, -1);
    else if (lua_isboolean(L, -1)) v = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return v;
}

static void fstr(lua_State *L, int t, const char *k, char *buf, size_t n)
{
    lua_getfield(L, t, k);
    snprintf(buf, n, "%s", lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
    lua_pop(L, 1);
}

static int idx_int(lua_State *L, int t, int i, int def)
{
    int v = def;
    lua_rawgeti(L, t, i);
    if (lua_isnumber(L, -1)) v = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    return v;
}

/* ---- open / close -------------------------------------------------------------------- */

Pack *pack_open(const char *dir, const char **err)
{
    Pack *p = calloc(1, sizeof *p);
    int i, n, t;
    if (!p) { *err = "out of memory"; return NULL; }
    snprintf(p->dir, sizeof p->dir, "%s", dir);
    p->zip = zip_open(dir);                                    /* a .ember file, else a folder */
    if (!(p->L = luaL_newstate())) { free(p); *err = "out of memory"; return NULL; }
    if (load_table(p, "manifest.lua")) { *err = "pack: cannot read manifest.lua"; pack_close(p); return NULL; }
    t = lua_gettop(p->L);
    if (fint(p->L, t, "format", 0) != 1) { *err = "pack: unsupported format"; pack_close(p); return NULL; }
    lua_getfield(p->L, t, "limits");
    if (lua_istable(p->L, -1)) {
        int l = lua_gettop(p->L);
        p->tiles_primary = fint(p->L, l, "tiles_primary", 640);
        p->meta_primary = fint(p->L, l, "metatiles_primary", 640);
        p->meta_total = fint(p->L, l, "metatiles_total", 1024);
        p->pals_primary = fint(p->L, l, "pals_primary", 7);
        p->pals_total = fint(p->L, l, "pals_total", 13);
    }
    lua_settop(p->L, 0);
    (void)i; (void)n;
    if (pack_reload_maps(p)) { *err = "pack: cannot read maps/index.lua"; pack_close(p); return NULL; }
    return p;
}

void pack_close(Pack *p)
{
    int i;
    if (!p) return;
    if (p->L) lua_close(p->L);
    zip_close(p->zip);
    for (i = 0; i < p->nmaps; i++) free(p->maps[i].id);
    for (i = 0; i < 256; i++) free(p->obj_name[i]);
    for (i = 0; i < p->nasset_names; i++) free(p->asset_names[i].name);
    free(p->asset_names); free(p->assets.data);
    free(p->code.data); free(p->sound.data); free(p->maps); free(p);
}

int pack_map_count(const Pack *p) { return p->nmaps; }

const char *pack_map_id(const Pack *p, int group, int num)
{
    int i;
    for (i = 0; i < p->nmaps; i++) if (p->maps[i].group == group && p->maps[i].num == num) return p->maps[i].id;
    return NULL;
}

int pack_map_find(const Pack *p, const char *id, int *group, int *num)
{
    int i;
    for (i = 0; i < p->nmaps; i++)
        if (!strcmp(p->maps[i].id, id)) { *group = p->maps[i].group; *num = p->maps[i].num; return 0; }
    return -1;
}

int pack_manifest_int(Pack *p, const char *section, const char *key, int def)
{
    int v = def;
    if (load_table(p, "manifest.lua")) return def;
    if (section) { lua_getfield(p->L, -1, section); if (!lua_istable(p->L, -1)) { lua_settop(p->L, 0); return def; } }
    v = fint(p->L, lua_gettop(p->L), key, def);
    lua_settop(p->L, 0);
    return v;
}

const char *pack_manifest_str(Pack *p, const char *section, const char *key, char *buf, size_t n)
{
    buf[0] = 0;
    if (load_table(p, "manifest.lua")) return NULL;
    if (section) { lua_getfield(p->L, -1, section); if (!lua_istable(p->L, -1)) { lua_settop(p->L, 0); return NULL; } }
    fstr(p->L, lua_gettop(p->L), key, buf, n);
    lua_settop(p->L, 0);
    return buf[0] ? buf : NULL;
}

int pack_rom_stub(Pack *p, Rom *r, const char **err)
{
    char code[16];
    int rev;
    size_t n, i;
    const RomProfile *pr = rom_profiles(&n);
    memset(r, 0, sizeof *r);
    if (!pack_manifest_str(p, "engine", "code", code, sizeof code) && !pack_manifest_str(p, "source", "code", code, sizeof code)) {
        *err = "pack: manifest.lua names no game (engine.code)"; return -1;
    }
    rev = pack_manifest_int(p, "engine", "revision", -1);
    if (rev < 0) rev = pack_manifest_int(p, "source", "revision", 0);
    for (i = 0; i < n; i++) if (!strcmp(pr[i].code, code) && pr[i].revision == rev) r->profile = &pr[i];
    if (!r->profile) { *err = "pack: the game of this pack is not supported"; return -1; }
    snprintf(r->code, sizeof r->code, "%.4s", code); r->revision = (uint8_t)rev;
    snprintf(r->title, sizeof r->title, "%s", "PACK");
    r->exact = 1;
    return 0;
}

/* ---- tilesets ------------------------------------------------------------------------ */

static unsigned behavior_id(const char *name)
{
    unsigned i;
    if (name[0] == '0' && name[1] == 'x') return (unsigned)strtoul(name, NULL, 16) & 0x1FF;   /* an unnamed value */
    for (i = 0; i < 512; i++) if (behavior_names[i] && !strcmp(behavior_names[i], name)) return i;
    return 0;                                                      /* unknown: normal ground */
}

static uint32_t parse_colour(const char *s)
{
    unsigned long v;
    if (!s || s[0] != '#') return 0xFF000000u;
    v = strtoul(s + 1, NULL, 16);
    return 0xFF000000u | (uint32_t)(v & 0xFF) << 16 | (uint32_t)(v & 0xFF00) | (uint32_t)((v >> 16) & 0xFF);
}

static int tileset_load(Pack *p, const char *name, Tileset *t)
{
    char rel[1400];
    unsigned beh[1024], nbeh = 0, i, k, ntiles;
    uint32_t w, h;
    uint8_t *img, *raw;
    size_t len;
    int top;
    memset(t, 0, sizeof *t);
    snprintf(rel, sizeof rel, "tilesets/%s.lua", name);
    if (load_table(p, rel)) return -1;
    top = lua_gettop(p->L);
    ntiles = (unsigned)fint(p->L, top, "tiles", 0);
    lua_getfield(p->L, top, "palettes");
    for (i = 0; i < 16 && lua_istable(p->L, -1); i++) {
        lua_rawgeti(p->L, -1, (int)i + 1);
        for (k = 0; k < 16 && lua_istable(p->L, -1); k++) {
            lua_rawgeti(p->L, -1, (int)k + 1);
            t->pal[i][k] = parse_colour(lua_tostring(p->L, -1));
            lua_pop(p->L, 1);
        }
        lua_pop(p->L, 1);
    }
    lua_pop(p->L, 1);
    lua_getfield(p->L, top, "behaviours");
    if (lua_istable(p->L, -1))
        for (nbeh = 0; nbeh < 1024; nbeh++) {
            lua_rawgeti(p->L, -1, (int)nbeh + 1);
            if (!lua_isstring(p->L, -1)) { lua_pop(p->L, 1); break; }
            beh[nbeh] = behavior_id(lua_tostring(p->L, -1));
            lua_pop(p->L, 1);
        }
    t->anim_counter = (unsigned)fint(p->L, top, "anim_counter", 0);
    lua_getfield(p->L, top, "anim_sync");
    t->anim_sync = lua_toboolean(p->L, -1);
    lua_pop(p->L, 1);
    lua_getfield(p->L, top, "anims");
    if (lua_istable(p->L, -1)) {
        int la = lua_gettop(p->L), na = (int)lua_rawlen(p->L, la);
        if (na > 0 && (t->anim = calloc((size_t)na, sizeof *t->anim)))
            for (i = 0; i < (unsigned)na; i++) {
                TileAnim *a = &t->anim[t->nanim];
                int at;
                lua_rawgeti(p->L, la, (int)i + 1);
                at = lua_gettop(p->L);
                if (lua_istable(p->L, at)) {
                    fstr(p->L, at, "name", a->name, sizeof a->name);
                    a->tile = (uint16_t)fint(p->L, at, "tile", 0); a->ntiles = (uint16_t)fint(p->L, at, "tiles", 0);
                    a->every = (uint16_t)fint(p->L, at, "every", 1); a->phase = (uint16_t)fint(p->L, at, "phase", 0);
                    if (!a->every) a->every = 1;
                    a->phase %= a->every;
                    lua_getfield(p->L, at, "frames");
                    for (k = 0; lua_istable(p->L, -1) && k < sizeof a->seq; k++) {
                        lua_rawgeti(p->L, -1, (int)k + 1);
                        if (!lua_isnumber(p->L, -1)) { lua_pop(p->L, 1); break; }
                        a->seq[k] = (uint8_t)lua_tointeger(p->L, -1);
                        lua_pop(p->L, 1);
                    }
                    a->nseq = (uint8_t)k;
                    if (a->name[0] && a->ntiles && a->nseq) t->nanim++;
                }
                lua_settop(p->L, la);
            }
    }
    lua_settop(p->L, top - 1);
    for (i = 0; i < (unsigned)t->nanim; i++) {                 /* frames: tilesets/<name>.anim.<anim>.png */
        TileAnim *a = &t->anim[i];
        unsigned rows = (a->ntiles + 15u) / 16u, f, q;
        snprintf(rel, sizeof rel, "tilesets/%s.anim.%s.png", name, a->name);
        if (!(raw = read_file(p, rel, &len))) continue;
        img = png_read_indexed_mem(raw, len, &w, &h, NULL);
        free(raw);
        if (img && w == 128 && h >= rows * 8) {
            a->nframes = (uint8_t)(h / (rows * 8) > 255 ? 255 : h / (rows * 8));
            if ((a->frames = malloc((size_t)a->nframes * a->ntiles * 64 + 1)))
                for (f = 0; f < a->nframes; f++)
                    for (q = 0; q < a->ntiles; q++) {
                        unsigned y, x;
                        for (y = 0; y < 8; y++) for (x = 0; x < 8; x++)
                            a->frames[((size_t)f * a->ntiles + q) * 64 + y * 8 + x] = img[((size_t)f * rows * 8 + (q / 16) * 8 + y) * 128 + (q % 16) * 8 + x] & 15;
                    }
            if (!a->frames) a->nframes = 0;
        }
        free(img);
    }

    snprintf(rel, sizeof rel, "tilesets/%s.png", name);
    if (!(raw = read_file(p, rel, &len))) return -1;
    img = png_read_indexed_mem(raw, len, &w, &h, NULL);
    free(raw);
    if (!img || w % 8 || (w / 8) * (h / 8) < ntiles) { free(img); return -1; }
    t->ntiles = ntiles;
    t->pix = malloc((size_t)ntiles * 64 + 1);
    if (!t->pix) { free(img); return -1; }
    for (i = 0; i < ntiles; i++) {
        unsigned tx = i % (w / 8), ty = i / (w / 8), y, x;
        for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) t->pix[i * 64 + y * 8 + x] = img[(ty * 8 + y) * w + tx * 8 + x] & 15;
    }
    free(img);

    snprintf(rel, sizeof rel, "tilesets/%s.meta", name);
    if (!(raw = read_file(p, rel, &len))) return -1;
    t->nmeta = (unsigned)(len / 16);
    t->meta = malloc((size_t)t->nmeta * 16 + 1);
    for (i = 0; t->meta && i < t->nmeta * 8; i++) t->meta[i] = (uint16_t)(raw[i * 2] | raw[i * 2 + 1] << 8);
    free(raw);
    snprintf(rel, sizeof rel, "tilesets/%s.attr", name);
    if (!(raw = read_file(p, rel, &len))) return -1;
    t->attr = calloc((size_t)t->nmeta + 1, sizeof *t->attr);
    for (i = 0; t->attr && i < t->nmeta && i * 4 + 4 <= len; i++) {
        uint32_t a = (uint32_t)raw[i * 4] | (uint32_t)raw[i * 4 + 1] << 8 | (uint32_t)raw[i * 4 + 2] << 16 | (uint32_t)raw[i * 4 + 3] << 24;
        unsigned b = a & 0x3FF;
        t->attr[i] = (b < nbeh ? beh[b] : 0) | (a & 0x07000000u) | (a & 0x60000000u);
    }
    free(raw);
    return t->meta && t->attr ? 0 : -1;
}

int pack_tileset(Pack *p, const char *name, Tileset *t) { return tileset_load(p, name, t); }

void tileset_free(Tileset *t) { tileset_anim_free(t); free(t->pix); free(t->meta); free(t->attr); memset(t, 0, sizeof *t); }

/* an animation's frames as a PNG: a sheet 16 tiles wide per frame, the frames one under the other */
uint8_t *tileanim_encode(const Tileset *t, int k, int secondary, size_t *len)
{
    const TileAnim *a = &t->anim[k];
    unsigned rows = (a->ntiles + 15u) / 16u, f, q, y;
    uint8_t *img, *png;
    *len = 0;
    if (!a->nframes || !rows || !(img = calloc((size_t)128 * rows * 8 * a->nframes, 1))) return NULL;
    for (f = 0; f < a->nframes; f++)
        for (q = 0; q < a->ntiles; q++)
            for (y = 0; y < 8; y++) memcpy(img + ((size_t)f * rows * 8 + (q / 16) * 8 + y) * 128 + (q % 16) * 8, a->frames + ((size_t)f * a->ntiles + q) * 64 + y * 8, 8);
    png = png_encode_indexed(img, 128, rows * 8 * a->nframes, t->pal[secondary ? 7 : 0], 16, 1, len);
    free(img);
    return png;
}

const char *pack_behavior_name(unsigned id) { return id < 512 ? behavior_names[id] : NULL; }

int pack_behavior_id(const char *name)
{
    unsigned i;
    for (i = 0; i < 512; i++) if (behavior_names[i] && !strcmp(behavior_names[i], name)) return (int)i;
    return -1;
}

/* the four files of a tileset, as ember-pack writes them: .png, .meta, .attr, .lua (malloc'd) */
int tileset_encode(const Tileset *t, int secondary, uint8_t *out[4], size_t len[4])
{
    unsigned rows = (t->ntiles + 15) / 16, i, x, y, nused = 0;
    int idx_of[512];
    const char *used[512];
    static char unnamed[512][8];
    uint8_t *img;
    char *l;
    size_t n = 0, cap;
    memset(out, 0, 4 * sizeof *out); memset(len, 0, 4 * sizeof *len);
    if (!(img = calloc((size_t)128 * rows * 8 + 1, 1))) return -1;
    for (i = 0; i < t->ntiles; i++)
        for (y = 0; y < 8; y++)
            for (x = 0; x < 8; x++) img[((i / 16) * 8 + y) * 128 + (i % 16) * 8 + x] = t->pix[i * 64 + y * 8 + x];
    out[0] = rows ? png_encode_indexed(img, 128, rows * 8, t->pal[secondary ? 7 : 0], 16, 1, &len[0]) : NULL;
    free(img);
    out[1] = malloc((size_t)t->nmeta * 16 + 1); len[1] = (size_t)t->nmeta * 16;
    for (i = 0; out[1] && i < t->nmeta * 8; i++) { out[1][i * 2] = (uint8_t)t->meta[i]; out[1][i * 2 + 1] = (uint8_t)(t->meta[i] >> 8); }
    for (i = 0; i < 512; i++) idx_of[i] = -1;
    out[2] = malloc((size_t)t->nmeta * 4 + 1); len[2] = (size_t)t->nmeta * 4;
    for (i = 0; out[2] && i < t->nmeta; i++) {
        uint32_t a = t->attr[i], beh = a & 0x1FF, v;
        if (idx_of[beh] < 0) {
            idx_of[beh] = (int)nused;
            if (behavior_names[beh]) used[nused] = behavior_names[beh];
            else { snprintf(unnamed[nused], sizeof unnamed[nused], "0x%02X", (unsigned)beh); used[nused] = unnamed[nused]; }
            nused++;
        }
        v = (uint32_t)idx_of[beh] | (a & 0x07000000u) | (a & 0x60000000u);
        out[2][i * 4] = (uint8_t)v; out[2][i * 4 + 1] = (uint8_t)(v >> 8); out[2][i * 4 + 2] = (uint8_t)(v >> 16); out[2][i * 4 + 3] = (uint8_t)(v >> 24);
    }
    cap = 4096 + (size_t)nused * 48 + (size_t)t->nanim * 400;
    if ((l = malloc(cap))) {
        n += (size_t)snprintf(l + n, cap - n, "return {\n  secondary = %s, tiles = %u, metatiles = %u,\n  palettes = {\n", secondary ? "true" : "false", t->ntiles, t->nmeta);
        for (i = 0; i < 16; i++) {
            n += (size_t)snprintf(l + n, cap - n, "    {");
            for (x = 0; x < 16; x++) {
                uint32_t c = t->pal[i][x];
                n += (size_t)snprintf(l + n, cap - n, "\"#%02x%02x%02x\"%s", (unsigned)(c & 0xFF), (unsigned)((c >> 8) & 0xFF), (unsigned)((c >> 16) & 0xFF), x < 15 ? "," : "");
            }
            n += (size_t)snprintf(l + n, cap - n, "},\n");
        }
        n += (size_t)snprintf(l + n, cap - n, "  },\n  behaviours = {");
        for (i = 0; i < nused; i++) n += (size_t)snprintf(l + n, cap - n, "%s\"%s\"", i ? ", " : "", used[i]);
        n += (size_t)snprintf(l + n, cap - n, "},\n");
        if (t->nanim) {
            int k, q;
            n += (size_t)snprintf(l + n, cap - n, "  anim_counter = %u,%s\n  anims = {\n", t->anim_counter, t->anim_sync ? " anim_sync = true," : "");
            for (k = 0; k < t->nanim; k++) {
                const TileAnim *a = &t->anim[k];
                n += (size_t)snprintf(l + n, cap - n, "    { name = \"%s\", tile = %u, tiles = %u, every = %u, phase = %u, frames = {",
                                      a->name, a->tile, a->ntiles, a->every, a->phase);
                for (q = 0; q < a->nseq; q++) n += (size_t)snprintf(l + n, cap - n, "%s%u", q ? ", " : " ", a->seq[q]);
                n += (size_t)snprintf(l + n, cap - n, " } },\n");
            }
            n += (size_t)snprintf(l + n, cap - n, "  },\n");
        }
        n += (size_t)snprintf(l + n, cap - n, "}\n");
    }
    out[3] = (uint8_t *)l; len[3] = n;
    if ((rows && !out[0]) || !out[1] || !out[2] || !out[3]) { for (i = 0; i < 4; i++) free(out[i]); return -1; }
    return 0;
}

/* ---- layouts and maps ----------------------------------------------------------------------- */

/* layout of a map: size and grid (and, if m, border and tilesets) */
static uint16_t *layout_load(Pack *p, const char *layout, int *w, int *h, Map *m)
{
    char rel[300], pri[96], sec[96];
    uint16_t *g;
    uint8_t *raw;
    size_t len;
    int top, i;
    snprintf(rel, sizeof rel, "layouts/%s.lua", layout);
    if (load_table(p, rel)) return NULL;
    top = lua_gettop(p->L);
    *w = fint(p->L, top, "width", 0); *h = fint(p->L, top, "height", 0);
    if (m) {
        m->bw = fint(p->L, top, "border_width", 2); m->bh = fint(p->L, top, "border_height", 2);
        if (m->bw < 1 || m->bh < 1 || m->bw * m->bh > 16) { m->bw = 2; m->bh = 2; }
        lua_getfield(p->L, top, "border");
        for (i = 0; i < m->bw * m->bh; i++) m->border[i] = (uint16_t)(lua_istable(p->L, -1) ? idx_int(p->L, top + 1, i + 1, 0) : 0);
        lua_pop(p->L, 1);
        fstr(p->L, top, "primary", pri, sizeof pri); fstr(p->L, top, "secondary", sec, sizeof sec);
    }
    lua_settop(p->L, top - 1);
    if (*w <= 0 || *h <= 0 || *w > 512 || *h > 512) return NULL;
    snprintf(rel, sizeof rel, "layouts/%s.bin", layout);
    if (!(raw = read_file(p, rel, &len)) || len < (size_t)(*w) * (*h) * 2) { free(raw); return NULL; }
    g = malloc((size_t)(*w) * (*h) * sizeof *g);
    for (i = 0; g && i < *w * *h; i++) g[i] = (uint16_t)(raw[i * 2] | raw[i * 2 + 1] << 8);
    free(raw);
    if (m && g && (tileset_load(p, pri, &m->pri) || tileset_load(p, sec, &m->sec))) { free(g); return NULL; }
    return g;
}

/* setmaplayoutindex: m's grid, border and tilesets become those of layout index (1-based, the ROM's table) */
int pack_layout_set(Pack *p, Map *m, int index)
{
    char name[96] = "";
    int top, w, h;
    Map t;
    uint16_t *g;
    if (load_table(p, "layouts/index.lua")) return -1;
    top = lua_gettop(p->L);
    lua_rawgeti(p->L, top, index);
    if (lua_isstring(p->L, -1)) snprintf(name, sizeof name, "%s", lua_tostring(p->L, -1));
    lua_settop(p->L, top - 1);
    if (!name[0]) return -1;
    memset(&t, 0, sizeof t);
    t.attr16 = m->attr16; t.prim_tiles = m->prim_tiles; t.prim_meta = m->prim_meta; t.total_meta = m->total_meta;
    t.prim_pals = m->prim_pals; t.total_pals = m->total_pals; t.tile_bits = m->tile_bits;
    if (!(g = layout_load(p, name, &w, &h, &t))) return -1;
    tileset_anim_free(&m->pri); tileset_anim_free(&m->sec);
    free(m->grid); free(m->pri.pix); free(m->sec.pix);
    free(m->pri.meta); free(m->sec.meta); free(m->pri.attr); free(m->sec.attr);
    m->grid = g; m->w = w; m->h = h; m->pri = t.pri; m->sec = t.sec;
    m->bw = t.bw; m->bh = t.bh; memcpy(m->border, t.border, sizeof m->border);
    return 0;
}

static int dir_of(const char *s)
{
    return !strcmp(s, "south") ? DIR_SOUTH : !strcmp(s, "north") ? DIR_NORTH : !strcmp(s, "west") ? DIR_WEST :
           !strcmp(s, "east") ? DIR_EAST : DIR_NONE;
}

/* the layout name of map id; 0 on success */
static int map_layout_name(Pack *p, const char *id, char *layout, size_t n)
{
    char rel[160];
    snprintf(rel, sizeof rel, "maps/%s.lua", id);
    if (load_table(p, rel)) return -1;
    fstr(p->L, lua_gettop(p->L), "layout", layout, n);
    lua_pop(p->L, 1);
    return layout[0] ? 0 : -1;
}

/* the i-th entry (1-based) of list field k of table t pushed; 0 if missing */
static int list_item(lua_State *L, int t, const char *k, int i)
{
    lua_getfield(L, t, k);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 0; }
    lua_rawgeti(L, -1, i);
    lua_remove(L, -2);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 0; }
    return 1;
}

/* a script reference in a map: a label (string), or an old pack's ROM address */
static uint32_t field_script(Pack *p, int t, const char *k)
{
    uint32_t v = 0;
    lua_getfield(p->L, t, k);
    if (lua_type(p->L, -1) == LUA_TSTRING) {
        if (!(v = pack_script_label(p, lua_tostring(p->L, -1))))
            fprintf(stderr, "pack: unknown script %s\n", lua_tostring(p->L, -1));
    } else if (lua_isinteger(p->L, -1)) v = (uint32_t)lua_tointeger(p->L, -1);
    if (!v && lua_isnil(p->L, -1) && !strcmp(k, "script")) v = (uint32_t)fint(p->L, t, "data", 0);   /* old packs */
    lua_pop(p->L, 1);
    return v;
}

int pack_map_load(Pack *p, const World *w, int group, int num, Map *m)
{
    const char *id = pack_map_id(p, group, num);
    char rel[160], layout[96], s[96];
    int top, i, e;
    memset(m, 0, sizeof *m);
    if (!id) return -1;
    snprintf(rel, sizeof rel, "maps/%s.lua", id);
    if (load_table(p, rel)) return -1;
    top = lua_gettop(p->L);
    m->rom = w ? w->rom : NULL; m->group = group; m->num = num;
    m->prim_tiles = p->tiles_primary; m->prim_meta = p->meta_primary; m->total_meta = p->meta_total;
    m->prim_pals = p->pals_primary; m->total_pals = p->pals_total;
    m->music = (uint16_t)fint(p->L, top, "music_id", 0);
    m->map_scripts = field_script(p, top, "map_scripts");
    m->mapsec = (uint8_t)fint(p->L, top, "mapsec", 0); m->cave = (uint8_t)fint(p->L, top, "cave", 0);
    m->weather = (uint8_t)fint(p->L, top, "weather", 0); m->map_type = (uint8_t)fint(p->L, top, "map_type", 0);
    m->floor = (uint8_t)fint(p->L, top, "floor", 0); m->battle_scene = (uint8_t)fint(p->L, top, "battle_scene", 0);
    m->allow_bike = (uint8_t)fint(p->L, top, "allow_bike", 0); m->allow_escape = (uint8_t)fint(p->L, top, "allow_escape", 0);
    m->allow_run = (uint8_t)fint(p->L, top, "allow_run", 0); m->show_name = (uint8_t)fint(p->L, top, "show_name", 0);

    for (i = 1; list_item(p->L, top, "objects", i) && m->nobj < (int)(sizeof m->obj / sizeof m->obj[0]); i++) {
        ObjectEvent *o = &m->obj[m->nobj++];
        e = lua_gettop(p->L);
        o->local_id = (uint8_t)fint(p->L, e, "id", 0); o->gfx = (uint8_t)fint(p->L, e, "gfx", 0);
        o->x = (int16_t)fint(p->L, e, "x", 0); o->y = (int16_t)fint(p->L, e, "y", 0);
        o->elevation = (uint8_t)fint(p->L, e, "elevation", 0); o->movement = (uint8_t)fint(p->L, e, "movement", 0);
        o->range_x = (uint8_t)fint(p->L, e, "range_x", 0); o->range_y = (uint8_t)fint(p->L, e, "range_y", 0);
        o->trainer_type = (uint8_t)fint(p->L, e, "trainer_type", 0); o->trainer_range = (uint8_t)fint(p->L, e, "trainer_range", 0);
        o->reveal_flag = (uint16_t)fint(p->L, e, "reveal_flag", 0);
        o->script = field_script(p, e, "script"); o->flag = (uint16_t)fint(p->L, e, "flag", 0);
        lua_pop(p->L, 1);
    }
    for (i = 1; list_item(p->L, top, "warps", i) && m->nwarp < (int)(sizeof m->warp / sizeof m->warp[0]); i++) {
        WarpEvent *wp = &m->warp[m->nwarp++];
        int g = 0x7F, n = 0x7F;
        e = lua_gettop(p->L);
        wp->x = (int16_t)fint(p->L, e, "x", 0); wp->y = (int16_t)fint(p->L, e, "y", 0);
        wp->elevation = (uint8_t)fint(p->L, e, "elevation", 0); wp->warp_id = (uint8_t)fint(p->L, e, "warp", 0);
        fstr(p->L, e, "map", s, sizeof s);
        pack_map_find(p, s, &g, &n);
        wp->group = (uint8_t)g; wp->num = (uint8_t)n;
        lua_pop(p->L, 1);
    }
    for (i = 1; list_item(p->L, top, "triggers", i) && m->ncoord < (int)(sizeof m->coord / sizeof m->coord[0]); i++) {
        e = lua_gettop(p->L);
        m->coord[m->ncoord].x = (int16_t)fint(p->L, e, "x", 0); m->coord[m->ncoord].y = (int16_t)fint(p->L, e, "y", 0);
        m->coord[m->ncoord].var = (uint16_t)fint(p->L, e, "var", 0); m->coord[m->ncoord].value = (uint16_t)fint(p->L, e, "value", 0);
        m->coord[m->ncoord].script = field_script(p, e, "script");
        m->ncoord++;
        lua_pop(p->L, 1);
    }
    for (i = 1; list_item(p->L, top, "signs", i) && m->nbg < (int)(sizeof m->bg / sizeof m->bg[0]); i++) {
        BgEvent *b = &m->bg[m->nbg++];
        e = lua_gettop(p->L);
        b->x = (int16_t)fint(p->L, e, "x", 0); b->y = (int16_t)fint(p->L, e, "y", 0);
        b->elevation = (uint8_t)fint(p->L, e, "elevation", 0); b->kind = (uint8_t)fint(p->L, e, "kind", 0);
        b->script = b->kind <= 4 ? field_script(p, e, "script") : (uint32_t)fint(p->L, e, "data", 0);
        lua_pop(p->L, 1);
    }
    m->dive_group = m->dive_num = m->emerge_group = m->emerge_num = -1;
    {   /* connections: neighbours' grids, walkable directions only */
        struct { int dir, offset; char map[96]; } cl[16];
        int nc = 0;
        for (i = 1; list_item(p->L, top, "connections", i) && nc < 16; i++) {
            e = lua_gettop(p->L);
            fstr(p->L, e, "dir", s, sizeof s);
            cl[nc].dir = !strcmp(s, "dive") ? 5 : !strcmp(s, "emerge") ? 6 : dir_of(s); cl[nc].offset = fint(p->L, e, "offset", 0);
            fstr(p->L, e, "map", cl[nc].map, sizeof cl[nc].map);
            nc++;
            lua_pop(p->L, 1);
        }
        fstr(p->L, top, "layout", layout, sizeof layout);
        lua_settop(p->L, top - 1);
        for (i = 0; i < nc && m->nconn < 8; i++) {
            Connection *co = &m->conn[m->nconn];
            char cl_layout[96];
            int g, n;
            if (cl[i].dir >= 5 && !pack_map_find(p, cl[i].map, &g, &n)) {
                if (cl[i].dir == 5) { m->dive_group = g; m->dive_num = n; } else { m->emerge_group = g; m->emerge_num = n; }
                continue;
            }
            if (cl[i].dir == DIR_NONE || cl[i].dir >= 5 || pack_map_find(p, cl[i].map, &g, &n) || map_layout_name(p, cl[i].map, cl_layout, sizeof cl_layout)) continue;
            co->dir = cl[i].dir; co->offset = cl[i].offset; co->group = g; co->num = n;
            if ((co->grid = layout_load(p, cl_layout, &co->w, &co->h, NULL))) m->nconn++;
        }
    }
    if (!(m->grid = layout_load(p, layout, &m->w, &m->h, m))) { map_free(m); return -1; }
    return 0;
}

/* ---- overworld graphics ------------------------------------------------------------------ */

static void obj_index(Pack *p)
{
    int i, n;
    if (p->obj_loaded) return;
    p->obj_loaded = 1;
    if (load_table(p, "gfx/objects/index.lua")) return;
    p->obj_count = fint(p->L, 1, "count", 0);
    n = (int)lua_rawlen(p->L, 1);
    for (i = 1; i <= n; i++) {
        char name[96];
        int id;
        lua_rawgeti(p->L, 1, i);
        if (lua_istable(p->L, -1)) {
            id = fint(p->L, 2, "id", -1);
            fstr(p->L, 2, "name", name, sizeof name);
            if (id >= 0 && id < 256 && name[0] && !p->obj_name[id] && (p->obj_name[id] = malloc(strlen(name) + 1))) strcpy(p->obj_name[id], name);
        }
        lua_pop(p->L, 1);
    }
    lua_settop(p->L, 0);
}

int pack_object_gfx_count(Pack *p) { obj_index(p); return p->obj_count; }

/* palette list (16 "#rrggbb") at field k of table t */
static void read_palette(lua_State *L, int t, const char *k, uint32_t *pal)
{
    int i;
    lua_getfield(L, t, k);
    for (i = 0; i < 16 && lua_istable(L, -1); i++) {
        lua_rawgeti(L, -1, i + 1);
        pal[i] = parse_colour(lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

/* a frame strip: base.png (frames side by side) + base.lua (width, height, frames, palette) */
static int strip_load(Pack *p, const char *base, Sprite *s, int want_pal)
{
    char rel[300];
    uint8_t *raw, *img;
    size_t len;
    uint32_t w, h;
    int top, f, y, n;
    snprintf(rel, sizeof rel, "%s.lua", base);
    if (load_table(p, rel)) return -1;
    top = lua_gettop(p->L);
    s->w = fint(p->L, top, "width", 0); s->h = fint(p->L, top, "height", 0); n = fint(p->L, top, "frames", 0);
    if (want_pal) read_palette(p->L, top, "palette", s->pal);
    lua_settop(p->L, top - 1);
    if (s->w < 1 || s->h < 1 || s->w > 64 || s->h > 64 || n < 1) return -1;
    if (n > 9) n = 9;
    snprintf(rel, sizeof rel, "%s.png", base);
    if (!(raw = read_file(p, rel, &len))) return -1;
    img = png_read_indexed_mem(raw, len, &w, &h, NULL);
    free(raw);
    if (!img || (int)h < s->h || (int)w < s->w * n) { free(img); return -1; }
    for (f = 0; f < n; f++) {
        if (!(s->frame[f] = malloc((size_t)s->w * s->h))) break;
        for (y = 0; y < s->h; y++) {
            int x;
            for (x = 0; x < s->w; x++) s->frame[f][y * s->w + x] = img[(size_t)y * w + (size_t)(f * s->w + x)] & 15;
        }
        s->nframes = f + 1;
    }
    free(img);
    s->ok = s->nframes > 0;
    return s->ok ? 0 : -1;
}

int pack_object_gfx(Pack *p, unsigned gfx, Sprite *s)
{
    char base[160];
    obj_index(p);
    if (gfx >= 256 || !p->obj_name[gfx]) return -1;
    snprintf(base, sizeof base, "gfx/objects/%s", p->obj_name[gfx]);
    return strip_load(p, base, s, 1);
}

int pack_surf_blob(Pack *p, Sprite *s) { return strip_load(p, "gfx/field/surf_blob", s, 0); }

int pack_doors(Pack *p, DoorGfx **doors)
{
    DoorGfx *list;
    int i, n, cnt = 0;
    *doors = NULL;
    if (load_table(p, "gfx/doors/index.lua")) return 0;
    n = (int)lua_rawlen(p->L, 1);
    if (!(list = calloc((size_t)n + 1, sizeof *list))) { lua_settop(p->L, 0); return 0; }
    for (i = 1; i <= n; i++) {
        DoorGfx *d = &list[cnt];
        char img_name[96], rel[160];
        uint8_t *raw, *img;
        size_t len;
        uint32_t w, h;
        int k, fh, f, part, t;
        lua_rawgeti(p->L, 1, i);
        if (!lua_istable(p->L, -1)) { lua_pop(p->L, 1); continue; }
        d->metatile = (uint16_t)fint(p->L, 2, "metatile", 0); d->sound = (uint8_t)fint(p->L, 2, "sound", 0);
        d->large = (uint8_t)fint(p->L, 2, "large", 0);
        fstr(p->L, 2, "image", img_name, sizeof img_name);
        lua_getfield(p->L, 2, "palettes");
        for (k = 0; k < 8; k++) d->pal[k] = (uint8_t)(lua_istable(p->L, -1) ? idx_int(p->L, 3, k + 1, 0) : 0);
        lua_settop(p->L, 1);
        d->ntiles = d->large ? 24 : 12; fh = d->large ? 32 : 16;
        snprintf(rel, sizeof rel, "gfx/doors/%s.png", img_name);
        if (!(raw = read_file(p, rel, &len))) continue;
        img = png_read_indexed_mem(raw, len, &w, &h, NULL);
        free(raw);
        if (!img || w < 48 || (int)h < fh || !(d->tiles = malloc((size_t)d->ntiles * 64))) { free(img); continue; }
        for (f = 0; f < 3; f++)                                    /* frames 16 wide -> tiles in the GBA's order */
            for (part = 0; part < (d->large ? 2 : 1); part++)
                for (k = 0; k < 4; k++) {
                    int y, x;
                    t = f * (d->large ? 8 : 4) + part * 4 + k;
                    for (y = 0; y < 8; y++)
                        for (x = 0; x < 8; x++)
                            d->tiles[t * 64 + y * 8 + x] = img[(size_t)(part * 16 + (k >> 1) * 8 + y) * w + (size_t)(f * 16 + (k & 1) * 8 + x)] & 15;
                }
        free(img);
        cnt++;
    }
    lua_settop(p->L, 0);
    *doors = list;
    return cnt;
}

/* ---- text ------------------------------------------------------------------------------------- */

static uint8_t *png_file(Pack *p, const char *rel, uint32_t *w, uint32_t *h)
{
    size_t len;
    uint8_t *raw = read_file(p, rel, &len), *img;
    if (!raw) return NULL;
    img = png_read_indexed_mem(raw, len, w, h, NULL);
    free(raw);
    return img;
}

int pack_text(Pack *p, TextRes *t)
{
    uint8_t *img;
    uint32_t w, h;
    int c, x, y, cw, ch, top;
    /* font: 16 x 16 grid of glyph cells (0 empty, 1 text, 2 shadow) + widths */
    if (load_table(p, "gfx/font/normal.lua")) return -1;
    top = lua_gettop(p->L);
    cw = fint(p->L, top, "cell_width", GLYPH_W); ch = fint(p->L, top, "cell_height", GLYPH_H);
    lua_getfield(p->L, top, "widths");
    for (c = 0; c < 256; c++) t->width[c] = (uint8_t)(lua_istable(p->L, -1) ? idx_int(p->L, top + 1, c + 1, 0) : 0);
    lua_settop(p->L, top - 1);
    if (!(img = png_file(p, "gfx/font/normal.png", &w, &h)) || w < (uint32_t)cw * 16 || h < (uint32_t)ch * 16) { free(img); return -1; }
    for (c = 0; c < 256; c++)
        for (y = 0; y < ch && y < GLYPH_H; y++)
            for (x = 0; x < cw && x < GLYPH_W; x++) {
                uint8_t v = img[(size_t)((c / 16) * ch + y) * w + (size_t)((c % 16) * cw + x)];
                t->glyph[c][y * GLYPH_W + x] = (uint8_t)(v <= 2 && x < t->width[c] ? v : 0);
            }
    free(img);
    /* dialogue frame: 240 x 48 over screen rows 112-159 */
    if (load_table(p, "gfx/ui/dialogue_frame.lua")) return -1;
    read_palette(p->L, lua_gettop(p->L), "palette", t->frame_pal);
    lua_settop(p->L, 0);
    if (!(img = png_file(p, "gfx/ui/dialogue_frame.png", &w, &h)) || w < 240 || h < 48) { free(img); return -1; }
    for (y = 0; y < 48; y++) for (x = 0; x < 240; x++) t->frame[y][x] = img[(size_t)y * w + (size_t)x] & 15;
    free(img);
    if (load_table(p, "gfx/ui/text.lua")) return -1;
    read_palette(p->L, lua_gettop(p->L), "palette", t->pal);
    lua_settop(p->L, 0);
    return 0;
}

/* ---- data tables (data/ Lua files) ------------------------------------------------------- */

#include "gamedata.h"
#include "gen3text.h"
#include "data_names.inc"

/* name -> id lookup tables live in the Lua registry-free stack: one table per kind, at fixed indexes */
enum { K_TYPE = 1, K_EFFECT, K_EVO, K_GROWTH, K_EGG, K_HOLD, K_POCKET, K_SPECIES, K_MOVE, K_ITEM, K_ABILITY, K_CLASS, K_PIC, K_TRAINER, K_COUNT };

static void vocab_table(lua_State *L, const char *const *names, int n)
{
    int i;
    lua_newtable(L);
    for (i = 0; i < n; i++) if (names[i]) { lua_pushinteger(L, i); lua_setfield(L, -2, names[i]); }
}

/* ids from the order of a data list (entry k is id k-1), or from data/ids/<file> if the list is not data */
static void order_table(lua_State *L, int list)
{
    int i, n = list ? (int)lua_rawlen(L, list) : 0;
    lua_newtable(L);
    for (i = 1; i <= n; i++) {
        lua_rawgeti(L, list, i);
        if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "id");
            if (lua_isstring(L, -1)) { lua_pushinteger(L, i - 1); lua_setfield(L, -4, lua_tostring(L, -2)); }
            lua_pop(L, 1);
        } else if (lua_isstring(L, -1)) { lua_pushinteger(L, i - 1); lua_setfield(L, -3, lua_tostring(L, -2)); }
        lua_pop(L, 1);
    }
}

/* the value at the stack top as an id of kind k (a name or a number); pops it */
static int id_of(lua_State *L, int kind)
{
    int v = 0;
    if (lua_type(L, -1) == LUA_TNUMBER) v = (int)lua_tointeger(L, -1);
    else if (lua_type(L, -1) == LUA_TSTRING) {
        lua_pushvalue(L, -1);
        lua_rawget(L, kind);
        if (lua_isnumber(L, -1)) v = (int)lua_tointeger(L, -1);
        else {
            const char *s = lua_tostring(L, -2), *u = strrchr(s, '_');
            if (u && u[1] >= '0' && u[1] <= '9') v = atoi(u + 1);   /* PREFIX_<n>: an unnamed id */
            else fprintf(stderr, "pack: unknown name %s\n", s);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return v;
}
static int field_id(lua_State *L, int t, const char *k, int kind) { lua_getfield(L, t, k); return id_of(L, kind); }
static int at_id(lua_State *L, int t, int i, int kind) { lua_rawgeti(L, t, i); return id_of(L, kind); }

static void field_text(lua_State *L, int t, const char *k, uint8_t *out, int max)
{
    lua_getfield(L, t, k);
    if (lua_isstring(L, -1)) text_from_utf8(gen3_charmap(), lua_tostring(L, -1), out, max); else out[0] = 0xFF;
    lua_pop(L, 1);
}

static void field_bytes(lua_State *L, int t, const char *k, uint8_t *out, int n)
{
    int i;
    lua_getfield(L, t, k);
    for (i = 0; i < n; i++) out[i] = lua_istable(L, -1) ? (uint8_t)idx_int(L, lua_gettop(L), i + 1, 0) : 0;
    lua_pop(L, 1);
}

/* an id list field into a malloc'd u16 array */
static int field_ids(lua_State *L, int t, const char *k, int kind, uint16_t **out)
{
    int n = 0, i, l;
    *out = NULL;
    lua_getfield(L, t, k);
    l = lua_gettop(L);
    if (lua_istable(L, l) && (n = (int)lua_rawlen(L, l)) > 0 && (*out = malloc((size_t)n * sizeof **out)))
        for (i = 0; i < n; i++) (*out)[i] = (uint16_t)at_id(L, l, i + 1, kind);
    else n = 0;
    lua_settop(L, l - 1);
    return n;
}

static int list_len(lua_State *L, int t);
static int field_bool(lua_State *L, int t, const char *k);

static int field_map(Pack *p, int t, const char *k, int8_t *group, int8_t *num)
{
    char map[96];
    int g, n;
    fstr(p->L, t, k, map, sizeof map);
    if (!map[0]) return -1;
    if (pack_map_find(p, map, &g, &n)) { fprintf(stderr, "pack: unknown map %s\n", map); return -1; }
    *group = (int8_t)g; *num = (int8_t)n;
    return 0;
}

/* a text field into a malloc'd 0xFF-terminated string; returns its size (0 if none) */
static int field_text_alloc(lua_State *L, int t, const char *k, uint8_t **out)
{
    int n = 0;
    *out = NULL;
    lua_getfield(L, t, k);
    if (lua_isstring(L, -1)) {
        size_t len = lua_rawlen(L, -1) + 2;
        if ((*out = malloc(len))) n = text_from_utf8(gen3_charmap(), lua_tostring(L, -1), *out, (int)len) + 1;
    }
    lua_pop(L, 1);
    return n;
}

static void field_raw(lua_State *L, int t, const char *k, uint8_t *out, int size)   /* fixed-size game string */
{
    uint8_t tmp[64];
    int n;
    memset(out, 0, (size_t)size);
    field_text(L, t, k, tmp, size + 1 < 64 ? size + 1 : 64);
    for (n = 0; n < size && tmp[n] != 0xFF; n++) out[n] = tmp[n];
    if (n < size) out[n] = 0xFF;
}

static void pack_misc(Pack *p, GameData *d, int dx, int hl, int ms, int td, int rm)
{
    lua_State *L = p->L;
    int i, k, t, n;
    if ((n = list_len(L, dx)) > 0 && (d->dex = calloc((size_t)n, sizeof *d->dex))) {
        d->ndex = n;
        for (i = 0; i < n; i++) {
            DexEntry *e = &d->dex[i];
            lua_rawgeti(L, dx, i + 1);
            t = lua_gettop(L);
            e->category[0] = 0xFF;
            if (lua_istable(L, t)) {
                field_text(L, t, "category", e->category, 13);
                e->height = (uint16_t)fint(L, t, "height", 0); e->weight = (uint16_t)fint(L, t, "weight", 0);
                e->ntext = field_text_alloc(L, t, "text", &e->text);
                e->ntext2 = field_text_alloc(L, t, "text2", &e->text2);
            }
            lua_settop(L, t - 1);
        }
    }
    if ((n = list_len(L, hl)) > 0 && (d->heal = calloc((size_t)n, sizeof *d->heal))) {
        d->nheal = n;
        for (i = 0; i < n; i++) {
            HealEntry *e = &d->heal[i];
            lua_rawgeti(L, hl, i + 1);
            t = lua_gettop(L);
            e->group = e->num = e->respawn_group = e->respawn_num = -1;
            if (lua_istable(L, t)) {
                field_map(p, t, "map", &e->group, &e->num);
                e->x = (int16_t)fint(L, t, "x", 0); e->y = (int16_t)fint(L, t, "y", 0);
                field_map(p, t, "respawn", &e->respawn_group, &e->respawn_num);
            }
            lua_settop(L, t - 1);
        }
    }
    if ((d->mapsec_names = malloc(256 * sizeof *d->mapsec_names))) {
        for (i = 0; i < 256; i++) d->mapsec_names[i][0] = 0xFF;
        for (i = 0; i < 256 && i < list_len(L, ms); i++) {
            lua_rawgeti(L, ms, i + 1);
            if (lua_istable(L, -1)) field_text(L, lua_gettop(L), "name", d->mapsec_names[i], 24);
            lua_pop(L, 1);
        }
    }
    if ((n = list_len(L, td)) > 0 && (d->trades = calloc((size_t)n, sizeof *d->trades))) {
        d->ntrades = n;
        for (i = 0; i < n; i++) {
            TradeEntry *e = &d->trades[i];
            lua_rawgeti(L, td, i + 1);
            t = lua_gettop(L);
            if (lua_istable(L, t)) {
                e->species = (uint16_t)field_id(L, t, "species", K_SPECIES);
                e->wanted = (uint16_t)field_id(L, t, "wanted", K_SPECIES);
                e->item = (uint16_t)field_id(L, t, "item", K_ITEM);
                field_raw(L, t, "nickname", e->nick, 11);
                field_raw(L, t, "ot_name", e->ot_name, 11);
                field_bytes(L, t, "ivs", e->ivs, 6);
                field_bytes(L, t, "contest", e->contest, 5);
                e->second_ability = (uint8_t)field_bool(L, t, "second_ability");
                lua_getfield(L, t, "personality"); e->personality = (uint32_t)lua_tointeger(L, -1); lua_pop(L, 1);
                lua_getfield(L, t, "ot_id"); e->ot_id = (uint32_t)lua_tointeger(L, -1); lua_pop(L, 1);
                e->ot_gender = (uint8_t)fint(L, t, "ot_gender", 0);
                e->sheen = (uint8_t)fint(L, t, "sheen", 0);
                e->mail = (uint8_t)fint(L, t, "mail", 0);
            }
            lua_settop(L, t - 1);
        }
    }
    if ((n = list_len(L, rm)) > 0 && (d->rematches = calloc((size_t)n, sizeof *d->rematches))) {
        for (i = 0; i < n; i++) {
            RematchEntry *e = &d->rematches[d->nrematches];
            int l;
            lua_rawgeti(L, rm, i + 1);
            t = lua_gettop(L);
            if (lua_istable(L, t)) {
                field_map(p, t, "map", &e->group, &e->num);
                lua_getfield(L, t, "trainers"); l = lua_gettop(L);
                for (k = 0; k < 6 && k < list_len(L, l); k++) {
                    lua_rawgeti(L, l, k + 1);
                    if (lua_isstring(L, -1) && !strcmp(lua_tostring(L, -1), "skip")) { e->trainers[k] = 0xFFFF; lua_pop(L, 1); }
                    else e->trainers[k] = (uint16_t)id_of(L, K_TRAINER);
                }
                if (e->trainers[0]) d->nrematches++;
            }
            lua_settop(L, t - 1);
        }
    }
}

static void text_value(lua_State *L, int idx, TextList *l, int i)   /* a Lua string at idx into list entry i */
{
    size_t n;
    const char *v = lua_isstring(L, idx) && lua_type(L, idx) == LUA_TSTRING ? lua_tolstring(L, idx, &n) : NULL;
    uint8_t *buf;
    if (!v || !l || !(buf = malloc(n + 2))) return;
    gamedata_text_set(l, i, buf, text_from_utf8(gen3_charmap(), v, buf, (int)n + 2) + 1);
    free(buf);
}

static void pack_texts(Pack *p, GameData *d)
{
    lua_State *L = p->L;
    int t, i, k, n;
    lua_settop(L, 0);
    if (!load_table(p, "text/strings.lua")) {                 /* key = text */
        t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t)) {
            if (lua_type(L, -2) == LUA_TSTRING) text_value(L, -1, gamedata_text_list(d, lua_tostring(L, -2), 1), 0);
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
    }
    if (!load_table(p, "text/battle.lua")) {                  /* STRINGID_* = text */
        TextList *l = gamedata_text_list(d, "battle", 512);
        t = lua_gettop(L);
        vocab_table(L, battle_string_names, 512);
        lua_pushnil(L);
        while (lua_next(L, t)) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                int id;
                lua_pushvalue(L, -2);
                id = id_of(L, t + 1);
                if (id > 0 && id < 512) text_value(L, -1, l, id);
            }
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
    }
    if (!load_table(p, "text/lists.lua")) {                   /* name = { texts } */
        t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t)) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1) && (n = (int)lua_rawlen(L, -1)) > 0) {
                TextList *l = gamedata_text_list(d, lua_tostring(L, -2), n);
                int lt = lua_gettop(L);
                for (i = 0; i < n; i++) { lua_rawgeti(L, lt, i + 1); text_value(L, -1, l, i); lua_pop(L, 1); }
            }
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
    }
    if (!load_table(p, "text/multichoice.lua")) {             /* in id order: { id = ..., texts... } */
        t = lua_gettop(L);
        for (k = 0; k < (int)lua_rawlen(L, t); k++) {
            int e;
            lua_rawgeti(L, t, k + 1);
            e = lua_gettop(L);
            if (lua_istable(L, e) && (n = (int)lua_rawlen(L, e)) > 0) {
                char key[32];
                TextList *l;
                snprintf(key, sizeof key, "multichoice/%d", k);
                l = gamedata_text_list(d, key, n);
                for (i = 0; i < n; i++) { lua_rawgeti(L, e, i + 1); text_value(L, -1, l, i); lua_pop(L, 1); }
            }
            lua_settop(L, t);
        }
        lua_settop(L, 0);
    }
}

static int list_len(lua_State *L, int t) { return lua_istable(L, t) ? (int)lua_rawlen(L, t) : 0; }

static int field_bool(lua_State *L, int t, const char *k)
{
    int v;
    lua_getfield(L, t, k);
    v = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return v;
}

static void pack_items(Pack *p, GameData *d, int it)
{
    lua_State *L = p->L;
    int i, t;
    d->nitems = list_len(L, it);
    if (!d->nitems || !(d->items = calloc((size_t)d->nitems, sizeof *d->items))) { d->nitems = 0; return; }
    for (i = 0; i < d->nitems; i++) {
        ItemEntry *e = &d->items[i];
        lua_rawgeti(L, it, i + 1);
        t = lua_gettop(L);
        e->name[0] = 0xFF;
        if (lua_istable(L, t)) {
            field_text(L, t, "name", e->name, 14);
            e->price = (uint16_t)fint(L, t, "price", 0);
            e->pocket = (uint8_t)field_id(L, t, "pocket", K_POCKET);
            e->hold = (uint8_t)field_id(L, t, "hold", K_HOLD);
            e->hold_param = (uint8_t)fint(L, t, "hold_param", 0);
            lua_getfield(L, t, "description");
            if (lua_isstring(L, -1)) {
                size_t n = lua_rawlen(L, -1) + 1;                  /* never more bytes than UTF-8 bytes */
                if ((e->desc = malloc(n + 1))) e->ndesc = text_from_utf8(gen3_charmap(), lua_tostring(L, -1), e->desc, (int)n + 1) + 1;
            }
            lua_pop(L, 1);
        }
        lua_settop(L, t - 1);
    }
}

static void pack_trainers(Pack *p, GameData *d, int cl, int tr)
{
    lua_State *L = p->L;
    int i, k, t, l;
    d->nclasses = list_len(L, cl);
    if (d->nclasses && !(d->classes = calloc((size_t)d->nclasses, sizeof *d->classes))) d->nclasses = 0;
    for (i = 0; i < d->nclasses; i++) {
        TrainerClassEntry *c = &d->classes[i];
        lua_rawgeti(L, cl, i + 1);
        t = lua_gettop(L);
        c->name[0] = 0xFF; c->money = 5; c->battle_music = 297; c->victory_music = 310;
        if (lua_istable(L, t)) {
            field_text(L, t, "name", c->name, 13);
            c->money = (uint8_t)fint(L, t, "money", 5);
            c->rival = (uint8_t)field_bool(L, t, "rival");
            c->battle_music = (uint16_t)fint(L, t, "battle_music_id", 297);
            c->victory_music = (uint16_t)fint(L, t, "victory_music_id", 310);
        }
        lua_settop(L, t - 1);
    }
    d->ntrainers = list_len(L, tr);
    if (!d->ntrainers || !(d->trainers = calloc((size_t)d->ntrainers, sizeof *d->trainers))) { d->ntrainers = 0; return; }
    for (i = 0; i < d->ntrainers; i++) {
        TrainerEntry *e = &d->trainers[i];
        lua_rawgeti(L, tr, i + 1);
        t = lua_gettop(L);
        if (!lua_istable(L, t)) { lua_settop(L, t - 1); continue; }
        e->cls = (uint8_t)field_id(L, t, "class", K_CLASS);
        lua_getfield(L, t, "name");                            /* the raw 12 bytes: 0xFF-terminated, rest kept as 0 */
        if (lua_isstring(L, -1)) { uint8_t tmp[24]; int n = text_from_utf8(gen3_charmap(), lua_tostring(L, -1), tmp, 13);
                                   memcpy(e->name, tmp, (size_t)(n + 1 < 12 ? n + 1 : 12)); }
        else e->name[0] = 0xFF;
        lua_pop(L, 1);
        e->pic = (uint8_t)field_id(L, t, "pic", K_PIC);
        e->music = (uint8_t)fint(L, t, "music", 0);
        e->dbl = (uint8_t)field_bool(L, t, "double");
        lua_getfield(L, t, "ai");
        e->ai_flags = lua_isnumber(L, -1) ? (uint32_t)lua_tointeger(L, -1) : 0;
        lua_pop(L, 1);
        lua_getfield(L, t, "items"); l = lua_gettop(L);
        if (lua_istable(L, l)) for (k = 0; k < 4; k++) e->items[k] = (uint16_t)at_id(L, l, k + 1, K_ITEM);
        lua_settop(L, t);
        lua_getfield(L, t, "party"); l = lua_gettop(L);
        for (k = 0; k < 6 && k < list_len(L, l); k++) {
            TrainerMon *m = &e->party[k];
            int mt, q;
            lua_rawgeti(L, l, k + 1);
            mt = lua_gettop(L);
            if (lua_istable(L, mt)) {
                m->species = (uint16_t)field_id(L, mt, "species", K_SPECIES);
                m->level = (uint16_t)fint(L, mt, "level", 1);
                m->iv = (uint16_t)fint(L, mt, "iv", 0);
                lua_getfield(L, mt, "item");
                if (!lua_isnil(L, -1)) { e->held_items = 1; m->item = (uint16_t)id_of(L, K_ITEM); } else lua_pop(L, 1);
                lua_getfield(L, mt, "moves");
                if (lua_istable(L, -1)) { int mv = lua_gettop(L); e->custom_moves = 1; for (q = 0; q < 4; q++) m->moves[q] = (uint16_t)at_id(L, mv, q + 1, K_MOVE); }
                lua_settop(L, mt);
                e->nparty = (uint8_t)(k + 1);
            }
            lua_settop(L, l);
        }
        lua_settop(L, t - 1);
    }
}

static void pack_wild(Pack *p, GameData *d, int en)
{
    static const char *const kinds[WILD_KINDS] = { "land", "water", "rock_smash", "fishing" };
    lua_State *L = p->L;
    int i, k, q, t, a, n;
    char map[96];
    n = list_len(L, en);
    if (!n || !(d->wild = calloc((size_t)n, sizeof *d->wild))) return;
    for (i = 0; i < n; i++) {
        WildEntry *e = &d->wild[d->nwild];
        int group, num;
        lua_rawgeti(L, en, i + 1);
        t = lua_gettop(L);
        if (!lua_istable(L, t)) { lua_settop(L, t - 1); continue; }
        fstr(L, t, "map", map, sizeof map);
        if (pack_map_find(p, map, &group, &num)) { fprintf(stderr, "pack: encounters: unknown map %s\n", map); lua_settop(L, t - 1); continue; }
        e->group = (int8_t)group; e->num = (int8_t)num;
        for (k = 0; k < WILD_KINDS; k++) {
            lua_getfield(L, t, kinds[k]);
            a = lua_gettop(L);
            if (lua_istable(L, a)) {
                int ns = list_len(L, a) < 12 ? list_len(L, a) : 12;
                e->area[k].rate = (uint8_t)fint(L, a, "rate", 0);
                e->area[k].n = (uint8_t)ns;
                for (q = 0; q < ns; q++) {
                    lua_rawgeti(L, a, q + 1);
                    if (lua_istable(L, -1)) {
                        e->area[k].slot[q].min = (uint8_t)idx_int(L, a + 1, 1, 1);
                        e->area[k].slot[q].max = (uint8_t)idx_int(L, a + 1, 2, 1);
                        e->area[k].slot[q].species = (uint16_t)at_id(L, a + 1, 3, K_SPECIES);
                    }
                    lua_settop(L, a);
                }
            }
            lua_settop(L, t);
        }
        d->nwild++;
        lua_settop(L, t - 1);
    }
}

int pack_gamedata(Pack *p, GameData *d)
{
    lua_State *L = p->L;
    enum { SP = K_COUNT, MV, IT, AB, TY, EX, TE, CL, PI, TR, EN, DX, HL, MS, TD, RM, NFILES = RM - SP + 1 };   /* data files */
    static const char *const files[NFILES] = { "data/species.lua", "data/moves.lua", "data/items.lua", "data/abilities.lua",
                                         "data/types.lua", "data/experience.lua", "data/teachable.lua", "data/trainer_classes.lua",
                                         "data/trainer_pics.lua", "data/trainers.lua", "data/encounters.lua", "data/pokedex.lua",
                                         "data/heal_locations.lua", "data/map_sections.lua", "data/trades.lua", "data/rematches.lua" };
    int i, k, n, t;
    memset(d, 0, sizeof *d);
    lua_settop(L, 0);
    vocab_table(L, type_names, 32); vocab_table(L, effect_names, 256); vocab_table(L, evo_names, 32);
    vocab_table(L, growth_names, 8); vocab_table(L, egg_group_names, 16);
    vocab_table(L, hold_effect_names, 128); vocab_table(L, pocket_names, 8);
    for (i = K_SPECIES; i < K_COUNT; i++) lua_pushnil(L);
    for (i = 0; i < NFILES; i++) if (load_table(p, files[i])) lua_pushnil(L);
    order_table(L, lua_istable(L, SP) ? SP : 0); lua_replace(L, K_SPECIES);
    order_table(L, lua_istable(L, MV) ? MV : 0); lua_replace(L, K_MOVE);
    order_table(L, lua_istable(L, IT) ? IT : 0); lua_replace(L, K_ITEM);
    order_table(L, lua_istable(L, AB) ? AB : 0); lua_replace(L, K_ABILITY);
    order_table(L, lua_istable(L, CL) ? CL : 0); lua_replace(L, K_CLASS);
    order_table(L, lua_istable(L, PI) ? PI : 0); lua_replace(L, K_PIC);
    order_table(L, lua_istable(L, TR) ? TR : 0); lua_replace(L, K_TRAINER);
    if (!lua_istable(L, SP) || !lua_istable(L, MV)) { lua_settop(L, 0); return -1; }

    /* types */
    if (lua_istable(L, TY)) {
        lua_getfield(L, TY, "names");
        t = lua_gettop(L);
        for (i = 0; i < 32; i++) d->type_names[i][0] = 0xFF;
        if (lua_istable(L, t))
            for (i = 0; i < 32; i++) if (type_names[i]) field_text(L, t, type_names[i], d->type_names[i], 8);
        lua_settop(L, t - 1);
        lua_getfield(L, TY, "chart");
        t = lua_gettop(L);
        n = list_len(L, t);
        if (n && (d->chart = malloc((size_t)n * 3))) {
            for (i = 1; i <= n; i++) {
                lua_rawgeti(L, t, i);
                if (lua_istable(L, -1)) {
                    int e = lua_gettop(L);
                    d->chart[d->nchart][0] = (uint8_t)at_id(L, e, 1, K_TYPE);
                    d->chart[d->nchart][1] = (uint8_t)at_id(L, e, 2, K_TYPE);
                    d->chart[d->nchart][2] = (uint8_t)idx_int(L, e, 3, 10);
                    d->nchart++;
                } else if (lua_isstring(L, -1) && !strcmp(lua_tostring(L, -1), "foresight")) {
                    d->chart[d->nchart][0] = d->chart[d->nchart][1] = 0xFE; d->chart[d->nchart][2] = 0;
                    d->nchart++;
                }
                lua_settop(L, t);
            }
        }
        lua_settop(L, t - 1);
    }

    /* experience */
    if (lua_istable(L, EX))
        for (i = 0; i < 8; i++) {
            if (!growth_names[i]) continue;
            lua_getfield(L, EX, growth_names[i]);
            t = lua_gettop(L);
            if (lua_istable(L, t)) for (k = 0; k <= 100; k++) { lua_rawgeti(L, t, k + 1); d->exp[i][k] = (uint32_t)lua_tointeger(L, -1); lua_pop(L, 1); }
            lua_settop(L, t - 1);
        }

    /* abilities */
    d->nabilities = list_len(L, AB);
    if (d->nabilities && !(d->ability_names = calloc((size_t)d->nabilities, sizeof *d->ability_names))) d->nabilities = 0;
    for (i = 0; i < d->nabilities; i++) {
        lua_rawgeti(L, AB, i + 1);
        if (lua_istable(L, -1)) field_text(L, lua_gettop(L), "name", d->ability_names[i], 14); else d->ability_names[i][0] = 0xFF;
        lua_pop(L, 1);
    }

    /* moves */
    d->nmoves = list_len(L, MV);
    if (!(d->moves = calloc((size_t)d->nmoves + 1, sizeof *d->moves))) { lua_settop(L, 0); return -1; }
    for (i = 0; i < d->nmoves; i++) {
        MoveEntry *m = &d->moves[i];
        lua_rawgeti(L, MV, i + 1);
        t = lua_gettop(L);
        if (lua_istable(L, t)) {
            field_text(L, t, "name", m->name, 14);
            m->d.effect = (uint8_t)field_id(L, t, "effect", K_EFFECT);
            m->d.power = (uint8_t)fint(L, t, "power", 0);
            m->d.type = (uint8_t)field_id(L, t, "type", K_TYPE);
            m->d.accuracy = (uint8_t)fint(L, t, "accuracy", 0);
            m->d.pp = (uint8_t)fint(L, t, "pp", 0);
            m->d.sec_chance = (uint8_t)fint(L, t, "chance", 0);
            m->d.target = (uint8_t)fint(L, t, "target", 0);
            m->d.priority = (int8_t)fint(L, t, "priority", 0);
            m->d.flags = (int8_t)fint(L, t, "flags", 0);
        } else m->name[0] = 0xFF;
        lua_settop(L, t - 1);
    }

    /* TM/HM and tutor moves */
    if (lua_istable(L, TE)) {
        lua_getfield(L, TE, "tm");
        t = lua_gettop(L);
        d->ntm = list_len(L, t) < 64 ? list_len(L, t) : 64;
        for (i = 0; i < d->ntm; i++) d->tm_moves[i] = (uint16_t)at_id(L, t, i + 1, K_MOVE);
        lua_settop(L, t - 1);
        lua_getfield(L, TE, "tutor");
        t = lua_gettop(L);
        d->ntutor = list_len(L, t) < 32 ? list_len(L, t) : 32;
        for (i = 0; i < d->ntutor; i++) d->tutor_moves[i] = (uint16_t)at_id(L, t, i + 1, K_MOVE);
        lua_settop(L, t - 1);
    }

    /* species */
    d->nspecies = list_len(L, SP);
    d->nevo = d->nnational = d->nspecies;
    if (!(d->species = calloc((size_t)d->nspecies + 1, sizeof *d->species))) { lua_settop(L, 0); return -1; }
    for (i = 0; i < d->nspecies; i++) {
        SpeciesEntry *e = &d->species[i];
        SpeciesData *sd = &e->d;
        uint16_t *ids;
        int l;
        lua_rawgeti(L, SP, i + 1);
        t = lua_gettop(L);
        if (!lua_istable(L, t)) { e->name[0] = 0xFF; lua_settop(L, t - 1); continue; }
        field_text(L, t, "name", e->name, 12);
        e->national = (uint16_t)fint(L, t, "national", 0);
        field_bytes(L, t, "base", sd->base, 6);
        field_bytes(L, t, "ev_yield", sd->ev_yield, 6);
        lua_getfield(L, t, "types"); l = lua_gettop(L);
        if (lua_istable(L, l)) { sd->types[0] = (uint8_t)at_id(L, l, 1, K_TYPE); sd->types[1] = (uint8_t)at_id(L, l, 2, K_TYPE); }
        lua_settop(L, t);
        lua_getfield(L, t, "items"); l = lua_gettop(L);
        if (lua_istable(L, l)) { sd->items[0] = (uint16_t)at_id(L, l, 1, K_ITEM); sd->items[1] = (uint16_t)at_id(L, l, 2, K_ITEM); }
        lua_settop(L, t);
        lua_getfield(L, t, "egg_groups"); l = lua_gettop(L);
        if (lua_istable(L, l)) { sd->egg_groups[0] = (uint8_t)at_id(L, l, 1, K_EGG); sd->egg_groups[1] = (uint8_t)at_id(L, l, 2, K_EGG); }
        lua_settop(L, t);
        lua_getfield(L, t, "abilities"); l = lua_gettop(L);
        if (lua_istable(L, l)) { sd->abilities[0] = (uint8_t)at_id(L, l, 1, K_ABILITY); sd->abilities[1] = (uint8_t)at_id(L, l, 2, K_ABILITY); }
        lua_settop(L, t);
        sd->catch_rate = (uint8_t)fint(L, t, "catch_rate", 0);
        sd->exp_yield = (uint8_t)fint(L, t, "exp_yield", 0);
        sd->growth = (uint8_t)field_id(L, t, "growth", K_GROWTH);
        sd->gender = (uint8_t)fint(L, t, "gender", 0);
        sd->egg_cycles = (uint8_t)fint(L, t, "egg_cycles", 0);
        sd->friendship = (uint8_t)fint(L, t, "friendship", 0);
        sd->safari_flee = (uint8_t)fint(L, t, "safari_flee", 0);
        lua_getfield(L, t, "battle_base");
        if (lua_istable(L, -1)) { lua_pop(L, 1); field_bytes(L, t, "battle_base", e->battle_base, 6); e->has_battle_base = 1; }
        else lua_pop(L, 1);
        lua_getfield(L, t, "learnset"); l = lua_gettop(L);
        if ((n = list_len(L, l)) > 0 && (e->learnset = malloc((size_t)n * sizeof *e->learnset))) {
            for (k = 0; k < n; k++) {
                lua_rawgeti(L, l, k + 1);
                e->learnset[k] = (uint16_t)(idx_int(L, l + 1, 1, 0) << 9 | (at_id(L, l + 1, 2, K_MOVE) & 0x1FF));
                lua_settop(L, l);
            }
            e->nlearn = n;
        }
        lua_settop(L, t);
        lua_getfield(L, t, "evolutions"); l = lua_gettop(L);
        if ((n = list_len(L, l)) > 0) {
            for (k = 0; k < n && k < 5; k++) {
                int e2;
                lua_rawgeti(L, l, k + 1);
                e2 = lua_gettop(L);
                if (lua_istable(L, e2)) {
                    e->evo[k].method = (uint16_t)at_id(L, e2, 1, K_EVO);
                    e->evo[k].param = (uint16_t)at_id(L, e2, 2, K_ITEM);     /* a number (level) passes through */
                    e->evo[k].target = (uint16_t)at_id(L, e2, 3, K_SPECIES);
                }
                lua_settop(L, l);
            }
        }
        lua_settop(L, t);
        if ((n = field_ids(L, t, "tm", K_MOVE, &ids)) > 0) {
            for (k = 0; k < n; k++) for (l = 0; l < d->ntm; l++) if (d->tm_moves[l] == ids[k]) { e->tm[l / 8] |= (uint8_t)(1 << (l % 8)); break; }
            free(ids);
        }
        if ((n = field_ids(L, t, "tutor", K_MOVE, &ids)) > 0) {
            for (k = 0; k < n; k++) for (l = 0; l < d->ntutor; l++) if (d->tutor_moves[l] == ids[k]) { e->tutors |= 1u << l; break; }
            free(ids);
        }
        e->negg = field_ids(L, t, "egg_moves", K_MOVE, &e->egg_moves);
        lua_settop(L, t - 1);
    }
    pack_items(p, d, IT);
    pack_trainers(p, d, CL, TR);
    pack_wild(p, d, EN);
    pack_misc(p, d, DX, HL, MS, TD, RM);
    lua_settop(L, 0);
    pack_texts(p, d);
    return 0;
}

/* ---- event scripts (scripts/) ------------------------------------------------------------------------------
 * The script files are Lua: one statement per script command (docs/pack-format.md, "Scripts"). Running them
 * assembles the script memory the interpreter runs (World.code): commands in file order, then a data area with
 * the texts, movement lists, mart lists and pointer tables they refer to. Labels are global. */

typedef struct { uint8_t *d; size_t n, cap; } SBuf;
static struct {
    SBuf code, data;
    struct { uint8_t in_data; uint32_t pos, doff; char *label; } *fx;
    int nfx, capfx;
    int (*find)(const char *, const char **);
    int labels, texts;                                      /* registry refs: name -> offset, text -> data offset */
} SA;
#define DATA_LABEL 0x40000000u

static void sb_put(SBuf *b, const void *d, size_t n)
{
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 65536;
        while (c < b->n + n) c *= 2;
        b->d = realloc(b->d, c); b->cap = c;
    }
    if (b->d) memcpy(b->d + b->n, d, n);
    b->n += n;
}
static void sb_le(SBuf *b, uint32_t v, int n) { uint8_t t[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; sb_put(b, t, (size_t)n); }

static void s_fix(int in_data, const char *label, uint32_t doff)
{
    SBuf *b = in_data ? &SA.data : &SA.code;
    if (SA.nfx == SA.capfx) { SA.capfx = SA.capfx ? SA.capfx * 2 : 8192; SA.fx = realloc(SA.fx, (size_t)SA.capfx * sizeof *SA.fx); }
    SA.fx[SA.nfx].in_data = (uint8_t)in_data; SA.fx[SA.nfx].pos = (uint32_t)b->n; SA.fx[SA.nfx].doff = doff;
    SA.fx[SA.nfx].label = NULL;
    if (label) { size_t n = strlen(label) + 1; if ((SA.fx[SA.nfx].label = malloc(n))) memcpy(SA.fx[SA.nfx].label, label, n); }
    SA.nfx++;
    sb_le(b, 0, 4);
}

static int is_tagged(lua_State *L, int i, const char *tag)
{
    int r;
    lua_getfield(L, i, tag);
    r = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return r;
}

/* a 4-byte value: a number, a text (string), a label, a mart list, a movement list (plain table) */
static void s_value4(lua_State *L, int i, int in_data)
{
    SBuf *b = in_data ? &SA.data : &SA.code;
    i = lua_absindex(L, i);
    if (lua_isinteger(L, i)) { sb_le(b, (uint32_t)lua_tointeger(L, i), 4); return; }
    if (lua_isboolean(L, i)) { sb_le(b, (uint32_t)lua_toboolean(L, i), 4); return; }
    if (lua_type(L, i) == LUA_TSTRING) {                     /* text: encoded once */
        uint32_t off;
        lua_rawgeti(L, LUA_REGISTRYINDEX, SA.texts);
        lua_pushvalue(L, i);
        lua_rawget(L, -2);
        if (lua_isinteger(L, -1)) off = (uint32_t)lua_tointeger(L, -1);
        else {
            static uint8_t t[8192];
            int n = text_from_utf8(gen3_charmap(), lua_tostring(L, i), t, (int)sizeof t - 1);
            off = (uint32_t)SA.data.n;
            sb_put(&SA.data, t, (size_t)n + 1);
            lua_pushvalue(L, i); lua_pushinteger(L, off); lua_rawset(L, -4);
        }
        lua_pop(L, 2);
        s_fix(in_data, NULL, off);
        return;
    }
    if (!lua_istable(L, i)) { luaL_error(L, "bad script argument (%s)", luaL_typename(L, i)); return; }
    lua_getfield(L, i, "__label");
    if (lua_isstring(L, -1)) { s_fix(in_data, lua_tostring(L, -1), 0); lua_pop(L, 1); return; }
    lua_pop(L, 1);
    if (is_tagged(L, i, "__native")) { sb_le(b, 0, 4); return; }
    {
        int mart = is_tagged(L, i, "__mart"), k, n = (int)lua_rawlen(L, i);
        uint32_t off = (uint32_t)SA.data.n;
        for (k = 1; k <= n; k++) {
            lua_rawgeti(L, i, k);
            sb_le(&SA.data, (uint32_t)luaL_checkinteger(L, -1), mart ? 2 : 1);
            lua_pop(L, 1);
        }
        sb_le(&SA.data, mart ? 0 : 0xFE, mart ? 2 : 1);
        s_fix(in_data, NULL, off);
    }
}

static int s_emit(lua_State *L, int op, const char *sizes, const char *name)
{
    char tb[16];
    int i = 1, nargs = lua_gettop(L);
    uint8_t o = (uint8_t)op;
    if (strstr(name, "warp") && sizes[0] == '1' && sizes[1] == '1' && nargs == (int)strlen(sizes) - 1) {
        lua_Integer map = luaL_checkinteger(L, 1);           /* warps: one MAP_* (group << 8 | num) for group, num */
        lua_pushinteger(L, map & 0xFF); lua_insert(L, 2);
        lua_pushinteger(L, map >> 8); lua_replace(L, 1);
        nargs++;
    }
    if (*sizes == 'V') {                                    /* trainerbattle: type trainer local pointers... */
        int k, np = nargs - 3;
        snprintf(tb, sizeof tb, "122");
        for (k = 0; k < np && k < 8; k++) strcat(tb, "4");
        sizes = tb;
    }
    sb_put(&SA.code, &o, 1);
    for (; *sizes; sizes++, i++) {
        int n = *sizes - '0';
        if (n == 4) s_value4(L, i, 0);
        else sb_le(&SA.code, (uint32_t)(lua_isboolean(L, i) ? lua_toboolean(L, i) : luaL_optinteger(L, i, 0)), n);
    }
    return 0;
}

static int l_s_cmd(lua_State *L) { return s_emit(L, (int)lua_tointeger(L, lua_upvalueindex(1)), lua_tostring(L, lua_upvalueindex(2)), lua_tostring(L, lua_upvalueindex(3))); }

static int l_s_index(lua_State *L)                          /* env.<name>: a command, else a label */
{
    const char *k = luaL_checkstring(L, 2), *sz;
    char n[64];
    int op = SA.find(k, &sz);
    if (op < 0 && strlen(k) < sizeof n && k[0] && k[strlen(k) - 1] == '_') {
        snprintf(n, sizeof n, "%s", k); n[strlen(n) - 1] = 0;
        op = SA.find(n, &sz);
    }
    if (op >= 0) {
        lua_pushinteger(L, op); lua_pushstring(L, sz); lua_pushstring(L, k);
        lua_pushcclosure(L, l_s_cmd, 3);
        lua_pushvalue(L, 2); lua_pushvalue(L, -2); lua_rawset(L, 1);   /* cache */
        return 1;
    }
    lua_createtable(L, 0, 1);
    lua_pushvalue(L, 2); lua_setfield(L, -2, "__label");
    return 1;
}

static void s_define(lua_State *L, const char *name, uint32_t v)
{
    lua_rawgeti(L, LUA_REGISTRYINDEX, SA.labels);
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1)) { luaL_error(L, "label %s defined twice", name); return; }
    lua_pop(L, 1);
    lua_pushinteger(L, v); lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

static int l_s_label(lua_State *L) { s_define(L, luaL_checkstring(L, 1), (uint32_t)SA.code.n); return 0; }

static int l_s_msgbox(lua_State *L)                         /* msgbox(text, type) = loadword 0, text; callstd type */
{
    const char *sz;
    int lw = SA.find("loadword", &sz), cs = SA.find("callstd", &sz);
    uint8_t b;
    if (lw < 0 || cs < 0) return luaL_error(L, "msgbox: no loadword/callstd");
    b = (uint8_t)lw; sb_put(&SA.code, &b, 1); b = 0; sb_put(&SA.code, &b, 1);
    s_value4(L, 1, 0);
    b = (uint8_t)cs; sb_put(&SA.code, &b, 1); b = (uint8_t)luaL_checkinteger(L, 2); sb_put(&SA.code, &b, 1);
    return 0;
}

static int l_s_tag(lua_State *L)                            /* mart{...}, native"Name": tagged tables */
{
    const char *tag = lua_tostring(L, lua_upvalueindex(1));
    if (!lua_istable(L, 1)) { lua_createtable(L, 0, 1); lua_pushvalue(L, 1); lua_setfield(L, -2, "name"); lua_replace(L, 1); }
    lua_pushboolean(L, 1); lua_setfield(L, 1, tag);
    lua_settop(L, 1);
    return 1;
}

static void s_align(void) { while (SA.data.n & 3) sb_le(&SA.data, 0, 1); }

static int l_s_pointers(lua_State *L)                       /* pointers(name, {refs}): a table of 4-byte pointers */
{
    const char *name = luaL_checkstring(L, 1);
    int k, n;
    luaL_checktype(L, 2, LUA_TTABLE);
    s_align();
    s_define(L, name, (uint32_t)SA.data.n | DATA_LABEL);
    n = (int)lua_rawlen(L, 2);
    for (k = 1; k <= n; k++) { lua_rawgeti(L, 2, k); s_value4(L, -1, 1); lua_pop(L, 1); }
    return 0;
}

/* mapscripts(name, { {type, script}, {type, { {var, value, script}, ... }} }) */
static int l_s_mapscripts(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    int k, n, j, m;
    uint32_t sub[16] = {0};
    luaL_checktype(L, 2, LUA_TTABLE);
    n = (int)lua_rawlen(L, 2);
    if (n > 16) return luaL_error(L, "too many map scripts");
    for (k = 1; k <= n; k++) {                              /* the {var, value, script} tables first */
        lua_rawgeti(L, 2, k);
        lua_rawgeti(L, -1, 2);
        if (lua_istable(L, -1) && !is_tagged(L, -1, "__label")) {
            s_align();
            sub[k - 1] = (uint32_t)SA.data.n | 0x80000000u;
            m = (int)lua_rawlen(L, -1);
            for (j = 1; j <= m; j++) {
                lua_rawgeti(L, -1, j);
                lua_rawgeti(L, -1, 1); sb_le(&SA.data, (uint32_t)luaL_checkinteger(L, -1), 2); lua_pop(L, 1);
                lua_rawgeti(L, -1, 2); sb_le(&SA.data, (uint32_t)luaL_checkinteger(L, -1), 2); lua_pop(L, 1);
                lua_rawgeti(L, -1, 3); s_value4(L, -1, 1); lua_pop(L, 2);
            }
            sb_le(&SA.data, 0, 2);
        }
        lua_pop(L, 2);
    }
    s_align();
    s_define(L, name, (uint32_t)SA.data.n | DATA_LABEL);
    for (k = 1; k <= n; k++) {
        lua_rawgeti(L, 2, k);
        lua_rawgeti(L, -1, 1); sb_le(&SA.data, (uint32_t)luaL_checkinteger(L, -1), 1); lua_pop(L, 1);
        if (sub[k - 1]) s_fix(1, NULL, sub[k - 1] & 0x7FFFFFFFu);
        else { lua_rawgeti(L, -1, 2); s_value4(L, -1, 1); lua_pop(L, 1); }
        lua_pop(L, 1);
    }
    sb_le(&SA.data, 0, 1);
    return 0;
}

static uint32_t s_label_value(lua_State *L, const char *name, uint32_t dbase, int *ok)
{
    uint32_t v = 0;
    lua_rawgeti(L, LUA_REGISTRYINDEX, SA.labels);
    lua_getfield(L, -1, name);
    *ok = lua_isinteger(L, -1);
    if (*ok) { v = (uint32_t)lua_tointeger(L, -1); v = v & DATA_LABEL ? dbase + (v & ~DATA_LABEL) : v; }
    lua_pop(L, 2);
    return v;
}

/* Ember-Only script files: the index entries under lua/ */
int pack_lua_files(Pack *p, int (*run)(const char *rel, const char *src, size_t len))
{
    lua_State *L = p->L;
    int n, i, bad = 0;
    lua_settop(L, 0);
    if (load_table(p, "scripts/index.lua")) return 0;
    n = (int)lua_rawlen(L, 1);
    for (i = 1; i <= n; i++) {
        char rel[256];
        size_t len;
        uint8_t *src;
        lua_rawgeti(L, 1, i);
        if (lua_isstring(L, -1) && !strncmp(lua_tostring(L, -1), "lua/", 4)) {
            snprintf(rel, sizeof rel, "scripts/%s", lua_tostring(L, -1));
            if ((src = read_file(p, rel, &len))) { if (run(rel, (const char *)src, len)) bad++; free(src); }
            else { fprintf(stderr, "pack: %s missing\n", rel); bad++; }
        }
        lua_pop(L, 1);
    }
    lua_settop(L, 0);
    return bad ? -1 : 0;
}

static void s_named(void *ctx, const char *label, unsigned id)  /* an Ember-Only script: a stub calling Lua */
{
    lua_State *L = ctx;
    uint8_t stub[4] = {0xE0, (uint8_t)id, (uint8_t)(id >> 8), 0x03};      /* MOD_OPCODE id, return */
    if (getenv("PACK_DEBUG")) fprintf(stderr, "pack: Lua script %s (%u) at 0x%zx\n", label, id, SA.code.n);
    lua_rawgeti(L, LUA_REGISTRYINDEX, SA.labels);
    lua_pushinteger(L, (lua_Integer)SA.code.n); lua_setfield(L, -2, label);   /* defines or replaces the label */
    lua_pop(L, 1);
    sb_put(&SA.code, stub, 4);
}

int pack_scripts(Pack *p, World *w, int (*find)(const char *, const char **),
                 void (*named)(void (*def)(void *, const char *, unsigned), void *))
{
    lua_State *L = p->L;
    int n, i, env, nbad = 0;
    uint32_t dbase;
    if (p->code.data) { w->code = &p->code; return 0; }
    lua_settop(L, 0);
    if (load_table(p, "scripts/index.lua")) return 1;      /* no scripts: they stay in the ROM */
    memset(&SA, 0, sizeof SA);
    SA.find = find;
    lua_newtable(L); SA.labels = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_newtable(L); SA.texts = luaL_ref(L, LUA_REGISTRYINDEX);
    sb_le(&SA.code, 0, 4); sb_le(&SA.code, 0, 4);              /* offset 0 is no script */
    lua_newtable(L); env = lua_gettop(L);
    lua_createtable(L, 0, 1); lua_pushcfunction(L, l_s_index); lua_setfield(L, -2, "__index"); lua_setmetatable(L, env);
    lua_pushcfunction(L, l_s_label); lua_setfield(L, env, "label");
    lua_pushcfunction(L, l_s_msgbox); lua_setfield(L, env, "msgbox");
    lua_pushstring(L, "__mart"); lua_pushcclosure(L, l_s_tag, 1); lua_setfield(L, env, "mart");
    lua_pushstring(L, "__native"); lua_pushcclosure(L, l_s_tag, 1); lua_setfield(L, env, "native");
    lua_pushcfunction(L, l_s_pointers); lua_setfield(L, env, "pointers");
    lua_pushcfunction(L, l_s_mapscripts); lua_setfield(L, env, "mapscripts");
    if (!load_table(p, "scripts/constants.lua")) {           /* names: FLAG_*, VAR_*, ITEM_*, specials ... */
        lua_pushnil(L);
        while (lua_next(L, -2)) { lua_pushvalue(L, -2); lua_insert(L, -2); lua_rawset(L, env); }
        lua_pop(L, 1);
    }
    n = (int)lua_rawlen(L, 1);
    for (i = 1; i <= n; i++) {
        char rel[256];
        size_t len;
        uint8_t *src;
        lua_rawgeti(L, 1, i);
        snprintf(rel, sizeof rel, "scripts/%s", lua_tostring(L, -1));
        lua_pop(L, 1);
        if (!strncmp(rel, "scripts/lua/", 12)) continue;      /* Ember-Only: run by the Lua runtime */
        if (!(src = read_file(p, rel, &len))) { fprintf(stderr, "pack: %s missing\n", rel); nbad++; continue; }
        if (luaL_loadbufferx(L, (const char *)src, len, rel, "t") == LUA_OK) {
            lua_pushvalue(L, env); lua_setupvalue(L, -2, 1);
            if (lua_pcall(L, 0, 0, 0) != LUA_OK) { fprintf(stderr, "pack: %s\n", lua_tostring(L, -1)); lua_pop(L, 1); nbad++; }
        } else { fprintf(stderr, "pack: %s\n", lua_tostring(L, -1)); lua_pop(L, 1); nbad++; }
        free(src);
    }
    lua_settop(L, 0);
    if (named) named(s_named, L);                           /* Ember-Only scripts (and mods) by label */
    /* lay out: code, then the data area; resolve the pointers */
    while (SA.code.n & 3) sb_le(&SA.code, 0, 1);
    dbase = (uint32_t)SA.code.n;
    for (i = 0; i < SA.nfx; i++) {
        uint8_t *at = (SA.fx[i].in_data ? SA.data.d : SA.code.d) + SA.fx[i].pos;
        uint32_t v = dbase + SA.fx[i].doff;
        if (SA.fx[i].label) {
            int ok;
            v = s_label_value(L, SA.fx[i].label, dbase, &ok);
            if (!ok) { if (nbad++ < 10) fprintf(stderr, "pack: script label %s is not defined\n", SA.fx[i].label); }
            free(SA.fx[i].label);
        }
        v = v ? 0x08000000u | v : 0;
        at[0] = (uint8_t)v; at[1] = (uint8_t)(v >> 8); at[2] = (uint8_t)(v >> 16); at[3] = (uint8_t)(v >> 24);
    }
    free(SA.fx);
    sb_put(&SA.code, SA.data.d, SA.data.n);
    free(SA.data.d);
    while (SA.code.n & 0xFF) sb_le(&SA.code, 0xFF, 1);       /* Lua scripts' scratch area, free space for stubs */
    p->scratch = (uint32_t)SA.code.n;
    {
        static const uint8_t ff[256] = {0};
        int k;
        for (k = 0; k < 512; k++) sb_put(&SA.code, ff, sizeof ff);
        memset(SA.code.d + p->scratch, 0xFF, 0x20000);
    }
    /* labels: final offsets */
    lua_rawgeti(L, LUA_REGISTRYINDEX, SA.labels);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        uint32_t v = (uint32_t)lua_tointeger(L, -1);
        v = v & DATA_LABEL ? dbase + (v & ~DATA_LABEL) : v;
        lua_pushvalue(L, -2); lua_pushinteger(L, v); lua_rawset(L, -5);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    luaL_unref(L, LUA_REGISTRYINDEX, SA.texts);
    p->labels = SA.labels;
    p->code.data = SA.code.d; p->code.size = SA.code.n;
    p->code.profile = w->rom ? w->rom->profile : NULL;
    w->code = &p->code;
    if (nbad) fprintf(stderr, "pack: %d problems in the scripts\n", nbad);
    return nbad ? -1 : 0;
}

Rom *pack_script_memory(Pack *p, uint32_t *scratch)
{
    if (!p || !p->code.data) return NULL;
    *scratch = p->scratch;
    return &p->code;
}

uint32_t pack_script_label(Pack *p, const char *name)
{
    uint32_t v = 0;
    if (!p || !p->code.data) return 0;
    lua_rawgeti(p->L, LUA_REGISTRYINDEX, p->labels);
    lua_getfield(p->L, -1, name);
    if (lua_isinteger(p->L, -1)) v = 0x08000000u | (uint32_t)lua_tointeger(p->L, -1);
    lua_pop(p->L, 2);
    return v;
}

/* ---- sound (sound/) ------------------------------------------------------------------------------------------
 * Songs (MP2K token streams), voice groups, samples (WAV), programmable waves and key split tables are assembled
 * into the memory image the MP2K player reads (World.sound, song table at World.sound_table). Names are global
 * per kind; pointers are resolved after everything is placed. */

static struct {
    SBuf img;
    struct { uint32_t pos; char *name; } *fx;
    int nfx, capfx;
    int names;                                              /* registry ref: "kind:name" -> offset */
    int bad;
} SN;

static void sn_define(lua_State *L, char kind, const char *name, uint32_t off)
{
    char k[160];
    snprintf(k, sizeof k, "%c:%s", kind, name);
    lua_rawgeti(L, LUA_REGISTRYINDEX, SN.names);
    lua_pushinteger(L, off); lua_setfield(L, -2, k);
    lua_pop(L, 1);
}

static int sn_defined(lua_State *L, char kind, const char *name)
{
    char k[160];
    int r;
    snprintf(k, sizeof k, "%c:%s", kind, name);
    lua_rawgeti(L, LUA_REGISTRYINDEX, SN.names);
    lua_getfield(L, -1, k);
    r = !lua_isnil(L, -1);
    lua_pop(L, 2);
    return r;
}

static void sn_ref(char kind, const char *name)             /* a 4-byte pointer to a named object */
{
    if (SN.nfx == SN.capfx) { SN.capfx = SN.capfx ? SN.capfx * 2 : 4096; SN.fx = realloc(SN.fx, (size_t)SN.capfx * sizeof *SN.fx); }
    SN.fx[SN.nfx].pos = (uint32_t)SN.img.n;
    if ((SN.fx[SN.nfx].name = malloc(strlen(name) + 3))) { SN.fx[SN.nfx].name[0] = kind; SN.fx[SN.nfx].name[1] = ':'; strcpy(SN.fx[SN.nfx].name + 2, name); }
    SN.nfx++;
    sb_le(&SN.img, 0, 4);
}

static void sn_align(void) { while (SN.img.n & 3) sb_le(&SN.img, 0, 1); }

/* a WAV file as signed 8-bit samples (8-bit or 16-bit PCM, first channel) */
static int8_t *wav_read(Pack *p, const char *rel, uint32_t *n)
{
    size_t len, o = 12;
    uint8_t *d = read_file(p, rel, &len);
    int bits = 8, ch = 1;
    int8_t *out = NULL;
    *n = 0;
    if (!d) return NULL;
    if (len < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) { free(d); return NULL; }
    while (o + 8 <= len) {
        uint32_t cl = d[o + 4] | d[o + 5] << 8 | d[o + 6] << 16 | (uint32_t)d[o + 7] << 24;
        if (!memcmp(d + o, "fmt ", 4) && cl >= 16) { ch = d[o + 10] | d[o + 11] << 8; bits = d[o + 22] | d[o + 23] << 8; }
        if (!memcmp(d + o, "data", 4)) {
            uint32_t i, step = (uint32_t)(bits / 8) * (uint32_t)(ch ? ch : 1);
            if (o + 8 + cl > len) cl = (uint32_t)(len - o - 8);
            *n = step ? cl / step : 0;
            if ((out = malloc(*n + 1)))
                for (i = 0; i < *n; i++) {
                    const uint8_t *s = d + o + 8 + i * step;
                    out[i] = bits == 16 ? (int8_t)s[1] : (int8_t)(s[0] - 128);
                }
            break;
        }
        o += 8 + cl + (cl & 1);
    }
    free(d);
    return out;
}

static void sn_voicegroup(Pack *p, const char *name);

static void sn_tones(Pack *p, int t)                       /* the tone list at stack index t */
{
    lua_State *L = p->L;
    int n = (int)lua_rawlen(L, t), i;
    for (i = 1; i <= n; i++) {
        int e;
        lua_rawgeti(L, t, i);
        e = lua_gettop(L);
        sb_le(&SN.img, (uint32_t)fint(L, e, "type", 0), 1); sb_le(&SN.img, (uint32_t)fint(L, e, "key", 0), 1);
        sb_le(&SN.img, (uint32_t)fint(L, e, "length", 0), 1); sb_le(&SN.img, (uint32_t)fint(L, e, "pan_sweep", 0), 1);
        lua_getfield(L, e, "sample"); lua_getfield(L, e, "wave"); lua_getfield(L, e, "voices");
        if (lua_isstring(L, -3)) sn_ref('s', lua_tostring(L, -3));
        else if (lua_isstring(L, -2)) sn_ref('w', lua_tostring(L, -2));
        else if (lua_isstring(L, -1)) sn_ref('g', lua_tostring(L, -1));
        else sb_le(&SN.img, (uint32_t)lua_tointeger(L, (lua_getfield(L, e, "value"), -1)), 4);
        lua_settop(L, e);
        lua_getfield(L, e, "keysplit");
        if (lua_isstring(L, -1)) sn_ref('k', lua_tostring(L, -1));
        else if (!lua_isnil(L, (lua_getfield(L, e, "env"), -1))) sb_le(&SN.img, (uint32_t)lua_tointeger(L, -1), 4);
        else {
            sb_le(&SN.img, (uint32_t)fint(L, e, "attack", 0), 1); sb_le(&SN.img, (uint32_t)fint(L, e, "decay", 0), 1);
            sb_le(&SN.img, (uint32_t)fint(L, e, "sustain", 0), 1); sb_le(&SN.img, (uint32_t)fint(L, e, "release", 0), 1);
        }
        lua_settop(L, t);
    }
}

/* voice groups are loaded when something names them; the ones they name follow */
static void sn_voicegroup(Pack *p, const char *name)
{
    lua_State *L = p->L;
    char rel[200];
    int top = lua_gettop(L), t, n, i;
    if (sn_defined(L, 'g', name)) return;
    snprintf(rel, sizeof rel, "sound/voicegroups/%s.lua", name);
    if (load_table(p, rel)) { fprintf(stderr, "pack: %s missing\n", rel); SN.bad++; return; }
    t = lua_gettop(L);
    sn_align();
    sn_define(L, 'g', name, (uint32_t)SN.img.n);
    sn_tones(p, t);
    n = (int)lua_rawlen(L, t);
    for (i = 1; i <= n; i++) {
        char sub[128];
        lua_rawgeti(L, t, i);
        lua_getfield(L, -1, "voices");
        if (lua_isstring(L, -1)) { snprintf(sub, sizeof sub, "%s", lua_tostring(L, -1)); lua_settop(L, t); sn_voicegroup(p, sub); }
        lua_settop(L, t);
    }
    lua_settop(L, top);
}

static int sn_token(const char *tk, uint32_t *v)          /* a one-byte token: 1, or 0 for a label */
{
    static const struct { const char *n; uint8_t c; } cmds[] = {
        {"FINE", 0xB1}, {"GOTO", 0xB2}, {"PATT", 0xB3}, {"PEND", 0xB4}, {"REPT", 0xB5}, {"MEMACC", 0xB9}, {"PRIO", 0xBA},
        {"TEMPO", 0xBB}, {"KEYSH", 0xBC}, {"VOICE", 0xBD}, {"VOL", 0xBE}, {"PAN", 0xBF}, {"BEND", 0xC0}, {"BENDR", 0xC1},
        {"LFOS", 0xC2}, {"LFODL", 0xC3}, {"MOD", 0xC4}, {"MODT", 0xC5}, {"TUNE", 0xC8}, {"XCMD", 0xCD}, {"EOT", 0xCE},
        {"TIE", 0xCF},
    };
    static const uint8_t clk[49] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
        28, 30, 32, 36, 40, 42, 44, 48, 52, 54, 56, 60, 64, 66, 68, 72, 76, 78, 80, 84, 88, 90, 92, 96
    };
    static const char *const kn[12] = {"Cn", "Cs", "Dn", "Ds", "En", "Fn", "Fs", "Gn", "Gs", "An", "As", "Bn"};
    unsigned i;
    char *end;
    long x;
    for (i = 0; i < sizeof cmds / sizeof *cmds; i++) if (!strcmp(tk, cmds[i].n)) { *v = cmds[i].c; return 1; }
    if ((tk[0] == 'W' || tk[0] == 'N') && tk[1] >= '0' && tk[1] <= '9' && tk[2] >= '0' && tk[2] <= '9' && !tk[3]) {
        int len = (tk[1] - '0') * 10 + (tk[2] - '0');
        for (i = tk[0] == 'W' ? 0 : 1; i < 49; i++) if (clk[i] == len) { *v = tk[0] == 'W' ? 0x80 + i : 0xCF + i; return 1; }
    }
    if (tk[0] == 'v' && tk[1] >= '0' && tk[1] <= '9') { *v = (uint32_t)strtol(tk + 1, NULL, 10); return 1; }
    if (!strncmp(tk, "gtp", 3) && tk[3] >= '1' && tk[3] <= '3' && !tk[4]) { *v = (uint32_t)(tk[3] - '0'); return 1; }
    for (i = 0; i < 12; i++)
        if (!strncmp(tk, kn[i], 2)) {
            const char *o = tk + 2;
            int neg = *o == 'M', oct;
            if (neg) o++;
            if (*o < '0' || *o > '9' || o[1]) break;
            oct = (*o - '0') * (neg ? -1 : 1);
            *v = (uint32_t)((oct + 2) * 12 + (int)i);
            return 1;
        }
    x = strtol(tk, &end, 0);
    if (*tk && !*end) { *v = (uint32_t)x & 0xFF; return 1; }
    return 0;
}

static void sn_sequence(Pack *p, const char *src)
{
    const char *s = src;
    char tk[128];
    while (*s) {
        size_t n = 0;
        uint32_t v;
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (!*s) break;
        if (*s == '-' && s[1] == '-') { while (*s && *s != '\n') s++; continue; }   /* comment */
        while (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '\n' && s[n] != '\r' && n < sizeof tk - 1) n++;
        memcpy(tk, s, n); tk[n] = 0; s += n;
        if (tk[0] == '@') sn_define(p->L, 'l', tk + 1, (uint32_t)SN.img.n);
        else if (tk[0] == '#') sb_le(&SN.img, (uint32_t)strtoul(tk + 1, NULL, 0), 4);
        else if (sn_token(tk, &v)) sb_le(&SN.img, v, 1);
        else sn_ref('l', tk);
    }
}

int pack_sound(Pack *p, World *w)
{
    lua_State *L = p->L;
    int n, i, t, top;
    uint32_t st;
    if (p->sound.data) { w->sound = &p->sound; w->sound_table = p->sound_table; return 0; }
    lua_settop(L, 0);
    if (load_table(p, "sound/songs.lua")) return 1;        /* no sound: it stays in the ROM */
    memset(&SN, 0, sizeof SN);
    lua_newtable(L); SN.names = luaL_ref(L, LUA_REGISTRYINDEX);
    sb_le(&SN.img, 0, 4); sb_le(&SN.img, 0, 4);
    t = 1;
    if (!load_table(p, "sound/samples.lua")) {             /* samples: header + signed 8-bit data */
        int e = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, e)) {
            char file[200];
            uint32_t cnt;
            int8_t *pcm;
            int s2 = lua_gettop(L);
            snprintf(file, sizeof file, "sound/");
            fstr(L, s2, "file", file + 6, sizeof file - 6);
            if ((pcm = wav_read(p, file, &cnt))) {
                sn_align();
                sn_define(L, 's', lua_tostring(L, -2), (uint32_t)SN.img.n);
                sb_le(&SN.img, (uint32_t)lua_tointeger(L, (lua_getfield(L, s2, "flags"), -1)), 4); lua_pop(L, 1);
                sb_le(&SN.img, (uint32_t)lua_tointeger(L, (lua_getfield(L, s2, "pitch"), -1)), 4); lua_pop(L, 1);
                sb_le(&SN.img, (uint32_t)lua_tointeger(L, (lua_getfield(L, s2, "loop_start"), -1)), 4); lua_pop(L, 1);
                sb_le(&SN.img, cnt, 4);
                sb_put(&SN.img, pcm, cnt);
                free(pcm);
            } else { fprintf(stderr, "pack: %s missing\n", file); SN.bad++; }
            lua_settop(L, s2 - 1);
        }
        lua_settop(L, e - 1);
    }
    if (!load_table(p, "sound/waves.lua")) {               /* programmable waves: 16 bytes */
        int e = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, e)) {
            const char *h = lua_tostring(L, -1);
            int k;
            sn_define(L, 'w', lua_tostring(L, -2), (uint32_t)SN.img.n);
            for (k = 0; k < 16; k++) { char b[3] = {h && h[k * 2] ? h[k * 2] : '0', h && h[k * 2] ? h[k * 2 + 1] : '0', 0}; sb_le(&SN.img, (uint32_t)strtoul(b, NULL, 16), 1); }
            lua_pop(L, 1);
        }
        lua_settop(L, e - 1);
    }
    if (!load_table(p, "sound/keysplits.lua")) {           /* key split tables: 128 bytes */
        int e = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, e)) {
            int k;
            sn_define(L, 'k', lua_tostring(L, -2), (uint32_t)SN.img.n);
            for (k = 1; k <= 128; k++) { lua_rawgeti(L, -1, k); sb_le(&SN.img, (uint32_t)lua_tointeger(L, -1), 1); lua_pop(L, 1); }
            lua_pop(L, 1);
        }
        lua_settop(L, e - 1);
    }
    n = (int)lua_rawlen(L, t);
    for (i = 1; i <= n; i++) {                             /* songs: header, sequence data; their voice groups */
        char song[128], rel[200], vg[128];
        lua_rawgeti(L, t, i);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
        lua_rawgeti(L, -1, 1);
        snprintf(song, sizeof song, "%s", lua_isstring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 2);
        if (!song[0] || sn_defined(L, 'h', song)) continue;
        snprintf(rel, sizeof rel, "sound/songs/%s.lua", song);
        top = lua_gettop(L);
        if (load_table(p, rel)) { fprintf(stderr, "pack: %s missing\n", rel); SN.bad++; continue; }
        {
            int e = lua_gettop(L), nt, k;
            lua_getfield(L, e, "tracks"); nt = (int)lua_rawlen(L, -1); lua_pop(L, 1);
            sn_align();
            sn_define(L, 'h', song, (uint32_t)SN.img.n);
            sb_le(&SN.img, (uint32_t)nt, 1); sb_le(&SN.img, (uint32_t)fint(L, e, "blocks", 0), 1);
            sb_le(&SN.img, (uint32_t)fint(L, e, "priority", 0), 1); sb_le(&SN.img, (uint32_t)fint(L, e, "reverb", 0), 1);
            vg[0] = 0; fstr(L, e, "voicegroup", vg, sizeof vg);
            if (vg[0]) sn_ref('g', vg); else sb_le(&SN.img, 0, 4);
            lua_getfield(L, e, "tracks");
            for (k = 1; k <= nt; k++) { lua_rawgeti(L, -1, k); if (lua_isstring(L, -1) && *lua_tostring(L, -1)) sn_ref('l', lua_tostring(L, -1)); else sb_le(&SN.img, 0, 4); lua_pop(L, 1); }
            lua_pop(L, 1);
            lua_getfield(L, e, "data");
            if (lua_isstring(L, -1)) sn_sequence(p, lua_tostring(L, -1));
            lua_settop(L, e);
            if (vg[0]) sn_voicegroup(p, vg);
        }
        lua_settop(L, top);
    }
    sn_align();                                             /* the song table */
    st = (uint32_t)SN.img.n;
    for (i = 1; i <= n; i++) {
        lua_rawgeti(L, t, i);
        if (lua_istable(L, -1)) {
            lua_rawgeti(L, -1, 1);
            if (lua_isstring(L, -1)) sn_ref('h', lua_tostring(L, -1)); else sb_le(&SN.img, 0, 4);
            lua_pop(L, 1);
            lua_rawgeti(L, -1, 2); sb_le(&SN.img, (uint32_t)lua_tointeger(L, -1), 2); lua_pop(L, 1);
            lua_rawgeti(L, -1, 3); sb_le(&SN.img, (uint32_t)lua_tointeger(L, -1), 2); lua_pop(L, 1);
        } else sb_le(&SN.img, 0, 4), sb_le(&SN.img, 0, 4);
        lua_pop(L, 1);
    }
    for (i = 0; i < SN.nfx; i++) {                         /* pointers */
        uint32_t v = 0;
        if (SN.fx[i].name) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, SN.names);
            lua_getfield(L, -1, SN.fx[i].name);
            if (lua_isinteger(L, -1)) v = 0x08000000u | (uint32_t)lua_tointeger(L, -1);
            else if (SN.bad++ < 10) fprintf(stderr, "pack: sound: %s is not defined\n", SN.fx[i].name);
            lua_pop(L, 2);
            free(SN.fx[i].name);
        }
        SN.img.d[SN.fx[i].pos] = (uint8_t)v; SN.img.d[SN.fx[i].pos + 1] = (uint8_t)(v >> 8);
        SN.img.d[SN.fx[i].pos + 2] = (uint8_t)(v >> 16); SN.img.d[SN.fx[i].pos + 3] = (uint8_t)(v >> 24);
    }
    free(SN.fx);
    luaL_unref(L, LUA_REGISTRYINDEX, SN.names);
    lua_settop(L, 0);
    p->sound.data = SN.img.d; p->sound.size = SN.img.n; p->sound.profile = w->rom ? w->rom->profile : NULL;
    p->sound_table = st;
    w->sound = &p->sound; w->sound_table = st;
    if (SN.bad) fprintf(stderr, "pack: %d problems in the sound data\n", SN.bad);
    return SN.bad ? -1 : 0;
}

/* a cry by cry id: signed 8-bit samples (malloc'd), sample count, pitch (rate * 1024); species -> cry id */
int pack_cry(Pack *p, unsigned id, int8_t **pcm, uint32_t *n, uint32_t *pitch)
{
    lua_State *L = p->L;
    char file[200];
    int r = -1;
    lua_settop(L, 0);
    if (load_table(p, "sound/cries.lua")) return -1;
    lua_getfield(L, 1, "cries");
    lua_rawgeti(L, -1, (lua_Integer)id + 1);
    if (lua_istable(L, -1)) {
        int e = lua_gettop(L);
        snprintf(file, sizeof file, "sound/");
        fstr(L, e, "file", file + 6, sizeof file - 6);
        *pitch = (uint32_t)fint(L, e, "pitch", 13379 * 1024);
        if ((*pcm = wav_read(p, file, n))) r = 0;
    }
    lua_settop(L, 0);
    return r;
}

int pack_cry_id(Pack *p, unsigned hoenn_index)
{
    lua_State *L = p->L;
    int v = -1;
    lua_settop(L, 0);
    if (load_table(p, "sound/cries.lua")) return -1;
    lua_getfield(L, 1, "species_cry");
    lua_rawgeti(L, -1, (lua_Integer)hoenn_index + 1);
    if (lua_isinteger(L, -1)) v = (int)lua_tointeger(L, -1);
    lua_settop(L, 0);
    return v;
}

typedef struct AssetName AssetName;

/* ---- named assets (gfx/assets.lua) ----------------------------------------------------------------------------
 * Tiles (PNG), maps, palettes, texts, bytes and tables are assembled into one image (World.assets); compressed
 * ones are written as LZ77 again (literal blocks only), so the engine's readers stay as they are. */


static void as_lz_store(SBuf *b, const uint8_t *d, size_t n)   /* LZ77 made of literal blocks */
{
    size_t i;
    sb_le(b, 0x10 | (uint32_t)n << 8, 4);
    for (i = 0; i < n; i += 8) {
        size_t k = n - i < 8 ? n - i : 8;
        sb_le(b, 0, 1);
        sb_put(b, d + i, k);
    }
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; }
static void hex_put(SBuf *b, const char *h)
{
    while (h && h[0] && h[1]) { uint8_t v = (uint8_t)(hexval(h[0]) << 4 | hexval(h[1])); sb_put(b, &v, 1); h += 2; }
}

static int as_cmp(const void *a, const void *b) { return strcmp(((const AssetName *)a)->name, ((const AssetName *)b)->name); }

/* the asset at stack index e, named name: its bytes into out (0 on success) */
static int as_build(Pack *p, int e, const char *name, SBuf *out)
{
    lua_State *L = p->L;
    char kind[16] = "", file[200];
    int lz;
    SBuf raw = {0};
    fstr(L, e, "kind", kind, sizeof kind);
    lua_getfield(L, e, "lz"); lz = lua_toboolean(L, -1); lua_pop(L, 1);
    if (!strcmp(kind, "tiles") || !strcmp(kind, "tiles8")) {
        int bpp8 = kind[5] == '8', nt = fint(L, e, "tiles", 0), t, x, y;
        uint32_t w = 0, h = 0;
        size_t len;
        uint8_t *png, *img;
        snprintf(file, sizeof file, "gfx/");
        fstr(L, e, "file", file + 4, sizeof file - 4);
        if (!(png = read_file(p, file, &len))) { fprintf(stderr, "pack: %s missing\n", file); return -1; }
        img = png_read_indexed_mem(png, len, &w, &h, NULL);
        free(png);
        if (!img || w < 8) { free(img); fprintf(stderr, "pack: %s is not an indexed PNG\n", file); return -1; }
        for (t = 0; t < nt; t++) {
            uint32_t tx = (uint32_t)t % (w / 8), ty = (uint32_t)t / (w / 8);
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x += bpp8 ? 1 : 2) {
                    size_t at = ((size_t)ty * 8 + (size_t)y) * w + tx * 8 + (size_t)x;
                    uint8_t v = (ty * 8 + (uint32_t)y) < h ? (bpp8 ? img[at] : (uint8_t)((img[at] & 15) | (img[at + 1] & 15) << 4)) : 0;
                    sb_put(&raw, &v, 1);
                }
        }
        free(img);
        lua_getfield(L, e, "tail"); hex_put(&raw, lua_tostring(L, -1)); lua_pop(L, 1);
    } else if (!strcmp(kind, "map") || !strcmp(kind, "pal")) {
        int n, i;
        lua_getfield(L, e, "data");
        n = (int)lua_rawlen(L, -1);
        for (i = 1; i <= n; i++) { lua_rawgeti(L, -1, i); sb_le(&raw, (uint32_t)lua_tointeger(L, -1), 2); lua_pop(L, 1); }
        lua_pop(L, 1);
        lua_getfield(L, e, "last"); if (lua_isinteger(L, -1)) sb_le(&raw, (uint32_t)lua_tointeger(L, -1), 1); lua_pop(L, 1);
    } else if (!strcmp(kind, "text")) {
        uint8_t buf[4096];
        int n;
        lua_getfield(L, e, "text");
        n = text_from_utf8(gen3_charmap(), lua_isstring(L, -1) ? lua_tostring(L, -1) : "", buf, (int)sizeof buf);
        lua_pop(L, 1);
        sb_put(&raw, buf, (size_t)n + 1);
    } else if (!strcmp(kind, "bytes")) {
        lua_getfield(L, e, "hex"); hex_put(&raw, lua_tostring(L, -1)); lua_pop(L, 1);
    } else if (!strcmp(kind, "table")) {
        char fields[200] = "", *f[16];
        int nf = 0, r, nr, k;
        fstr(L, e, "fields", fields, sizeof fields);
        for (f[nf] = strtok(fields, " "); f[nf] && nf < 15; f[++nf] = strtok(NULL, " ")) {}
        lua_getfield(L, e, "rows");
        nr = (int)lua_rawlen(L, -1);
        for (r = 1; r <= nr; r++) {
            lua_rawgeti(L, -1, r);
            for (k = 0; k < nf; k++) {
                lua_rawgeti(L, -1, k + 1);
                if (lua_type(L, -1) == LUA_TSTRING) {        /* a pointer: fixed up once everything is placed */
                    if (SN.nfx == SN.capfx) { SN.capfx = SN.capfx ? SN.capfx * 2 : 4096; SN.fx = realloc(SN.fx, (size_t)SN.capfx * sizeof *SN.fx); }
                    SN.fx[SN.nfx].pos = (uint32_t)(out->n + raw.n);
                    SN.fx[SN.nfx].name = malloc(strlen(lua_tostring(L, -1)) + 1);
                    if (SN.fx[SN.nfx].name) strcpy(SN.fx[SN.nfx].name, lua_tostring(L, -1));
                    SN.nfx++;
                    sb_le(&raw, 0, 4);
                } else sb_le(&raw, (uint32_t)lua_tointeger(L, -1), f[k][0] == 'p' || !strcmp(f[k], "u32") ? 4 : !strcmp(f[k], "u16") ? 2 : 1);
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        lz = 0;
    } else { fprintf(stderr, "pack: asset %s: unknown kind \"%s\"\n", name, kind); return -1; }
    if (lz) as_lz_store(out, raw.d, raw.n); else sb_put(out, raw.d, raw.n);
    free(raw.d);
    return 0;
}

int pack_assets(Pack *p, World *w)
{
    lua_State *L = p->L;
    int t, bad = 0, i, pass, n0 = 0;
    size_t cap = 0;
    SBuf img = {0};
    if (p->assets.data) { w->assets = &p->assets; return 0; }
    lua_settop(L, 0);
    if (load_table(p, "gfx/assets.lua")) return 1;          /* none: they stay in the ROM */
    t = lua_gettop(L);
    memset(&SN, 0, sizeof SN);
    sb_le(&img, 0, 4);                                       /* offset 0 means "none" */
    for (pass = 0; pass < 2; pass++) {                      /* assets, then aliases */
        lua_pushnil(L);
        while (lua_next(L, t)) {
            const char *name = lua_tostring(L, -2);
            char kind[16] = "";
            if (lua_istable(L, -1) && name) {
                int e = lua_gettop(L);
                fstr(L, e, "kind", kind, sizeof kind);
                if ((pass == 1) == !strcmp(kind, "alias")) {
                    uint32_t off = 0;
                    if (pass == 0) {
                        while (img.n & 3) sb_le(&img, 0, 1);
                        off = (uint32_t)img.n;
                        if (as_build(p, e, name, &img)) bad++;
                    } else {
                        char of[128] = "";
                        AssetName key, *hit;
                        fstr(L, e, "of", of, sizeof of);
                        key.name = of;
                        hit = bsearch(&key, p->asset_names, (size_t)n0, sizeof key, as_cmp);   /* sorted part */
                        if (hit) off = hit->off; else bad++;
                    }
                    if ((size_t)p->nasset_names == cap) { cap = cap ? cap * 2 : 1024; p->asset_names = realloc(p->asset_names, cap * sizeof *p->asset_names); }
                    p->asset_names[p->nasset_names].name = malloc(strlen(name) + 1);
                    strcpy(p->asset_names[p->nasset_names].name, name);
                    p->asset_names[p->nasset_names].off = off;
                    p->nasset_names++;
                }
            }
            lua_settop(L, t + 1);                            /* keep the key for lua_next */
        }
        qsort(p->asset_names, (size_t)p->nasset_names, sizeof *p->asset_names, as_cmp);
        n0 = p->nasset_names;
    }
    for (i = 0; i < SN.nfx; i++) {                          /* table pointers */
        AssetName key, *hit;
        uint32_t v = 0;
        key.name = SN.fx[i].name;
        hit = key.name ? bsearch(&key, p->asset_names, (size_t)p->nasset_names, sizeof key, as_cmp) : NULL;
        if (hit) v = 0x08000000u | hit->off; else if (bad++ < 10) fprintf(stderr, "pack: asset %s is not defined\n", key.name ? key.name : "?");
        img.d[SN.fx[i].pos] = (uint8_t)v; img.d[SN.fx[i].pos + 1] = (uint8_t)(v >> 8);
        img.d[SN.fx[i].pos + 2] = (uint8_t)(v >> 16); img.d[SN.fx[i].pos + 3] = (uint8_t)(v >> 24);
        free(SN.fx[i].name);
    }
    free(SN.fx); memset(&SN, 0, sizeof SN);
    lua_settop(L, 0);
    p->assets.data = img.d; p->assets.size = img.n; p->assets.profile = w->rom ? w->rom->profile : NULL;
    w->assets = &p->assets;
    if (bad) fprintf(stderr, "pack: %d problems in gfx/assets.lua\n", bad);
    return bad ? -1 : 0;
}

uint32_t pack_asset(const Pack *p, const char *name)
{
    AssetName key, *hit;
    key.name = (char *)name;
    hit = p->nasset_names ? bsearch(&key, p->asset_names, (size_t)p->nasset_names, sizeof key, as_cmp) : NULL;
    return hit ? hit->off : 0;
}
