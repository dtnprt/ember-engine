/* Game data tables: decoded from the ROM (this file) or read from a pack (pack.c). */
#include "gamedata.h"
#include "pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t symv(const World *w, const char *a, const char *b)   /* a table by its FireRed or Ruby name */
{
    uint32_t o;
    if (!symmap_lookup(w->sym, a, &o)) return o;
    if (b && !symmap_lookup(w->sym, b, &o)) return o;
    return 0;
}

static unsigned u16at(const Rom *r, uint32_t o) { return o + 2 <= r->size ? (unsigned)(r->data[o] | r->data[o + 1] << 8) : 0; }

static void name_at(const Rom *r, uint32_t t, unsigned i, unsigned stride, uint8_t *out, int len)
{
    int k;
    out[0] = 0xFF;
    if (!t || t + (i + 1) * stride > r->size) return;
    for (k = 0; k < len - 1 && r->data[t + i * stride + (unsigned)k] != 0xFF; k++) out[k] = r->data[t + i * stride + (unsigned)k];
    out[k] = 0xFF;
}

static uint32_t ptr8(const Rom *r, uint32_t o)            /* a ROM pointer at o as an offset, 0 if none */
{
    uint32_t p = o + 4 <= r->size ? rom_u32(r, o) : 0;
    return (p >> 24) == 8 && (p & 0xFFFFFF) < r->size ? p & 0xFFFFFF : 0;
}

static void items_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    static const uint8_t rs_pocket[6] = { 0, POCKET_ITEMS, POCKET_POKE_BALLS, POCKET_TM_CASE, POCKET_BERRY_POUCH, POCKET_KEY_ITEMS };
    uint32_t t = symv(w, "gItems", NULL);
    int fam = rom_family(r), i;
    d->nitems = fam == FAM_FRLG ? 375 : fam == FAM_RS ? 349 : 377;
    if (!t || !(d->items = calloc((size_t)d->nitems, sizeof *d->items))) { d->nitems = 0; return; }
    for (i = 0; i < d->nitems; i++) {
        ItemEntry *e = &d->items[i];
        uint32_t o = t + (uint32_t)i * 44, ds;
        if (o + 44 > r->size) { e->name[0] = 0xFF; continue; }
        name_at(r, t, (unsigned)i, 44, e->name, 14);
        e->price = (uint16_t)u16at(r, o + 16);
        e->hold = r->data[o + 18]; e->hold_param = r->data[o + 19];
        e->pocket = r->data[o + 26];
        if (fam != FAM_FRLG) e->pocket = e->pocket < 6 ? rs_pocket[e->pocket] : 0;
        if ((ds = ptr8(r, o + 20)) != 0) {
            int n = 0;
            while (n < 512 && ds + (uint32_t)n < r->size && r->data[ds + (uint32_t)n] != 0xFF) n++;
            if ((e->desc = malloc((size_t)n + 1))) { memcpy(e->desc, r->data + ds, (size_t)n); e->desc[n] = 0xFF; e->ndesc = n + 1; }
        }
    }
}

static void trainers_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    uint32_t t = symv(w, "gTrainers", NULL), cn = symv(w, "gTrainerClassNames", NULL), money = symv(w, "gTrainerMoneyTable", NULL), o;
    int fam = rom_family(r), i, k, maxcls = 0, defmoney = 5;
    d->ntrainers = fam == FAM_FRLG ? 743 : fam == FAM_RS ? 694 : 855;
    if (!t || !(d->trainers = calloc((size_t)d->ntrainers, sizeof *d->trainers))) { d->ntrainers = 0; return; }
    for (i = 0; i < d->ntrainers; i++) {
        TrainerEntry *e = &d->trainers[i];
        uint32_t party;
        int flags, n;
        o = t + (uint32_t)i * 40;
        if (o + 40 > r->size) break;
        flags = r->data[o]; n = r->data[o + 0x20];
        e->cls = r->data[o + 1]; e->music = r->data[o + 2]; e->pic = r->data[o + 3];
        for (k = 0; k < 12; k++) e->name[k] = r->data[o + 4 + (uint32_t)k];
        for (k = 0; k < 4; k++) e->items[k] = (uint16_t)u16at(r, o + 0x10 + (uint32_t)k * 2);
        e->dbl = r->data[o + 0x18] != 0;
        e->ai_flags = rom_u32(r, o + 0x1C);
        e->custom_moves = flags & 1; e->held_items = (flags >> 1) & 1;
        if (e->cls > maxcls) maxcls = e->cls;
        if (!(party = ptr8(r, o + 0x24)) || n < 1) continue;
        e->nparty = (uint8_t)(n > 6 ? 6 : n);
        for (k = 0; k < e->nparty; k++) {
            TrainerMon *m = &e->party[k];
            uint32_t p = party + (uint32_t)k * ((flags & 1) ? 16u : 8u), mo;
            int q;
            m->iv = (uint16_t)u16at(r, p); m->level = (uint16_t)u16at(r, p + 2); m->species = (uint16_t)u16at(r, p + 4);
            if (flags & 2) m->item = (uint16_t)u16at(r, p + 6);
            mo = p + ((flags & 2) ? 8u : 6u);
            if (flags & 1) for (q = 0; q < 4; q++) m->moves[q] = (uint16_t)u16at(r, mo + (uint32_t)q * 2);
        }
    }
    d->nclasses = maxcls + 1;
    if (!(d->classes = calloc((size_t)d->nclasses, sizeof *d->classes))) { d->nclasses = 0; return; }
    if (money) {                                            /* (class, factor) pairs; the 0xFF entry is the default */
        for (o = money; o + 4 <= r->size && r->data[o] != 0xFF; o += 4) ;
        if (o + 4 <= r->size) defmoney = r->data[o + 1];
    }
    for (i = 0; i < d->nclasses; i++) {
        TrainerClassEntry *c = &d->classes[i];
        name_at(r, cn, (unsigned)i, 13, c->name, 13);
        c->money = (uint8_t)defmoney;
        if (money) for (o = money; o + 4 <= r->size && r->data[o] != 0xFF; o += 4) if (r->data[o] == i) { c->money = r->data[o + 1]; break; }
        /* the engine's battle music and rivals (FireRed classes; the Hoenn games keep these for now) */
        c->battle_music = 297; c->victory_music = 310;
        if (i == 90) { c->battle_music = 299; c->victory_music = 312; }
        if (i == 84 || i == 87) { c->battle_music = 296; c->victory_music = 312; }
        c->rival = i == 81 || i == 89 || i == 90;
    }
}

static void wild_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    static const int nslots[WILD_KINDS] = { 12, 5, 5, 10 };
    uint32_t t = symv(w, "gWildMonHeaders", NULL), o;
    int n = 0, i, k, q;
    if (!t) return;
    for (o = t; o + 20 <= r->size && r->data[o] != 0xFF; o += 20) n++;
    if (!n || !(d->wild = calloc((size_t)n, sizeof *d->wild))) return;
    d->nwild = n;
    for (i = 0; i < n; i++) {
        WildEntry *e = &d->wild[i];
        o = t + (uint32_t)i * 20;
        e->group = (int8_t)r->data[o]; e->num = (int8_t)r->data[o + 1];
        for (k = 0; k < WILD_KINDS; k++) {
            uint32_t info = ptr8(r, o + 4 + (uint32_t)k * 4), mons;
            if (!info || !(mons = ptr8(r, info + 4))) continue;
            e->area[k].rate = r->data[info];
            e->area[k].n = (uint8_t)nslots[k];
            for (q = 0; q < nslots[k]; q++) {
                uint32_t m = mons + (uint32_t)q * 4;
                if (m + 4 > r->size) break;
                e->area[k].slot[q].min = r->data[m]; e->area[k].slot[q].max = r->data[m + 1];
                e->area[k].slot[q].species = (uint16_t)u16at(r, m + 2);
            }
        }
    }
}

static int text_at(const Rom *r, uint32_t p, uint8_t **out)   /* a game string at p (0xFF incl.) into *out */
{
    int n = 0;
    *out = NULL;
    if (!p) return 0;
    while (n < 1024 && p + (uint32_t)n < r->size && r->data[p + (uint32_t)n] != 0xFF) n++;
    if (!(*out = malloc((size_t)n + 1))) return 0;
    memcpy(*out, r->data + p, (size_t)n); (*out)[n] = 0xFF;
    return n + 1;
}

static void misc_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    int fam = rom_family(r), i, k;
    uint32_t t, o, resp;
    /* Pokédex entries */
    if ((t = symv(w, "gPokedexEntries", NULL)) != 0 && (d->dex = calloc(387, sizeof *d->dex))) {
        d->ndex = 387;
        for (i = 0; i < d->ndex; i++) {
            DexEntry *e = &d->dex[i];
            o = t + (uint32_t)i * 36;
            if (o + 36 > r->size) break;
            for (k = 0; k < 12 && r->data[o + (uint32_t)k] != 0xFF; k++) e->category[k] = r->data[o + (uint32_t)k];
            e->category[k] = 0xFF;
            e->height = (uint16_t)u16at(r, o + 12); e->weight = (uint16_t)u16at(r, o + 14);
            e->ntext = text_at(r, ptr8(r, o + 16), &e->text);
            if (fam != FAM_FRLG) e->ntext2 = text_at(r, ptr8(r, o + 20), &e->text2);
        }
    }
    /* heal locations and where a whiteout respawns (FireRed/LeafGreen) */
    if ((t = symv(w, "sHealLocations", NULL)) != 0) {
        resp = symv(w, "sWhiteoutRespawnHealCenterMapIdxs", NULL);
        d->nheal = fam == FAM_FRLG ? 20 : fam == FAM_RS ? 22 : 22;
        if ((d->heal = calloc((size_t)d->nheal, sizeof *d->heal)))
            for (i = 0; i < d->nheal; i++) {
                HealEntry *e = &d->heal[i];
                o = t + (uint32_t)i * 8;
                e->group = (int8_t)r->data[o]; e->num = (int8_t)r->data[o + 1];
                e->x = (int16_t)u16at(r, o + 2); e->y = (int16_t)u16at(r, o + 4);
                e->respawn_group = e->respawn_num = -1;
                if (resp) { e->respawn_group = (int8_t)r->data[resp + (uint32_t)i * 4]; e->respawn_num = (int8_t)r->data[resp + (uint32_t)i * 4 + 2]; }
            }
        else d->nheal = 0;
    }
    /* region map section names */
    if ((d->mapsec_names = malloc(256 * sizeof *d->mapsec_names))) {
        uint32_t names = symv(w, "sMapNames", NULL), entries = symv(w, "gRegionMapEntries", NULL);
        for (i = 0; i < 256; i++) {
            uint32_t p = 0;
            d->mapsec_names[i][0] = 0xFF;
            if (names && i >= 0x58 && i < 0xC5) p = ptr8(r, names + (uint32_t)(i - 0x58) * 4);     /* FireRed: Kanto only */
            if (entries && i < 0x58) p = ptr8(r, entries + (uint32_t)i * 8 + 4);                 /* Hoenn */
            if (p) { for (k = 0; k < 23 && p + (uint32_t)k < r->size && r->data[p + (uint32_t)k] != 0xFF; k++) d->mapsec_names[i][k] = r->data[p + (uint32_t)k];
                     d->mapsec_names[i][k] = 0xFF; }
        }
    }
    /* in-game trades */
    if ((t = symv(w, "sInGameTrades", "gIngameTrades")) != 0) {
        d->ntrades = fam == FAM_FRLG ? 9 : fam == FAM_RS ? 3 : 4;
        if ((d->trades = calloc((size_t)d->ntrades, sizeof *d->trades)))
            for (i = 0; i < d->ntrades; i++) {
                TradeEntry *e = &d->trades[i];
                const uint8_t *p = r->data + t + (uint32_t)i * 0x3C;
                if (t + (uint32_t)(i + 1) * 0x3C > r->size) break;
                memcpy(e->nick, p, 11); memcpy(e->ivs, p + 0x0E, 6); memcpy(e->contest, p + 0x1C, 5); memcpy(e->ot_name, p + 0x2B, 11);
                e->species = (uint16_t)(p[0x0C] | p[0x0D] << 8); e->second_ability = p[0x14];
                e->ot_id = (uint32_t)(p[0x18] | p[0x19] << 8 | p[0x1A] << 16) | (uint32_t)p[0x1B] << 24;
                e->personality = (uint32_t)(p[0x24] | p[0x25] << 8 | p[0x26] << 16) | (uint32_t)p[0x27] << 24;
                e->item = (uint16_t)(p[0x28] | p[0x29] << 8); e->mail = p[0x2A];
                e->ot_gender = p[0x36]; e->sheen = p[0x37]; e->wanted = (uint16_t)(p[0x38] | p[0x39] << 8);
            }
        else d->ntrades = 0;
    }
    /* VS Seeker rematches (FireRed/LeafGreen): six trainer tiers and the map */
    if ((t = symv(w, "sRematches", NULL)) != 0) {
        int n = 0;
        while (n < 221 && t + (uint32_t)n * 16 + 16 <= r->size && u16at(r, t + (uint32_t)n * 16)) n++;
        if (n && (d->rematches = calloc((size_t)n, sizeof *d->rematches))) {
            d->nrematches = n;
            for (i = 0; i < n; i++) {
                o = t + (uint32_t)i * 16;
                for (k = 0; k < 6; k++) d->rematches[i].trainers[k] = (uint16_t)u16at(r, o + (uint32_t)k * 2);
                d->rematches[i].group = (int8_t)u16at(r, o + 12); d->rematches[i].num = (int8_t)u16at(r, o + 14);
            }
        }
    }
}

TextList *gamedata_text_list(GameData *d, const char *key, int n)
{
    TextList *l, *nt;
    int i;
    for (i = 0; i < d->ntexts; i++) if (!strcmp(d->texts[i].key, key)) return &d->texts[i];
    if (n < 1 || !(nt = realloc(d->texts, (size_t)(d->ntexts + 1) * sizeof *nt))) return NULL;
    d->texts = nt;
    l = &d->texts[d->ntexts];
    memset(l, 0, sizeof *l);
    snprintf(l->key, sizeof l->key, "%s", key);
    if (!(l->s = calloc((size_t)n, sizeof *l->s)) || !(l->len = calloc((size_t)n, sizeof *l->len))) { free(l->s); free(l->len); return NULL; }
    l->n = n;
    d->ntexts++;
    return l;
}

void gamedata_text_set(TextList *l, int i, const uint8_t *s, int len)
{
    if (!l || i < 0 || i >= l->n || !s || len < 1) return;
    free(l->s[i]);
    if ((l->s[i] = malloc((size_t)len))) { memcpy(l->s[i], s, (size_t)len); l->s[i][len - 1] = 0xFF; l->len[i] = len; }
}

static int text_len_at(const Rom *r, uint32_t p)        /* bytes of the game string at p including 0xFF */
{
    int n = 0;
    while (n < 2048 && p + (uint32_t)n < r->size && r->data[p + (uint32_t)n] != 0xFF) n++;
    return n + 1;
}

static void rom_text_into(const Rom *r, TextList *l, int i, uint32_t p)
{
    if (p && p < r->size) gamedata_text_set(l, i, r->data + p, text_len_at(r, p));
}

static void rom_text_table(const World *w, GameData *d, const char *key, const char *sym, int first, int n, int stride, int per)
{
    const Rom *r = w->rom;
    uint32_t t = symv(w, sym, NULL);
    TextList *l;
    int i, k;
    if (!t || !(l = gamedata_text_list(d, key, first + n * per))) return;
    for (i = 0; i < n; i++)
        for (k = 0; k < per; k++) rom_text_into(r, l, first + i * per + k, ptr8(r, t + (uint32_t)(i * stride + k * 4)));
}

static void texts_from_rom(const World *w, GameData *d)
{
    static const char *const singles[] = {
        "gText_BillSPc", "gText_SomeoneSPc", "gText_SPc", "gText_ProfOakSPc", "gText_HallOfFame_2", "gText_LogOff",
        "gText_WelcomeToHOF", "gText_NowOn", "gText_Other", "gOtherText_Exit",
        "PokedexRating_Text_LessThan10", "PokedexRating_Text_LessThan20", "PokedexRating_Text_LessThan30",
        "PokedexRating_Text_LessThan40", "PokedexRating_Text_LessThan50", "PokedexRating_Text_LessThan60",
        "PokedexRating_Text_LessThan70", "PokedexRating_Text_LessThan80", "PokedexRating_Text_LessThan90",
        "PokedexRating_Text_LessThan100", "PokedexRating_Text_LessThan110", "PokedexRating_Text_LessThan120",
        "PokedexRating_Text_LessThan130", "PokedexRating_Text_LessThan140", "PokedexRating_Text_LessThan150",
        "PokedexRating_Text_Complete" };
    static const char *const menu_singles[] = { "gText_Player", "gText_Time", "gText_Pokedex", "gText_Badges" };
    const Rom *r = w->rom;
    int fam = rom_family(r), i;
    uint32_t o;
    for (i = 0; i < (int)(sizeof singles / sizeof *singles) + 4; i++) {
        const char *nm = i < (int)(sizeof singles / sizeof *singles) ? singles[i] : menu_singles[i - (int)(sizeof singles / sizeof *singles)];
        if ((o = symv(w, nm, NULL)) == 0 || o + 1 >= r->size) continue;
        if (r->data[o] == 0xFF && r->data[o + 1] != 0xFF) o++;     /* the symbol map hit the previous text's end */
        if (r->data[o] != 0xFF) rom_text_into(r, gamedata_text_list(d, nm, 1), 0, o);
    }
    rom_text_table(w, d, "battle", "gBattleStringsTable", 12, fam == FAM_FRLG ? 374 : 351, 4, 1);
    rom_text_table(w, d, "stat_names", "gStatNamesTable", 0, 8, 4, 1);
    rom_text_table(w, d, "credits", "sCreditsTexts", 0, 40, 12, 2);
    rom_text_table(w, d, "elevator_floors", "sFloorNamePointers", 0, 15, 4, 1);
    rom_text_table(w, d, "seagallop_destinations", "sSeagallopDestStrings", 0, 8, 4, 1);
    rom_text_table(w, d, "std_strings", "gStdStringPtrs", 0, 29, 4, 1);
    /* FD 07..0D: the strings before gExpandedPlaceholder_Red in ROM order (Sapphire Ruby Aqua Magma Archie Maxie
       Kyogre Groudon); LeafGreen swaps the pairs */
    if ((o = symv(w, "gExpandedPlaceholder_Red", NULL)) > 64 && o < r->size) {
        static const uint8_t fr[7] = { 1, 3, 2, 5, 4, 7, 6 }, lg[7] = { 0, 2, 3, 4, 5, 6, 7 };
        uint32_t st[8], e = o - 1;
        int back, ok = 1;
        TextList *l;
        for (back = 7; back >= 0; back--) {
            uint32_t s0 = e;
            if (e == 0) { ok = 0; break; }
            while (s0 > 0 && r->data[s0 - 1] != 0xFF) s0--;
            st[back] = s0;
            e = s0 - 1;
        }
        if (ok && (l = gamedata_text_list(d, "placeholders", 7)))
            for (i = 0; i < 7; i++) rom_text_into(r, l, i, st[(r->profile && r->profile->game == GAME_LEAFGREEN ? lg : fr)[i]]);
    }
    /* multichoice lists: (texts, count) pairs; each text entry is (text, unused) */
    if ((o = symv(w, "sMultichoiceLists", "gMultichoiceLists")) != 0) {
        int nl = fam == FAM_FRLG ? 65 : 256;
        for (i = 0; i < nl && o + (uint32_t)i * 8 + 8 <= r->size; i++) {
            uint32_t lp = ptr8(r, o + (uint32_t)i * 8);
            int n = r->data[o + (uint32_t)i * 8 + 4], k;
            char key[32];
            TextList *l;
            if (!lp || n < 1 || n > 32) { if (fam == FAM_FRLG) continue; break; }
            snprintf(key, sizeof key, "multichoice/%d", i);
            if ((l = gamedata_text_list(d, key, n))) for (k = 0; k < n; k++) rom_text_into(r, l, k, ptr8(r, lp + (uint32_t)k * 8));
        }
    }
}

int gamedata_from_rom(const World *w, GameData *d)
{
    const Rom *r = w->rom;
    uint32_t info = symv(w, "gSpeciesInfo", "gBaseStats"), moves = symv(w, "gBattleMoves", NULL);
    uint32_t snames = symv(w, "gSpeciesNames", NULL), mnames = symv(w, "gMoveNames", NULL), t, o;
    unsigned s, k;
    memset(d, 0, sizeof *d);
    d->nspecies = 441; d->nevo = 412; d->nnational = 412; d->nmoves = 355; d->nabilities = 78; d->ntm = 58;
    d->species = calloc((size_t)d->nspecies, sizeof *d->species);
    d->moves = calloc((size_t)d->nmoves, sizeof *d->moves);
    d->ability_names = calloc((size_t)d->nabilities, sizeof *d->ability_names);
    if (!d->species || !d->moves || !d->ability_names) return -1;
    for (s = 0; s < (unsigned)d->nspecies; s++) {
        SpeciesEntry *e = &d->species[s];
        SpeciesData *o2 = &e->d;
        const uint8_t *p;
        name_at(r, snames, s, 11, e->name, 12);
        if (info && info + s * 28 + 28 <= r->size) {
            unsigned ev;
            p = r->data + info + s * 28;
            for (k = 0; k < 6; k++) o2->base[k] = p[k];
            o2->types[0] = p[6]; o2->types[1] = p[7]; o2->catch_rate = p[8]; o2->exp_yield = p[9]; o2->growth = p[0x13];
            ev = p[10] | p[11] << 8;
            for (k = 0; k < 6; k++) o2->ev_yield[k] = (uint8_t)((ev >> (k * 2)) & 3);
            o2->items[0] = (uint16_t)(p[12] | p[13] << 8); o2->items[1] = (uint16_t)(p[14] | p[15] << 8);
            o2->gender = p[16]; o2->egg_cycles = p[17]; o2->friendship = p[18];
            o2->egg_groups[0] = p[20]; o2->egg_groups[1] = p[21]; o2->abilities[0] = p[22]; o2->abilities[1] = p[23]; o2->safari_flee = p[24];
        }
        if ((t = symv(w, "gLevelUpLearnsets", NULL)) != 0) {
            uint32_t ptr = t + s * 4 + 4 <= r->size ? rom_u32(r, t + s * 4) : 0;
            if ((ptr >> 24) == 8) {
                uint16_t tmp[128];
                int n = 0;
                for (o = ptr & 0xFFFFFF; o + 2 <= r->size && n < 128; o += 2) {
                    unsigned v = u16at(r, o);
                    if (v == 0xFFFF) break;
                    tmp[n++] = (uint16_t)v;
                }
                if (n && (e->learnset = malloc((size_t)n * sizeof *tmp))) { memcpy(e->learnset, tmp, (size_t)n * sizeof *tmp); e->nlearn = n; }
            }
        }
        if (s < (unsigned)d->nevo && (t = symv(w, "gEvolutionTable", NULL)) != 0)
            for (k = 0; k < 5; k++) {
                o = t + s * 40u + k * 8;
                e->evo[k].method = (uint16_t)u16at(r, o); e->evo[k].param = (uint16_t)u16at(r, o + 2); e->evo[k].target = (uint16_t)u16at(r, o + 4);
            }
        if ((t = symv(w, "sTMHMLearnsets", "gTMHMLearnsets")) != 0 && t + s * 8 + 8 <= r->size) memcpy(e->tm, r->data + t + s * 8, 8);
        if ((t = symv(w, "sTutorLearnsets", NULL)) != 0) e->tutors = u16at(r, t + s * 2);
        if (s && s < (unsigned)d->nnational) {
            t = symv(w, "sSpeciesToNationalPokedexNum", "gSpeciesToNationalPokedexNum");
            e->national = (uint16_t)(t ? u16at(r, t + (s - 1) * 2) : s <= 251 ? s : 0);
        }
    }
    if ((t = symv(w, "gEggMoves", NULL)) != 0) {                /* species + 20000, its moves, ..., 0xFFFF */
        int i = 0;
        while (i < 1500) {
            unsigned v = u16at(r, t + (uint32_t)i * 2), sp, n = 0;
            uint16_t tmp[10];
            if (v == 0xFFFF || v <= 20000) break;
            sp = v - 20000;
            for (i++; i < 1500; i++) {
                unsigned m = u16at(r, t + (uint32_t)i * 2);
                if (m > 20000 || m == 0xFFFF) break;
                if (n < 10) tmp[n++] = (uint16_t)m;
            }
            if (sp < (unsigned)d->nspecies && !d->species[sp].egg_moves && n && (d->species[sp].egg_moves = malloc(n * sizeof *tmp))) {
                memcpy(d->species[sp].egg_moves, tmp, n * sizeof *tmp); d->species[sp].negg = (int)n;
            }
        }
    }
    if (r->profile && (r->profile->game == GAME_FIRERED || r->profile->game == GAME_LEAFGREEN) && d->nspecies > 410) {
        /* Deoxys: Attack Forme in FireRed, Defense Forme in LeafGreen (battle stats) */
        static const uint8_t atk[6] = { 50, 180, 20, 150, 180, 20 }, def[6] = { 50, 70, 160, 90, 70, 160 };
        SpeciesEntry *e = &d->species[410];
        memcpy(e->battle_base, r->profile->game == GAME_LEAFGREEN ? def : atk, 6);
        e->battle_base[0] = e->d.base[0];
        e->has_battle_base = 1;
    }
    for (k = 0; k < (unsigned)d->nmoves; k++) {
        MoveEntry *m = &d->moves[k];
        name_at(r, mnames, k, 13, m->name, 14);
        if (moves && moves + k * 12 + 12 <= r->size) {
            const uint8_t *p = r->data + moves + k * 12;
            m->d.effect = p[0]; m->d.power = p[1]; m->d.type = p[2]; m->d.accuracy = p[3]; m->d.pp = p[4];
            m->d.sec_chance = p[5]; m->d.target = p[6]; m->d.priority = (int8_t)p[7]; m->d.flags = (int8_t)p[8];
        }
    }
    t = symv(w, "gAbilityNames", NULL);
    for (k = 0; k < (unsigned)d->nabilities; k++) name_at(r, t, k, 13, d->ability_names[k], 14);
    t = symv(w, "gTypeNames", NULL);
    for (k = 0; k < 32; k++) name_at(r, t, k, 7, d->type_names[k], 8);
    if ((t = symv(w, "gTypeEffectiveness", NULL)) != 0) {
        for (o = t; o + 3 <= r->size && r->data[o] != 0xFF; o += 3) d->nchart++;
        if ((d->chart = malloc((size_t)(d->nchart + 1) * 3))) memcpy(d->chart, r->data + t, (size_t)d->nchart * 3);
    }
    if ((t = symv(w, "gExperienceTables", NULL)) != 0)
        for (s = 0; s < 8; s++) for (k = 0; k < 101; k++) d->exp[s][k] = t + (s * 101 + k) * 4 + 4 <= r->size ? rom_u32(r, t + (s * 101 + k) * 4) : 0;
    if ((t = symv(w, "sTMHMMoves", "TMHMMoves")) != 0) for (k = 0; k < 58; k++) d->tm_moves[k] = (uint16_t)u16at(r, t + k * 2);
    if ((t = symv(w, "sTutorMoves", NULL)) != 0) {
        for (k = 0; k < 15; k++) d->tutor_moves[k] = (uint16_t)u16at(r, t + k * 2);
        /* FireRed/LeafGreen: the starters' ultimate moves (Frenzy Plant, Blast Burn, Hydro Cannon) */
        d->tutor_moves[15] = 338; d->tutor_moves[16] = 307; d->tutor_moves[17] = 308;
        if (d->nspecies > 9) { d->species[3].tutors |= 1u << 15; d->species[6].tutors |= 1u << 16; d->species[9].tutors |= 1u << 17; }
        d->ntutor = 18;
    }
    items_from_rom(w, d);
    trainers_from_rom(w, d);
    wild_from_rom(w, d);
    misc_from_rom(w, d);
    texts_from_rom(w, d);
    return 0;
}

void gamedata_free(GameData *d)
{
    int s;
    if (!d) return;
    for (s = 0; s < d->nspecies && d->species; s++) { free(d->species[s].learnset); free(d->species[s].egg_moves); }
    for (s = 0; s < d->nitems && d->items; s++) free(d->items[s].desc);
    free(d->species); free(d->moves); free(d->ability_names); free(d->chart);
    for (s = 0; s < d->ndex && d->dex; s++) { free(d->dex[s].text); free(d->dex[s].text2); }
    free(d->items); free(d->classes); free(d->trainers); free(d->wild);
    for (s = 0; s < d->ntexts; s++) { int k; for (k = 0; k < d->texts[s].n; k++) free(d->texts[s].s[k]); free(d->texts[s].s); free(d->texts[s].len); }
    free(d->texts);
    free(d->dex); free(d->heal); free(d->trades); free(d->rematches); free(d->mapsec_names);
    memset(d, 0, sizeof *d);
}

const GameData *game_data(const World *w)
{
    static GameData empty;
    World *mw = (World *)w;                                    /* loaded lazily into the world */
    if (!w->data) {
        GameData *d = calloc(1, sizeof *d);
        if (!d) return &empty;
        if (w->pack ? pack_gamedata(w->pack, d) : gamedata_from_rom(w, d)) { gamedata_free(d); free(d); return &empty; }
        mw->data = d;
    }
    return w->data;
}

const ItemEntry *item_entry(const World *w, unsigned item)
{
    const GameData *d = game_data(w);
    return item < (unsigned)d->nitems ? &d->items[item] : NULL;
}

const TrainerEntry *trainer_entry(const World *w, unsigned id)
{
    const GameData *d = game_data(w);
    return id < (unsigned)d->ntrainers ? &d->trainers[id] : NULL;
}

const TrainerClassEntry *trainer_class_entry(const World *w, unsigned cls)
{
    static const TrainerClassEntry none = { { 0xFF }, 5, 0, 297, 310 };
    const GameData *d = game_data(w);
    return cls < (unsigned)d->nclasses ? &d->classes[cls] : &none;
}

const WildArea *wild_area(const World *w, int group, int num, int kind)
{
    const GameData *d = game_data(w);
    int i;
    for (i = 0; i < d->nwild; i++)
        if (d->wild[i].group == group && d->wild[i].num == num) return d->wild[i].area[kind].n ? &d->wild[i].area[kind] : NULL;
    return NULL;
}

const DexEntry *dex_entry(const World *w, unsigned national)
{
    const GameData *d = game_data(w);
    return national < (unsigned)d->ndex ? &d->dex[national] : NULL;
}

const HealEntry *heal_location(const World *w, int id)
{
    const GameData *d = game_data(w);
    return id >= 1 && id <= d->nheal ? &d->heal[id - 1] : NULL;
}

const TradeEntry *trade_data(const World *w, unsigned idx)
{
    const GameData *d = game_data(w);
    return idx < (unsigned)d->ntrades ? &d->trades[idx] : NULL;
}

const RematchEntry *rematch_data(const World *w, int idx)
{
    const GameData *d = game_data(w);
    return idx >= 0 && idx < d->nrematches ? &d->rematches[idx] : NULL;
}

void mapsec_name(const World *w, unsigned mapsec, uint8_t *out)
{
    const GameData *d = game_data(w);
    int k;
    out[0] = 0xFF;
    if (!d->mapsec_names || mapsec > 255) return;
    for (k = 0; k < 23 && d->mapsec_names[mapsec][k] != 0xFF; k++) out[k] = d->mapsec_names[mapsec][k];
    out[k] = 0xFF;
}

const uint8_t *game_text(const World *w, const char *key, int idx)
{
    const GameData *d = game_data(w);
    int i;
    for (i = 0; i < d->ntexts; i++)
        if (!strcmp(d->texts[i].key, key)) return idx >= 0 && idx < d->texts[i].n ? d->texts[i].s[idx] : NULL;
    return NULL;
}

int game_text_count(const World *w, const char *key)
{
    const GameData *d = game_data(w);
    int i;
    for (i = 0; i < d->ntexts; i++) if (!strcmp(d->texts[i].key, key)) return d->texts[i].n;
    return 0;
}
