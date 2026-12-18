/* Event script interpreter: runs the scripts stored in the ROM (the same bytecode the GBA game uses). */
#include "game.h"
#include "gamedata.h"
#include "mod.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name, *sizes; } CmdInfo;
static const CmdInfo cmds_frlg[] = {
#include "scriptcmds.inc"
};
static const CmdInfo cmds_rs[] = {                         /* Ruby/Sapphire: names normalised to FireRed's */
#include "scriptcmds_rs.inc"
};
static const CmdInfo cmds_e[] = {                          /* Emerald */
#include "scriptcmds_e.inc"
};
static const CmdInfo *cmd_info = cmds_frlg;                /* the table of the running game's family */
static int ncmds = (int)(sizeof cmds_frlg / sizeof cmds_frlg[0]);
static int fam_inited = -1;
static int rot_trick, rot_n, rot_obj[64];                     /* the rotating tile puzzle in progress */
#define NCMDS ncmds
#define AT(op) (strstr(cmd_info[op].name, "at") && cmd_info[op].name[strlen(cmd_info[op].name) - 1] == 't' && cmd_info[op].name[strlen(cmd_info[op].name) - 2] == 'a')

static const char *const specials_frlg[] = {
#include "specials.inc"
};
static const char *const specials_rs[] = {
#include "specials_rs.inc"
};
static const char *const specials_e[] = {
#include "specials_e.inc"
};
static const char *const *special_names = specials_frlg;
static unsigned nspecials = (unsigned)(sizeof specials_frlg / sizeof *specials_frlg);
#define NSPECIALS nspecials

/* waits */
enum { W_NONE, W_MSG, W_BUTTON, W_DELAY, W_MOVE, W_YESNO, W_BATTLE, W_TRAINER_INTRO, W_UI, W_FADE, W_FANFARE, W_DOOR };

static uint8_t opc[256];          /* opcode -> handler id */
static int inited;

enum {
    C_UNKNOWN, C_NOP, C_END, C_RETURN, C_CALL, C_GOTO, C_GOTO_IF, C_CALL_IF, C_GOTOSTD, C_CALLSTD, C_GOTOSTD_IF, C_CALLSTD_IF,
    C_LOADWORD, C_LOADBYTE, C_SETVAR, C_ADDVAR, C_SUBVAR, C_COPYVAR, C_SETORCOPYVAR, C_CMP_VV, C_CMP_VAR_VAR, C_CMP_LL, C_CMP_LV,
    C_SETFLAG, C_CLEARFLAG, C_CHECKFLAG, C_LOCK, C_RELEASE, C_FACEPLAYER, C_MESSAGE, C_WAITMESSAGE, C_CLOSEMESSAGE, C_WAITBUTTON,
    C_DELAY, C_SPECIAL, C_SPECIALVAR, C_YESNO, C_RANDOM, C_TURNOBJECT, C_WARP, C_WARPHOLE, C_SETWARP, C_TRAINERBATTLE,
    C_DOTRAINERBATTLE, C_GOTOPOSTBATTLE, C_GOTOBEATEN, C_CHECKTRAINERFLAG, C_SETTRAINERFLAG, C_CLEARTRAINERFLAG,
    C_GETPLAYERXY, C_REMOVEOBJECT, C_ADDOBJECT, C_APPLYMOVE, C_WAITMOVE, C_SETOBJXY, C_SETOBJXYPERM, C_COPYOBJXY, C_SETMOVETYPE,
    C_SHOWOBJ, C_HIDEOBJ, C_GIVEMON, C_GIVEEGG, C_SETMONMOVE, C_CHECKPARTYMOVE, C_SETWILD, C_DOWILD,
    C_BUFSPECIES, C_BUFLEAD, C_BUFNICK, C_BUFITEM, C_BUFMOVE, C_BUFNUM, C_BUFSTD, C_BUFSTRING, C_BUFITEMPLURAL, C_PARTYSIZE,
    C_ADDITEM, C_REMOVEITEM, C_CHECKITEMSPACE, C_CHECKITEM, C_CHECKITEMTYPE, C_ADDMONEY, C_REMOVEMONEY, C_CHECKMONEY,
    C_MONEYBOX, C_HIDEMONEYBOX, C_POKEMART, C_MULTICHOICE, C_MULTICHOICEDEF, C_MULTICHOICEGRID, C_SHOWMONPIC, C_HIDEMONPIC,
    C_PLAYSE, C_PLAYFANFARE, C_WAITFANFARE, C_PLAYBGM, C_SAVEBGM, C_FADEDEFAULTBGM, C_FADENEWBGM, C_FADEOUTBGM,
    C_FADESCREEN, C_FADESCREENSPEED, C_SETRESPAWN, C_CHECKGENDER, C_PLAYMONCRY, C_SETMETATILE, C_ROTINIT, C_ROTMOVE, C_ROTTURN, C_SETSTEPCB, C_SETFLASH, C_ANIMFLASH, C_CHECKCOINS, C_ADDCOINS,
    C_REMOVECOINS, C_COINSBOX, C_HIDECOINSBOX, C_SLOTS, C_SETWEATHER, C_RESETWEATHER, C_DOWEATHER, C_SETMAPLAYOUT, C_INCGAMESTAT, C_WAITSE, C_WAITMONCRY, C_TEXTCOLOR, C_BUFBOXNAME, C_WAITSTATE, C_MSGAUTO, C_VGOTO, C_VCALL, C_VGOTO_IF, C_VCALL_IF, C_VMESSAGE, C_VBUFMSG, C_VBUFSTRING,
    C_SETVADDR, C_SETWORLDMAPFLAG, C_SETMYSTERY, C_COMPARESTAT, C_RETURNRAM, C_OPENDOOR, C_CLOSEDOOR, C_WAITDOOR, C_SETFLDARG, C_DOFLDEFF, C_WAITFLDEFF,
    C_COUNT
};

static const struct { const char *name; int h; } handlers[] = {
    {"nop", C_NOP}, {"nop1", C_NOP}, {"end", C_END}, {"return", C_RETURN}, {"call", C_CALL}, {"goto", C_GOTO},
    {"goto_if", C_GOTO_IF}, {"call_if", C_CALL_IF}, {"gotostd", C_GOTOSTD}, {"callstd", C_CALLSTD},
    {"gotostd_if", C_GOTOSTD_IF}, {"callstd_if", C_CALLSTD_IF}, {"returnram", C_RETURNRAM}, {"endram", C_RETURNRAM},
    {"loadword", C_LOADWORD}, {"loadbyte", C_LOADBYTE}, {"setvar", C_SETVAR},
    {"addvar", C_ADDVAR}, {"subvar", C_SUBVAR}, {"copyvar", C_COPYVAR}, {"setorcopyvar", C_SETORCOPYVAR},
    {"compare_var_to_value", C_CMP_VV}, {"compare_var_to_var", C_CMP_VAR_VAR}, {"compare_local_to_local", C_CMP_LL},
    {"compare_local_to_value", C_CMP_LV}, {"setflag", C_SETFLAG},
    {"clearflag", C_CLEARFLAG}, {"checkflag", C_CHECKFLAG}, {"lock", C_LOCK}, {"lockall", C_LOCK},
    {"release", C_RELEASE}, {"releaseall", C_RELEASE}, {"faceplayer", C_FACEPLAYER}, {"message", C_MESSAGE},
    {"waitmessage", C_WAITMESSAGE}, {"closemessage", C_CLOSEMESSAGE}, {"waitbuttonpress", C_WAITBUTTON},
    {"delay", C_DELAY}, {"special", C_SPECIAL}, {"specialvar", C_SPECIALVAR}, {"yesnobox", C_YESNO}, {"random", C_RANDOM},
    {"turnobject", C_TURNOBJECT}, {"warp", C_WARP}, {"warpsilent", C_WARP}, {"warpdoor", C_WARP},
    {"warpteleport", C_WARP}, {"warpspinenter", C_WARP}, {"warphole", C_WARPHOLE}, {"setwarp", C_SETWARP},
    {"setdynamicwarp", C_SETWARP}, {"setdivewarp", C_SETWARP}, {"setholewarp", C_SETWARP}, {"setescapewarp", C_SETWARP},
    {"trainerbattle", C_TRAINERBATTLE}, {"dotrainerbattle", C_DOTRAINERBATTLE}, {"gotopostbattlescript", C_GOTOPOSTBATTLE},
    {"gotobeatenscript", C_GOTOBEATEN}, {"checktrainerflag", C_CHECKTRAINERFLAG}, {"settrainerflag", C_SETTRAINERFLAG},
    {"cleartrainerflag", C_CLEARTRAINERFLAG}, {"getplayerxy", C_GETPLAYERXY},
    {"removeobject", C_REMOVEOBJECT}, {"removeobjectat", C_REMOVEOBJECT}, {"addobject", C_ADDOBJECT}, {"addobjectat", C_ADDOBJECT},
    {"applymovement", C_APPLYMOVE}, {"applymovementat", C_APPLYMOVE}, {"waitmovement", C_WAITMOVE}, {"waitmovementat", C_WAITMOVE},
    {"setobjectxy", C_SETOBJXY}, {"setobjectxyperm", C_SETOBJXYPERM}, {"copyobjectxytoperm", C_COPYOBJXY},
    {"setobjectmovementtype", C_SETMOVETYPE}, {"showobjectat", C_SHOWOBJ}, {"hideobjectat", C_HIDEOBJ},
    {"givemon", C_GIVEMON}, {"giveegg", C_GIVEEGG}, {"setmonmove", C_SETMONMOVE}, {"checkpartymove", C_CHECKPARTYMOVE},
    {"setwildbattle", C_SETWILD}, {"dowildbattle", C_DOWILD},
    {"bufferspeciesname", C_BUFSPECIES}, {"bufferleadmonspeciesname", C_BUFLEAD}, {"bufferpartymonnick", C_BUFNICK},
    {"bufferitemname", C_BUFITEM}, {"buffermovename", C_BUFMOVE}, {"buffernumberstring", C_BUFNUM}, {"bufferstdstring", C_BUFSTD},
    {"bufferstring", C_BUFSTRING}, {"bufferitemnameplural", C_BUFITEMPLURAL}, {"getpartysize", C_PARTYSIZE},
    {"additem", C_ADDITEM}, {"addpcitem", C_ADDITEM}, {"removeitem", C_REMOVEITEM}, {"checkitemspace", C_CHECKITEMSPACE},
    {"checkitem", C_CHECKITEM}, {"checkpcitem", C_CHECKITEM}, {"checkitemtype", C_CHECKITEMTYPE},
    {"addmoney", C_ADDMONEY}, {"removemoney", C_REMOVEMONEY}, {"checkmoney", C_CHECKMONEY},
    {"showmoneybox", C_MONEYBOX}, {"updatemoneybox", C_MONEYBOX}, {"hidemoneybox", C_HIDEMONEYBOX},
    {"pokemart", C_POKEMART}, {"multichoice", C_MULTICHOICE}, {"multichoicedefault", C_MULTICHOICEDEF},
    {"multichoicegrid", C_MULTICHOICEGRID}, {"showmonpic", C_SHOWMONPIC}, {"hidemonpic", C_HIDEMONPIC},
    {"playse", C_PLAYSE}, {"playfanfare", C_PLAYFANFARE}, {"waitfanfare", C_WAITFANFARE}, {"playbgm", C_PLAYBGM},
    {"savebgm", C_SAVEBGM}, {"fadedefaultbgm", C_FADEDEFAULTBGM}, {"fadenewbgm", C_FADENEWBGM}, {"fadeoutbgm", C_FADEOUTBGM},
    {"fadescreen", C_FADESCREEN}, {"fadescreenspeed", C_FADESCREENSPEED}, {"setrespawn", C_SETRESPAWN},
    {"checkplayergender", C_CHECKGENDER}, {"playmoncry", C_PLAYMONCRY}, {"setmetatile", C_SETMETATILE}, {"initrotatingtilepuzzle", C_ROTINIT}, {"moverotatingtileobjects", C_ROTMOVE}, {"turnrotatingtileobjects", C_ROTTURN}, {"setstepcallback", C_SETSTEPCB}, {"setflashlevel", C_SETFLASH}, {"setflashradius", C_SETFLASH}, {"animateflash", C_ANIMFLASH},
    {"checkcoins", C_CHECKCOINS}, {"addcoins", C_ADDCOINS}, {"removecoins", C_REMOVECOINS}, {"waitstate", C_WAITSTATE},
    {"showcoinsbox", C_COINSBOX}, {"updatecoinsbox", C_COINSBOX}, {"hidecoinsbox", C_HIDECOINSBOX}, {"playslotmachine", C_SLOTS},
    {"setweather", C_SETWEATHER}, {"resetweather", C_RESETWEATHER}, {"doweather", C_DOWEATHER}, {"setmaplayoutindex", C_SETMAPLAYOUT}, {"incrementgamestat", C_INCGAMESTAT}, {"waitse", C_WAITSE}, {"waitmoncry", C_WAITMONCRY},
    {"textcolor", C_TEXTCOLOR}, {"bufferboxname", C_BUFBOXNAME},
    {"messageautoscroll", C_MSGAUTO}, {"vgoto", C_VGOTO}, {"vcall", C_VCALL}, {"vgoto_if", C_VGOTO_IF}, {"vcall_if", C_VCALL_IF},
    {"vmessage", C_VMESSAGE}, {"vbuffermessage", C_VBUFMSG}, {"vbufferstring", C_VBUFSTRING}, {"setvaddress", C_SETVADDR},
    {"setfieldeffectargument", C_SETFLDARG}, {"dofieldeffect", C_DOFLDEFF}, {"waitfieldeffect", C_WAITFLDEFF},
    {"opendoor", C_OPENDOOR}, {"closedoor", C_CLOSEDOOR}, {"waitdooranim", C_WAITDOOR},
    {"setworldmapflag", C_SETWORLDMAPFLAG}, {"setmysteryeventstatus", C_SETMYSTERY}, {"comparestat", C_COMPARESTAT},
};

static void init_handlers(void)
{
    int i, k;
    memset(opc, 0, sizeof opc);
    for (i = 0; i < NCMDS && i < 256; i++)
        for (k = 0; k < (int)(sizeof handlers / sizeof *handlers); k++)
            if (!strcmp(cmd_info[i].name, handlers[k].name)) opc[i] = (uint8_t)handlers[k].h;
    inited = 1;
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
/* co-op: an item a script gave or took, for the other players' bags (coop.c) */
static void coop_item(Game *g, unsigned item, int qty)
{
    if (!g->coop_color || g->ncoop_items >= 8) return;
    g->coop_items[g->ncoop_items][0] = (int)item; g->coop_items[g->ncoop_items][1] = qty; g->ncoop_items++;
}

unsigned var_value(Game *g, unsigned id) { return var_get(g, id); }
void var_set(Game *g, unsigned id, unsigned v) { *var_ptr(g, id) = (uint16_t)v; }
const char *script_cmd_name(int op, const char **sizes)
{
    if (op < 0 || op >= NCMDS) return NULL;
    if (sizes) *sizes = cmd_info[op].sizes;
    return cmd_info[op].name;
}
const char *script_special_name(unsigned id) { return id < NSPECIALS ? special_names[id] : NULL; }
int script_special_find(const char *name)
{
    unsigned i;
    for (i = 0; i < NSPECIALS; i++) if (!strcmp(special_names[i], name)) return (int)i;
    return -1;
}
int script_cond(Game *g, int cond);
int script_cmd_find(const char *name, const char **sizes)
{
    int i;
    for (i = 0; i < NCMDS; i++) if (!strcmp(cmd_info[i].name, name)) { *sizes = cmd_info[i].sizes; return i; }
    return -1;
}
/* VarGet semantics: ids that are not variables are literal values */
int script_quiet;                                     /* game_preview_map: no unimplemented-command reports */
static int script_debug(void) { return !script_quiet && getenv("POKE_DEBUG"); }
static unsigned var_or_val(Game *g, unsigned id) { return (id >= 0x4000 && id < 0x4100) || (id >= 0x8000 && id < 0x8020) ? var_get(g, id) : id; }

/* ---- bytecode reading --------------------------------------------------------- */

static const Rom *R;
static uint8_t  rb(Script *s) { return s->pc < R->size ? R->data[s->pc++] : 0xFF; }
static unsigned rh(Script *s) { unsigned a = rb(s); return a | rb(s) << 8; }
static uint32_t rw(Script *s) { uint32_t a = rh(s); return a | (uint32_t)rh(s) << 16; }
/* gStringVar1..4 (RAM addresses used directly by some scripts) */
static const uint8_t *ram_text(Game *g, uint32_t a)
{
    int k;
    for (k = 0; k < 3; k++) g->str_var[k][sizeof g->str_var[k] - 1] = 0xFF;    /* never read past a buffer */
    g->str_var4[sizeof g->str_var4 - 1] = 0xFF;
    switch (a) {
    case 0x02021CD0u: return g->str_var[0];
    case 0x02021CF0u: return g->str_var[1];
    case 0x02021D04u: return g->str_var[2];
    case 0x02021D18u: return g->str_var4;
    default: return NULL;
    }
}

static uint32_t rom_target(uint32_t w) { return (w >> 24) == 8 && (w & 0xFFFFFF) < R->size ? w & 0xFFFFFF : 0xFFFFFFFFu; }

static int cond_true(int cond, int cmp)
{
    static const uint8_t t[6][3] = { {1,0,0}, {0,1,0}, {0,0,1}, {1,1,0}, {0,1,1}, {1,0,1} };
    return cond >= 0 && cond < 6 && t[cond][cmp];
}

int script_cond(Game *g, int cond) { return cond_true(cond, g->script.cmp); }

static void jump(Script *s, uint32_t w) { uint32_t t = rom_target(w); if (t == 0xFFFFFFFFu) s->active = 0; else s->pc = t; }
static void call(Script *s, uint32_t w)
{
    uint32_t t = rom_target(w);
    if (t == 0xFFFFFFFFu || s->sp >= 20) { s->active = 0; return; }
    s->stack[s->sp++] = s->pc; s->pc = t;
}

static uint32_t std_script(Game *g, unsigned n)
{
    uint32_t tbl = world_script(g->world, "gStdScripts") & 0xFFFFFF;
    if (!tbl || n >= (rom_family(g->world->rom) == FAM_E ? 11u : 10u)) return 0;
    return rom_u32(g->world->code, tbl + n * 4);
}

/* pick the command table of the game's family (FireRed/LeafGreen or Ruby/Sapphire) */
void script_set_family(int fam)
{
    if (fam == fam_inited) return;
    if (fam == FAM_RS) {
        cmd_info = cmds_rs; ncmds = (int)(sizeof cmds_rs / sizeof cmds_rs[0]);
        special_names = specials_rs; nspecials = (unsigned)(sizeof specials_rs / sizeof *specials_rs);
    } else if (fam == FAM_E) {
        cmd_info = cmds_e; ncmds = (int)(sizeof cmds_e / sizeof cmds_e[0]);
        special_names = specials_e; nspecials = (unsigned)(sizeof specials_e / sizeof *specials_e);
    } else {
        cmd_info = cmds_frlg; ncmds = (int)(sizeof cmds_frlg / sizeof cmds_frlg[0]);
        special_names = specials_frlg; nspecials = (unsigned)(sizeof specials_frlg / sizeof *specials_frlg);
    }
    fam_inited = fam;
    init_handlers();
}

void script_start(Game *g, uint32_t addr, int talk_obj)
{
    Script *s = &g->script;
    script_set_family(rom_family(g->world->rom));
    if (!inited) init_handlers();
    if (!script_quiet) mod_script_reset();               /* a preview must not touch the game's Lua script */
    memset(s, 0, sizeof *s);
    R = g->world->code;
    if (rom_target(addr) == 0xFFFFFFFFu) return;
    s->active = 1; s->pc = addr & 0xFFFFFF; s->talk_obj = talk_obj;
    if (talk_obj >= 0 && talk_obj < g->map.nobj) g->save.svars[0xF] = g->map.obj[talk_obj].local_id;
    g->save.svars[0xC] = (uint16_t)g->facing;
}

static void copy_str(uint8_t *dst, const uint8_t *src, int max)
{
    int k;
    for (k = 0; k < max - 1 && src[k] != 0xFF; k++) dst[k] = src[k];
    dst[k] = 0xFF;
}

static void give_mon_result(Game *g, unsigned species, int level, unsigned item, int egg)
{
    Mon m;
    mon_create(g->world, &m, species, level, (uint32_t)g->frame * 2654435761u + (uint32_t)rand());
    m.item = (uint16_t)item;
    if (egg) egg_make(g, &m);
    if (game_give_mon_full(g, &m) >= 0) g->save.svars[0xD] = 0;
    else if (box_store(g, &m) >= 0) g->save.svars[0xD] = 1;
    else g->save.svars[0xD] = 2;
}

/* ---- specials ------------------------------------------------------------------- */

static unsigned do_special(Game *g, unsigned n)
{
    const char *nm = n < NSPECIALS ? special_names[n] : "";
    int k, m;
    {
        unsigned ret;
        if (extra_special(g, nm, &ret)) { if (g->ui.mode != UI_NONE) g->script.wait = W_UI; return ret; }
    }
    if (!strcmp(nm, "HealPlayerParty") || !strcmp(nm, "ScrSpecial_HealPlayerParty")) {
        for (k = 0; k < g->save.nparty; k++) {
            Mon *p = &g->save.party[k];
            p->hp = p->maxhp; p->status = 0;
            for (m = 0; m < 4; m++) p->pp[m] = (uint8_t)mon_max_pp(g->world, p, m);
        }
        return 0;
    }
    if (!strcmp(nm, "ChangePokemonNickname")) {
        Mon *m = &g->save.party[g->save.svars[4] % 6];
        naming_open(g, 2, m->nick, 10, m->species);
        g->script.wait = W_UI;
        return 0;
    }
    if (!strcmp(nm, "ChangeBoxPokemonNickname")) {
        int b, s;
        for (b = 0; b < 14; b++) for (s = 29; s >= 0; s--)
            if (g->save.box[(g->save.cur_box + b) % 14][s].species) { Mon *m = &g->save.box[(g->save.cur_box + b) % 14][s]; naming_open(g, 2, m->nick, 10, m->species); g->script.wait = W_UI; return 0; }
        if (g->fade) g->fade_dir = -2;
        return 0;
    }
    if (!strcmp(nm, "CreatePCMenu")) { pc_open_menu(g); g->script.wait = W_UI; return 0; }
    if (!strcmp(nm, "GetQuestLogState")) return 0;
    if (!strcmp(nm, "PlayerPC") || !strcmp(nm, "BedroomPC")) { pc_open_items(g); g->script.wait = W_UI; return 0; }
    if (!strcmp(nm, "AnimatePcTurnOn") || !strcmp(nm, "AnimatePcTurnOff") || !strcmp(nm, "Script_SetHelpContext") ||
        !strcmp(nm, "SetHelpContextForMap") || !strcmp(nm, "BackupHelpContext") || !strcmp(nm, "RestoreHelpContext")) return 0;
    if (!strcmp(nm, "SetFlavorTextFlagFromSpecialVars") || !strcmp(nm, "UpdatePickStateFromSpecialVar8005")) return 0;
    if (!strcmp(nm, "GetPlayerFacingDirection")) return (unsigned)g->facing;
    if (!strcmp(nm, "CalculatePlayerPartyCount") || !strcmp(nm, "CountPartyNonEggMons")) { g->save.svars[0xD] = (uint16_t)g->save.nparty; return (unsigned)g->save.nparty; }
    if (!strcmp(nm, "CountPartyAliveNonEggMons_IgnoreVar0x8004Slot") || !strcmp(nm, "CountPartyAliveNonEggMons")) {
        unsigned c = 0;
        for (k = 0; k < g->save.nparty; k++) if (g->save.party[k].hp && k != g->save.svars[4]) c++;
        return c;
    }
    if (!strcmp(nm, "GetBattleOutcome")) {
        static const unsigned map[6] = { 1, 2, 4, 7, 6, 8 };     /* B_OUTCOME_*: won, lost, ran, caught, mon fled, no Safari Balls */
        return g->bt.outcome >= 0 && g->bt.outcome < 6 ? map[g->bt.outcome] : 1;
    }
    if (!strcmp(nm, "ChoosePartyMon") || !strcmp(nm, "ChooseMonForMoveTutor") || !strcmp(nm, "SelectMoveTutorMon") || !strcmp(nm, "ChooseSendDaycareMon")) {
        memset(&g->ui, 0, sizeof g->ui);
        g->ui.mode = UI_PICK_MON; g->ui.purpose = 2;
        g->script.wait = W_UI;
        return 0;
    }
    if (!strcmp(nm, "GetPokedexCount")) {
        unsigned seen = 0, caught = 0;
        for (k = 1; k <= 151; k++) { seen += g->save.seen[k >> 3] >> (k & 7) & 1; caught += g->save.caught[k >> 3] >> (k & 7) & 1; }
        g->save.svars[5] = (uint16_t)seen; g->save.svars[6] = (uint16_t)caught;
        return 0;
    }
    if (!strcmp(nm, "GetStarterSpecies")) return g->save.nparty ? g->save.party[0].species : 0;
    if (!strcmp(nm, "SetSeenMon")) { unsigned sp = g->save.svars[4]; if (sp < 440) g->save.seen[sp >> 3] |= (uint8_t)(1 << (sp & 7)); return 0; }
    if (!strcmp(nm, "BufferMonNickname")) { mon_name(g->world, &g->save.party[g->save.svars[4] % 6], g->str_var[0]); return 0; }
    if (!strcmp(nm, "GetPlayerXY")) { g->save.svars[0] = (uint16_t)g->x; g->save.svars[1] = (uint16_t)g->y; return 0; }
    if (!strcmp(nm, "IsNationalPokedexEnabled")) return 0;
    if (!strcmp(nm, "HasAllKantoMons")) return 0;
    if (!strcmp(nm, "PlayerHasGrassPokemonInParty")) {
        for (k = 0; k < g->save.nparty; k++) { SpeciesData sd; if (!species_data(g->world, g->save.party[k].species, &sd) && (sd.types[0] == 12 || sd.types[1] == 12)) return 1; }
        return 0;
    }
    if (!strcmp(nm, "GetLeadMonFriendship")) return 3;
    if (!strcmp(nm, "ShowPokemonStorageSystemPC")) { game_msg_close(g); pc_open_storage(g); g->script.wait = W_UI; return 0; }
    {
        unsigned ret;
        if (daycare_special(g, nm, &ret)) { if (g->ui.mode != UI_NONE) g->script.wait = W_UI; return ret; }
    }
    if (script_debug()) fprintf(stderr, "script: unimplemented special %s\n", nm);
    return 0;
}

/* ---- main loop ------------------------------------------------------------------- */

static int waiting(Game *g)
{
    Script *s = &g->script;
    switch (s->wait) {
    case W_MSG: if (g->msg.state == MSG_DONE || g->msg.state == MSG_IDLE) s->wait = 0; break;
    case W_BUTTON: if (g->pressed & (BTN_A | BTN_B)) { g->pressed = 0; s->wait = 0; } break;
    case W_DELAY: if (--s->wait_frames <= 0) s->wait = 0; break;
    case W_MOVE: if (!game_movement_busy(g, (unsigned)s->wait_id)) s->wait = 0; break;
    case W_YESNO: if (!g->yesno) s->wait = 0; break;
    case W_UI: if (g->ui.mode == UI_NONE) s->wait = 0; break;
    case W_FADE: if (!g->fade_dir) s->wait = 0; break;
    case W_FANFARE: if (!g->fanfare_busy) s->wait = 0; break;
    case W_DOOR: if (!g->door.active || g->door.done) s->wait = 0; break;
    case W_TRAINER_INTRO:
        if (g->msg.state != MSG_DONE && g->msg.state != MSG_IDLE) break;
        if (!(g->pressed & (BTN_A | BTN_B)) && g->msg.state == MSG_DONE) break;
        g->pressed = 0; game_msg_close(g);
        if (s->pending_trainer <= -2) { unsigned ret; extra_special(g, "StartRematchBattle", &ret); }
        else battle_start_trainer(g, (unsigned)s->pending_trainer, s->pending_win, 0);
        s->wait = W_BATTLE;
        break;
    case W_BATTLE:
        if (g->bt.active) break;
        s->wait = 0;
        if (g->bt.trainer && g->bt.outcome == 0) flag_set(g, 0x500 + (unsigned)g->bt.trainer_id, 1);
        if (g->blackout) { s->active = 0; break; }
        if (s->post_end) { s->post_end = 0; s->active = 0; game_msg_close(g); break; }
        if (g->bt.trainer && !g->bt.early_rival && g->bt.outcome == 0 && g->last_trainer_mode != 3) {   /* no-intro battles continue the script */
            if (s->post_battle) jump(s, s->post_battle);
            else { s->active = 0; game_msg_close(g); }
        }
        break;
    default: s->wait = 0;
    }
    return s->wait != 0;
}

void script_run(Game *g)
{
    Script *s = &g->script;
    int guard = 0;
    R = g->world->code;
    script_set_family(rom_family(g->world->rom));
    if (!inited) init_handlers();
    while (s->active && guard++ < 20000) {
        unsigned op, i;
        if (s->wait && waiting(g)) return;
        if (!s->active) return;
        if (script_quiet && (s->pc == MOD_RESUME || (s->pc < R->size && R->data[s->pc] == MOD_OPCODE))) { s->active = 0; break; }   /* preview: Lua runs on the real game only */
        if (s->pc == MOD_RESUME || (s->pc < R->size && R->data[s->pc] == MOD_OPCODE)) {   /* Lua scripts */
            uint32_t pc, push;
            if (s->pc == MOD_RESUME) mod_script_resume(&pc, &push);
            else { unsigned id; s->pc++; id = rh(s); mod_script_call(id, s->pc, &pc, &push); }
            if (push) { if (s->sp >= 20) { s->active = 0; break; } s->stack[s->sp++] = push; }
            if (pc == 0xFFFFFFFFu) { s->active = 0; break; }
            s->pc = pc;
            continue;
        }
        op = rb(s);
        if ((int)op >= NCMDS) { s->active = 0; break; }
        if (getenv("POKE_TRACE")) fprintf(stderr, "  %06x %s\n", s->pc - 1, cmd_info[op].name);
        switch (opc[op]) {
        case C_NOP: break;
        case C_END: s->active = 0; break;
        case C_RETURNRAM: s->active = 0; break;
        case C_RETURN: if (s->sp > 0) s->pc = s->stack[--s->sp]; else s->active = 0; break;
        case C_CALL: call(s, rw(s)); break;
        case C_GOTO: jump(s, rw(s)); break;
        case C_GOTO_IF: { int c = rb(s); uint32_t w = rw(s); if (cond_true(c, s->cmp)) jump(s, w); break; }
        case C_CALL_IF: { int c = rb(s); uint32_t w = rw(s); if (cond_true(c, s->cmp)) call(s, w); break; }
        case C_GOTOSTD: jump(s, std_script(g, rb(s))); break;
        case C_CALLSTD: call(s, std_script(g, rb(s))); break;
        case C_GOTOSTD_IF: { int c = rb(s); uint32_t w = std_script(g, rb(s)); if (cond_true(c, s->cmp)) jump(s, w); break; }
        case C_CALLSTD_IF: { int c = rb(s); uint32_t w = std_script(g, rb(s)); if (cond_true(c, s->cmp)) call(s, w); break; }
        case C_LOADWORD: { unsigned k = rb(s); uint32_t w = rw(s); if (k < 4) s->data[k] = w; break; }
        case C_LOADBYTE: { unsigned k = rb(s); unsigned v = rb(s); if (k < 4) s->data[k] = v; break; }
        case C_SETVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)rh(s); break; }
        case C_ADDVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)(var_get(g, v) + rh(s)); break; }
        case C_SUBVAR: { unsigned v = rh(s); *var_ptr(g, v) = (uint16_t)(var_get(g, v) - var_or_val(g, rh(s))); break; }
        case C_COPYVAR: { unsigned d = rh(s), sr = rh(s); *var_ptr(g, d) = (uint16_t)(sr < 0x4000 ? sr : var_get(g, sr)); break; }   /* pokeruby copies a literal (CaveHole_FixCrackedGround) */
        case C_SETORCOPYVAR: { unsigned d = rh(s), sr = rh(s); *var_ptr(g, d) = (uint16_t)var_or_val(g, sr); break; }
        case C_CMP_VV: { unsigned a = var_get(g, rh(s)), b = rh(s); s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case C_CMP_VAR_VAR: { unsigned a = var_get(g, rh(s)), b = var_get(g, rh(s)); s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case C_CMP_LL: { unsigned a = rb(s), b = rb(s); a = a < 4 ? s->data[a] & 0xFF : 0; b = b < 4 ? s->data[b] & 0xFF : 0; s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case C_CMP_LV: { unsigned a = rb(s), b = rb(s); a = a < 4 ? s->data[a] & 0xFF : 0; s->cmp = a < b ? 0 : a == b ? 1 : 2; break; }
        case C_SETFLAG: case C_SETWORLDMAPFLAG: { unsigned f = rh(s); flag_set(g, f, 1); game_flag_changed(g, f); break; }
        case C_CLEARFLAG: { unsigned f = rh(s); flag_set(g, f, 0); game_flag_changed(g, f); break; }
        case C_CHECKFLAG: s->cmp = flag_get(g, rh(s)) ? 1 : 0; break;
        case C_LOCK: s->locked = 1; break;
        case C_RELEASE: game_msg_close(g); s->locked = 0; break;
        case C_FACEPLAYER: game_face_player(g, s->talk_obj); break;
        case C_MESSAGE: case C_MSGAUTO: {
            uint32_t w = rw(s), a = w ? w : s->data[0], t = rom_target(a);
            const uint8_t *ram = ram_text(g, a);
            if (ram) game_msg_show(g, ram);
            else if (t != 0xFFFFFFFFu) game_msg_show(g, R->data + t);
            break; }
        case C_WAITMESSAGE: s->wait = W_MSG; break;
        case C_CLOSEMESSAGE: game_msg_close(g); break;
        case C_WAITBUTTON: s->wait = W_BUTTON; break;
        case C_DELAY: s->wait = W_DELAY; s->wait_frames = (int)rh(s); break;
        case C_SPECIAL: {
            /* these write gSpecialVar_Result themselves in the original, also when called with plain "special" */
            static const char *const res[] = { "CompareHeracrossSize", "CompareMagikarpSize", "GetNumMovesSelectedMonHas", "GetQuestLogState",
                "HasAtLeastOneBerry", "HasEnoughMonsForDoubleBattle", "IsDodrioInParty", "IsMonOTIDNotPlayers", "IsPokemonJumpSpeciesInParty",
                "IsSelectedMonEgg", "RockSmashWildEncounter", "TryBecomeLinkLeader", "TryJoinLinkGroup", "ValidateEReaderTrainer", "RunUnionRoom" };
            unsigned n = rh(s), r = do_special(g, n), k;
            if (g->bt.active && !s->wait) s->wait = W_BATTLE;            /* a special that starts a battle (DoSpecialTrainerBattle) */
            for (k = 0; n < NSPECIALS && k < sizeof res / sizeof *res; k++) if (!strcmp(special_names[n], res[k])) { g->save.svars[0xD] = (uint16_t)r; break; }
            break; }
        case C_SPECIALVAR: { unsigned v = rh(s), n = rh(s); unsigned r = do_special(g, n); *var_ptr(g, v) = (uint16_t)r; break; }
        case C_YESNO: rb(s); rb(s); g->yesno = 1; g->yn_cur = 0; s->wait = W_YESNO; break;
        case C_RANDOM: { unsigned n = var_or_val(g, rh(s)); g->save.svars[0xD] = (uint16_t)(n ? (unsigned)rand() % n : 0); break; }
        case C_TURNOBJECT: { unsigned id = rh(s); int d = rb(s), k = game_obj_index(g, id);
            int dir = d == 1 ? DIR_SOUTH : d == 2 ? DIR_NORTH : d == 3 ? DIR_WEST : DIR_EAST;
            if (k == -1) g->facing = dir; else if (k >= 0) g->objs[k].facing = dir;
            break; }
        case C_REMOVEOBJECT: { unsigned id = var_or_val(g, rh(s)); if (AT(op)) { rb(s); rb(s); } game_remove_object(g, id); break; }
        case C_ADDOBJECT: { unsigned id = var_or_val(g, rh(s)); if (AT(op)) { rb(s); rb(s); } game_add_object(g, id); break; }
        case C_SHOWOBJ: case C_HIDEOBJ: { unsigned id = var_or_val(g, rh(s)); int k; rb(s); rb(s); k = game_obj_index(g, id);
            if (k >= 0) g->objs[k].hidden = opc[op] == C_HIDEOBJ;
            else if (k == -1) g->pl.hidden = opc[op] == C_HIDEOBJ;
            break; }
        case C_APPLYMOVE: { unsigned id = var_or_val(g, rh(s)); uint32_t t = rom_target(rw(s));
            if (AT(op)) { rb(s); rb(s); }
            s->last_id = (int)id; if (t != 0xFFFFFFFFu) game_apply_movement(g, id, t); break; }
        case C_WAITMOVE: { unsigned id = var_or_val(g, rh(s)); if (AT(op)) { rb(s); rb(s); }
            s->wait_id = (int)(id ? id : (unsigned)s->last_id); s->wait = W_MOVE; break; }
        case C_SETOBJXY: { unsigned id = var_or_val(g, rh(s)); int x = (int16_t)var_or_val(g, rh(s)), y = (int16_t)var_or_val(g, rh(s)), k = game_obj_index(g, id);
            if (k == -1) { g->x = x; g->y = y; } else if (k >= 0) { g->objs[k].x = x; g->objs[k].y = y; }
            break; }
        case C_SETOBJXYPERM: { unsigned id = var_or_val(g, rh(s)); int x = (int16_t)var_or_val(g, rh(s)), y = (int16_t)var_or_val(g, rh(s)), k = game_obj_index(g, id);
            if (k >= 0) { g->map.obj[k].x = (int16_t)x; g->map.obj[k].y = (int16_t)y; }
            break; }
        case C_COPYOBJXY: { unsigned id = var_or_val(g, rh(s)); int k = game_obj_index(g, id);
            if (k >= 0) { g->map.obj[k].x = (int16_t)g->objs[k].x; g->map.obj[k].y = (int16_t)g->objs[k].y; }
            break; }
        case C_SETMOVETYPE: { unsigned id = var_or_val(g, rh(s)), t = rb(s); int k = game_obj_index(g, id);
            if (k >= 0) {
                g->map.obj[k].movement = (uint8_t)t; g->objs[k].mv_type = (int)t;
                if (t == 7) g->objs[k].facing = DIR_NORTH; else if (t == 8) g->objs[k].facing = DIR_SOUTH;
                else if (t == 9) g->objs[k].facing = DIR_WEST; else if (t == 10) g->objs[k].facing = DIR_EAST;
            }
            break; }
        case C_WARP: { int grp = rb(s), num = rb(s), wid = (int8_t)rb(s), x = (int16_t)var_or_val(g, rh(s)), y = (int16_t)var_or_val(g, rh(s));
            game_warp(g, grp, num, wid, wid == -1 ? x : -1, wid == -1 ? y : -1); s->active = 0; game_msg_close(g); break; }
        case C_WARPHOLE: { int grp = rb(s), num = rb(s); if ((grp == 0x7F && num == 0x7F) || (grp == 0xFF && num == 0xFF)) { grp = g->hole_group; num = g->hole_num; }   /* MAP_UNDEFINED (RS 0x7F7F, E 0xFFFF): setholewarp's map */
            if (script_debug()) fprintf(stderr, "script: warphole %d.%d at %d,%d\n", grp, num, g->x, g->y);
            game_warp(g, grp, num, -1, g->x, g->y); s->active = 0; break; }
        case C_SETWARP: { int grp = rb(s), num = rb(s), wid = (int8_t)rb(s), x = (int16_t)var_or_val(g, rh(s)), y = (int16_t)var_or_val(g, rh(s));
            if (!strcmp(cmd_info[op].name, "setholewarp")) { g->hole_group = grp; g->hole_num = num; }
            if (!strcmp(cmd_info[op].name, "setdivewarp")) { g->dive_group = grp; g->dive_num = num; g->dive_x = x; g->dive_y = y; g->dive_set = 1; if (x < 0 && wid >= 0) g->dive_x = -1 - wid; }
            if (!strcmp(cmd_info[op].name, "setdynamicwarp")) { g->save.dyn_group = grp; g->save.dyn_num = num; g->save.dyn_warp = wid; g->save.dyn_x = x; g->save.dyn_y = y; }
            break; }
        case C_GETPLAYERXY: { unsigned a = rh(s), b = rh(s); *var_ptr(g, a) = (uint16_t)g->x; *var_ptr(g, b) = (uint16_t)g->y; break; }
        case C_TRAINERBATTLE: {
            static const uint8_t ptrs[13] = {2, 3, 3, 1, 3, 2, 4, 3, 4, 2, 2, 2, 2};   /* 9..12: Emerald's Pyramid, Frontier, Trainer Hill */
            unsigned type = rb(s), tid = rh(s), lid = rh(s), np = type < 13 ? ptrs[type] : 0;
            uint32_t p[4] = {0, 0, 0, 0};
            for (i = 0; i < np; i++) { uint32_t w = rw(s); if (i < 4) p[i] = w; }
            (void)lid;
            s->post_battle = 0;
            g->last_trainer = (int)tid; g->last_trainer_mode = (int)type;
            g->last_trainer_defeat = type == 3 ? p[0] : p[1];
            if (type == 5) {                                  /* rematch: only when the VS Seeker made the trainer ready */
                if (s->talk_obj >= 0 && s->talk_obj < 64 && g->rematch[s->talk_obj]) {
                    int idx = s->talk_obj;
                    if (s->talk_obj >= 0) game_face_player(g, s->talk_obj);
                    s->pending_trainer = -2 - idx; s->pending_win = p[1];
                    if (p[0] && rom_target(p[0]) != 0xFFFFFFFFu) { game_msg_show(g, R->data + rom_target(p[0])); s->wait = W_TRAINER_INTRO; }
                    else { unsigned ret; extra_special(g, "StartRematchBattle", &ret); s->wait = W_BATTLE; }
                    s->post_end = 1;
                }
                break;
            }
            if (type == 9) {                                  /* early rival: always fights; p0 = defeat text, p1 = victory text */
                battle_start_trainer(g, tid, p[0], p[1]);
                g->bt.early_rival = 1; g->bt.no_blackout = 1;
                s->wait = W_BATTLE;
            } else if (!flag_get(g, 0x500 + tid)) {
                uint32_t intro = type == 3 ? 0 : p[0], defeat = type == 3 ? p[0] : p[1];
                if (type == 1 || type == 2) s->post_battle = p[2];
                else if (type == 6 || type == 8) s->post_battle = p[3];
                s->pending_trainer = (int)tid; s->pending_win = defeat;
                if (s->talk_obj >= 0) game_face_player(g, s->talk_obj);
                if (intro && rom_target(intro) != 0xFFFFFFFFu) {
                    game_msg_show(g, R->data + rom_target(intro));
                    s->wait = W_TRAINER_INTRO;
                } else { battle_start_trainer(g, tid, defeat, 0); s->wait = W_BATTLE; }
            }
            break; }
        case C_DOTRAINERBATTLE: battle_start_trainer(g, (unsigned)s->pending_trainer, s->pending_win, 0); s->wait = W_BATTLE; break;
        case C_GOTOPOSTBATTLE: if (s->post_battle) jump(s, s->post_battle); else s->active = 0; break;
        case C_GOTOBEATEN: s->active = 0; break;
        case C_CHECKTRAINERFLAG: s->cmp = flag_get(g, 0x500 + var_or_val(g, rh(s))) ? 1 : 0; break;
        case C_SETTRAINERFLAG: flag_set(g, 0x500 + var_or_val(g, rh(s)), 1); break;
        case C_CLEARTRAINERFLAG: flag_set(g, 0x500 + var_or_val(g, rh(s)), 0); break;
        case C_GIVEMON: { unsigned sp = var_or_val(g, rh(s)); int lv = rb(s); unsigned it = var_or_val(g, rh(s)); rw(s); rw(s); rb(s);
            give_mon_result(g, sp, lv, it, 0); break; }
        case C_GIVEEGG: { unsigned sp = var_or_val(g, rh(s)); give_mon_result(g, sp, 5, 0, 1); break; }
        case C_SETMONMOVE: { unsigned slot = rb(s), ms = rb(s), mv = rh(s); MoveData md;
            if (slot < (unsigned)g->save.nparty && ms < 4 && !move_data(g->world, mv, &md)) { g->save.party[slot].moves[ms] = (uint16_t)mv; g->save.party[slot].pp[ms] = (uint8_t)mon_max_pp(g->world, &g->save.party[slot], (int)ms); }
            break; }
        case C_CHECKPARTYMOVE: { unsigned mv = rh(s); int k, m;
            g->save.svars[0xD] = 6;
            for (k = 0; k < g->save.nparty; k++) for (m = 0; m < 4; m++)
                if (g->save.party[k].moves[m] == mv && g->save.svars[0xD] == 6) { g->save.svars[0xD] = (uint16_t)k; g->save.svars[4] = g->save.party[k].species; }
            break; }
        case C_SETWILD: { unsigned sp = var_or_val(g, rh(s)); int lv = rb(s); rh(s); s->wild_species = (int)sp; s->wild_level = lv; break; }
        case C_DOWILD: battle_start_wild(g, (unsigned)s->wild_species, s->wild_level); s->wait = W_BATTLE; break;
        case C_BUFSPECIES: { unsigned id = rb(s), sp = var_or_val(g, rh(s)); if (id < 3) species_name(g->world, sp, g->str_var[id]); break; }
        case C_BUFMOVE: { unsigned id = rb(s), mv = var_or_val(g, rh(s)); if (id < 3) move_name(g->world, mv, g->str_var[id]); break; }
        case C_BUFITEM: { unsigned id = rb(s), it = var_or_val(g, rh(s)); if (id < 3) item_name(g->world, it, g->str_var[id]); break; }
        case C_BUFITEMPLURAL: { unsigned id = rb(s), it = var_or_val(g, rh(s)); rh(s); if (id < 3) item_name(g->world, it, g->str_var[id]); break; }
        case C_BUFLEAD: { unsigned id = rb(s); if (id < 3 && g->save.nparty) species_name(g->world, g->save.party[0].species, g->str_var[id]); break; }
        case C_BUFNICK: { unsigned id = rb(s), sl = var_or_val(g, rh(s)); if (id < 3 && sl < (unsigned)g->save.nparty) mon_name(g->world, &g->save.party[sl], g->str_var[id]); break; }
        case C_BUFNUM: { unsigned id = rb(s), v = var_or_val(g, rh(s)); char t[16]; if (id < 3) { snprintf(t, sizeof t, "%u", v); gen3_encode(t, g->str_var[id], 32); } break; }
        case C_BUFSTD: { unsigned id = rb(s), n = var_or_val(g, rh(s)); const uint8_t *t = game_text(g->world, "std_strings", (int)n);
            if (id < 3 && t) copy_str(g->str_var[id], t, 32);
            break; }
        case C_BUFSTRING: { unsigned id = rb(s); uint32_t t = rom_target(rw(s)); if (id < 3 && t != 0xFFFFFFFFu) copy_str(g->str_var[id], R->data + t, 32); break; }
        case C_PARTYSIZE: g->save.svars[0xD] = (uint16_t)g->save.nparty; break;
        case C_ADDITEM: {
            unsigned it = var_or_val(g, rh(s)), q = var_or_val(g, rh(s));
            g->save.svars[0xD] = (uint16_t)(bag_add(g, it, (int)q) == 0);
            if (g->save.svars[0xD]) coop_item(g, it, (int)q);
            break; }
        case C_REMOVEITEM: {
            unsigned it = var_or_val(g, rh(s)), q = var_or_val(g, rh(s));
            g->save.svars[0xD] = (uint16_t)(bag_remove(g, it, (int)q) == 0);
            if (g->save.svars[0xD]) coop_item(g, it, -(int)q);
            break; }
        case C_CHECKITEMSPACE: rh(s); rh(s); g->save.svars[0xD] = 1; break;
        case C_CHECKITEM: { unsigned it = var_or_val(g, rh(s)), q = var_or_val(g, rh(s)); g->save.svars[0xD] = (uint16_t)(bag_count(g, it) >= (int)q); break; }
        case C_CHECKITEMTYPE: { unsigned it = var_or_val(g, rh(s)); g->save.svars[0xD] = (uint16_t)item_pocket(g->world, it); break; }
        case C_ADDMONEY: { uint32_t a = rw(s); rb(s); g->save.money += a; if (g->save.money > 999999) g->save.money = 999999; break; }
        case C_REMOVEMONEY: { uint32_t a = rw(s); rb(s); g->save.money = a > g->save.money ? 0 : g->save.money - a; break; }
        case C_CHECKMONEY: { uint32_t a = rw(s); rb(s); g->save.svars[0xD] = (uint16_t)(g->save.money >= a); break; }
        case C_MONEYBOX: rb(s); rb(s); if (cmd_info[op].sizes[2]) rb(s); g->money_box = 1; break;   /* RS: x, y */
        case C_HIDEMONEYBOX: rb(s); rb(s); g->money_box = 0; break;
        case C_POKEMART: { uint32_t t = rom_target(rw(s)); if (t != 0xFFFFFFFFu) { game_msg_close(g); menu_open_shop(g, t); s->wait = W_UI; } break; }
        case C_MULTICHOICE: { int x = rb(s), y = rb(s), l = rb(s), nb = rb(s); menu_open_multichoice(g, x, y, (unsigned)l, 0, !nb); if (g->ui.mode) s->wait = W_UI; break; }
        case C_MULTICHOICEDEF: { int x = rb(s), y = rb(s), l = rb(s), d = rb(s), nb = rb(s); menu_open_multichoice(g, x, y, (unsigned)l, d, !nb); if (g->ui.mode) s->wait = W_UI; break; }
        case C_MULTICHOICEGRID: { int x = rb(s), y = rb(s), l = rb(s), nb = rb(s); rb(s); menu_open_multichoice(g, x, y, (unsigned)l, 0, !nb); if (g->ui.mode) s->wait = W_UI; break; }
        case C_SHOWMONPIC: { unsigned sp = var_or_val(g, rh(s)); int x = rb(s), y = rb(s);
            if (!load_mon_pic(g->world, sp, 1, g->monpic_pix, g->monpic_pal)) { g->monpic = 1; g->monpic_x = x * 8; g->monpic_y = y * 8; g->cry = (int)sp; }
            if (g->monpic_x + 80 > SCREEN_W) g->monpic_x = SCREEN_W - 80;
            if (g->monpic_y + 80 > SCREEN_H) g->monpic_y = SCREEN_H - 80;
            break; }
        case C_HIDEMONPIC: g->monpic = 0; break;
        case C_PLAYSE: game_play_se(g, (int)rh(s)); break;
        case C_PLAYFANFARE: game_play_fanfare(g, (int)rh(s)); g->fanfare_busy = 200; break;
        case C_WAITFANFARE: s->wait = W_FANFARE; break;
        case C_PLAYBGM: { int song = (int)rh(s); rb(s); g->want_music = song; break; }
        case C_SAVEBGM: g->saved_music = (int)rh(s); break;
        case C_FADEDEFAULTBGM: g->want_music = g->saved_music > 0 ? g->saved_music : g->map_music; break;
        case C_FADENEWBGM: g->want_music = (int)rh(s); break;
        case C_FADEOUTBGM: rb(s); g->want_music = 0; break;
        case C_FADESCREEN: case C_FADESCREENSPEED: { int m = rb(s); if (opc[op] == C_FADESCREENSPEED) rb(s);
            if (m == 1 || m == 3) g->fade_dir = 2;
            else if (m == 0 || m == 2) { g->fade_dir = g->fade ? -2 : 0; }
            if (g->fade_dir) s->wait = W_FADE;
            break; }
        case C_SETRESPAWN: { unsigned id = var_or_val(g, rh(s)); const HealEntry *h = heal_location(g->world, (int)id);
            if (h && h->respawn_group >= 0) {
                int grp = h->respawn_group, num = h->respawn_num;
                g->save.respawn_group = grp; g->save.respawn_num = num;
                if (grp == 4 && num == 0) { g->save.respawn_x = 8; g->save.respawn_y = 5; }
                else { g->save.respawn_x = 7; g->save.respawn_y = 4; }
            } else if (h) {                                        /* RS: no respawn table, the heal location itself */
                g->save.respawn_group = h->group; g->save.respawn_num = h->num; g->save.respawn_x = h->x; g->save.respawn_y = h->y;
            }
            break; }
        case C_CHECKGENDER: g->save.svars[0xD] = (uint16_t)g->save.gender; break;
        case C_PLAYMONCRY: { unsigned sp = var_or_val(g, rh(s)); rh(s); g->cry = (int)sp; break; }
        case C_SETMETATILE: { int x = (int)var_or_val(g, rh(s)), y = (int)var_or_val(g, rh(s)); unsigned mt = var_or_val(g, rh(s)), imp = var_or_val(g, rh(s));
            if (x >= 0 && y >= 0 && x < g->map.w && y < g->map.h) {
                uint16_t *c = &g->map.grid[y * g->map.w + x];
                *c = (uint16_t)((*c & 0xF000) | (mt & 0x3FF) | (imp ? 0xC00 : 0));
            }
            break; }
        /* Emerald's rotating tile puzzles (Mossdeep gym, Trick House): objects on arrow tiles of colour N shift one tile
           along the arrow and turn counter-clockwise (rotating_tile_puzzle.c); instant here */
        case C_ROTINIT: rot_trick = var_or_val(g, rh(s)) != 0; rot_n = 0; break;
        case C_ROTMOVE: { unsigned col = var_or_val(g, rh(s)), k, start = rot_trick ? 0x298 : 0x250;
            static const int ddx[4] = { 1, 0, -1, 0 }, ddy[4] = { 0, 1, 0, -1 };
            rot_n = 0;
            for (k = 0; k < (unsigned)g->map.nobj && k < 64; k++) {
                ObjState *o = &g->objs[k];
                unsigned mt, t;
                if (!o->active || o->removed || o->x < 0 || o->y < 0 || o->x >= g->map.w || o->y >= g->map.h) continue;
                mt = g->map.grid[o->y * g->map.w + o->x] & 0x3FF;
                if (mt < 0x250 || mt < start || (mt - start) / 8 >= 5 || (mt - start) / 8 != col || (t = (mt - start) % 8) >= 4) continue;
                o->x += ddx[t]; o->y += ddy[t];
                if (rot_n < 64) rot_obj[rot_n++] = (int)k;
            }
            break; }
        case C_ROTTURN: { int k;
            for (k = 0; k < rot_n; k++) {
                ObjState *o = &g->objs[rot_obj[k]];
                o->facing = o->facing == DIR_EAST ? DIR_NORTH : o->facing == DIR_SOUTH ? DIR_EAST : o->facing == DIR_WEST ? DIR_SOUTH : DIR_WEST;
            }
            break; }
        case C_SETSTEPCB: g->step_cb = rb(s); break;
        case C_SETFLASH: g->flash_level = (int)var_or_val(g, rh(s)); break;
        case C_ANIMFLASH: g->flash_level = rb(s); break;
        case C_CHECKCOINS: { unsigned v = rh(s); *var_ptr(g, v) = g->save.coins; break; }
        case C_ADDCOINS: { unsigned v = var_or_val(g, rh(s));
            if (g->save.coins + v <= 9999) { g->save.coins = (uint16_t)(g->save.coins + v); g->save.svars[0xD] = 0; } else g->save.svars[0xD] = 1;
            break; }
        case C_REMOVECOINS: { unsigned v = var_or_val(g, rh(s));
            if (g->save.coins >= v) { g->save.coins = (uint16_t)(g->save.coins - v); g->save.svars[0xD] = 0; } else g->save.svars[0xD] = 1;
            break; }
        case C_COINSBOX: rb(s); rb(s); g->coin_box = 1; break;
        case C_HIDECOINSBOX: rb(s); rb(s); g->coin_box = 0; break;
        case C_SLOTS: specials_play_slots(g, var_or_val(g, rh(s))); s->wait = W_UI; break;
        case C_SETWEATHER: g->weather_next = (int)var_or_val(g, rh(s)); break;
        case C_RESETWEATHER: g->weather_next = -1; break;              /* back to the map's own weather */
        case C_DOWEATHER: g->weather_now = g->weather_next; break;
        case C_SETMAPLAYOUT: { unsigned idx = var_or_val(g, rh(s)); if (map_set_layout(g->world, &g->map, (int)idx) && script_debug()) fprintf(stderr, "script: setmaplayoutindex %u: no such layout\n", idx); break; }
        case C_INCGAMESTAT: { unsigned st = rb(s); if (st < 64) g->save.game_stats[st]++; break; }
        case C_WAITSE: case C_WAITMONCRY: break;
        case C_TEXTCOLOR: rb(s); break;
        case C_BUFBOXNAME: { unsigned id = rb(s), b = var_or_val(g, rh(s)); char t[16]; snprintf(t, sizeof t, ui_de(g) ? "BOX %u" : "BOX %u", b + 1); if (id < 3) gen3_encode(t, g->str_var[id], 32); break; }
        case C_WAITSTATE: if (g->bt.active) s->wait = W_BATTLE; else if (g->ui.mode) s->wait = W_UI; break;
        case C_OPENDOOR: case C_CLOSEDOOR: { int x = (int)var_or_val(g, rh(s)), y = (int)var_or_val(g, rh(s));
            game_door_start(g, x, y, opc[op] == C_CLOSEDOOR); break; }
        case C_WAITDOOR: s->wait = W_DOOR; break;
        case C_SETFLDARG: rb(s); rh(s); break;
        case C_DOFLDEFF: field_effect(g, (int)rh(s)); break;
        case C_WAITFLDEFF: rh(s); break;
        case C_SETVADDR: s->vaddr = rw(s); break;
        case C_VGOTO: case C_VCALL: case C_VMESSAGE: case C_VBUFMSG: rw(s); break;
        case C_VGOTO_IF: case C_VCALL_IF: rb(s); rw(s); break;
        case C_VBUFSTRING: rb(s); rw(s); break;
        case C_SETMYSTERY: rb(s); break;
        case C_COMPARESTAT: rb(s); rw(s); s->cmp = 0; break;
        default: {                               /* unimplemented: skip its arguments */
            const char *sz = cmd_info[op].sizes;
            if (*sz == 'V') { s->active = 0; break; }
            for (; *sz; sz++) { if (*sz == '1') rb(s); else if (*sz == '2') rh(s); else if (*sz == '4') rw(s); }
            if (script_debug() && !strstr("textcolor opendoor closedoor waitdooranim signmsg normalmsg", cmd_info[op].name)) fprintf(stderr, "script: unimplemented %s (0x%02x)\n", cmd_info[op].name, op);
        }
        }
    }
}
