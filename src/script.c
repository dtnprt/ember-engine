/* Event script interpreter: runs the scripts stored in the ROM (the same bytecode the GBA game uses). */
#include "game.h"
#include "gen3text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name, *sizes; } cmd_info[] = {
#include "scriptcmds.inc"
};
#define NCMDS ((int)(sizeof cmd_info / sizeof cmd_info[0]))

enum { H_NONE, H_NOP, H_END, H_RETURN, H_CALL, H_GOTO, H_GOTO_IF, H_CALL_IF, H_GOTOSTD, H_CALLSTD, H_GOTOSTD_IF,
       H_CALLSTD_IF, H_LOADWORD, H_SETVAR, H_ADDVAR, H_SUBVAR, H_COPYVAR, H_SETORCOPYVAR, H_CMP_VAR_VAL, H_CMP_VAR_VAR,
       H_SETFLAG, H_CLEARFLAG, H_CHECKFLAG, H_LOCK, H_LOCKALL, H_RELEASE, H_RELEASEALL, H_FACEPLAYER, H_MESSAGE,
       H_WAITMESSAGE, H_CLOSEMESSAGE, H_WAITBUTTON, H_DELAY, H_SPECIALVAR, H_YESNO, H_RANDOM, H_TURNOBJECT,
       H_WARP, H_TRAINERBATTLE, H_GETPLAYERXY, H_REMOVEOBJECT, H_APPLYMOVE, H_WAITMOVE, H_ADDOBJECT, H_SETOBJXY, H_GIVEMON, H_SETWILD, H_DOWILD, H_SPECIAL, H_BUFSPECIES, H_BUFMOVE, H_BUFLEAD, H_PARTYSIZE, H_BUFNUM, H_BUFPARTYNICK };

static const struct { const char *name; int h; } handlers[] = {
    {"nop", H_NOP}, {"nop1", H_NOP}, {"end", H_END}, {"return", H_RETURN}, {"call", H_CALL}, {"goto", H_GOTO},
    {"goto_if", H_GOTO_IF}, {"call_if", H_CALL_IF}, {"gotostd", H_GOTOSTD}, {"callstd", H_CALLSTD},
    {"gotostd_if", H_GOTOSTD_IF}, {"callstd_if", H_CALLSTD_IF}, {"loadword", H_LOADWORD}, {"setvar", H_SETVAR},
    {"addvar", H_ADDVAR}, {"subvar", H_SUBVAR}, {"copyvar", H_COPYVAR}, {"setorcopyvar", H_SETORCOPYVAR},
    {"compare_var_to_value", H_CMP_VAR_VAL}, {"compare_var_to_var", H_CMP_VAR_VAR}, {"setflag", H_SETFLAG},
    {"clearflag", H_CLEARFLAG}, {"checkflag", H_CHECKFLAG}, {"lock", H_LOCK}, {"lockall", H_LOCKALL},
    {"release", H_RELEASE}, {"releaseall", H_RELEASEALL}, {"faceplayer", H_FACEPLAYER}, {"message", H_MESSAGE},
    {"waitmessage", H_WAITMESSAGE}, {"closemessage", H_CLOSEMESSAGE}, {"waitbuttonpress", H_WAITBUTTON},
    {"delay", H_DELAY}, {"specialvar", H_SPECIALVAR}, {"yesnobox", H_YESNO}, {"random", H_RANDOM},
    {"turnobject", H_TURNOBJECT}, {"warp", H_WARP}, {"warpsilent", H_WARP}, {"warpdoor", H_WARP},
    {"warpteleport", H_WARP}, {"trainerbattle", H_TRAINERBATTLE}, {"getplayerxy", H_GETPLAYERXY},
    {"removeobject", H_REMOVEOBJECT}, {"givemon", H_GIVEMON}, {"setwildbattle", H_SETWILD}, {"dowildbattle", H_DOWILD}, {"special", H_SPECIAL},
    {"bufferspeciesname", H_BUFSPECIES}, {"buffermovename", H_BUFMOVE}, {"bufferleadmonspeciesname", H_BUFLEAD},
    {"getpartysize", H_PARTYSIZE}, {"buffernumberstring", H_BUFNUM}, {"bufferpartymonnick", H_BUFPARTYNICK},
    {"addobject", H_ADDOBJECT}, {"setobjectxy", H_SETOBJXY}, {"setobjectxyperm", H_SETOBJXY}, {"applymovement", H_APPLYMOVE}, {"waitmovement", H_WAITMOVE},
};

static const char *const special_names[] = {
#include "specials.inc"
};

static uint8_t hmap[256];
static int hinit;

static void init_handlers(void)
{
    int i, k;
    for (i = 0; i < NCMDS; i++)
        for (k = 0; k < (int)(sizeof handlers / sizeof *handlers); k++)
            if (!strcmp(cmd_info[i].name, handlers[k].name)) hmap[i] = (uint8_t)handlers[k].h;
    hinit = 1;
}

/* ---- flags / vars ------------------------------------------------------------ */

int flag_get(const Game *g, unsigned id) { id &= 0xFFF; return (g->save.flags[id >> 3] >> (id & 7)) & 1; }
void flag_set(Game *g, unsigned id, int v)
{
    id &= 0xFFF;
    if (v) g->save.flags[id >> 3] |= (uint8_t)(1 << (id & 7)); else g->save.flags[id >> 3] &= (uint8_t)~(1 << (id & 7));
}
static uint16_t *var_ptr(Game *g, unsigned id)
{
    static uint16_t dummy;
    if (id >= 0x8000 && id < 0x8020) return &g->save.svars[id - 0x8000];
    if (id >= 0x4000 && id < 0x4100) return &g->save.vars[id - 0x4000];
    dummy = 0;
    return &dummy;
}
static unsigned var_get(Game *g, unsigned id) { return *var_ptr(g, id); }

/* ---- bytecode reading --------------------------------------------------------- */

static const Rom *R;
static uint8_t  rb(Script *s) { return s->pc < R->size ? R->data[s->pc++] : 0xFF; }
static unsigned rh(Script *s) { unsigned a = rb(s); return a | rb(s) << 8; }
static uint32_t rw(Script *s) { uint32_t a = rh(s); return a | (uint32_t)rh(s) << 16; }
static uint32_t rom_target(uint32_t w) { return (w >> 24) == 8 ? w & 0xFFFFFF : 0xFFFFFFFFu; }

static int cond_true(int cond, int cmp)
{
    static const uint8_t t[6][3] = { {1,0,0}, {0,1,0}, {0,0,1}, {1,1,0}, {0,1,1}, {1,0,1} };
    return cond >= 0 && cond < 6 && t[cond][cmp];
}

static void jump(Script *s, uint32_t w) { uint32_t t = rom_target(w); if (t == 0xFFFFFFFFu) s->active = 0; else s->pc = t; }
static void call(Script *s, uint32_t w)
{
    uint32_t t = rom_target(w);
    if (t == 0xFFFFFFFFu || s->sp >= 20) { s->active = 0; return; }
    s->stack[s->sp++] = s->pc; s->pc = t;
}

static uint32_t std_script(Game *g, unsigned n)
{
    uint32_t tbl;
    int tgt = g->world->rom->profile && g->world->rom->profile->lang == LANG_DE;
    if (symmap_lookup(g->world->sym, "gStdScripts", tgt, &tbl) || n >= 10) return 0;
    return rom_u32(g->world->rom, tbl + n * 4);
}

void script_start(Game *g, uint32_t addr, int talk_obj)
{
    Script *s = &g->script;
    if (!hinit) init_handlers();
    memset(s, 0, sizeof *s);
    if (rom_target(addr) == 0xFFFFFFFFu) return;
    s->active = 1; s->pc = addr & 0xFFFFFF; s->talk_obj = talk_obj;
    R = g->world->rom;
}

void script_run(Game *g)
{
    Script *s = &g->script;
    int guard = 0;
    R = g->world->rom;
    while (s->active && guard++ < 20000) {
        unsigned op, i;
        int h;
        if (s->wait == 1) { if (g->msg.state == MSG_DONE || g->msg.state == MSG_IDLE) s->wait = 0; else return; }
        if (s->wait == 2) { if (g->pressed & (BTN_A | BTN_B)) { g->pressed = 0; s->wait = 0; } else return; }       /* A/B edge flag set by game */
        if (s->wait == 7) {
            if (g->msg.state != MSG_DONE && g->msg.state != MSG_IDLE) return;
            if (!(g->pressed & (BTN_A | BTN_B))) return;
            g->pressed = 0; game_msg_close(g);
            battle_start_trainer(g, (unsigned)s->pending_trainer, s->pending_win, 0);
            flag_set(g, 0x500 + (unsigned)s->pending_trainer, 1);
            s->after_battle_text = s->pending_win; s->wait = 6;
            return;
        }
        if (s->wait == 6) { if (g->bt.active) return; s->wait = 0;
            if (g->bt.outcome == 0 && s->after_battle_text && rom_target(s->after_battle_text) != 0xFFFFFFFFu) {
                game_msg_show(g, R->data + (s->after_battle_text & 0xFFFFFF)); s->after_battle_text = 0; s->wait = 1; } }
        if (s->wait == 5) { if (g->yesno) return; s->wait = 0; }
        if (s->wait == 4) { if (game_movement_busy(g, s->wait_id)) return; s->wait = 0; }
        if (s->wait == 3) { if (s->wait_frames-- > 0) return; s->wait = 0; }
        op = rb(s);
        if ((int)op >= NCMDS) { s->active = 0; break; }
        h = hmap[op];
        if (getenv("POKE_TRACE")) fprintf(stderr, "  %06x %s\n", s->pc - 1, cmd_info[op].name);
        switch (h) {
        case H_NOP: break;
        case H_END: if (s->sp > 0 && 0) s->pc = s->stack[--s->sp]; else s->active = 0; break;
        case H_RETURN: if (s->sp > 0) s->pc = s->stack[--s->sp]; else s->active = 0; break;
        case H_CALL: call(s, rw(s)); break;
        case H_GOTO: jump(s, rw(s)); break;
        case H_GOTO_IF: { int c = rb(s); uint32_t w = rw(s); if (cond_true(c, s->cmp)) jump(s, w); break; }
        case H_CALL_IF: { int c = rb(s); uint32_t w = rw(s); if (cond_true(c, s->cmp)) call(s, w); break; }
        case H_GOTOSTD: jump(s, std_script(g, rb(s))); break;
        case H_CALLSTD: call(s, std_script(g, rb(s))); break;
        case H_GOTOSTD_IF: { int c = rb(s); uint32_t w = std_script(g, rb(s)); if (cond_true(c, s->cmp)) jump(s, w); break; }
        case H_CALLSTD_IF: { int c = rb(s); uint32_t w = std_script(g, rb(s)); if (cond_true(c, s->cmp)) call(s, w); break; }
        case H_LOADWORD: { unsigned k = rb(s); uint32_t w = rw(s); if (k < 4) s->data[k] = w; break; }
        case H_SETVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)rh(s); break; }
        case H_ADDVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)(var_get(g, v) + rh(s)); break; }
        case H_SUBVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)(var_get(g, v) - rh(s)); break; }
        case H_COPYVAR: { unsigned d = rh(s), sr = rh(s); *var_ptr(g, d) = (uint16_t)var_get(g, sr); break; }
        case H_SETORCOPYVAR: { unsigned d = rh(s), sr = rh(s); *var_ptr(g, d) = (uint16_t)((sr >= 0x4000) ? var_get(g, sr) : sr); break; }
        case H_CMP_VAR_VAL: { unsigned a = var_get(g, rh(s)), b = rh(s); s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case H_CMP_VAR_VAR: { unsigned a = var_get(g, rh(s)), b = var_get(g, rh(s)); s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case H_SETFLAG: flag_set(g, rh(s), 1); break;
        case H_CLEARFLAG: flag_set(g, rh(s), 0); break;
        case H_CHECKFLAG: s->cmp = flag_get(g, rh(s)) ? 1 : 0; break;
        case H_LOCK: case H_LOCKALL: s->locked = 1; break;
        case H_RELEASE: case H_RELEASEALL: game_msg_close(g); s->locked = 0; break;
        case H_FACEPLAYER: game_face_player(g, s->talk_obj); break;
        case H_MESSAGE: {
            uint32_t w = rw(s), t = rom_target(w ? w : s->data[0]);
            if (t != 0xFFFFFFFFu) game_msg_show(g, R->data + t);
            break; }
        case H_WAITMESSAGE: s->wait = 1; break;
        case H_CLOSEMESSAGE: game_msg_close(g); break;
        case H_WAITBUTTON: s->wait = 2; break;
        case H_DELAY: s->wait = 3; s->wait_frames = (int)rh(s); break;
        case H_SPECIALVAR: { unsigned v = rh(s); (void)rh(s); *var_ptr(g, v) = 0; break; }
        case H_YESNO: rb(s); rb(s); g->yesno = 1; g->yn_cur = 0; s->wait = 5; break;
        case H_RANDOM: { unsigned n = rh(s); g->save.svars[0xD] = (uint16_t)(n ? (unsigned)rand() % n : 0); break; }
        case H_TURNOBJECT: { unsigned id = rh(s); int d = rb(s), k;
            for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) g->objs[k].facing = d == 1 ? DIR_SOUTH : d == 2 ? DIR_NORTH : d == 3 ? DIR_WEST : DIR_EAST;
            break; }
        case H_REMOVEOBJECT: { unsigned id = rh(s); int k;
            for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) g->objs[k].hidden = 1;
            break; }
        case H_APPLYMOVE: { unsigned id = rh(s); uint32_t t = rom_target(rw(s)); if (id == 0) id = s->last_id;
            s->last_id = (int)id; if (t != 0xFFFFFFFFu) game_apply_movement(g, id, t); break; }
        case H_WAITMOVE: { unsigned id = rh(s); s->wait_id = (int)(id ? id : (unsigned)s->last_id); s->wait = 4; break; }
        case H_ADDOBJECT: { unsigned id = rh(s); int k;
            for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) g->objs[k].hidden = 0;
            break; }
        case H_SETOBJXY: { unsigned id = rh(s); int x = (int16_t)rh(s), y = (int16_t)rh(s), k;
            for (k = 0; k < g->map.nobj; k++) if (g->map.obj[k].local_id == id) { g->map.obj[k].x = (int16_t)x; g->map.obj[k].y = (int16_t)y; }
            break; }
        case H_WARP: { int grp = rb(s), num = rb(s), wid = (int8_t)rb(s), x = (int16_t)rh(s), y = (int16_t)rh(s);
            game_warp(g, grp, num, wid, x, y); s->active = 0; break; }
        case H_GETPLAYERXY: { unsigned a = rh(s), b = rh(s); *var_ptr(g, a) = (uint16_t)g->x; *var_ptr(g, b) = (uint16_t)g->y; break; }
        case H_TRAINERBATTLE: {
            static const uint8_t ptrs[10] = {2, 3, 3, 1, 3, 2, 4, 3, 4, 2};
            unsigned type = rb(s), tid = rh(s), lid = rh(s), np = type < 10 ? ptrs[type] : 0;
            uint32_t p[4] = {0, 0, 0, 0};
            for (i = 0; i < np; i++) { uint32_t w = rw(s); if (i < 4) p[i] = w; }
            (void)lid;
            if (type == 9) {                                  /* early rival: always fights; p0 = defeat, p1 = victory text */
                battle_start_trainer(g, tid, p[0], p[1]);
                s->wait = 6; s->after_battle_text = p[0];
            } else if (!flag_get(g, 0x500 + tid) && g->bt.active == 0) {
                uint32_t intro = type == 3 ? 0 : p[0], win = type == 3 ? p[0] : p[1];
                if (intro && rom_target(intro) != 0xFFFFFFFFu) { game_msg_show(g, R->data + (intro & 0xFFFFFF)); s->wait_intro = 1; }
                s->pending_trainer = (int)tid; s->pending_win = win;
                if (!s->wait_intro) { battle_start_trainer(g, tid, win, 0); s->wait = 6; s->after_battle_text = win; flag_set(g, 0x500 + tid, 1); }
                else { s->wait = 7; }
            }
            break; }
        case H_GIVEMON: { unsigned sp = rh(s); int lv = rb(s); rh(s); rw(s); rw(s); rb(s);
            game_give_mon(g, sp, lv); g->save.svars[0xD] = 0; break; }
        case H_SETWILD: { unsigned sp = rh(s); int lv = rb(s); rh(s); s->wild_species = (int)sp; s->wild_level = lv; break; }
        case H_DOWILD: battle_start_wild(g, (unsigned)s->wild_species, s->wild_level); s->wait = 6; break;
        case H_SPECIAL: { unsigned n = rh(s);
            const char *nm = n < sizeof special_names / sizeof *special_names ? special_names[n] : "";
            if (!strcmp(nm, "HealPlayerParty")) {
                int k, m;
                for (k = 0; k < g->nparty; k++) { g->party[k].hp = g->party[k].maxhp; g->party[k].status = 0;
                    for (m = 0; m < 4; m++) if (g->party[k].moves[m]) { MoveData md; if (!move_data(g->world, g->party[k].moves[m], &md)) g->party[k].pp[m] = md.pp; } }
            } else if (getenv("POKE_DEBUG")) fprintf(stderr, "script: unimplemented special %s\n", nm);
            break; }
        case H_BUFSPECIES: { unsigned id = rb(s), sp = rh(s); if (id < 3) species_name(g->world, sp, g->str_var[id]); break; }
        case H_BUFMOVE: { unsigned id = rb(s), mv = rh(s); if (id < 3) move_name(g->world, mv, g->str_var[id]); break; }
        case H_BUFLEAD: { unsigned id = rb(s); if (id < 3 && g->nparty) species_name(g->world, g->party[0].species, g->str_var[id]); break; }
        case H_BUFPARTYNICK: { unsigned id = rb(s), sl = rh(s); (void)var_get(g, sl); if (id < 3 && g->nparty) species_name(g->world, g->party[0].species, g->str_var[id]); break; }
        case H_BUFNUM: { unsigned id = rb(s), v = rh(s); char t[16]; if (v >= 0x4000) v = var_get(g, v); if (id < 3) { snprintf(t, sizeof t, "%u", v); gen3_encode(t, g->str_var[id], 32); } break; }
        case H_PARTYSIZE: g->save.svars[0xD] = (uint16_t)g->nparty; break;
        default: {                               /* unimplemented: skip its arguments */
            const char *sz = cmd_info[op].sizes;
            for (; *sz; sz++) { if (*sz == '1') rb(s); else if (*sz == '2') rh(s); else if (*sz == '4') rw(s); }
            if (getenv("POKE_DEBUG")) fprintf(stderr, "script: unimplemented %s (0x%02x)\n", cmd_info[op].name, op);
        }
        }
    }
}
