/* ember-edit: the map editor for game packs.
 *
 *   ember-edit PACK|ROM [map_dir]          (a ROM is converted to its pack first, see tools/toolboot.h)
 *   ember-edit PACK --roundtrip            (check: every map file written back unchanged is identical)
 *
 * Paints metatiles and movement permissions (collision, elevation) into the layouts, places and edits
 * events (objects, warps, signs, triggers) and the map header, and writes them back into the pack:
 * layouts/<LAYOUT>.bin and maps/<MAP>.lua in the converter's format. F5 starts the game at the cursor.
 * Everything is drawn in software into one frame buffer (src/dbgfont.h). */
#include "../src/game.h"
#include "../src/pack.h"
#include "../src/dbgfont.h"
#include "../src/png.h"
#include "../third_party/lua/lua.h"
#include "../third_party/lua/lualib.h"
#include "../third_party/lua/lauxlib.h"
#include "toolboot.h"
#include <SDL2/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const behavior_names[512] = {
#include "../src/behavior_names.inc"
};

/* ---- layout of the window ------------------------------------------------------------------- */
#define LEFT_W  250
#define RIGHT_W 292
#define TOP_H   34
#define BOT_H   24
#define S       2                              /* UI text scale */
#define ROW     20

static const uint32_t C_BG = RGB(30, 32, 38), C_PANEL = RGB(42, 45, 54), C_LINE = RGB(70, 74, 86),
    C_TEXT = RGB(220, 222, 228), C_DIM = RGB(140, 144, 156), C_HOT = RGB(80, 150, 255), C_WARN = RGB(255, 190, 80),
    C_BTN = RGB(58, 62, 74), C_BTN_HOT = RGB(72, 78, 94);

enum { MODE_TILES, MODE_PERM, MODE_EVENTS, MODE_SCRIPT, MODE_FILES, MODE_TSET, MODE_DATA, NMODES };
enum { K_OBJ, K_WARP, K_SIGN, K_TRIG, NKIND };
#define K_CONN NKIND                           /* connections: in the header's list, not on the map */
static const char *const kind_list[NKIND + 1] = { "objects", "warps", "signs", "triggers", "connections" };
static const char *const kind_name[NKIND + 1] = { "Object", "Warp", "Sign", "Trigger", "Connection" };
static const uint32_t kind_col[NKIND + 1] = { RGB(80, 220, 255), RGB(255, 80, 220), RGB(255, 220, 60), RGB(90, 230, 110), RGB(230, 230, 230) };

/* ---- the pack and its maps ---------------------------------------------------------------------- */
typedef struct {
    char name[96], pri[96], sec[96];           /* layouts/<name>.lua: size, border, tilesets */
    int w, h, bw, bh; uint16_t border[16];
    uint16_t *grid;                            /* layouts/<name>.bin; shared by the maps using the layout */
    int dirty, lua_dirty;
} Layout;
typedef struct { char id[96]; int group, num; int loaded, ref, dirty; Map m; Layout *lay; } EdMap;

static World W; static Rom R;
static const char *pack_path;
static lua_State *L;
static EdMap *maps; static int nmaps;
static Layout layouts[600]; static int nlayouts;
static Sprite sprites[256];
static int cur = -1;
static Map *M;

/* ---- view and editing state ------------------------------------------------------------------- */
static uint32_t *fb; static int fbw, fbh;
static Surf scr;
static uint32_t *mapimg; static int mapimg_w, mapimg_h;
static int mode = MODE_TILES, zoom = 2, vx, vy, show_grid;
static int hover_x = -1, hover_y = -1, cursor_x, cursor_y;
static uint16_t stamp[64 * 64]; static int stamp_w = 1, stamp_h = 1, stamp_full;   /* full: with permissions */
static int perm_coll, perm_elev = 3;
static int sel_kind = -1, sel_idx;
static int pal_scroll, list_scroll;
static char filter[64]; static int filter_focus;
static char status[256]; static uint32_t status_col;
static int editing; static char edit_key[64], edit_buf[256];
enum { MODAL_NONE, MODAL_NEWMAP, MODAL_FIND, MODAL_EXPORT, MODAL_IMPORT_TILES, MODAL_IMPORT_PIC, MODAL_ANIM_EXPORT, MODAL_ANIM_IMPORT };
static int modal; static char modal_title[256], modal_buf[160];
static int quit;

/* mouse, for the immediate-mode widgets of one frame */
static int mx, my, clicked, rclicked;

static void say(uint32_t col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt); vsnprintf(status, sizeof status, fmt, ap); va_end(ap);
    status_col = col;
}

/* ---- text files: scripts and data ------------------------------------------------------------------ */
typedef struct {
    char rel[200];
    char **ln; int n, cap;
    int cx, cy, top, left;                     /* cursor (byte in line, line), first shown line and column */
    int dirty;
    char *undo[64]; int nundo; Uint32 last_edit; int last_kind;
    int gen;                                   /* counts changes (the data editor parses again) */
} Doc;
static Doc docs[64]; static int ndocs, curdoc = -1;
static char find_text[128];
static char self_path[1200];
static int files_scroll;
static int docs_check_syntax(void);

static void doc_free_lines(Doc *d)
{
    int i;
    for (i = 0; i < d->n; i++) free(d->ln[i]);
    d->n = 0;
}

static void doc_set_text(Doc *d, const char *t, size_t len)
{
    size_t i, start = 0;
    d->gen++;
    doc_free_lines(d);
    for (i = 0; i <= len; i++)
        if (i == len || t[i] == '\n') {
            size_t l = i - start;
            if (d->n == d->cap) { d->cap = d->cap ? d->cap * 2 : 256; d->ln = realloc(d->ln, (size_t)d->cap * sizeof *d->ln); }
            if (l && t[start + l - 1] == '\r') l--;
            d->ln[d->n] = malloc(l + 1); memcpy(d->ln[d->n], t + start, l); d->ln[d->n][l] = 0;
            d->n++;
            start = i + 1;
        }
}

static char *doc_text(const Doc *d, size_t *len)
{
    size_t n = 0, k;
    int i;
    char *o;
    for (i = 0; i < d->n; i++) n += strlen(d->ln[i]) + 1;
    if (!(o = malloc(n + 1))) return NULL;
    for (i = 0, k = 0; i < d->n; i++) {
        size_t l = strlen(d->ln[i]);
        memcpy(o + k, d->ln[i], l); k += l;
        if (i < d->n - 1) o[k++] = '\n';
    }
    o[k] = 0;
    if (len) *len = k;
    return o;
}


/* ---- Lua: map files and their serialiser ------------------------------------------------------- */
static const char *serializer =
"local function v(x)\n"
"  if type(x) == 'string' then return string.format('%q', x) end\n"
"  if math.type(x) == 'float' and x == math.floor(x) then return string.format('%d', x) end\n"
"  return tostring(x)\n"
"end\n"
"local function fields(e, order, hex)\n"
"  local out, seen = {}, {}\n"
"  for _, k in ipairs(order) do\n"
"    if e[k] ~= nil then seen[k] = true\n"
"      out[#out + 1] = k .. ' = ' .. ((hex and hex[k] and math.type(e[k]) == 'integer') and string.format('0x%08X', e[k]) or v(e[k])) end\n"
"  end\n"
"  local rest = {}\n"
"  for k in pairs(e) do if type(k) == 'string' and not seen[k] then rest[#rest + 1] = k end end\n"
"  table.sort(rest)\n"
"  for _, k in ipairs(rest) do out[#out + 1] = k .. ' = ' .. v(e[k]) end\n"
"  return '{' .. table.concat(out, ', ') .. '}'\n"
"end\n"
"local lists = {\n"
"  {'connections', {'dir', 'offset', 'map'}},\n"
"  {'objects', {'id', 'gfx', 'x', 'y', 'elevation', 'movement', 'range_x', 'range_y', 'trainer_type', 'trainer_range', 'reveal_flag', 'flag', 'script'}},\n"
"  {'warps', {'x', 'y', 'elevation', 'map', 'warp'}},\n"
"  {'triggers', {'x', 'y', 'var', 'value', 'script'}},\n"
"  {'signs', {'x', 'y', 'elevation', 'kind', 'script', 'data'}, {data = true}},\n"
"}\n"
"local head = {\n"
"  {'id', 'group', 'num', 'layout'},\n"
"  {'music', 'music_id', 'mapsec', 'cave', 'weather', 'map_type', 'floor', 'battle_scene'},\n"
"  {'allow_bike', 'allow_escape', 'allow_run', 'show_name'},\n"
"  {'map_scripts'},\n"
"}\n"
"function ember_serialize(t)\n"
"  local o, seen = {'return {'}, {}\n"
"  for _, l in ipairs(lists) do seen[l[1]] = true end\n"
"  for _, line in ipairs(head) do\n"
"    local parts = {}\n"
"    for _, k in ipairs(line) do seen[k] = true; if t[k] ~= nil then parts[#parts + 1] = k .. ' = ' .. v(t[k]) end end\n"
"    if #parts > 0 then o[#o + 1] = '  ' .. table.concat(parts, ', ') .. ',' end\n"
"  end\n"
"  local rest = {}\n"
"  for k in pairs(t) do if type(k) == 'string' and not seen[k] then rest[#rest + 1] = k end end\n"
"  table.sort(rest)\n"
"  for _, k in ipairs(rest) do o[#o + 1] = '  ' .. k .. ' = ' .. v(t[k]) .. ',' end\n"
"  for _, l in ipairs(lists) do\n"
"    if t[l[1]] ~= nil then\n"
"      o[#o + 1] = '  ' .. l[1] .. ' = {'\n"
"      for _, e in ipairs(t[l[1]]) do o[#o + 1] = '    ' .. fields(e, l[2], l[3]) .. ',' end\n"
"      o[#o + 1] = '  },'\n"
"    end\n"
"  end\n"
"  o[#o + 1] = '}'\n"
"  return table.concat(o, '\\n') .. '\\n'\n"
"end\n";

/* runs a map file's text in an empty environment; pushes its table, or returns -1 */
static int lua_table_from(const char *src, size_t len, const char *name)
{
    if (luaL_loadbufferx(L, src, len, name, "t")) { lua_pop(L, 1); return -1; }
    lua_newtable(L);
    lua_setupvalue(L, -2, 1);
    if (lua_pcall(L, 0, 1, 0) || !lua_istable(L, -1)) { lua_pop(L, 1); return -1; }
    return 0;
}

/* serialises the table at the top of the stack (left there); returns a malloc'd string */
static char *serialize_top(size_t *len)
{
    const char *s;
    char *r;
    size_t n;
    lua_getglobal(L, "ember_serialize");
    lua_pushvalue(L, -2);
    if (lua_pcall(L, 1, 1, 0)) { say(C_WARN, "serialise: %s", lua_tostring(L, -1)); lua_pop(L, 1); return NULL; }
    s = lua_tolstring(L, -1, &n);
    if ((r = malloc(n + 1))) { memcpy(r, s, n + 1); if (len) *len = n; }
    lua_pop(L, 1);
    return r;
}

static int t_int(int t, const char *k, int def)
{
    int r = def;
    lua_getfield(L, t, k);
    if (lua_isnumber(L, -1)) r = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    return r;
}

static const char *t_str(int t, const char *k, char *buf, size_t n)
{
    lua_getfield(L, t, k);
    snprintf(buf, n, "%s", lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "");
    lua_pop(L, 1);
    return buf;
}

static void push_map_table(int i) { lua_rawgeti(L, LUA_REGISTRYINDEX, maps[i].ref); }

/* pushes the current map's list of kind k (made if missing) */
static int push_list(int k)
{
    int t;
    push_map_table(cur); t = lua_gettop(L);
    lua_getfield(L, t, kind_list[k]);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setfield(L, t, kind_list[k]); }
    lua_remove(L, t);
    return lua_gettop(L);
}

static int list_len(int k) { int n; push_list(k); n = (int)lua_rawlen(L, -1); lua_pop(L, 1); return n; }

static int ev_pos(int k, int i, int *x, int *y)
{
    int l = push_list(k), ok;
    lua_rawgeti(L, l, i);
    ok = lua_istable(L, -1);
    if (ok) { *x = t_int(l + 1, "x", 0); *y = t_int(l + 1, "y", 0); }
    lua_pop(L, 2);
    return ok;
}

/* ---- layouts ------------------------------------------------------------------------------------ */
static int layout_parse(const char *src, size_t len, Layout *l)
{
    int t, i;
    if (lua_table_from(src, len, "layout")) return -1;
    t = lua_gettop(L);
    l->w = t_int(t, "width", 0); l->h = t_int(t, "height", 0);
    l->bw = t_int(t, "border_width", 2); l->bh = t_int(t, "border_height", 2);
    if (l->bw < 1 || l->bh < 1 || l->bw * l->bh > 16) { l->bw = 2; l->bh = 2; }
    lua_getfield(L, t, "border");
    for (i = 0; i < l->bw * l->bh; i++) {
        lua_rawgeti(L, -1, i + 1);
        l->border[i] = (uint16_t)(lua_isnumber(L, -1) ? lua_tointeger(L, -1) : 0);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    t_str(t, "primary", l->pri, sizeof l->pri); t_str(t, "secondary", l->sec, sizeof l->sec);
    lua_pop(L, 1);
    return 0;
}

/* layouts/<name>.lua in the converter's format */
static char *layout_lua(const Layout *l, size_t *len)
{
    char *o = malloc(1024);
    int n, i;
    if (!o) return NULL;
    n = snprintf(o, 1024, "return {\n  width = %d, height = %d,\n  border_width = %d, border_height = %d, border = {", l->w, l->h, l->bw, l->bh);
    for (i = 0; i < l->bw * l->bh; i++) n += snprintf(o + n, 1024 - (size_t)n, "%s0x%04X", i ? ", " : "", l->border[i]);
    n += snprintf(o + n, 1024 - (size_t)n, "},\n  primary = \"%s\", secondary = \"%s\",\n}\n", l->pri, l->sec);
    *len = (size_t)n;
    return o;
}

static Layout *layout_of(const char *name, Map *m)
{
    int i;
    Layout *l;
    char rel[160];
    uint8_t *src;
    size_t len;
    for (i = 0; i < nlayouts; i++)
        if (!strcmp(layouts[i].name, name)) { free(m->grid); m->grid = layouts[i].grid; return &layouts[i]; }
    if (nlayouts == (int)(sizeof layouts / sizeof *layouts)) return NULL;
    l = &layouts[nlayouts];
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    snprintf(rel, sizeof rel, "layouts/%.96s.lua", name);
    if (!(src = pack_read(W.pack, rel, &len))) return NULL;
    i = layout_parse((const char *)src, len, l);
    free(src);
    if (i) return NULL;
    l->w = m->w; l->h = m->h; l->grid = m->grid;
    nlayouts++;
    return l;
}

/* a new grid for a layout (owned by it), for every loaded map that uses it */
static void layout_set_grid(Layout *l, int w, int h, uint16_t *grid)
{
    int i;
    if (grid != l->grid) free(l->grid);
    l->grid = grid; l->w = w; l->h = h;
    for (i = 0; i < nmaps; i++)
        if (maps[i].loaded && maps[i].lay == l) { maps[i].m.grid = grid; maps[i].m.w = w; maps[i].m.h = h; }
    for (i = 0; i < nmaps; i++)
        if (maps[i].loaded && maps[i].lay == l) {
            int k;
            maps[i].m.bw = l->bw; maps[i].m.bh = l->bh;
            for (k = 0; k < 16; k++) maps[i].m.border[k] = l->border[k];
        }
}

static uint16_t border_at(const Layout *l, int x, int y)
{
    return l->border[(((y % l->bh) + l->bh) % l->bh) * l->bw + (((x % l->bw) + l->bw) % l->bw)];
}

/* new size: the old blocks stay at the top left, new ones are the border's, blocked */
static void layout_resize(Layout *l, int nw, int nh)
{
    uint16_t *g = malloc((size_t)nw * nh * 2);
    int x, y;
    if (!g) return;
    for (y = 0; y < nh; y++)
        for (x = 0; x < nw; x++)
            g[y * nw + x] = x < l->w && y < l->h ? l->grid[y * l->w + x] : (uint16_t)((border_at(l, x, y) & 0x3FF) | 1 << 10);
    layout_set_grid(l, nw, nh, g);
    l->dirty = l->lua_dirty = 1;
}

static void border_resize(Layout *l, int bw, int bh)
{
    uint16_t nb[16];
    int x, y;
    for (y = 0; y < bh; y++) for (x = 0; x < bw; x++) nb[y * bw + x] = border_at(l, x, y);
    memcpy(l->border, nb, sizeof nb);
    l->bw = bw; l->bh = bh; l->lua_dirty = 1;
    layout_set_grid(l, l->w, l->h, l->grid);
}

/* ---- loading maps ------------------------------------------------------------------------------ */

static void ts_after_load(int map);

static int load_map(int i)
{
    EdMap *e = &maps[i];
    char rel[160], lay[96];
    uint8_t *src;
    size_t len;
    if (e->loaded) return 0;
    if (map_load(&W, e->group, e->num, &e->m)) return -1;
    snprintf(rel, sizeof rel, "maps/%s.lua", e->id);
    if (!(src = pack_read(W.pack, rel, &len))) return -1;
    if (lua_table_from((const char *)src, len, rel)) { free(src); return -1; }
    free(src);
    t_str(lua_gettop(L), "layout", lay, sizeof lay);
    e->ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (!(e->lay = layout_of(lay, &e->m))) return -1;
    e->loaded = 1;
    ts_after_load(i);
    return 0;
}

/* ---- drawing metatiles ------------------------------------------------------------------------- */
static void draw_tile8(Surf *s, const Map *m, unsigned entry, int x, int y, int sc)
{
    unsigned tile = entry & 0x3FF, pal = entry >> 12;
    int hf = (entry >> 10) & 1, vf = (entry >> 11) & 1, px, py, i, j;
    const Tileset *ts = tile < (unsigned)m->prim_tiles ? &m->pri : &m->sec;
    const uint8_t *src;
    const uint32_t *pl;
    if (tile >= (unsigned)m->prim_tiles) tile -= (unsigned)m->prim_tiles;
    if (tile >= ts->ntiles || pal >= (unsigned)m->total_pals) return;
    src = ts->pix + (size_t)tile * 64;
    pl = (pal < (unsigned)m->prim_pals ? m->pri.pal : m->sec.pal)[pal];
    for (py = 0; py < 8; py++)
        for (px = 0; px < 8; px++) {
            uint8_t c = src[(vf ? 7 - py : py) * 8 + (hf ? 7 - px : px)];
            if (!c) continue;
            for (j = 0; j < sc; j++) for (i = 0; i < sc; i++) {
                int X = x + px * sc + i, Y = y + py * sc + j;
                if (X >= 0 && Y >= 0 && X < s->w && Y < s->h) s->px[Y * s->stride + X] = pl[c] | 0xFF000000u;
            }
        }
}

static void draw_metatile(Surf *s, const Map *m, unsigned id, int x, int y, int sc)
{
    const uint16_t *mt = map_metatile(m, id);
    int layer, k;
    if (!mt) { dbg_fill(s, x, y, 16 * sc, 16 * sc, RGB(255, 0, 255)); return; }
    dbg_fill(s, x, y, 16 * sc, 16 * sc, m->pri.pal[0][0] | 0xFF000000u);
    for (layer = 0; layer < 2; layer++)
        for (k = 0; k < 4; k++) draw_tile8(s, m, mt[layer * 4 + k], x + (k & 1) * 8 * sc, y + (k >> 1) * 8 * sc, sc);
}

#define MARGIN 8                               /* blocks drawn around the map: connected maps, else the border */
static struct { int dir, off, idx; } nb[8]; static int nnb;

static void render_block(int bx, int by)
{
    Surf s;
    s.px = mapimg; s.w = mapimg_w; s.h = mapimg_h; s.stride = mapimg_w;
    draw_metatile(&s, M, M->grid[by * M->w + bx] & 0x3FF, (bx + MARGIN) * 16, (by + MARGIN) * 16, 1);
}

static int load_map(int i);
static int find_map(const char *id);

/* the connections of the current map, with their maps loaded */
static void find_neighbours(void)
{
    int t, n, i;
    nnb = 0;
    push_map_table(cur); t = lua_gettop(L);
    lua_getfield(L, t, "connections");
    n = lua_istable(L, -1) ? (int)lua_rawlen(L, -1) : 0;
    for (i = 1; i <= n && nnb < 8; i++) {
        char dir[16], id[96];
        int k, d;
        lua_rawgeti(L, t + 1, i);
        t_str(t + 2, "dir", dir, sizeof dir); t_str(t + 2, "map", id, sizeof id);
        nb[nnb].off = t_int(t + 2, "offset", 0);
        lua_pop(L, 1);
        d = !strcmp(dir, "north") ? DIR_NORTH : !strcmp(dir, "south") ? DIR_SOUTH : !strcmp(dir, "west") ? DIR_WEST : !strcmp(dir, "east") ? DIR_EAST : 0;
        if (!d || (k = find_map(id)) < 0 || load_map(k)) continue;
        nb[nnb].dir = d; nb[nnb].idx = k; nnb++;
    }
    lua_pop(L, 2);
}

static void render_outside(int x, int y)
{
    Surf s;
    const Map *src = M;
    unsigned id = border_at(maps[cur].lay, x, y) & 0x3FF;
    int i, px = (x + MARGIN) * 16, py = (y + MARGIN) * 16, j;
    for (i = 0; i < nnb; i++) {
        const Map *n = &maps[nb[i].idx].m;
        int nx = -1, ny = -1;
        if (nb[i].dir == DIR_NORTH && y < 0) { nx = x - nb[i].off; ny = n->h + y; }
        else if (nb[i].dir == DIR_SOUTH && y >= M->h) { nx = x - nb[i].off; ny = y - M->h; }
        else if (nb[i].dir == DIR_WEST && x < 0) { nx = n->w + x; ny = y - nb[i].off; }
        else if (nb[i].dir == DIR_EAST && x >= M->w) { nx = x - M->w; ny = y - nb[i].off; }
        if (nx >= 0 && ny >= 0 && nx < n->w && ny < n->h) { src = n; id = n->grid[ny * n->w + nx] & 0x3FF; break; }
    }
    s.px = mapimg; s.w = mapimg_w; s.h = mapimg_h; s.stride = mapimg_w;
    draw_metatile(&s, src, id, px, py, 1);
    for (j = 0; j < 16; j++)                                  /* dimmed: it is not this map */
        for (i = 0; i < 16; i++) {
            uint32_t *c = &mapimg[(size_t)(py + j) * mapimg_w + px + i];
            *c = 0xFF000000u | ((*c >> 1) & 0x7F7F7F) | (src == M ? 0 : 0x101010);
        }
}

static void render_map(void)
{
    int x, y;
    free(mapimg);
    mapimg_w = (M->w + 2 * MARGIN) * 16; mapimg_h = (M->h + 2 * MARGIN) * 16;
    mapimg = malloc((size_t)mapimg_w * mapimg_h * 4);
    find_neighbours();
    for (y = -MARGIN; y < M->h + MARGIN; y++)
        for (x = -MARGIN; x < M->w + MARGIN; x++) {
            if (x >= 0 && y >= 0 && x < M->w && y < M->h) render_block(x, y);
            else render_outside(x, y);
        }
}

static int vw(void) { return fbw - LEFT_W - RIGHT_W; }
static int vh(void) { return fbh - TOP_H - BOT_H; }

static void center_on(int bx, int by)
{
    vx = LEFT_W + vw() / 2 - (bx * 16 + 8) * zoom;
    vy = TOP_H + vh() / 2 - (by * 16 + 8) * zoom;
}

static int matches(const char *id);
static void open_map_script(void);

static void open_map(int i)
{
    if (i < 0 || i >= nmaps) return;
    if (load_map(i)) { say(C_WARN, "%s does not load", maps[i].id); return; }
    cur = i; M = &maps[i].m;
    sel_kind = -1; editing = 0;
    render_map();
    zoom = M->w * 16 * 2 <= vw() && M->h * 16 * 2 <= vh() ? 2 : 1;
    center_on(M->w / 2, M->h / 2);
    if (M->w * 16 * zoom > vw() || M->h * 16 * zoom > vh()) { vx = LEFT_W + 8; vy = TOP_H + 8; }
    cursor_x = M->w / 2; cursor_y = M->h / 2;
    {                                                          /* keep it visible in the list */
        int k, row = 0, rows = (fbh - BOT_H - TOP_H - 34) / ROW;
        for (k = 0; k < i; k++) if (matches(maps[k].id)) row++;
        if (row < list_scroll || row >= list_scroll + rows) list_scroll = row > rows / 2 ? row - rows / 2 : 0;
    }
    say(C_DIM, "%s", maps[i].id);
    if (mode == MODE_SCRIPT) open_map_script();
}

static int find_map(const char *id)
{
    int i;
    for (i = 0; i < nmaps; i++) if (!strcmp(maps[i].id, id)) return i;
    return -1;
}

/* ---- tilesets ------------------------------------------------------------------------------------ */
/* Every loaded map holds its own copy of its two tilesets; an edit goes into the current map's copy and is
   copied to the other loaded maps (and to maps loaded later) until it is saved. */
typedef struct { char name[96]; int dirty; } EdTs;
static EdTs tsets[256]; static int ntsets;
static unsigned ts_meta = 1; static int ts_slot, ts_color = 1, ts_tab, ts_scroll, ts_stroke;

static EdTs *ts_entry(const char *name)
{
    int i;
    for (i = 0; i < ntsets; i++) if (!strcmp(tsets[i].name, name)) return &tsets[i];
    if (ntsets == 256) return &tsets[255];
    snprintf(tsets[ntsets].name, sizeof tsets[ntsets].name, "%s", name);
    tsets[ntsets].dirty = 0;
    return &tsets[ntsets++];
}

static Tileset *ts_of(int map, const char *name, int *secondary)
{
    Layout *l = maps[map].lay;
    if (!maps[map].loaded || !l) return NULL;
    if (!strcmp(l->pri, name)) { if (secondary) *secondary = 0; return &maps[map].m.pri; }
    if (!strcmp(l->sec, name)) { if (secondary) *secondary = 1; return &maps[map].m.sec; }
    return NULL;
}

static int ts_copy(Tileset *d, const Tileset *s)
{
    uint8_t *px = realloc(d->pix, (size_t)s->ntiles * 64 + 1);
    uint16_t *me = px ? realloc(d->meta, (size_t)s->nmeta * 16 + 1) : NULL;
    uint32_t *at = me ? realloc(d->attr, ((size_t)s->nmeta + 1) * 4) : NULL;
    if (px) d->pix = px;
    if (me) d->meta = me;
    if (!at) return -1;
    d->attr = at;
    memcpy(d->pix, s->pix, (size_t)s->ntiles * 64); d->ntiles = s->ntiles;
    memcpy(d->meta, s->meta, (size_t)s->nmeta * 16); memcpy(d->attr, s->attr, (size_t)s->nmeta * 4); d->nmeta = s->nmeta;
    memcpy(d->pal, s->pal, sizeof d->pal);
    tileset_anim_free(d);                                      /* the animations, deep */
    d->anim_counter = s->anim_counter; d->anim_sync = s->anim_sync; d->anim_applied = 0;
    if (s->nanim && (d->anim = calloc((size_t)s->nanim, sizeof *d->anim))) {
        int i;
        for (i = 0; i < s->nanim; i++) {
            size_t n = (size_t)s->anim[i].nframes * s->anim[i].ntiles * 64;
            d->anim[i] = s->anim[i];
            if ((d->anim[i].frames = malloc(n + 1))) memcpy(d->anim[i].frames, s->anim[i].frames, n);
            else d->anim[i].nframes = 0;
        }
        d->nanim = s->nanim;
    }
    return 0;
}

static void ts_sync(int from, const char *name)
{
    Tileset *src = ts_of(from, name, NULL), *d;
    int i;
    for (i = 0; src && i < nmaps; i++) if (i != from && (d = ts_of(i, name, NULL))) ts_copy(d, src);
}

static void ts_after_load(int map)                     /* a map loaded from the pack gets the unsaved edits */
{
    int k, i;
    for (k = 0; k < ntsets; k++)
        if (tsets[k].dirty && ts_of(map, tsets[k].name, NULL))
            for (i = 0; i < nmaps; i++) if (i != map && ts_of(i, tsets[k].name, NULL)) { ts_copy(ts_of(map, tsets[k].name, NULL), ts_of(i, tsets[k].name, NULL)); break; }
}

static void render_map(void);
static void ts_changed(const char *name) { ts_entry(name)->dirty = 1; ts_sync(cur, name); render_map(); }

/* who owns a metatile, a tile, a palette of the current map: the tileset, its name, the index in it */
static Tileset *meta_owner(unsigned id, const char **name, unsigned *idx)
{
    unsigned pm = (unsigned)M->prim_meta;
    *name = id < pm ? maps[cur].lay->pri : maps[cur].lay->sec;
    *idx = id < pm ? id : id - pm;
    return id < pm ? &M->pri : &M->sec;
}
static Tileset *tile_owner(unsigned tile, const char **name, unsigned *idx)
{
    unsigned pt = (unsigned)M->prim_tiles;
    *name = tile < pt ? maps[cur].lay->pri : maps[cur].lay->sec;
    *idx = tile < pt ? tile : tile - pt;
    return tile < pt ? &M->pri : &M->sec;
}
static Tileset *pal_owner(unsigned p, const char **name)
{
    *name = p < (unsigned)M->prim_pals ? maps[cur].lay->pri : maps[cur].lay->sec;
    return p < (unsigned)M->prim_pals ? &M->pri : &M->sec;
}

/* ---- undo ---------------------------------------------------------------------------------------- */
typedef struct { int map; Layout *lay; uint16_t *grid; int w, h, bw, bh; uint16_t border[16]; char *events; int ts; char tsname[96]; Tileset tsc; } Snap;
static Snap undo[200], redo[200]; static int nundo, nredo;

static void snap_free(Snap *s) { free(s->grid); free(s->events); if (s->ts) tileset_free(&s->tsc); memset(s, 0, sizeof *s); }

static Snap snap_take_ts(int map, const char *name)
{
    Snap s;
    Tileset *t = ts_of(map, name, NULL);
    memset(&s, 0, sizeof s);
    s.map = map; s.ts = 1;
    snprintf(s.tsname, sizeof s.tsname, "%s", name);
    if (t) ts_copy(&s.tsc, t);
    return s;
}

static void push_ts_undo(const char *name)
{
    int i;
    if (cur < 0) return;
    if (nundo == 200) { snap_free(&undo[0]); memmove(undo, undo + 1, sizeof undo - sizeof *undo); nundo--; }
    undo[nundo++] = snap_take_ts(cur, name);
    for (i = 0; i < nredo; i++) snap_free(&redo[i]);
    nredo = 0;
}

static Snap snap_take(int map, int grid)
{
    Snap s;
    memset(&s, 0, sizeof s);
    s.map = map;
    if (grid) {
        s.lay = maps[map].lay;
        s.w = s.lay->w; s.h = s.lay->h; s.bw = s.lay->bw; s.bh = s.lay->bh;
        memcpy(s.border, s.lay->border, sizeof s.border);
        if ((s.grid = malloc((size_t)s.lay->w * s.lay->h * 2))) memcpy(s.grid, s.lay->grid, (size_t)s.lay->w * s.lay->h * 2);
    } else { push_map_table(map); s.events = serialize_top(NULL); lua_pop(L, 1); }
    return s;
}

static void push_undo(int grid)
{
    int i;
    if (cur < 0) return;
    if (nundo == 200) { snap_free(&undo[0]); memmove(undo, undo + 1, sizeof undo - sizeof *undo); nundo--; }
    undo[nundo++] = snap_take(cur, grid);
    for (i = 0; i < nredo; i++) snap_free(&redo[i]);
    nredo = 0;
}

static void snap_restore(Snap *s)
{
    if (s->map != cur) open_map(s->map);
    if (s->ts) {
        Tileset *t = ts_of(s->map, s->tsname, NULL);
        if (t && s->tsc.meta) { ts_copy(t, &s->tsc); ts_changed(s->tsname); }
        if (ts_meta >= (unsigned)M->total_meta || !map_metatile(M, ts_meta)) ts_meta = 0;
    } else if (s->grid) {
        int resized = s->w != s->lay->w || s->h != s->lay->h || s->bw != s->lay->bw || s->bh != s->lay->bh ||
                      memcmp(s->border, s->lay->border, sizeof s->border);
        s->lay->bw = s->bw; s->lay->bh = s->bh; memcpy(s->lay->border, s->border, sizeof s->border);
        layout_set_grid(s->lay, s->w, s->h, s->grid);
        s->grid = NULL;                                        /* the layout owns it now */
        s->lay->dirty = 1;
        if (resized) s->lay->lua_dirty = 1;
        if (maps[s->map].lay == s->lay) render_map();
    } else if (s->events && !lua_table_from(s->events, strlen(s->events), "undo")) {
        luaL_unref(L, LUA_REGISTRYINDEX, maps[s->map].ref);
        maps[s->map].ref = luaL_ref(L, LUA_REGISTRYINDEX);
        maps[s->map].dirty = 1;
        sel_kind = -1;
    }
}

static void undo_step(Snap *from, int *nfrom, Snap *to, int *nto)
{
    Snap s;
    if (!*nfrom) return;
    s = from[--*nfrom];
    if (*nto == 200) { snap_free(&to[0]); memmove(to, to + 1, sizeof undo - sizeof *undo); (*nto)--; }
    to[(*nto)++] = s.ts ? snap_take_ts(s.map, s.tsname) : snap_take(s.map, s.lay != NULL);
    snap_restore(&s);
    snap_free(&s);
}

/* ---- saving and play-testing ------------------------------------------------------------------- */
static int save_all(void)
{
    const char *names[1200]; const uint8_t *data[1200]; size_t lens[1200];
    char *paths[1200];
    int n = 0, i, k, rc;
    const char *err = "";
    for (i = 0; i < nlayouts && n < 1200; i++)
        if (layouts[i].dirty) {
            Layout *l = &layouts[i];
            uint8_t *b = malloc((size_t)l->w * l->h * 2);
            if (!b) continue;
            for (k = 0; k < l->w * l->h; k++) { b[k * 2] = (uint8_t)l->grid[k]; b[k * 2 + 1] = (uint8_t)(l->grid[k] >> 8); }
            paths[n] = malloc(200); snprintf(paths[n], 200, "layouts/%.96s.bin", l->name);
            names[n] = paths[n]; data[n] = b; lens[n] = (size_t)l->w * l->h * 2; n++;
        }
    for (i = 0; i < nlayouts && n < 1200; i++)
        if (layouts[i].lua_dirty) {
            paths[n] = malloc(200); snprintf(paths[n], 200, "layouts/%.96s.lua", layouts[i].name);
            names[n] = paths[n];
            if (!(data[n] = (uint8_t *)layout_lua(&layouts[i], &lens[n]))) { free(paths[n]); continue; }
            n++;
        }
    for (i = 0; i < nmaps && n < 1200; i++)
        if (maps[i].loaded && maps[i].dirty) {
            char *t;
            push_map_table(i); t = serialize_top(&lens[n]); lua_pop(L, 1);
            if (!t) continue;
            paths[n] = malloc(200); snprintf(paths[n], 200, "maps/%.96s.lua", maps[i].id);
            names[n] = paths[n]; data[n] = (uint8_t *)t; n++;
        }
    for (i = 0; i < ntsets && n < 1196; i++)
        if (tsets[i].dirty) {
            static const char *const ext[4] = { "png", "meta", "attr", "lua" };
            uint8_t *out[4]; size_t ol[4];
            int sec = 0, m;
            Tileset *t = NULL;
            for (m = 0; m < nmaps && !t; m++) t = ts_of(m, tsets[i].name, &sec);
            if (!t || tileset_encode(t, sec, out, ol)) { say(C_WARN, "cannot write tileset %s", tsets[i].name); continue; }
            for (k = 0; k < 4; k++) {
                if (!out[k]) continue;
                paths[n] = malloc(200); snprintf(paths[n], 200, "tilesets/%.96s.%s", tsets[i].name, ext[k]);
                names[n] = paths[n]; data[n] = out[k]; lens[n] = ol[k]; n++;
            }
            for (k = 0; k < t->nanim && n < 1196; k++) {          /* the animations' frames */
                if (!(data[n] = tileanim_encode(t, k, sec, &lens[n]))) continue;
                paths[n] = malloc(240); snprintf(paths[n], 240, "tilesets/%.96s.anim.%.31s.png", tsets[i].name, t->anim[k].name);
                names[n] = paths[n]; n++;
            }
        }
    if (docs_check_syntax()) { for (i = 0; i < n; i++) { free(paths[i]); free((void *)data[i]); } return -1; }
    for (i = 0; i < ndocs && n < 1200; i++)
        if (docs[i].dirty) {
            paths[n] = malloc(220); snprintf(paths[n], 220, "%.200s", docs[i].rel);
            names[n] = paths[n];
            if (!(data[n] = (uint8_t *)doc_text(&docs[i], &lens[n]))) { free(paths[n]); continue; }
            n++;
        }
    if (!n) { say(C_DIM, "nothing to save"); return 0; }
    rc = pack_write(W.pack, n, names, data, lens, &err);
    for (i = 0; i < n; i++) { free(paths[i]); free((void *)data[i]); }
    if (rc) { say(C_WARN, "save failed: %s", err); return -1; }
    for (i = 0; i < nlayouts; i++) layouts[i].dirty = layouts[i].lua_dirty = 0;
    for (i = 0; i < nmaps; i++) maps[i].dirty = 0;
    for (i = 0; i < ndocs; i++) docs[i].dirty = 0;
    for (i = 0; i < ntsets; i++) tsets[i].dirty = 0;
    say(RGB(120, 230, 120), "saved %d file%s", n, n == 1 ? "" : "s");
    return 0;
}

static int any_dirty(void)
{
    int i;
    for (i = 0; i < nlayouts; i++) if (layouts[i].dirty || layouts[i].lua_dirty) return 1;
    for (i = 0; i < nmaps; i++) if (maps[i].dirty) return 1;
    for (i = 0; i < ndocs; i++) if (docs[i].dirty) return 1;
    for (i = 0; i < ntsets; i++) if (tsets[i].dirty) return 1;
    return 0;
}

/* text with line inserted before its last '}' (the end of a returned table) */
static char *insert_before_brace(const char *rel, const char *line, size_t *len)
{
    size_t n, ll = strlen(line);
    char *src = (char *)pack_read(W.pack, rel, &n), *o, *end;
    if (!src) return NULL;
    src = realloc(src, n + 1); src[n] = 0;
    if (!(end = strrchr(src, '}')) || !(o = malloc(n + ll + 1))) { free(src); return NULL; }
    memcpy(o, src, (size_t)(end - src));
    memcpy(o + (end - src), line, ll);
    memcpy(o + (end - src) + ll, end, n - (size_t)(end - src));
    *len = n + ll;
    free(src);
    return o;
}

static void open_map(int i);

/* "MAP_ID W H": a new map like the current one (header, tilesets, border), empty, in its map group */
static int create_map(const char *spec)
{
    char id[96], lname[120], rel[6][200], line[3][200], *text[6];
    const char *names[6]; const uint8_t *data[6]; size_t lens[6];
    const char *err = "";
    int w = 0, h = 0, g, num = -1, i, k, t, nt, rc;
    Layout nl, *cl;
    uint16_t *grid;
    if (sscanf(spec, "%95s %d %d", id, &w, &h) != 3 || strncmp(id, "MAP_", 4) || w < 1 || h < 1 || w > 255 || h > 255) {
        say(C_WARN, "new map: MAP_NAME WIDTH HEIGHT"); return -1;
    }
    for (i = 0; id[i]; i++) if (!isupper((unsigned char)id[i]) && !isdigit((unsigned char)id[i]) && id[i] != '_') { say(C_WARN, "map names: A-Z, 0-9 and _"); return -1; }
    if (find_map(id) >= 0) { say(C_WARN, "%s exists", id); return -1; }
    if (any_dirty() && save_all()) return -1;
    g = maps[cur].group;
    for (i = 0; i < nmaps; i++) if (maps[i].group == g && maps[i].num > num) num = maps[i].num;
    if (++num > 255) { say(C_WARN, "map group %d is full", g); return -1; }
    snprintf(lname, sizeof lname, "%s_Layout", id + 4);
    snprintf(rel[0], sizeof rel[0], "layouts/%s.lua", lname);
    { uint8_t *x = pack_read(W.pack, rel[0], &lens[0]); if (x) { free(x); say(C_WARN, "layout %s exists", lname); return -1; } }
    cl = maps[cur].lay;
    nl = *cl;
    snprintf(nl.name, sizeof nl.name, "%.90s", lname);
    nl.w = w; nl.h = h;
    if (!(grid = malloc((size_t)w * h * 2))) return -1;
    for (k = 0; k < w * h; k++) grid[k] = (uint16_t)((stamp[0] & 0x3FF) | 3 << 12);   /* the stamp's metatile, walkable */
    /* files: layout .lua/.bin, map .lua, scripts, the indexes */
    text[0] = layout_lua(&nl, &lens[0]);
    snprintf(rel[1], sizeof rel[1], "layouts/%s.bin", lname);
    text[1] = malloc((size_t)w * h * 2); lens[1] = (size_t)w * h * 2;
    for (k = 0; text[1] && k < w * h; k++) { text[1][k * 2] = (char)(grid[k] & 0xFF); text[1][k * 2 + 1] = (char)(grid[k] >> 8); }
    free(grid);
    push_map_table(cur); t = lua_gettop(L);
    lua_newtable(L); nt = t + 1;
    lua_pushnil(L);
    while (lua_next(L, t)) {                                   /* the header's plain values */
        if (lua_type(L, -2) == LUA_TSTRING && !lua_istable(L, -1)) { lua_pushvalue(L, -2); lua_insert(L, -2); lua_rawset(L, nt); }
        else lua_pop(L, 1);
    }
    lua_pushstring(L, id); lua_setfield(L, nt, "id");
    lua_pushinteger(L, g); lua_setfield(L, nt, "group");
    lua_pushinteger(L, num); lua_setfield(L, nt, "num");
    lua_pushstring(L, lname); lua_setfield(L, nt, "layout");
    lua_pushnil(L); lua_setfield(L, nt, "map_scripts");
    for (k = 0; k <= NKIND; k++) { lua_newtable(L); lua_setfield(L, nt, kind_list[k]); }
    text[2] = serialize_top(&lens[2]);
    lua_pop(L, 2);
    snprintf(rel[2], sizeof rel[2], "maps/%s.lua", id);
    snprintf(rel[3], sizeof rel[3], "maps/index.lua");
    snprintf(line[0], sizeof line[0], "  {group = %d, num = %d, id = \"%s\"},\n", g, num, id);
    text[3] = insert_before_brace(rel[3], line[0], &lens[3]);
    snprintf(rel[4], sizeof rel[4], "scripts/index.lua");
    snprintf(line[1], sizeof line[1], "  \"maps/%s.lua\",\n", id);
    text[4] = insert_before_brace(rel[4], line[1], &lens[4]);
    snprintf(rel[5], sizeof rel[5], "scripts/constants.lua");
    snprintf(line[2], sizeof line[2], "  %s = 0x%X,\n", id, g << 8 | num);
    text[5] = insert_before_brace(rel[5], line[2], &lens[5]);
    for (k = 0; k < 6; k++) { names[k] = rel[k]; data[k] = (const uint8_t *)text[k]; }
    rc = 0;
    for (k = 0; k < 6; k++) if (!text[k]) rc = -1;
    if (!rc) {
        static char script_rel[200], script_text[] = "-- event scripts (ember-edit)\n";
        const char *n2[7]; const uint8_t *d2[7]; size_t l2[7];
        for (k = 0; k < 6; k++) { n2[k] = names[k]; d2[k] = data[k]; l2[k] = lens[k]; }
        snprintf(script_rel, sizeof script_rel, "scripts/maps/%s.lua", id);
        n2[6] = script_rel; d2[6] = (const uint8_t *)script_text; l2[6] = strlen(script_text);
        rc = pack_write(W.pack, 7, n2, d2, l2, &err);
    }
    for (k = 0; k < 6; k++) free(text[k]);
    if (rc || pack_reload_maps(W.pack)) { say(C_WARN, "new map failed: %s", err); return -1; }
    /* into the list, in name order */
    for (k = 0; k < nmaps && strcmp(maps[k].id, id) < 0; k++) ;
    memmove(&maps[k + 1], &maps[k], (size_t)(nmaps - k) * sizeof *maps);
    memset(&maps[k], 0, sizeof maps[k]);
    snprintf(maps[k].id, sizeof maps[k].id, "%s", id);
    maps[k].group = g; maps[k].num = num;
    nmaps++;
    if (cur >= k) cur++;
    M = &maps[cur].m;
    for (i = 0; i < nundo; i++) if (undo[i].map >= k) undo[i].map++;
    for (i = 0; i < nredo; i++) if (redo[i].map >= k) redo[i].map++;
    open_map(k);
    say(RGB(120, 230, 120), "%s made (%dx%d, map %d.%d)", id, w, h, g, num);
    return 0;
}

static void play_here(void)
{
    char cmd[3000], *base = SDL_GetBasePath();
    if (cur < 0 || save_all()) return;
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "start \"\" \"%sember.exe\" \"%s\" --map %d %d --pos %d %d --save \"%s.test.esav\"",
             base ? base : "", pack_path, maps[cur].group, maps[cur].num, cursor_x, cursor_y, pack_path);
#else
    snprintf(cmd, sizeof cmd, "\"%sember\" \"%s\" --map %d %d --pos %d %d --save \"%s.test.esav\" &",
             base ? base : "./", pack_path, maps[cur].group, maps[cur].num, cursor_x, cursor_y, pack_path);
#endif
    SDL_free(base);
    if (system(cmd)) say(C_WARN, "could not start the game"); else say(C_DIM, "game started at %d,%d", cursor_x, cursor_y);
}

/* ---- editing the map -------------------------------------------------------------------------- */
static void set_block(int x, int y, uint16_t v)
{
    uint16_t *g;
    if (x < 0 || y < 0 || x >= M->w || y >= M->h) return;
    g = &M->grid[y * M->w + x];
    if (*g == v) return;
    *g = v;
    maps[cur].lay->dirty = 1;
    render_block(x, y);
}

static void paint_stamp(int x, int y)
{
    int i, j;
    for (j = 0; j < stamp_h; j++)
        for (i = 0; i < stamp_w; i++) {
            int X = x + i, Y = y + j;
            uint16_t v = stamp[j * stamp_w + i];
            if (X < 0 || Y < 0 || X >= M->w || Y >= M->h) continue;
            set_block(X, Y, stamp_full ? v : (uint16_t)((M->grid[Y * M->w + X] & 0xFC00) | (v & 0x3FF)));
        }
}

static void paint_perm(int x, int y)
{
    if (x < 0 || y < 0 || x >= M->w || y >= M->h) return;
    set_block(x, y, (uint16_t)((M->grid[y * M->w + x] & 0x3FF) | perm_coll << 10 | perm_elev << 12));
}

static void flood_fill(int x, int y, unsigned id)
{
    static int stack[512 * 512];
    int n = 0;
    unsigned from;
    if (x < 0 || y < 0 || x >= M->w || y >= M->h) return;
    from = M->grid[y * M->w + x] & 0x3FF;
    if (from == id) return;
    stack[n++] = y * M->w + x;
    while (n) {
        int p = stack[--n], px = p % M->w, py = p / M->w;
        if ((M->grid[p] & 0x3FF) != from) continue;
        set_block(px, py, (uint16_t)((M->grid[p] & 0xFC00) | id));
        if (px > 0) stack[n++] = p - 1;
        if (px < M->w - 1) stack[n++] = p + 1;
        if (py > 0) stack[n++] = p - M->w;
        if (py < M->h - 1) stack[n++] = p + M->w;
    }
}

static int event_at(int x, int y, int *kind, int *idx)
{
    static const int order[NKIND] = { K_OBJ, K_SIGN, K_WARP, K_TRIG };
    int o, i, ex, ey;
    for (o = 0; o < NKIND; o++) {
        int k = order[o], n = list_len(k);
        for (i = n; i >= 1; i--)
            if (ev_pos(k, i, &ex, &ey) && ex == x && ey == y) { *kind = k; *idx = i; return 1; }
    }
    return 0;
}

static void ev_move(int k, int i, int x, int y)
{
    int l = push_list(k);
    lua_rawgeti(L, l, i);
    if (lua_istable(L, -1)) {
        lua_pushinteger(L, x); lua_setfield(L, -2, "x");
        lua_pushinteger(L, y); lua_setfield(L, -2, "y");
        maps[cur].dirty = 1;
    }
    lua_pop(L, 2);
}

static void ev_add(int k)
{
    int l, n, i, maxid = 0;
    char id[96];
    push_undo(0);
    l = push_list(k);
    n = (int)lua_rawlen(L, l);
    if (k == K_OBJ) for (i = 1; i <= n; i++) { lua_rawgeti(L, l, i); if (lua_istable(L, -1) && t_int(lua_gettop(L), "id", 0) > maxid) maxid = t_int(lua_gettop(L), "id", 0); lua_pop(L, 1); }
    lua_newtable(L);
#define SETI(key, v) (lua_pushinteger(L, (v)), lua_setfield(L, -2, key))
    if (k == K_CONN) { lua_pushstring(L, "north"); lua_setfield(L, -2, "dir"); SETI("offset", 0); lua_pushstring(L, maps[cur].id); lua_setfield(L, -2, "map"); }
    if (k == K_OBJ) SETI("id", maxid + 1);
    if (k == K_OBJ) SETI("gfx", 0);
    if (k != K_CONN) { SETI("x", cursor_x); SETI("y", cursor_y); }
    if (k != K_TRIG && k != K_CONN) SETI("elevation", k == K_OBJ ? 3 : 0);
    if (k == K_OBJ) { SETI("movement", 8); SETI("range_x", 0); SETI("range_y", 0); SETI("trainer_type", 0); SETI("trainer_range", 0); SETI("reveal_flag", 0); SETI("flag", 0); }
    if (k == K_WARP) { lua_pushstring(L, maps[cur].id); lua_setfield(L, -2, "map"); SETI("warp", 0); }
    if (k == K_SIGN) SETI("kind", 0);
    if (k == K_TRIG) { SETI("var", 0); SETI("value", 0); }
#undef SETI
    lua_rawseti(L, l, n + 1);
    lua_pop(L, 1);
    maps[cur].dirty = 1;
    sel_kind = k; sel_idx = n + 1;
    (void)id;
    if (k == K_CONN) say(C_DIM, "new connection: set its direction, map and offset");
    else say(C_DIM, "new %s at %d,%d", kind_name[k], cursor_x, cursor_y);
}

static void ev_delete(void)
{
    int l;
    if (sel_kind < 0) return;
    push_undo(0);
    l = push_list(sel_kind);
    lua_getglobal(L, "table"); lua_getfield(L, -1, "remove"); lua_remove(L, -2);
    lua_pushvalue(L, l); lua_pushinteger(L, sel_idx);
    lua_pcall(L, 2, 0, 0);
    lua_pop(L, 1);
    maps[cur].dirty = 1;
    say(C_DIM, "%s %d deleted", kind_name[sel_kind], sel_idx);
    if (sel_kind == K_CONN) { sel_kind = -1; render_map(); }
    sel_kind = -1;
}

static const char *opposite(const char *d)
{
    return !strcmp(d, "north") ? "south" : !strcmp(d, "south") ? "north" : !strcmp(d, "west") ? "east" :
           !strcmp(d, "east") ? "west" : !strcmp(d, "dive") ? "emerge" : !strcmp(d, "emerge") ? "dive" : d;
}

/* the selected connection's way back, in the connected map: added, or corrected */
static void mirror_connection(void)
{
    char dir[16], id[96];
    int l, off, t, n, i, k, found = 0;
    if (sel_kind != K_CONN) return;
    l = push_list(K_CONN);
    lua_rawgeti(L, l, sel_idx);
    t_str(l + 1, "dir", dir, sizeof dir); t_str(l + 1, "map", id, sizeof id); off = t_int(l + 1, "offset", 0);
    lua_pop(L, 2);
    if ((k = find_map(id)) < 0 || k == cur || load_map(k)) { say(C_WARN, "no other map %s", id); return; }
    push_map_table(k); t = lua_gettop(L);
    lua_getfield(L, t, "connections");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); lua_newtable(L); lua_pushvalue(L, -1); lua_setfield(L, t, "connections"); }
    n = (int)lua_rawlen(L, t + 1);
    for (i = 1; i <= n && !found; i++) {
        char m2[96];
        lua_rawgeti(L, t + 1, i);
        t_str(t + 2, "map", m2, sizeof m2);
        if (!strcmp(m2, maps[cur].id)) found = i;
        lua_pop(L, 1);
    }
    if (found) lua_rawgeti(L, t + 1, found);
    else { lua_newtable(L); lua_pushvalue(L, -1); lua_rawseti(L, t + 1, n + 1); }
    lua_pushstring(L, opposite(dir)); lua_setfield(L, -2, "dir");
    lua_pushinteger(L, -off); lua_setfield(L, -2, "offset");
    lua_pushstring(L, maps[cur].id); lua_setfield(L, -2, "map");
    lua_pop(L, 3);
    maps[k].dirty = 1;
    say(C_DIM, "%s: %s connection back %s", id, found ? "corrected the" : "added a", opposite(dir));
}

static void follow_connection(void)
{
    char id[96];
    int l, k;
    l = push_list(K_CONN);
    lua_rawgeti(L, l, sel_idx);
    t_str(l + 1, "map", id, sizeof id);
    lua_pop(L, 2);
    if ((k = find_map(id)) >= 0) open_map(k); else say(C_WARN, "no map %s", id);
}

/* opens the target of the selected warp and selects the warp it arrives at */
static void follow_warp(void)
{
    char target[96];
    int l, w, t, x, y;
    if (sel_kind != K_WARP) return;
    l = push_list(K_WARP);
    lua_rawgeti(L, l, sel_idx);
    t_str(lua_gettop(L), "map", target, sizeof target);
    w = t_int(lua_gettop(L), "warp", 0);
    lua_pop(L, 2);
    if ((t = find_map(target)) < 0) { say(C_WARN, "no map %s", target); return; }
    open_map(t);
    if (cur == t && ev_pos(K_WARP, w + 1, &x, &y)) { sel_kind = K_WARP; sel_idx = w + 1; center_on(x, y); cursor_x = x; cursor_y = y; mode = MODE_EVENTS; }
}

/* ---- widgets ---------------------------------------------------------------------------------------- */
static int inside(int x, int y, int w, int h) { return mx >= x && my >= y && mx < x + w && my < y + h; }

static int button(int x, int y, int w, int h, const char *label, int on)
{
    int hot = inside(x, y, w, h);
    dbg_fill(&scr, x, y, w, h, on ? C_HOT : hot ? C_BTN_HOT : C_BTN);
    dbg_text(&scr, x + (w - dbg_text_w(label, S)) / 2, y + (h - 7 * S) / 2, S, on ? RGB(255, 255, 255) : C_TEXT, label);
    if (hot && clicked) { clicked = 0; return 1; }
    return 0;
}

static void text_clip(int x, int y, int maxw, uint32_t col, const char *t)
{
    char buf[256];
    int n = maxw / (DBG_CW * S);
    snprintf(buf, sizeof buf, "%.255s", t);
    if ((int)strlen(buf) > n && n > 2) { buf[n - 2] = '.'; buf[n - 1] = '.'; buf[n] = 0; }
    dbg_text(&scr, x, y, S, col, buf);
}

static void text_clip_tail(int x, int y, int maxw, uint32_t col, const char *t)      /* "..the end" */
{
    char buf[256];
    int n = maxw / (DBG_CW * S), l = (int)strlen(t);
    if (l <= n || n < 3) { text_clip(x, y, maxw, col, t); return; }
    snprintf(buf, sizeof buf, "..%.250s", t + l - (n - 2));
    dbg_text(&scr, x, y, S, col, buf);
}

/* ---- panels ---------------------------------------------------------------------------------------- */
static int matches(const char *id)
{
    const char *f = filter;
    size_t n = strlen(f), i;
    if (!n) return 1;
    for (; *id; id++) {
        for (i = 0; i < n && id[i] && toupper((unsigned char)id[i]) == toupper((unsigned char)f[i]); i++) ;
        if (i == n) return 1;
    }
    return 0;
}

static void draw_map_list(void)
{
    int y = TOP_H + 34, i, row = 0, first = list_scroll;
    dbg_fill(&scr, 0, TOP_H, LEFT_W, fbh - TOP_H - BOT_H, C_PANEL);
    dbg_fill(&scr, 8, TOP_H + 6, LEFT_W - 76, 22, filter_focus ? RGB(20, 22, 28) : C_BTN);
    if (filter[0] || filter_focus) dbg_textf(&scr, 14, TOP_H + 10, S, C_TEXT, "%s%s", filter, filter_focus ? "_" : "");
    else dbg_text(&scr, 14, TOP_H + 10, S, C_DIM, "filter");
    if (clicked && inside(8, TOP_H + 6, LEFT_W - 76, 22)) { filter_focus = 1; clicked = 0; SDL_StartTextInput(); }
    if (cur >= 0 && button(LEFT_W - 64, TOP_H + 6, 56, 22, "+New", 0)) {
        modal = MODAL_NEWMAP; modal_buf[0] = 0;
        snprintf(modal_title, sizeof modal_title, "new map (like %s): MAP_NAME WIDTH HEIGHT", maps[cur].id);
        SDL_StartTextInput();
    }
    for (i = 0; i < nmaps; i++) {
        if (!matches(maps[i].id)) continue;
        if (row++ < first) continue;
        if (y + ROW > fbh - BOT_H) break;
        if (i == cur) dbg_fill(&scr, 0, y, LEFT_W, ROW, C_HOT);
        else if (inside(0, y, LEFT_W, ROW)) dbg_fill(&scr, 0, y, LEFT_W, ROW, C_BTN_HOT);
        text_clip(10, y + 3, LEFT_W - 20, maps[i].dirty || (maps[i].loaded && maps[i].lay->dirty) ? C_WARN : C_TEXT,
                  maps[i].id + (strncmp(maps[i].id, "MAP_", 4) ? 0 : 4));
        if (clicked && inside(0, y, LEFT_W, ROW)) { clicked = 0; filter_focus = 0; open_map(i); }
        y += ROW;
    }
}

/* metatile palette: primary metatiles, then the secondary ones from a new row; 8 per row at 32 px */
#define PAL_X (fbw - RIGHT_W + 14)
#define PAL_Y (TOP_H + 30)
static int pal_rows_pri(void) { return ((int)M->pri.nmeta + 7) / 8; }
static int pal_id(int col, int row)
{
    int pr = pal_rows_pri();
    if (row < pr) { int id = row * 8 + col; return id < (int)M->pri.nmeta ? id : -1; }
    row -= pr + 1;
    if (row < 0) return -1;
    return row * 8 + col < (int)M->sec.nmeta ? M->prim_meta + row * 8 + col : -1;
}
static int pal_anchor_c = -1, pal_anchor_r;
static int pal_bottom(void) { return fbh - BOT_H - (cur >= 0 ? maps[cur].lay->bh * 32 + 40 : 0); }

static void draw_tiles_panel(void)
{
    int rows = pal_rows_pri() + 1 + ((int)M->sec.nmeta + 7) / 8, r, c, top = PAL_Y - pal_scroll;
    Surf clip = scr;
    dbg_text(&scr, fbw - RIGHT_W + 14, TOP_H + 8, S, C_DIM, "metatiles (Shift: fill)");
    clip.h = pal_bottom();
    for (r = 0; r < rows; r++) {
        int y = top + r * 32;
        if (y + 32 < PAL_Y || y > pal_bottom()) continue;
        for (c = 0; c < 8; c++) {
            int id = pal_id(c, r);
            if (id < 0) continue;
            if (y >= PAL_Y - 31) {
                Surf s = clip;
                draw_metatile(&s, M, (unsigned)id, PAL_X + c * 32, y, 2);
            }
        }
    }
    dbg_fill(&scr, fbw - RIGHT_W, TOP_H + 24, RIGHT_W, PAL_Y - TOP_H - 24, C_PANEL);
    if (!stamp_full) {                                        /* the stamp's frame, when it came from here */
        for (r = 0; r < rows; r++)
            for (c = 0; c < 8; c++)
                if (pal_id(c, r) == (stamp[0] & 0x3FF)) {
                    int y = top + r * 32;
                    if (y >= PAL_Y) { dbg_frame(&scr, PAL_X + c * 32 - 1, y - 1, stamp_w * 32 + 2, stamp_h * 32 + 2, RGB(255, 255, 255)); }
                }
    }
    if (inside(fbw - RIGHT_W, PAL_Y, RIGHT_W, pal_bottom() - PAL_Y)) {
        int col = (mx - PAL_X) / 32, row = (my - top) / 32, id;
        if (mx >= PAL_X && col < 8 && (id = pal_id(col, row)) >= 0) {
            dbg_frame(&scr, PAL_X + col * 32, top + row * 32, 32, 32, C_HOT);
            dbg_fill(&scr, fbw - RIGHT_W, pal_bottom() - 22, RIGHT_W, 22, C_PANEL);
            dbg_textf(&scr, fbw - RIGHT_W + 14, pal_bottom() - 18, S, C_TEXT, "metatile 0x%03X", id);
            if (clicked) { pal_anchor_c = col; pal_anchor_r = row; clicked = 0; }
        }
    }
    {                                                          /* the border: left click paints, right click picks */
        Layout *l = maps[cur].lay;
        int y0 = pal_bottom(), x, y;
        dbg_fill(&scr, fbw - RIGHT_W, y0, RIGHT_W, fbh - BOT_H - y0, C_PANEL);
        dbg_fill(&scr, fbw - RIGHT_W, y0, RIGHT_W, 1, C_LINE);
        dbg_text(&scr, fbw - RIGHT_W + 14, y0 + 8, S, C_DIM, "border");
        for (y = 0; y < l->bh; y++)
            for (x = 0; x < l->bw; x++) {
                int cx = PAL_X + 96 + x * 32, cy = y0 + 30 + y * 32;
                draw_metatile(&scr, M, l->border[y * l->bw + x] & 0x3FF, cx, cy, 2);
                if (inside(cx, cy, 32, 32)) {
                    dbg_frame(&scr, cx, cy, 32, 32, C_HOT);
                    if (clicked) {
                        clicked = 0; push_undo(1);
                        l->border[y * l->bw + x] = stamp[0] & 0x3FF;
                        l->lua_dirty = 1;
                        layout_set_grid(l, l->w, l->h, l->grid);
                        render_map();
                    } else if (rclicked) { rclicked = 0; stamp[0] = l->border[y * l->bw + x] & 0x3FF; stamp_w = stamp_h = 1; stamp_full = 0; }
                }
            }
    }
}

static void palette_drag(int release)
{
    int top = PAL_Y - pal_scroll, col = (mx - PAL_X) / 32, row = (my - top) / 32, c0, c1, r0, r1, c, r, n = 0;
    if (pal_anchor_c < 0) return;
    if (col < 0) col = 0;
    if (col > 7) col = 7;
    c0 = col < pal_anchor_c ? col : pal_anchor_c; c1 = col < pal_anchor_c ? pal_anchor_c : col;
    r0 = row < pal_anchor_r ? row : pal_anchor_r; r1 = row < pal_anchor_r ? pal_anchor_r : row;
    if ((r1 - r0 + 1) * (c1 - c0 + 1) > 64 * 64) return;
    for (r = r0; r <= r1; r++) for (c = c0; c <= c1; c++) { int id = pal_id(c, r); stamp[n++] = (uint16_t)(id < 0 ? 0 : id); }
    stamp_w = c1 - c0 + 1; stamp_h = r1 - r0 + 1; stamp_full = 0;
    if (release) pal_anchor_c = -1;
}

static uint32_t elev_col(int e)
{
    static const uint32_t c[16] = {
        RGB(200, 200, 200), RGB(60, 120, 255), RGB(60, 200, 255), RGB(80, 220, 120), RGB(180, 230, 60), RGB(240, 210, 50),
        RGB(250, 150, 40), RGB(240, 80, 60), RGB(220, 60, 160), RGB(160, 80, 230), RGB(100, 100, 240), RGB(60, 180, 180),
        RGB(120, 160, 80), RGB(170, 120, 80), RGB(140, 140, 140), RGB(250, 250, 250) };
    return c[e & 15];
}

static void draw_perm_panel(void)
{
    int r, c, x0 = fbw - RIGHT_W + 14, y0 = TOP_H + 34;
    dbg_text(&scr, x0, TOP_H + 8, S, C_DIM, "collision / elevation");
    for (r = 0; r < 4; r++) {
        dbg_text(&scr, x0, y0 + r * 40 - 2 + (r >= 2 ? 16 : 0) - 14 + 14 * (r % 2 == 0), 1, C_DIM, r == 0 ? "passable" : r == 2 ? "blocked" : "");
        for (c = 0; c < 8; c++) {
            int coll = r >= 2, elev = (r % 2) * 8 + c, x = x0 + c * 32, y = y0 + 10 + r * 40 + (r >= 2 ? 16 : 0);
            char t[4];
            dbg_fill(&scr, x, y, 30, 30, elev_col(elev));
            if (coll) { int k; for (k = 0; k < 30; k++) { dbg_fill(&scr, x + k, y + k, 2, 1, RGB(200, 30, 30)); dbg_fill(&scr, x + 29 - k, y + k, 1, 1, RGB(200, 30, 30)); } }
            snprintf(t, sizeof t, "%X", elev);
            dbg_text_shadow(&scr, x + 9, y + 8, S, RGB(255, 255, 255), t);
            if (coll == perm_coll && elev == perm_elev) dbg_frame(&scr, x - 2, y - 2, 34, 34, RGB(255, 255, 255));
            if (clicked && inside(x, y, 30, 30)) { perm_coll = coll; perm_elev = elev; clicked = 0; }
        }
    }
    {
        int y = y0 + 4 * 40 + 40;
        dbg_text(&scr, x0, y, 1, C_DIM, "elevation 0: ground any level, 3: normal,");
        dbg_text(&scr, x0, y + 10, 1, C_DIM, "1: water/surf, 4+: bridges and ledges up,");
        dbg_text(&scr, x0, y + 20, 1, C_DIM, "15: bridge over both. right click: pick.");
    }
}

static const char *const order_obj[] = { "id", "gfx", "x", "y", "elevation", "movement", "range_x", "range_y", "trainer_type", "trainer_range", "reveal_flag", "flag", "script", NULL };
static const char *const order_warp[] = { "x", "y", "elevation", "map", "warp", NULL };
static const char *const order_sign[] = { "x", "y", "elevation", "kind", "script", "data", NULL };
static const char *const order_trig[] = { "x", "y", "var", "value", "script", NULL };
static const char *const order_head[] = { "id", "group", "num", "layout", "music", "music_id", "mapsec", "cave", "weather", "map_type", "floor",
                                          "battle_scene", "allow_bike", "allow_escape", "allow_run", "show_name", "map_scripts", NULL };
static const char *const order_conn[] = { "dir", "map", "offset", NULL };
static const char *const *const kind_order[NKIND + 1] = { order_obj, order_warp, order_sign, order_trig, order_conn };

/* pushes the table whose fields the panel shows: the selected event, or the map header */
static int push_props(void)
{
    if (sel_kind < 0) { push_map_table(cur); return lua_gettop(L); }
    { int l = push_list(sel_kind); lua_rawgeti(L, l, sel_idx); lua_remove(L, l); }
    if (!lua_istable(L, -1)) { lua_pop(L, 1); sel_kind = -1; push_map_table(cur); }
    return lua_gettop(L);
}

static void value_text(int idx, char *buf, size_t n)
{
    switch (lua_type(L, idx)) {
    case LUA_TNIL: snprintf(buf, n, "-"); break;
    case LUA_TBOOLEAN: snprintf(buf, n, "%s", lua_toboolean(L, idx) ? "true" : "false"); break;
    case LUA_TNUMBER: snprintf(buf, n, "%lld", (long long)lua_tointeger(L, idx)); break;
    case LUA_TSTRING: snprintf(buf, n, "%s", lua_tostring(L, idx)); break;
    default: snprintf(buf, n, "{...}"); break;
    }
}

static int ts_edit_commit(void);
static void ts_field(int x, int y, int w, const char *key, const char *val);
static int d_edit_commit(void);

static void commit_edit(void)
{
    int t, ty;
    char *end;
    long long v;
    editing = 0;
    SDL_StopTextInput();
    if (ts_edit_commit()) return;
    if (d_edit_commit()) return;
    if (!strncmp(edit_key, "L:", 2)) {                         /* the layout: size and border size */
        Layout *l = maps[cur].lay;
        v = strtoll(edit_buf, &end, 0);
        if (*end || v < 1 || v > (edit_key[2] == 'b' ? 4 : 255)) { say(C_WARN, "%s: 1-%d", edit_key + 2, edit_key[2] == 'b' ? 4 : 255); return; }
        push_undo(1);
        if (!strcmp(edit_key, "L:width")) layout_resize(l, (int)v, l->h);
        else if (!strcmp(edit_key, "L:height")) layout_resize(l, l->w, (int)v);
        else if (!strcmp(edit_key, "L:border_width") && v * l->bh <= 16) border_resize(l, (int)v, l->bh);
        else if (!strcmp(edit_key, "L:border_height") && v * l->bw <= 16) border_resize(l, l->bw, (int)v);
        else { say(C_WARN, "the border has at most 16 blocks"); return; }
        if (cursor_x >= M->w) cursor_x = M->w - 1;
        if (cursor_y >= M->h) cursor_y = M->h - 1;
        render_map();
        return;
    }
    if (sel_kind == K_CONN && !strcmp(edit_key, "dir") && strcmp(edit_buf, "north") && strcmp(edit_buf, "south") &&
        strcmp(edit_buf, "west") && strcmp(edit_buf, "east") && strcmp(edit_buf, "dive") && strcmp(edit_buf, "emerge")) {
        say(C_WARN, "dir: north, south, west, east, dive or emerge"); return;
    }
    if ((!strcmp(edit_key, "map")) && find_map(edit_buf) < 0) { say(C_WARN, "no map %s", edit_buf); return; }
    push_undo(0);
    t = push_props();
    lua_getfield(L, t, edit_key); ty = lua_type(L, -1); lua_pop(L, 1);
    if (!edit_buf[0] && (ty == LUA_TSTRING || ty == LUA_TNIL)) lua_pushnil(L);
    else if (ty == LUA_TBOOLEAN) lua_pushboolean(L, !strcmp(edit_buf, "true") || !strcmp(edit_buf, "1"));
    else if (ty == LUA_TNUMBER) {
        v = strtoll(edit_buf, &end, 0);
        if (*end) { lua_pop(L, 1); nundo--; say(C_WARN, "%s: not a number", edit_key); return; }
        lua_pushinteger(L, v);
    } else lua_pushstring(L, edit_buf);
    lua_setfield(L, t, edit_key);
    lua_pop(L, 1);
    maps[cur].dirty = 1;
    if (sel_kind == K_CONN) render_map();
}

/* a row of the panel: key, value (editable unless ro); edit_key is key */
static int prop_row(int y, const char *key, const char *label, const char *val, int ro)
{
    int x0 = fbw - RIGHT_W + 10;
    if (y + ROW > fbh - BOT_H) return y;
    if (!ro && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, ROW, C_BTN_HOT);
    dbg_text(&scr, x0, y + 3, 1, C_DIM, label);
    if (editing && !strcmp(edit_key, key)) {
        dbg_fill(&scr, x0 + 96, y, RIGHT_W - 106, ROW, RGB(20, 22, 28));
        dbg_textf(&scr, x0 + 100, y + 3, S, C_TEXT, "%s_", edit_buf);
    } else text_clip(x0 + 100, y + 3, RIGHT_W - 112, ro ? C_DIM : C_TEXT, val);
    if (!ro && clicked && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) {
        clicked = 0; editing = 1;
        snprintf(edit_key, sizeof edit_key, "%s", key);
        snprintf(edit_buf, sizeof edit_buf, "%s", strcmp(val, "-") ? val : "");
        SDL_StartTextInput();
    }
    return y + ROW;
}

/* ---- the data editor: forms over the pack's data files (data/NAME.lua) ------------------------------ */
static Doc *doc_open(const char *rel);
static void doc_mark(Doc *d, int kind);
static void doc_undo(Doc *d);
static int check_pack(void);
/* The file is parsed into nodes with their places in the text; an edit replaces the text of one value (or
   adds/removes a list element), so the rest of the file, its layout and comments stay as they are. */
typedef struct { int s, e, ks, ke, parent, first, last, next, n; char kind; } DNode;   /* kind: T table, S string, N other */
static DNode *dn; static int ndn, dncap, droot = -1;
static char *dtext; static size_t dlen; static int dgen = -1, ddoc = -1, drec, dscroll, drec_scroll, dedit_gen;
static int dcomp_x, dcomp_y, dcomp_w, dcomp_h;          /* the suggestion list of the field being edited */
static int dchanged;                                    /* the file changed while drawing: the rest of the frame is skipped */

static int dn_add(char kind, int s, int parent)
{
    DNode *d;
    if (ndn == dncap) { dncap = dncap ? dncap * 2 : 4096; dn = realloc(dn, (size_t)dncap * sizeof *dn); }
    d = &dn[ndn];
    memset(d, 0, sizeof *d);
    d->kind = kind; d->s = s; d->e = s; d->ks = d->ke = -1; d->parent = parent; d->first = d->last = d->next = -1;
    if (parent >= 0) {
        DNode *p = &dn[parent];
        if (p->last >= 0) dn[p->last].next = ndn; else p->first = ndn;
        p->last = ndn; p->n++;
    }
    return ndn++;
}

static void dskip(size_t *i)
{
    for (;;) {
        while (*i < dlen && isspace((unsigned char)dtext[*i])) (*i)++;
        if (*i + 1 < dlen && dtext[*i] == '-' && dtext[*i + 1] == '-') {
            if (*i + 3 < dlen && dtext[*i + 2] == '[' && dtext[*i + 3] == '[') {
                const char *e = strstr(dtext + *i, "]]");
                *i = e ? (size_t)(e - dtext) + 2 : dlen;
            } else while (*i < dlen && dtext[*i] != '\n') (*i)++;
        } else return;
    }
}

static int dvalue(size_t *i, int parent, int depth)
{
    int nd;
    dskip(i);
    if (*i >= dlen || depth > 40) return -1;
    if (dtext[*i] == '{') {
        nd = dn_add('T', (int)*i, parent);
        (*i)++;
        for (;;) {
            size_t k, ks = 0, ke = 0;
            int c;
            dskip(i);
            if (*i >= dlen) return -1;
            if (dtext[*i] == '}') { (*i)++; break; }
            k = *i;
            if (isalpha((unsigned char)dtext[k]) || dtext[k] == '_') {   /* name = value ? */
                while (k < dlen && (isalnum((unsigned char)dtext[k]) || dtext[k] == '_')) k++;
                ke = k; ks = *i;
                dskip(&k);
                if (k < dlen && dtext[k] == '=' && dtext[k + 1] != '=') { *i = k + 1; } else ks = ke = 0;
            } else if (dtext[k] == '[') {                      /* [key] = value */
                ks = k + 1;
                while (k < dlen && dtext[k] != ']') k++;
                ke = k; k++;
                dskip(&k);
                if (k < dlen && dtext[k] == '=') *i = k + 1; else return -1;
            }
            c = dvalue(i, nd, depth + 1);
            if (c < 0) return -1;
            if (ke > ks) { dn[c].ks = (int)ks; dn[c].ke = (int)ke; }
            dskip(i);
            if (*i < dlen && (dtext[*i] == ',' || dtext[*i] == ';')) (*i)++;
        }
        dn[nd].e = (int)*i;
        return nd;
    }
    if (dtext[*i] == '"' || dtext[*i] == '\'') {
        char q = dtext[*i];
        nd = dn_add('S', (int)*i, parent);
        for ((*i)++; *i < dlen && dtext[*i] != q; (*i)++) if (dtext[*i] == '\\') (*i)++;
        if (*i >= dlen) return -1;
        dn[nd].e = (int)++*i;
        return nd;
    }
    nd = dn_add('N', (int)*i, parent);
    while (*i < dlen && !isspace((unsigned char)dtext[*i]) && !strchr(",;}]", dtext[*i])) (*i)++;
    dn[nd].e = (int)*i;
    return dn[nd].e > dn[nd].s ? nd : -1;
}

static void dsync(void)                                 /* parse the file again after it changed */
{
    Doc *d;
    size_t i = 0;
    if (ddoc < 0) return;
    d = &docs[ddoc];
    if (d->gen == dgen && dtext) return;
    free(dtext);
    dtext = doc_text(d, &dlen);
    dgen = d->gen; ndn = 0; droot = -1;
    if (!dtext) return;
    for (;;) {                                             /* "return" at the top */
        dskip(&i);
        if (i + 6 <= dlen && !strncmp(dtext + i, "return", 6)) { i += 6; break; }
        while (i < dlen && dtext[i] != '\n') i++;
        if (i >= dlen) return;
    }
    droot = dvalue(&i, -1, 0);
    if (droot < 0 || dn[droot].kind != 'T') { droot = -1; ndn = 0; }
}

static int dchild(int nd, int k) { int c = dn[nd].first; while (c >= 0 && k-- > 0) c = dn[c].next; return c; }

static int dfield_named(int nd, const char *key)
{
    int c;
    size_t l = strlen(key);
    if (dn[nd].kind != 'T') return -1;
    for (c = dn[nd].first; c >= 0; c = dn[c].next)
        if (dn[c].ks >= 0 && (size_t)(dn[c].ke - dn[c].ks) == l && !strncmp(dtext + dn[c].ks, key, l)) return c;
    return -1;
}

static void dscalar(int nd, char *buf, size_t n)       /* a value as edited: strings without their quotes */
{
    int s = dn[nd].s, e = dn[nd].e;
    if (dn[nd].kind == 'S') { s++; e--; }
    snprintf(buf, n, "%.*s", e - s > (int)n - 1 ? (int)n - 1 : e - s, dtext + s);
}

static void drec_label(int k, int nd, char *buf, size_t n)
{
    static const char *const keys[] = { "id", "map", "species", "category", "name" };
    char a[120] = "", b[120] = "";
    int i, c;
    if (dn[nd].ks >= 0) { snprintf(buf, n, "%.*s", dn[nd].ke - dn[nd].ks, dtext + dn[nd].ks); return; }
    if (dn[nd].kind != 'T') { dscalar(nd, a, sizeof a); snprintf(buf, n, "%d %s", k, a); return; }
    for (i = 0; i < 5 && !a[0]; i++) if ((c = dfield_named(nd, keys[i])) >= 0 && dn[c].kind != 'T') dscalar(c, a, sizeof a);
    if ((c = dfield_named(nd, "name")) >= 0 && dfield_named(nd, "id") >= 0) dscalar(c, b, sizeof b);
    snprintf(buf, n, "%d %s%s%s", k, a, b[0] ? " " : "", b);
}

/* known values of a constant family (MOVE_, SPECIES_, TRAINER_PIC_, MAP_ ...): every string in the data files */
static char **dknown; static int ndknown;
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void dknown_load(void)
{
    int i, n = pack_file_count(W.pack);
    if (dknown) return;
    for (i = 0; i < n; i++) {
        const char *f = pack_file_name(W.pack, i);
        uint8_t *t;
        size_t len, k;
        if (!f || strncmp(f, "data/", 5) || !strstr(f, ".lua") || !(t = pack_read(W.pack, f, &len))) continue;
        for (k = 0; k + 2 < len; k++)
            if (t[k] == '"' && isupper(t[k + 1])) {
                size_t e = k + 1;
                while (e < len && (isupper(t[e]) || isdigit(t[e]) || t[e] == '_')) e++;
                if (e < len && t[e] == '"' && memchr(t + k + 1, '_', e - k - 1)) {
                    if (!(ndknown & 1023)) dknown = realloc(dknown, ((size_t)ndknown + 1024) * sizeof *dknown);
                    dknown[ndknown] = malloc(e - k);
                    memcpy(dknown[ndknown], t + k + 1, e - k - 1); dknown[ndknown][e - k - 1] = 0;
                    ndknown++;
                }
                k = e;
            }
        free(t);
    }
    for (i = 0; i < nmaps; i++) {
        if (!(ndknown & 1023)) dknown = realloc(dknown, ((size_t)ndknown + 1024) * sizeof *dknown);
        dknown[ndknown] = malloc(strlen(maps[i].id) + 1); strcpy(dknown[ndknown++], maps[i].id);
    }
    qsort(dknown, (size_t)ndknown, sizeof *dknown, cmp_str);
    for (i = n = 0; i < ndknown; i++) {                    /* unique */
        if (n && !strcmp(dknown[n - 1], dknown[i])) { free(dknown[i]); continue; }
        dknown[n++] = dknown[i];
    }
    ndknown = n;
}

static int dknown_count(const char *prefix)
{
    int i, c = 0;
    size_t l = strlen(prefix);
    for (i = 0; i < ndknown; i++) if (!strncmp(dknown[i], prefix, l)) c++;
    return c;
}

/* the family of a constant: its longest "X_Y_" prefix with 30 or more known values, else "X_" */
static int dfamily(const char *v, char *fam, size_t n)
{
    size_t i, best = 0, first = 0;
    for (i = 0; v[i]; i++) if (!isupper((unsigned char)v[i]) && !isdigit((unsigned char)v[i]) && v[i] != '_') return 0;
    dknown_load();
    for (i = 1; v[i]; i++)
        if (v[i] == '_') {
            char p[96];
            if (i + 1 >= sizeof p) break;
            memcpy(p, v, i + 1); p[i + 1] = 0;
            if (!first) first = i + 1;
            if (dknown_count(p) >= 30) best = i + 1;
        }
    if (!best) best = first;
    if (!best || best >= n) return 0;
    memcpy(fam, v, best); fam[best] = 0;
    return dknown_count(fam) > 1;
}

static int dknown_has(const char *v)
{
    int lo = 0, hi = ndknown - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strcmp(dknown[m], v);
        if (!c) return 1;
        if (c < 0) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

/* replaces text [s, e) of the file by t; one undo step */
static void dreplace(int s, int e, const char *t)
{
    Doc *d = &docs[ddoc];
    size_t tl = strlen(t), n = dlen - (size_t)(e - s) + tl;
    char *o = malloc(n + 1);
    if (!o) return;
    memcpy(o, dtext, (size_t)s); memcpy(o + s, t, tl); memcpy(o + s + tl, dtext + e, dlen - (size_t)e); o[n] = 0;
    doc_mark(d, 0);
    doc_set_text(d, o, n);
    free(o);
    if (d->cy >= d->n) d->cy = d->n - 1;
    if (d->cx > (int)strlen(d->ln[d->cy])) d->cx = 0;
    d->dirty = 1;
    dsync();
    dchanged = 1;
}

static int d_edit_commit(void)
{
    char t[300], fam[96];
    int nd;
    if (strncmp(edit_key, "D:", 2)) return 0;
    nd = atoi(edit_key + 2);
    if (ddoc < 0 || dedit_gen != dgen || nd < 0 || nd >= ndn) return 1;
    if (dn[nd].kind == 'S') {
        char old[200];
        const char *p;
        dscalar(nd, old, sizeof old);
        for (p = edit_buf; *p; p++) if (*p == '"' && (p == edit_buf || p[-1] != '\\')) { say(C_WARN, "no \" in a text (write \\\")"); return 1; }
        if (dfamily(old, fam, sizeof fam) && strcmp(old, edit_buf) && !dknown_has(edit_buf)) { say(C_WARN, "%s is not a known %s... value", edit_buf, fam); return 1; }
        snprintf(t, sizeof t, "\"%s\"", edit_buf);
    } else {
        char *end;
        const char *v = edit_buf;
        while (*v == ' ') v++;
        if (!strcmp(v, "true") || !strcmp(v, "false")) snprintf(t, sizeof t, "%s", v);
        else {
            char old[64];
            dscalar(nd, old, sizeof old);
            strtoll(v, &end, 0);
            if (!*v || *end) { say(C_WARN, "%s: a number (or true/false)", v); return 1; }
            if ((!strcmp(old, "true") || !strcmp(old, "false"))) { say(C_WARN, "true or false"); return 1; }
            snprintf(t, sizeof t, "%s", v);
        }
    }
    if ((int)strlen(t) == dn[nd].e - dn[nd].s && !strncmp(t, dtext + dn[nd].s, strlen(t))) return 1;
    dreplace(dn[nd].s, dn[nd].e, t);
    return 1;
}

/* a list element: a copy of the last one after it; removing one with its separator */
static void dadd(int list)
{
    int last = dn[list].last, prev = -1, c;
    char *ins, sep[64];
    size_t sl, cl;
    if (last < 0) return;
    for (c = dn[list].first; c >= 0 && dn[c].next >= 0; c = dn[c].next) prev = c;
    if (prev >= 0 && dn[last].s - dn[prev].e < (int)sizeof sep) snprintf(sep, sizeof sep, "%.*s", dn[last].s - dn[prev].e, dtext + dn[prev].e);
    else snprintf(sep, sizeof sep, ", ");
    sl = strlen(sep); cl = (size_t)(dn[last].e - dn[last].s);
    if (!(ins = malloc(sl + cl + 1))) return;
    memcpy(ins, sep, sl); memcpy(ins + sl, dtext + dn[last].s, cl); ins[sl + cl] = 0;
    dreplace(dn[last].e, dn[last].e, ins);
    free(ins);
}

static int dstart(int nd)                               /* where an entry starts: its key, or [ of [key] */
{
    if (dn[nd].ks < 0) return dn[nd].s;
    return dn[nd].ks > 0 && dtext[dn[nd].ks - 1] == '[' ? dn[nd].ks - 1 : dn[nd].ks;
}

static void dremove(int nd)
{
    int p = dn[nd].parent, prev = -1, c;
    for (c = dn[p].first; c >= 0 && c != nd; c = dn[c].next) prev = c;
    if (dn[nd].next >= 0) dreplace(dstart(nd), dstart(dn[nd].next), "");
    else if (prev >= 0) dreplace(dn[prev].e, dn[nd].e, "");
    else { int e = dn[nd].e; if (dtext[e] == ',') e++; dreplace(dstart(nd), e, ""); }
}

/* whether a list has different lengths in the records (learnsets, parties): only those get + and x.
   The list's path from its record (keys; list positions match any position) is followed in every record. */
static int dpath_len(int nd, int *path, int max)       /* key node of each step from the record, -1 = position */
{
    int n = 0, k = nd;
    while (k >= 0 && dn[k].parent >= 0 && dn[k].parent != droot && n < max) k = dn[k].parent, n++;
    if (k < 0 || dn[k].parent != droot) return -1;
    for (k = nd, n--; n >= 0; k = dn[k].parent, n--) path[n] = dn[k].ks >= 0 ? k : -1;
    return 0;
}

static int dcollect(int nd, const int *path, int np, int want, int *first)   /* 1 when a length differs */
{
    int c;
    if (!np) {
        if (dn[nd].kind != 'T') return 0;
        if (*first < 0) { *first = dn[nd].n; return 0; }
        return dn[nd].n != *first;
    }
    if (dn[nd].kind != 'T') return 0;
    if (path[0] >= 0) {
        char key[100];
        snprintf(key, sizeof key, "%.*s", dn[path[0]].ke - dn[path[0]].ks, dtext + dn[path[0]].ks);
        c = dfield_named(nd, key);
        return c >= 0 && dcollect(c, path + 1, np - 1, want, first);
    }
    for (c = dn[nd].first; c >= 0; c = dn[c].next) if (dn[c].ks < 0 && dcollect(c, path + 1, np - 1, want, first)) return 1;
    return 0;
}

static int dvisible(int y) { return y >= TOP_H + 4 && y + 22 <= fbh - BOT_H; }

/* the tables at the same place in every record (a party member's peers are all party members) */
static int dpeer_walk(int nd, const int *path, int np, int *out, int n, int max)
{
    int c;
    if (n >= max || dn[nd].kind != 'T') return n;
    if (!np) { out[n++] = nd; return n; }
    if (path[0] >= 0) {
        char key[100];
        snprintf(key, sizeof key, "%.*s", dn[path[0]].ke - dn[path[0]].ks, dtext + dn[path[0]].ks);
        c = dfield_named(nd, key);
        return c >= 0 ? dpeer_walk(c, path + 1, np - 1, out, n, max) : n;
    }
    for (c = dn[nd].first; c >= 0; c = dn[c].next) if (dn[c].ks < 0) n = dpeer_walk(c, path + 1, np - 1, out, n, max);
    return n;
}

static int dpeers(int nd, int *out, int max)
{
    int path[16], np = 0, k = nd, r, n = 0;
    for (; k >= 0 && dn[k].parent >= 0 && dn[k].parent != droot; k = dn[k].parent) np++;
    if (dn[nd].kind != 'T' || np > 15 || dpath_len(nd, path, 16)) return 0;
    for (r = dn[droot].first; r >= 0; r = dn[r].next) n = dpeer_walk(r, path, np, out, n, max);
    return n;
}

static int dpeer[8192];

/* keys that other tables at this place have and this one lacks: up to max, each with a table that has it */
static int dmissing(int nd, int *key_nodes, int max)
{
    int n = dpeers(nd, dpeer, 8192), i, c, k, m = 0;
    for (i = 0; i < n && m < max; i++)
        for (c = dn[dpeer[i]].first; c >= 0 && m < max; c = dn[c].next) {
            char key[100];
            if (dn[c].ks < 0) continue;
            snprintf(key, sizeof key, "%.*s", dn[c].ke - dn[c].ks, dtext + dn[c].ks);
            if (dfield_named(nd, key) >= 0) continue;
            for (k = 0; k < m; k++) if (dn[key_nodes[k]].ke - dn[key_nodes[k]].ks == (int)strlen(key) && !strncmp(dtext + dn[key_nodes[k]].ks, key, strlen(key))) break;
            if (k == m) key_nodes[m++] = c;
        }
    return m;
}

/* a keyed entry that other tables at this place do without (one odd record, like TRAINER_NONE, is not enough) */
static int doptional(int nd)
{
    int p = dn[nd].parent, n, i, lack = 0;
    char key[100];
    if (p < 0 || dn[nd].ks < 0) return 0;
    snprintf(key, sizeof key, "%.*s", dn[nd].ke - dn[nd].ks, dtext + dn[nd].ks);
    n = dpeers(p, dpeer, 8192);
    for (i = 0; i < n && lack < 2; i++) if (dfield_named(dpeer[i], key) < 0) lack++;
    return lack >= 2;
}

/* adds the entry src (key = value, copied from another record) at the end of table nd */
static void dadd_key(int nd, int src)
{
    char *ins, sep[64];
    int last = dn[nd].last, prev = -1, c, ks = dstart(src);
    size_t sl, cl;
    if (last >= 0) {
        for (c = dn[nd].first; c >= 0 && dn[c].next >= 0; c = dn[c].next) prev = c;
        if (prev >= 0 && dstart(last) - dn[prev].e < (int)sizeof sep) snprintf(sep, sizeof sep, "%.*s", dstart(last) - dn[prev].e, dtext + dn[prev].e);
        else snprintf(sep, sizeof sep, ", ");
    } else snprintf(sep, sizeof sep, " ");
    sl = strlen(sep); cl = (size_t)(dn[src].e - ks);
    if (!(ins = malloc(sl + cl + 2))) return;
    memcpy(ins, sep, sl); memcpy(ins + sl, dtext + ks, cl); ins[sl + cl] = 0;
    if (last < 0) strcat(ins, " ");
    dreplace(last >= 0 ? dn[last].e : dn[nd].s + 1, last >= 0 ? dn[last].e : dn[nd].s + 1, ins);
    free(ins);
}

/* buttons "+ key" for the missing keys of table nd, from x on; returns the y below them */
static int dmissing_row(int nd, int x, int y, int x0, int right)
{
    int keys[24], m = dmissing(nd, keys, 24), i;
    for (i = 0; i < m; i++) {
        char b[110];
        int w;
        snprintf(b, sizeof b, "+ %.*s", dn[keys[i]].ke - dn[keys[i]].ks, dtext + dn[keys[i]].ks);
        w = dbg_text_w(b, S) + 14;
        if (x > x0 && x + w > right) { x = x0; y += 26; }
        if (dvisible(y) && button(x, y, w, 22, b, 0)) { dadd_key(nd, keys[i]); return y + 26; }
        x += w + 6;
    }
    return m ? y + 26 : y;
}

static int dvaries(int list)
{
    int path[16], np, k = list, r, first = -1;
    for (np = 0; k >= 0 && dn[k].parent >= 0 && dn[k].parent != droot; k = dn[k].parent) np++;
    if (np > 15 || dpath_len(list, path, 16)) return 0;
    if (!np) return 1;                                     /* the record itself: a plain list */
    for (r = dn[droot].first; r >= 0; r = dn[r].next) if (dcollect(r, path, np, 0, &first)) return 1;
    return 0;
}

static int dfield_w(int nd)
{
    char b[200];
    int w;
    dscalar(nd, b, sizeof b);
    w = (dbg_text_w(b, S) + 16 + 11) / 12 * 12;
    return w < 48 ? 48 : w > 520 ? 520 : w;
}


static void dfield(int nd, int x, int y, int w)
{
    char key[24], b[300];
    int ed;
    snprintf(key, sizeof key, "D:%d", nd);
    ed = editing && !strcmp(edit_key, key);
    if (!dvisible(y)) return;
    dbg_fill(&scr, x, y, w, 22, ed ? RGB(20, 22, 28) : inside(x, y, w, 22) ? C_BTN_HOT : C_BTN);
    if (ed) {
        snprintf(b, sizeof b, "%s_", edit_buf);
        text_clip_tail(x + 6, y + 4, w > 300 ? w - 12 : 520, C_TEXT, b);
        dcomp_x = x; dcomp_y = y + 24; dcomp_w = 0;
    } else {
        dscalar(nd, b, sizeof b);
        text_clip(x + 6, y + 4, w - 10, dn[nd].kind == 'S' ? RGB(240, 200, 140) : C_TEXT, b);
    }
    if (rclicked && inside(x, y, w, 22) && dn[nd].parent >= 0 && dn[nd].ks < 0 && dn[dn[nd].parent].n > 1 && dn[nd].kind == 'S' && dvaries(dn[nd].parent)) {
        rclicked = 0; dremove(nd); return;                   /* right click removes a text from a list */
    }
    if (clicked && inside(x, y, w, 22) && !ed) {
        clicked = 0; editing = 1; dedit_gen = dgen;
        snprintf(edit_key, sizeof edit_key, "%s", key);
        dscalar(nd, edit_buf, sizeof edit_buf);
        SDL_StartTextInput();
    }
}

static int dall_scalar(int nd)
{
    int c;
    for (c = dn[nd].first; c >= 0; c = dn[c].next) if (dn[c].kind == 'T') return 0;
    return 1;
}

static int dform(int nd, int depth, int y, const char *label, int removable)
{
    int x0 = LEFT_W + 16 + depth * 22, fx = x0 + 130, right = fbw - RIGHT_W - 50, row = y, c, i;
    if (label && dvisible(y)) text_clip(x0, y + 6, 124, C_DIM, label);
    if (dn[nd].kind != 'T') {
        dfield(nd, fx, y, dfield_w(nd));
        y += 26;
    } else if (dall_scalar(nd)) {
        int x = fx, strings = dn[nd].n > 0 && dvaries(nd);
        for (c = dn[nd].first; c >= 0; c = dn[c].next) if (dn[c].kind != 'S' || dn[c].ks >= 0) strings = 0;
        for (c = dn[nd].first; c >= 0; c = dn[c].next) {
            char k[100] = "";
            int w = dfield_w(c), kw = 0;
            if (dn[c].ks >= 0) { snprintf(k, sizeof k, "%.*s", dn[c].ke - dn[c].ks, dtext + dn[c].ks); kw = dbg_text_w(k, 1) + 6; }
            if (x > fx && x + kw + w > right) { x = fx; y += 26; }
            if (kw && dvisible(y)) dbg_text(&scr, x, y + 7, 1, C_DIM, k);
            dfield(c, x + kw, y, w);
            if (dchanged) return y;
            x += kw + w + 6;
            if (dn[c].ks >= 0 && doptional(c)) {                /* a key others do without: x removes it */
                if (dvisible(y) && button(x - 4, y, 18, 22, "x", 0)) { dremove(c); return y + 26; }
                x += 18;
            }
        }
        if (!dn[nd].n && dvisible(y)) dbg_text(&scr, fx, y + 6, 1, C_DIM, "(empty)");
        if (strings && dvisible(y)) {                       /* a list of names: + adds one */
            if (x + 30 > right) { x = fx; y += 26; }
            if (button(x, y, 26, 22, "+", 0)) { dadd(nd); return y + 26; }
        }
        if (dn[nd].kind == 'T' && (!dn[nd].n || dn[dn[nd].first].ks >= 0)) {
            int y2 = dmissing_row(nd, x, y, fx, right);
            if (dchanged) return y2;
            if (y2 > y) y = y2 - 26;
        }
        y += 26;
    } else {
        int list = 0, var = dvaries(nd);
        y += label ? 22 : 0;
        for (c = dn[nd].first, i = 1; c >= 0; c = dn[c].next) {
            char k[100];
            if (dn[c].ks >= 0) snprintf(k, sizeof k, "%.*s", dn[c].ke - dn[c].ks, dtext + dn[c].ks);
            else { snprintf(k, sizeof k, "%d", i++); list = var; }
            y = dform(c, depth + 1, y, k, (var && dn[c].ks < 0 && dn[nd].n > 1) || (dn[c].ks >= 0 && doptional(c)));
            if (dchanged) return y;
        }
        if (dn[nd].first >= 0 && dn[dn[nd].first].ks >= 0) {   /* keys other records have */
            y = dmissing_row(nd, x0 + 22, y, x0 + 22, right);
            if (dchanged) return y;
        }
        if (list && dvisible(y)) { if (button(x0 + 22, y, 70, 22, "+ add", 0)) { dadd(nd); return y + 26; } }
        if (list) y += 28;
    }
    if (!dchanged && removable && dvisible(row) && button(right + 10, row, 26, 22, "x", 0)) dremove(nd);
    return y;
}

static void draw_data_view(void)
{
    int nd, y;
    char lab[200];
    dbg_fill(&scr, LEFT_W, TOP_H, vw(), vh(), C_BG);
    dsync();
    dchanged = 0;
    dcomp_w = 0;
    if (ddoc < 0 || droot < 0) { dbg_text(&scr, LEFT_W + 20, TOP_H + 20, S, C_DIM, ddoc < 0 ? "choose a data file on the right" : "this file is not a table of values"); return; }
    if (drec >= dn[droot].n) drec = 0;
    nd = dchild(droot, drec);
    if (nd < 0) return;
    drec_label(drec + 1, nd, lab, sizeof lab);
    y = TOP_H + 12 - dscroll;
    if (dvisible(y)) { text_clip(LEFT_W + 16, y, vw() - 32, C_TEXT, lab); }
    dedit_gen = editing && !strncmp(edit_key, "D:", 2) ? dedit_gen : dgen;
    dform(nd, 0, y + 30, NULL, 0);
    if (dchanged) return;
    if (editing && !strncmp(edit_key, "D:", 2) && dcomp_y) {  /* suggestions for a constant */
        char old[200], fam[96];
        int en = atoi(edit_key + 2), i, shown = 0;
        if (en < ndn && dn[en].kind == 'S') {
            dscalar(en, old, sizeof old);
            if (dfamily(old, fam, sizeof fam)) {
                size_t fl = strlen(fam);
                for (i = 0; i < ndknown && shown < 10; i++) {
                    const char *v = dknown[i];
                    char up[160];
                    size_t k;
                    if (strncmp(v, fam, fl)) continue;
                    for (k = 0; edit_buf[k] && k < sizeof up - 1; k++) up[k] = (char)toupper((unsigned char)edit_buf[k]);
                    up[k] = 0;
                    if (up[0] && !strstr(v, up)) continue;
                    if (!shown) { dcomp_w = 340; dbg_fill(&scr, dcomp_x, dcomp_y, dcomp_w, 10 * 20 + 4, RGB(24, 26, 32)); dbg_frame(&scr, dcomp_x, dcomp_y, dcomp_w, 10 * 20 + 4, C_LINE); }
                    if (inside(dcomp_x, dcomp_y + 2 + shown * 20, dcomp_w, 20)) dbg_fill(&scr, dcomp_x + 1, dcomp_y + 2 + shown * 20, dcomp_w - 2, 20, C_BTN_HOT);
                    text_clip(dcomp_x + 6, dcomp_y + 5 + shown * 20, dcomp_w - 12, C_TEXT, v);
                    if (clicked && inside(dcomp_x, dcomp_y + 2 + shown * 20, dcomp_w, 20)) {
                        clicked = 0;
                        snprintf(edit_buf, sizeof edit_buf, "%s", v);
                        commit_edit();
                        break;
                    }
                    shown++;
                }
                dcomp_h = 10 * 20 + 4;
            }
        }
    }
    dcomp_y = 0;
}

static void draw_record_list(void)
{
    int y = TOP_H + 34, c, k, row = 0;
    dbg_fill(&scr, 0, TOP_H, LEFT_W, fbh - TOP_H - BOT_H, C_PANEL);
    dbg_fill(&scr, 8, TOP_H + 6, LEFT_W - 16, 22, filter_focus ? RGB(20, 22, 28) : C_BTN);
    if (filter[0] || filter_focus) dbg_textf(&scr, 14, TOP_H + 10, S, C_TEXT, "%s%s", filter, filter_focus ? "_" : "");
    else dbg_text(&scr, 14, TOP_H + 10, S, C_DIM, "filter");
    if (clicked && inside(8, TOP_H + 6, LEFT_W - 16, 22)) { filter_focus = 1; clicked = 0; SDL_StartTextInput(); }
    dsync();
    if (droot < 0) return;
    for (c = dn[droot].first, k = 0; c >= 0; c = dn[c].next, k++) {
        char lab[200], up[200], f[64];
        size_t i;
        drec_label(k + 1, c, lab, sizeof lab);
        if (filter[0]) {
            for (i = 0; lab[i] && i < sizeof up - 1; i++) up[i] = (char)toupper((unsigned char)lab[i]);
            up[i] = 0;
            for (i = 0; filter[i] && i < sizeof f - 1; i++) f[i] = (char)toupper((unsigned char)filter[i]);
            f[i] = 0;
            if (!strstr(up, f)) continue;
        }
        if (row++ < drec_scroll) continue;
        if (y + ROW > fbh - BOT_H) break;
        if (k == drec) dbg_fill(&scr, 0, y, LEFT_W, ROW, C_HOT);
        else if (inside(0, y, LEFT_W, ROW)) dbg_fill(&scr, 0, y, LEFT_W, ROW, C_BTN_HOT);
        text_clip(8, y + 3, LEFT_W - 12, C_TEXT, lab);
        if (clicked && inside(0, y, LEFT_W, ROW)) { clicked = 0; drec = k; dscroll = 0; editing = 0; }
        y += ROW;
    }
}

static void data_open(const char *rel)
{
    Doc *d = doc_open(rel);
    ddoc = d ? (int)(d - docs) : -1;
    drec = 0; dscroll = 0; drec_scroll = 0; dgen = -1; editing = 0;
    filter[0] = 0;
    dsync();
}

static void draw_data_panel(void)
{
    int x0 = fbw - RIGHT_W + 10, y = TOP_H + 8, i, n = pack_file_count(W.pack), row = 0;
    if (button(x0, y, 86, 22, "Check", 0)) check_pack();
    if (ddoc >= 0 && button(x0 + 92, y, 86, 22, "Undo", 0)) { doc_undo(&docs[ddoc]); docs[ddoc].gen++; }
    y += 32;
    dbg_text(&scr, x0, y, 1, C_DIM, "data files"); y += 14;
    for (i = 0; i < n; i++) {
        const char *f = pack_file_name(W.pack, i);
        if (!f || strncmp(f, "data/", 5) || !strstr(f, ".lua")) continue;
        if (row++ < files_scroll) continue;
        if (y + 18 > fbh - BOT_H) break;
        if (ddoc >= 0 && !strcmp(docs[ddoc].rel, f)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, 18, C_HOT);
        else if (inside(fbw - RIGHT_W, y, RIGHT_W, 18)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, 18, C_BTN_HOT);
        text_clip(x0, y + 4, RIGHT_W - 20, ddoc >= 0 && !strcmp(docs[ddoc].rel, f) && docs[ddoc].dirty ? C_WARN : C_TEXT, f + 5);
        if (clicked && inside(fbw - RIGHT_W, y, RIGHT_W, 18)) { clicked = 0; data_open(f); }
        y += 18;
    }
    y += 10;
    dbg_text(&scr, x0, y, 1, C_DIM, "click a value to edit it (Enter);"); y += 12;
    dbg_text(&scr, x0, y, 1, C_DIM, "x removes a list entry, + adds a copy;"); y += 12;
    dbg_text(&scr, x0, y, 1, C_DIM, "right click removes a name from a list"); y += 12;
}

/* ---- the tileset editor: a metatile, its tiles, attributes, pixels and palette ---------------------- */
static const char *const layer_names[3] = { "normal", "covered", "split" };
static const char *const enc_names[3] = { "none", "land", "water" };

static uint16_t *ts_entry_ptr(void)                    /* the selected slot of the selected metatile */
{
    const char *n;
    unsigned idx;
    Tileset *t = meta_owner(ts_meta, &n, &idx);
    return idx < t->nmeta ? &t->meta[idx * 8 + ts_slot] : NULL;
}

static void ts_set_entry(uint16_t v)
{
    const char *n;
    unsigned idx;
    Tileset *t = meta_owner(ts_meta, &n, &idx);
    if (idx >= t->nmeta || t->meta[idx * 8 + ts_slot] == v) return;
    push_ts_undo(n);
    t->meta[idx * 8 + ts_slot] = v;
    ts_changed(n);
}

static void ts_set_attr(uint32_t mask, uint32_t v)
{
    const char *n;
    unsigned idx;
    Tileset *t = meta_owner(ts_meta, &n, &idx);
    if (idx >= t->nmeta || (t->attr[idx] & mask) == v) return;
    push_ts_undo(n);
    t->attr[idx] = (t->attr[idx] & ~mask) | v;
    ts_changed(n);
}

/* a new tile at the end of the tileset owning the metatile: blank, or a copy of the slot's tile; into the slot */
static void ts_new_tile(int copy)
{
    const char *n, *tn;
    unsigned idx, tidx, max;
    uint16_t *e = ts_entry_ptr();
    Tileset *t = meta_owner(ts_meta, &n, &idx), *src;
    int sec = t == &M->sec;
    uint8_t *px;
    if (!e) return;
    src = tile_owner(*e & 0x3FF, &tn, &tidx);
    max = sec ? NUM_TILES_TOTAL - (unsigned)M->prim_tiles : (unsigned)M->prim_tiles;
    if (t->ntiles >= max) { say(C_WARN, "%s is full (%u tiles)", n, max); return; }
    push_ts_undo(n);
    if (!(px = realloc(t->pix, ((size_t)t->ntiles + 1) * 64 + 1))) return;
    t->pix = px;
    if (copy && tidx < src->ntiles) memcpy(t->pix + (size_t)t->ntiles * 64, src->pix + (size_t)tidx * 64, 64);
    else memset(t->pix + (size_t)t->ntiles * 64, 0, 64);
    t->ntiles++;
    t->meta[idx * 8 + ts_slot] = (uint16_t)((*e & 0xFC00) | ((sec ? (unsigned)M->prim_tiles : 0) + t->ntiles - 1));
    ts_changed(n);
    say(C_DIM, "tile 0x%03X added to %s", (sec ? (unsigned)M->prim_tiles : 0) + t->ntiles - 1, n);
}

/* a new metatile at the end of the tileset owning the selected one: a copy of it, or empty */
static void ts_new_meta(int copy)
{
    const char *n;
    unsigned idx, max;
    Tileset *t = meta_owner(ts_meta, &n, &idx);
    int sec = t == &M->sec;
    uint16_t *me;
    uint32_t *at;
    max = sec ? (unsigned)(M->total_meta - M->prim_meta) : (unsigned)M->prim_meta;
    if (t->nmeta >= max) { say(C_WARN, "%s is full (%u metatiles)", n, max); return; }
    push_ts_undo(n);
    if (!(me = realloc(t->meta, ((size_t)t->nmeta + 1) * 16 + 1))) return;
    t->meta = me;
    if (!(at = realloc(t->attr, ((size_t)t->nmeta + 2) * 4))) return;
    t->attr = at;
    if (copy && idx < t->nmeta) { memcpy(t->meta + t->nmeta * 8, t->meta + idx * 8, 16); t->attr[t->nmeta] = t->attr[idx]; }
    else { memset(t->meta + t->nmeta * 8, 0, 16); t->attr[t->nmeta] = 0; }
    t->nmeta++;
    ts_meta = (sec ? (unsigned)M->prim_meta : 0) + t->nmeta - 1;
    stamp[0] = (uint16_t)ts_meta; stamp_w = stamp_h = 1; stamp_full = 0;
    ts_changed(n);
    say(C_DIM, "metatile 0x%03X added to %s", ts_meta, n);
}

static uint32_t gba_colour(uint32_t c)                 /* to 5 bits per channel and back, as the GBA has it */
{
    uint32_t r = (c & 0xFF) >> 3, g = (c >> 8 & 0xFF) >> 3, b = (c >> 16 & 0xFF) >> 3;
    return 0xFF000000u | (b << 3 | b >> 2) << 16 | (g << 3 | g >> 2) << 8 | (r << 3 | r >> 2);
}

/* ---- PNG export and import ----
   tiles: the tileset's tiles as a sheet 16 tiles wide, indexed, in one palette; edited elsewhere and read back.
   picture: 16x16 pixels per metatile into a layer of the selected metatile (or new ones); its 8x8 blocks reuse equal
   tiles (flips too) or become new tiles. Indexed PNGs keep their indices, other pictures take the nearest colour. */
static uint8_t *png_to_idx(const char *path, const uint32_t *pal, uint32_t *w, uint32_t *h, int *inexact)
{
    uint32_t ipal[256], i, n;
    uint8_t *idx = png_read_indexed(path, w, h, ipal), *rgba;
    *inexact = 0;
    if (idx) {
        for (i = 0, n = *w * *h; i < n && idx[i] < 16; i++) ;
        if (i == n) return idx;
        free(idx);
    }
    if (!(rgba = png_read_rgba(path, w, h))) return NULL;
    n = *w * *h;
    if (!(idx = malloc(n ? n : 1))) { free(rgba); return NULL; }
    for (i = 0; i < n; i++) {
        const uint8_t *c = rgba + (size_t)i * 4;
        int k, best = 1, bd = 1 << 30;
        if (c[3] < 128) { idx[i] = 0; continue; }
        for (k = 1; k < 16; k++) {
            int dr = c[0] - (int)(pal[k] & 0xFF), dg = c[1] - (int)(pal[k] >> 8 & 0xFF), db = c[2] - (int)(pal[k] >> 16 & 0xFF);
            int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
            if (d < bd) { bd = d; best = k; }
        }
        if (bd > 3 * 8 * 8 * 9) (*inexact)++;                 /* more than about one GBA step off */
        idx[i] = (uint8_t)best;
    }
    free(rgba);
    return idx;
}

static int ts_export_tiles(const char *path)
{
    const char *n, *pn;
    unsigned idx, i, rows;
    uint16_t *e = ts_entry_ptr();
    unsigned pal = e ? *e >> 12 : 0;
    Tileset *t = meta_owner(ts_meta, &n, &idx), *pt = pal_owner(pal, &pn);
    uint8_t *img;
    int r;
    rows = (t->ntiles + 15) / 16;
    if (!rows || !(img = calloc((size_t)rows * 8 * 128, 1))) return -1;
    for (i = 0; i < t->ntiles; i++) {
        int y;
        for (y = 0; y < 8; y++) memcpy(img + ((size_t)(i / 16) * 8 + (size_t)y) * 128 + (i % 16) * 8, t->pix + (size_t)i * 64 + y * 8, 8);
    }
    r = png_write_indexed(path, img, 128, rows * 8, pt->pal[pal], 16, 1);
    free(img);
    if (r) { say(C_WARN, "could not write %s", path); return -1; }
    say(C_DIM, "%u tiles of %s written to %s (palette %u)", t->ntiles, n, path, pal);
    return 0;
}

static int ts_import_tiles(const char *path)
{
    const char *n, *pn;
    unsigned idx, i, cnt, max;
    uint16_t *e = ts_entry_ptr();
    unsigned pal = e ? *e >> 12 : 0;
    Tileset *t = meta_owner(ts_meta, &n, &idx), *pt = pal_owner(pal, &pn);
    int sec = t == &M->sec, inexact, changed = 0;
    uint32_t w, h;
    uint8_t *img = png_to_idx(path, pt->pal[pal], &w, &h, &inexact), *px;
    if (!img) { say(C_WARN, "could not read %s (a PNG, 8 bits per channel)", path); return -1; }
    if (w != 128 || !h || h % 8) { say(C_WARN, "%s is %ux%u: a tile sheet is 128 wide (16 tiles) and a multiple of 8 high", path, w, h); free(img); return -1; }
    cnt = h / 8 * 16;
    while (cnt > t->ntiles) {                                  /* blank tiles after the last one are padding */
        unsigned k = cnt - 1, y;
        for (y = 0; y < 8; y++) { unsigned x; for (x = 0; x < 8; x++) if (img[((k / 16) * 8 + y) * 128 + (k % 16) * 8 + x]) break; if (x < 8) break; }
        if (y < 8) break;
        cnt--;
    }
    max = sec ? NUM_TILES_TOTAL - (unsigned)M->prim_tiles : (unsigned)M->prim_tiles;
    if (cnt > max) { say(C_WARN, "%u tiles do not fit into %s (at most %u)", cnt, n, max); free(img); return -1; }
    push_ts_undo(n);
    if (cnt > t->ntiles) {
        if (!(px = realloc(t->pix, (size_t)cnt * 64 + 1))) { free(img); return -1; }
        t->pix = px;
        memset(t->pix + (size_t)t->ntiles * 64, 0, (size_t)(cnt - t->ntiles) * 64);
        t->ntiles = cnt;
        changed = 1;
    }
    for (i = 0; i < cnt; i++) {
        int y;
        for (y = 0; y < 8; y++) {
            const uint8_t *src = img + ((size_t)(i / 16) * 8 + (size_t)y) * 128 + (i % 16) * 8;
            if (memcmp(t->pix + (size_t)i * 64 + y * 8, src, 8)) { memcpy(t->pix + (size_t)i * 64 + y * 8, src, 8); changed = 1; }
        }
    }
    free(img);
    if (!changed) { snap_free(&undo[--nundo]); say(C_DIM, "%s: no tile changed", path); return 0; }
    ts_changed(n);
    say(inexact ? C_WARN : C_DIM, "%u tiles of %s read from %s%s", cnt, n, path, inexact ? " - some colours are not in the palette" : "");
    return 0;
}

static int tile_match(const uint8_t *a, const uint8_t *b)  /* 0 none, else 1 + flips (1 h, 2 v) */
{
    int f, x, y;
    for (f = 0; f < 4; f++) {
        for (y = 0; y < 8; y++) {
            for (x = 0; x < 8; x++) if (a[y * 8 + x] != b[(f & 2 ? 7 - y : y) * 8 + (f & 1 ? 7 - x : x)]) break;
            if (x < 8) break;
        }
        if (y == 8) return 1 + f;
    }
    return 0;
}

static int ts_import_picture(const char *path)
{
    const char *n, *pn;
    unsigned idx, max, mmax, nm, k, q, base_tile;
    uint16_t *e = ts_entry_ptr();
    unsigned pal = e ? *e >> 12 : 0, layer = (unsigned)ts_slot / 4;
    Tileset *t = meta_owner(ts_meta, &n, &idx), *pt = pal_owner(pal, &pn);
    int sec = t == &M->sec, inexact;
    uint32_t w, h, attr;
    uint8_t *img = png_to_idx(path, pt->pal[pal], &w, &h, &inexact), *px, blk[64];
    uint16_t *me, ent[4];
    uint32_t *at;
    unsigned newt = 0, first;
    if (!img) { say(C_WARN, "could not read %s (a PNG, 8 bits per channel)", path); return -1; }
    if (!w || !h || w % 16 || h % 16) { say(C_WARN, "%s is %ux%u: a picture is 16x16 pixels per metatile", path, w, h); free(img); return -1; }
    if (idx >= t->nmeta) { free(img); return -1; }
    nm = (w / 16) * (h / 16);
    max = sec ? NUM_TILES_TOTAL - (unsigned)M->prim_tiles : (unsigned)M->prim_tiles;
    mmax = sec ? (unsigned)(M->total_meta - M->prim_meta) : (unsigned)M->prim_meta;
    if (nm > 1 && t->nmeta + nm > mmax) { say(C_WARN, "%u metatiles do not fit into %s (at most %u)", nm, n, mmax); free(img); return -1; }
    push_ts_undo(n);
    base_tile = sec ? (unsigned)M->prim_tiles : 0;
    first = nm > 1 ? t->nmeta : idx;
    attr = t->attr[idx];
    if (nm > 1) {                                              /* new metatiles: the selected one's attributes */
        if (!(me = realloc(t->meta, ((size_t)t->nmeta + nm) * 16 + 1))) goto fail;
        t->meta = me;
        if (!(at = realloc(t->attr, ((size_t)t->nmeta + nm + 1) * 4))) goto fail;
        t->attr = at;
        memset(t->meta + t->nmeta * 8, 0, (size_t)nm * 16);
        for (k = 0; k < nm; k++) t->attr[t->nmeta + k] = attr;
        t->nmeta += nm;
    }
    for (k = 0; k < nm; k++) {
        for (q = 0; q < 4; q++) {
            unsigned bx = (k % (w / 16)) * 16 + (q & 1) * 8, by = (k / (w / 16)) * 16 + (q >> 1) * 8, y, i, f = 0, tile = 0;
            for (y = 0; y < 8; y++) memcpy(blk + y * 8, img + (size_t)(by + y) * w + bx, 8);
            if (sec) for (i = 0; i < M->pri.ntiles && !f; i++) if ((f = tile_match(blk, M->pri.pix + (size_t)i * 64))) tile = i;
            for (i = 0; i < t->ntiles && !f; i++) if ((f = tile_match(blk, t->pix + (size_t)i * 64))) tile = base_tile + i;
            if (!f) {                                          /* a new tile */
                if (t->ntiles >= max) { say(C_WARN, "%s is full (%u tiles)", n, max); goto fail; }
                if (!(px = realloc(t->pix, ((size_t)t->ntiles + 1) * 64 + 1))) goto fail;
                t->pix = px;
                memcpy(t->pix + (size_t)t->ntiles * 64, blk, 64);
                tile = base_tile + t->ntiles++; f = 1; newt++;
            }
            ent[q] = (uint16_t)(tile | (unsigned)(f - 1) << 10 | pal << 12);
        }
        memcpy(t->meta + ((size_t)first + k) * 8 + layer * 4, ent, sizeof ent);
    }
    free(img);
    if (nm > 1) { ts_meta = (sec ? (unsigned)M->prim_meta : 0) + first; stamp[0] = (uint16_t)ts_meta; stamp_w = stamp_h = 1; stamp_full = 0; }
    ts_changed(n);
    say(inexact ? C_WARN : C_DIM, "%s: %u metatile%s, %u new tile%s%s", path, nm, nm == 1 ? "" : "s", newt, newt == 1 ? "" : "s",
        inexact ? " - some colours are not in the palette" : "");
    return 0;
fail:
    free(img);
    undo_step(undo, &nundo, redo, &nredo);                     /* back to before the import */
    snap_free(&redo[--nredo]);
    return -1;
}

static void ts_modal(int m)
{
    const char *n;
    unsigned idx;
    uint16_t *e = ts_entry_ptr();
    meta_owner(ts_meta, &n, &idx);
    modal = m;
    if (m == MODAL_EXPORT || m == MODAL_IMPORT_TILES) snprintf(modal_buf, sizeof modal_buf, "%.140s.png", n);
    else if (!modal_buf[0] || !strstr(modal_buf, ".png")) snprintf(modal_buf, sizeof modal_buf, "picture.png");
    snprintf(modal_title, sizeof modal_title, "%s (palette %u)", m == MODAL_EXPORT ? "export the tiles to a PNG" :
             m == MODAL_IMPORT_TILES ? "read the tiles back from a PNG (128 wide)" : "picture into the selected layer (16x16 per metatile)",
             e ? *e >> 12 : 0);
    SDL_StartTextInput();
}

/* ---- tile animations: those of the map's two tilesets, primary first; played on the map with "play" ---- */
static int ts_anim = -1, anim_play;
static unsigned anim_tick[2];

static Tileset *anim_owner(int k, const char **name, int *idx)
{
    if (k < 0) return NULL;
    if (k < M->pri.nanim) { *name = maps[cur].lay->pri; *idx = k; return &M->pri; }
    if (k < M->pri.nanim + M->sec.nanim) { *name = maps[cur].lay->sec; *idx = k - M->pri.nanim; return &M->sec; }
    return NULL;
}

/* the map drawn with the animations at their counters, the tiles put back after (the edited tiles stay as they are) */
static int anim_preview(void)
{
    static Uint32 last;
    Uint32 now = SDL_GetTicks();
    uint8_t *keep[2] = { NULL, NULL };
    int s;
    if (!anim_play || cur < 0) return 0;
    if (last && now - last < 50) return 0;
    for (s = 0; s < 2; s++) {
        Tileset *t = s ? &M->sec : &M->pri;
        unsigned max = t->anim_counter ? t->anim_counter : 0x10000u;
        if (!t->nanim || !(keep[s] = malloc((size_t)t->ntiles * 64 + 1))) continue;
        memcpy(keep[s], t->pix, (size_t)t->ntiles * 64);
        anim_tick[s] = (anim_tick[s] + (last ? (now - last) * 60 / 1000 : 0)) % max;
        tileset_anim_apply(t, anim_tick[s], 1);
    }
    last = now;
    render_map();
    for (s = 0; s < 2; s++) {
        Tileset *t = s ? &M->sec : &M->pri;
        if (keep[s]) { memcpy(t->pix, keep[s], (size_t)t->ntiles * 64); free(keep[s]); }
    }
    return 1;
}

/* a new animation over the selected slot's tile: one frame, the tile as it is */
static void anim_new(void)
{
    const char *n;
    unsigned tidx;
    uint16_t *e = ts_entry_ptr();
    Tileset *t;
    TileAnim *na, *a;
    int k;
    if (!e) return;
    t = tile_owner(*e & 0x3FF, &n, &tidx);
    if (tidx >= t->ntiles) { say(C_WARN, "the slot's tile is not in a tileset"); return; }
    push_ts_undo(n);
    if (!(na = realloc(t->anim, ((size_t)t->nanim + 1) * sizeof *na))) return;
    t->anim = na;
    a = &t->anim[t->nanim];
    memset(a, 0, sizeof *a);
    for (k = 1; ; k++) {                                       /* a free name */
        int i;
        snprintf(a->name, sizeof a->name, "anim%d", k);
        for (i = 0; i < t->nanim && strcmp(t->anim[i].name, a->name); i++) ;
        if (i == t->nanim) break;
    }
    a->tile = (uint16_t)tidx; a->ntiles = 1; a->every = 16; a->phase = 0; a->nseq = 1; a->seq[0] = 0; a->nframes = 1;
    if (!(a->frames = malloc(64))) return;
    memcpy(a->frames, t->pix + (size_t)tidx * 64, 64);
    t->nanim++;
    if (!t->anim_counter) t->anim_counter = 640;
    ts_anim = (t == &M->sec ? M->pri.nanim : 0) + t->nanim - 1;
    ts_changed(n);
    say(C_DIM, "animation %s over tile 0x%03X of %s: paint the tile, \"+ frame\" adds what it shows", a->name, *e & 0x3FF, n);
}

static void anim_remove(int k)
{
    const char *n;
    int i;
    Tileset *t = anim_owner(k, &n, &i);
    if (!t) return;
    push_ts_undo(n);
    free(t->anim[i].frames);
    memmove(t->anim + i, t->anim + i + 1, (size_t)(t->nanim - i - 1) * sizeof *t->anim);
    t->nanim--;
    ts_anim = -1;
    ts_changed(n);
}

/* a frame from the tiles as the tileset has them now; it goes to the end of the sequence */
static void anim_add_frame(int k)
{
    const char *n;
    int i;
    Tileset *t = anim_owner(k, &n, &i);
    TileAnim *a;
    uint8_t *fr;
    if (!t) return;
    a = &t->anim[i];
    if (a->nframes >= 255 || a->nseq >= sizeof a->seq) { say(C_WARN, "%s has as many frames as it can", a->name); return; }
    if (a->tile + a->ntiles > t->ntiles) return;
    push_ts_undo(n);
    a = &t->anim[i];
    if (!(fr = realloc(a->frames, ((size_t)a->nframes + 1) * a->ntiles * 64))) return;
    a->frames = fr;
    memcpy(a->frames + (size_t)a->nframes * a->ntiles * 64, t->pix + (size_t)a->tile * 64, (size_t)a->ntiles * 64);
    a->seq[a->nseq++] = a->nframes++;
    ts_changed(n);
}

/* a frame into the tiles, to see or paint it ("+ frame" keeps the painted one as a new frame) */
static void anim_show_frame(int k, int f)
{
    const char *n;
    int i;
    Tileset *t = anim_owner(k, &n, &i);
    TileAnim *a;
    if (!t) return;
    a = &t->anim[i];
    if (f >= a->nframes || a->tile + a->ntiles > t->ntiles) return;
    if (!memcmp(t->pix + (size_t)a->tile * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)a->ntiles * 64)) return;
    push_ts_undo(n);
    a = &t->anim[i];
    memcpy(t->pix + (size_t)a->tile * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)a->ntiles * 64);
    ts_changed(n);
}

static int anim_export(const char *path)
{
    const char *n;
    int i;
    Tileset *t = anim_owner(ts_anim, &n, &i);
    size_t len;
    uint8_t *png;
    FILE *f;
    if (!t) return -1;
    if (!(png = tileanim_encode(t, i, t == &M->sec, &len))) return -1;
    if (!(f = fopen(path, "wb")) || fwrite(png, 1, len, f) != len) { say(C_WARN, "could not write %s", path); if (f) fclose(f); free(png); return -1; }
    fclose(f); free(png);
    say(C_DIM, "%u frames of %s written to %s (16 tiles wide, the frames one under the other)", t->anim[i].nframes, t->anim[i].name, path);
    return 0;
}

static int anim_import(const char *path)
{
    const char *n;
    int i, inexact;
    Tileset *t = anim_owner(ts_anim, &n, &i);
    TileAnim *a;
    uint16_t *e = ts_entry_ptr();
    unsigned pal = e ? *e >> 12 : 0, rows, nf, f, q, y;
    uint32_t w, h;
    uint8_t *img, *fr;
    const char *pn;
    if (!t) return -1;
    a = &t->anim[i];
    rows = (a->ntiles + 15u) / 16u;
    if (!(img = png_to_idx(path, pal_owner(pal, &pn)->pal[pal], &w, &h, &inexact))) { say(C_WARN, "could not read %s", path); return -1; }
    if (w != 128 || !h || h % (rows * 8)) { say(C_WARN, "%s is %ux%u: 128 wide, %u pixels high per frame", path, w, h, rows * 8); free(img); return -1; }
    nf = h / (rows * 8);
    if (nf > 255) nf = 255;
    if (!(fr = malloc((size_t)nf * a->ntiles * 64 + 1))) { free(img); return -1; }
    for (f = 0; f < nf; f++)
        for (q = 0; q < a->ntiles; q++)
            for (y = 0; y < 8; y++) memcpy(fr + ((size_t)f * a->ntiles + q) * 64 + y * 8, img + ((size_t)f * rows * 8 + (q / 16) * 8 + y) * 128 + (q % 16) * 8, 8);
    free(img);
    push_ts_undo(n);
    a = &t->anim[i];
    free(a->frames); a->frames = fr; a->nframes = (uint8_t)nf;
    for (q = 0; q < a->nseq; q++) if (a->seq[q] >= nf) a->seq[q] = 0;
    ts_changed(n);
    say(inexact ? C_WARN : C_DIM, "%u frames of %s read from %s%s", nf, a->name, path, inexact ? " - some colours are not in the palette" : "");
    return 0;
}

/* the animation fields: "A:<k>:<field>"; the counter "AC:<0|1>" */
static int anim_commit(void)
{
    const char *n;
    int i, k;
    char *end, field[16];
    Tileset *t;
    TileAnim *a, old;
    long v;
    if (!strncmp(edit_key, "AC:", 3)) {
        t = edit_key[3] == '1' ? &M->sec : &M->pri;
        n = edit_key[3] == '1' ? maps[cur].lay->sec : maps[cur].lay->pri;
        v = strtol(edit_buf, &end, 0);
        if (*end || v < 1 || v > 65535) { say(C_WARN, "the counter runs 1-65535 ticks before it starts again"); return 1; }
        if ((unsigned)v == t->anim_counter) return 1;
        push_ts_undo(n); t->anim_counter = (unsigned)v; ts_changed(n);
        return 1;
    }
    if (strncmp(edit_key, "A:", 2)) return 0;
    k = atoi(edit_key + 2);
    if (!(t = anim_owner(k, &n, &i)) || !strchr(edit_key + 2, ':')) return 1;
    snprintf(field, sizeof field, "%s", strchr(edit_key + 2, ':') + 1);
    a = &t->anim[i]; old = *a;
    if (!strcmp(field, "name")) {
        const char *c;
        int j;
        for (c = edit_buf; *c && (isalnum((unsigned char)*c) || *c == '_'); c++) ;
        if (*c || !edit_buf[0] || strlen(edit_buf) >= sizeof a->name) { say(C_WARN, "a name: letters, digits and _"); return 1; }
        for (j = 0; j < t->nanim; j++) if (j != i && !strcmp(t->anim[j].name, edit_buf)) { say(C_WARN, "%s has an animation %s already", n, edit_buf); return 1; }
        if (!strcmp(a->name, edit_buf)) return 1;
        push_ts_undo(n); a = &t->anim[i];
        snprintf(a->name, sizeof a->name, "%.31s", edit_buf);
    } else if (!strcmp(field, "frames")) {
        uint8_t seq[64];
        int ns = 0;
        const char *c = edit_buf;
        while (*c) {
            while (*c == ' ' || *c == ',') c++;
            if (!*c) break;
            v = strtol(c, &end, 10);
            if (end == c || v < 0 || v >= a->nframes || ns >= 64) { say(C_WARN, "frames: numbers 0-%d, separated by commas (at most 64)", a->nframes - 1); return 1; }
            seq[ns++] = (uint8_t)v; c = end;
        }
        if (!ns) { say(C_WARN, "at least one frame"); return 1; }
        if (ns == a->nseq && !memcmp(seq, a->seq, (size_t)ns)) return 1;
        push_ts_undo(n); a = &t->anim[i];
        memcpy(a->seq, seq, (size_t)ns); a->nseq = (uint8_t)ns;
    } else {
        unsigned tilemax = t->ntiles;
        v = strtol(edit_buf, &end, 0);
        if (*end || !edit_buf[0] || v < 0) { say(C_WARN, "a number"); return 1; }
        if (!strcmp(field, "every") && (v < 1 || v > 65535)) { say(C_WARN, "every 1-65535 ticks (60 a second)"); return 1; }
        if (!strcmp(field, "phase") && v >= a->every) { say(C_WARN, "the phase is below every (%u)", a->every); return 1; }
        if (!strcmp(field, "tile") && (unsigned long)v + a->ntiles > tilemax) { say(C_WARN, "tiles %ld-%ld are not all in %s (%u tiles)", v, v + a->ntiles - 1, n, tilemax); return 1; }
        if (!strcmp(field, "tiles") && (v < 1 || (unsigned long)a->tile + (unsigned long)v > tilemax)) { say(C_WARN, "1 to %u tiles from tile %u", tilemax - a->tile, a->tile); return 1; }
        push_ts_undo(n); a = &t->anim[i];
        if (!strcmp(field, "every")) { a->every = (uint16_t)v; a->phase %= a->every; }
        else if (!strcmp(field, "phase")) a->phase = (uint16_t)v;
        else if (!strcmp(field, "tile")) a->tile = (uint16_t)v;
        else if (!strcmp(field, "tiles") && v != a->ntiles) {    /* each frame keeps its first tiles; new ones as the tileset has them */
            uint8_t *fr = malloc((size_t)a->nframes * (size_t)v * 64 + 1);
            unsigned f, keepn = (unsigned)v < a->ntiles ? (unsigned)v : a->ntiles;
            if (!fr) return 1;
            for (f = 0; f < a->nframes; f++) {
                memcpy(fr + (size_t)f * (size_t)v * 64, a->frames + (size_t)f * a->ntiles * 64, (size_t)keepn * 64);
                if ((unsigned)v > keepn) memcpy(fr + ((size_t)f * (size_t)v + keepn) * 64, t->pix + ((size_t)a->tile + keepn) * 64, ((size_t)v - keepn) * 64);
            }
            free(a->frames); a->frames = fr; a->ntiles = (uint16_t)v;
        }
    }
    (void)old;
    ts_changed(n);
    return 1;
}

static void anim_modal(int m)
{
    const char *n;
    int i;
    Tileset *t = anim_owner(ts_anim, &n, &i);
    if (!t) return;
    modal = m;
    snprintf(modal_buf, sizeof modal_buf, "%.100s.anim.%.40s.png", n, t->anim[i].name);
    snprintf(modal_title, sizeof modal_title, "%s the frames of %s (16 tiles wide, the frames one under the other)",
             m == MODAL_ANIM_EXPORT ? "export" : "import", t->anim[i].name);
    SDL_StartTextInput();
}

/* the list of animations with their fields, in the tileset view from y on */
static void draw_anims(int x0, int y)
{
    int k, n = M->pri.nanim + M->sec.nanim, x, s;
    char key[32], val[300];
    dbg_text(&scr, x0, y + 6, S, C_TEXT, "tile animations");
    x = x0 + dbg_text_w("tile animations", S) + 16;
    if (button(x, y, dbg_text_w("+ anim", S) + 16, 22, "+ anim", 0)) { anim_new(); return; }
    x += dbg_text_w("+ anim", S) + 22;
    if (n && button(x, y, 70, 22, anim_play ? "stop" : "play", anim_play)) { anim_play = !anim_play; if (!anim_play) render_map(); }
    x += 82;
    for (s = 0; s < 2; s++) {                                  /* the counters */
        Tileset *t = s ? &M->sec : &M->pri;
        if (!t->nanim) continue;
        dbg_textf(&scr, x, y + 6, 1, C_DIM, "%s counter", s ? "2nd" : "1st");
        snprintf(key, sizeof key, "AC:%d", s); snprintf(val, sizeof val, "%u", t->anim_counter);
        ts_field(x + 76, y, 70, key, val);
        x += 160;
    }
    y += 28;
    if (!n) { dbg_text(&scr, x0, y + 4, 1, C_DIM, "none: \"+ anim\" makes one over the selected slot's tile"); return; }
    for (k = 0; k < n && y + 22 < fbh - BOT_H; k++) {
        const char *tn;
        int i;
        Tileset *t = anim_owner(k, &tn, &i);
        TileAnim *a = &t->anim[i];
        unsigned base = t == &M->sec ? (unsigned)M->prim_tiles : 0, q;
        int cx = x0;
        if (k == ts_anim) dbg_fill(&scr, x0 - 4, y - 2, fbw - RIGHT_W - x0 - 12, 26, RGB(34, 38, 48));
        else if (inside(x0 - 4, y - 2, 30, 26) && clicked) { clicked = 0; ts_anim = k; }
        if (button(cx, y, 22, 22, k == ts_anim ? ">" : "", k == ts_anim)) ts_anim = k;
        cx += 28;
#define AFIELD(f, w, fmt, ...) do { snprintf(key, sizeof key, "A:%d:" f, k); snprintf(val, sizeof val, fmt, __VA_ARGS__); ts_field(cx, y, w, key, val); cx += (w) + 4; } while (0)
        AFIELD("name", 200, "%s", a->name);
        dbg_textf(&scr, cx, y + 6, 1, C_DIM, "tile 0x%03X", base + a->tile); cx += 70;
        AFIELD("tile", 54, "%u", a->tile);
        dbg_text(&scr, cx, y + 6, 1, C_DIM, "tiles"); cx += 36;
        AFIELD("tiles", 44, "%u", a->ntiles);
        dbg_text(&scr, cx, y + 6, 1, C_DIM, "every"); cx += 36;
        AFIELD("every", 44, "%u", a->every);
        dbg_text(&scr, cx, y + 6, 1, C_DIM, "at"); cx += 18;
        AFIELD("phase", 40, "%u", a->phase);
        val[0] = 0;
        for (q = 0; q < a->nseq; q++) snprintf(val + strlen(val), sizeof val - strlen(val), "%s%u", q ? "," : "", a->seq[q]);
        snprintf(key, sizeof key, "A:%d:frames", k);
        dbg_text(&scr, cx, y + 6, 1, C_DIM, "frames"); cx += 44;
        { char v2[300]; snprintf(v2, sizeof v2, "%s", val); ts_field(cx, y, 150, key, v2); }
#undef AFIELD
        cx += 156;
        if (button(cx, y, 22, 22, "x", 0)) { anim_remove(k); return; }
        y += 28;
        if (k == ts_anim) {                                    /* the frames, and what to do with them */
            int f;
            cx = x0 + 28;
            dbg_textf(&scr, cx, y + 6, 1, C_DIM, "%u frames of %s; show one in the tiles:", a->nframes, tn);
            cx += 250;
            for (f = 0; f < a->nframes && cx + 30 < fbw - RIGHT_W - 300; f++) {
                char b[12];
                snprintf(b, sizeof b, "%d", f);
                if (button(cx, y, 26, 22, b, 0)) anim_show_frame(k, f);
                cx += 30;
            }
            cx += 8;
            if (button(cx, y, 80, 22, "+ frame", 0)) { anim_add_frame(k); return; }
            if (button(cx + 86, y, 70, 22, "export", 0)) anim_modal(MODAL_ANIM_EXPORT);
            if (button(cx + 162, y, 70, 22, "import", 0)) anim_modal(MODAL_ANIM_IMPORT);
            y += 28;
        }
    }
}

static int ts_edit_commit(void)                         /* the tileset's text fields; 1 when handled */
{
    if (anim_commit()) return 1;
    if (!strcmp(edit_key, "T:beh")) {
        char *end;
        long v = pack_behavior_id(edit_buf);
        if (v < 0) { v = strtol(edit_buf, &end, 0); if (*end || !edit_buf[0] || v < 0 || v > 511) v = -1; }
        if (v < 0) { say(C_WARN, "unknown behaviour %s (MB_... name or 0-511)", edit_buf); return 1; }
        ts_set_attr(0x1FF, (uint32_t)v);
        return 1;
    }
    if (!strcmp(edit_key, "P:col")) {
        const char *h = edit_buf[0] == '#' ? edit_buf + 1 : edit_buf, *n;
        char *end;
        unsigned long v = strtoul(h, &end, 16);
        uint16_t *e = ts_entry_ptr();
        unsigned p = e ? *e >> 12 : 0;
        Tileset *t = pal_owner(p, &n);
        uint32_t c;
        if (*end || strlen(h) != 6) { say(C_WARN, "colour: #rrggbb"); return 1; }
        c = gba_colour(0xFF000000u | (uint32_t)(v & 0xFF) << 16 | (uint32_t)(v & 0xFF00) | (uint32_t)(v >> 16 & 0xFF));
        if (t->pal[p][ts_color] == c) return 1;
        push_ts_undo(n);
        t->pal[p][ts_color] = c;
        ts_changed(n);
        return 1;
    }
    return 0;
}

static void ts_field(int x, int y, int w, const char *key, const char *val)
{
    int hot = inside(x, y, w, 22);
    dbg_fill(&scr, x, y, w, 22, editing && !strcmp(edit_key, key) ? RGB(20, 22, 28) : hot ? C_BTN_HOT : C_BTN);
    if (editing && !strcmp(edit_key, key)) dbg_textf(&scr, x + 6, y + 4, S, C_TEXT, "%s_", edit_buf);
    else text_clip(x + 6, y + 4, w - 12, C_TEXT, val);
    if (hot && clicked) {
        clicked = 0; editing = 1;
        snprintf(edit_key, sizeof edit_key, "%s", key);
        snprintf(edit_buf, sizeof edit_buf, "%s", val);
        SDL_StartTextInput();
    }
}

static void draw_tset_view(void)
{
    int x0 = LEFT_W + 20, y = TOP_H + 12, layer, k, i, x;
    const uint16_t *mt = map_metatile(M, ts_meta);
    const char *mname, *tname, *pname;
    unsigned midx, tidx, entry, tile, pal;
    Tileset *mts, *tts, *pts;
    uint32_t a;
    char buf[160];
    dbg_fill(&scr, LEFT_W, TOP_H, vw(), vh(), C_BG);
    if (!mt) { ts_meta = 0; mt = map_metatile(M, 0); if (!mt) return; }
    mts = meta_owner(ts_meta, &mname, &midx);
    dbg_textf(&scr, x0, y, S, C_TEXT, "metatile 0x%03X", ts_meta);
    dbg_textf(&scr, x0 + 200, y + 3, 1, C_DIM, "%s %u of %u", mname, midx, mts->nmeta);
    if (button(x0 + 470, y - 3, 110, 22, "+ copy", 0)) { ts_new_meta(1); return; }
    if (button(x0 + 586, y - 3, 110, 22, "+ empty", 0)) { ts_new_meta(0); return; }
    y += 30;
    dbg_text(&scr, x0 + 470, y, 1, C_DIM, "PNG (or drop a picture here)");
    {
        int bw = dbg_text_w("picture -> layer", S) + 16;
        if (button(x0 + 470, y + 12, bw, 22, "picture -> layer", 0)) ts_modal(MODAL_IMPORT_PIC);
        if (button(x0 + 470, y + 40, bw, 22, "export tiles", 0)) ts_modal(MODAL_EXPORT);
        if (button(x0 + 470, y + 68, bw, 22, "import tiles", 0)) ts_modal(MODAL_IMPORT_TILES);
    }
    for (layer = 0; layer < 2; layer++) {                      /* the two layers, 2x2 tiles each */
        int bx = x0 + layer * 130;
        dbg_text(&scr, bx, y, 1, C_DIM, layer ? "top layer" : "bottom layer");
        dbg_fill(&scr, bx, y + 12, 96, 96, layer ? RGB(60, 60, 66) : M->pri.pal[0][0] | 0xFF000000u);
        for (k = 0; k < 4; k++) {
            int tx = bx + (k & 1) * 48, ty = y + 12 + (k >> 1) * 48;
            draw_tile8(&scr, M, mt[layer * 4 + k], tx, ty, 6);
            if (layer * 4 + k == ts_slot) { dbg_frame(&scr, tx, ty, 48, 48, C_HOT); dbg_frame(&scr, tx + 1, ty + 1, 46, 46, C_HOT); }
            else if (inside(tx, ty, 48, 48)) dbg_frame(&scr, tx, ty, 48, 48, C_BTN_HOT);
            if (clicked && inside(tx, ty, 48, 48)) { clicked = 0; ts_slot = layer * 4 + k; }
        }
    }
    dbg_text(&scr, x0 + 260, y, 1, C_DIM, "both");
    draw_metatile(&scr, M, ts_meta, x0 + 260, y + 12, 6);
    dbg_text(&scr, x0 + 380, y, 1, C_DIM, "on the map");
    draw_metatile(&scr, M, ts_meta, x0 + 380, y + 12, 2);
    y += 120;

    entry = mt[ts_slot]; tile = entry & 0x3FF; pal = entry >> 12;
    dbg_textf(&scr, x0, y + 4, S, C_TEXT, "slot %d: tile 0x%03X, palette %u", ts_slot, tile, pal);
    y += 28;
    x = x0;
#define TS_BTN(label, on) (x += 0, button(x, y, dbg_text_w(label, S) + 16, 22, label, on) ? (x += dbg_text_w(label, S) + 22, 1) : (x += dbg_text_w(label, S) + 22, 0))
    if (TS_BTN("H flip", entry >> 10 & 1)) ts_set_entry((uint16_t)(entry ^ 0x400));
    if (TS_BTN("V flip", entry >> 11 & 1)) ts_set_entry((uint16_t)(entry ^ 0x800));
    if (TS_BTN("pal -", 0) && pal > 0) ts_set_entry((uint16_t)((entry & 0x0FFF) | (pal - 1) << 12));
    if (TS_BTN("pal +", 0) && pal + 1 < (unsigned)M->total_pals) ts_set_entry((uint16_t)((entry & 0x0FFF) | (pal + 1) << 12));
    x += 12;
    if (TS_BTN("own copy", 0)) ts_new_tile(1);
    if (TS_BTN("new tile", 0)) ts_new_tile(0);
#undef TS_BTN
    dbg_text(&scr, x0, y + 28, 1, C_DIM, "keys: H, V flip; [ ] palette");
    y += 52;

    a = mt ? mts->attr[midx] : 0;                              /* the metatile's attributes */
    dbg_text(&scr, x0, y + 6, 1, C_DIM, "behaviour");
    {
        const char *bn = pack_behavior_name(a & 0x1FF);
        snprintf(buf, sizeof buf, "%s", bn ? bn : "");
        if (!bn) snprintf(buf, sizeof buf, "%u", (unsigned)(a & 0x1FF));
        ts_field(x0 + 90, y, 340, "T:beh", buf);
    }
    y += 28;
    dbg_text(&scr, x0, y + 6, 1, C_DIM, "layer");
    for (i = 0; i < 3; i++) if (button(x0 + 90 + i * 112, y, 106, 22, layer_names[i], (a >> 29 & 3) == (unsigned)i)) ts_set_attr(0x60000000u, (uint32_t)i << 29);
    y += 28;
    dbg_text(&scr, x0, y + 6, 1, C_DIM, "encounter");
    for (i = 0; i < 3; i++) if (button(x0 + 90 + i * 112, y, 106, 22, enc_names[i], (a >> 24 & 7) == (unsigned)i)) ts_set_attr(0x07000000u, (uint32_t)i << 24);
    y += 40;

    /* the slot's tile, pixel by pixel (unflipped), in the slot's palette */
    tts = tile_owner(tile, &tname, &tidx);
    pts = pal_owner(pal, &pname);
    {
        char tl[160];
        snprintf(tl, sizeof tl, "tile 0x%03X of %s", tile, tname);
        if (dbg_text_w(tl, 1) > 200) snprintf(tl, sizeof tl, "tile 0x%03X", tile);
        dbg_text(&scr, x0, y, 1, C_DIM, tl);
    }
    y += 14;
    if (tidx < tts->ntiles) {
        uint8_t *px = tts->pix + (size_t)tidx * 64;
        int held = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK) != 0, uses = 0;
        for (i = 0; i < 64; i++) {
            int cx = x0 + (i & 7) * 22, cy = y + (i >> 3) * 22;
            uint32_t c = px[i] ? pts->pal[pal][px[i]] | 0xFF000000u : (((i & 7) + (i >> 3)) & 1 ? RGB(60, 60, 66) : RGB(80, 80, 88));
            dbg_fill(&scr, cx, cy, 21, 21, c);
            if (inside(cx, cy, 22, 22)) {
                dbg_frame(&scr, cx - 1, cy - 1, 23, 23, C_HOT);
                if (clicked) { clicked = 0; push_ts_undo(tname); ts_stroke = 1; }
                if (ts_stroke && held && px[i] != ts_color) { px[i] = (uint8_t)ts_color; ts_changed(tname); }
                if (rclicked) { rclicked = 0; ts_color = px[i]; }
            }
        }
        if (!held) ts_stroke = 0;
        for (k = 0; k < (int)M->pri.nmeta * 8; k++) if ((M->pri.meta[k] & 0x3FF) == tile) uses++;
        for (k = 0; k < (int)M->sec.nmeta * 8; k++) if ((M->sec.meta[k] & 0x3FF) == tile) uses++;
        dbg_text(&scr, x0, y + 182, 1, C_DIM, "left: paint with the colour, right: pick it");
        dbg_textf(&scr, x0, y + 196, 1, uses > 1 ? C_WARN : C_DIM, "used %d time%s in these tilesets%s", uses, uses == 1 ? "" : "s",
                  uses > 1 ? " - 'own copy' first to change only this one" : "");
    }
    /* the palette: 16 colours; the selected one is painted and can be edited */
    x = x0 + 210;
    dbg_textf(&scr, x, y - 14, 1, C_DIM, "palette %u of %s", pal, pname);
    for (i = 0; i < 16; i++) {
        int cx = x + (i & 7) * 34, cy = y + (i >> 3) * 34;
        dbg_fill(&scr, cx, cy, 30, 30, i ? pts->pal[pal][i] | 0xFF000000u : RGB(70, 70, 78));
        if (!i) dbg_text(&scr, cx + 3, cy + 11, 1, C_DIM, "none");
        if (i == ts_color) { dbg_frame(&scr, cx - 2, cy - 2, 34, 34, RGB(255, 255, 255)); dbg_frame(&scr, cx - 3, cy - 3, 36, 36, RGB(0, 0, 0)); }
        if (clicked && inside(cx, cy, 30, 30)) { clicked = 0; ts_color = i; }
    }
    {
        uint32_t c = pts->pal[pal][ts_color];
        snprintf(buf, sizeof buf, "#%02x%02x%02x", (unsigned)(c & 0xFF), (unsigned)(c >> 8 & 0xFF), (unsigned)(c >> 16 & 0xFF));
        dbg_textf(&scr, x, y + 76, 1, C_DIM, "colour %d", ts_color);
        if (ts_color) ts_field(x + 60, y + 72, 120, "P:col", buf);
    }
    draw_anims(x0, y + 220);
}

static void draw_tset_panel(void)
{
    int top = TOP_H + 36, bottom = fbh - BOT_H, i, n, x, y;
    unsigned hover = 0xFFFF;
    if (button(fbw - RIGHT_W + 10, TOP_H + 6, 130, 22, "Metatiles", ts_tab == 0)) { ts_tab = 0; ts_scroll = 0; }
    if (button(fbw - RIGHT_W + 146, TOP_H + 6, 130, 22, "Tiles", ts_tab == 1)) { ts_tab = 1; ts_scroll = 0; }
    if (ts_tab == 0) {                                         /* metatiles: primary, then secondary */
        n = (int)(M->pri.nmeta + M->sec.nmeta);
        for (i = 0; i < n; i++) {
            unsigned id = i < (int)M->pri.nmeta ? (unsigned)i : (unsigned)M->prim_meta + (unsigned)i - M->pri.nmeta;
            x = PAL_X + (i % 8) * 33; y = top + (i / 8) * 33 - ts_scroll;
            if (y < top || y + 32 > bottom - 16) continue;
            draw_metatile(&scr, M, id, x, y, 2);
            if (id == ts_meta) dbg_frame(&scr, x - 1, y - 1, 34, 34, C_HOT);
            if (inside(x, y, 32, 32)) {
                hover = id;
                if (clicked) { clicked = 0; ts_meta = id; stamp[0] = (uint16_t)id; stamp_w = stamp_h = 1; stamp_full = 0; }
            }
        }
    } else {                                                   /* tiles in the slot's palette; a click puts one into the slot */
        uint16_t *e = ts_entry_ptr();
        unsigned pal = e ? *e >> 12 : 0;
        n = (int)(M->pri.ntiles + M->sec.ntiles);
        for (i = 0; i < n; i++) {
            unsigned t = i < (int)M->pri.ntiles ? (unsigned)i : (unsigned)M->prim_tiles + (unsigned)i - M->pri.ntiles;
            x = PAL_X + (i % 16) * 16; y = top + (i / 16) * 16 - ts_scroll;
            if (y < top || y + 16 > bottom - 16) continue;
            dbg_fill(&scr, x, y, 16, 16, RGB(60, 60, 66));
            draw_tile8(&scr, M, t | pal << 12, x, y, 2);
            if (e && t == (*e & 0x3FFu)) dbg_frame(&scr, x, y, 16, 16, C_HOT);
            if (inside(x, y, 16, 16)) {
                hover = t;
                if (clicked && e) { clicked = 0; ts_set_entry((uint16_t)((*e & 0xFC00) | t)); }
            }
        }
    }
    dbg_fill(&scr, fbw - RIGHT_W, bottom - 16, RIGHT_W, 16, C_PANEL);
    if (hover != 0xFFFF) dbg_textf(&scr, fbw - RIGHT_W + 14, bottom - 14, 1, C_TEXT, "%s 0x%03X", ts_tab ? "tile" : "metatile", hover);
    else dbg_text(&scr, fbw - RIGHT_W + 14, bottom - 14, 1, C_DIM, "wheel scrolls");
}

static int open_label(const char *label);
static void new_event_script(void);

static void draw_events_panel(void)
{
    const char *const *order = sel_kind < 0 ? order_head : kind_order[sel_kind];
    int x0 = fbw - RIGHT_W + 10, y = TOP_H + 8, t, k, i;
    for (k = 0; k < NKIND; k++) {
        char lab[16];
        static const char *const shortname[NKIND] = { "Obj", "Warp", "Sign", "Trig" };
        snprintf(lab, sizeof lab, "+%s", shortname[k]);
        if (button(x0 + k * 68, y, 64, 22, lab, 0)) ev_add(k);
    }
    y += 30;
    if (sel_kind >= 0) {
        dbg_textf(&scr, x0, y + 4, S, kind_col[sel_kind], "%s %d", kind_name[sel_kind], sel_idx);
        if (button(fbw - 84, y, 74, 22, "Delete", 0)) { ev_delete(); return; }
        y += 26;
        if (sel_kind == K_WARP && button(x0, y, RIGHT_W - 20, 22, "go to target (Enter)", 0)) { follow_warp(); return; }
        if (sel_kind == K_WARP) y += 26;
        if (sel_kind == K_OBJ || sel_kind == K_SIGN || sel_kind == K_TRIG) {
            char sc[160];
            int l = push_props();
            t_str(l, "script", sc, sizeof sc);
            lua_pop(L, 1);
            if (sc[0] && button(x0, y, RIGHT_W - 20, 22, "edit script", 0)) { open_label(sc); return; }
            if (!sc[0] && button(x0, y, RIGHT_W - 20, 22, "new script", 0)) { new_event_script(); return; }
            y += 26;
        }
        if (sel_kind == K_CONN) {
            if (button(x0, y, 128, 22, "open map", 0)) { follow_connection(); return; }
            if (button(x0 + 136, y, RIGHT_W - 156, 22, "way back", 0)) mirror_connection();
            y += 26;
        }
    } else dbg_text(&scr, x0, y + 4, S, C_TEXT, "map header");
    y += 28;
    t = push_props();
    for (i = 0; order[i]; i++) {
        char val[256];
        int ro = sel_kind < 0 && i < 4;                       /* id, group, num, layout */
        lua_getfield(L, t, order[i]);
        if (lua_isnil(L, -1) && strcmp(order[i], "script") && strcmp(order[i], "map_scripts")) { lua_pop(L, 1); continue; }
        value_text(lua_gettop(L), val, sizeof val);
        lua_pop(L, 1);
        y = prop_row(y, order[i], order[i], val, ro);
    }
    lua_pop(L, 1);
    if (sel_kind < 0) {                                        /* the layout, and the connections */
        Layout *l = maps[cur].lay;
        char v[120];
        int n;
        y += 6;
        snprintf(v, sizeof v, "%d", l->w); y = prop_row(y, "L:width", "width", v, 0);
        snprintf(v, sizeof v, "%d", l->h); y = prop_row(y, "L:height", "height", v, 0);
        snprintf(v, sizeof v, "%d", l->bw); y = prop_row(y, "L:border_width", "border_width", v, 0);
        snprintf(v, sizeof v, "%d", l->bh); y = prop_row(y, "L:border_height", "border_height", v, 0);
        y = prop_row(y, "L:primary", "primary", l->pri, 1);
        y = prop_row(y, "L:secondary", "secondary", l->sec, 1);
        y += 6;
        if (y + 24 < fbh - BOT_H) {
            dbg_text(&scr, x0, y + 5, S, C_TEXT, "connections");
            if (button(fbw - 84, y, 74, 22, "+Conn", 0)) { ev_add(K_CONN); return; }
            y += 26;
        }
        n = list_len(K_CONN);
        for (i = 1; i <= n && y + ROW <= fbh - BOT_H; i++) {
            char dir[16], id[96];
            int c = push_list(K_CONN);
            lua_rawgeti(L, c, i);
            t_str(c + 1, "dir", dir, sizeof dir); t_str(c + 1, "map", id, sizeof id);
            snprintf(v, sizeof v, "%s %+d", id + (strncmp(id, "MAP_", 4) ? 0 : 4), t_int(c + 1, "offset", 0));
            lua_pop(L, 2);
            if (inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, ROW, C_BTN_HOT);
            dbg_text(&scr, x0, y + 3, 1, C_DIM, dir);
            text_clip(x0 + 60, y + 3, RIGHT_W - 72, C_TEXT, v);
            if (clicked && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) { clicked = 0; sel_kind = K_CONN; sel_idx = i; }
            y += ROW;
        }
    }
    y += 10;
    if (y + 40 < fbh - BOT_H) {
        dbg_text(&scr, x0, y, 1, C_DIM, "click a value to edit it: Enter keeps,");
        dbg_text(&scr, x0, y + 10, 1, C_DIM, "Esc drops. Drag events on the map; Del");
        dbg_text(&scr, x0, y + 20, 1, C_DIM, "removes one. New events go to the cursor.");
    }
}

static Doc *doc_open(const char *rel)
{
    int i;
    uint8_t *src;
    size_t len;
    for (i = 0; i < ndocs; i++) if (!strcmp(docs[i].rel, rel)) { curdoc = i; return &docs[i]; }
    if (ndocs == 64 || !(src = pack_read(W.pack, rel, &len))) { say(C_WARN, "cannot open %s", rel); return NULL; }
    memset(&docs[ndocs], 0, sizeof docs[ndocs]);
    snprintf(docs[ndocs].rel, sizeof docs[ndocs].rel, "%s", rel);
    doc_set_text(&docs[ndocs], (const char *)src, len);
    free(src);
    curdoc = ndocs;
    return &docs[ndocs++];
}

/* undo: the whole text before an edit; typing of one kind within a second is one step */
static void doc_mark(Doc *d, int kind)
{
    Uint32 now = SDL_GetTicks();
    d->gen++;
    if (kind != d->last_kind || now - d->last_edit > 1000 || kind == 0) {
        if (d->nundo == 64) { free(d->undo[0]); memmove(d->undo, d->undo + 1, 63 * sizeof *d->undo); d->nundo--; }
        d->undo[d->nundo++] = doc_text(d, NULL);
    }
    d->last_kind = kind; d->last_edit = now;
    d->dirty = 1;
}

static void doc_undo(Doc *d)
{
    char *t;
    if (!d->nundo) { say(C_DIM, "nothing to undo"); return; }
    t = d->undo[--d->nundo];
    doc_set_text(d, t, strlen(t));
    free(t);
    if (d->cy >= d->n) d->cy = d->n - 1;
    if (d->cx > (int)strlen(d->ln[d->cy])) d->cx = (int)strlen(d->ln[d->cy]);
    d->dirty = 1; d->last_kind = -1;
}

static void doc_insert(Doc *d, const char *t)                  /* t may hold newlines */
{
    for (; *t; ) {
        const char *nl = strchr(t, '\n');
        size_t n = nl ? (size_t)(nl - t) : strlen(t), l = strlen(d->ln[d->cy]);
        char *s = malloc(l + n + 1);
        memcpy(s, d->ln[d->cy], (size_t)d->cx); memcpy(s + d->cx, t, n); memcpy(s + d->cx + n, d->ln[d->cy] + d->cx, l - (size_t)d->cx + 1);
        free(d->ln[d->cy]); d->ln[d->cy] = s; d->cx += (int)n;
        t += n;
        if (*t == '\n') {                                      /* split the line */
            size_t rl = strlen(d->ln[d->cy] + d->cx);
            char *rest = malloc(rl + 1);
            memcpy(rest, d->ln[d->cy] + d->cx, rl + 1);
            d->ln[d->cy][d->cx] = 0;
            if (d->n == d->cap) { d->cap = d->cap ? d->cap * 2 : 256; d->ln = realloc(d->ln, (size_t)d->cap * sizeof *d->ln); }
            memmove(&d->ln[d->cy + 2], &d->ln[d->cy + 1], (size_t)(d->n - d->cy - 1) * sizeof *d->ln);
            d->ln[d->cy + 1] = rest; d->n++;
            d->cy++; d->cx = 0;
            t++;
        }
    }
}

static int utf8_prev(const char *s, int i) { if (i > 0) i--; while (i > 0 && (s[i] & 0xC0) == 0x80) i--; return i; }
static int utf8_next(const char *s, int i) { if (s[i]) i++; while (s[i] && (s[i] & 0xC0) == 0x80) i++; return i; }
static int col_of(const char *s, int byte) { int c = 0, i = 0; while (i < byte && s[i]) { i = utf8_next(s, i); c++; } return c; }
static int byte_of(const char *s, int col) { int i = 0; while (col-- > 0 && s[i]) i = utf8_next(s, i); return i; }

static void doc_backspace(Doc *d)
{
    if (d->cx > 0) {
        int p = utf8_prev(d->ln[d->cy], d->cx);
        memmove(d->ln[d->cy] + p, d->ln[d->cy] + d->cx, strlen(d->ln[d->cy] + d->cx) + 1);
        d->cx = p;
    } else if (d->cy > 0) {                                     /* join with the line above */
        size_t a = strlen(d->ln[d->cy - 1]), b = strlen(d->ln[d->cy]);
        char *s = realloc(d->ln[d->cy - 1], a + b + 1);
        memcpy(s + a, d->ln[d->cy], b + 1);
        d->ln[d->cy - 1] = s;
        free(d->ln[d->cy]);
        memmove(&d->ln[d->cy], &d->ln[d->cy + 1], (size_t)(d->n - d->cy - 1) * sizeof *d->ln);
        d->n--; d->cy--; d->cx = (int)a;
    }
}

static void doc_delete(Doc *d)
{
    if (d->ln[d->cy][d->cx]) { d->cx = utf8_next(d->ln[d->cy], d->cx); doc_backspace(d); }
    else if (d->cy < d->n - 1) { d->cy++; d->cx = 0; doc_backspace(d); }
}

static void doc_show_cursor(Doc *d)
{
    int rows = vh() / 18 - 1, cols = (vw() - 60) / 12 - 1, c = col_of(d->ln[d->cy], d->cx);
    if (d->cy < d->top) d->top = d->cy;
    if (d->cy >= d->top + rows) d->top = d->cy - rows + 1;
    if (c < d->left) d->left = c;
    if (c >= d->left + cols) d->left = c - cols + 1;
}

static int doc_goto_label(Doc *d, const char *label)
{
    char pat[160];
    int i;
    snprintf(pat, sizeof pat, "label \"%s\"", label);
    for (i = 0; i < d->n; i++)
        if (!strncmp(d->ln[i], pat, strlen(pat))) { d->cy = i; d->cx = 0; d->top = i > 3 ? i - 3 : 0; return 0; }
    return -1;
}

static int doc_find(Doc *d, const char *what, int from_next)
{
    int i, k;
    if (!what[0]) return -1;
    for (k = 0; k <= d->n; k++) {
        int line = (d->cy + k) % d->n;
        const char *s = d->ln[line] + (k == 0 ? (from_next ? utf8_next(d->ln[line], d->cx) : d->cx) : 0), *hit;
        if (k == 0 && s > d->ln[line] + strlen(d->ln[line])) continue;
        if ((hit = strstr(s, what))) { d->cy = line; d->cx = (int)(hit - d->ln[line]); doc_show_cursor(d); return 0; }
    }
    (void)i;
    return -1;
}

static int text_mode(void) { return mode == MODE_SCRIPT || mode == MODE_FILES; }
static Doc *cur_doc(void) { return text_mode() && curdoc >= 0 ? &docs[curdoc] : NULL; }

/* the script file of the current map */
static void open_map_script(void)
{
    char rel[200];
    snprintf(rel, sizeof rel, "scripts/maps/%.96s.lua", maps[cur].id);
    if (!doc_open(rel)) curdoc = -1;
}

/* opens the file that defines label (this map's first, then all script files) at the label */
static int open_label(const char *label)
{
    char rel[200];
    uint8_t *idx;
    size_t len;
    int t, n, i;
    Doc *d;
    snprintf(rel, sizeof rel, "scripts/maps/%.96s.lua", maps[cur].id);
    if ((d = doc_open(rel)) && !doc_goto_label(d, label)) { mode = MODE_SCRIPT; return 0; }
    if (!(idx = pack_read(W.pack, "scripts/index.lua", &len))) return -1;
    if (lua_table_from((const char *)idx, len, "index")) { free(idx); return -1; }
    free(idx);
    t = lua_gettop(L); n = (int)lua_rawlen(L, t);
    for (i = 1; i <= n; i++) {
        char pat[160];
        uint8_t *src;
        lua_rawgeti(L, t, i);
        snprintf(rel, sizeof rel, "scripts/%s", lua_tostring(L, -1) ? lua_tostring(L, -1) : "");
        lua_pop(L, 1);
        snprintf(pat, sizeof pat, "label \"%.150s\"", label);
        if (!(src = pack_read(W.pack, rel, &len))) continue;
        src = realloc(src, len + 1); src[len] = 0;
        if (strstr((const char *)src, pat)) {
            free(src); lua_pop(L, 1);
            if ((d = doc_open(rel)) && !doc_goto_label(d, label)) { mode = MODE_SCRIPT; return 0; }
            return -1;
        }
        free(src);
    }
    lua_pop(L, 1);
    say(C_WARN, "label %s is not in the script files", label);
    return -1;
}

/* "Name" for MAP_SOME_NAME: SomeName */
static void camel(const char *id, char *out, size_t n)
{
    size_t k = 0;
    int up = 1;
    for (id += strncmp(id, "MAP_", 4) ? 0 : 4; *id && k + 1 < n; id++) {
        if (*id == '_') { up = 1; continue; }
        out[k++] = up ? (char)toupper((unsigned char)*id) : (char)tolower((unsigned char)*id);
        up = isdigit((unsigned char)*id) != 0;
    }
    out[k] = 0;
}

/* a new script for the selected event: a label in the map's script file, set as the event's script */
static void new_event_script(void)
{
    char name[160], base[96], block[512];
    Doc *d;
    int k, l;
    if (sel_kind < 0 || sel_kind == K_WARP || sel_kind == K_CONN) return;
    open_map_script();
    if (curdoc < 0) return;
    d = &docs[curdoc];
    camel(maps[cur].id, base, sizeof base);
    for (k = 1; ; k++) {
        snprintf(name, sizeof name, "%s_EventScript_New%d", base, k);
        if (doc_goto_label(d, name)) break;
    }
    if (sel_kind == K_OBJ) snprintf(block, sizeof block, "\nlabel \"%s\"\nmsgbox(\"Hallo!\", MSGBOX_NPC)\nend_()\n", name);
    else if (sel_kind == K_SIGN) snprintf(block, sizeof block, "\nlabel \"%s\"\nmsgbox(\"Ein Schild.\", MSGBOX_SIGN)\nend_()\n", name);
    else snprintf(block, sizeof block, "\nlabel \"%s\"\nlockall()\nmsgbox(\"...\", MSGBOX_DEFAULT)\nreleaseall()\nend_()\n", name);
    doc_mark(d, 0);
    d->cy = d->n - 1; d->cx = (int)strlen(d->ln[d->cy]);
    if (d->cx) doc_insert(d, "\n");
    doc_insert(d, block + 1);
    doc_goto_label(d, name);
    push_undo(0);
    l = push_props();
    lua_pushstring(L, name); lua_setfield(L, l, "script");
    lua_pop(L, 1);
    maps[cur].dirty = 1;
    mode = MODE_SCRIPT;
    say(C_DIM, "new script %s: edit it, Ctrl+S saves", name);
}

/* Lua syntax of the changed files; on an error: no saving, the cursor goes there */
static int docs_check_syntax(void)
{
    int i;
    for (i = 0; i < ndocs; i++)
        if (docs[i].dirty) {
            size_t len;
            char *t = doc_text(&docs[i], &len);
            int bad = luaL_loadbufferx(L, t, len, docs[i].rel, "t") != LUA_OK;
            free(t);
            if (bad) {
                const char *m = lua_tostring(L, -1), *c = m ? strchr(m, ':') : NULL;
                int line = c ? atoi(c + 1) : 0;
                say(C_WARN, "%s", m ? m : "syntax error");
                lua_pop(L, 1);
                curdoc = i; mode = strncmp(docs[i].rel, "scripts/maps/", 13) ? MODE_FILES : MODE_SCRIPT;
                if (line > 0 && line <= docs[i].n) { docs[i].cy = line - 1; docs[i].cx = 0; doc_show_cursor(&docs[i]); }
                return -1;
            }
            lua_pop(L, 1);
        }
    return 0;
}

/* the pack put together like the game does it (another process): the first script error, if any */
static int check_pack(void)
{
    char cmd[2600], line[512], first[300] = "";
    FILE *f;
    int errors = 0;
    if (save_all()) return -1;
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "\"\"%s\" \"%s\" --check 2>&1\"", self_path, pack_path);
    f = _popen(cmd, "r");
#else
    snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" --check 2>&1", self_path, pack_path);
    f = popen(cmd, "r");
#endif
    if (!f) { say(C_WARN, "cannot run the check"); return -1; }
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "pack:", 5) && !strstr(line, "problems in the scripts") && !strstr(line, "(see the log)")) {
            const char *t = line + 6;
            if (!strncmp(t, "[string \"", 9)) {                /* [string "scripts/x.lua"]:12: ... -> scripts/x.lua:12: ... */
                const char *q = strchr(t + 9, '"');
                if (q && q[1] == ']') { if (!errors++) snprintf(first, sizeof first, "%.*s%.200s", (int)(q - t - 9), t + 9, q + 2); continue; }
            }
            if (!errors++) snprintf(first, sizeof first, "%.290s", t);
        }
#ifdef _WIN32
    _pclose(f);
#else
    pclose(f);
#endif
    if (!errors) { say(RGB(120, 230, 120), "check: the pack boots, the scripts assemble"); return 0; }
    { char *nl = strchr(first, '\n'); if (nl) *nl = 0; }
    say(C_WARN, "%d error%s: %s", errors, errors == 1 ? "" : "s", first);
    {                                                          /* "scripts/maps/X.lua:12: ..." -> there */
        char rel[200];
        int ln = 0;
        if (sscanf(first, "%199[^:]:%d", rel, &ln) == 2 && strstr(rel, ".lua")) {
            Doc *d = doc_open(rel);
            if (d && ln > 0 && ln <= d->n) { d->cy = ln - 1; d->cx = 0; doc_show_cursor(d); mode = strncmp(rel, "scripts/maps/", 13) ? MODE_FILES : MODE_SCRIPT; }
        }
    }
    return errors;
}

static void draw_doc_view(void)
{
    Doc *d = cur_doc();
    int x0 = LEFT_W, y0 = TOP_H, rows, r;
    dbg_fill(&scr, x0, y0, vw(), vh(), RGB(24, 26, 32));
    if (!d) { dbg_text(&scr, x0 + 20, y0 + 20, S, C_DIM, mode == MODE_SCRIPT ? "this map has no script file" : "choose a file on the right"); return; }
    rows = vh() / 18;
    dbg_fill(&scr, x0, y0, 56, vh(), RGB(32, 34, 42));
    for (r = 0; r < rows && d->top + r < d->n; r++) {
        int ln = d->top + r, y = y0 + 4 + r * 18, x = x0 + 60, col = 0, in_str = 0;
        const char *s = d->ln[ln], *p = s;
        uint32_t str_col = RGB(240, 190, 120), base = !strncmp(s, "--", 2) ? C_DIM : !strncmp(s, "label ", 6) ? RGB(120, 200, 255) : C_TEXT;
        dbg_textf(&scr, x0 + 4, y, S, ln == d->cy ? C_TEXT : RGB(90, 94, 108), "%4d", ln + 1);
        if (ln == d->cy) dbg_fill(&scr, x0 + 56, y - 3, vw() - 56, 18, RGB(32, 36, 48));
        while (*p) {
            const char *q = p;
            char ch[8];
            unsigned cp = dbg_utf8(&p);
            size_t n = (size_t)(p - q);
            int quote = cp == '"' && (q == s || q[-1] != '\\');
            if (col >= d->left && x + 12 <= x0 + vw()) {
                memcpy(ch, q, n); ch[n] = 0;
                dbg_text(&scr, x, y, S, (in_str || quote) && base != C_DIM ? str_col : base, ch);
                x += 12;
            }
            if (quote) in_str = !in_str;
            col++;
        }
        if (ln == d->cy) {                                     /* the cursor */
            int cc = col_of(s, d->cx) - d->left;
            if (cc >= 0) dbg_fill(&scr, x0 + 60 + cc * 12 - 1, y - 2, 2, 16, RGB(255, 255, 255));
        }
    }
}

static void text_clip_tail(int x, int y, int maxw, uint32_t col, const char *t);

static void draw_text_panel(void)
{
    Doc *d = cur_doc();
    int x0 = fbw - RIGHT_W + 10, y = TOP_H + 8, i;
    if (button(x0, y, 86, 22, "Check", 0)) check_pack();
    if (button(x0 + 92, y, 86, 22, "Find", 0)) { modal = MODAL_FIND; snprintf(modal_title, sizeof modal_title, "find (F3: again)"); snprintf(modal_buf, sizeof modal_buf, "%s", find_text); SDL_StartTextInput(); }
    if (d && button(x0 + 184, y, 86, 22, "Undo", 0)) doc_undo(d);
    y += 30;
    if (d) { text_clip_tail(x0, y, RIGHT_W - 20, d->dirty ? C_WARN : C_DIM, d->rel); y += 22; }
    if (mode == MODE_SCRIPT) {                                 /* the labels of the file */
        dbg_text(&scr, x0, y, 1, C_DIM, "labels (click to go there)"); y += 14;
        for (i = 0; d && i < d->n && y + ROW <= fbh - BOT_H; i++)
            if (!strncmp(d->ln[i], "label \"", 7)) {
                char name[160];
                const char *e = strchr(d->ln[i] + 7, '"');
                snprintf(name, sizeof name, "%.*s", e ? (int)(e - d->ln[i] - 7) : 0, d->ln[i] + 7);
                if (i == d->cy) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, ROW, C_HOT);
                else if (inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, ROW, C_BTN_HOT);
                text_clip_tail(x0, y + 5, RIGHT_W - 20, C_TEXT, name);
                if (clicked && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) { clicked = 0; d->cy = i; d->cx = 0; d->top = i > 3 ? i - 3 : 0; }
                y += 16;
            }
    } else {                                                   /* the data and text files of the pack */
        int n = pack_file_count(W.pack), row = 0;
        dbg_text(&scr, x0, y, 1, C_DIM, "files (wheel scrolls)"); y += 14;
        if (inside(fbw - RIGHT_W, y, RIGHT_W, fbh - BOT_H - y) && rclicked) rclicked = 0;
        for (i = 0; i < n; i++) {
            const char *f = pack_file_name(W.pack, i);
            size_t l = f ? strlen(f) : 0;
            if (!f || l < 5 || strcmp(f + l - 4, ".lua") || !(!strncmp(f, "data/", 5) || !strncmp(f, "text/", 5) ||
                (!strncmp(f, "scripts/", 8) && strncmp(f, "scripts/maps/", 13)) || !strcmp(f, "manifest.lua"))) continue;
            if (row++ < files_scroll) continue;
            if (y + 16 > fbh - BOT_H) break;
            if (curdoc >= 0 && !strcmp(docs[curdoc].rel, f)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, 16, C_HOT);
            else if (inside(fbw - RIGHT_W, y, RIGHT_W, 16)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, 16, C_BTN_HOT);
            text_clip(x0, y + 4, RIGHT_W - 20, C_TEXT, f);
            if (clicked && inside(fbw - RIGHT_W, y, RIGHT_W, 16)) { clicked = 0; doc_open(f); }
            y += 16;
        }
    }
}

/* keys in a text file; 1 when used */
static int doc_key(SDL_Keysym k)
{
    Doc *d = cur_doc();
    int ctrl = (k.mod & KMOD_CTRL) != 0, rows = vh() / 18 - 1;
    if (!d) return 0;
    switch (k.sym) {
    case SDLK_LEFT: if (d->cx > 0) d->cx = utf8_prev(d->ln[d->cy], d->cx); else if (d->cy > 0) { d->cy--; d->cx = (int)strlen(d->ln[d->cy]); } break;
    case SDLK_RIGHT: if (d->ln[d->cy][d->cx]) d->cx = utf8_next(d->ln[d->cy], d->cx); else if (d->cy < d->n - 1) { d->cy++; d->cx = 0; } break;
    case SDLK_UP: case SDLK_DOWN: case SDLK_PAGEUP: case SDLK_PAGEDOWN: {
        int c = col_of(d->ln[d->cy], d->cx);
        d->cy += k.sym == SDLK_UP ? -1 : k.sym == SDLK_DOWN ? 1 : k.sym == SDLK_PAGEUP ? -rows : rows;
        if (d->cy < 0) d->cy = 0;
        if (d->cy >= d->n) d->cy = d->n - 1;
        d->cx = byte_of(d->ln[d->cy], c);
        break;
    }
    case SDLK_HOME: if (ctrl) d->cy = 0; d->cx = 0; break;
    case SDLK_END: if (ctrl) d->cy = d->n - 1; d->cx = (int)strlen(d->ln[d->cy]); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: {
        char ind[64];
        int i = 0;
        while (d->ln[d->cy][i] == ' ' && i < 60) { ind[i] = ' '; i++; }
        ind[i] = 0;
        doc_mark(d, 2); doc_insert(d, "\n"); doc_insert(d, ind);
        break;
    }
    case SDLK_BACKSPACE: doc_mark(d, 3); doc_backspace(d); break;
    case SDLK_DELETE: doc_mark(d, 3); doc_delete(d); break;
    case SDLK_TAB: doc_mark(d, 1); doc_insert(d, "  "); break;
    case SDLK_F3: doc_find(d, find_text, 1); break;
    default:
        if (ctrl && k.sym == SDLK_z) doc_undo(d);
        else if (ctrl && k.sym == SDLK_f) { modal = MODAL_FIND; snprintf(modal_title, sizeof modal_title, "find (F3: again)"); snprintf(modal_buf, sizeof modal_buf, "%s", find_text); SDL_StartTextInput(); }
        else if (ctrl && k.sym == SDLK_v) { char *c = SDL_GetClipboardText(); if (c && *c) { doc_mark(d, 0); doc_insert(d, c); } SDL_free(c); }
        else if (ctrl && (k.sym == SDLK_c || k.sym == SDLK_x)) {        /* no selection: the line */
            char *c = malloc(strlen(d->ln[d->cy]) + 2);
            sprintf(c, "%s\n", d->ln[d->cy]);
            SDL_SetClipboardText(c); free(c);
            if (k.sym == SDLK_x && d->n > 1) {
                doc_mark(d, 0);
                free(d->ln[d->cy]);
                memmove(&d->ln[d->cy], &d->ln[d->cy + 1], (size_t)(d->n - d->cy - 1) * sizeof *d->ln);
                d->n--; if (d->cy >= d->n) d->cy = d->n - 1; d->cx = 0;
            }
        } else return 0;
    }
    doc_show_cursor(d);
    return 1;
}

static void doc_click(void)
{
    Doc *d = cur_doc();
    int r, c;
    if (!d) return;
    r = d->top + (my - TOP_H - 4 + 3) / 18; c = d->left + (mx - LEFT_W - 60 + 6) / 12;
    if (r < 0) r = 0;
    if (r >= d->n) r = d->n - 1;
    if (c < 0) c = 0;
    d->cy = r; d->cx = byte_of(d->ln[r], c);
}

/* ---- the map view ---------------------------------------------------------------------------------- */
static void blit_map(void)
{
    int x0 = LEFT_W, y0 = TOP_H, x1 = fbw - RIGHT_W, y1 = fbh - BOT_H, x, y;
    dbg_fill(&scr, x0, y0, x1 - x0, y1 - y0, C_BG);
    int ox = vx - MARGIN * 16 * zoom, oy = vy - MARGIN * 16 * zoom;     /* the image's top left on screen */
    for (y = y0 > oy ? y0 : oy; y < y1 && y < oy + mapimg_h * zoom; y++) {
        const uint32_t *src = mapimg + (size_t)((y - oy) / zoom) * mapimg_w;
        uint32_t *dst = fb + (size_t)y * fbw;
        for (x = x0 > ox ? x0 : ox; x < x1 && x < ox + mapimg_w * zoom; x++) dst[x] = src[(x - ox) / zoom];
    }
}

static void draw_sprite(const Sprite *s, int bx, int by)
{
    int sx = vx + (bx * 16 + 8) * zoom - s->w * zoom / 2, sy = vy + (by * 16 + 16) * zoom - s->h * zoom, x, y, i, j;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint8_t c = s->frame[0][y * s->w + x];
            if (!c) continue;
            for (j = 0; j < zoom; j++) for (i = 0; i < zoom; i++) {
                int X = sx + x * zoom + i, Y = sy + y * zoom + j;
                if (X >= LEFT_W && Y >= TOP_H && X < fbw - RIGHT_W && Y < fbh - BOT_H) fb[Y * fbw + X] = s->pal[c] | 0xFF000000u;
            }
        }
}

static void clip_view(Surf *s)
{
    s->px = fb + (size_t)TOP_H * fbw + LEFT_W; s->w = vw(); s->h = vh(); s->stride = fbw;
}

static void draw_events(void)
{
    Surf v;
    int k, i, x, y, b = 16 * zoom;
    clip_view(&v);
    for (k = NKIND - 1; k >= 0; k--) {
        int n = list_len(k);
        for (i = 1; i <= n; i++) {
            int gfx = 0, rx, ry, l;
            if (!ev_pos(k, i, &x, &y)) continue;
            rx = vx - LEFT_W + x * b; ry = vy - TOP_H + y * b;
            if (k == K_OBJ) {
                l = push_list(k); lua_rawgeti(L, l, i); gfx = t_int(lua_gettop(L), "gfx", 0); lua_pop(L, 2);
                if (gfx >= 0 && gfx < 256 && gfx < world_object_gfx_count(&W)) {
                    if (!sprites[gfx].loaded) { world_object_gfx(&W, (unsigned)gfx, &sprites[gfx]); sprites[gfx].loaded = 1; }
                    if (sprites[gfx].ok && sprites[gfx].nframes) draw_sprite(&sprites[gfx], x, y);
                }
            }
            if (mode == MODE_EVENTS || k == K_OBJ) {
                dbg_blend(&v, rx, ry, b, b, kind_col[k], mode == MODE_EVENTS ? 60 : 0);
                dbg_frame(&v, rx, ry, b, b, kind_col[k]);
                if (zoom >= 2 && k != K_OBJ) dbg_text_shadow(&v, rx + 3, ry + 3, 1, kind_col[k], k == K_WARP ? "W" : k == K_SIGN ? "S" : "T");
            }
            if (k == sel_kind && i == sel_idx) { dbg_frame(&v, rx - 2, ry - 2, b + 4, b + 4, RGB(255, 255, 255)); dbg_frame(&v, rx - 1, ry - 1, b + 2, b + 2, RGB(0, 0, 0)); }
        }
    }
}

static void draw_overlays(void)
{
    Surf v;
    int x, y, b = 16 * zoom;
    clip_view(&v);
    if (mode == MODE_PERM)
        for (y = 0; y < M->h; y++)
            for (x = 0; x < M->w; x++) {
                uint16_t g = M->grid[y * M->w + x];
                int rx = vx - LEFT_W + x * b, ry = vy - TOP_H + y * b, coll = (g >> 10) & 3, elev = g >> 12;
                if (rx + b < 0 || ry + b < 0 || rx >= v.w || ry >= v.h) continue;
                dbg_blend(&v, rx, ry, b, b, coll ? RGB(220, 30, 30) : elev_col(elev), coll ? 120 : 90);
                if (zoom >= 2) { char t[4]; snprintf(t, sizeof t, "%X", elev); dbg_text_shadow(&v, rx + b / 2 - 2, ry + b / 2 - 3, 1, RGB(255, 255, 255), t); }
            }
    if (show_grid && zoom >= 2) {
        for (x = 0; x <= M->w; x++) dbg_blend(&v, vx - LEFT_W + x * b, vy - TOP_H, 1, M->h * b, RGB(0, 0, 0), 90);
        for (y = 0; y <= M->h; y++) dbg_blend(&v, vx - LEFT_W, vy - TOP_H + y * b, M->w * b, 1, RGB(0, 0, 0), 90);
    }
    draw_events();
    dbg_frame(&v, vx - LEFT_W + cursor_x * b, vy - TOP_H + cursor_y * b, b, b, RGB(255, 255, 0));
    if (hover_x >= 0) {
        int w = mode == MODE_TILES ? stamp_w : 1, h = mode == MODE_TILES ? stamp_h : 1;
        dbg_frame(&v, vx - LEFT_W + hover_x * b, vy - TOP_H + hover_y * b, w * b, h * b, RGB(255, 255, 255));
    }
    {                                                          /* the connections, clickable */
        int t, n, i;
        push_map_table(cur); t = lua_gettop(L);
        lua_getfield(L, t, "connections");
        n = lua_istable(L, -1) ? (int)lua_rawlen(L, -1) : 0;
        for (i = 1; i <= n; i++) {
            char dir[16], id[96];
            int off, lx, ly, e = lua_gettop(L);
            lua_rawgeti(L, e, i);
            t_str(e + 1, "dir", dir, sizeof dir); t_str(e + 1, "map", id, sizeof id); off = t_int(e + 1, "offset", 0);
            lua_pop(L, 1);
            lx = vx + (off > 0 ? off : 0) * b; ly = vy;
            if (!strcmp(dir, "north")) ly = vy - 22;
            else if (!strcmp(dir, "south")) ly = vy + M->h * b + 6;
            else if (!strcmp(dir, "west")) { lx = vx - dbg_text_w(id, S) - 16; ly = vy + (off > 0 ? off : 0) * b; }
            else if (!strcmp(dir, "east")) { lx = vx + M->w * b + 8; ly = vy + (off > 0 ? off : 0) * b; }
            else continue;
            if (lx < LEFT_W + 4) lx = LEFT_W + 4;
            if (ly < TOP_H + 4) ly = TOP_H + 4;
            if (ly > fbh - BOT_H - 22) ly = fbh - BOT_H - 22;
            {
                int w = dbg_text_w(id, S) + 8, hot = inside(lx, ly, w, 18);
                dbg_blend(&scr, lx, ly, w, 18, hot ? C_HOT : RGB(0, 0, 0), 180);
                dbg_text(&scr, lx + 4, ly + 2, S, RGB(255, 255, 255), id);
                if (hot && clicked) { clicked = 0; lua_pop(L, 2); open_map(find_map(id)); return; }
            }
        }
        lua_pop(L, 2);
    }
}

static void set_mode(int m)
{
    mode = m; editing = 0;
    if (m == MODE_SCRIPT && cur >= 0) open_map_script();
    if (m == MODE_DATA && ddoc < 0) data_open("data/species.lua");
    if (m == MODE_TSET && cur >= 0 && map_metatile(M, stamp[0] & 0x3FF)) ts_meta = stamp[0] & 0x3FFu;
    if (m == MODE_FILES && curdoc >= 0 && !strncmp(docs[curdoc].rel, "scripts/maps/", 13)) curdoc = -1;
}

static void draw_top(void)
{
    static const char *const names[NMODES] = { "1 Tiles", "2 Coll", "3 Events", "4 Script", "5 Files", "6 Tileset", "7 Data" };
    int i, x = 8;
    char t[400];
    dbg_fill(&scr, 0, 0, fbw, TOP_H, C_PANEL);
    dbg_fill(&scr, 0, TOP_H - 1, fbw, 1, C_LINE);
    for (i = 0; i < NMODES; i++) { int w = dbg_text_w(names[i], S) + 14; if (button(x, 6, w, 22, names[i], mode == i)) set_mode(i); x += w + 4; }
    x += 10;
    if (button(x, 6, 70, 22, "Save", 0)) save_all();
    x += 76;
    if (button(x, 6, 70, 22, "Play", 0)) play_here();
    x += 76;
    if (button(x, 6, 70, 22, "Undo", 0)) { if (cur_doc()) doc_undo(cur_doc()); else if (mode == MODE_DATA && ddoc >= 0) doc_undo(&docs[ddoc]); else undo_step(undo, &nundo, redo, &nredo); }
    x += 76;
    if (button(x, 6, 70, 22, "Redo", 0)) undo_step(redo, &nredo, undo, &nundo);
    x += 76;
    if (button(x, 6, 70, 22, "Grid", show_grid)) show_grid = !show_grid;
    x += 86;
    if (cur >= 0) {
        snprintf(t, sizeof t, "%s  %dx%d  %s  x%d%s", maps[cur].id, M->w, M->h, maps[cur].lay->name, zoom,
                 maps[cur].dirty || maps[cur].lay->dirty ? "  *" : "");
        text_clip(x, 11, fbw - x - 8, C_TEXT, t);
    }
}

static void draw_bottom(void)
{
    dbg_fill(&scr, 0, fbh - BOT_H, fbw, BOT_H, C_PANEL);
    dbg_fill(&scr, 0, fbh - BOT_H, fbw, 1, C_LINE);
    if (cur >= 0 && hover_x >= 0) {
        uint16_t g = M->grid[hover_y * M->w + hover_x];
        uint32_t a = map_attr(M, g & 0x3FF);
        const char *bn = behavior_names[a & 0x1FF];
        dbg_textf(&scr, 8, fbh - BOT_H + 5, S, C_TEXT, "%3d,%-3d  metatile %03X  coll %d  elev %X  %s  layer %d",
                  hover_x, hover_y, g & 0x3FF, (g >> 10) & 3, g >> 12, bn ? bn : "?", (a >> 29) & 3);
    }
    dbg_text(&scr, fbw - dbg_text_w(status, S) - 10, fbh - BOT_H + 5, S, status_col, status);
}

static void draw(void)
{
    scr.px = fb; scr.w = fbw; scr.h = fbh; scr.stride = fbw;
    dbg_fill(&scr, 0, 0, fbw, fbh, C_BG);
    if (text_mode()) draw_doc_view();
    else if (mode == MODE_TSET && cur >= 0) draw_tset_view();
    else if (mode == MODE_DATA) draw_data_view();
    else if (cur >= 0) { blit_map(); draw_overlays(); }
    dbg_fill(&scr, fbw - RIGHT_W, TOP_H, RIGHT_W, fbh - TOP_H - BOT_H, C_PANEL);
    if (text_mode()) draw_text_panel();
    else if (mode == MODE_TSET && cur >= 0) draw_tset_panel();
    else if (mode == MODE_DATA) draw_data_panel();
    else if (cur >= 0) {
        if (mode == MODE_TILES) draw_tiles_panel();
        else if (mode == MODE_PERM) draw_perm_panel();
        else draw_events_panel();
    }
    if (mode == MODE_DATA) draw_record_list(); else draw_map_list();
    draw_top();
    draw_bottom();
    if (modal) {
        int w = 760, h = 96, x = (fbw - w) / 2, y = fbh / 3;
        dbg_blend(&scr, 0, 0, fbw, fbh, RGB(0, 0, 0), 120);
        dbg_fill(&scr, x, y, w, h, C_PANEL);
        dbg_frame(&scr, x, y, w, h, C_HOT);
        text_clip(x + 16, y + 14, w - 32, C_TEXT, modal_title);
        dbg_fill(&scr, x + 16, y + 40, w - 32, 24, RGB(20, 22, 28));
        dbg_textf(&scr, x + 22, y + 45, S, C_TEXT, "%s_", modal_buf);
        dbg_text(&scr, x + 16, y + 74, 1, C_DIM, "Enter: OK   Esc: cancel");
    }
}

static void modal_done(void)
{
    int m = modal;
    modal = 0;
    SDL_StopTextInput();
    if (m == MODAL_NEWMAP) create_map(modal_buf);
    if (m == MODAL_EXPORT) ts_export_tiles(modal_buf);
    if (m == MODAL_IMPORT_TILES) ts_import_tiles(modal_buf);
    if (m == MODAL_IMPORT_PIC) ts_import_picture(modal_buf);
    if (m == MODAL_ANIM_EXPORT) anim_export(modal_buf);
    if (m == MODAL_ANIM_IMPORT) anim_import(modal_buf);
    if (m == MODAL_FIND && cur_doc()) {
        snprintf(find_text, sizeof find_text, "%.127s", modal_buf);
        if (doc_find(cur_doc(), find_text, 0)) say(C_WARN, "not found: %s", find_text);
    }
}

/* ---- input -------------------------------------------------------------------------------------- */
static int in_view(int x, int y) { return x >= LEFT_W && y >= TOP_H && x < fbw - RIGHT_W && y < fbh - BOT_H; }

static void block_at(int x, int y, int *bx, int *by)
{
    int px = x - vx, py = y - vy;
    *bx = px < 0 ? -1 : px / (16 * zoom); *by = py < 0 ? -1 : py / (16 * zoom);
}

static void set_zoom(int z, int ax, int ay)
{
    if (z < 1) z = 1;
    if (z > 6) z = 6;
    vx = ax - (ax - vx) * z / zoom; vy = ay - (ay - vy) * z / zoom;
    zoom = z;
}

static int dragging, painting, panning, pick_x0 = -1, pick_y0, moved_event, pan_x, pan_y;

static void pick_stamp(int x0, int y0, int x1, int y1)
{
    int t, x, y, n = 0;
    if (x1 < x0) { t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { t = y0; y0 = y1; y1 = t; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= M->w) x1 = M->w - 1;
    if (y1 >= M->h) y1 = M->h - 1;
    if (x1 < x0 || y1 < y0 || (x1 - x0 + 1) > 64 || (y1 - y0 + 1) > 64) return;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) stamp[n++] = M->grid[y * M->w + x];
    stamp_w = x1 - x0 + 1; stamp_h = y1 - y0 + 1; stamp_full = 1;
}

static void key_down(SDL_Keysym k)
{
    int ctrl = (k.mod & KMOD_CTRL) != 0;
    if (modal) {
        if (k.sym == SDLK_RETURN || k.sym == SDLK_KP_ENTER) modal_done();
        else if (k.sym == SDLK_ESCAPE) { modal = 0; SDL_StopTextInput(); }
        else if (k.sym == SDLK_BACKSPACE && modal_buf[0]) modal_buf[strlen(modal_buf) - 1] = 0;
        return;
    }
    if (editing) {
        if (k.sym == SDLK_RETURN || k.sym == SDLK_KP_ENTER) commit_edit();
        else if (k.sym == SDLK_ESCAPE) { editing = 0; SDL_StopTextInput(); }
        else if (k.sym == SDLK_BACKSPACE && edit_buf[0]) edit_buf[strlen(edit_buf) - 1] = 0;
        return;
    }
    if (filter_focus) {
        if (k.sym == SDLK_RETURN || k.sym == SDLK_ESCAPE) { filter_focus = 0; SDL_StopTextInput(); }
        else if (k.sym == SDLK_BACKSPACE && filter[0]) filter[strlen(filter) - 1] = 0;
        list_scroll = 0;
        return;
    }
    if (ctrl && k.sym >= SDLK_1 && k.sym <= SDLK_7) { set_mode((int)(k.sym - SDLK_1)); return; }
    if (ctrl && k.sym == SDLK_s) { save_all(); return; }
    if (k.sym == SDLK_F5) { play_here(); return; }
    if (k.sym == SDLK_F6) { check_pack(); return; }
    if (text_mode()) { doc_key(k); return; }                  /* typing goes to the file (SDL_TEXTINPUT) */
    if (mode == MODE_DATA) {
        if (ctrl && k.sym == SDLK_z && ddoc >= 0) doc_undo(&docs[ddoc]);
        else if (ctrl && k.sym == SDLK_f) { filter_focus = 1; SDL_StartTextInput(); }
        else if ((k.sym == SDLK_DOWN || k.sym == SDLK_UP) && droot >= 0) {
            drec += k.sym == SDLK_DOWN ? 1 : -1;
            if (drec < 0) drec = 0;
            if (drec >= dn[droot].n) drec = dn[droot].n - 1;
            dscroll = 0;
        }
        return;
    }
    if (ctrl && k.sym == SDLK_z) undo_step(undo, &nundo, redo, &nredo);
    else if (ctrl && (k.sym == SDLK_y || k.sym == SDLK_r)) undo_step(redo, &nredo, undo, &nundo);
    else if (ctrl && k.sym == SDLK_f) { filter_focus = 1; SDL_StartTextInput(); }
    else if (k.sym >= SDLK_1 && k.sym <= SDLK_7) set_mode((int)(k.sym - SDLK_1));
    else if (mode == MODE_TSET && cur >= 0 && (k.sym == SDLK_h || k.sym == SDLK_v || k.sym == SDLK_LEFTBRACKET || k.sym == SDLK_RIGHTBRACKET)) {
        uint16_t *e = ts_entry_ptr();
        unsigned p = e ? *e >> 12 : 0;
        if (!e) return;
        if (k.sym == SDLK_h) ts_set_entry((uint16_t)(*e ^ 0x400));
        else if (k.sym == SDLK_v) ts_set_entry((uint16_t)(*e ^ 0x800));
        else if (k.sym == SDLK_LEFTBRACKET && p > 0) ts_set_entry((uint16_t)((*e & 0x0FFF) | (p - 1) << 12));
        else if (k.sym == SDLK_RIGHTBRACKET && p + 1 < (unsigned)M->total_pals) ts_set_entry((uint16_t)((*e & 0x0FFF) | (p + 1) << 12));
    }
    else if (k.sym == SDLK_g) show_grid = !show_grid;
    else if (k.sym == SDLK_DELETE && mode == MODE_EVENTS) ev_delete();
    else if ((k.sym == SDLK_RETURN || k.sym == SDLK_KP_ENTER) && sel_kind == K_WARP) follow_warp();
    else if (k.sym == SDLK_ESCAPE) sel_kind = -1;
    else if (k.sym == SDLK_PLUS || k.sym == SDLK_EQUALS || k.sym == SDLK_KP_PLUS) set_zoom(zoom + 1, LEFT_W + vw() / 2, TOP_H + vh() / 2);
    else if (k.sym == SDLK_MINUS || k.sym == SDLK_KP_MINUS) set_zoom(zoom - 1, LEFT_W + vw() / 2, TOP_H + vh() / 2);
    else if (k.sym == SDLK_LEFT) vx += 64;
    else if (k.sym == SDLK_RIGHT) vx -= 64;
    else if (k.sym == SDLK_UP) vy += 64;
    else if (k.sym == SDLK_DOWN) vy -= 64;
}

static void mouse_down(int button_, int shift)
{
    int bx, by;
    if (modal) return;
    if (button_ == SDL_BUTTON_MIDDLE || (button_ == SDL_BUTTON_LEFT && SDL_GetKeyboardState(NULL)[SDL_SCANCODE_SPACE])) {
        if (in_view(mx, my)) { panning = 1; pan_x = mx; pan_y = my; }
        return;
    }
    if (editing && button_ == SDL_BUTTON_LEFT && !(mx >= fbw - RIGHT_W) && !(mode == MODE_DATA && dcomp_w && inside(dcomp_x, dcomp_y, dcomp_w, dcomp_h))) commit_edit();
    if (button_ == SDL_BUTTON_LEFT) clicked = 1;
    if (button_ == SDL_BUTTON_RIGHT) rclicked = 1;
    if (filter_focus && !inside(8, TOP_H + 6, LEFT_W - 16, 22)) { filter_focus = 0; SDL_StopTextInput(); }
    if (text_mode()) { if (in_view(mx, my) && button_ == SDL_BUTTON_LEFT) { clicked = 0; doc_click(); } return; }
    if (mode == MODE_TSET || mode == MODE_DATA) return;        /* these views take their clicks while drawing */
    if (cur < 0 || !in_view(mx, my)) return;
    clicked = 0;
    block_at(mx, my, &bx, &by);
    if (bx < 0 || by < 0 || bx >= M->w || by >= M->h) return;
    if (button_ == SDL_BUTTON_LEFT) { cursor_x = bx; cursor_y = by; }
    if (mode == MODE_TILES) {
        if (button_ == SDL_BUTTON_LEFT) {
            push_undo(1);
            if (shift) flood_fill(bx, by, stamp[0] & 0x3FF);
            else { painting = 1; paint_stamp(bx, by); }
        } else if (button_ == SDL_BUTTON_RIGHT) { pick_x0 = bx; pick_y0 = by; pick_stamp(bx, by, bx, by); }
    } else if (mode == MODE_PERM) {
        if (button_ == SDL_BUTTON_LEFT) { push_undo(1); painting = 1; paint_perm(bx, by); }
        else if (button_ == SDL_BUTTON_RIGHT) { uint16_t g = M->grid[by * M->w + bx]; perm_coll = (g >> 10) & 1; perm_elev = g >> 12; }
    } else if (button_ == SDL_BUTTON_LEFT) {
        int k, i;
        editing = 0;
        if (event_at(bx, by, &k, &i)) { sel_kind = k; sel_idx = i; dragging = 1; moved_event = 0; }
        else sel_kind = -1;
    }
}

static void mouse_motion(int dx, int dy)
{
    int bx, by;
    if (panning) { vx += mx - pan_x; vy += my - pan_y; pan_x = mx; pan_y = my; return; }
    (void)dx; (void)dy;
    if (pal_anchor_c >= 0) { palette_drag(0); return; }
    if (cur < 0) return;
    block_at(mx, my, &bx, &by);
    if (!in_view(mx, my) || bx < 0 || by < 0 || bx >= M->w || by >= M->h) { hover_x = -1; return; }
    hover_x = bx; hover_y = by;
    if (painting && mode == MODE_TILES) paint_stamp(bx, by);
    if (painting && mode == MODE_PERM) paint_perm(bx, by);
    if (pick_x0 >= 0) pick_stamp(pick_x0, pick_y0, bx, by);
    if (dragging && sel_kind >= 0) {
        int ex, ey;
        if (ev_pos(sel_kind, sel_idx, &ex, &ey) && (ex != bx || ey != by)) {
            if (!moved_event) { push_undo(0); moved_event = 1; }
            ev_move(sel_kind, sel_idx, bx, by);
            cursor_x = bx; cursor_y = by;
        }
    }
}

static void mouse_up(void)
{
    if (pal_anchor_c >= 0) palette_drag(1);
    painting = dragging = panning = 0;
    pick_x0 = -1;
}

static void wheel(int dy)
{
    if (mode == MODE_DATA) {
        int *v = mx < LEFT_W ? &drec_scroll : mx >= fbw - RIGHT_W ? &files_scroll : &dscroll;
        *v -= dy * (v == &dscroll ? 78 : 3);
        if (*v < 0) *v = 0;
        return;
    }
    if (mx < LEFT_W) { list_scroll -= dy * 3; if (list_scroll < 0) list_scroll = 0; }
    else if (mode == MODE_TSET && mx >= fbw - RIGHT_W) { ts_scroll -= dy * 66; if (ts_scroll < 0) ts_scroll = 0; }
    else if (mode == MODE_TSET) ;
    else if (text_mode() && mx >= fbw - RIGHT_W) { files_scroll -= dy * 3; if (files_scroll < 0) files_scroll = 0; }
    else if (text_mode()) {
        Doc *d = cur_doc();
        if (d) { d->top -= dy * 3; if (d->top > d->n - 5) d->top = d->n - 5; if (d->top < 0) d->top = 0; }
    }
    else if (mx >= fbw - RIGHT_W && mode == MODE_TILES) { pal_scroll -= dy * 64; if (pal_scroll < 0) pal_scroll = 0; }
    else if (in_view(mx, my)) set_zoom(zoom + (dy > 0 ? 1 : -1), mx, my);
}

/* ---- start ---------------------------------------------------------------------------------------- */
static int map_cmp(const void *a, const void *b) { return strcmp(((const EdMap *)a)->id, ((const EdMap *)b)->id); }

static int list_maps(void)
{
    int g, n;
    maps = calloc(2048, sizeof *maps);
    if (!maps) return -1;
    for (g = 0; g < 64; g++)
        for (n = 0; n < 256; n++) {
            const char *id = pack_map_id(W.pack, g, n);
            if (!id || nmaps == 2048) continue;
            snprintf(maps[nmaps].id, sizeof maps[nmaps].id, "%s", id);
            maps[nmaps].group = g; maps[nmaps].num = n; nmaps++;
        }
    qsort(maps, (size_t)nmaps, sizeof *maps, map_cmp);
    return 0;
}

/* --selftest: edits through the editor's own functions on a copy of a pack, saves, and checks the files */
static int selftest(void)
{
    int ok = 1, p = find_map("MAP_PALLET_TOWN"), x, y, nsign;
    uint16_t before;
    char *text;
    size_t len;
    uint8_t *bin;
    if (p < 0) return 1;
    fbw = 1400; fbh = 860; fb = calloc((size_t)fbw * fbh, 4);
    open_map(p);
    before = M->grid[0];
    /* paint: metatile 0x00D at (0,0), keeping the permissions; undo and redo it */
    push_undo(1); stamp[0] = 0x00D; stamp_w = stamp_h = 1; stamp_full = 0; paint_stamp(0, 0);
    ok &= (M->grid[0] & 0x3FF) == 0x00D && (M->grid[0] & 0xFC00) == (before & 0xFC00);
    undo_step(undo, &nundo, redo, &nredo); ok &= M->grid[0] == before;
    undo_step(redo, &nredo, undo, &nundo); ok &= (M->grid[0] & 0x3FF) == 0x00D;
    /* permissions: blocked, elevation 4 at (1,0) */
    push_undo(1); perm_coll = 1; perm_elev = 4; paint_perm(1, 0);
    ok &= (M->grid[1] >> 10 & 3) == 1 && (M->grid[1] >> 12) == 4;
    /* events: a new sign at (5,5), moved to (6,5), given a script; an object deleted */
    nsign = list_len(K_SIGN);
    cursor_x = 5; cursor_y = 5; ev_add(K_SIGN);
    ok &= list_len(K_SIGN) == nsign + 1 && sel_kind == K_SIGN;
    ev_move(K_SIGN, sel_idx, 6, 5);
    editing = 1; snprintf(edit_key, sizeof edit_key, "script"); snprintf(edit_buf, sizeof edit_buf, "PalletTown_Script_1657CA"); commit_edit();
    editing = 1; snprintf(edit_key, sizeof edit_key, "kind"); snprintf(edit_buf, sizeof edit_buf, "zwei"); commit_edit();  /* refused */
    ok &= ev_pos(K_SIGN, nsign + 1, &x, &y) && x == 6 && y == 5;
    sel_kind = K_OBJ; sel_idx = 2; ev_delete();
    ok &= list_len(K_OBJ) == 2;
    /* layout: 26 wide (new column = border, blocked), undone and done again; border 3x2 */
    editing = 1; snprintf(edit_key, sizeof edit_key, "L:width"); snprintf(edit_buf, sizeof edit_buf, "26"); commit_edit();
    ok &= M->w == 26 && maps[p].lay->w == 26 && (M->grid[25] >> 10 & 3) == 1 && (M->grid[0] & 0x3FF) == 0x00D && M->grid[26] == maps[p].lay->grid[26];
    undo_step(undo, &nundo, redo, &nredo); ok &= M->w == 24 && (M->grid[0] & 0x3FF) == 0x00D;
    undo_step(redo, &nredo, undo, &nundo); ok &= M->w == 26;
    editing = 1; snprintf(edit_key, sizeof edit_key, "L:border_width"); snprintf(edit_buf, sizeof edit_buf, "3"); commit_edit();
    ok &= maps[p].lay->bw == 3 && maps[p].lay->border[2] == maps[p].lay->border[0];
    if (!ok) { fprintf(stderr, "selftest: layout editing failed\n"); return 1; }
    /* a connection east to Route 1 at +5, with its way back */
    ev_add(K_CONN);
    editing = 1; snprintf(edit_key, sizeof edit_key, "dir"); snprintf(edit_buf, sizeof edit_buf, "east"); commit_edit();
    editing = 1; snprintf(edit_key, sizeof edit_key, "map"); snprintf(edit_buf, sizeof edit_buf, "MAP_ROUTE1"); commit_edit();
    editing = 1; snprintf(edit_key, sizeof edit_key, "offset"); snprintf(edit_buf, sizeof edit_buf, "5"); commit_edit();
    mirror_connection();
    ok &= nnb == 3 && maps[find_map("MAP_ROUTE1")].dirty;
    if (!ok) { fprintf(stderr, "selftest: editing failed\n"); return 1; }
    if (save_all()) { fprintf(stderr, "selftest: %s\n", status); return 1; }
    /* the saved files, read back from the pack */
    bin = pack_read(W.pack, "layouts/PalletTown_Layout.bin", &len);
    ok &= bin && len >= 4 && (bin[0] | bin[1] << 8) == M->grid[0] && (bin[2] | bin[3] << 8) == M->grid[1];
    free(bin);
    text = (char *)pack_read(W.pack, "maps/MAP_PALLET_TOWN.lua", &len);
    ok &= text && strstr(text, "{x = 6, y = 5, elevation = 0, kind = 0, script = \"PalletTown_Script_1657CA\"}") != NULL;
    ok &= text && !strstr(text, "PalletTown_Script_165797");          /* object 2's script went with it */
    ok &= text && strstr(text, "{dir = \"east\", offset = 5, map = \"MAP_ROUTE1\"}") != NULL;
    free(text);
    text = (char *)pack_read(W.pack, "layouts/PalletTown_Layout.lua", &len);
    ok &= text && strstr(text, "width = 26, height = 20") && strstr(text, "border_width = 3");
    free(text);
    text = (char *)pack_read(W.pack, "maps/MAP_ROUTE1.lua", &len);
    ok &= text && strstr(text, "{dir = \"west\", offset = -5, map = \"MAP_PALLET_TOWN\"}") != NULL;
    free(text);
    /* script editing: a sign gets a new script; a syntax error stops saving; check finds a bad command */
    {
        int k = find_map("MAP_PALLET_TOWN"), before, ln;
        Doc *d;
        open_map(k);
        ev_add(K_SIGN);
        new_event_script();
        ok &= mode == MODE_SCRIPT && curdoc >= 0 && strstr(docs[curdoc].ln[docs[curdoc].cy], "PalletTown_EventScript_New1") != NULL;
        d = &docs[curdoc];
        before = d->n;
        d->cy = d->n - 1; d->cx = (int)strlen(d->ln[d->cy]);
        doc_mark(d, 0); doc_insert(d, "\nmsgbox(\"Grüße\"");
        ok &= docs_check_syntax() != 0 && save_all() != 0 && d->dirty;      /* not saved */
        doc_undo(d);
        ok &= d->n == before;
        d->cy = d->n - 1; d->cx = (int)strlen(d->ln[d->cy]);
        doc_mark(d, 0); doc_insert(d, "\nlabel \"Bad_Here\"\nbogus_cmd(1)");
        ln = d->n - 1;
        d->cy = 0; d->cx = 0;
        check_pack();                                         /* saves, runs ember-edit --check, goes to the error */
        ok &= curdoc >= 0 && &docs[curdoc] == d && d->cy == ln && !d->dirty;
        if (!ok) fprintf(stderr, "selftest: script editing failed (line %d, want %d)\n", d->cy, ln);
        doc_mark(d, 0); d->cy = ln - 1; d->cx = 0;
        free(d->ln[ln]); d->ln[ln] = malloc(8); strcpy(d->ln[ln], "end_()");
        save_all();
        text = (char *)pack_read(W.pack, "scripts/maps/MAP_PALLET_TOWN.lua", &len);
        ok &= text && strstr(text, "MSGBOX_SIGN") && strstr(text, "label \"Bad_Here\"\nend_()");
        free(text);
        text = (char *)pack_read(W.pack, "maps/MAP_PALLET_TOWN.lua", &len);
        ok &= text && strstr(text, "PalletTown_EventScript_New1") != NULL;
        free(text);
        mode = MODE_TILES;
    }
    /* tileset: Pallet Town's metatile 0x001 (primary, shared with Route 1, loaded) gets a behaviour, a flipped
       slot, a painted pixel and a colour, undone and redone; a secondary metatile gets an own copy of its tile;
       saved and read back */
    {
        int pt = find_map("MAP_PALLET_TOWN"), r1 = find_map("MAP_ROUTE1");
        Tileset *t, *t1, *ts2, back;
        uint16_t e0;
        unsigned nt2, tidx, pal;
        const char *tn;
        open_map(pt); load_map(r1);
        set_mode(MODE_TSET);
        ts_meta = 1; ts_slot = 0;
        t = &M->pri; t1 = &maps[r1].m.pri; ts2 = &M->sec;
        ok &= !strcmp(maps[pt].lay->pri, maps[r1].lay->pri);
        e0 = t->meta[8];
        editing = 1; snprintf(edit_key, sizeof edit_key, "T:beh"); snprintf(edit_buf, sizeof edit_buf, "MB_TALL_GRASS"); commit_edit();
        ok &= (t->attr[1] & 0x1FF) == (unsigned)pack_behavior_id("MB_TALL_GRASS") && t1->attr[1] == t->attr[1];
        ts_set_entry((uint16_t)(e0 ^ 0x400));
        ok &= t->meta[8] == (e0 ^ 0x400) && t1->meta[8] == t->meta[8];
        tile_owner(t->meta[8] & 0x3FF, &tn, &tidx);
        pal = t->meta[8] >> 12;
        push_ts_undo(tn); t->pix[tidx * 64 + 9] = 5; ts_changed(tn);
        ok &= t1->pix[tidx * 64 + 9] == 5;
        ts_color = 3;
        editing = 1; snprintf(edit_key, sizeof edit_key, "P:col"); snprintf(edit_buf, sizeof edit_buf, "#ff0000"); commit_edit();
        ok &= t->pal[pal][3] == 0xFF0000FFu;
        undo_step(undo, &nundo, redo, &nredo);                 /* the colour back, and again */
        ok &= t->pal[pal][3] != 0xFF0000FFu;
        undo_step(redo, &nredo, undo, &nundo);
        ok &= t->pal[pal][3] == 0xFF0000FFu && t1->pal[pal][3] == 0xFF0000FFu;
        if (!ok) fprintf(stderr, "selftest: primary tileset editing failed\n");
        ts_meta = (unsigned)M->prim_meta + 1; ts_slot = 0; nt2 = ts2->ntiles;
        ts_new_tile(1);
        ok &= ts2->ntiles == nt2 + 1 && (ts2->meta[8] & 0x3FF) == (unsigned)M->prim_tiles + nt2;
        if (!ok) fprintf(stderr, "selftest: new tile failed\n");
        if (save_all()) ok = 0;
        memset(&back, 0, sizeof back);
        ok &= !pack_tileset(W.pack, maps[pt].lay->pri, &back) && back.meta[8] == t->meta[8] && back.attr[1] == t->attr[1] &&
              back.pix[tidx * 64 + 9] == 5 && back.pal[pal][3] == 0xFF0000FFu;
        tileset_free(&back);
        ok &= !pack_tileset(W.pack, maps[pt].lay->sec, &back) && back.ntiles == nt2 + 1 && back.meta[8] == ts2->meta[8];
        tileset_free(&back);
        if (!ok) fprintf(stderr, "selftest: tileset save failed\n");
        {   /* PNG: the secondary tiles exported and read back unchanged; one pixel changed outside; a 32x16 picture */
            char tp[1300];
            uint32_t w, h, ipal[256], x, yy;
            uint8_t *img, *rgba;
            int nu = nundo, q;
            unsigned nt = ts2->ntiles, pal2, nm = ts2->nmeta, first;
            snprintf(tp, sizeof tp, "%s.test-tiles.png", pack_path);
            ok &= !ts_export_tiles(tp) && !ts_import_tiles(tp) && nundo == nu && ts2->ntiles == nt;
            img = png_read_indexed(tp, &w, &h, ipal);
            ok &= img && w == 128 && h == (nt + 15) / 16 * 8;
            if (img) {
                img[0] = (uint8_t)(ts2->pix[0] == 3 ? 4 : 3);
                ok &= !png_write_indexed(tp, img, w, h, ipal, 16, 1) && !ts_import_tiles(tp) && ts2->pix[0] == img[0] && nundo == nu + 1;
                undo_step(undo, &nundo, redo, &nredo);
                ok &= ts2->pix[0] != img[0];
                free(img);
            }
            if (!ok) fprintf(stderr, "selftest: tile sheet export/import failed\n");
            ts_slot = 4;                                       /* the top layer */
            pal2 = *ts_entry_ptr() >> 12;
            if ((rgba = malloc(32 * 16 * 4))) {                 /* 32x16: two new metatiles, too many for a full tileset */
                const uint32_t *pp = pal_owner(pal2, &tn)->pal[pal2];
                for (yy = 0; yy < 16; yy++) for (x = 0; x < 32; x++) {
                    uint32_t c = pp[1 + (x * 3 + yy * 5 + x * yy) % 15];
                    if (x < 8 && yy < 8) c = pp[1 + (7 - x) % 15];     /* a block that is a flip of the next one */
                    if (x >= 8 && x < 16 && yy < 8) c = pp[1 + (x - 8) % 15];
                    rgba[(yy * 32 + x) * 4] = (uint8_t)c; rgba[(yy * 32 + x) * 4 + 1] = (uint8_t)(c >> 8);
                    rgba[(yy * 32 + x) * 4 + 2] = (uint8_t)(c >> 16); rgba[(yy * 32 + x) * 4 + 3] = 255;
                }
                nt = ts2->ntiles; first = ts_meta; nu = nundo;
                ok &= !png_write_rgba(tp, rgba, 32, 16);
                if (nm + 2 <= (unsigned)(M->total_meta - M->prim_meta)) ok &= !ts_import_picture(tp) && ts2->nmeta == nm + 2 && ts_meta == (unsigned)M->prim_meta + nm;
                else ok &= ts_import_picture(tp) < 0 && ts2->nmeta == nm && ts2->ntiles == nt && nundo == nu && ts_meta == first;
                if (ts_meta == first) {                        /* the left half alone into the selected metatile */
                    uint8_t half[16 * 16 * 4];
                    for (yy = 0; yy < 16; yy++) memcpy(half + yy * 64, rgba + yy * 128, 64);
                    for (yy = 0; yy < 16; yy++) memcpy(rgba + yy * 128 + 64, half + yy * 64, 64);   /* both halves alike */
                    ok &= !png_write_rgba(tp, half, 16, 16) && !ts_import_picture(tp) && ts2->nmeta == nm && nundo == nu + 1;
                }
                ok &= ts2->ntiles < nt + 8;
                if (!ok) fprintf(stderr, "selftest: picture import: %s\n", status);
                first = ts_meta;
                for (q = 0; q < 2 * 4 * 64 && ok; q++) {         /* every pixel shows the picture's colour */
                    unsigned m = (unsigned)q / 256, qd = (unsigned)q / 64 % 4, px = (unsigned)q % 8 + m * 16 + (qd & 1) * 8, py = (unsigned)q / 8 % 8 + (qd >> 1) * 8;
                    const uint16_t *mt = map_metatile(M, first + (ts2->nmeta > nm ? m : 0));
                    uint16_t e = mt[4 + qd];
                    unsigned tx = (unsigned)q % 8, ty = (unsigned)q / 8 % 8, ti;
                    Tileset *tt = tile_owner(e & 0x3FF, &tn, &ti);
                    uint8_t v = tt->pix[ti * 64 + (e & 0x800 ? 7 - ty : ty) * 8 + (e & 0x400 ? 7 - tx : tx)];
                    uint32_t c = pal_owner(e >> 12, &tn)->pal[e >> 12][v];
                    const uint8_t *r = rgba + (py * 32 + px) * 4;
                    ok &= v && (e >> 12) == pal2 && (c & 0xFFFFFF) == ((uint32_t)r[0] | (uint32_t)r[1] << 8 | (uint32_t)r[2] << 16);
                }
                free(rgba);
            }
            remove(tp);
            if (!ok) fprintf(stderr, "selftest: picture import failed\n");
            ts_slot = 0;
        }
        {   /* tile animations: fields edited (bad values refused), the frames out and in again, a new animation with
               a second frame, played without leaving a trace, the copy in Route 1, saved and loaded again */
            char tp[1300];
            Tileset back2;
            uint8_t *keep;
            int fl = -1, i, na;
            for (i = 0; i < t->nanim; i++) if (!strcmp(t->anim[i].name, "flower")) fl = i;
            ok &= t->nanim == 3 && fl >= 0;
            if (fl >= 0) {
                ts_anim = fl;
#define ASET(f, v) do { editing = 1; snprintf(edit_key, sizeof edit_key, "A:%d:%s", fl, f); snprintf(edit_buf, sizeof edit_buf, "%s", v); commit_edit(); } while (0)
                ASET("every", "8");
                ASET("frames", "0,1,2,9");                     /* refused: there is no frame 9 */
                ASET("phase", "8");                            /* refused: not below every */
                ASET("frames", "0, 2,4");
                ok &= t->anim[fl].every == 8 && t->anim[fl].phase == 2 && t->anim[fl].nseq == 3 && t->anim[fl].seq[1] == 2;
                ok &= maps[r1].m.pri.nanim == 3 && maps[r1].m.pri.anim[fl].every == 8;
                snprintf(tp, sizeof tp, "%s.test-anim.png", pack_path);
                ok &= !anim_export(tp) && !anim_import(tp) && t->anim[fl].nframes == 5;
                remove(tp);
                if ((keep = malloc((size_t)t->ntiles * 64))) {   /* playing changes nothing */
                    memcpy(keep, t->pix, (size_t)t->ntiles * 64);
                    anim_play = 1; anim_tick[0] = 30;
                    ok &= anim_preview() == 1 && !memcmp(keep, t->pix, (size_t)t->ntiles * 64);
                    anim_play = 0;
                    free(keep);
                }
            }
            if (!ok) fprintf(stderr, "selftest: animation fields failed\n");
            ts_meta = (unsigned)M->prim_meta + 1; ts_slot = 0;   /* a new one over a secondary tile */
            na = ts2->nanim;
            anim_new();
            ok &= ts2->nanim == na + 1 && ts_anim == t->nanim + na && !strcmp(ts2->anim[na].name, na ? ts2->anim[na].name : "anim1");
            if (ts2->nanim == na + 1) {
                TileAnim *a = &ts2->anim[na];
                a->tile = a->tile;                             /* the tile, painted, becomes frame 1 */
                push_ts_undo(maps[pt].lay->sec);
                ts2->pix[(size_t)ts2->anim[na].tile * 64] ^= 1;
                ts_changed(maps[pt].lay->sec);
                anim_add_frame(ts_anim);
                a = &ts2->anim[na];
                ok &= a->nframes == 2 && a->nseq == 2 && a->frames[64] == ts2->pix[(size_t)a->tile * 64] && a->frames[0] != a->frames[64];
                anim_show_frame(ts_anim, 0);
                ok &= ts2->pix[(size_t)a->tile * 64] == a->frames[0];
                editing = 1; snprintf(edit_key, sizeof edit_key, "A:%d:tiles", ts_anim); snprintf(edit_buf, sizeof edit_buf, "2"); commit_edit();
                editing = 1; snprintf(edit_key, sizeof edit_key, "A:%d:name", ts_anim); snprintf(edit_buf, sizeof edit_buf, "blink"); commit_edit();
                a = &ts2->anim[na];
                ok &= a->ntiles == 2 && !strcmp(a->name, "blink");
            }
#undef ASET
            if (!ok) fprintf(stderr, "selftest: new animation failed\n");
            if (save_all()) ok = 0;
            memset(&back2, 0, sizeof back2);
            ok &= !pack_tileset(W.pack, maps[pt].lay->pri, &back2) && back2.nanim == 3 && back2.anim_counter == 640 &&
                  fl >= 0 && back2.anim[fl].every == 8 && back2.anim[fl].nseq == 3 && back2.anim[fl].nframes == 5 &&
                  !memcmp(back2.anim[fl].frames, t->anim[fl].frames, (size_t)5 * 4 * 64);
            tileset_free(&back2);
            ok &= !pack_tileset(W.pack, maps[pt].lay->sec, &back2) && back2.nanim == na + 1 && !strcmp(back2.anim[na].name, "blink") &&
                  back2.anim[na].nframes == 2 && back2.anim[na].ntiles == 2;
            tileset_free(&back2);
            if (!ok) fprintf(stderr, "selftest: saving animations failed\n");
            ts_anim = -1;
        }
        set_mode(MODE_TILES);
    }
    /* data: Bulbasaur's HP 45 -> 50, second type -> TYPE_FIRE (a made-up type is refused), a learnset entry added
       and one removed, undo; Brock's first Pokemon gets level 14; saved; the pack still boots (check) */
    {
        int bulba = -1, c, k, hp, ty, ls, n0, brock = -1;
        char v[64];
        set_mode(MODE_DATA);
        data_open("data/species.lua");
        for (c = dn[droot].first, k = 0; c >= 0; c = dn[c].next, k++) {
            int idn = dfield_named(c, "id");
            if (idn >= 0) { dscalar(idn, v, sizeof v); if (!strcmp(v, "SPECIES_BULBASAUR")) { bulba = k; break; } }
        }
        ok &= bulba == 1;
        drec = bulba;
#define DSET(node, text) do { editing = 1; dedit_gen = dgen; snprintf(edit_key, sizeof edit_key, "D:%d", (node)); snprintf(edit_buf, sizeof edit_buf, "%s", text); commit_edit(); } while (0)
#define DREC() dchild(droot, bulba)
        hp = dchild(dfield_named(DREC(), "base"), 0);
        DSET(hp, "50");
        ty = dchild(dfield_named(DREC(), "types"), 1);
        DSET(ty, "TYPE_FOO");                                  /* refused */
        ty = dchild(dfield_named(DREC(), "types"), 1);
        dscalar(ty, v, sizeof v); ok &= !strcmp(v, "TYPE_POISON");
        DSET(ty, "TYPE_FIRE");
        ls = dfield_named(DREC(), "learnset"); n0 = dn[ls].n;
        dadd(ls);
        ls = dfield_named(DREC(), "learnset"); ok &= dn[ls].n == n0 + 1;
        DSET(dchild(dchild(ls, n0), 1), "MOVE_EMBER");
        ls = dfield_named(DREC(), "learnset");
        dremove(dchild(ls, 0));                                /* TACKLE at 1 gone */
        ls = dfield_named(DREC(), "learnset"); ok &= dn[ls].n == n0;
        dscalar(dchild(dchild(ls, 0), 1), v, sizeof v); ok &= !strcmp(v, "MOVE_GROWL");
        dadd(ls); doc_undo(&docs[ddoc]); dsync();              /* an add undone */
        ls = dfield_named(DREC(), "learnset"); ok &= dn[ls].n == n0;
        dscalar(dchild(dfield_named(DREC(), "base"), 0), v, sizeof v); ok &= !strcmp(v, "50");
        if (!ok) fprintf(stderr, "selftest: species data editing failed\n");
        data_open("data/trainers.lua");
        for (c = dn[droot].first, k = 0; c >= 0; c = dn[c].next, k++) {
            int idn = dfield_named(c, "id");
            if (idn >= 0) { dscalar(idn, v, sizeof v); if (!strcmp(v, "TRAINER_LEADER_BROCK")) { brock = k; break; } }
        }
        ok &= brock > 0;
        if (brock > 0) DSET(dfield_named(dchild(dfield_named(dchild(droot, brock), "party"), 0), "level"), "14");
        {                                                      /* keys: moves for a party member, double for a trainer */
            int keys[24], m, i, mon, mv = -1, dbl = -1;
            mon = dchild(dfield_named(dchild(droot, 1), "party"), 0);
            m = dmissing(mon, keys, 24);
            for (i = 0; i < m; i++) if (dn[keys[i]].ke - dn[keys[i]].ks == 5 && !strncmp(dtext + dn[keys[i]].ks, "moves", 5)) mv = keys[i];
            ok &= mv >= 0 && dfield_named(mon, "moves") < 0;
            if (mv >= 0) dadd_key(mon, mv);
            mon = dchild(dfield_named(dchild(droot, 1), "party"), 0);
            ok &= dfield_named(mon, "moves") >= 0 && doptional(dfield_named(mon, "moves")) && !doptional(dfield_named(mon, "level"));
            dremove(dfield_named(mon, "moves"));
            mon = dchild(dfield_named(dchild(droot, 1), "party"), 0);
            ok &= dfield_named(mon, "moves") < 0 && !strncmp(dtext + dn[mon].s, "{ species = \"SPECIES_EKANS\", level = 5, iv = 0 }", 47);
            doc_undo(&docs[ddoc]); dsync();                    /* moves back */
            m = dmissing(dchild(droot, 1), keys, 24);
            for (i = 0; i < m; i++) if (dn[keys[i]].ke - dn[keys[i]].ks == 6 && !strncmp(dtext + dn[keys[i]].ks, "double", 6)) dbl = keys[i];
            ok &= dbl >= 0;
            if (dbl >= 0) dadd_key(dchild(droot, 1), dbl);
            if (!ok) fprintf(stderr, "selftest: adding keys failed (mv %d dbl %d)\n", mv, dbl);
        }
#undef DSET
#undef DREC
        if (save_all()) ok = 0;
        text = (char *)pack_read(W.pack, "data/species.lua", &len);
        ok &= text && strstr(text, "base = { 50, 49, 49, 45, 65, 65 }, types = { \"TYPE_GRASS\", \"TYPE_FIRE\" }") &&
              strstr(text, "learnset = { { 4, \"MOVE_GROWL\" }") && strstr(text, "{ 46, \"MOVE_SOLAR_BEAM\" }, { 46, \"MOVE_EMBER\" } }");
        free(text);
        text = (char *)pack_read(W.pack, "data/trainers.lua", &len);
        ok &= text && strstr(text, "species = \"SPECIES_GEODUDE\", level = 14") != NULL &&
              strstr(text, "{ species = \"SPECIES_EKANS\", level = 5, iv = 0, moves = { \"MOVE_") != NULL && strstr(text, "\n    },\n    double = ") != NULL;
        free(text);
        if (!ok) fprintf(stderr, "selftest: data save failed\n");
        if (check_pack() != 0) { ok = 0; fprintf(stderr, "selftest: the edited data does not boot: %s\n", status); }
        set_mode(MODE_TILES);
    }
    /* a new map, 12x9, from Pallet Town */
    if (create_map("MAP_EDITOR_TEST 12 9")) ok = 0;
    else {
        int k = find_map("MAP_EDITOR_TEST");
        ok &= k >= 0 && cur == k && M->w == 12 && M->h == 9 && pack_map_id(W.pack, maps[k].group, maps[k].num) != NULL;
        text = (char *)pack_read(W.pack, "scripts/constants.lua", &len);
        ok &= text && strstr(text, "MAP_EDITOR_TEST = 0x") != NULL;
        free(text);
        printf("new map MAP_EDITOR_TEST is %d.%d\n", maps[k].group, maps[k].num);
    }
    printf("selftest: %s\n", ok ? "OK" : "FAILED");
    return !ok;
}

/* --roundtrip: every map file, read and written back by the serialiser, must come out identical */
static int roundtrip(void)
{
    int i, k, same = 0, diff = 0, ldiff = 0, tdiff = 0, ntset = 0, extdiff[5] = { 0, 0, 0, 0, 0 }, nanims = 0;
    for (i = 0; i < nmaps; i++) {
        char rel[160], *out;
        uint8_t *src;
        size_t len, ol = 0;
        snprintf(rel, sizeof rel, "maps/%s.lua", maps[i].id);
        if (!(src = pack_read(W.pack, rel, &len))) { diff++; continue; }
        if (lua_table_from((const char *)src, len, rel)) { free(src); diff++; continue; }
        out = serialize_top(&ol);
        {                                                      /* its layout's .lua too */
            char lay[96], lrel[160];
            Layout lt;
            uint8_t *ls;
            size_t ll, ol2 = 0;
            char *lo = NULL;
            t_str(lua_gettop(L), "layout", lay, sizeof lay);
            snprintf(lrel, sizeof lrel, "layouts/%.96s.lua", lay);
            memset(&lt, 0, sizeof lt);
            if ((ls = pack_read(W.pack, lrel, &ll)) && !layout_parse((const char *)ls, ll, &lt)) lo = layout_lua(&lt, &ol2);
            if (!lo || ol2 != ll || memcmp(lo, ls, ll)) { if (!ldiff++) fprintf(stderr, "differs: %s\n", lrel); }
            free(lo); free(ls);
            for (k = 0; k < 2 && lo; k++) {                    /* its tilesets: the four files each */
                static const char *const ext[4] = { "png", "meta", "attr", "lua" };
                const char *tn = k ? lt.sec : lt.pri;
                uint8_t *out[4], *f;
                size_t ol3[4], fl;
                Tileset ts;
                int e, bad = 0;
                if (ts_entry(tn)->dirty) continue;             /* seen: dirty marks "done" here */
                ts_entry(tn)->dirty = 1; ntset++;
                if (pack_tileset(W.pack, tn, &ts) || tileset_encode(&ts, k, out, ol3)) { tdiff++; fprintf(stderr, "cannot load/encode tileset %s\n", tn); continue; }
                for (e = 0; e < 4; e++) {
                    char tr[200];
                    snprintf(tr, sizeof tr, "tilesets/%.96s.%s", tn, ext[e]);
                    f = pack_read(W.pack, tr, &fl);
                    if ((f || out[e]) && (!f || !out[e] || fl != ol3[e] || memcmp(f, out[e], fl))) { bad++; extdiff[e]++; }
                    free(f); free(out[e]);
                }
                for (e = 0; e < ts.nanim; e++) {               /* the animations' frames */
                    char tr[240];
                    uint8_t *png = tileanim_encode(&ts, e, k, &ol3[0]);
                    snprintf(tr, sizeof tr, "tilesets/%.96s.anim.%.31s.png", tn, ts.anim[e].name);
                    f = pack_read(W.pack, tr, &fl);
                    nanims++;
                    if (!f || !png || fl != ol3[0] || memcmp(f, png, fl)) { bad++; extdiff[4]++; }
                    free(f); free(png);
                }
                if (bad) tdiff++;
                tileset_free(&ts);
            }
        }
        lua_pop(L, 1);
        if (out && ol == len && !memcmp(out, src, len)) same++;
        else { if (!diff) fprintf(stderr, "differs: %s\n", rel); diff++; }
        free(out); free(src);
    }
    printf("map files: %d identical, %d differ; layout files differing: %d; tilesets: %d, %d differ\n", same, diff, ldiff, ntset, tdiff);
    printf("tileset files differing: png %d, meta %d, attr %d, lua %d; animation frames %d of %d\n", extdiff[0], extdiff[1], extdiff[2], extdiff[3], extdiff[4], nanims);
    for (i = 0; i < ntsets; i++) tsets[i].dirty = 0;
    return diff != 0 || ldiff != 0 || tdiff != 0;
}

int main(int argc, char **argv)
{
    const char *err = "";
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex = NULL;
    int texw = 0, texh = 0, i, redraw = 1;
    if (argc < 2) {
        const char *use = "usage: ember-edit PACK|ROM [map_dir] [--map MAP_ID]\n(or drop a .ember or .gba file on ember-edit)";
        fprintf(stderr, "%s\n", use);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "ember-edit", use, NULL);
        return 2;
    }
    {
        static char data_dir[1200];                           /* the symbol maps: next to the program */
        char *base = SDL_GetBasePath();
        snprintf(data_dir, sizeof data_dir, "%sdata", base ? base : "");
        SDL_free(base);
        if (argc > 2 && argv[2][0] != '-') snprintf(data_dir, sizeof data_dir, "%s", argv[2]);
        else { struct stat st; if (stat(data_dir, &st)) snprintf(data_dir, sizeof data_dir, "data"); }
        if (tool_world(&W, &R, argv[1], data_dir, &err)) {
            fprintf(stderr, "%s\n", err);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ember-edit", err, NULL);
            return 1;
        }
    }
    pack_path = pack_dir(W.pack);
    {                                                          /* this program, for the script check */
        char *base = SDL_GetBasePath();
#ifdef _WIN32
        snprintf(self_path, sizeof self_path, "%sember-edit.exe", base ? base : "");
#else
        snprintf(self_path, sizeof self_path, "%sember-edit", base ? base : "./");
#endif
        SDL_free(base);
    }
    L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1); luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1); luaL_requiref(L, "math", luaopen_math, 1);
    lua_settop(L, 0);
    if (luaL_dostring(L, serializer)) { fprintf(stderr, "%s\n", lua_tostring(L, -1)); return 1; }
    if (list_maps()) return 1;
    for (i = 2; i < argc; i++) if (!strcmp(argv[i], "--check")) { printf("check: the pack opened\n"); return 0; }
    for (i = 2; i < argc; i++) if (!strcmp(argv[i], "--roundtrip")) return roundtrip();
    for (i = 2; i < argc; i++) if (!strcmp(argv[i], "--selftest")) return selftest();

    fbw = 1400; fbh = 860;
    {
        const char *shot = NULL, *start = NULL, *open_file = NULL, *data_file = NULL;
        int data_rec = 0;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
            else if (!strcmp(argv[i], "--map") && i + 1 < argc) start = argv[++i];
            else if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = atoi(argv[++i]);
            else if (!strcmp(argv[i], "--file") && i + 1 < argc) open_file = argv[++i];
            else if (!strcmp(argv[i], "--data") && i + 1 < argc) data_file = argv[++i];
            else if (!strcmp(argv[i], "--rec") && i + 1 < argc) data_rec = atoi(argv[++i]);
        }
        fb = calloc((size_t)fbw * fbh, 4);
        open_map(start ? find_map(start) : find_map("MAP_PALLET_TOWN") >= 0 ? find_map("MAP_PALLET_TOWN") : 0);
        if (mode == MODE_SCRIPT) open_map_script();
        if (open_file) { mode = MODE_FILES; doc_open(open_file); }
        if (data_file) { mode = MODE_DATA; data_open(data_file); drec = data_rec; }
        if (shot) {                                          /* headless: one frame to a PNG */
            hover_x = -1; mx = my = -1;
            if (mode == MODE_EVENTS && list_len(K_OBJ)) { sel_kind = K_OBJ; sel_idx = 1; }
            draw();
            if (png_write_rgba(shot, (const uint8_t *)fb, (uint32_t)fbw, (uint32_t)fbh)) { fprintf(stderr, "cannot write %s\n", shot); return 1; }
            printf("shot -> %s\n", shot);
            return 0;
        }
    }
    if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    {
        char title[1200];
        snprintf(title, sizeof title, "ember-edit - %s", pack_path);
        win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, fbw, fbh, SDL_WINDOW_RESIZABLE);
    }
    if (!win || !(ren = SDL_CreateRenderer(win, -1, 0))) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_StopTextInput();
    while (!quit) {
        SDL_Event e;
        int got = SDL_WaitEventTimeout(&e, anim_play ? 40 : 100);
        clicked = rclicked = 0;
        while (got) {
            redraw = 1;
            switch (e.type) {
            case SDL_QUIT:
                if (any_dirty()) {
                    const SDL_MessageBoxButtonData b[3] = { { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Save" }, { 0, 2, "Discard" },
                                                            { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel" } };
                    const SDL_MessageBoxData d = { SDL_MESSAGEBOX_WARNING, win, "ember-edit", "Save the changes to the pack?", 3, b, NULL };
                    int r = 0;
                    SDL_ShowMessageBox(&d, &r);
                    if (r == 1 && !save_all()) quit = 1;
                    if (r == 2) quit = 1;
                } else quit = 1;
                break;
            case SDL_KEYDOWN: key_down(e.key.keysym); break;
            case SDL_DROPFILE:                                 /* a picture dropped on the tileset view */
                if (mode == MODE_TSET && e.drop.file) ts_import_picture(e.drop.file);
                else say(C_DIM, "drop a PNG on the Tileset view (6) to put it into a metatile");
                SDL_free(e.drop.file);
                break;
            case SDL_TEXTINPUT:
                if (modal && strlen(modal_buf) + strlen(e.text.text) < sizeof modal_buf - 1) strcat(modal_buf, e.text.text);
                else if (editing && strlen(edit_buf) + strlen(e.text.text) < sizeof edit_buf - 1) strcat(edit_buf, e.text.text);
                else if (filter_focus && strlen(filter) + strlen(e.text.text) < sizeof filter - 1) { strcat(filter, e.text.text); list_scroll = 0; }
                else if (cur_doc()) { doc_mark(cur_doc(), 1); doc_insert(cur_doc(), e.text.text); doc_show_cursor(cur_doc()); }
                break;
            case SDL_MOUSEBUTTONDOWN: mx = e.button.x; my = e.button.y; mouse_down(e.button.button, (SDL_GetModState() & KMOD_SHIFT) != 0); break;
            case SDL_MOUSEBUTTONUP: mx = e.button.x; my = e.button.y; mouse_up(); break;
            case SDL_MOUSEMOTION: mx = e.motion.x; my = e.motion.y; mouse_motion(e.motion.xrel, e.motion.yrel); break;
            case SDL_MOUSEWHEEL: wheel(e.wheel.y); break;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    fbw = e.window.data1 < 900 ? 900 : e.window.data1; fbh = e.window.data2 < 500 ? 500 : e.window.data2;
                    free(fb); fb = calloc((size_t)fbw * fbh, 4);
                }
                break;
            }
            if (clicked) break;                                /* one click per frame for the widgets */
            got = SDL_PollEvent(&e);
        }
        {                                                      /* text input while something takes text */
            int want = editing || modal || filter_focus || cur_doc() != NULL;
            if (want && !SDL_IsTextInputActive()) SDL_StartTextInput();
            if (!want && SDL_IsTextInputActive()) SDL_StopTextInput();
        }
        if (anim_preview()) redraw = 1;
        if (!redraw || !fb) continue;
        draw();
        if (!tex || texw != fbw || texh != fbh) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, fbw, fbh);
            texw = fbw; texh = fbh;
        }
        SDL_UpdateTexture(tex, NULL, fb, fbw * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        redraw = 0;
    }
    SDL_Quit();
    return 0;
}
