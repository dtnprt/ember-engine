/* debugtest: drives the in-game debug menu (src/debug.c) with keys and checks what it changed.
 * usage: debugtest PACK|ROM map_dir [out.png] */
#include "../src/game.h"
#include "../src/debug.h"
#include "../src/png.h"
#include "../src/view.h"
#include "toolboot.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(n, c) do { if (!(c)) { ok = 0; fprintf(stderr, "check %d failed: %s\n", n, #c); } } while (0)

static void type(Game *g, const char *s) { debug_text(g, s); debug_key(g, DK_ENTER); }
static void pick(Game *g, int item) { int i; for (i = 0; i < item; i++) debug_key(g, DK_DOWN); debug_key(g, DK_ENTER); }

int main(int argc, char **argv)
{
    static World w; static Game g; static uint32_t fb[VIEW_MAX_W * VIEW_MAX_H], win[960 * 640];
    Rom rom; const char *err = "";
    int ok = 1;
    if (argc < 3) { fprintf(stderr, "usage: debugtest PACK|ROM map_dir [out.png]\n"); return 2; }
    if (tool_world(&w, &rom, argv[1], argv[2], &err) || game_init(&g, &w, 3, 0, 0, 0, &err)) { fprintf(stderr, "%s\n", err); return 1; }
    g.x = 10; g.y = 10;
    game_give_mon(&g, 4, 5);                                   /* Charmander L5 */
    /* menu order: warp, noclip, wild, heal, give mon, level, species, move, give item, take item, money, flag, var */
    debug_toggle_menu(&g); pick(&g, 1); CHECK(1, g.dbg_noclip == 1);
    pick(&g, 1);   /* the cursor stays on "noclip": one down is "wild battles" */ CHECK(2, g.dbg_no_wild == 1);   
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 5); type(&g, "1"); type(&g, "50");
    CHECK(3, g.save.party[0].level == 50 && g.save.party[0].hp == g.save.party[0].maxhp && g.save.party[0].maxhp > 100);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 6); type(&g, "1"); type(&g, "6");                 /* Charizard */
    CHECK(4, g.save.party[0].species == 6);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 7); type(&g, "1"); type(&g, "2"); type(&g, "53");   /* Flamethrower into slot 2 */
    CHECK(5, g.save.party[0].moves[1] == 53 && g.save.party[0].pp[1] == 15);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 8); type(&g, "13"); type(&g, "5");                /* 5 Potions */
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 9); type(&g, "13"); type(&g, "2");
    CHECK(6, bag_remove(&g, 13, 3) == 0 && bag_remove(&g, 13, 1) != 0);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 10); type(&g, "123456"); CHECK(7, g.save.money == 123456);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 11); type(&g, "0x20"); CHECK(8, flag_get(&g, 0x20) == 1);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 12); type(&g, "0x4001"); type(&g, "7"); CHECK(9, var_value(&g, 0x4001) == 7);
    debug_toggle_menu(&g); debug_toggle_menu(&g);
    pick(&g, 0); debug_text(&g, "VIRIDIAN_CITY"); debug_key(&g, DK_ENTER);
    CHECK(10, !debug_menu_open() && g.map.group == 3 && g.map.num == 1);
    printf("debugtest: %s (map %d.%d at %d,%d)\n", ok ? "OK" : "FAILED", g.map.group, g.map.num, g.x, g.y);
    if (argc > 3) {                                            /* a picture: field view, info panel, the move prompt */
        int x, y;
        g.dbg_view = 1;
        for (x = 0; x < 60; x++) game_update(&g, 0);          /* the fade-in after the warp */
        game_render(&g, fb);
        for (y = 0; y < 640; y++) for (x = 0; x < 960; x++) win[y * 960 + x] = fb[(y / 4) * fb_stride + x / 4] | 0xFF000000u;
        debug_toggle_menu(&g); pick(&g, 7); type(&g, "1"); debug_text(&g, "2");
        debug_draw(&g, win, 960, 640, 60, 0);
        png_write_rgba(argv[3], (const uint8_t *)win, 960, 640);
    }
    return !ok;
}
