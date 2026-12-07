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

/* script integration (script.c) */
int  mod_script_call(unsigned id, uint32_t ret_pc, uint32_t *pc, uint32_t *push);    /* 0xE0 */
int  mod_script_resume(uint32_t *pc, uint32_t *push);                                /* at MOD_RESUME */
void mod_script_reset(void);

/* hooks: returns 1 if a Lua hook handled it (result in *out) */
int  mod_hook_int(const char *name, int nargs, const int *args, int *out);
#endif
