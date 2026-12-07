/* mod: Lua 5.4 mods (see mod.h, mods/README.md). */
#include "mod.h"
#include "game.h"
#include "../third_party/lua/lua.h"
#include "../third_party/lua/lauxlib.h"
#include "../third_party/lua/lualib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lua_State *L;
static Rom *RM;
static SymMap *SM;
static Game *G;
static char mod_dir[1024], mname[64], mod_arg_str[1024];
static uint32_t alloc_pos, alloc_end;
static int nfuncs;                          /* Lua functions callable from scripts: registry table "ember_fn" */

/* running Lua scripts: a stack, because a Lua script can run commands that call another Lua script */
enum { MAXCO = 4, SLOT = 0x400 };
static struct { int ref; uint32_t ret_pc; } co[MAXCO];
static int nco;

static int de(void) { return RM->profile && RM->profile->lang == LANG_DE; }

/* ---- ROM access ------------------------------------------------------------------------------------ */

static uint32_t check_off(lua_State *l, int i, uint32_t n)
{
    lua_Integer o = luaL_checkinteger(l, i);
    if (o < 0 || (uint64_t)o + n > RM->size) luaL_error(l, "ROM offset %I out of range", o);
    return (uint32_t)o;
}
static int l_u8(lua_State *l) { uint32_t o = check_off(l, 1, 1); lua_pushinteger(l, RM->data[o]); return 1; }
static int l_u16(lua_State *l) { uint32_t o = check_off(l, 1, 2); lua_pushinteger(l, RM->data[o] | RM->data[o + 1] << 8); return 1; }
static int l_u32(lua_State *l) { uint32_t o = check_off(l, 1, 4); lua_pushinteger(l, rom_u32(RM, o)); return 1; }
static int l_read(lua_State *l)
{
    uint32_t n = (uint32_t)luaL_checkinteger(l, 2), o = check_off(l, 1, n);
    lua_pushlstring(l, (const char *)RM->data + o, n);
    return 1;
}
static int l_write(lua_State *l)
{
    size_t n; const char *s = luaL_checklstring(l, 2, &n);
    uint32_t o = check_off(l, 1, (uint32_t)n);
    memcpy(RM->data + o, s, n);
    return 0;
}
static int l_w8(lua_State *l) { uint32_t o = check_off(l, 1, 1); RM->data[o] = (uint8_t)luaL_checkinteger(l, 2); return 0; }
static int l_w16(lua_State *l) { uint32_t o = check_off(l, 1, 2), v = (uint32_t)luaL_checkinteger(l, 2); RM->data[o] = (uint8_t)v; RM->data[o + 1] = (uint8_t)(v >> 8); return 0; }
static int l_w32(lua_State *l)
{
    uint32_t o = check_off(l, 1, 4), v = (uint32_t)luaL_checkinteger(l, 2);
    RM->data[o] = (uint8_t)v; RM->data[o + 1] = (uint8_t)(v >> 8); RM->data[o + 2] = (uint8_t)(v >> 16); RM->data[o + 3] = (uint8_t)(v >> 24);
    return 0;
}
static int l_size(lua_State *l) { lua_pushinteger(l, (lua_Integer)RM->size); return 1; }

/* free space: the largest 0xFF run below the scratch area */
static void alloc_init(void)
{
    uint32_t i = 0x100000, best = 0, bestlen = 0, lim = RM->size < MOD_SCRATCH ? (uint32_t)RM->size : MOD_SCRATCH;
    while (i < lim) {
        uint32_t j = i;
        if (RM->data[i] != 0xFF) { i++; continue; }
        while (j < lim && RM->data[j] == 0xFF) j++;
        if (j - i > bestlen) { best = i; bestlen = j - i; }
        i = j;
    }
    alloc_pos = (best + 0x10F) & ~0xFFu;                     /* keep a little gap after the last data */
    alloc_end = best + bestlen;
}
static int l_alloc(lua_State *l)
{
    uint32_t n = (uint32_t)luaL_checkinteger(l, 1), a = (uint32_t)luaL_optinteger(l, 2, 4), o;
    if (!a) a = 1;
    o = (alloc_pos + a - 1) / a * a;
    if (o + n > alloc_end) return luaL_error(l, "out of free ROM space (%d bytes wanted)", (int)n);
    alloc_pos = o + n;
    lua_pushinteger(l, o);
    return 1;
}
/* claim a fixed range (e.g. a hack's own free space), so alloc() does not hand it out again */
static int l_reserve(lua_State *l)
{
    uint32_t o = (uint32_t)luaL_checkinteger(l, 1), n = (uint32_t)luaL_checkinteger(l, 2);
    if (o <= alloc_pos && o + n > alloc_pos) alloc_pos = o + n;
    else if (o > alloc_pos && o < alloc_end) alloc_pos = o + n;     /* simple: everything below is given up */
    return 0;
}

/* ---- symbols ------------------------------------------------------------------------------------------ */

static int l_sym(lua_State *l)
{
    uint32_t o;
    if (symmap_lookup(SM, luaL_checkstring(l, 1), &o)) { lua_pushnil(l); return 1; }
    lua_pushinteger(l, o);
    return 1;
}
static int l_sym_set(lua_State *l)
{
    if (symmap_set(SM, luaL_checkstring(l, 1), (uint32_t)luaL_checkinteger(l, 2))) return luaL_error(l, "unknown symbol %s", lua_tostring(l, 1));
    return 0;
}

/* ---- scripts ------------------------------------------------------------------------------------------- */

static int l_script(lua_State *l)                           /* ember.script(fn) -> ROM offset of a stub calling fn */
{
    uint32_t o;
    luaL_checktype(l, 1, LUA_TFUNCTION);
    if (alloc_pos + 4 > alloc_end) return luaL_error(l, "out of free ROM space");
    lua_getfield(l, LUA_REGISTRYINDEX, "ember_fn");
    lua_pushvalue(l, 1);
    lua_rawseti(l, -2, ++nfuncs);
    lua_pop(l, 1);
    o = alloc_pos; alloc_pos += 4;
    RM->data[o] = MOD_OPCODE; RM->data[o + 1] = (uint8_t)nfuncs; RM->data[o + 2] = (uint8_t)(nfuncs >> 8); RM->data[o + 3] = 0x03;   /* return */
    lua_pushinteger(l, o);
    return 1;
}

static int l_run(lua_State *l)                              /* ember.run(bytecode): run script commands, then continue */
{
    size_t n; const char *s = luaL_checklstring(l, 1, &n);
    uint32_t at;
    if (!nco || !lua_isyieldable(l)) return luaL_error(l, "ember.run only works inside a script function");
    if (n + 1 > SLOT) return luaL_error(l, "script commands too long");
    at = MOD_SCRATCH + (uint32_t)(nco - 1) * SLOT;
    memcpy(RM->data + at, s, n);
    RM->data[at + n] = 0x03;                                /* return -> MOD_RESUME */
    lua_pushinteger(l, at);
    return lua_yield(l, 1);
}

/* text for scripts: kept in a ring in the scratch area */
static int l_scratch_text(lua_State *l)
{
    static uint32_t pos;
    size_t n; const char *s = luaL_checklstring(l, 1, &n);
    uint32_t base = MOD_SCRATCH + MAXCO * SLOT, size = 0x10000 - MAXCO * SLOT, o;
    if (n > 2048) return luaL_error(l, "text too long");
    if (pos + n > size) pos = 0;
    o = base + pos; pos += (uint32_t)n;
    memcpy(RM->data + o, s, n);
    lua_pushinteger(l, o);
    return 1;
}

static int l_cmd(lua_State *l)                              /* ember.cmd(name) -> opcode, argument sizes */
{
    int op; const char *sz;
    if ((op = script_cmd_find(luaL_checkstring(l, 1), &sz)) < 0) return 0;
    lua_pushinteger(l, op); lua_pushstring(l, sz);
    return 2;
}

/* ---- game state ------------------------------------------------------------------------------------------ */

static int l_flag(lua_State *l)
{
    unsigned id = (unsigned)luaL_checkinteger(l, 1);
    if (!G) return luaL_error(l, "no game yet");
    if (lua_gettop(l) >= 2) { flag_set(G, id, lua_toboolean(l, 2)); return 0; }
    lua_pushboolean(l, flag_get(G, id));
    return 1;
}
static int l_var(lua_State *l)
{
    unsigned id = (unsigned)luaL_checkinteger(l, 1);
    if (!G) return luaL_error(l, "no game yet");
    if (lua_gettop(l) >= 2) { var_set(G, id, (unsigned)luaL_checkinteger(l, 2)); return 0; }
    lua_pushinteger(l, var_value(G, id));
    return 1;
}
static int l_lang(lua_State *l) { lua_pushstring(l, de() ? "de" : "en"); return 1; }
static int l_game(lua_State *l) { lua_pushstring(l, RM->profile && RM->profile->game == GAME_LEAFGREEN ? "leafgreen" : "firered"); return 1; }
static int l_log(lua_State *l)
{
    int i, n = lua_gettop(l);
    fprintf(stderr, "[%s]", mname);
    for (i = 1; i <= n; i++) fprintf(stderr, " %s", luaL_tolstring(l, i, NULL)), lua_pop(l, 1);
    fputc('\n', stderr);
    return 0;
}
static int l_sym_at(lua_State *l)                          /* ember.sym_at(off) -> name or nil */
{
    const char *n = symmap_name_at(SM, (uint32_t)luaL_checkinteger(l, 1));
    if (n) lua_pushstring(l, n); else lua_pushnil(l);
    return 1;
}
static int l_cmd_info(lua_State *l)                        /* ember.cmd_info(opcode) -> name, argument sizes */
{
    const char *sz, *n = script_cmd_name((int)luaL_checkinteger(l, 1), &sz);
    if (!n) return 0;
    lua_pushstring(l, n); lua_pushstring(l, sz);
    return 2;
}
static int l_special(lua_State *l)                         /* ember.special(name) -> id / ember.special(id) -> name */
{
    if (lua_type(l, 1) == LUA_TNUMBER) {
        const char *n = script_special_name((unsigned)lua_tointeger(l, 1));
        if (n) lua_pushstring(l, n); else lua_pushnil(l);
    } else {
        int id = script_special_find(luaL_checkstring(l, 1));
        if (id < 0) lua_pushnil(l); else lua_pushinteger(l, id);
    }
    return 1;
}
static int l_cond(lua_State *l)                            /* ember.cond(c): goto_if condition c on the last compare */
{
    if (!G) return luaL_error(l, "no game yet");
    lua_pushboolean(l, script_cond(G, (int)luaL_checkinteger(l, 1)));
    return 1;
}
static int l_on(lua_State *l)                               /* ember.on(event, fn) */
{
    const char *ev = luaL_checkstring(l, 1);
    luaL_checktype(l, 2, LUA_TFUNCTION);
    lua_getfield(l, LUA_REGISTRYINDEX, "ember_hooks");
    lua_pushvalue(l, 2);
    lua_setfield(l, -2, ev);
    return 0;
}

static const luaL_Reg api[] = {
    { "u8", l_u8 }, { "u16", l_u16 }, { "u32", l_u32 }, { "read", l_read }, { "write", l_write },
    { "w8", l_w8 }, { "w16", l_w16 }, { "w32", l_w32 }, { "size", l_size }, { "alloc", l_alloc }, { "reserve", l_reserve },
    { "sym", l_sym }, { "sym_set", l_sym_set }, { "script", l_script }, { "run", l_run }, { "scratch_text", l_scratch_text },
    { "cmd", l_cmd }, { "flag", l_flag }, { "var", l_var }, { "lang", l_lang }, { "game", l_game }, { "log", l_log }, { "on", l_on },
    { "sym_at", l_sym_at }, { "cmd_info", l_cmd_info }, { "special", l_special }, { "cond", l_cond },
    { NULL, NULL }
};

/* ---- loading -------------------------------------------------------------------------------------------- */

int mod_load(const char *dir, Rom *rom, SymMap *sym, const char **err)
{
    static char msg[1400];
    char path[1200];
    const char *sl;
    size_t dl = strlen(dir);
    RM = rom; SM = sym;
    snprintf(mod_dir, sizeof mod_dir, "%s%s", dir, dl && dir[dl - 1] != '/' ? "/" : "");
    {                                                       /* name = last path component */
        size_t e = dl;
        while (e > 1 && dir[e - 1] == '/') e--;
        sl = dir + e;
        while (sl > dir && sl[-1] != '/') sl--;
        snprintf(mname, sizeof mname, "%.*s", (int)(dir + e - sl), sl);
    }
    if (rom->size < 0x1000000u) { *err = "mods need a 16 MiB ROM"; return -1; }
    alloc_init();
    memset(rom->data + MOD_SCRATCH, 0xFF, 0x10000);
    L = luaL_newstate();
    if (!L) { *err = "Lua: out of memory"; return -1; }
    luaL_openlibs(L);
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "ember_fn");
    script_set_family(rom_family(rom));                    /* ember.cmd() etc. use the game's command table */
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "ember_hooks");
    luaL_newlib(L, api);
    lua_pushstring(L, mod_dir); lua_setfield(L, -2, "dir");
    lua_pushstring(L, mod_arg_str); lua_setfield(L, -2, "arg");
    lua_setglobal(L, "ember");
    /* require() looks in the mod, then in mods/lib next to it */
    lua_getglobal(L, "package");
    lua_pushfstring(L, "%s?.lua;%s../lib/?.lua", mod_dir, mod_dir);
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);
    snprintf(path, sizeof path, "%smain.lua", mod_dir);
    if (luaL_dofile(L, path)) {
        snprintf(msg, sizeof msg, "mod %s: %s", mname, lua_tostring(L, -1));
        *err = msg; lua_close(L); L = NULL;
        return -1;
    }
    return 0;
}

void mod_set_arg(const char *arg) { snprintf(mod_arg_str, sizeof mod_arg_str, "%s", arg ? arg : ""); }
int mod_active(void) { return L != NULL; }
const char *mod_name(void) { return mname; }
void mod_bind_game(Game *g) { G = g; }
void mod_unload(void) { if (L) lua_close(L); L = NULL; nco = 0; }

void mod_script_reset(void)
{
    while (nco > 0) { nco--; luaL_unref(L, LUA_REGISTRYINDEX, co[nco].ref); }
}

/* resume the innermost Lua script: 1 = it asked to run commands (*pc set, push MOD_RESUME), 0 = it finished
   (*pc = where the calling script continues) */
static int step(uint32_t *pc, uint32_t *push)
{
    lua_State *t;
    int nres, r;
    lua_rawgeti(L, LUA_REGISTRYINDEX, co[nco - 1].ref);
    t = lua_tothread(L, -1);
    lua_pop(L, 1);
    r = lua_resume(t, L, 0, &nres);
    if (r == LUA_YIELD && nres >= 1) {
        *pc = (uint32_t)lua_tointeger(t, -1);
        lua_pop(t, nres);
        *push = MOD_RESUME;
        return 1;
    }
    if (r != LUA_OK && r != LUA_YIELD) fprintf(stderr, "[%s] script error: %s\n", mname, lua_tostring(t, -1));
    *pc = co[nco - 1].ret_pc; *push = 0;
    nco--; luaL_unref(L, LUA_REGISTRYINDEX, co[nco].ref);
    return 0;
}

int mod_script_call(unsigned id, uint32_t ret_pc, uint32_t *pc, uint32_t *push)
{
    lua_State *t;
    if (!L || nco >= MAXCO) { *pc = ret_pc; *push = 0; return 0; }
    t = lua_newthread(L);
    co[nco].ref = luaL_ref(L, LUA_REGISTRYINDEX);
    co[nco].ret_pc = ret_pc;
    nco++;
    lua_getfield(t, LUA_REGISTRYINDEX, "ember_fn");
    lua_rawgeti(t, -1, (lua_Integer)id);
    lua_remove(t, -2);
    if (!lua_isfunction(t, -1)) { lua_pop(t, 1); nco--; luaL_unref(L, LUA_REGISTRYINDEX, co[nco].ref); *pc = ret_pc; *push = 0; return 0; }
    return step(pc, push);
}

int mod_script_resume(uint32_t *pc, uint32_t *push)
{
    if (!nco) { *pc = 0xFFFFFFFFu; *push = 0; return 0; }
    return step(pc, push);
}

int mod_hook_int(const char *name, int nargs, const int *args, int *out)
{
    int i, ok;
    if (!L) return 0;
    lua_getfield(L, LUA_REGISTRYINDEX, "ember_hooks");
    if (lua_getfield(L, -1, name) != LUA_TFUNCTION) { lua_pop(L, 2); return 0; }
    for (i = 0; i < nargs; i++) lua_pushinteger(L, args[i]);
    if (lua_pcall(L, nargs, 1, 0)) { fprintf(stderr, "[%s] hook %s: %s\n", mname, name, lua_tostring(L, -1)); lua_pop(L, 2); return 0; }
    ok = !lua_isnil(L, -1);
    if (ok && out) *out = (int)lua_tointeger(L, -1);
    lua_pop(L, 2);
    return ok;
}
