/* mod: Lua 5.4 mods. A mod is a folder with main.lua; it runs once after the ROM and the symbol map are loaded
 * (it may change the ROM image in memory and move tables), and it can register Lua functions as event scripts
 * and hooks. See mods/README.md for the API. */
#ifndef MOD_H
#define MOD_H
#include <stdint.h>
#include "rom.h"
#include "symmap.h"

struct Game;
#define MOD_OPCODE   0xE0           /* script opcode: call Lua function <u16 id> */
#define MOD_RESUME   0x01FFFFFEu    /* pseudo return address: go back into the running Lua function */
#define MOD_SCRATCH  0x00FF0000u    /* ROM area for the commands a Lua script runs (top 64 KiB) */

int  mod_load(const char *dir, Rom *rom, SymMap *sym, const char **err);   /* runs <dir>/main.lua */
void mod_set_arg(const char *arg);                                       /* ember.arg for the next mod_load */
int  mod_active(void);
const char *mod_name(void);
void mod_bind_game(struct Game *g);
void mod_unload(void);

/* game packs: the Lua runtime without a mod (mods/lib next to the binary's working folder), Ember-Only script
   files of a pack (scripts/lua/), the scripts they define by label (for pack_scripts), and the pack's script
   memory once assembled (scratch area and free space for ember.script stubs). mod_set_pack_mode(1) before
   mod_load when a pack is used. */
void mod_set_pack_mode(int on);
void mod_set_lib_dir(const char *dir);                     /* folder of mods/lib (with a trailing /) */
int  mod_runtime(Rom *rom, SymMap *sym);
int  mod_pack_file(const char *rel, const char *src, size_t len);
void mod_named_scripts(void (*def)(void *ctx, const char *label, unsigned id), void *ctx);
void mod_set_code(Rom *code, uint32_t scratch, uint32_t alloc_start, uint32_t alloc_end);

/* script integration (script.c) */
int  mod_script_call(unsigned id, uint32_t ret_pc, uint32_t *pc, uint32_t *push);    /* 0xE0 */
int  mod_script_resume(uint32_t *pc, uint32_t *push);                                /* at MOD_RESUME */
void mod_script_reset(void);

/* hooks: returns 1 if a Lua hook handled it (result in *out) */
int  mod_hook_int(const char *name, int nargs, const int *args, int *out);
#endif
