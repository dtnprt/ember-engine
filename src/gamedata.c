/* Game data tables: read from the game pack (pack.c); the ROM decoder is in romread.c (ember-pack). */
#include "gamedata.h"
#include "pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void gamedata_text_set(TextList *l, int i, const uint8_t *s, int len)
{
    if (!l || i < 0 || i >= l->n || !s || len < 1) return;
    free(l->s[i]);
    if ((l->s[i] = malloc((size_t)len))) { memcpy(l->s[i], s, (size_t)len); l->s[i][len - 1] = 0xFF; l->len[i] = len; }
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
        if (!w->pack || pack_gamedata(w->pack, d)) { gamedata_free(d); free(d); return &empty; }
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
