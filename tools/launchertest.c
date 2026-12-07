/* launchertest: scans folders like the game's selection at start and draws the menu into a PNG.
 * usage: launchertest out.png dir/ [dir/ ...] */
#include "../src/launcher.h"
#include "../src/png.h"
#include <stdio.h>
int main(int argc, char **argv)
{
    static LaunchEntry e[32]; static TextRes font; static uint32_t px[LAUNCH_W * LAUNCH_H];
    int n, i;
    if (argc < 3) return 2;
    n = launcher_scan(e, 32, (const char *const *)argv + 2, argc - 2);
    for (i = 0; i < n; i++) printf("%d: %s | %s | %s%s%s\n", i, e[i].name, e[i].path, e[i].is_rom ? "ROM" : "pack", e[i].rom[0] ? " +rom" : "", e[i].has_save ? " +save" : "");
    printf("font: %s\n", launcher_font(e, n, &font) ? "fallback" : "pack");
    launcher_render(px, e, n, n > 1 ? 1 : 0, &font, 1);
    return png_write_rgba(argv[1], (const uint8_t *)px, LAUNCH_W, LAUNCH_H);
}
