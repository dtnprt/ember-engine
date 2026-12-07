/* mod: Lua 5.4 mods (see mod.h, mods/README.md). */
#include "mod.h"
#include "game.h"
#include "../third_party/lua/lua.h"
#include "../third_party/lua/lauxlib.h"
#include "../third_party/lua/lualib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gen3text.h"

static lua_State *L;
static const Rom *RM;                       /* carries the game profile (language, game) */
static Game *G;
static char mod_dir[1024], mname[64], mod_arg_str[1024];
/* script memory: the pack's assembled scripts (mod_set_code); stubs and the commands a Lua script runs go there */
static Rom *CM;
static uint32_t scratch_base, calloc_pos, calloc_end;
static int code_ready;
static char lib_dir[1100] = "mods/lib/";
static int nfuncs;                          /* Lua functions callable from scripts: registry table "ember_fn" */

/* running Lua scripts: a stack, because a Lua script can run commands that call another Lua script */
enum { MAXCO = 4, SLOT = 0x400 };
static struct { int ref; uint32_t ret_pc; } co[MAXCO];
static int nco;

static int de(void) { return RM->profile && RM->profile->lang == LANG_DE; }

/* ---- scripts ------------------------------------------------------------------------------------------- */

static void register_fn(lua_State *l, int i)               /* ember_fn[++nfuncs] = the function at i */
{
    lua_getfield(l, LUA_REGISTRYINDEX, "ember_fn");
    lua_pushvalue(l, i);
    lua_rawseti(l, -2, ++nfuncs);
    lua_pop(l, 1);
}

static int l_script(lua_State *l)                           /* ember.script(fn) -> script address of a stub calling fn */
{
    uint32_t o;
    luaL_checktype(l, 1, LUA_TFUNCTION);
    if (!code_ready) return luaL_error(l, "ember.script: before the scripts are assembled, use script(label, fn) or ember.replace");
    if (calloc_pos + 4 > calloc_end) return luaL_error(l, "out of free script space");
    o = calloc_pos; calloc_pos += 4;
    register_fn(l, 1);
    CM->data[o] = MOD_OPCODE; CM->data[o + 1] = (uint8_t)nfuncs; CM->data[o + 2] = (uint8_t)(nfuncs >> 8); CM->data[o + 3] = 0x03;   /* return */
    lua_pushinteger(l, o);
    return 1;
}

/* script(label, fn) / ember.replace(label, fn): the event script <label> runs fn; the label is (re)defined when
   the pack's scripts are assembled */
static int l_replace(lua_State *l)
{
    const char *name = luaL_checkstring(l, 1);
    luaL_checktype(l, 2, LUA_TFUNCTION);
    if (code_ready) return luaL_error(l, "script(%s): scripts are already assembled", name);
    register_fn(l, 2);
    lua_getfield(l, LUA_REGISTRYINDEX, "ember_named");
    lua_pushinteger(l, nfuncs); lua_setfield(l, -2, name);
    lua_pop(l, 1);
    return 0;
}

static int l_run(lua_State *l)                              /* ember.run(bytecode): run script commands, then continue */
{
    size_t n; const char *s = luaL_checklstring(l, 1, &n);
    uint32_t at;
    if (!nco || !lua_isyieldable(l)) return luaL_error(l, "ember.run only works inside a script function");
    if (n + 1 > SLOT) return luaL_error(l, "script commands too long");
    at = scratch_base + (uint32_t)(nco - 1) * SLOT;
    memcpy(CM->data + at, s, n);
    CM->data[at + n] = 0x03;                                /* return -> MOD_RESUME */
    lua_pushinteger(l, at);
    return lua_yield(l, 1);
}

/* text for scripts: kept in a ring in the scratch area */
static int l_scratch_text(lua_State *l)
{
    static uint32_t pos;
    size_t n; const char *s = luaL_checklstring(l, 1, &n);
    uint32_t base = scratch_base + MAXCO * SLOT, size = 0x10000 - MAXCO * SLOT, o;
    if (n > 2048) return luaL_error(l, "text too long");
    if (pos + n > size) pos = 0;
    o = base + pos; pos += (uint32_t)n;
    memcpy(CM->data + o, s, n);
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

static int l_label(lua_State *l)                           /* ember.label(name) -> script address of a label or nil */
{
    uint32_t v = G && G->world ? world_script(G->world, luaL_checkstring(l, 1)) : 0;
    if (v) lua_pushinteger(l, v); else lua_pushnil(l);
    return 1;
}
static int l_encode(lua_State *l)                          /* ember.encode(utf8) -> game text bytes (0xFF-terminated) */
{
    static uint8_t t[4096];
    int n = text_from_utf8(gen3_charmap(), luaL_checkstring(l, 1), t, (int)sizeof t);
    lua_pushlstring(l, (const char *)t, (size_t)n + 1);
    return 1;
}

static const luaL_Reg api[] = {
    { "script", l_script }, { "run", l_run }, { "scratch_text", l_scratch_text },
    { "cmd", l_cmd }, { "flag", l_flag }, { "var", l_var }, { "lang", l_lang }, { "game", l_game }, { "log", l_log }, { "on", l_on },
    { "cmd_info", l_cmd_info }, { "special", l_special }, { "cond", l_cond },
    { "replace", l_replace }, { "label", l_label }, { "encode", l_encode },
    { NULL, NULL }
};

/* ---- loading -------------------------------------------------------------------------------------------- */

static int state_new(const Rom *rom)
{
    RM = rom;
    if (!(L = luaL_newstate())) return -1;
    luaL_openlibs(L);
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "ember_fn");
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "ember_named");
    script_set_family(rom_family(rom));                    /* ember.cmd() etc. use the game's command table */
    lua_newtable(L); lua_setfield(L, LUA_REGISTRYINDEX, "ember_hooks");
    luaL_newlib(L, api);
    lua_pushstring(L, mod_arg_str); lua_setfield(L, -2, "arg");
    lua_pushboolean(L, 1); lua_setfield(L, -2, "pack");                 /* always a game pack */
    lua_setglobal(L, "ember");
    lua_getglobal(L, "ember"); lua_getfield(L, -1, "replace"); lua_setglobal(L, "script"); lua_pop(L, 1);   /* script(label, fn) */
    return 0;
}

int mod_runtime(const Rom *rom)
{
    if (L) return 0;
    if (!mname[0]) snprintf(mname, sizeof mname, "pack");
    if (state_new(rom)) return -1;
    lua_getglobal(L, "package");
    lua_pushfstring(L, "%s?.lua", lib_dir);
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);
    return 0;
}

int mod_pack_file(const char *rel, const char *src, size_t len)
{
    if (!L) return -1;
    if (luaL_loadbufferx(L, src, len, rel, "t") || lua_pcall(L, 0, 0, 0)) {
        fprintf(stderr, "pack: %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
        return -1;
    }
    return 0;
}

void mod_named_scripts(void (*def)(void *ctx, const char *label, unsigned id), void *ctx)
{
    if (!L) return;
    lua_getfield(L, LUA_REGISTRYINDEX, "ember_named");
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        if (lua_type(L, -2) == LUA_TSTRING) def(ctx, lua_tostring(L, -2), (unsigned)lua_tointeger(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

void mod_set_lib_dir(const char *dir) { snprintf(lib_dir, sizeof lib_dir, "%s", dir); }
void mod_set_code(Rom *code, uint32_t scratch, uint32_t alloc_start, uint32_t alloc_end_)
{
    CM = code; scratch_base = scratch; calloc_pos = alloc_start; calloc_end = alloc_end_; code_ready = 1;
}

int mod_load(const char *dir, const Rom *rom, const char **err)
{
    static char msg[1400];
    char path[1200];
    const char *sl;
    size_t dl = strlen(dir);
    RM = rom;
    snprintf(mod_dir, sizeof mod_dir, "%s%s", dir, dl && dir[dl - 1] != '/' ? "/" : "");
    {                                                       /* name = last path component */
        size_t e = dl;
        while (e > 1 && dir[e - 1] == '/') e--;
        sl = dir + e;
        while (sl > dir && sl[-1] != '/') sl--;
        snprintf(mname, sizeof mname, "%.*s", (int)(dir + e - sl), sl);
    }
    if (state_new(rom)) { *err = "Lua: out of memory"; return -1; }
    lua_getglobal(L, "ember");
    lua_pushstring(L, mod_dir); lua_setfield(L, -2, "dir");
    lua_pop(L, 1);
    lua_getglobal(L, "package");                           /* require() looks in the mod, then in the libraries */
    lua_pushfstring(L, "%s?.lua;%s../lib/?.lua;%s?.lua", mod_dir, mod_dir, lib_dir);   /* the mod, a lib beside it, mods/lib */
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
