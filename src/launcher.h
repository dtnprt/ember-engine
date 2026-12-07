/* Game selection at start (src/launcher.c): lists packs, pack folders and ROMs without a pack. */
#ifndef LAUNCHER_H
#define LAUNCHER_H
#include "text.h"
#include <stdint.h>

#define LAUNCH_W 240
#define LAUNCH_H 160

typedef struct {
    char path[1100];               /* the pack (file or folder), or the ROM */
    char rom[1100];                /* a pack's ROM next to it ("" if none) */
    char name[64], file[64];
    int  is_rom, has_save, german;
} LaunchEntry;

int  launcher_scan(LaunchEntry *e, int max, const char *const *dirs, int ndirs);   /* dirs end with a separator */
int  launcher_font(const LaunchEntry *e, int n, TextRes *font);                   /* the first pack's font */
void launcher_render(uint32_t *fb, const LaunchEntry *e, int n, int cur, const TextRes *font, int de);
#endif
