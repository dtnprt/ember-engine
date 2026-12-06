/* Bag and item effects. Names, prices and pockets come from the ROM's gItems table. */
#include "game.h"
#include <stdio.h>
#include <string.h>

static uint32_t items_table(const World *w)
{
    uint32_t o;
    int tgt = w->rom->profile && w->rom->profile->lang == LANG_DE;
    return symmap_lookup(w->sym, "gItems", tgt, &o) ? 0 : o;
}

#define ITEM_SIZE 44
#define NUM_ITEMS 375

void item_name(const World *w, unsigned item, uint8_t *out)
{
    uint32_t t = items_table(w);
    int k;
    out[0] = 0xFF;
    if (!t || item >= NUM_ITEMS || t + (item + 1) * ITEM_SIZE > w->rom->size) return;
    for (k = 0; k < 14 && w->rom->data[t + item * ITEM_SIZE + k] != 0xFF; k++) out[k] = w->rom->data[t + item * ITEM_SIZE + k];
    out[k] = 0xFF;
}

unsigned item_price(const World *w, unsigned item)
{
    uint32_t t = items_table(w);
    if (!t || item >= NUM_ITEMS) return 0;
    return w->rom->data[t + item * ITEM_SIZE + 16] | w->rom->data[t + item * ITEM_SIZE + 17] << 8;
}

int item_pocket(const World *w, unsigned item)
{
    uint32_t t = items_table(w);
    if (!t || item >= NUM_ITEMS) return 1;
    return w->rom->data[t + item * ITEM_SIZE + 26];
}

int item_is_ball(unsigned item) { return item >= 1 && item <= 12; }

int item_is_medicine(unsigned item)
{
    return (item >= 13 && item <= 44) || item == 68 || (item >= 133 && item <= 142);
}

int bag_count(const Game *g, unsigned item)
{
    int i;
    for (i = 0; i < BAG_SLOTS; i++) if (g->save.bag[i].id == item) return g->save.bag[i].qty;
    return 0;
}

int bag_add(Game *g, unsigned item, int qty)
{
    int i, free_slot = -1;
    if (!item || qty <= 0) return -1;
    for (i = 0; i < BAG_SLOTS; i++) {
        if (g->save.bag[i].id == item) {
            if (g->save.bag[i].qty + qty > 999) return -1;
            g->save.bag[i].qty = (uint16_t)(g->save.bag[i].qty + qty);
            return 0;
        }
        if (!g->save.bag[i].id && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return -1;
    g->save.bag[free_slot].id = (uint16_t)item; g->save.bag[free_slot].qty = (uint16_t)qty;
    return 0;
}

int bag_remove(Game *g, unsigned item, int qty)
{
    int i;
    for (i = 0; i < BAG_SLOTS; i++)
        if (g->save.bag[i].id == item) {
            if (g->save.bag[i].qty < qty) return -1;
            g->save.bag[i].qty = (uint16_t)(g->save.bag[i].qty - qty);
            if (!g->save.bag[i].qty) {                     /* keep the list compact */
                memmove(&g->save.bag[i], &g->save.bag[i + 1], (size_t)(BAG_SLOTS - 1 - i) * sizeof g->save.bag[0]);
                g->save.bag[BAG_SLOTS - 1].id = 0; g->save.bag[BAG_SLOTS - 1].qty = 0;
            }
            return 0;
        }
    return -1;
}

/* message helpers: "<NAME> <suffix>" */
static void msg_name(Game *g, const Mon *m, const char *suffix, uint8_t *out)
{
    uint8_t nm[16];
    int n = 0, k;
    mon_name(g->world, m, nm);
    for (k = 0; nm[k] != 0xFF && n < 20; k++) out[n++] = nm[k];
    gen3_encode(suffix, out + n, 96 - n);
}

static int heal_hp(Mon *m, int amount)
{
    int before = m->hp;
    if (!m->hp || m->hp >= m->maxhp) return 0;
    m->hp = (uint16_t)(m->hp + amount > m->maxhp ? m->maxhp : m->hp + amount);
    return m->hp - before;
}

int item_use_on_mon(Game *g, unsigned item, Mon *m, uint8_t *msg)
{
    int de = ui_de(g), healed = 0, k;
    char buf[64];
    unsigned cure = 0;
    switch (item) {
    case 13: healed = heal_hp(m, 20); break;           /* Potion */
    case 22: healed = heal_hp(m, 50); break;           /* Super Potion */
    case 21: healed = heal_hp(m, 200); break;          /* Hyper Potion */
    case 20: healed = heal_hp(m, m->maxhp); break;     /* Max Potion */
    case 26: healed = heal_hp(m, 50); break;           /* Fresh Water */
    case 27: healed = heal_hp(m, 60); break;           /* Soda Pop */
    case 28: healed = heal_hp(m, 80); break;           /* Lemonade */
    case 29: healed = heal_hp(m, 100); break;          /* Moomoo Milk */
    case 30: healed = heal_hp(m, 50); break;           /* Energypowder */
    case 31: healed = heal_hp(m, 200); break;          /* Energy Root */
    case 38: case 23: case 32: case 141: cure = 0xFF; break;   /* Lava Cookie, Full Heal, Heal Powder, Lum */
    case 44: healed = heal_hp(m, 20); break;           /* Berry Juice */
    case 139: healed = heal_hp(m, 10); break;          /* Oran */
    case 142: healed = heal_hp(m, 30); break;          /* Sitrus */
    case 14: case 135: cure = 0x88; break;             /* Antidote, Pecha */
    case 15: case 136: cure = 0x10; break;             /* Burn Heal, Rawst */
    case 16: case 137: cure = 0x20; break;             /* Ice Heal, Aspear */
    case 17: case 134: cure = 0x07; break;             /* Awakening, Chesto */
    case 18: case 133: cure = 0x40; break;             /* Paralyze Heal, Cheri */
    case 19:                                            /* Full Restore */
        if (!m->hp || (m->hp == m->maxhp && !m->status)) break;
        healed = m->maxhp - m->hp; m->hp = m->maxhp; m->status = 0;
        if (!healed) healed = -1;
        break;
    case 24: case 25: case 33:                          /* Revive, Max Revive, Revival Herb */
        if (m->hp) break;
        m->hp = (uint16_t)(item == 24 ? (m->maxhp / 2 ? m->maxhp / 2 : 1) : m->maxhp); m->status = 0;
        msg_name(g, m, de ? " wurde wiederbelebt!" : " was revived!", msg);
        return 1;
    case 34: case 35: case 36: case 37: case 138: {     /* Ethers, Elixirs, Leppa */
        int any = 0, best = -1;
        for (k = 0; k < 4; k++) {
            int mx = mon_max_pp(g->world, m, k);
            if (!m->moves[k] || m->pp[k] >= mx) continue;
            if (item == 34 || item == 35 || item == 138) { if (best < 0 || mx - m->pp[k] > mon_max_pp(g->world, m, best) - m->pp[best]) best = k; continue; }
            m->pp[k] = (uint8_t)(item == 37 ? mx : (m->pp[k] + 10 > mx ? mx : m->pp[k] + 10));
            any = 1;
        }
        if (best >= 0) {
            int mx = mon_max_pp(g->world, m, best);
            m->pp[best] = (uint8_t)(item == 35 ? mx : (m->pp[best] + 10 > mx ? mx : m->pp[best] + 10));
            any = 1;
        }
        if (!any) break;
        msg_name(g, m, de ? ": AP wurden aufgefüllt." : "'s PP was restored.", msg);
        return 1; }
    case 63: case 64: case 65: case 66: case 67: case 70: {   /* vitamins: +10 EVs up to 100 (total 510) */
        static const char *dn[6] = { "KP", "ANGRIFF", "VERTEIDIGUNG", "INITIATIVE", "SPEZ.-ANGRIFF", "SPEZ.-VERT." };
        static const char *en[6] = { "HP", "ATTACK", "DEFENSE", "SPEED", "SP. ATK", "SP. DEF" };
        int st = item == 63 ? 0 : item == 64 ? 1 : item == 65 ? 2 : item == 66 ? 3 : item == 67 ? 4 : 5, tot = 0, add;
        for (k = 0; k < 6; k++) tot += m->ev[k];
        if (m->ev[st] >= 100 || tot >= 510) break;
        add = 10;
        if (m->ev[st] + add > 100) add = 100 - m->ev[st];
        if (tot + add > 510) add = 510 - tot;
        m->ev[st] = (uint8_t)(m->ev[st] + add);
        mon_calc_stats(g->world, m);
        if (m->friendship < 255) m->friendship = (uint8_t)(m->friendship + (m->friendship < 100 ? 5 : m->friendship < 200 ? 3 : 2) > 255 ? 255 : m->friendship + (m->friendship < 100 ? 5 : m->friendship < 200 ? 3 : 2));
        snprintf(buf, sizeof buf, de ? ": %s steigt." : "'s %s rose.", de ? dn[st] : en[st]);
        msg_name(g, m, buf, msg);
        return 1; }
    case 69: case 71: {                                 /* PP Up / PP Max: the first move that can still be raised */
        for (k = 0; k < 4; k++) {
            MoveData md;
            int b = (m->pp_bonus >> (k * 2)) & 3, before;
            if (!m->moves[k] || b >= 3 || move_data(g->world, m->moves[k], &md) || md.pp < 5) continue;
            before = mon_max_pp(g->world, m, k);
            m->pp_bonus = (uint8_t)((m->pp_bonus & ~(3 << (k * 2))) | ((item == 71 ? 3 : b + 1) << (k * 2)));
            m->pp[k] = (uint8_t)(m->pp[k] + mon_max_pp(g->world, m, k) - before);
            {
                uint8_t mn[16]; int n = 0, j;
                move_name(g->world, m->moves[k], mn);
                for (j = 0; mn[j] != 0xFF; j++) msg[n++] = mn[j];
                gen3_encode(de ? ": AP wurden erhöht." : "'s PP increased.", msg + n, 96 - n);
            }
            return 1;
        }
        break; }
    default: break;
    }
    if (cure) {
        if (!m->hp || !(m->status & cure)) return 0;
        m->status = (uint8_t)(m->status & ~cure);
        if (cure & 0x07) m->status &= (uint8_t)~7;
        msg_name(g, m, de ? " wurde geheilt." : " was cured.", msg);
        return 1;
    }
    if (healed) {
        if (healed < 0) healed = 0;
        snprintf(buf, sizeof buf, de ? ": %d KP wurden aufgefüllt." : " recovered %d HP.", healed);
        msg_name(g, m, buf, msg);
        return 1;
    }
    return 0;
}
