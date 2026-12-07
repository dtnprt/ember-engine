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

enum { MODE_TILES, MODE_PERM, MODE_EVENTS };
enum { K_OBJ, K_WARP, K_SIGN, K_TRIG, NKIND };
static const char *const kind_list[NKIND] = { "objects", "warps", "signs", "triggers" };
static const char *const kind_name[NKIND] = { "Object", "Warp", "Sign", "Trigger" };
static const uint32_t kind_col[NKIND] = { RGB(80, 220, 255), RGB(255, 80, 220), RGB(255, 220, 60), RGB(90, 230, 110) };

/* ---- the pack and its maps ---------------------------------------------------------------------- */
typedef struct { char name[96]; int w, h; uint16_t *grid; int dirty; } Layout;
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
static int quit;

/* mouse, for the immediate-mode widgets of one frame */
static int mx, my, clicked, rclicked;

static void say(uint32_t col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt); vsnprintf(status, sizeof status, fmt, ap); va_end(ap);
    status_col = col;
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

/* ---- loading maps ------------------------------------------------------------------------------ */
static Layout *layout_of(const char *name, Map *m)
{
    int i;
    for (i = 0; i < nlayouts; i++)
        if (!strcmp(layouts[i].name, name)) { free(m->grid); m->grid = layouts[i].grid; return &layouts[i]; }
    if (nlayouts == (int)(sizeof layouts / sizeof *layouts)) return NULL;
    snprintf(layouts[nlayouts].name, sizeof layouts[nlayouts].name, "%s", name);
    layouts[nlayouts].w = m->w; layouts[nlayouts].h = m->h; layouts[nlayouts].grid = m->grid;
    return &layouts[nlayouts++];
}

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

static void render_block(int bx, int by)
{
    Surf s;
    s.px = mapimg; s.w = mapimg_w; s.h = mapimg_h; s.stride = mapimg_w;
    draw_metatile(&s, M, M->grid[by * M->w + bx] & 0x3FF, bx * 16, by * 16, 1);
}

static void render_map(void)
{
    int x, y;
    free(mapimg);
    mapimg_w = M->w * 16; mapimg_h = M->h * 16;
    mapimg = malloc((size_t)mapimg_w * mapimg_h * 4);
    for (y = 0; y < M->h; y++) for (x = 0; x < M->w; x++) render_block(x, y);
}

static int vw(void) { return fbw - LEFT_W - RIGHT_W; }
static int vh(void) { return fbh - TOP_H - BOT_H; }

static void center_on(int bx, int by)
{
    vx = LEFT_W + vw() / 2 - (bx * 16 + 8) * zoom;
    vy = TOP_H + vh() / 2 - (by * 16 + 8) * zoom;
}

static int matches(const char *id);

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
}

static int find_map(const char *id)
{
    int i;
    for (i = 0; i < nmaps; i++) if (!strcmp(maps[i].id, id)) return i;
    return -1;
}

/* ---- undo ---------------------------------------------------------------------------------------- */
typedef struct { int map; Layout *lay; uint16_t *grid; char *events; } Snap;
static Snap undo[200], redo[200]; static int nundo, nredo;

static void snap_free(Snap *s) { free(s->grid); free(s->events); memset(s, 0, sizeof *s); }

static Snap snap_take(int map, int grid)
{
    Snap s;
    memset(&s, 0, sizeof s);
    s.map = map;
    if (grid) {
        s.lay = maps[map].lay;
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
    if (s->grid) {
        memcpy(s->lay->grid, s->grid, (size_t)s->lay->w * s->lay->h * 2);
        s->lay->dirty = 1;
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
    to[(*nto)++] = snap_take(s.map, s.grid != NULL);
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
    for (i = 0; i < nmaps && n < 1200; i++)
        if (maps[i].loaded && maps[i].dirty) {
            char *t;
            push_map_table(i); t = serialize_top(&lens[n]); lua_pop(L, 1);
            if (!t) continue;
            paths[n] = malloc(200); snprintf(paths[n], 200, "maps/%.96s.lua", maps[i].id);
            names[n] = paths[n]; data[n] = (uint8_t *)t; n++;
        }
    if (!n) { say(C_DIM, "nothing to save"); return 0; }
    rc = pack_write(W.pack, n, names, data, lens, &err);
    for (i = 0; i < n; i++) { free(paths[i]); free((void *)data[i]); }
    if (rc) { say(C_WARN, "save failed: %s", err); return -1; }
    for (i = 0; i < nlayouts; i++) layouts[i].dirty = 0;
    for (i = 0; i < nmaps; i++) maps[i].dirty = 0;
    say(RGB(120, 230, 120), "saved %d file%s", n, n == 1 ? "" : "s");
    return 0;
}

static int any_dirty(void)
{
    int i;
    for (i = 0; i < nlayouts; i++) if (layouts[i].dirty) return 1;
    for (i = 0; i < nmaps; i++) if (maps[i].dirty) return 1;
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
    if (k == K_OBJ) SETI("id", maxid + 1);
    if (k == K_OBJ) SETI("gfx", 0);
    SETI("x", cursor_x); SETI("y", cursor_y);
    if (k != K_TRIG) SETI("elevation", k == K_OBJ ? 3 : 0);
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
    say(C_DIM, "new %s at %d,%d", kind_name[k], cursor_x, cursor_y);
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
    sel_kind = -1;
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
    dbg_fill(&scr, 8, TOP_H + 6, LEFT_W - 16, 22, filter_focus ? RGB(20, 22, 28) : C_BTN);
    if (filter[0] || filter_focus) dbg_textf(&scr, 14, TOP_H + 10, S, C_TEXT, "%s%s", filter, filter_focus ? "_" : "");
    else dbg_text(&scr, 14, TOP_H + 10, S, C_DIM, "filter (Ctrl+F)");
    if (clicked && inside(8, TOP_H + 6, LEFT_W - 16, 22)) { filter_focus = 1; clicked = 0; SDL_StartTextInput(); }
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

static void draw_tiles_panel(void)
{
    int rows = pal_rows_pri() + 1 + ((int)M->sec.nmeta + 7) / 8, r, c, top = PAL_Y - pal_scroll;
    Surf clip = scr;
    dbg_text(&scr, fbw - RIGHT_W + 14, TOP_H + 8, S, C_DIM, "metatiles (Shift: fill)");
    clip.h = fbh - BOT_H;
    for (r = 0; r < rows; r++) {
        int y = top + r * 32;
        if (y + 32 < PAL_Y || y > fbh - BOT_H) continue;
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
    if (inside(fbw - RIGHT_W, PAL_Y, RIGHT_W, fbh - BOT_H - PAL_Y)) {
        int col = (mx - PAL_X) / 32, row = (my - top) / 32, id;
        if (mx >= PAL_X && col < 8 && (id = pal_id(col, row)) >= 0) {
            dbg_frame(&scr, PAL_X + col * 32, top + row * 32, 32, 32, C_HOT);
            dbg_fill(&scr, fbw - RIGHT_W, fbh - BOT_H - 22, RIGHT_W, 22, C_PANEL);
            dbg_textf(&scr, fbw - RIGHT_W + 14, fbh - BOT_H - 18, S, C_TEXT, "metatile 0x%03X", id);
            if (clicked) { pal_anchor_c = col; pal_anchor_r = row; clicked = 0; }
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
static const char *const *const kind_order[NKIND] = { order_obj, order_warp, order_sign, order_trig };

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

static void commit_edit(void)
{
    int t, ty;
    char *end;
    long long v;
    editing = 0;
    SDL_StopTextInput();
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
}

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
        if (y + ROW > fbh - BOT_H) break;
        if (!ro && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) dbg_fill(&scr, fbw - RIGHT_W, y, RIGHT_W, ROW, C_BTN_HOT);
        dbg_text(&scr, x0, y + 3, 1, C_DIM, order[i]);
        if (editing && !strcmp(edit_key, order[i])) {
            dbg_fill(&scr, x0 + 96, y, RIGHT_W - 106, ROW, RGB(20, 22, 28));
            dbg_textf(&scr, x0 + 100, y + 3, S, C_TEXT, "%s_", edit_buf);
        } else text_clip(x0 + 100, y + 3, RIGHT_W - 112, ro ? C_DIM : C_TEXT, val);
        if (!ro && clicked && inside(fbw - RIGHT_W, y, RIGHT_W, ROW)) {
            clicked = 0; editing = 1;
            snprintf(edit_key, sizeof edit_key, "%s", order[i]);
            snprintf(edit_buf, sizeof edit_buf, "%s", strcmp(val, "-") ? val : "");
            SDL_StartTextInput();
        }
        y += ROW;
    }
    lua_pop(L, 1);
    y += 10;
    if (y + 40 < fbh - BOT_H) {
        dbg_text(&scr, x0, y, 1, C_DIM, "click a value to edit it: Enter keeps,");
        dbg_text(&scr, x0, y + 10, 1, C_DIM, "Esc drops. Drag events on the map; Del");
        dbg_text(&scr, x0, y + 20, 1, C_DIM, "removes one. New events go to the cursor.");
    }
}

/* ---- the map view ---------------------------------------------------------------------------------- */
static void blit_map(void)
{
    int x0 = LEFT_W, y0 = TOP_H, x1 = fbw - RIGHT_W, y1 = fbh - BOT_H, x, y;
    dbg_fill(&scr, x0, y0, x1 - x0, y1 - y0, C_BG);
    for (y = y0 > vy ? y0 : vy; y < y1 && y < vy + mapimg_h * zoom; y++) {
        const uint32_t *src = mapimg + (size_t)((y - vy) / zoom) * mapimg_w;
        uint32_t *dst = fb + (size_t)y * fbw;
        for (x = x0 > vx ? x0 : vx; x < x1 && x < vx + mapimg_w * zoom; x++) dst[x] = src[(x - vx) / zoom];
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

static void draw_top(void)
{
    static const char *const names[3] = { "1 Tiles", "2 Collision", "3 Events" };
    int i, x = 8;
    char t[400];
    dbg_fill(&scr, 0, 0, fbw, TOP_H, C_PANEL);
    dbg_fill(&scr, 0, TOP_H - 1, fbw, 1, C_LINE);
    for (i = 0; i < 3; i++) { if (button(x, 6, 128, 22, names[i], mode == i)) { mode = i; editing = 0; } x += 134; }
    x += 10;
    if (button(x, 6, 70, 22, "Save", 0)) save_all();
    x += 76;
    if (button(x, 6, 70, 22, "Play", 0)) play_here();
    x += 76;
    if (button(x, 6, 70, 22, "Undo", 0)) undo_step(undo, &nundo, redo, &nredo);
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
    if (cur >= 0) { blit_map(); draw_overlays(); }
    dbg_fill(&scr, fbw - RIGHT_W, TOP_H, RIGHT_W, fbh - TOP_H - BOT_H, C_PANEL);
    if (cur >= 0) {
        if (mode == MODE_TILES) draw_tiles_panel();
        else if (mode == MODE_PERM) draw_perm_panel();
        else draw_events_panel();
    }
    draw_map_list();
    draw_top();
    draw_bottom();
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
    if (ctrl && k.sym == SDLK_s) save_all();
    else if (ctrl && k.sym == SDLK_z) undo_step(undo, &nundo, redo, &nredo);
    else if (ctrl && (k.sym == SDLK_y || k.sym == SDLK_r)) undo_step(redo, &nredo, undo, &nundo);
    else if (ctrl && k.sym == SDLK_f) { filter_focus = 1; SDL_StartTextInput(); }
    else if (k.sym == SDLK_1) mode = MODE_TILES;
    else if (k.sym == SDLK_2) mode = MODE_PERM;
    else if (k.sym == SDLK_3) mode = MODE_EVENTS;
    else if (k.sym == SDLK_g) show_grid = !show_grid;
    else if (k.sym == SDLK_F5) play_here();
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
    if (button_ == SDL_BUTTON_MIDDLE || (button_ == SDL_BUTTON_LEFT && SDL_GetKeyboardState(NULL)[SDL_SCANCODE_SPACE])) {
        if (in_view(mx, my)) { panning = 1; pan_x = mx; pan_y = my; }
        return;
    }
    if (editing && button_ == SDL_BUTTON_LEFT && !(mx >= fbw - RIGHT_W)) commit_edit();
    if (button_ == SDL_BUTTON_LEFT) clicked = 1;
    if (button_ == SDL_BUTTON_RIGHT) rclicked = 1;
    if (filter_focus && !inside(8, TOP_H + 6, LEFT_W - 16, 22)) { filter_focus = 0; SDL_StopTextInput(); }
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
    if (mx < LEFT_W) { list_scroll -= dy * 3; if (list_scroll < 0) list_scroll = 0; }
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
    if (!ok) { fprintf(stderr, "selftest: editing failed\n"); return 1; }
    if (save_all()) { fprintf(stderr, "selftest: %s\n", status); return 1; }
    /* the saved files, read back from the pack */
    bin = pack_read(W.pack, "layouts/PalletTown_Layout.bin", &len);
    ok &= bin && len >= 4 && (bin[0] | bin[1] << 8) == M->grid[0] && (bin[2] | bin[3] << 8) == M->grid[1];
    free(bin);
    text = (char *)pack_read(W.pack, "maps/MAP_PALLET_TOWN.lua", &len);
    ok &= text && strstr(text, "{x = 6, y = 5, elevation = 0, kind = 0, script = \"PalletTown_Script_1657CA\"}") != NULL;
    ok &= text && !strstr(text, "PalletTown_Script_165797");          /* object 2's script went with it */
    free(text);
    printf("selftest: %s\n", ok ? "OK" : "FAILED");
    return !ok;
}

/* --roundtrip: every map file, read and written back by the serialiser, must come out identical */
static int roundtrip(void)
{
    int i, same = 0, diff = 0;
    for (i = 0; i < nmaps; i++) {
        char rel[160], *out;
        uint8_t *src;
        size_t len, ol = 0;
        snprintf(rel, sizeof rel, "maps/%s.lua", maps[i].id);
        if (!(src = pack_read(W.pack, rel, &len))) { diff++; continue; }
        if (lua_table_from((const char *)src, len, rel)) { free(src); diff++; continue; }
        out = serialize_top(&ol);
        lua_pop(L, 1);
        if (out && ol == len && !memcmp(out, src, len)) same++;
        else { if (!diff) fprintf(stderr, "differs: %s\n", rel); diff++; }
        free(out); free(src);
    }
    printf("map files: %d identical, %d differ\n", same, diff);
    return diff != 0;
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
    L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1); luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1); luaL_requiref(L, "math", luaopen_math, 1);
    lua_settop(L, 0);
    if (luaL_dostring(L, serializer)) { fprintf(stderr, "%s\n", lua_tostring(L, -1)); return 1; }
    if (list_maps()) return 1;
    for (i = 2; i < argc; i++) if (!strcmp(argv[i], "--roundtrip")) return roundtrip();
    for (i = 2; i < argc; i++) if (!strcmp(argv[i], "--selftest")) return selftest();

    fbw = 1400; fbh = 860;
    {
        const char *shot = NULL, *start = NULL;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
            else if (!strcmp(argv[i], "--map") && i + 1 < argc) start = argv[++i];
            else if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = atoi(argv[++i]);
        }
        fb = calloc((size_t)fbw * fbh, 4);
        open_map(start ? find_map(start) : find_map("MAP_PALLET_TOWN") >= 0 ? find_map("MAP_PALLET_TOWN") : 0);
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
        int got = SDL_WaitEventTimeout(&e, 100);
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
            case SDL_TEXTINPUT:
                if (editing && strlen(edit_buf) + strlen(e.text.text) < sizeof edit_buf - 1) strcat(edit_buf, e.text.text);
                else if (filter_focus && strlen(filter) + strlen(e.text.text) < sizeof filter - 1) { strcat(filter, e.text.text); list_scroll = 0; }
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
