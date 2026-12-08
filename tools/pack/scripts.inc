/* ember-pack: event scripts -> scripts/ (Lua) (docs/pack-format.md, "Scripts"). Included by ember_pack.c.
 *
 * Every script reachable from the maps (map scripts, objects, signs, triggers), the standard scripts and the
 * scripts the engine starts by label (src/script_labels.inc) is decompiled into a Lua file of commands, one statement per script command, in ROM order
 * so that a script that runs into the next one still does. Pointer arguments become values: texts are strings,
 * movements are lists, scripts are label names; nothing refers to ROM addresses any more. */

typedef struct { const char *name, *sizes; } PCmd;
static const PCmd pcmds_frlg[] = {
#include "../../src/scriptcmds.inc"
};
static const PCmd pcmds_rs[] = {
#include "../../src/scriptcmds_rs.inc"
};
static const PCmd pcmds_e[] = {
#include "../../src/scriptcmds_e.inc"
};
static const PCmd *pcmd = pcmds_frlg;
static int npcmd = (int)(sizeof pcmds_frlg / sizeof pcmds_frlg[0]);

enum { A_NUM, A_LABEL, A_TEXT, A_MOVE, A_MART, A_NATIVE, A_DATA };
enum { F_CODE = 1, F_LABEL = 2, F_DONE = 4, F_FALL = 8 };   /* F_FALL: the command before runs into it */
typedef struct { int op, n, len; uint8_t sz[12]; uint32_t v[12]; } Ins;

static uint8_t *sflags;                                     /* per ROM byte: F_* */
typedef struct { uint32_t off; int owner; char *name; } Label;
static Label *slab; static int nslab, capslab;
static int *lhash; static int lhcap;                        /* offset -> label index */
static uint32_t *squeue; static int nsq, capsq;
static int nwarn_data, nwarn_bad;

/* maps: group/num -> owner index; map script tables */
typedef struct { int group, num; uint32_t table; char tname[96]; int shared, first; } SMap;   /* first: map that writes the table */
static SMap *smaps; static int nsmaps;

static int is_cmd(const char *n, const char *name) { return !strcmp(n, name); }
static unsigned rom_u16(const Rom *r, uint32_t o) { return r->data[o] | r->data[o + 1] << 8; }
static char *sdup(const char *s) { size_t n = strlen(s) + 1; char *d = malloc(n); if (!d) die("out of memory"); return memcpy(d, s, n); }
static int valid_ptr(uint32_t p) { return (p >> 24) == 8 && (p & 0xFFFFFF) < rom.size && (p & 0xFFFFFF) > 0; }

static int decode_ins(uint32_t off, Ins *in)
{
    static const uint8_t tb_ptrs[13] = {2, 3, 3, 1, 3, 2, 4, 3, 4, 2, 2, 2, 2};
    const char *sz;
    uint32_t p = off + 1;
    int k;
    if (off >= rom.size || rom.data[off] >= npcmd) return -1;
    in->op = rom.data[off]; in->n = 0;
    sz = pcmd[in->op].sizes;
    if (*sz == 'V') {                                       /* trainerbattle type trainer local pointers... */
        if (p + 5 > rom.size) return -1;
        in->sz[0] = 1; in->v[0] = rom.data[p];
        in->sz[1] = 2; in->v[1] = rom_u16(&rom, p + 1);
        in->sz[2] = 2; in->v[2] = rom_u16(&rom, p + 3);
        in->n = 3; p += 5;
        if (in->v[0] >= 13) return -1;
        for (k = 0; k < tb_ptrs[in->v[0]]; k++, p += 4) {
            if (p + 4 > rom.size) return -1;
            in->sz[in->n] = 4; in->v[in->n++] = rom_u32(&rom, p);
        }
    } else {
        for (; *sz; sz++) {
            int n = *sz - '0';
            if (p + (uint32_t)n > rom.size || in->n >= 12) return -1;
            in->sz[in->n] = (uint8_t)n;
            in->v[in->n++] = n == 1 ? rom.data[p] : n == 2 ? rom_u16(&rom, p) : rom_u32(&rom, p);
            p += (uint32_t)n;
        }
    }
    in->len = (int)(p - off);
    return 0;
}

static int arg_kind(const Ins *in, int i)
{
    const char *n = pcmd[in->op].name;
    if (in->sz[i] != 4 || !valid_ptr(in->v[i])) return A_NUM;
    if (is_cmd(n, "goto") || is_cmd(n, "call")) return A_LABEL;
    if ((is_cmd(n, "goto_if") || is_cmd(n, "call_if")) && i == 1) return A_LABEL;
    if (is_cmd(n, "message") || is_cmd(n, "messageautoscroll") || is_cmd(n, "loadword") || is_cmd(n, "bufferstring") ||
        is_cmd(n, "braillemessage") || is_cmd(n, "getbraillestringwidth")) return A_TEXT;
    if (is_cmd(n, "applymovement") || is_cmd(n, "applymovementat")) return A_MOVE;
    if (!strncmp(n, "pokemart", 8)) return A_MART;
    if (is_cmd(n, "callnative") || is_cmd(n, "gotonative")) return A_NATIVE;
    if (is_cmd(n, "trainerbattle") && i >= 3) {
        unsigned ty = in->v[0], k = (unsigned)i - 3;
        return ((ty == 1 || ty == 2) && k == 2) || ((ty == 6 || ty == 8) && k == 3) ? A_LABEL : A_TEXT;
    }
    return A_DATA;
}

static int stops(const Ins *in)
{
    static const char *const s[] = {"end", "return", "goto", "gotostd", "vgoto", "gotonative", "gotopostbattlescript",
                                    "gotobeatenscript", "endram", "returnram"};
    unsigned i;
    for (i = 0; i < sizeof s / sizeof *s; i++) if (is_cmd(pcmd[in->op].name, s[i])) return 1;
    return 0;
}

static int label_index(uint32_t off)
{
    unsigned h = (off * 2654435761u) & (unsigned)(lhcap - 1);
    if (!lhcap) return -1;
    while (lhash[h] >= 0) { if (slab[lhash[h]].off == off) return lhash[h]; h = (h + 1) & (unsigned)(lhcap - 1); }
    return -1;
}

static void label_add(uint32_t off, int owner)
{
    unsigned h;
    int i = label_index(off);
    if (i >= 0) { if (slab[i].owner != owner) slab[i].owner = -1; return; }
    if (nslab == capslab) { capslab = capslab ? capslab * 2 : 4096; slab = realloc(slab, (size_t)capslab * sizeof *slab); }
    if (nslab * 2 >= lhcap) {                               /* grow the hash */
        int k;
        free(lhash); lhcap = lhcap ? lhcap * 2 : 16384;
        lhash = malloc((size_t)lhcap * sizeof *lhash);
        for (k = 0; k < lhcap; k++) lhash[k] = -1;
        for (k = 0; k < nslab; k++) {
            unsigned g = (slab[k].off * 2654435761u) & (unsigned)(lhcap - 1);
            while (lhash[g] >= 0) g = (g + 1) & (unsigned)(lhcap - 1);
            lhash[g] = k;
        }
    }
    slab[nslab].off = off; slab[nslab].owner = owner; slab[nslab].name = NULL;
    h = (off * 2654435761u) & (unsigned)(lhcap - 1);
    while (lhash[h] >= 0) h = (h + 1) & (unsigned)(lhcap - 1);
    lhash[h] = nslab++;
    sflags[off] |= F_LABEL;
    if (nsq == capsq) { capsq = capsq ? capsq * 2 : 4096; squeue = realloc(squeue, (size_t)capsq * sizeof *squeue); }
    squeue[nsq++] = off;
}

/* follow a script from off: mark its instructions, add the labels it reaches */
static void scan(uint32_t off, int owner)
{
    int guard;
    uint32_t start = off;
    for (guard = 0; guard < 4000; guard++) {
        Ins in;
        int i;
        if (sflags[off] & F_CODE) return;
        if (decode_ins(off, &in)) { fprintf(stderr, "  scripts: bad command 0x%02X at 0x%06X\n", rom.data[off], (unsigned)off); nwarn_bad++; return; }
        sflags[off] |= F_CODE;
        for (i = 0; i < in.n; i++)
            if (arg_kind(&in, i) == A_LABEL) {
                if (getenv("PACK_DEBUG") && rom.data[in.v[i] & 0xFFFFFF] == 0xFF) fprintf(stderr, "  scripts: %s at 0x%06X -> 0x%06X (from 0x%06X)\n", pcmd[in.op].name, (unsigned)off, (unsigned)(in.v[i] & 0xFFFFFF), (unsigned)start);
                label_add(in.v[i] & 0xFFFFFF, owner);
            }
        if (stops(&in)) return;
        off += (uint32_t)in.len;
        if (off < rom.size) sflags[off] |= F_FALL;
    }
}

static void reach(uint32_t ptr, int owner) { if (valid_ptr(ptr)) label_add(ptr & 0xFFFFFF, owner); }

/* a symbol root is used only if it decodes as a script up to its first end */
static int looks_like_script(uint32_t off)
{
    int k;
    for (k = 0; k < 400; k++) {
        Ins in;
        if (decode_ins(off, &in)) return 0;
        if (stops(&in)) return 1;
        off += (uint32_t)in.len;
    }
    return 0;
}

static const char *const specials_frlg_n[] = {
#include "../../src/specials.inc"
};
static const char *const specials_h_rs[] = {
#include "../../src/specials_rs.inc"
};
static const char *const specials_h_e[] = {
#include "../../src/specials_e.inc"
};
static const char *const dsl_words[] = {"label", "msgbox", "mart", "native", "pointers", "mapscripts", "end", "return",
    "goto", "and", "or", "not", "if", "then", "else", "elseif", "for", "while", "do", "break", "in", "local", "nil",
    "true", "false", "function", "repeat", "until"};

static int name_taken(const char *n)
{
    int i;
    unsigned k;
    for (k = 0; k < sizeof dsl_words / sizeof *dsl_words; k++) if (!strcmp(n, dsl_words[k])) return 1;
    for (i = 0; i < npcmd; i++) if (!strcmp(n, pcmd[i].name)) return 1;
    for (k = 0; k < sizeof specials_frlg_n / sizeof *specials_frlg_n; k++) if (specials_frlg_n[k] && !strcmp(n, specials_frlg_n[k])) return 1;
    for (k = 0; k < HN(specials_h); k++) if (HT(specials_h)[k] && !strcmp(n, HT(specials_h)[k])) return 1;
    return 0;
}

static void camel(const char *map, char *d, size_t n)       /* MAP_PALLET_TOWN -> PalletTown */
{
    size_t k = 0;
    int up = 1;
    if (!strncmp(map, "MAP_", 4)) map += 4;
    if (*map >= '0' && *map <= '9') {                      /* a hack's unnamed map (MAP_4_4): Map4_4, a Lua name */
        snprintf(d, n, "Map%s", map);
        return;
    }
    for (; *map && k + 1 < n; map++) {
        if (*map == '_') { up = 1; continue; }
        d[k++] = up ? *map : (char)(*map >= 'A' && *map <= 'Z' ? *map + 32 : *map);
        up = 0;
    }
    d[k] = 0;
}

static int ident_ok(const char *s)
{
    if (!s || !*s || (*s >= '0' && *s <= '9')) return 0;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_')) return 0;
    return 1;
}

/* names: the symbol where known, otherwise <Map>_Script_<offset>; unique */
static int nameset_has(const char *n);
static void name_labels(void)
{
    int i;
    for (i = 0; i < nslab; i++) {
        const char *s = symmap_name_at(sym, slab[i].off);
        char b[160], m[96];
        if (ident_ok(s) && !name_taken(s) && !nameset_has(s)) snprintf(b, sizeof b, "%s", s);
        else if (slab[i].owner >= 0) {
            camel(map_name(smaps[slab[i].owner].group, smaps[slab[i].owner].num), m, sizeof m);
            snprintf(b, sizeof b, "%s_Script_%06X", m, (unsigned)slab[i].off);
        } else snprintf(b, sizeof b, "Script_%06X", (unsigned)slab[i].off);
        slab[i].name = sdup(b);
    }
}
static int nameset_has(const char *n)
{
    int i;
    for (i = 0; i < nslab; i++) if (slab[i].name && !strcmp(slab[i].name, n)) return 1;
    return 0;
}

static const char *script_label(uint32_t ptr)                      /* a script pointer as its label, NULL if none */
{
    int i;
    if (!valid_ptr(ptr) || !lhash) return NULL;
    i = label_index(ptr & 0xFFFFFF);
    return i >= 0 && (sflags[slab[i].off] & F_CODE) ? slab[i].name : NULL;
}

static unsigned nstd(void);
static void scripts_discover(void)
{
    int i, k;
    size_t si;
    uint32_t std;
    if (rom_family(&rom) == FAM_RS) { pcmd = pcmds_rs; npcmd = (int)(sizeof pcmds_rs / sizeof pcmds_rs[0]); }
    if (rom_family(&rom) == FAM_E) { pcmd = pcmds_e; npcmd = (int)(sizeof pcmds_e / sizeof pcmds_e[0]); }
    if (!(sflags = calloc(rom.size, 1))) die("out of memory");
    for (i = 0; i < nsmaps; i++) {
        Map m;
        if (rom_map_load(&world, smaps[i].group, smaps[i].num, &m)) continue;
        if (valid_ptr(m.map_scripts)) {
            uint32_t t = m.map_scripts & 0xFFFFFF, o;
            const char *s = symmap_name_at(sym, t);
            char cm[96];
            (void)s; (void)cm;
            smaps[i].table = t;
            for (o = t; o + 5 <= rom.size && rom.data[o]; o += 5) {
                unsigned ty = rom.data[o];
                uint32_t p = rom_u32(&rom, o + 1);
                if (ty == 2 || ty == 4) {
                    uint32_t q;
                    if (!valid_ptr(p)) continue;
                    for (q = p & 0xFFFFFF; q + 8 <= rom.size && rom_u16(&rom, q); q += 8) reach(rom_u32(&rom, q + 4), i);
                } else reach(p, i);
            }
        }
        for (k = 0; k < m.nobj; k++) reach(m.obj[k].script, i);
        for (k = 0; k < m.ncoord; k++) reach(m.coord[k].script, i);
        for (k = 0; k < m.nbg; k++) if (m.bg[k].kind <= 4) reach(m.bg[k].script, i);
        map_free(&m);
    }
    if (!symmap_lookup(sym, "gStdScripts", &std))
        for (k = 0; k < (int)nstd(); k++) reach(rom_u32(&rom, std + (uint32_t)k * 4), -1);
    {                                                       /* the scripts the engine starts by label */
        static const char *const engine_labels[] = {
#include "../../src/script_labels.inc"
        };
        uint32_t off;
        for (si = 0; si < sizeof engine_labels / sizeof *engine_labels; si++)
            if (!symmap_lookup(sym, engine_labels[si], &off) && off && off < rom.size && looks_like_script(off)) label_add(off, -1);
    }
    for (k = 0; k < nsq; k++) scan(squeue[k], slab[label_index(squeue[k])].owner);
    name_labels();
    for (i = 0; i < nsmaps; i++) {                         /* map script tables: shared ones are written once */
        const char *s;
        char cm[96];
        if (!smaps[i].table) continue;
        smaps[i].first = i;
        for (k = 0; k < i; k++)
            if (smaps[k].table == smaps[i].table) { smaps[i].first = smaps[k].first; smaps[k].shared = smaps[i].shared = 1; break; }
        if (smaps[i].first != i) { memcpy(smaps[i].tname, smaps[smaps[i].first].tname, sizeof smaps[i].tname); continue; }
        s = symmap_name_at(sym, smaps[i].table);
        camel(map_name(smaps[i].group, smaps[i].num), cm, sizeof cm);
        if (ident_ok(s) && strstr(s, "MapScripts") && !nameset_has(s) && !name_taken(s)) snprintf(smaps[i].tname, sizeof smaps[i].tname, "%s", s);
        else snprintf(smaps[i].tname, sizeof smaps[i].tname, "%s_MapScripts", cm);
        for (k = 0; k < i; k++)
            if (smaps[k].first == k && smaps[k].table && !strcmp(smaps[k].tname, smaps[i].tname)) {
                snprintf(smaps[i].tname, sizeof smaps[i].tname, "%s_MapScripts_%06X", cm, (unsigned)smaps[i].table);
                break;
            }
    }
    for (k = 0; k < nsmaps; k++) if (smaps[k].table && smaps[k].shared) smaps[smaps[k].first].shared = 1;
    for (i = 0; i < nslab; i++)
        if (!(sflags[slab[i].off] & F_CODE)) { fprintf(stderr, "  scripts: label 0x%06X is not at a command\n", (unsigned)slab[i].off); nwarn_bad++; }
}

/* ---- names ------------------------------------------------------------------------------------------------
 * Arguments are written by name where the command says what they are (flags, variables, items, species, moves,
 * trainers, songs, specials, multichoice lists, movement actions); scripts/constants.lua defines the names. */

static const char *const std_n[] = { "STD_OBTAIN_ITEM", "STD_FIND_ITEM", "MSGBOX_NPC", "MSGBOX_SIGN", "MSGBOX_DEFAULT",
    "MSGBOX_YESNO", "MSGBOX_AUTOCLOSE", "STD_OBTAIN_DECORATION", "STD_PUT_ITEM_AWAY", "STD_RECEIVED_ITEM" };
static const char *const std_e_n[] = { "STD_OBTAIN_ITEM", "STD_FIND_ITEM", "MSGBOX_NPC", "MSGBOX_SIGN", "MSGBOX_DEFAULT",
    "MSGBOX_YESNO", "MSGBOX_AUTOCLOSE", "STD_OBTAIN_DECORATION", "STD_REGISTER_MATCH_CALL", "MSGBOX_GETPOINTS", "MSGBOX_POKENAV" };
static unsigned nstd(void) { return rom_family(&rom) == FAM_E ? 11u : 10u; }
static const char *std_nm(unsigned v) { return v >= nstd() ? NULL : rom_family(&rom) == FAM_E ? std_e_n[v] : std_n[v]; }
static const char *const cond_n[] = { "LT", "EQ", "GT", "LE", "GE", "NE" };   /* goto_if conditions (pret goto_if_eq ...) */

#define LOOKUP(tab, v, out) do { size_t i_; for (i_ = 0; i_ < sizeof tab / sizeof *tab; i_++) if (tab[i_].id == (int)(v)) { out = tab[i_].name; break; } } while (0)
#define IDNAME(tab, v) ((size_t)(v) < sizeof tab / sizeof *tab ? tab[v] : NULL)
#define LOOKUPH(tab, v, out) do { size_t i_; for (i_ = 0; i_ < HN(tab); i_++) if (HT(tab)[i_].id == (int)(v)) { out = HT(tab)[i_].name; break; } } while (0)
#define IDNAMEH(tab, v) ((size_t)(v) < HN(tab) ? HT(tab)[v] : NULL)
static const char *flag_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(flag_names, v, r); else LOOKUP(flag_names, v, r); return r; }
static const char *var_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(var_names, v, r); else LOOKUP(var_names, v, r); return r; }
static const char *mvt_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(movement_names, v, r); else LOOKUP(movement_names, v, r); return r; }
static const char *song_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(song_names, v, r); else LOOKUP(song_names, v, r); return r; }
static const char *mapscript_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(map_script_names, v, r); else LOOKUP(map_script_names, v, r); return r; }
static const char *fade_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(fade_names, v, r); else LOOKUP(fade_names, v, r); return r; }
static const char *mvtype_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(movement_type_names, v, r); else LOOKUP(movement_type_names, v, r); return r; }
static const char *textcolor_nm(unsigned v) { const char *r = NULL; if (fam_rs()) LOOKUPH(text_color_names, v, r); else LOOKUP(text_color_names, v, r); return r; }
static const char *special_nm(unsigned v) { return fam_rs() ? IDNAMEH(specials_h, v) : IDNAME(specials_frlg_n, v); }
static const char *species_nm(unsigned v) { return fam_rs() ? IDNAMEH(species_ids, v) : IDNAME(species_ids, v); }
static const char *item_nm(unsigned v) { return fam_rs() ? IDNAMEH(item_ids, v) : IDNAME(item_ids, v); }
static const char *move_nm(unsigned v) { return fam_rs() ? IDNAMEH(move_ids, v) : IDNAME(move_ids, v); }
static const char *trainer_nm(unsigned v) { return fam_rs() ? IDNAMEH(trainer_ids, v) : IDNAME(trainer_ids, v); }
static const char *multi_nm(unsigned v) { return fam_rs() ? IDNAMEH(multichoice_ids, v) : IDNAME(multichoice_ids, v); }

enum { N_NONE, N_FLAG, N_ITEM, N_SPECIES, N_MOVE, N_TRAINER, N_SONG, N_SPECIAL, N_MULTI, N_COND, N_STD, N_FADE,
       N_MVTYPE, N_TEXTCOLOR };
static int arg_naming(const char *c, int i)
{
    static const struct { const char *cmd; int arg, kind; } t[] = {
        {"setflag", 0, N_FLAG}, {"clearflag", 0, N_FLAG}, {"checkflag", 0, N_FLAG}, {"setworldmapflag", 0, N_FLAG},
        {"additem", 0, N_ITEM}, {"removeitem", 0, N_ITEM}, {"checkitem", 0, N_ITEM}, {"checkitemspace", 0, N_ITEM},
        {"checkitemtype", 0, N_ITEM}, {"addpcitem", 0, N_ITEM}, {"checkpcitem", 0, N_ITEM},
        {"bufferitemname", 1, N_ITEM}, {"bufferitemnameplural", 1, N_ITEM}, {"givemon", 2, N_ITEM},
        {"givemon", 0, N_SPECIES}, {"giveegg", 0, N_SPECIES}, {"setwildbattle", 0, N_SPECIES}, {"playmoncry", 0, N_SPECIES},
        {"bufferspeciesname", 1, N_SPECIES}, {"showmonpic", 0, N_SPECIES},
        {"checkpartymove", 0, N_MOVE}, {"setmonmove", 2, N_MOVE}, {"buffermovename", 1, N_MOVE},
        {"trainerbattle", 1, N_TRAINER}, {"checktrainerflag", 0, N_TRAINER}, {"settrainerflag", 0, N_TRAINER},
        {"cleartrainerflag", 0, N_TRAINER},
        {"playse", 0, N_SONG}, {"playfanfare", 0, N_SONG}, {"playbgm", 0, N_SONG}, {"savebgm", 0, N_SONG}, {"fadenewbgm", 0, N_SONG},
        {"special", 0, N_SPECIAL}, {"specialvar", 1, N_SPECIAL},
        {"multichoice", 2, N_MULTI}, {"multichoicedefault", 2, N_MULTI}, {"multichoicegrid", 2, N_MULTI},
        {"goto_if", 0, N_COND}, {"call_if", 0, N_COND}, {"gotostd_if", 0, N_COND}, {"callstd_if", 0, N_COND},
        {"gotostd", 0, N_STD}, {"callstd", 0, N_STD}, {"gotostd_if", 1, N_STD}, {"callstd_if", 1, N_STD},
        {"fadescreen", 0, N_FADE}, {"fadescreenspeed", 0, N_FADE}, {"setobjectmovementtype", 1, N_MVTYPE},
        {"textcolor", 0, N_TEXTCOLOR},
    };
    unsigned k;
    for (k = 0; k < sizeof t / sizeof *t; k++) if (t[k].arg == i && !strcmp(t[k].cmd, c)) return t[k].kind;
    return N_NONE;
}

/* the name of a number argument, NULL to write the number */
static const char *arg_name(const Ins *in, int i)
{
    unsigned v = in->v[i];
    int kind = arg_naming(pcmd[in->op].name, i);
    if (kind == N_SPECIAL) return special_nm(v);
    if (kind == N_MULTI) return multi_nm(v);
    if (kind == N_FLAG) return flag_nm(v);
    if (kind == N_COND) return v < 6 ? cond_n[v] : NULL;
    if (kind == N_STD) return std_nm(v);
    if (kind == N_FADE) return fade_nm(v);
    if (kind == N_MVTYPE) return mvtype_nm(v);
    if (kind == N_TEXTCOLOR) return textcolor_nm(v);
    if (i == 0 && in->sz[0] == 2 && (strstr(pcmd[in->op].name, "object") || strstr(pcmd[in->op].name, "movement")))
        { if (v == 0xFF) return "LOCALID_PLAYER"; if (v == 0x7F) return "LOCALID_CAMERA"; }
    if (in->sz[i] == 2 && ((v >= 0x4000 && v < 0x4100) || (v >= 0x8000 && v < 0x8020))) return var_nm(v);
    switch (kind) {
    case N_ITEM: return v ? item_nm(v) : NULL;
    case N_SPECIES: return v ? species_nm(v) : NULL;
    case N_MOVE: return v ? move_nm(v) : NULL;
    case N_TRAINER: return trainer_nm(v);
    case N_SONG: return song_nm(v);
    default: return NULL;
    }
}

static int map_known(int g, int n)
{
    int k;
    for (k = 0; k < nsmaps; k++) if (smaps[k].group == g && smaps[k].num == n) return ident_ok(map_name(g, n));
    return 0;
}

static int nconst;
static void const_line(Out *f, const char *n, unsigned v) { if (n && ident_ok(n)) { oprintf(f, "  %s = 0x%X,\n", n, v); nconst++; } }
#define CONST_PAIRS(tab) do { size_t i_; for (i_ = 0; i_ < sizeof tab / sizeof *tab; i_++) const_line(f, tab[i_].name, (unsigned)tab[i_].id); } while (0)
#define CONST_IDS(tab) do { size_t i_; for (i_ = 0; i_ < sizeof tab / sizeof *tab; i_++) const_line(f, tab[i_], (unsigned)i_); } while (0)
#define CONST_PAIRSH(tab) do { size_t i_; for (i_ = 0; i_ < HN(tab); i_++) const_line(f, HT(tab)[i_].name, (unsigned)HT(tab)[i_].id); } while (0)
#define CONST_IDSH(tab) do { size_t i_; for (i_ = 0; i_ < HN(tab); i_++) const_line(f, HT(tab)[i_], (unsigned)i_); } while (0)

static void write_constants(void)
{
    Out *f = open_out("scripts/constants.lua");
    unsigned k;
    oprintf(f, "-- the names scripts use (ember-pack, from the decompilations' constants)\nreturn {\n");
    for (k = 0; k < nstd(); k++) const_line(f, std_nm(k), k);
    for (k = 0; k < sizeof cond_n / sizeof *cond_n; k++) const_line(f, cond_n[k], k);
    const_line(f, "LOCALID_PLAYER", 0xFF); const_line(f, "LOCALID_CAMERA", 0x7F);
    for (k = 0; k < (unsigned)nsmaps; k++) if (map_known(smaps[k].group, smaps[k].num))
        const_line(f, map_name(smaps[k].group, smaps[k].num), (unsigned)(smaps[k].group << 8 | smaps[k].num));
    if (fam_rs()) {
        CONST_PAIRSH(map_script_names); CONST_PAIRSH(fade_names); CONST_PAIRSH(movement_type_names); CONST_PAIRSH(text_color_names);
        CONST_PAIRSH(flag_names); CONST_PAIRSH(var_names); CONST_PAIRSH(movement_names); CONST_PAIRSH(song_names);
        CONST_IDSH(specials_h); CONST_IDSH(species_ids); CONST_IDSH(item_ids); CONST_IDSH(move_ids);
        CONST_IDSH(trainer_ids); CONST_IDSH(multichoice_ids);
    } else {
        CONST_PAIRS(map_script_names); CONST_PAIRS(fade_names); CONST_PAIRS(movement_type_names); CONST_PAIRS(text_color_names);
        CONST_PAIRS(flag_names); CONST_PAIRS(var_names); CONST_PAIRS(movement_names); CONST_PAIRS(song_names);
        CONST_IDS(specials_frlg_n); CONST_IDS(species_ids); CONST_IDS(item_ids); CONST_IDS(move_ids);
        CONST_IDS(trainer_ids); CONST_IDS(multichoice_ids);
    }
    oprintf(f, "}\n");
    close_out(f);
}

/* ---- writing ---------------------------------------------------------------------------------------------- */

static void out_num(Out *f, int sz, uint32_t v)
{
    if (sz == 1 || v < 0x100) oprintf(f, "%u", (unsigned)v);
    else oprintf(f, "0x%X", (unsigned)v);
}

static void out_text(Out *f, uint32_t off)
{
    int n = 0;
    while (off + (uint32_t)n < rom.size && rom.data[off + (uint32_t)n] != 0xFF && n < 4000) n++;
    ostr(f, rom.data + off, n + 1);
}

static void out_arg(Out *f, const Ins *in, int i)
{
    uint32_t o = in->v[i] & 0xFFFFFF;
    int k;
    switch (arg_kind(in, i)) {
    case A_LABEL: { const char *l = script_label(in->v[i]); if (l) oprintf(f, "%s", l); else { oprintf(f, "0"); nwarn_bad++; } break; }
    case A_TEXT: out_text(f, o); break;
    case A_MOVE:
        oprintf(f, "{");
        for (k = 0; k < 256 && o + (uint32_t)k < rom.size && rom.data[o + (uint32_t)k] != 0xFE; k++) {
            const char *n = mvt_nm(rom.data[o + (uint32_t)k]);
            if (n) oprintf(f, "%s%s", k ? ", " : "", n); else oprintf(f, "%s0x%02X", k ? ", " : "", rom.data[o + (uint32_t)k]);
        }
        oprintf(f, "}");
        break;
    case A_MART:
        oprintf(f, "mart{");
        for (k = 0; k < 256 && o + (uint32_t)k * 2 + 2 <= rom.size && rom_u16(&rom, o + (uint32_t)k * 2); k++)
            oprintf(f, "%s%u", k ? ", " : "", (unsigned)rom_u16(&rom, o + (uint32_t)k * 2));
        oprintf(f, "}");
        break;
    case A_NATIVE: {
        const char *s = symmap_name_at(sym, o & ~1u);
        if (ident_ok(s)) oprintf(f, "native\"%s\"", s); else oprintf(f, "native(0x%X)", (unsigned)in->v[i]);
        break; }
    case A_DATA: nwarn_data++; if (getenv("PACK_DEBUG")) fprintf(stderr, "  scripts: data pointer in %s at arg %d\n", pcmd[in->op].name, i);
        out_num(f, in->sz[i], in->v[i]); break;
    default: { const char *n = arg_name(in, i); if (n) oprintf(f, "%s", n); else out_num(f, in->sz[i], in->v[i]); break; }
    }
}

static void out_cmd_name(Out *f, const char *n)
{
    oprintf(f, "%s%s", n, !strcmp(n, "end") || !strcmp(n, "return") || !strcmp(n, "goto") ? "_" : "");
}

/* one run of commands from a label to the next stop */
static void write_run(Out *f, uint32_t off)
{
    int guard;
    for (guard = 0; guard < 4000 && (sflags[off] & F_CODE) && !(sflags[off] & F_DONE); guard++) {
        Ins in, nx;
        int i;
        if (sflags[off] & F_LABEL) oprintf(f, "\nlabel \"%s\"\n", slab[label_index(off)].name);
        sflags[off] |= F_DONE;
        decode_ins(off, &in);
        if (is_cmd(pcmd[in.op].name, "loadword") && in.v[0] == 0 && arg_kind(&in, 1) == A_TEXT &&
            !(sflags[off + (uint32_t)in.len] & F_LABEL) && (sflags[off + (uint32_t)in.len] & F_CODE) &&
            !decode_ins(off + (uint32_t)in.len, &nx) && is_cmd(pcmd[nx.op].name, "callstd")) {
            oprintf(f, "msgbox(");
            out_text(f, in.v[1] & 0xFFFFFF);
            if (nx.v[0] < nstd()) oprintf(f, ", %s)\n", std_nm(nx.v[0]));
            else oprintf(f, ", %u)\n", (unsigned)nx.v[0]);
            sflags[off + (uint32_t)in.len] |= F_DONE;
            off += (uint32_t)(in.len + nx.len);
            continue;
        }
        out_cmd_name(f, pcmd[in.op].name);
        oprintf(f, "(");
        i = 0;
        if (strstr(pcmd[in.op].name, "warp") && in.n >= 2 && in.sz[0] == 1 && in.sz[1] == 1 && map_known((int)in.v[0], (int)in.v[1])) {
            oprintf(f, "%s", map_name((int)in.v[0], (int)in.v[1]));      /* group, num -> one MAP_* */
            i = 2;
        }
        for (; i < in.n; i++) { if (i) oprintf(f, ", "); out_arg(f, &in, i); }
        oprintf(f, ")\n");
        off += (uint32_t)in.len;
        if (stops(&in)) break;
    }
}

static int by_label_off(const void *a, const void *b)
{
    uint32_t x = slab[*(const int *)a].off, y = slab[*(const int *)b].off;
    return x < y ? -1 : x > y;
}

/* the file of a run: its map if every label in it belongs to one map, else common */
static int run_owner(uint32_t off)
{
    int owner = -2, guard;
    for (guard = 0; guard < 4000 && (sflags[off] & F_CODE); guard++) {
        Ins in;
        if (sflags[off] & F_LABEL) {
            int o = slab[label_index(off)].owner;
            if (owner == -2) owner = o; else if (owner != o) return -1;
        }
        decode_ins(off, &in);
        if (stops(&in)) break;
        off += (uint32_t)in.len;
    }
    return owner < 0 ? -1 : owner;
}

static void write_mapscripts(Out *f, const SMap *sm)
{
    uint32_t o;
    oprintf(f, "\nmapscripts(\"%s\", {\n", sm->tname);
    for (o = sm->table; o + 5 <= rom.size && rom.data[o]; o += 5) {
        unsigned ty = rom.data[o];
        uint32_t p = rom_u32(&rom, o + 1), q;
        if (ty == 2 || ty == 4) {
            if (mapscript_nm(ty)) oprintf(f, "  {%s, {", mapscript_nm(ty)); else oprintf(f, "  {%u, {", ty);
            if (valid_ptr(p))
                for (q = p & 0xFFFFFF; q + 8 <= rom.size && rom_u16(&rom, q); q += 8) {
                    const char *l = script_label(rom_u32(&rom, q + 4));
                    const char *vn = var_nm(rom_u16(&rom, q));
                    if (vn) oprintf(f, "{%s, %u, %s}, ", vn, (unsigned)rom_u16(&rom, q + 2), l ? l : "0");
                    else oprintf(f, "{0x%X, %u, %s}, ", (unsigned)rom_u16(&rom, q), (unsigned)rom_u16(&rom, q + 2), l ? l : "0");
                }
            oprintf(f, "}},\n");
        } else {
            const char *l = script_label(p);
            if (mapscript_nm(ty)) oprintf(f, "  {%s, %s},\n", mapscript_nm(ty), l ? l : "0");
            else oprintf(f, "  {%u, %s},\n", ty, l ? l : "0");
        }
    }
    oprintf(f, "})\n");
}

static void write_scripts(void)
{
    int *order = malloc((size_t)(nslab ? nslab : 1) * sizeof *order), *fileof, i, k, nfiles_s = 0;
    uint32_t std;
    Out *idx;
    if (!order) die("out of memory");
    for (i = 0; i < nslab; i++) order[i] = i;
    qsort(order, (size_t)nslab, sizeof *order, by_label_off);
    fileof = malloc((size_t)(nslab ? nslab : 1) * sizeof *fileof);
    for (i = 0; i < nslab; i++) fileof[i] = -2;
    for (i = 0; i < nslab; i++) {                           /* runs start at labels no command runs into */
        uint32_t off = slab[order[i]].off;
        if (!(sflags[off] & F_CODE) || (sflags[off] & F_FALL)) continue;
        fileof[order[i]] = run_owner(off);
    }
    mkdirs("scripts"); mkdirs("scripts/maps");
    write_constants();
    idx = open_out("scripts/index.lua");
    oprintf(idx, "-- the script files of the pack, in load order (labels are global)\nreturn {\n");
    for (k = -1; k < nsmaps; k++) {                         /* common first, then one file per map */
        char rel[160];
        Out *f = NULL;
        for (i = 0; i < nslab; i++) {
            uint32_t off = slab[order[i]].off;
            if (fileof[order[i]] != k || (sflags[off] & F_DONE)) continue;
            if (!f) {
                if (k < 0) snprintf(rel, sizeof rel, "scripts/common.lua");
                else snprintf(rel, sizeof rel, "scripts/maps/%s.lua", map_name(smaps[k].group, smaps[k].num));
                f = open_out(rel);
                oprintf(f, "-- event scripts (ember-pack); one statement per script command\n");
            }
            write_run(f, off);
        }
        if (k < 0 && !symmap_lookup(sym, "gStdScripts", &std)) {
            if (!f) { snprintf(rel, sizeof rel, "scripts/common.lua"); f = open_out(rel); }
            oprintf(f, "\npointers(\"gStdScripts\", {");
            for (i = 0; i < (int)nstd(); i++) { const char *l = script_label(rom_u32(&rom, std + (uint32_t)i * 4)); oprintf(f, "%s%s", i ? ", " : "", l ? l : "0"); }
            oprintf(f, "})\n");
        }
        if (k < 0) {                                        /* tables shared by several maps */
            int j;
            for (j = 0; j < nsmaps; j++)
                if (smaps[j].table && smaps[j].shared && smaps[j].first == j) {
                    if (!f) { snprintf(rel, sizeof rel, "scripts/common.lua"); f = open_out(rel); }
                    write_mapscripts(f, &smaps[j]);
                }
        }
        if (k >= 0 && smaps[k].table && !smaps[k].shared) {
            if (!f) {
                snprintf(rel, sizeof rel, "scripts/maps/%s.lua", map_name(smaps[k].group, smaps[k].num));
                f = open_out(rel);
                oprintf(f, "-- event scripts (ember-pack); one statement per script command\n");
            }
            write_mapscripts(f, &smaps[k]);
        }
        if (f) { close_out(f); oprintf(idx, "  \"%s\",\n", rel + 8); nfiles_s++; }
    }
    oprintf(idx, "}\n");
    close_out(idx);
    printf("  scripts: %d labels in %d files, %d names (%d data pointers, %d problems)\n", nslab, nfiles_s, nconst, nwarn_data, nwarn_bad);
    free(order); free(fileof);
}
