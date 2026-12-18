/* Save files: a small header, the player's position and the SaveState block, with a checksum.
 * The file is written to a temporary name first and then renamed, so a crash never leaves a broken save. */
#include "game.h"
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#define SAVE_MAGIC "POKESAV1"

typedef struct {
    char     magic[8];
    uint32_t version, size, checksum;
    int32_t  group, num, x, y, facing;
} SaveHeader;

static uint32_t checksum(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

int save_write(const Game *g, const char *path)
{
    SaveHeader h;
    char tmp[1024];
    FILE *f;
    int ok;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, SAVE_MAGIC, 8);
    h.version = 1; h.size = (uint32_t)sizeof g->save;
    h.checksum = checksum((const uint8_t *)&g->save, sizeof g->save);
    h.group = g->map.group; h.num = g->map.num; h.x = g->x; h.y = g->y; h.facing = g->facing;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f) return -1;
    ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(&g->save, sizeof g->save, 1, f) == 1;
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(tmp); return -1; }
    remove(path);
    return rename(tmp, path) ? -1 : 0;
}

static int read_file(const char *path, SaveHeader *hp, SaveState *out)
{
    SaveHeader h;
    static SaveState st;
    FILE *f = fopen(path, "rb");
    int ok;
    if (!f) return -1;
    memset(&st, 0, sizeof st);                    /* a save from before a field was added ends early: the rest stays zero */
    ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, SAVE_MAGIC, 8) && h.version == 1 &&
         h.size >= offsetof(SaveState, clock_ofs) && h.size <= sizeof st &&
         fread(&st, h.size, 1, f) == 1 && checksum((const uint8_t *)&st, h.size) == h.checksum;
    fclose(f);
    if (!ok) return -1;
    *hp = h; *out = st;
    return 0;
}

int save_peek(const char *path, SaveState *out) { SaveHeader h; return read_file(path, &h, out); }

int save_read(Game *g, const char *path)
{
    SaveHeader h;
    static SaveState st;
    if (read_file(path, &h, &st)) return -1;
    g->save = st;
    game_warp(g, h.group, h.num, -1, h.x, h.y);
    g->facing = h.facing >= 1 && h.facing <= 4 ? h.facing : DIR_SOUTH;
    g->fade = 16; g->fade_dir = -1;
    return 0;
}
