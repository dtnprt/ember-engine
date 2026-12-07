#include "../src/mon.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>
#include "../src/gen3text.h"
int main(int c, char **v)
{
    Rom r; static World w; const char *err; Mon m; uint8_t nm[16]; char buf[64]; int k;
    if (c < 3) { fprintf(stderr, "usage: montest PACK|ROM map_dir\n"); return 2; }
    if (tool_world(&w, &r, v[1], v[2], &err)) { fprintf(stderr, "%s\n", err); return 1; }
    mon_create(&w, &m, 4, 5, 0x1234567); species_name(&w, 4, nm); gen3_decode(nm, 16, buf, sizeof buf);
    printf("%s L%d HP %d/%d atk %d def %d spe %d spa %d spd %d exp %u\n", buf, m.level, m.hp, m.maxhp, m.atk, m.def, m.spe, m.spa, m.spd, m.exp);
    for (k = 0; k < 4; k++) if (m.moves[k]) { move_name(&w, m.moves[k], nm); gen3_decode(nm, 16, buf, sizeof buf); printf("  move %s pp %d\n", buf, m.pp[k]); }
    printf("fire vs grass x%d, water vs fire x%d, normal vs ghost x%d\n", type_effect(&w, 10, 12), type_effect(&w, 11, 10), type_effect(&w, 0, 7));
    return 0;
}
